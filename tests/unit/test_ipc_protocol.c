/* Actual portable logic tests; never presented as QNX transport evidence. */
#include <errno.h>
#include <string.h>
#include "test_util.h"
#include "../../src/common/ipc_protocol.h"

static uint8_t key[IPC_KEY_LEN];
static const uint64_t now=10000000000ull;

static void unhex(uint8_t *out, const char *hex)
{
    size_t i;
    for(i=0;hex[2*i];i++) {
        unsigned v=0;
        (void)sscanf(hex+2*i,"%2x",&v); out[i]=(uint8_t)v;
    }
}

static ipc_frame_t request(uint16_t type, uint16_t role, const uint8_t *p, size_t n)
{
    ipc_frame_t f={0};
    f.type=type; f.role=role; f.run_nonce=123; f.seq=1;
    f.timestamp_ns=now; f.payload=p; f.payload_len=n;
    return f;
}

static void test_wire(void)
{
    uint8_t buf[IRR_WIRE_MAX_FRAME+1], fixture[72], bad_key[32]={0}, tag[32], expected[32];
    uint8_t vector_key[20], payload[256];
    ipc_frame_t f=request(IRR_MSG_PING,IRR_ROLE_EDGE,NULL,0), out;
    size_t n, i;
    /* RFC 4231 test case 1, not a self-generated expected digest. */
    memset(vector_key,0x0b,sizeof vector_key);
    unhex(expected,"b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    CHECK_EQ(ipc_hmac(vector_key,sizeof vector_key,"Hi There",8,tag),0);
    CHECK(memcmp(tag,expected,32)==0);
    /* Independently generated with Python struct + hmac/sha256. */
    unhex(fixture,"0002010000000000080706050403020109000000000000000a000000000000000100000000000000e0f82ec3e1f37865967bd7561fb2e102ce01a2f49c0b6f7b84500eb3a5b3d9c3");
    f.run_nonce=0x0102030405060708ull; f.seq=9; f.timestamp_ns=10;
    CHECK_EQ(ipc_pack(buf,sizeof buf,&f,key,&n),0);
    CHECK_EQ(n,sizeof fixture); CHECK(memcmp(buf,fixture,n)==0);
    CHECK_EQ(ipc_unpack(&out,buf,n,key),0);
    CHECK_EQ(out.type,f.type); CHECK_EQ(out.run_nonce,f.run_nonce); CHECK_EQ(out.seq,9);
    CHECK_EQ(ipc_unpack(&out,buf,n,bad_key),EACCES);
    for(i=0;i<n;i++) {
        buf[i]^=0x80;
        CHECK(ipc_unpack(&out,buf,n,key)!=0);
        buf[i]^=0x80;
    }
    CHECK_EQ(ipc_unpack(&out,buf,n-1,key),EPROTO);
    CHECK_EQ(ipc_unpack(&out,buf,n+1,key),EPROTO);
    CHECK_EQ(ipc_unpack(&out,buf,0,key),EPROTO);
    CHECK_EQ(ipc_pack(buf,71,&f,key,&n),EMSGSIZE);
    CHECK_EQ(n,0);
    for(i=0;i<sizeof payload;i++) payload[i]=(uint8_t)i;
    f.payload=payload; f.payload_len=sizeof payload;
    CHECK_EQ(ipc_pack(buf,sizeof buf,&f,key,&n),0); CHECK_EQ(n,328);
    CHECK_EQ(ipc_unpack(&out,buf,n,key),0); CHECK(memcmp(out.payload,payload,256)==0);
    f.payload_len=257;
    CHECK_EQ(ipc_pack(buf,sizeof buf,&f,key,&n),EMSGSIZE);
    /* Valid HMAC cannot make an unknown version or reserved flags acceptable. */
    f.payload_len=0; f.payload=NULL;
    CHECK_EQ(ipc_pack(buf,sizeof buf,&f,key,&n),0);
    buf[IRR_OFF_VERSION]=2;
    CHECK_EQ(ipc_hmac(key,32,buf,n-32,buf+n-32),0);
    CHECK_EQ(ipc_unpack(&out,buf,n,key),EPROTO);
    buf[IRR_OFF_VERSION]=1; buf[IRR_OFF_FLAGS]=1;
    CHECK_EQ(ipc_hmac(key,32,buf,n-32,buf+n-32),0);
    CHECK_EQ(ipc_unpack(&out,buf,n,key),EPROTO);
}

static void test_policy(void)
{
    uint8_t p[256]={0};
    ipc_frame_t f;
    unsigned role, type;
    for(role=1;role<=3;role++) {
        f=request(IRR_MSG_PING,(uint16_t)role,NULL,0);
        CHECK_EQ(ipc_request_shape(&f,RUN_MODE_NORMAL,32),0);
        f.type=IRR_MSG_SENSOR_REPORT; f.payload=p; f.payload_len=32;
        CHECK_EQ(ipc_request_shape(&f,RUN_MODE_NORMAL,32),role==1 ? 0 : EACCES);
        f.type=IRR_MSG_PUMP_REPORT;
        CHECK_EQ(ipc_request_shape(&f,RUN_MODE_NORMAL,32),role==1 ? 0 : EACCES);
        f.type=IRR_MSG_SAFETY_STOP_REQUEST; f.payload_len=16;
        CHECK_EQ(ipc_request_shape(&f,RUN_MODE_NORMAL,32),role==1 ? 0 : EACCES);
        f.type=IRR_MSG_GET_SNAPSHOT; f.payload=NULL; f.payload_len=0;
        CHECK_EQ(ipc_request_shape(&f,RUN_MODE_NORMAL,32),role==1 ? EACCES : 0);
        f.type=IRR_MSG_REGISTER_EVENT; f.payload=p; f.payload_len=32;
        CHECK_EQ(ipc_request_shape(&f,RUN_MODE_NORMAL,32),role==2 ? 0 : EACCES);
        for(type=518;type<=522;type++) {
            f.type=(uint16_t)type; f.payload=p; f.payload_len=type==518 ? 16 : 0;
            CHECK_EQ(ipc_request_shape(&f,RUN_MODE_NORMAL,32),EACCES);
            CHECK_EQ(ipc_request_shape(&f,RUN_MODE_RESOLUTION,32),role==3 ? 0 : EACCES);
        }
    }
    f=request(IRR_MSG_PING,IRR_ROLE_EDGE,NULL,0);
    f.payload_len=1; CHECK_EQ(ipc_request_shape(&f,RUN_MODE_NORMAL,32),EPROTO);
    f.payload_len=0; f.status=1; CHECK_EQ(ipc_request_shape(&f,RUN_MODE_NORMAL,32),EPROTO);
    f.status=0; f.type=511; CHECK_EQ(ipc_request_shape(&f,RUN_MODE_NORMAL,32),EPROTO);
    f.type=IRR_MSG_PING; f.role=4; CHECK_EQ(ipc_request_shape(&f,RUN_MODE_NORMAL,32),EPROTO);
    f.role=1;
    CHECK_EQ(ipc_request_fresh(&f,123,now),0);
    CHECK_EQ(ipc_request_fresh(&f,124,now),EACCES);
    f.timestamp_ns=now-IRR_REQ_MAX_AGE_NS;
    CHECK_EQ(ipc_request_fresh(&f,123,now),0);
    f.timestamp_ns--; CHECK_EQ(ipc_request_fresh(&f,123,now),ETIMEDOUT);
    f.timestamp_ns=now+IRR_REQ_MAX_FUTURE_NS;
    CHECK_EQ(ipc_request_fresh(&f,123,now),0);
    f.timestamp_ns++; CHECK_EQ(ipc_request_fresh(&f,123,now),ETIMEDOUT);
    f.timestamp_ns=UINT64_MAX; CHECK_EQ(ipc_request_fresh(&f,123,now),ETIMEDOUT);
    f=request(IRR_MSG_GET_SNAPSHOT,IRR_ROLE_BROKER,p,72);
    CHECK_EQ(ipc_reply_shape(&f,f.type,123,1),0);
    ipc_put32(p,2); CHECK_EQ(ipc_reply_shape(&f,f.type,123,1),EPROTO);
    ipc_put32(p,0); p[8]=1; CHECK_EQ(ipc_reply_shape(&f,f.type,123,1),EPROTO);
    p[8]=0;
    CHECK_EQ(ipc_reply_shape(&f,f.type,123,2),EPROTO);
    f.role=1; CHECK_EQ(ipc_reply_shape(&f,f.type,123,1),EPROTO);
    f.role=4; f.status=EACCES; CHECK_EQ(ipc_reply_shape(&f,f.type,123,1),EPROTO);
    f.payload_len=0; CHECK_EQ(ipc_reply_shape(&f,f.type,123,1),0);
}

static void test_store(void)
{
    ipc_store_t s={0}, before;
    uint8_t p[32]={0}, output[256];
    size_t n=0;
    ipc_frame_t f=request(IRR_MSG_GET_SNAPSHOT,IRR_ROLE_TELEMETRY,NULL,0);
    CHECK_EQ(ipc_store_request(&s,&f,now,350,output,&n),0);
    CHECK_EQ(n,72); CHECK_EQ(ipc_get32(output),0); CHECK_EQ(ipc_get32(output+4),0);
    ipc_put64(p,7); ipc_put64(p+8,now-100000000); ipc_put64(p+16,now-100000000);
    ipc_put16(p+24,1900); ipc_put16(p+26,4500); ipc_put16(p+28,(uint16_t)-123);
    ipc_put16(p+30,SENSOR_Q_VALID);
    f=request(IRR_MSG_SENSOR_REPORT,IRR_ROLE_EDGE,p,32);
    CHECK_EQ(ipc_store_request(&s,&f,now,350,output,&n),0);
    before=s;
    CHECK_EQ(ipc_store_request(&s,&f,now,350,output,&n),EALREADY);
    CHECK(memcmp(&s,&before,sizeof s)==0);
    f.seq=2; ipc_put16(p+24,10001);
    CHECK_EQ(ipc_store_request(&s,&f,now,350,output,&n),EINVAL);
    CHECK(memcmp(&s,&before,sizeof s)==0);
    ipc_put16(p+24,1900); ipc_put64(p+16,now+1);
    CHECK_EQ(ipc_store_request(&s,&f,now,350,output,&n),EINVAL);
    CHECK(memcmp(&s,&before,sizeof s)==0);
    /* A valid report with old data may be cached; it must preserve its original
     * timestamp. Staleness is displayed/evaluated, never refreshed by a query. */
    ipc_put64(p+16,now-100000000);
    CHECK_EQ(ipc_store_request(&s,&f,now,350,output,&n),0);
    memset(p,0,32); ipc_put64(p+8,now); /* boot OFF uses transition seq 0 */
    f=request(IRR_MSG_PUMP_REPORT,IRR_ROLE_EDGE,p,32); f.seq=3;
    CHECK_EQ(ipc_store_request(&s,&f,now,350,output,&n),0);
    f=request(IRR_MSG_GET_SNAPSHOT,IRR_ROLE_TELEMETRY,NULL,0); f.seq=2;
    CHECK_EQ(ipc_store_request(&s,&f,now,350,output,&n),0);
    CHECK_EQ(ipc_get32(output),1); CHECK_EQ(ipc_get32(output+4),1);
    CHECK_EQ(ipc_get16(output+8+24),1900);
    CHECK_EQ(ipc_get64(output+8+16),now-100000000);
    CHECK_EQ(ipc_get16(output+40+26),PUMP_OFF);
    before=s;
    f=request(IRR_MSG_PUMP_REPORT,IRR_ROLE_EDGE,p,32); f.seq=4;
    ipc_put16(p+26,PUMP_ON); ipc_put16(p+30,PUMP_F_LATCHED);
    CHECK_EQ(ipc_store_request(&s,&f,now,350,output,&n),EINVAL);
    CHECK(memcmp(&s,&before,sizeof s)==0);
    memset(p,0,32); ipc_put64(p,now-1); ipc_put64(p+8,now-350000001);
    f=request(IRR_MSG_SAFETY_STOP_REQUEST,IRR_ROLE_EDGE,p,16); f.seq=4;
    CHECK_EQ(ipc_store_request(&s,&f,now,350,output,&n),0);
    CHECK(memcmp(s.pump,before.pump,32)==0); /* ack cannot control the pump */
    f=request(IRR_MSG_TEST_ARM_CONTENTION,IRR_ROLE_TEST_HARNESS,p,16);
    CHECK_EQ(ipc_store_request(&s,&f,now,350,output,&n),ENOTSUP);
}

int main(void)
{
    unsigned i;
    for(i=0;i<IPC_KEY_LEN;i++) key[i]=(uint8_t)i;
    test_wire(); test_policy(); test_store();
    TEST_MAIN_END("test_ipc_protocol");
}
