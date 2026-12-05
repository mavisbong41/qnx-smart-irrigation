#include <errno.h>
#include <string.h>
#include "test_util.h"
#include "../../src/telemetry/telemetry_json.h"
#include "../../src/common/ipc_protocol.h"
int main(void)
{
    run_config_t cfg={0}; uint8_t s[72]={0};
    char out[TELEMETRY_JSON_CAP], small[16]; size_t n=0;
    cfg.mode=RUN_MODE_RESOLUTION; cfg.stale_ms=350; strcpy(cfg.run_id,"123-telemetry");
    CHECK_EQ(telemetry_json(out,sizeof out,&n,&cfg,1,1000000000,s,72,0,0,0,0,"POLL","COMPONENT_TEST"),0);
    CHECK(strstr(out,"\"sensor\":null,\"pump\":null")!=NULL);
    CHECK(strstr(out,"\"deadline_misses\":null")!=NULL);
    CHECK_EQ(n,strlen(out));
    ipc_put32(s,1); ipc_put32(s+4,1);
    ipc_put64(s+8,9); ipc_put64(s+8+16,900000000);
    ipc_put16(s+8+24,1900); ipc_put16(s+8+26,4500); ipc_put16(s+8+28,(uint16_t)(int16_t)-150);
    ipc_put16(s+8+30,SENSOR_Q_VALID);
    ipc_put64(s+40+8,800000000); ipc_put16(s+40+26,PUMP_FAULT_LATCHED); ipc_put16(s+40+28,REASON_STALE);
    CHECK_EQ(telemetry_json(out,sizeof out,&n,&cfg,2,1000000000,s,72,0,1,2,3,"EVENT","COMPONENT_TEST"),0);
    CHECK(strstr(out,"\"temp_centi\":-150")!=NULL);
    CHECK(strstr(out,"\"state\":2,\"reason\":3")!=NULL);
    CHECK(strstr(out,"\"sensor_stale\":false")!=NULL);
    CHECK_EQ(telemetry_json(out,sizeof out,&n,&cfg,3,1250000000,s,72,0,0,0,0,"POLL","APPLICATION"),0);
    CHECK(strstr(out,"\"sensor_stale\":true")!=NULL);
    CHECK_EQ(telemetry_json(out,sizeof out,&n,&cfg,4,1300000000,NULL,0,ETIMEDOUT,5,2,3,"POLL","APPLICATION"),0);
    CHECK(strstr(out,"\"sensor\":null,\"pump\":null")!=NULL);
    CHECK(strstr(out,"\"broker_connected\":false")!=NULL);
    CHECK_EQ(telemetry_json(small,sizeof small,&n,&cfg,1,1000000000,s,72,0,0,0,0,"POLL","APPLICATION"),EMSGSIZE);
    CHECK_EQ(n,0); CHECK_EQ(small[0],0);
    CHECK_EQ(telemetry_json(out,sizeof out,&n,&cfg,1,1000000000,s,71,0,0,0,0,"POLL","APPLICATION"),EPROTO);
    CHECK_EQ(telemetry_json(out,sizeof out,&n,&cfg,0,1000000000,s,72,0,0,0,0,"POLL","APPLICATION"),EINVAL);
    strcpy(cfg.run_id,"123-\"quoted\"");
    CHECK_EQ(telemetry_json(out,sizeof out,&n,&cfg,1,1000000000,s,72,0,0,0,0,"POLL","APPLICATION"),0);
    CHECK(strstr(out,"123-\\\"quoted\\\"")!=NULL);
    TEST_MAIN_END("test_telemetry_json");
}
