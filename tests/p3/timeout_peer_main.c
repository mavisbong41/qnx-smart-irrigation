/* Controlled real QNX peer: deliberate native receive/reply stalls. This is
 * test infrastructure, not an alternative irrigation broker or fabricated data. */
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <openssl/crypto.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include "irrigation/rt.h"
#include "../../src/common/ipc_native.h"
#include "../../src/common/ipc_protocol.h"
#include "timeout_fixture.h"

static int report(t15_record_t *r, unsigned kind)
{
    ssize_t n;
    r->magic=T15_MAGIC; r->kind=kind;
    do { n=write(STDOUT_FILENO,r,sizeof *r); } while(n<0 && errno==EINTR);
    return n==(ssize_t)sizeof *r ? 0 : EIO;
}

static int control(int timeout_ms, char *command)
{
    struct pollfd fd={STDIN_FILENO,POLLIN,0};
    int rc;
    do { rc=poll(&fd,1,timeout_ms); } while(rc<0 && errno==EINTR);
    if (!rc) return ETIMEDOUT;
    if (rc<0) return errno;
    if (!(fd.revents&POLLIN)) return EPIPE;
    return read(STDIN_FILENO,command,1)==1 ? 0 : EPIPE;
}

int main(int argc, char **argv)
{
    run_config_t cfg;
    name_attach_t *att=NULL;
    uint8_t key[IPC_KEY_LEN]={0}, response[IRR_WIRE_MAX_FRAME];
    t15_record_t stats={0};
    rcvid_t held=0;
    size_t response_len=0;
    int rc=0, scenario, armed=1;
    char error[128];
    uint64_t end;
    char *args[]={"peer","--config",NULL,"--run-id",NULL,"--mode",NULL};
    if (argc!=6 || strncmp(argv[1],IPC_TIMEOUT_PEER_PREFIX,strlen(IPC_TIMEOUT_PEER_PREFIX))) return 2;
    args[2]=argv[2]; args[4]=argv[3]; args[6]=argv[4];
    scenario=atoi(argv[5]); /* 0 SEND, 1 REPLY timeout, 2 signal cancellation */
    if (scenario<0 || scenario>2) return 2;
    rc=config_from_args(&cfg,7,args,error,sizeof error);
    if (!rc && cfg.mode==RUN_MODE_NORMAL) rc=EACCES;
    if (!rc) rc=ipc_load_key(&cfg,IRR_ROLE_TEST_HARNESS,key);
    if (!rc) rc=rt_set_self(IRR_PRIO_BROKER);
    if (!rc) { att=name_attach(NULL,argv[1],0); if (!att) rc=errno; }
    /* Hard external fail-safe if the fixture/client synchronization is broken. */
    alarm(4);
    stats.error=rc;
    if (report(&stats,rc ? T15_FINAL : T15_READY)) rc=EIO;
    end=mono_now_ns()+3000*IRR_NS_PER_MS;
    while (!rc && mono_now_ns()<end) {
        char cmd;
        int cr=control(0,&cmd);
        if (!cr) {
            if (cmd=='Q') break;
            if (cmd!='H' || scenario!=0) { rc=EPROTO; break; }
            if (report(&stats,T15_HOLDING)) { rc=EIO; break; }
            /* No MsgReceive while gated, guaranteeing a SEND-blocked client. */
            cr=control(2000,&cmd);
            if (cr || cmd!='R') { rc=cr ? cr : EPROTO; break; }
            if (report(&stats,T15_RESUMED)) { rc=EIO; break; }
        } else if (cr!=ETIMEDOUT) { rc=cr; break; }
        {
            union { struct _pulse pulse; uint8_t raw[IRR_WIRE_MAX_FRAME]; uint16_t type; } rx;
            struct _msg_info info;
            ipc_frame_t f;
            uint64_t to=5*IRR_NS_PER_MS;
            rcvid_t id;
            if (TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_RECEIVE,NULL,&to,NULL)==-1) { rc=errno; break; }
            id=MsgReceive(att->chid,&rx,sizeof rx,&info);
            if (id==-1) { if(errno==ETIMEDOUT || errno==EINTR) continue; rc=errno; break; }
            if (!id) {
                if (rx.pulse.code==_PULSE_CODE_DISCONNECT) { ConnectDetach(rx.pulse.scoid); continue; }
                if (rx.pulse.code==_PULSE_CODE_UNBLOCK && held &&
                    (rcvid_t)rx.pulse.value.sival_long==held) {
                    rc=ipc_cancel_unblock(&rx.pulse); /* exact production handler */
                    if (rc) break;
                    stats.cancelled++;
                    stats.pending_rcvid=(uint64_t)held;
                    stats.stale_rc=ipc_cancel_unblock(&rx.pulse);
                    /* Parent waits for this record before issuing another RPC,
                     * so no newer request can reuse the cancelled receive ID. */
                    errno=0;
                    stats.late_ret=MsgReply(held,(long)response_len,response,response_len);
                    stats.late_errno=errno;
                    held=0;
                    if (report(&stats,T15_CANCELLED)) { rc=EIO; break; }
                }
                continue;
            }
            if (info.msglen>=2 && rx.type==_IO_CONNECT) { MsgReply(id,0,NULL,0); continue; }
            if (info.srcmsglen<72 || info.srcmsglen>IRR_WIRE_MAX_FRAME || info.msglen!=info.srcmsglen) {
                MsgError(id,EPROTO); rc=EPROTO; break;
            }
            rc=ipc_unpack(&f,rx.raw,(size_t)info.srcmsglen,key);
            if (!rc) rc=ipc_request_shape(&f,cfg.mode,sizeof(struct sigevent));
            if (!rc) rc=ipc_request_fresh(&f,cfg.run_nonce,mono_now_ns());
            if (!rc && (f.type!=IRR_MSG_PING || f.role!=IRR_ROLE_TEST_HARNESS)) rc=EACCES;
            if (rc) { MsgError(id,rc); break; }
            stats.received++;
            f.role=IRR_ROLE_BROKER; f.timestamp_ns=mono_now_ns();
            rc=ipc_pack(response,sizeof response,&f,key,&response_len);
            if (rc) { MsgError(id,rc); break; }
            if (scenario!=0 && armed) {
                armed=0; held=id;
                if (scenario==2 && kill(info.pid,SIGUSR1)==-1) { rc=errno; break; }
                /* Keep receiving so the real UNBLOCK pulse can be serviced. */
            } else if (MsgReply(id,(long)response_len,response,response_len)==-1) { rc=errno; break; }
        }
    }
    if (held) (void)MsgError(held,ECANCELED);
    if (att) name_detach(att,0);
    OPENSSL_cleanse(key,sizeof key);
    stats.error=rc;
    (void)report(&stats,T15_FINAL);
    return rc ? 1 : 0;
}
