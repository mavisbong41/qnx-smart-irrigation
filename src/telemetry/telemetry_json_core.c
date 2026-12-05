/* Portable bounded JSON formatter; authenticated native IPC remains in QNX. */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "telemetry_json.h"
#include "../common/ipc_protocol.h"

typedef struct { char *data; size_t used, cap; int error; } json_t;
static void append(json_t *j, const char *fmt, ...)
{
    va_list args; int n;
    if (j->error) return;
    va_start(args,fmt); n=vsnprintf(j->data+j->used,j->cap-j->used,fmt,args); va_end(args);
    if (n<0 || (size_t)n>=j->cap-j->used) { j->error=EMSGSIZE; return; }
    j->used+=(size_t)n;
}
static void string(json_t *j, const char *s)
{
    append(j,"\"");
    for (;*s;s++) {
        unsigned char ch=(unsigned char)*s;
        if (ch=='"' || ch=='\\') append(j,"\\%c",ch);
        else if (ch<32) append(j,"\\u%04x",ch);
        else append(j,"%c",ch);
    }
    append(j,"\"");
}

int telemetry_json(char *out, size_t cap, size_t *written, const run_config_t *cfg,
    uint64_t seq, uint64_t now, const uint8_t *snapshot, size_t len, int rc,
    uint64_t timeouts, uint64_t misses, uint64_t udp_errors, const char *event, const char *source)
{
    json_t j={out,0,cap,0};
    int have_sensor=0, have_pump=0, stale=1;
    const uint8_t *s=NULL, *p=NULL;
    if (written) *written=0;
    if (!out || !cap || !written || !cfg || !seq || !now || !event || !source || rc<0) return EINVAL;
    out[0]=0;
    if (!rc) {
        if (!snapshot || len!=72 || ipc_get32(snapshot)>1 || ipc_get32(snapshot+4)>1) return EPROTO;
        have_sensor=ipc_get32(snapshot); have_pump=ipc_get32(snapshot+4);
        s=snapshot+8; p=snapshot+40;
        if (have_sensor) {
            uint64_t last=ipc_get64(s+16);
            uint16_t flags=ipc_get16(s+30);
            stale=!last || now<last || now-last>=(uint64_t)cfg->stale_ms*1000000ull ||
                  !(flags&SENSOR_Q_VALID) || (flags&(SENSOR_Q_STALE|SENSOR_Q_FAULT));
        }
    }
    append(&j,"{\"schema_version\":1,\"run_id\":"); string(&j,cfg->run_id);
    append(&j,",\"mode\":"); string(&j,run_mode_name(cfg->mode));
    append(&j,",\"packet_seq\":%llu,\"qnx_mono_ns\":%llu,\"sensor\":",(unsigned long long)seq,(unsigned long long)now);
    if (!have_sensor) append(&j,"null");
    else append(&j,"{\"seq\":%llu,\"moisture_bp\":%u,\"temp_centi\":%d,\"humidity_bp\":%u,\"last_valid_moisture_ns\":%llu,\"quality_flags\":%u}",
        (unsigned long long)ipc_get64(s),ipc_get16(s+24),(int)(int16_t)ipc_get16(s+28),ipc_get16(s+26),
        (unsigned long long)ipc_get64(s+16),ipc_get16(s+30));
    append(&j,",\"pump\":");
    if (!have_pump) append(&j,"null");
    else append(&j,"{\"state\":%u,\"reason\":%u,\"changed_ns\":%llu}",ipc_get16(p+26),ipc_get16(p+28),(unsigned long long)ipc_get64(p+8));
    /* Whole-system deadline count is not available to this process. */
    append(&j,",\"metrics\":{\"deadline_misses\":null,\"ipc_timeouts\":%llu},\"event\":{\"kind\":",(unsigned long long)timeouts);
    string(&j,event); append(&j,",\"source\":"); string(&j,source);
    append(&j,",\"snapshot_rc\":%d,\"broker_connected\":%s,\"sensor_stale\":%s,\"stale_ms\":%u,\"telemetry_deadline_misses\":%llu,\"udp_send_errors\":%llu}}",
        rc,rc ? "false":"true",stale ? "true":"false",cfg->stale_ms,(unsigned long long)misses,(unsigned long long)udp_errors);
    if (j.error) { out[0]=0; return j.error; }
    *written=j.used; return 0;
}
