/* Remaining P3 native security/state and event-lifetime acceptance checks. */
#include "qnx_tests.h"
#ifdef __QNX__
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/crypto.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include "irrigation/rt.h"
#include "../../src/common/ipc_native.h"
#include "../../src/common/ipc_protocol.h"

static int config(run_config_t *cfg,char *out,size_t cap)
{
    char *path=getenv("IRR_P3_CONFIG"),*run=getenv("IRR_P3_RUN_ID"),*mode=getenv("IRR_P3_MODE");
    char *args[]={"security","--config",path,"--run-id",run,"--mode",mode};
    if (!path || !run || !mode) { snprintf(out,cap,"missing native P3 environment"); return ENOENT; }
    return config_from_args(cfg,7,args,out,cap);
}
static int send_frame(int coid,const uint8_t *tx,size_t len,const uint8_t *key,const ipc_frame_t *request)
{
    uint8_t reply[IRR_WIRE_MAX_FRAME]; ipc_frame_t response; uint64_t to=30*IRR_NS_PER_MS;
    int rc; long n;
    if (TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_SEND|_NTO_TIMEOUT_REPLY,NULL,&to,NULL)==-1) return errno;
    n=MsgSend(coid,tx,len,reply,sizeof reply); rc=n<0 ? errno:0;
    TimerTimeout(CLOCK_MONOTONIC,0,NULL,NULL,NULL);
    if (rc) return rc;
    if (n<72 || n>(long)sizeof reply) return EPROTO;
    rc=ipc_unpack(&response,reply,(size_t)n,key);
    if (!rc) rc=ipc_reply_shape(&response,request->type,request->run_nonce,request->seq);
    return rc ? rc:response.status;
}

qt_verdict_t p3_security_matrix(char *out,size_t cap)
{
    run_config_t cfg; ipc_client_t *observer=NULL; ipc_frame_t f={0};
    uint8_t keys[4][32]={{0}},tx[IRR_WIRE_MAX_FRAME+1],payload[32]={0},before[72],after[72];
    int coid=-1,rc=config(&cfg,out,cap),failures=0,cases=0; size_t len=0,n=0;
    uint64_t to=30*IRR_NS_PER_MS;
    if (rc) return QT_BLOCKED;
    for(unsigned role=1;role<=3 && !rc;role++) rc=ipc_load_key(&cfg,(uint16_t)role,keys[role]);
    if (!rc) rc=ipc_open(&observer,IRR_ROLE_TEST_HARNESS,&cfg);
    if (!rc) rc=ipc_request(observer,IRR_MSG_GET_SNAPSHOT,NULL,0,before,sizeof before,&n,to);
    if (!rc && n!=72) rc=EPROTO;
    if (!rc) {
        TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_SEND|_NTO_TIMEOUT_REPLY,NULL,&to,NULL);
        coid=name_open(IRR_BROKER_NAME,0); if(coid<0) rc=errno;
        TimerTimeout(CLOCK_MONOTONIC,0,NULL,NULL,NULL);
    }
    if (rc) goto done;
    f.type=IRR_MSG_PING;f.role=IRR_ROLE_EDGE;f.seq=mono_now_ns();f.timestamp_ns=f.seq;f.run_nonce=cfg.run_nonce;
#define PACK(key) do { if (ipc_pack(tx,sizeof tx,&f,(key),&len)) { rc=EPROTO; goto done; } } while(0)
#define EXPECT(code) do { cases++; if(send_frame(coid,tx,len,keys[f.role],&f)!=(code)) failures++; f.seq++; f.timestamp_ns=mono_now_ns(); } while(0)
    PACK(keys[1]); EXPECT(0); /* bind the real connection to EDGE */
    PACK(keys[2]); EXPECT(EACCES); /* TELEMETRY key cannot authenticate EDGE */
    PACK(keys[1]);tx[IRR_OFF_VERSION]=2;
    ipc_hmac(keys[1],32,tx,len-32,tx+len-32);EXPECT(EPROTO);
    PACK(keys[1]);ipc_put16(tx+IRR_OFF_FLAGS,1);
    ipc_hmac(keys[1],32,tx,len-32,tx+len-32);EXPECT(EPROTO);
    PACK(keys[1]);ipc_put32(tx+IRR_OFF_PAYLOAD_LEN,1);
    ipc_hmac(keys[1],32,tx,len-32,tx+len-32);EXPECT(EPROTO);
    PACK(keys[1]);memset(tx+len,0,sizeof tx-len);len=sizeof tx;EXPECT(EPROTO);
    f.timestamp_ns=mono_now_ns()+IRR_REQ_MAX_FUTURE_NS+500*IRR_NS_PER_MS;
    PACK(keys[1]);EXPECT(ETIMEDOUT);
    f.role=IRR_ROLE_TELEMETRY;PACK(keys[2]);EXPECT(EACCES); /* authenticated role switch on EDGE connection */
    f.role=IRR_ROLE_EDGE;f.type=IRR_MSG_TEST_ARM_CONTENTION;f.payload=payload;f.payload_len=16;
    PACK(keys[1]);EXPECT(EACCES);
    f.type=IRR_MSG_SENSOR_REPORT;f.payload_len=32;
    ipc_put64(payload,mono_now_ns());ipc_put64(payload+8,mono_now_ns());ipc_put64(payload+16,ipc_get64(payload+8));
    ipc_put16(payload+24,10001);ipc_put16(payload+26,4500);ipc_put16(payload+28,2800);ipc_put16(payload+30,SENSOR_Q_VALID);
    PACK(keys[1]);EXPECT(EINVAL);
    ipc_put16(payload+24,1900);ipc_put16(payload+28,11000);PACK(keys[1]);EXPECT(EINVAL);
    ipc_put16(payload+28,2800);ipc_put16(payload+30,SENSOR_Q_VALID|SENSOR_Q_STALE);PACK(keys[1]);EXPECT(EINVAL);
    f.type=IRR_MSG_PUMP_REPORT;memset(payload,0,sizeof payload);
    ipc_put64(payload,mono_now_ns());ipc_put64(payload+8,mono_now_ns());ipc_put64(payload+16,ipc_get64(payload+8));
    ipc_put16(payload+24,1900);ipc_put16(payload+26,3);PACK(keys[1]);EXPECT(EINVAL);
    ipc_put16(payload+26,PUMP_ON);ipc_put16(payload+30,PUMP_F_LATCHED);PACK(keys[1]);EXPECT(EINVAL);
    rc=ipc_request(observer,IRR_MSG_GET_SNAPSHOT,NULL,0,after,sizeof after,&n,to);
    cases++;
    if (rc || n!=72 || memcmp(before,after,72)) failures++;
done:
    if(coid>=0)name_close(coid);
    ipc_close(observer);OPENSSL_cleanse(keys,sizeof keys);
    snprintf(out,cap,"native extended matrix cases=%d failures=%d setup_rc=%d; wrong-key/version/flags/size/future/role/range; snapshot unchanged",cases,failures,rc);
    return rc || failures ? QT_FAIL:QT_PASS;
#undef PACK
#undef EXPECT
}

static int channel(int *chid,int *coid)
{
    *chid=ChannelCreate(_NTO_CHF_FIXED_PRIORITY);if(*chid<0)return errno;
    *coid=ConnectAttach(0,0,*chid,_NTO_SIDE_CHANNEL,0);return *coid<0 ? errno:0;
}
static int receive_pulse(int chid,int expected)
{
    struct _pulse pulse;uint64_t to=expected ? 200*IRR_NS_PER_MS:30*IRR_NS_PER_MS;int rc;
    TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_RECEIVE,NULL,&to,NULL);
    rc=MsgReceivePulse(chid,&pulse,sizeof pulse,NULL);rc=rc<0 ? errno:0;
    TimerTimeout(CLOCK_MONOTONIC,0,NULL,NULL,NULL);
    if (!expected)return rc==ETIMEDOUT ? 0:EPROTO;
    return rc ? rc:(pulse.code==IRR_PULSE_CODE(IRR_PULSE_OFS_SAFETY) ? 0:EPROTO);
}
qt_verdict_t p3_event_cleanup(char *out,size_t cap)
{
    run_config_t cfg;ipc_client_t *test=NULL;int rc=config(&cfg,out,cap),cycles=0;size_t n=0;
    if(rc)return QT_BLOCKED;
    rc=ipc_open(&test,IRR_ROLE_TEST_HARNESS,&cfg);
    for(int i=0;i<3 && !rc;i++) {
        ipc_client_t *old=NULL,*fresh=NULL;struct sigevent event={0};
        int old_ch=-1,old_coid=-1,new_ch=-1,new_coid=-1;
        rc=channel(&old_ch,&old_coid);if(!rc)rc=channel(&new_ch,&new_coid);
        if(!rc)rc=ipc_open(&old,IRR_ROLE_TELEMETRY,&cfg);
        SIGEV_PULSE_INIT(&event,old_coid,IRR_PRIO_TELEMETRY,IRR_PULSE_CODE(IRR_PULSE_OFS_SAFETY),0);
        if(!rc)rc=ipc_register_event(old,&event,30*IRR_NS_PER_MS);
        ipc_close(old);old=NULL; /* keep the old receive channel alive */
        if(!rc)rc=ipc_open(&fresh,IRR_ROLE_TELEMETRY,&cfg);
        memset(&event,0,sizeof event);SIGEV_PULSE_INIT(&event,new_coid,IRR_PRIO_TELEMETRY,IRR_PULSE_CODE(IRR_PULSE_OFS_SAFETY),0);
        if(!rc)rc=ipc_register_event(fresh,&event,30*IRR_NS_PER_MS);
        if(!rc)rc=ipc_register_event(fresh,&event,30*IRR_NS_PER_MS); /* replace registration, never duplicate it */
        if(!rc)rc=ipc_request(test,IRR_MSG_TEST_TRIGGER_EVENT,NULL,0,NULL,0,&n,30*IRR_NS_PER_MS);
        if(!rc)rc=receive_pulse(new_ch,1);
        if(!rc)rc=receive_pulse(new_ch,0);
        if(!rc)rc=receive_pulse(old_ch,0);
        ipc_close(fresh);fresh=NULL;
        if(!rc)rc=ipc_request(test,IRR_MSG_TEST_TRIGGER_EVENT,NULL,0,NULL,0,&n,30*IRR_NS_PER_MS);
        if(!rc)rc=receive_pulse(new_ch,0);
        if(!rc)cycles++;
        ipc_close(old);ipc_close(fresh);
        if(old_coid>=0)ConnectDetach(old_coid);
        if(new_coid>=0)ConnectDetach(new_coid);
        if(old_ch>=0)ChannelDestroy(old_ch);
        if(new_ch>=0)ChannelDestroy(new_ch);
    }
    ipc_close(test);
    snprintf(out,cap,"native cycles=%d rc=%d; old channels receive no stale events; replacement delivers exactly once; post-close no delivery",cycles,rc);
    return rc ? QT_FAIL:QT_PASS;
}
#endif
