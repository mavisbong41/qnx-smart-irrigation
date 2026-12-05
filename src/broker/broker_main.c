/* P3 named native IPC server. One receiver owns all snapshot/session state. */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <openssl/crypto.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include "irrigation/config.h"
#include "irrigation/metrics.h"
#include "irrigation/rt.h"
#include "../common/ipc_protocol.h"
#include "../common/ipc_native.h"
#include "contention.h"

#define BROKER_MAX_PEERS 16
typedef struct {
    int used, scoid, pid;
    uint16_t role;
    int subscribed;
    rcvid_t event_rcvid; /* QNX 8 receive IDs are 64-bit */
    struct sigevent event;
} peer_t;
typedef struct {
    run_config_t cfg;
    uint8_t keys[4][IPC_KEY_LEN];
    ipc_store_t store;
    peer_t peers[BROKER_MAX_PEERS];
    evlog_t *log;
    broker_contention_t *contention;
} broker_t;

static volatile sig_atomic_t stopping;
static void stop_signal(int sig) { (void)sig; stopping=1; }
static void broker_log(broker_t *b, const char *event, const ipc_frame_t *f, int rc)
{
    char d[EVLOG_DETAIL_MAX];
    snprintf(d,sizeof d,"type=%u role=%u rc=%d",f ? (unsigned)f->type : 0,
             f ? (unsigned)f->role : 0,rc);
    evlog_event(b->log,"broker",event,f ? f->seq : 0,EVLOG_NO_SEQ,d);
}

static peer_t *peer_bind(broker_t *b, const struct _msg_info *info, uint16_t role, int *rc)
{
    peer_t *free_peer=NULL;
    unsigned i;
    for (i=0;i<BROKER_MAX_PEERS;i++) {
        peer_t *p=&b->peers[i];
        if (!p->used) { if (!free_peer) free_peer=p; continue; }
        if (p->scoid==info->scoid) {
            if (p->pid!=info->pid || p->role!=role) { *rc=EACCES; return NULL; }
            return p;
        }
        /* v1 has one logical sender per role. Preserve replay watermarks on
         * disconnect and don't replace active connections/subscriptions. */
        if (p->role==role) { *rc=EBUSY; return NULL; }
    }
    if (!free_peer) { *rc=EBUSY; return NULL; }
    free_peer->used=1; free_peer->scoid=info->scoid;
    free_peer->pid=info->pid; free_peer->role=role;
    return free_peer;
}

static void deliver_events(broker_t *b)
{
    unsigned i;
    for(i=0;i<BROKER_MAX_PEERS;i++) {
        peer_t *p=&b->peers[i];
        if (!p->used || !p->subscribed) continue;
        if (MsgDeliverEvent(p->event_rcvid,&p->event)==-1) {
            broker_log(b,"EVENT_DELIVER_FAIL",NULL,errno);
            p->subscribed=0;
        } else broker_log(b,"EVENT_DELIVER",NULL,0);
    }
}

static void dispatch(broker_t *b, rcvid_t rcvid, const struct _msg_info *info,
                      const uint8_t *raw)
{
    ipc_frame_t f={0}, response;
    uint8_t payload[IRR_WIRE_MAX_PAYLOAD], frame[IRR_WIRE_MAX_FRAME];
    struct sigevent event;
    peer_t *peer=NULL;
    uint64_t received=mono_now_ns();
    size_t payload_len=0, frame_len=0;
    uint16_t role;
    int rc, reply_rc, arm_ready=0, pump_changed=0;
    /* Check copied AND original message lengths before reading any fields. */
    if (info->srcmsglen<IRR_WIRE_HEADER_LEN+IRR_WIRE_TAG_LEN ||
        info->srcmsglen>IRR_WIRE_MAX_FRAME || info->msglen!=info->srcmsglen) {
        (void)MsgError(rcvid,EPROTO); broker_log(b,"SECURITY_REJECT",NULL,EPROTO); return;
    }
    role=ipc_get16(raw+IRR_OFF_ROLE);
    if (role<1 || role>3 || info->nd!=0) {
        (void)MsgError(rcvid,EACCES); broker_log(b,"SECURITY_REJECT",NULL,EACCES); return;
    }
    rc=ipc_unpack(&f,raw,(size_t)info->srcmsglen,b->keys[role]);
    if (rc) {
        (void)MsgError(rcvid,rc); broker_log(b,"SECURITY_REJECT",NULL,rc); return;
    }
    broker_log(b,"IPC_RECEIVE",&f,0);
    rc=ipc_request_shape(&f,b->cfg.mode,sizeof event);
    if (!rc) rc=ipc_request_fresh(&f,b->cfg.run_nonce,received);
    if (!rc && f.seq<=b->store.last_seq[role]) rc=EALREADY;
    if (!rc && f.type==IRR_MSG_REGISTER_EVENT) {
        memcpy(&event,f.payload,sizeof event);
        if (!(event.sigev_notify&SIGEV_FLAG_HANDLE)) rc=EACCES;
        else if (MsgVerifyEvent(rcvid,&event)==-1) rc=errno;
    }
    if (!rc) peer=peer_bind(b,info,role,&rc);
    if (!rc) {
        rc=broker_contention_access(b->contention,rcvid,&f);
        if (rc==-1) {
            broker_log(b,"IPC_CANCEL_PENDING",&f,0);
            return; /* receiver services the actual pending UNBLOCK pulse */
        }
    }
    if (!rc && f.type==IRR_MSG_TEST_ARM_CONTENTION) {
        rc=broker_contention_arm(b->contention,f.payload);
        if (!rc) { arm_ready=1; b->store.last_seq[role]=f.seq; }
    } else if (!rc && f.type==IRR_MSG_TEST_STATUS) {
        broker_contention_status(b->contention,payload);
        payload_len=IRR_PAYLOAD_TEST_STATUS_LEN;
        b->store.last_seq[role]=f.seq;
    } else if (!rc) {
        if (f.type==IRR_MSG_PUMP_REPORT)
            pump_changed=!b->store.have_pump || memcmp(b->store.pump,f.payload,32)!=0;
        rc=ipc_store_request(&b->store,&f,received,b->cfg.stale_ms,payload,&payload_len);
    }
    if (!rc && f.type==IRR_MSG_REGISTER_EVENT) {
        peer->event=event; peer->event_rcvid=rcvid; peer->subscribed=1;
    }
    if (rc) broker_log(b,"SECURITY_REJECT",&f,rc);
    response=f; response.role=IRR_ROLE_BROKER; response.status=rc;
    response.timestamp_ns=mono_now_ns(); response.payload=payload;
    response.payload_len=rc ? 0 : payload_len;
    reply_rc=ipc_pack(frame,sizeof frame,&response,b->keys[role],&frame_len);
    if (reply_rc) {
        if (arm_ready) broker_contention_abort_arm(b->contention);
        (void)MsgError(rcvid,reply_rc); return;
    }
    /* One completion attempt: no deferred worker can reply late. Native status
     * carries frame byte count; signed application status remains in the frame. */
    if (MsgReply(rcvid,(long)frame_len,frame,frame_len)==-1) {
        if (arm_ready) broker_contention_abort_arm(b->contention);
        broker_log(b,"IPC_REPLY_FAIL",&f,errno);
        if (peer && f.type==IRR_MSG_REGISTER_EVENT) peer->subscribed=0;
    } else {
        if (arm_ready) broker_contention_commit_arm(b->contention);
        broker_log(b,"IPC_REPLY",&f,rc);
        if (!rc && (pump_changed || f.type==IRR_MSG_SAFETY_STOP_REQUEST || f.type==IRR_MSG_TEST_TRIGGER_EVENT))
            deliver_events(b);
    }
}

int main(int argc, char **argv)
{
    broker_t b;
    name_attach_t *att=NULL;
    char error[192];
    uint64_t end;
    unsigned role, i;
    int rc, exit_code=0;
    struct sigaction sa;
    union { uint16_t type; struct _pulse pulse; uint8_t raw[IRR_WIRE_MAX_FRAME]; } rx;
    memset(&b,0,sizeof b);
    rc=config_from_args(&b.cfg,argc,argv,error,sizeof error);
    if (rc) { fprintf(stderr,"ipc_security_broker: %s\n",error); return 2; }
    for(role=1;role<=3;role++) {
        rc=ipc_load_key(&b.cfg,(uint16_t)role,b.keys[role]);
        if (rc) { fprintf(stderr,"ipc_security_broker: role %u key unavailable rc=%d\n",role,rc); exit_code=4; goto out; }
    }
    if (CRYPTO_memcmp(b.keys[1],b.keys[2],IPC_KEY_LEN)==0 ||
        CRYPTO_memcmp(b.keys[1],b.keys[3],IPC_KEY_LEN)==0 ||
        CRYPTO_memcmp(b.keys[2],b.keys[3],IPC_KEY_LEN)==0) {
        fprintf(stderr,"ipc_security_broker: role keys must be distinct\n"); exit_code=4; goto out;
    }
    rc=rt_set_self(IRR_PRIO_BROKER);
    if (!rc) rc=rt_verify_self(IRR_PRIO_BROKER,NULL);
    if (!rc) rc=evlog_open(&b.log,&b.cfg,"broker",4096,128);
    if (!rc) rc=evlog_start_writer(b.log,IRR_PRIO_LOG_WRITER);
    if (!rc) rc=broker_contention_create(&b.contention,&b.cfg,b.log);
    if (rc) { fprintf(stderr,"ipc_security_broker: setup rc=%d\n",rc); exit_code=4; goto out; }
    memset(&sa,0,sizeof sa); sa.sa_handler=stop_signal; sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT,&sa,NULL)==-1 || sigaction(SIGTERM,&sa,NULL)==-1) { exit_code=4; goto out; }
    att=name_attach(NULL,IRR_BROKER_NAME,0);
    if (!att) { fprintf(stderr,"ipc_security_broker: name_attach errno=%d\n",errno); exit_code=4; goto out; }
    broker_log(&b,"RUN_START",NULL,0);
    broker_log(&b,"READY",NULL,0);
    end=mono_now_ns()+(uint64_t)b.cfg.run_duration_ms*IRR_NS_PER_MS;
    while (!stopping && mono_now_ns()<end) {
        struct _msg_info info;
        uint64_t timeout=50*IRR_NS_PER_MS;
        rcvid_t rcvid;
        if (TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_RECEIVE,NULL,&timeout,NULL)==-1) { exit_code=5; break; }
        rcvid=MsgReceive(att->chid,&rx,sizeof rx,&info);
        if (rcvid==-1) {
            if (errno==EINTR || errno==ETIMEDOUT) continue;
            exit_code=5; break;
        }
        if (rcvid==0) {
            if (rx.pulse.code==_PULSE_CODE_DISCONNECT) {
                for(i=0;i<BROKER_MAX_PEERS;i++)
                    if(b.peers[i].used && b.peers[i].scoid==rx.pulse.scoid)
                        memset(&b.peers[i],0,sizeof b.peers[i]);
                (void)ConnectDetach(rx.pulse.scoid);
                broker_log(&b,"CLIENT_DISCONNECT",NULL,0);
            } else if (rx.pulse.code==_PULSE_CODE_UNBLOCK) {
                /* A stale pulse can refer to a replied/reused rcvid. Complete
                 * only a still-outstanding UNBLOCK-requested message. */
                int cancel_rc=ipc_cancel_unblock(&rx.pulse);
                broker_log(&b,cancel_rc ? "IPC_CANCEL_IGNORED" : "IPC_CANCEL",NULL,cancel_rc);
            }
            continue;
        }
        if (info.msglen>=(ssize_t)sizeof rx.type && rx.type==_IO_CONNECT) { (void)MsgReply(rcvid,0,NULL,0); continue; }
        if (info.msglen<(ssize_t)sizeof rx.type || rx.type<=_IO_MAX) { (void)MsgError(rcvid,ENOSYS); continue; }
        dispatch(&b,rcvid,&info,rx.raw);
    }
    broker_log(&b,"RUN_END",NULL,exit_code);
out:
    broker_contention_destroy(b.contention);
    if (att) (void)name_detach(att,0);
    if (b.log) evlog_close(b.log);
    OPENSSL_cleanse(b.keys,sizeof b.keys);
    return exit_code;
}
