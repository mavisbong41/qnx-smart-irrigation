/* P3-09: read-only native telemetry. P2-owned stress sources remain linked. */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/neutrino.h>
#include <unistd.h>
#include "irrigation/metrics.h"
#include "irrigation/rt.h"
#include "irrigation/stress.h"
#include "../common/ipc_native.h"
#include "telemetry_json.h"

typedef struct { run_config_t cfg; evlog_t *log; int rc; uint64_t packets, snapshots; } telemetry_t;
static volatile sig_atomic_t stopping;
static void stop_signal(int sig) { (void)sig; stopping=1; }

static void *telemetry_worker(void *arg)
{
    telemetry_t *t=arg;
    ipc_client_t *client=NULL;
    struct sockaddr_in host={0};
    int sock=-1, chid=-1, coid=-1, pending=0, registered=0;
    uint64_t next=mono_now_ns(), last_job=0, timeouts=0, misses=0, udp_errors=0;
    uint64_t end=next+(uint64_t)t->cfg.run_duration_ms*IRR_NS_PER_MS;
    const uint64_t period=(uint64_t)t->cfg.telemetry_period_ms*IRR_NS_PER_MS;
    const uint64_t timeout=(uint64_t)t->cfg.ipc_timeout_ms*IRR_NS_PER_MS;
    const char *source=getenv("IRR_TELEMETRY_SOURCE");
    if (!source) source="APPLICATION";
    if (strcmp(source,"APPLICATION") && (strcmp(source,"COMPONENT_TEST") || t->cfg.mode==RUN_MODE_NORMAL)) { t->rc=EINVAL; return NULL; }
    t->rc=rt_verify_self(IRR_PRIO_TELEMETRY,NULL);
    if (t->rc) goto done;
    sock=socket(AF_INET,SOCK_DGRAM,0);
    if (sock<0) { t->rc=errno; goto done; }
    if (fcntl(sock,F_SETFL,O_NONBLOCK)==-1 || fcntl(sock,F_SETFD,FD_CLOEXEC)==-1) { t->rc=errno; goto done; }
    host.sin_family=AF_INET; host.sin_port=htons((uint16_t)t->cfg.host_port);
    if (inet_pton(AF_INET,t->cfg.host_addr,&host.sin_addr)!=1) { t->rc=EINVAL; goto done; }
    chid=ChannelCreate(_NTO_CHF_FIXED_PRIORITY);
    if (chid<0) { t->rc=errno; goto done; }
    coid=ConnectAttach(0,0,chid,_NTO_SIDE_CHANNEL,_NTO_COF_CLOEXEC);
    if (coid<0) { t->rc=errno; goto done; }
    evlog_event(t->log,"telemetry","READY",0,EVLOG_NO_SEQ,"fifo_priority=12 UDP nonblocking; read-only broker queries");
    while (!stopping && mono_now_ns()<end) {
        uint64_t now=mono_now_ns();
        if (now>=next || (pending && now>=last_job+20*IRR_NS_PER_MS)) {
            uint8_t snapshot[72]; char packet[TELEMETRY_JSON_CAP], detail[EVLOG_DETAIL_MAX];
            size_t n=0, bytes=0;
            uint64_t release=now>=next ? next:now, cpu=thread_cpu_ns(), finish, ipc_begin, ipc_wall;
            const char *kind=pending ? "EVENT":"POLL";
            int rc=0, json_rc; job_record_t job={0};
            if (!cpu) { t->rc=ENOTSUP; break; }
            pending=0; last_job=now;
            if (now>=next) {
                uint64_t skipped=(now-next)/period;
                next+=(skipped+1)*period;
                if (skipped) {
                    snprintf(detail,sizeof detail,"skipped_periods=%llu",(unsigned long long)skipped);
                    evlog_event(t->log,"telemetry","RELEASE_SKIP",t->packets,EVLOG_NO_SEQ,detail);
                }
            }
            ipc_begin=mono_now_ns();
            if (!client) { rc=ipc_open(&client,IRR_ROLE_TELEMETRY,&t->cfg); registered=0; }
            if (!rc && !registered) {
                struct sigevent event={0};
                SIGEV_PULSE_INIT(&event,coid,IRR_PRIO_TELEMETRY,IRR_PULSE_CODE(IRR_PULSE_OFS_SAFETY),0);
                rc=ipc_register_event(client,&event,timeout);
                if (!rc) registered=1;
            }
            if (!rc) rc=ipc_request(client,IRR_MSG_GET_SNAPSHOT,NULL,0,snapshot,sizeof snapshot,&n,timeout);
            ipc_wall=mono_now_ns()-ipc_begin;
            if (rc==ETIMEDOUT) timeouts++;
            if (!rc) t->snapshots++;
            else {
                ipc_close(client); client=NULL; registered=0;
                snprintf(detail,sizeof detail,"snapshot_rc=%d; data unavailable; reconnect on next release",rc);
                evlog_event(t->log,"telemetry","BROKER_UNAVAILABLE",t->packets,EVLOG_NO_SEQ,detail);
            }
            t->packets++;
            json_rc=telemetry_json(packet,sizeof packet,&bytes,&t->cfg,t->packets,mono_now_ns(),
                rc ? NULL:snapshot,n,rc,timeouts,misses,udp_errors,kind,source);
            if (json_rc) { t->rc=json_rc; break; }
            if (sendto(sock,packet,bytes,MSG_DONTWAIT,(struct sockaddr *)&host,sizeof host)!=(ssize_t)bytes) {
                int send_rc=errno; udp_errors++;
                snprintf(detail,sizeof detail,"packet_seq=%llu rc=%d errors=%llu",(unsigned long long)t->packets,send_rc,(unsigned long long)udp_errors);
                evlog_event(t->log,"telemetry","UDP_SEND_FAIL",t->packets,EVLOG_NO_SEQ,detail);
            } else {
                snprintf(detail,sizeof detail,"packet_seq=%llu bytes=%u snapshot_rc=%d source=%s",(unsigned long long)t->packets,(unsigned)bytes,rc,source);
                evlog_event(t->log,"telemetry","UDP_SEND",t->packets,EVLOG_NO_SEQ,detail);
            }
            finish=mono_now_ns();
            strcpy(job.task,"telemetry"); job.job_id=t->packets; job.release_ns=release; job.start_ns=now;
            job.finish_ns=finish; job.cpu_ns=thread_cpu_ns()-cpu; job.deadline_ns=release+period;
            /* IPC wall interval includes IPC CPU work; do not add it to cpu_ns. */
            job.blocking_ns=ipc_wall;
            job.outcome=finish>job.deadline_ns ? "MISS":(rc ? "ABORTED":"OK");
            if (finish>job.deadline_ns) { misses++; evlog_event(t->log,"telemetry","DEADLINE_MISS",t->packets,EVLOG_NO_SEQ,"telemetry job only"); }
            if (job.cpu_ns>5*IRR_NS_PER_MS) evlog_event(t->log,"telemetry","CPU_BUDGET_OVERRUN",t->packets,EVLOG_NO_SEQ,"telemetry CPU exceeded 5 ms design budget");
            evlog_job(t->log,&job);
            continue;
        }
        {
            struct _pulse pulse; uint64_t wait=next-now;
            if (pending && last_job+20*IRR_NS_PER_MS-now<wait) wait=last_job+20*IRR_NS_PER_MS-now;
            if (wait>50*IRR_NS_PER_MS) wait=50*IRR_NS_PER_MS;
            if (wait>end-now) wait=end-now;
            if (TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_RECEIVE,NULL,&wait,NULL)==-1) { t->rc=errno; break; }
            if (MsgReceivePulse(chid,&pulse,sizeof pulse,NULL)==-1) {
                if (errno!=ETIMEDOUT && errno!=EINTR) { t->rc=errno; break; }
            } else if (pulse.code==IRR_PULSE_CODE(IRR_PULSE_OFS_SAFETY)) {
                pending=1;
                evlog_event(t->log,"telemetry","EVENT_RECEIVE",t->packets,EVLOG_NO_SEQ,"registered safety pulse; query authenticated state");
            }
        }
    }
done:
    ipc_close(client);
    if (coid>=0) ConnectDetach(coid);
    if (chid>=0) ChannelDestroy(chid);
    if (sock>=0) close(sock);
    return NULL;
}

int main(int argc, char **argv)
{
    telemetry_t t={0}; pthread_t worker;
    stress_t *stress=NULL;
    harness_t *harness=NULL;
    ipc_client_t *test=NULL;
    const char *cp1=getenv("IRR_CP1_HARNESS");
    int cp1_enabled=cp1 && strcmp(cp1,"1")==0, valid=0;
    char error[160], detail[100]; struct sigaction action={0}; int rc;
    rc=config_from_args(&t.cfg,argc,argv,error,sizeof error);
    if (rc) { fprintf(stderr,"telemetry_genai_client: %s\n",error); return 2; }
    if ((cp1 && strcmp(cp1,"0") && strcmp(cp1,"1")) ||
        (cp1_enabled && t.cfg.mode==RUN_MODE_NORMAL)) {
        fprintf(stderr,"IRR_CP1_HARNESS must be 0/1; CP1 is disabled in normal mode\n");
        return 2;
    }
    if ((rc=rt_set_self(IRR_PRIO_MAIN))) return 4;
    rc=evlog_open(&t.log,&t.cfg,"telemetry",4096,128);
    if (!rc) rc=evlog_start_writer(t.log,IRR_PRIO_LOG_WRITER);
    if (rc) { if(t.log) evlog_close(t.log); return 4; }
    action.sa_handler=stop_signal; sigemptyset(&action.sa_mask);
    if (sigaction(SIGTERM,&action,NULL)==-1 || sigaction(SIGINT,&action,NULL)==-1) { evlog_close(t.log); return 4; }
    evlog_event(t.log,"telemetry","RUN_START",0,EVLOG_NO_SEQ,"main=15 worker=12 logger=8; no pump command path");
    if (cp1_enabled) {
        rc=ipc_open(&test,IRR_ROLE_TEST_HARNESS,&t.cfg);
        if (!rc) rc=stress_create(&stress,&t.cfg,t.log);
        if (!rc) rc=stress_start(stress);
        if (!rc) rc=harness_create(&harness,&t.cfg,t.log,test,stress);
        if (!rc) rc=harness_start(harness);
        if (rc) goto done;
    }
    rc=rt_thread_create(&worker,"telemetry_poll",IRR_PRIO_TELEMETRY,telemetry_worker,&t);
    if (!rc) rc=pthread_join(worker,NULL);
    if (!rc) rc=t.rc;
    if (harness) {
        int result=harness_wait(harness,mono_now_ns(),&valid);
        snprintf(detail,sizeof detail,"rc=%d valid=%d",result,valid);
        evlog_critical(t.log,"telemetry","CP1_RESULT",0,EVLOG_NO_SEQ,detail);
        if (!rc && (result || !valid)) rc=result ? result:EPROTO;
    }
done:
    harness_stop(harness);
    harness_destroy(harness);
    stress_stop(stress);
    stress_destroy(stress);
    ipc_close(test);
    snprintf(detail,sizeof detail,"packets=%llu authenticated_snapshots=%llu rc=%d",(unsigned long long)t.packets,(unsigned long long)t.snapshots,rc);
    evlog_event(t.log,"telemetry","RUN_END",0,EVLOG_NO_SEQ,detail);
    evlog_close(t.log);
    printf("telemetry: %s\n",detail);
    return rc ? 4 : (t.snapshots ? 0:5);
}
