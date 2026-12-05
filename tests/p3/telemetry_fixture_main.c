/* Explicit P3 component-test inputs. Not P1 sensing or P2 pump control. */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include "irrigation/ipc.h"
#include "irrigation/metrics.h"
#include "irrigation/rt.h"
#include "../../src/common/ipc_protocol.h"
static volatile sig_atomic_t stop;
static void stop_signal(int signal) { (void)signal; stop=1; }

int main(int argc,char **argv)
{
    run_config_t cfg; ipc_client_t *edge=NULL,*test=NULL; evlog_t *log=NULL;
    char error[160], detail[100]; struct sigaction action={0};
    uint64_t begin, end, next, seq=0, last_valid=0, changed=0, accepted=0, events=0;
    int rc, previous=-1;
    rc=config_from_args(&cfg,argc,argv,error,sizeof error);
    if (rc || cfg.mode==RUN_MODE_NORMAL) return 2;
    if ((rc=rt_set_self(IRR_PRIO_MAIN))) return 4;
    if ((rc=evlog_open(&log,&cfg,"telemetry-fixture",2048,64))) return 4;
    if ((rc=evlog_start_writer(log,IRR_PRIO_LOG_WRITER))) { evlog_close(log); return 4; }
    action.sa_handler=stop_signal; sigemptyset(&action.sa_mask);
    sigaction(SIGINT,&action,NULL); sigaction(SIGTERM,&action,NULL);
    evlog_event(log,"fixture","RUN_START",0,EVLOG_NO_SEQ,"COMPONENT_TEST scripted report values; not integrated sensor/pump behavior");
    begin=next=mono_now_ns(); end=begin+(uint64_t)cfg.run_duration_ms*IRR_NS_PER_MS;
    while (!stop && mono_now_ns()<end) {
        uint64_t now=mono_now_ns(), elapsed=now-begin;
        uint8_t sensor[32]={0},pump[32]={0}; size_t n=0;
        int fault=elapsed>=2000*IRR_NS_PER_MS && elapsed<5000*IRR_NS_PER_MS;
        int state=fault ? PUMP_FAULT_LATCHED:PUMP_ON;
        if (!fault) last_valid=now;
        if (previous!=state) { changed=now; previous=state; }
        seq++;
        ipc_put64(sensor,seq); ipc_put64(sensor+8,now); ipc_put64(sensor+16,last_valid);
        ipc_put16(sensor+24,1900); ipc_put16(sensor+26,4500); ipc_put16(sensor+28,2800);
        ipc_put16(sensor+30,fault ? SENSOR_Q_STALE|SENSOR_Q_FAULT:SENSOR_Q_VALID|SENSOR_Q_FILTERED);
        ipc_put64(pump,seq); ipc_put64(pump+8,changed); ipc_put64(pump+16,last_valid);
        ipc_put16(pump+24,1900); ipc_put16(pump+26,(uint16_t)state);
        ipc_put16(pump+28,fault ? REASON_STALE:(elapsed<5000*IRR_NS_PER_MS ? REASON_DRY:REASON_RECOVERED));
        ipc_put16(pump+30,PUMP_F_EVER_VALID|(fault ? PUMP_F_LATCHED:0));
        rc=edge ? 0:ipc_open(&edge,IRR_ROLE_EDGE,&cfg);
        if (!rc) rc=ipc_request(edge,IRR_MSG_SENSOR_REPORT,sensor,32,NULL,0,&n,30*IRR_NS_PER_MS);
        if (!rc) rc=ipc_request(edge,IRR_MSG_PUMP_REPORT,pump,32,NULL,0,&n,30*IRR_NS_PER_MS);
        if (!rc) accepted++;
        else { ipc_close(edge); edge=NULL; }
        if (!rc && seq%10==0) {
            int trc=test ? 0:ipc_open(&test,IRR_ROLE_TEST_HARNESS,&cfg);
            if (!trc) trc=ipc_request(test,IRR_MSG_TEST_TRIGGER_EVENT,NULL,0,NULL,0,&n,30*IRR_NS_PER_MS);
            if (!trc) events++;
            else { ipc_close(test); test=NULL; }
        }
        snprintf(detail,sizeof detail,"source=COMPONENT_TEST snapshot_seq=%llu state=%d fault=%d rc=%d",(unsigned long long)seq,state,fault,rc);
        evlog_event(log,"fixture","REPORT_INPUT",seq,EVLOG_NO_SEQ,detail);
        next+=100*IRR_NS_PER_MS;
        if (next<mono_now_ns()) next=mono_now_ns()+100*IRR_NS_PER_MS;
        mono_sleep_until(next);
    }
    ipc_close(test); ipc_close(edge);
    snprintf(detail,sizeof detail,"accepted_report_pairs=%llu event_triggers=%llu",(unsigned long long)accepted,(unsigned long long)events);
    evlog_event(log,"fixture","RUN_END",seq,EVLOG_NO_SEQ,detail); evlog_close(log);
    printf("telemetry component fixture: %s\n",detail);
    return accepted && events ? 0:5;
}
