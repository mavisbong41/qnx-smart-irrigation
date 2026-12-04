/* Portable wire/authentication/policy logic. Host tests are NOT native IPC proof. */
#include <errno.h>
#include <limits.h>
#include <string.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include "ipc_protocol.h"

uint16_t ipc_get16(const uint8_t *p)
{ return (uint16_t)((uint16_t)p[0] | (uint16_t)p[1] << 8); }
uint32_t ipc_get32(const uint8_t *p)
{ return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24; }
uint64_t ipc_get64(const uint8_t *p)
{ return (uint64_t)ipc_get32(p) | (uint64_t)ipc_get32(p+4)<<32; }
void ipc_put16(uint8_t *p, uint16_t v)
{ p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); }
void ipc_put32(uint8_t *p, uint32_t v)
{ unsigned i; for(i=0;i<4;i++) p[i]=(uint8_t)(v>>(8*i)); }
void ipc_put64(uint8_t *p, uint64_t v)
{ ipc_put32(p,(uint32_t)v); ipc_put32(p+4,(uint32_t)(v>>32)); }

int ipc_hmac(const uint8_t *key, size_t key_len, const void *data, size_t len,
             uint8_t tag[IRR_WIRE_TAG_LEN])
{
    unsigned n=0;
    if (!key || !tag || (!data && len) || key_len>INT_MAX) return EINVAL;
    if (!HMAC(EVP_sha256(),key,(int)key_len,data,len,tag,&n) || n!=IRR_WIRE_TAG_LEN)
        return EIO;
    return 0;
}

int ipc_pack(uint8_t *dst, size_t cap, const ipc_frame_t *f,
             const uint8_t key[IPC_KEY_LEN], size_t *written)
{
    size_t n;
    int rc;
    if (written) *written=0;
    if (!dst || !f || !key || !written || (!f->payload && f->payload_len)) return EINVAL;
    if (f->payload_len>IRR_WIRE_MAX_PAYLOAD) return EMSGSIZE;
    n=IRR_WIRE_HEADER_LEN+f->payload_len+IRR_WIRE_TAG_LEN;
    if (cap<n) return EMSGSIZE;
    memset(dst,0,IRR_WIRE_HEADER_LEN);
    ipc_put16(dst+IRR_OFF_TYPE,f->type);
    ipc_put16(dst+IRR_OFF_VERSION,IRR_WIRE_VERSION);
    ipc_put32(dst+IRR_OFF_PAYLOAD_LEN,(uint32_t)f->payload_len);
    ipc_put64(dst+IRR_OFF_RUN_NONCE,f->run_nonce);
    ipc_put64(dst+IRR_OFF_SEQ,f->seq);
    ipc_put64(dst+IRR_OFF_TIMESTAMP,f->timestamp_ns);
    ipc_put16(dst+IRR_OFF_ROLE,f->role);
    ipc_put32(dst+IRR_OFF_STATUS,(uint32_t)f->status);
    if (f->payload_len) memcpy(dst+IRR_OFF_PAYLOAD,f->payload,f->payload_len);
    rc=ipc_hmac(key,IPC_KEY_LEN,dst,n-IRR_WIRE_TAG_LEN,dst+n-IRR_WIRE_TAG_LEN);
    if (!rc) *written=n;
    return rc;
}

int ipc_unpack(ipc_frame_t *out, const uint8_t *src, size_t len,
               const uint8_t key[IPC_KEY_LEN])
{
    uint8_t tag[IRR_WIRE_TAG_LEN];
    uint32_t payload_len, status;
    int rc;
    if (!out || !src || !key) return EINVAL;
    memset(out,0,sizeof *out);
    if (len<IRR_WIRE_HEADER_LEN+IRR_WIRE_TAG_LEN || len>IRR_WIRE_MAX_FRAME) return EPROTO;
    payload_len=ipc_get32(src+IRR_OFF_PAYLOAD_LEN);
    if (payload_len>IRR_WIRE_MAX_PAYLOAD ||
        len!=IRR_WIRE_HEADER_LEN+(size_t)payload_len+IRR_WIRE_TAG_LEN) return EPROTO;
    rc=ipc_hmac(key,IPC_KEY_LEN,src,len-IRR_WIRE_TAG_LEN,tag);
    if (rc) return rc;
    rc=CRYPTO_memcmp(tag,src+len-IRR_WIRE_TAG_LEN,sizeof tag);
    OPENSSL_cleanse(tag,sizeof tag);
    if (rc) return EACCES;
    if (ipc_get16(src+IRR_OFF_VERSION)!=IRR_WIRE_VERSION ||
        ipc_get16(src+IRR_OFF_FLAGS)!=0) return EPROTO;
    status=ipc_get32(src+IRR_OFF_STATUS);
    if (status>INT32_MAX) return EPROTO;
    out->type=ipc_get16(src+IRR_OFF_TYPE);
    out->role=ipc_get16(src+IRR_OFF_ROLE);
    out->run_nonce=ipc_get64(src+IRR_OFF_RUN_NONCE);
    out->seq=ipc_get64(src+IRR_OFF_SEQ);
    out->timestamp_ns=ipc_get64(src+IRR_OFF_TIMESTAMP);
    out->status=(int32_t)status;
    out->payload_len=payload_len;
    out->payload=src+IRR_OFF_PAYLOAD;
    return 0;
}

int ipc_request_shape(const ipc_frame_t *f, run_mode_t mode, size_t event_size)
{
    size_t n=0;
    unsigned roles=0;
    const unsigned clients=(1u<<IRR_ROLE_EDGE)|(1u<<IRR_ROLE_TELEMETRY)|(1u<<IRR_ROLE_TEST_HARNESS);
    if (!f || f->status || !f->seq || f->role<IRR_ROLE_EDGE || f->role>IRR_ROLE_TEST_HARNESS)
        return EPROTO;
    if (f->type>=IRR_MSG_TEST_ARM_CONTENTION && mode==RUN_MODE_NORMAL) return EACCES;
    switch(f->type) {
    case IRR_MSG_PING: roles=clients; break;
    case IRR_MSG_SENSOR_REPORT: n=32; roles=1u<<IRR_ROLE_EDGE; break;
    case IRR_MSG_PUMP_REPORT: n=32; roles=1u<<IRR_ROLE_EDGE; break;
    case IRR_MSG_SAFETY_STOP_REQUEST: n=16; roles=1u<<IRR_ROLE_EDGE; break;
    case IRR_MSG_GET_SNAPSHOT: roles=(1u<<IRR_ROLE_TELEMETRY)|(1u<<IRR_ROLE_TEST_HARNESS); break;
    case IRR_MSG_REGISTER_EVENT: n=event_size; roles=1u<<IRR_ROLE_TELEMETRY; break;
    case IRR_MSG_TEST_ARM_CONTENTION: n=16; roles=1u<<IRR_ROLE_TEST_HARNESS; break;
    case IRR_MSG_TEST_STATUS:
    case IRR_MSG_TEST_START_STRESS:
    case IRR_MSG_TEST_TRIGGER_EVENT:
    case IRR_MSG_TEST_INJECT_SENSOR_FAULT: roles=1u<<IRR_ROLE_TEST_HARNESS; break;
    default: return EPROTO;
    }
    if (!(roles&(1u<<f->role))) return EACCES;
    if (f->payload_len!=n || (n && !f->payload)) return EPROTO;
    return 0;
}

int ipc_request_fresh(const ipc_frame_t *f, uint64_t nonce, uint64_t now)
{
    if (!f || !nonce || !now || !f->timestamp_ns || f->run_nonce!=nonce) return EACCES;
    if (f->timestamp_ns>now) {
        if (f->timestamp_ns-now>IRR_REQ_MAX_FUTURE_NS) return ETIMEDOUT;
    } else if (now-f->timestamp_ns>IRR_REQ_MAX_AGE_NS) return ETIMEDOUT;
    return 0;
}

static int sensor_valid(const uint8_t *p, uint64_t now);
static int pump_valid(const uint8_t *p, uint64_t now);

static int all_zero(const uint8_t *p, size_t n)
{
    size_t i;
    for (i=0;i<n;i++) if (p[i]) return 0;
    return 1;
}

int ipc_reply_shape(const ipc_frame_t *f, uint16_t type, uint64_t nonce, uint64_t seq)
{
    size_t n=0;
    if (!f || f->role!=IRR_ROLE_BROKER || f->type!=type ||
        f->run_nonce!=nonce || f->seq!=seq || !f->timestamp_ns) return EPROTO;
    if (!f->status) {
        if (type==IRR_MSG_GET_SNAPSHOT) n=72;
        else if (type==IRR_MSG_TEST_STATUS) n=16;
    }
    if (f->payload_len!=n || (n && !f->payload)) return EPROTO;
    if (!f->status && type==IRR_MSG_GET_SNAPSHOT) {
        const uint8_t *p=f->payload;
        uint32_t sensor=ipc_get32(p), pump=ipc_get32(p+4);
        if (sensor>1 || pump>1) return EPROTO;
        if (sensor ? sensor_valid(p+8,f->timestamp_ns) : !all_zero(p+8,32)) return EPROTO;
        if (pump ? pump_valid(p+40,f->timestamp_ns) : !all_zero(p+40,32)) return EPROTO;
    }
    if (!f->status && type==IRR_MSG_TEST_STATUS &&
        (ipc_get32(f->payload)>1 || ipc_get32(f->payload+4)>1 ||
         ipc_get32(f->payload+8)>1 || ipc_get32(f->payload+12)!=0)) return EPROTO;
    return 0;
}

static int sensor_valid(const uint8_t *p, uint64_t now)
{
    uint64_t sampled=ipc_get64(p+8), valid=ipc_get64(p+16);
    int16_t temp=(int16_t)ipc_get16(p+28);
    uint16_t flags=ipc_get16(p+30);
    if (!sampled || sampled>now || valid>sampled ||
        ipc_get16(p+24)>10000 || ipc_get16(p+26)>10000 || temp< -5000 || temp>10000 ||
        (flags&~(SENSOR_Q_VALID|SENSOR_Q_FILTERED|SENSOR_Q_OUTLIER|SENSOR_Q_STALE|SENSOR_Q_FAULT)))
        return EINVAL;
    if ((flags&SENSOR_Q_VALID) && (!valid || (flags&(SENSOR_Q_STALE|SENSOR_Q_FAULT)))) return EINVAL;
    return 0;
}

static int pump_valid(const uint8_t *p, uint64_t now)
{
    uint16_t state=ipc_get16(p+26), flags=ipc_get16(p+30);
    if (!ipc_get64(p+8) || ipc_get64(p+8)>now || ipc_get64(p+16)>now ||
        ipc_get16(p+24)>10000 || state>PUMP_FAULT_LATCHED || ipc_get16(p+28)>REASON_SHUTDOWN ||
        (flags&~(PUMP_F_LATCHED|PUMP_F_STOP_PENDING|PUMP_F_EVER_VALID))) return EINVAL;
    if ((state==PUMP_ON && (flags&PUMP_F_LATCHED)) ||
        (state==PUMP_FAULT_LATCHED && !(flags&PUMP_F_LATCHED))) return EINVAL;
    return 0;
}

int ipc_store_request(ipc_store_t *s, const ipc_frame_t *f, uint64_t now,
                      uint32_t stale_ms, uint8_t *reply, size_t *reply_len)
{
    int rc=0;
    if (!s || !f || !reply || !reply_len || f->role<1 || f->role>3) return EINVAL;
    *reply_len=0;
    if (!f->seq || f->seq<=s->last_seq[f->role]) return EALREADY;
    switch(f->type) {
    case IRR_MSG_SENSOR_REPORT:
        rc=sensor_valid(f->payload,now);
        if (!rc && s->have_sensor &&
            (ipc_get64(f->payload)<ipc_get64(s->sensor) ||
             ipc_get64(f->payload+8)<ipc_get64(s->sensor+8) ||
             ipc_get64(f->payload+16)<ipc_get64(s->sensor+16))) rc=EALREADY;
        break;
    case IRR_MSG_PUMP_REPORT:
        rc=pump_valid(f->payload,now);
        if (!rc && s->have_pump &&
            (ipc_get64(f->payload)<ipc_get64(s->pump) ||
             ipc_get64(f->payload+8)<ipc_get64(s->pump+8))) rc=EALREADY;
        break;
    case IRR_MSG_SAFETY_STOP_REQUEST: {
        uint64_t last=ipc_get64(f->payload+8), delta=(uint64_t)stale_ms*1000000ull;
        if (!last || last>UINT64_MAX-delta || ipc_get64(f->payload)!=last+delta ||
            ipc_get64(f->payload)>now) rc=EINVAL;
        break;
    }
    case IRR_MSG_PING:
    case IRR_MSG_GET_SNAPSHOT:
    case IRR_MSG_REGISTER_EVENT:
    case IRR_MSG_TEST_TRIGGER_EVENT: break;
    default: rc=ENOTSUP; break; /* contention/harness extension is explicitly pending */
    }
    if (rc) return rc;
    if (f->type==IRR_MSG_SENSOR_REPORT) {
        memcpy(s->sensor,f->payload,32); s->have_sensor=1;
    } else if (f->type==IRR_MSG_PUMP_REPORT) {
        memcpy(s->pump,f->payload,32); s->have_pump=1;
    } else if (f->type==IRR_MSG_GET_SNAPSHOT) {
        memset(reply,0,72);
        ipc_put32(reply,(uint32_t)s->have_sensor); ipc_put32(reply+4,(uint32_t)s->have_pump);
        if (s->have_sensor) memcpy(reply+8,s->sensor,32);
        if (s->have_pump) memcpy(reply+40,s->pump,32);
        *reply_len=72;
    }
    s->last_seq[f->role]=f->seq;
    return 0;
}
