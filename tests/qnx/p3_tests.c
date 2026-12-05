/* Run against the real broker in an isolated P3 test run, without live edge or
 * telemetry processes competing for the single logical sender of each role.
 * Set IRR_P3_CONFIG, IRR_P3_RUN_ID, IRR_P3_MODE to match that broker. */
#include "qnx_tests.h"
#ifdef __QNX__
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include "irrigation/ipc.h"
#include "irrigation/rt.h"
#include "../../src/common/ipc_native.h"
#include "../../src/common/ipc_protocol.h"

static int configuration(run_config_t *cfg, char *out, size_t cap)
{
    const char *path=getenv("IRR_P3_CONFIG"), *id=getenv("IRR_P3_RUN_ID"), *mode=getenv("IRR_P3_MODE");
    char *args[]={"p3_tests","--config",(char *)path,"--run-id",(char *)id,"--mode",(char *)mode};
    if (!path || !id || !mode) {
        snprintf(out,cap,"set IRR_P3_CONFIG/IRR_P3_RUN_ID/IRR_P3_MODE; start matching P3 broker first");
        return ENOENT;
    }
    return config_from_args(cfg,7,args,out,cap);
}

static qt_verdict_t exchange(char *out, size_t cap)
{
    run_config_t cfg;
    ipc_client_t *edge=NULL, *telemetry=NULL;
    uint8_t sensor[32]={0}, pump[32]={0}, reply[72];
    uint64_t now;
    size_t n=0;
    int rc=configuration(&cfg,out,cap);
    if (rc) return QT_BLOCKED;
    rc=ipc_open(&edge,IRR_ROLE_EDGE,&cfg);
    if (!rc) rc=ipc_open(&telemetry,IRR_ROLE_TELEMETRY,&cfg);
    now=mono_now_ns();
    ipc_put64(sensor,now); ipc_put64(sensor+8,now); ipc_put64(sensor+16,now);
    ipc_put16(sensor+24,1900); ipc_put16(sensor+26,4500);
    ipc_put16(sensor+28,2800); ipc_put16(sensor+30,SENSOR_Q_VALID);
    ipc_put64(pump,now); ipc_put64(pump+8,now); ipc_put64(pump+16,now);
    ipc_put16(pump+24,1900); ipc_put16(pump+26,PUMP_ON);
    ipc_put16(pump+28,REASON_DRY); ipc_put16(pump+30,PUMP_F_EVER_VALID);
    if (!rc) rc=ipc_request(edge,IRR_MSG_PING,NULL,0,NULL,0,&n,30000000);
    if (!rc) rc=ipc_request(edge,IRR_MSG_SENSOR_REPORT,sensor,32,NULL,0,&n,30000000);
    if (!rc) rc=ipc_request(edge,IRR_MSG_PUMP_REPORT,pump,32,NULL,0,&n,30000000);
    if (!rc) rc=ipc_request(telemetry,IRR_MSG_GET_SNAPSHOT,NULL,0,reply,sizeof reply,&n,30000000);
    if (!rc && (n!=72 || ipc_get32(reply)!=1 || ipc_get32(reply+4)!=1 ||
                memcmp(reply+8,sensor,32) || memcmp(reply+40,pump,32))) rc=EPROTO;
    ipc_close(telemetry); ipc_close(edge);
    snprintf(out,cap,"authenticated native PING/report/snapshot rc=%d reply_len=%u",rc,(unsigned)n);
    return rc ? QT_FAIL : QT_PASS;
}

static qt_verdict_t hmac_vector(char *out, size_t cap)
{
    static const uint8_t expected[32]={
        0xb0,0x34,0x4c,0x61,0xd8,0xdb,0x38,0x53,0x5c,0xa8,0xaf,0xce,0xaf,0x0b,0xf1,0x2b,
        0x88,0x1d,0xc2,0x00,0xc9,0x83,0x3d,0xa7,0x26,0xe9,0x37,0x6c,0x2e,0x32,0xcf,0xf7};
    uint8_t key[20], actual[32];
    int rc;
    memset(key,0x0b,sizeof key);
    rc=ipc_hmac(key,sizeof key,"Hi There",8,actual);
    if (!rc && memcmp(actual,expected,32)) rc=EIO;
    snprintf(out,cap,"QNX libcrypto RFC4231 case1 rc=%d",rc);
    return rc ? QT_FAIL : QT_PASS;
}

static int raw_send(int coid, const uint8_t *tx, size_t len, const uint8_t key[32],
                    uint16_t type, uint64_t nonce, uint64_t seq)
{
    uint8_t rx[IRR_WIRE_MAX_FRAME]={0};
    ipc_frame_t f;
    uint64_t to=30000000;
    long n;
    int rc;
    if (TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_SEND|_NTO_TIMEOUT_REPLY,NULL,&to,NULL)==-1)
        return errno;
    n=MsgSend(coid,tx,len,rx,sizeof rx);
    rc=n==-1 ? errno : 0;
    (void)TimerTimeout(CLOCK_MONOTONIC,0,NULL,NULL,NULL);
    if (rc) return rc;
    if (n<72 || n>(long)sizeof rx) return EPROTO;
    rc=ipc_unpack(&f,rx,(size_t)n,key);
    if (!rc) rc=ipc_reply_shape(&f,type,nonce,seq);
    return rc ? rc : f.status;
}

static qt_verdict_t rejection(char *out, size_t cap)
{
    run_config_t cfg;
    ipc_frame_t f={0};
    uint8_t key[32], tx[IRR_WIRE_MAX_FRAME+1], p[32]={0};
    size_t len;
    int coid=-1, rc=configuration(&cfg,out,cap), failures=0;
    uint64_t to=30000000;
    if (rc) return QT_BLOCKED;
    rc=ipc_load_key(&cfg,IRR_ROLE_EDGE,key);
    if (rc) { snprintf(out,cap,"EDGE key unavailable rc=%d",rc); return QT_BLOCKED; }
    if (TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_SEND|_NTO_TIMEOUT_REPLY,NULL,&to,NULL)==-1)
        return QT_FAIL;
    coid=name_open(IRR_BROKER_NAME,0);
    rc=coid==-1 ? errno : 0;
    (void)TimerTimeout(CLOCK_MONOTONIC,0,NULL,NULL,NULL);
    if (rc) { snprintf(out,cap,"broker unavailable rc=%d",rc); return QT_BLOCKED; }
    f.type=IRR_MSG_PING; f.role=IRR_ROLE_EDGE; f.run_nonce=cfg.run_nonce;
    f.seq=mono_now_ns(); f.timestamp_ns=f.seq;
    if (ipc_pack(tx,sizeof tx,&f,key,&len)) { name_close(coid); return QT_FAIL; }
    if (raw_send(coid,tx,len,key,f.type,f.run_nonce,f.seq)!=0) failures++;
    if (raw_send(coid,tx,len,key,f.type,f.run_nonce,f.seq)!=EALREADY) failures++;
    tx[len-1]^=1;
    if (raw_send(coid,tx,len,key,f.type,f.run_nonce,f.seq)!=EACCES) failures++;
    tx[len-1]^=1;
    if (raw_send(coid,tx,len-1,key,f.type,f.run_nonce,f.seq)!=EPROTO) failures++;
    f.seq++; f.timestamp_ns=mono_now_ns()-IRR_REQ_MAX_AGE_NS-100000000;
    (void)ipc_pack(tx,sizeof tx,&f,key,&len);
    if (raw_send(coid,tx,len,key,f.type,f.run_nonce,f.seq)!=ETIMEDOUT) failures++;
    f.seq++; f.timestamp_ns=mono_now_ns(); f.run_nonce=cfg.run_nonce^1;
    (void)ipc_pack(tx,sizeof tx,&f,key,&len);
    if (raw_send(coid,tx,len,key,f.type,f.run_nonce,f.seq)!=EACCES) failures++;
    f.seq++; f.run_nonce=cfg.run_nonce; f.type=IRR_MSG_GET_SNAPSHOT;
    (void)ipc_pack(tx,sizeof tx,&f,key,&len);
    if (raw_send(coid,tx,len,key,f.type,f.run_nonce,f.seq)!=EACCES) failures++;
    f.seq++; f.type=IRR_MSG_SENSOR_REPORT; f.payload=p; f.payload_len=32;
    (void)ipc_pack(tx,sizeof tx,&f,key,&len);
    if (raw_send(coid,tx,len,key,f.type,f.run_nonce,f.seq)!=EINVAL) failures++;
    name_close(coid);
    memset(key,0,sizeof key);
    snprintf(out,cap,"native replay/tamper/truncation/expiry/nonce/permission/range failures=%d",failures);
    return failures ? QT_FAIL : QT_PASS;
}

static qt_verdict_t event_delivery(char *out, size_t cap)
{
    run_config_t cfg;
    ipc_client_t *telemetry=NULL,*test=NULL;
    struct sigevent event;
    struct _pulse pulse;
    uint8_t reply[72];
    size_t n;
    uint64_t timeout=200000000;
    int chid=-1,coid=-1,rc=configuration(&cfg,out,cap);
    if (rc) return QT_BLOCKED;
    if (cfg.mode==RUN_MODE_NORMAL) {
        snprintf(out,cap,"use a test-mode broker; TEST_TRIGGER_EVENT disabled in normal");
        return QT_BLOCKED;
    }
    chid=ChannelCreate(0);
    if (chid==-1) rc=errno;
    if (!rc) { coid=ConnectAttach(0,0,chid,_NTO_SIDE_CHANNEL,0); if(coid==-1) rc=errno; }
    if (!rc) rc=ipc_open(&telemetry,IRR_ROLE_TELEMETRY,&cfg);
    if (!rc) rc=ipc_open(&test,IRR_ROLE_TEST_HARNESS,&cfg);
    memset(&event,0,sizeof event);
    SIGEV_PULSE_INIT(&event,coid,IRR_PRIO_TELEMETRY,IRR_PULSE_CODE(IRR_PULSE_OFS_SAFETY),0);
    if (!rc) rc=ipc_register_event(telemetry,&event,30000000);
    /* Exercise the saved rcvid after acknowledgement and a subsequent request. */
    if (!rc) rc=ipc_request(telemetry,IRR_MSG_GET_SNAPSHOT,NULL,0,reply,sizeof reply,&n,30000000);
    if (!rc) rc=ipc_request(test,IRR_MSG_TEST_TRIGGER_EVENT,NULL,0,NULL,0,&n,30000000);
    if (!rc && TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_RECEIVE,NULL,&timeout,NULL)==-1) rc=errno;
    if (!rc && MsgReceivePulse(chid,&pulse,sizeof pulse,NULL)==-1) rc=errno;
    if (!rc && pulse.code!=IRR_PULSE_CODE(IRR_PULSE_OFS_SAFETY)) rc=EPROTO;
    (void)TimerTimeout(CLOCK_MONOTONIC,0,NULL,NULL,NULL);
    ipc_close(test); ipc_close(telemetry);
    if(coid!=-1) ConnectDetach(coid);
    if(chid!=-1) ChannelDestroy(chid);
    snprintf(out,cap,"MsgRegisterEvent/MsgDeliverEvent after ACK and subsequent query rc=%d",rc);
    return rc ? QT_FAIL : QT_PASS;
}

static qt_verdict_t reconnect(char *out, size_t cap)
{
    run_config_t cfg;
    size_t n;
    int i, rc=configuration(&cfg,out,cap);
    if (rc) return QT_BLOCKED;
    for(i=0;i<3 && !rc;i++) {
        ipc_client_t *client=NULL;
        rc=ipc_open(&client,IRR_ROLE_EDGE,&cfg);
        if (!rc) rc=ipc_request(client,IRR_MSG_PING,NULL,0,NULL,0,&n,30000000);
        ipc_close(client);
    }
    snprintf(out,cap,"three native disconnect/reconnect cycles rc=%d",rc);
    return rc ? QT_FAIL : QT_PASS;
}

extern qt_verdict_t p3_timeout_send(char *,size_t);
extern qt_verdict_t p3_timeout_reply(char *,size_t);
extern qt_verdict_t p3_timeout_signal(char *,size_t);
extern qt_verdict_t p3_security_matrix(char *,size_t);
extern qt_verdict_t p3_event_cleanup(char *,size_t);

static const qt_case_t cases[]={
    {"T10","authenticated native IPC and cached snapshots",exchange},
    {"T11-HMAC","target HMAC known vector",hmac_vector},
    {"T11-T12","native rejection paths",rejection},
    {"T11-T12-EXTRA","native wrong-key and extended matrix; no state mutation",p3_security_matrix},
    {"T13","registered event after acknowledgement",event_delivery},
    {"T14","disconnect/reconnect cleanup",reconnect},
    {"T14-EVENT","no stale subscription or duplicate registration delivery",p3_event_cleanup},
    {"T15-SEND","SEND timeout and channel recovery",p3_timeout_send},
    {"T15-REPLY","REPLY timeout; unblock; duplicate and late reply",p3_timeout_reply},
    {"T15-EINTR","signal cancellation preserves EINTR and recovery",p3_timeout_signal},
};
const qt_suite_t p3_suite={"p3",cases,sizeof cases/sizeof cases[0]};
#endif
