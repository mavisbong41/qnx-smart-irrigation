/* Native QNX client; no non-QNX transport substitute. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <openssl/crypto.h>
#include "irrigation/ipc.h"
#include "irrigation/metrics.h"
#include "irrigation/rt.h"
#include "ipc_protocol.h"
#include "ipc_native.h"
#ifndef __QNX__
#error "ipc_client.c requires QNX SDP; test ipc_protocol_core.c on the host"
#endif
#include <sys/dispatch.h>
#include <sys/neutrino.h>

struct ipc_client {
    int coid;
    uint16_t role;
    uint64_t nonce, seq;
    run_mode_t mode;
    uint8_t key[IPC_KEY_LEN];
    pthread_mutex_t lock;
    evlog_t *log;
    int have_event;
    struct sigevent event;
};

static void client_log(ipc_client_t *c, const char *event, uint16_t type,
                        uint64_t seq, int rc, uint64_t wait_ns)
{
    char detail[EVLOG_DETAIL_MAX];
    snprintf(detail,sizeof detail,"type=%u rc=%d wait_ns=%llu",(unsigned)type,rc,
             (unsigned long long)wait_ns);
    evlog_event(c->log,"ipc_client",event,seq,EVLOG_NO_SEQ,detail);
}

static int open_named(ipc_client_t **out, uint16_t role, const run_config_t *cfg,
                       const char *name)
{
    ipc_client_t *c;
    uint64_t to;
    int rc, named_coid=-1;
    struct _server_info server;
    char log_tag[48];
    static const char *tags[]={NULL,"ipc-edge","ipc-telemetry","ipc-test"};
    if (!out) return EINVAL;
    *out=NULL;
    if (!cfg || !cfg->run_nonce || !cfg->ipc_timeout_ms || role<1 || role>3) return EINVAL;
    c=calloc(1,sizeof *c);
    if (!c) return ENOMEM;
    c->coid=-1; c->role=role; c->nonce=cfg->run_nonce; c->mode=cfg->mode;
    rc=ipc_load_key(cfg,role,c->key);
    if (rc) goto fail;
    rc=rt_mutex_init(&c->lock,RT_MUTEX_INHERIT);
    if (rc) goto fail;
    snprintf(log_tag,sizeof log_tag,"%s-%llu",tags[role],(unsigned long long)mono_now_ns());
    rc=evlog_open(&c->log,cfg,log_tag,2048,64);
    if (!rc) rc=evlog_start_writer(c->log,IRR_PRIO_LOG_WRITER);
    if (rc) goto fail_lock;
    to=(uint64_t)cfg->ipc_timeout_ms*IRR_NS_PER_MS;
    if (TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_SEND|_NTO_TIMEOUT_REPLY,NULL,&to,NULL)==-1) {
        rc=errno; goto fail_lock;
    }
    named_coid=name_open(name,_NAME_FLAG_COF_CLOEXEC);
    rc=named_coid==-1 ? errno : 0;
    (void)TimerTimeout(CLOCK_MONOTONIC,0,NULL,NULL,NULL);
    if (rc) goto fail_lock;
    /* Named discovery can share a server-side connection between different
     * clients in this process (e.g. TELEMETRY and TEST_HARNESS). Give each
     * authenticated role its own non-shared side channel so role binding and
     * disconnect/event lifetime remain independent. */
    if (ConnectServerInfo(0,named_coid,&server)!=named_coid) {
        rc=errno ? errno : ESRCH;
    } else {
        c->coid=ConnectAttach(server.nd,server.pid,server.chid,_NTO_SIDE_CHANNEL,
                              _NTO_COF_NOSHARE|_NTO_COF_CLOEXEC);
        if (c->coid==-1) rc=errno;
    }
    (void)name_close(named_coid);
    if (rc) goto fail_lock;
    {
        int flags=ConnectFlags(0,c->coid,0,0);
        if (flags==-1 || !(flags&_NTO_COF_NOSHARE)) {
            rc=flags==-1 ? errno : ENOTSUP;
            (void)ConnectDetach(c->coid);
            goto fail_lock;
        }
    }
    *out=c;
    return 0;
fail_lock:
    if (c->log) evlog_close(c->log);
    pthread_mutex_destroy(&c->lock);
fail:
    OPENSSL_cleanse(c->key,sizeof c->key);
    free(c);
    return rc;
}

int ipc_open(ipc_client_t **out, uint16_t role, const run_config_t *cfg)
{
    return open_named(out,role,cfg,IRR_BROKER_NAME);
}

int ipc_open_timeout_peer(ipc_client_t **out, const run_config_t *cfg, const char *name)
{
    if (out) *out=NULL;
    if (!cfg || cfg->mode==RUN_MODE_NORMAL || !name ||
        strncmp(name,IPC_TIMEOUT_PEER_PREFIX,strlen(IPC_TIMEOUT_PEER_PREFIX))!=0)
        return EACCES;
    return open_named(out,IRR_ROLE_TEST_HARNESS,cfg,name);
}

void ipc_close(ipc_client_t *c)
{
    if (!c) return;
    /* Caller stops and joins its users first; close cannot overlap a request. */
    if (c->have_event) (void)MsgUnregisterEvent(&c->event);
    if (c->coid!=-1) (void)ConnectDetach(c->coid);
    evlog_close(c->log);
    pthread_mutex_destroy(&c->lock);
    OPENSSL_cleanse(c->key,sizeof c->key);
    free(c);
}

int ipc_request(ipc_client_t *c, uint16_t type, const void *payload, size_t len,
                void *reply, size_t cap, size_t *reply_len, uint64_t timeout_ns)
{
    uint8_t tx[IRR_WIRE_MAX_FRAME], rx[IRR_WIRE_MAX_FRAME];
    ipc_frame_t req={0}, resp;
    uint64_t start, finish;
    size_t tx_len;
    long native_status;
    int rc;
    if (reply_len) *reply_len=0;
    if (!c || !reply_len || (!payload && len) || (!reply && cap)) return EINVAL;
    if (!timeout_ns && !(type==IRR_MSG_SAFETY_STOP_REQUEST &&
        (c->mode==RUN_MODE_BASELINE || c->mode==RUN_MODE_PI_ONLY))) return EINVAL;
    /* One logical sender per role. Never hide an unbounded mutex wait inside a
     * bounded RPC. Callers queue/retry EBUSY outside the safety path. */
    rc=pthread_mutex_trylock(&c->lock);
    if (rc) return rc;
    start=mono_now_ns();
    if (!start || c->seq==UINT64_MAX) { rc=EOVERFLOW; goto done; }
    c->seq=start>c->seq ? start : c->seq+1;
    req.type=type; req.role=c->role; req.run_nonce=c->nonce;
    req.seq=c->seq; req.timestamp_ns=start; req.payload=payload; req.payload_len=len;
    rc=ipc_request_shape(&req,c->mode,sizeof(struct sigevent));
    if (rc) goto done;
    rc=ipc_pack(tx,sizeof tx,&req,c->key,&tx_len);
    if (rc) goto done;
    client_log(c,"IPC_SEND",type,req.seq,0,0);
    if (timeout_ns && TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_SEND|_NTO_TIMEOUT_REPLY,
                                    NULL,&timeout_ns,NULL)==-1) {
        rc=errno; goto done;
    }
    native_status=MsgSend(c->coid,tx,tx_len,rx,sizeof rx);
    rc=native_status==-1 ? errno : 0;
    (void)TimerTimeout(CLOCK_MONOTONIC,0,NULL,NULL,NULL);
    finish=mono_now_ns();
    if (!rc) {
        /* Native reply status is frame length; signed application status stays
         * in header offset 36, allowing exact truncated-reply detection. */
        if (native_status<(long)(IRR_WIRE_HEADER_LEN+IRR_WIRE_TAG_LEN) ||
            native_status>(long)sizeof rx) rc=EPROTO;
        else rc=ipc_unpack(&resp,rx,(size_t)native_status,c->key);
        if (!rc) rc=ipc_reply_shape(&resp,type,c->nonce,req.seq);
        if (!rc && resp.status) rc=resp.status;
        if (!rc && resp.payload_len>cap) rc=EMSGSIZE;
        if (!rc) {
            if (resp.payload_len) memcpy(reply,resp.payload,resp.payload_len);
            *reply_len=resp.payload_len;
        }
    }
    client_log(c,rc==ETIMEDOUT ? "IPC_TIMEOUT" : "IPC_RETURN",type,req.seq,rc,finish-start);
done:
    pthread_mutex_unlock(&c->lock);
    return rc;
}

int ipc_register_event(ipc_client_t *c, const struct sigevent *pulse, uint64_t timeout_ns)
{
    struct sigevent event;
    size_t n;
    int rc;
    if (!c || !pulse || c->role!=IRR_ROLE_TELEMETRY || SIGEV_GET_TYPE(pulse)!=SIGEV_PULSE)
        return EINVAL;
    event=*pulse;
    if (MsgRegisterEvent(&event,c->coid)==-1) return errno;
    rc=ipc_request(c,IRR_MSG_REGISTER_EVENT,&event,sizeof event,NULL,0,&n,timeout_ns);
    if (rc) { (void)MsgUnregisterEvent(&event); return rc; }
    if (c->have_event) (void)MsgUnregisterEvent(&c->event);
    c->event=event; c->have_event=1;
    return 0;
}
