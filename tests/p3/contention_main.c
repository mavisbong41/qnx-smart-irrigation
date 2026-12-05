/* P3 diagnostic only: real application broker, native client and actual CPU load.
 * Does not implement or claim the P2 pump/stale safety experiment. */
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/states.h>
#include <sys/trace.h>
#include "irrigation/ipc.h"
#include "irrigation/rt.h"
#include "../../src/common/ipc_protocol.h"

typedef struct {
    ipc_client_t *client;
    sem_t rpc_gate, stress_gate;
    int coid, trial, cancel, rpc_rc, stress_rc;
    size_t reply_len;
    uint32_t stress_us;
    uint64_t send, returned, stress_start, stress_end, stress_cpu;
} trial_t;
static int arm_while_receiving(name_attach_t *,ipc_client_t *,const uint8_t *);

static int wait_gate(sem_t *gate)
{
    struct timespec to;
    ns_to_timespec(mono_now_ns()+3000*IRR_NS_PER_MS,&to);
    while (sem_timedwait_monotonic(gate,&to)==-1) { if(errno!=EINTR) return errno; }
    return 0;
}
static void *rpc_worker(void *arg)
{
    trial_t *t=arg;
    uint8_t reply[IRR_PAYLOAD_SNAPSHOT_REPLY_LEN];
    t->rpc_rc=rt_verify_self(IRR_PRIO_WATCHDOG,NULL);
    {
        unsigned mask=0;
        if (!t->rpc_rc && ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET,&mask)==-1) t->rpc_rc=errno;
        if (!t->rpc_rc && mask!=1) t->rpc_rc=EINVAL;
    }
    if (!t->rpc_rc) t->rpc_rc=wait_gate(&t->rpc_gate);
    t->send=mono_now_ns();
    if (!t->rpc_rc) t->rpc_rc=ipc_request(t->client,IRR_MSG_GET_SNAPSHOT,NULL,0,reply,sizeof reply,
        &t->reply_len,(t->cancel ? 30 : 600)*IRR_NS_PER_MS);
    t->returned=mono_now_ns();
    MsgSendPulse(t->coid,IRR_PRIO_HARNESS_GATE,IRR_PULSE_CODE(IRR_PULSE_OFS_TEST),t->trial);
    return NULL;
}
static void *stress_worker(void *arg)
{
    trial_t *t=arg;
    uint64_t begin;
    t->stress_rc=rt_verify_self(IRR_PRIO_STRESS,NULL);
    {
        unsigned mask=0;
        if (!t->stress_rc && ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET,&mask)==-1) t->stress_rc=errno;
        if (!t->stress_rc && mask!=1) t->stress_rc=EINVAL;
    }
    if (!t->stress_rc) t->stress_rc=wait_gate(&t->stress_gate);
    t->stress_start=mono_now_ns(); begin=thread_cpu_ns();
    if (!begin) t->stress_rc=ENOTSUP;
    while (!t->stress_rc) {
        for (volatile unsigned i=0;i<512;i++) { }
        t->stress_cpu=thread_cpu_ns()-begin;
        if (t->stress_cpu>=(uint64_t)t->stress_us*1000) break;
        if (mono_now_ns()-t->stress_start>1000*IRR_NS_PER_MS) { t->stress_rc=ETIMEDOUT; break; }
    }
    t->stress_end=mono_now_ns();
    MsgSendPulse(t->coid,IRR_PRIO_HARNESS_GATE,IRR_PULSE_CODE(IRR_PULSE_OFS_TEST),-t->trial);
    return NULL;
}

static int receive(name_attach_t *att, int code, int trial)
{
    uint64_t end=mono_now_ns()+2000*IRR_NS_PER_MS;
    while (mono_now_ns()<end) {
        union { struct _pulse pulse; uint16_t type; } rx;
        uint64_t to=end-mono_now_ns();
        rcvid_t id;
        if (TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_RECEIVE,NULL,&to,NULL)==-1) return errno;
        id=MsgReceive(att->chid,&rx,sizeof rx,NULL);
        if (id<0) { if(errno==EINTR) continue; return errno; }
        if (id>0) {
            if (rx.type==_IO_CONNECT) MsgReply(id,0,NULL,0); else MsgError(id,ENOSYS);
            continue;
        }
        if (rx.pulse.code==_PULSE_CODE_DISCONNECT) { ConnectDetach(rx.pulse.scoid); continue; }
        if (rx.pulse.code==code && rx.pulse.value.sival_int==trial) return 0;
        /* A completion in the wrong phase invalidates the trial. */
        if (rx.pulse.code==IRR_PULSE_CODE(IRR_PULSE_OFS_TEST)) return EPROTO;
    }
    return ETIMEDOUT;
}

static int snapshot(FILE *file, int pid, pthread_t tid, const char *who, int trial,
                    const char *phase, procfs_status *out)
{
    char path[64]; int fd, rc;
    /* Status queries need ctl, not access to another process's address space. */
    snprintf(path,sizeof path,"/proc/%d/ctl",pid);
    fd=open(path,O_RDONLY|O_CLOEXEC);
    if (fd<0) { fprintf(stderr,"status open %s rc=%d\n",path,errno); return errno; }
    memset(out,0,sizeof *out); out->tid=tid;
    rc=devctl(fd,DCMD_PROC_TIDSTATUS,out,sizeof *out,NULL);
    close(fd);
    if (rc) fprintf(stderr,"status query %s tid=%llu rc=%d\n",path,(unsigned long long)(uintptr_t)tid,rc);
    if (!rc && out->tid!=tid) rc=ESRCH;
    if (!rc) fprintf(file,"%d,%s,%s,%llu,%d,%llu,%u,%u,%u,%u,%llu,%lld\n",trial,phase,who,
        (unsigned long long)mono_now_ns(),pid,(unsigned long long)(uintptr_t)tid,
        out->state,out->priority,out->real_priority,out->last_cpu,
        (unsigned long long)out->blocked.sync.sync,(long long)out->blocked.sync.id);
    return rc;
}

int main(int argc, char **argv)
{
    run_config_t cfg;
    name_attach_t *att=NULL;
    ipc_client_t *client=NULL, *edge=NULL;
    int rc=0, failed=0, gate_coid=-1, self_coid=-1, broker_pid, gate_chid, protocol, tracing=0;
    unsigned long long receiver_tid, audit_tid;
    char error[160], path[IRR_PATH_MAX+80];
    FILE *states=NULL, *results=NULL, *meta=NULL;
    rc=config_from_args(&cfg,argc,argv,error,sizeof error);
    if (rc || cfg.mode==RUN_MODE_NORMAL) return 2;
    /* Bound failures even if a synchronization bug prevents normal cleanup. */
    alarm(12);
    if ((rc=rt_set_self(IRR_PRIO_HARNESS_GATE))) goto done;
    {
        unsigned mask=0;
        if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET,&mask)==-1) { rc=errno; goto done; }
        if (mask!=1) { rc=EINVAL; goto done; }
    }
    snprintf(path,sizeof path,"%s/p3-broker-meta.csv",cfg.evidence_dir);
    meta=fopen(path,"r");
    if (!meta) { rc=errno; goto done; }
    if (!fgets(error,sizeof error,meta) || fscanf(meta,"%d,%llu,%llu,%d,%d",&broker_pid,&receiver_tid,&audit_tid,&gate_chid,&protocol)!=5) {
        rc=EPROTO; goto done;
    }
    fclose(meta); meta=NULL;
    gate_coid=ConnectAttach(0,broker_pid,gate_chid,_NTO_SIDE_CHANNEL,_NTO_COF_CLOEXEC|_NTO_COF_NOSHARE);
    if (gate_coid<0) { rc=errno; goto done; }
    att=name_attach(NULL,IRR_TEST_CHANNEL_NAME,0);
    if (!att) { rc=errno; goto done; }
    self_coid=ConnectAttach(0,0,att->chid,_NTO_SIDE_CHANNEL,0);
    if (self_coid<0) { rc=errno; goto done; }
    rc=ipc_open(&client,IRR_ROLE_TEST_HARNESS,&cfg);
    if (!rc) rc=ipc_open(&edge,IRR_ROLE_EDGE,&cfg);
    if (rc) goto done;
    snprintf(path,sizeof path,"%s/p3-thread-states.csv",cfg.evidence_dir);
    states=fopen(path,"w");
    snprintf(path,sizeof path,"%s/p3-contention.csv",cfg.evidence_dir);
    results=fopen(path,"w");
    if (!states || !results) { rc=errno; goto done; }
    fputs("trial,phase,who,mono_ns,pid,tid,state,effective_priority,base_priority,last_cpu,blocked_sync,blocked_owner\n",states);
    fputs("trial,scenario,protocol,send_ns,return_ns,ipc_ns,rpc_rc,reply_len,stress_start_ns,stress_end_ns,stress_cpu_ns,stress_rc,safety_ack_ns,safety_rc,result\n",results);
    /* Wide kernel traces can contain read() payloads. Begin only AFTER every
     * role-key file is loaded; no key reads occur inside this capture window. */
    if (getenv("IRR_P3_TRACE")) {
        if (TraceEvent(_NTO_TRACE_START)==-1) { rc=errno; goto done; }
        tracing=1;
    }
    for (int trial=1;trial<=4;trial++) {
        trial_t t={.client=client,.coid=self_coid,.trial=trial,.cancel=trial==4,.stress_us=cfg.stress_cpu_us};
        pthread_t rpc=0, stress=0;
        int rpc_started=0, stress_started=0, rpc_done=0, stress_done=0, trial_rc=0, safety_rc=0;
        uint64_t safety_ns=0;
        uint8_t arm[16], reply[72]; size_t n=0;
        procfs_status owner, waiter, requester, medium;
        if (sem_init(&t.rpc_gate,0,0)==-1) { rc=errno; break; }
        if (sem_init(&t.stress_gate,0,0)==-1) { rc=errno; sem_destroy(&t.rpc_gate); break; }
        trial_rc=rt_thread_create(&rpc,"p3_request",IRR_PRIO_WATCHDOG,rpc_worker,&t);
        if (!trial_rc) rpc_started=1;
        if (!trial_rc) trial_rc=rt_thread_create(&stress,"p3_diag_load",IRR_PRIO_STRESS,stress_worker,&t);
        if (!trial_rc) stress_started=1;
        if (trial_rc) goto trial_done;
        ipc_put64(arm,mono_now_ns()+80*IRR_NS_PER_MS);
        ipc_put32(arm+8,cfg.lock_cpu_us); ipc_put32(arm+12,cfg.stress_cpu_us);
        /* A separate sender lets main service native harness discovery. */
        trial_rc=arm_while_receiving(att,client,arm);
        if (!trial_rc) trial_rc=receive(att,IRR_PULSE_CODE(IRR_PULSE_OFS_LOCK_HELD),trial);
        if (trial_rc) goto trial_done;
        if (cfg.mode==RUN_MODE_IPC_ONLY || cfg.mode==RUN_MODE_RESOLUTION) {
            uint8_t stop[16]; uint64_t now=mono_now_ns(), begin=now;
            ipc_put64(stop,now); ipc_put64(stop+8,now-(uint64_t)cfg.stale_ms*IRR_NS_PER_MS);
            safety_rc=ipc_request(edge,IRR_MSG_SAFETY_STOP_REQUEST,stop,sizeof stop,reply,sizeof reply,&n,30*IRR_NS_PER_MS);
            safety_ns=mono_now_ns()-begin;
            if (safety_rc || n || safety_ns>100*IRR_NS_PER_MS) { trial_rc=EPROTO; goto trial_done; }
        }
        sem_post(&t.rpc_gate);
        trial_rc=receive(att,IRR_PULSE_CODE(IRR_PULSE_OFS_BROKER_LOCK_ATTEMPT),trial);
        if (trial_rc) goto trial_done;
        /* Let both the priority-40 receiver and priority-10 audit owner reach
         * their real waits before inspecting them. A timed 1 ms sleep can
         * instead sample a READY thread between timeout slices on a VM.
         * No lock is held here; briefly lower this coordinator below both. */
        trial_rc=rt_set_self(IRR_PRIO_AUDIT-1);
        if (!trial_rc) trial_rc=rt_set_self(IRR_PRIO_HARNESS_GATE);
        if (trial_rc) goto trial_done;
        trial_rc=snapshot(states,broker_pid,(pthread_t)receiver_tid,"server",trial,"gated",&waiter);
        if (!trial_rc) trial_rc=snapshot(states,broker_pid,(pthread_t)audit_tid,"audit",trial,"gated",&owner);
        if (!trial_rc) trial_rc=snapshot(states,getpid(),rpc,"client",trial,"gated",&requester);
        if (!trial_rc && (waiter.state!=STATE_MUTEX || waiter.priority!=IRR_PRIO_WATCHDOG ||
            requester.state!=STATE_REPLY || owner.state!=STATE_SEM ||
            owner.priority!=(protocol ? IRR_PRIO_WATCHDOG : IRR_PRIO_AUDIT))) trial_rc=EPROTO;
        if (trial_rc) goto trial_done;
        if (t.cancel) {
            trial_rc=receive(att,IRR_PULSE_CODE(IRR_PULSE_OFS_TEST),trial);
            rpc_done=!trial_rc;
            if (!trial_rc && (t.rpc_rc!=ETIMEDOUT || t.reply_len || t.returned-t.send>100*IRR_NS_PER_MS)) trial_rc=EPROTO;
        }
        sem_post(&t.stress_gate);
        if (MsgSendPulse(gate_coid,IRR_PRIO_HARNESS_GATE,IRR_PULSE_CODE(IRR_PULSE_OFS_RELEASE_TEST_LOAD),trial)==-1 && !trial_rc) trial_rc=errno;
        /* Yield to the equal-priority gate listener. It posts the low owner's
         * semaphore and blocks; this priority-42 coordinator then samples both
         * lower-priority workers READY before allowing them to execute. */
        if (sched_yield()==-1 && !trial_rc) trial_rc=errno;
        if (!trial_rc) trial_rc=snapshot(states,broker_pid,(pthread_t)audit_tid,"audit",trial,"load",&owner);
        if (!trial_rc) trial_rc=snapshot(states,getpid(),stress,"stress",trial,"load",&medium);
        if (!trial_rc && owner.last_cpu!=medium.last_cpu) trial_rc=EPROTO;
        while (!trial_rc && (!rpc_done || !stress_done)) {
            union { struct _pulse pulse; uint16_t type; } rx;
            uint64_t to=2000*IRR_NS_PER_MS; rcvid_t id;
            TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_RECEIVE,NULL,&to,NULL);
            id=MsgReceive(att->chid,&rx,sizeof rx,NULL);
            if (id<0) { trial_rc=errno; break; }
            if (id>0) { MsgError(id,ENOSYS); continue; }
            if (rx.pulse.code==IRR_PULSE_CODE(IRR_PULSE_OFS_TEST)) {
                if (rx.pulse.value.sival_int==trial) rpc_done=1;
                else if (rx.pulse.value.sival_int==-trial) stress_done=1;
                else trial_rc=EPROTO;
            }
        }
trial_done:
        /* Always release this trial's own gates before joining its workers. */
        MsgSendPulse(gate_coid,IRR_PRIO_HARNESS_GATE,IRR_PULSE_CODE(IRR_PULSE_OFS_RELEASE_TEST_LOAD),trial);
        if (!rpc_started) { } else { if (trial_rc) sem_post(&t.rpc_gate); pthread_join(rpc,NULL); }
        if (stress_started) { if (trial_rc) sem_post(&t.stress_gate); pthread_join(stress,NULL); }
        sem_destroy(&t.rpc_gate); sem_destroy(&t.stress_gate);
        if (!trial_rc && (t.stress_rc || (!t.cancel && (t.rpc_rc || t.reply_len!=72)))) trial_rc=EPROTO;
        /* Cancellation must leave the same client usable. */
        if (!trial_rc) trial_rc=ipc_request(client,IRR_MSG_PING,NULL,0,reply,sizeof reply,&n,30*IRR_NS_PER_MS);
        /* Drain audit completion without contributing an active mutex waiter. */
        if (!trial_rc) {
            uint64_t end=mono_now_ns()+1000*IRR_NS_PER_MS;
            do {
                trial_rc=ipc_request(client,IRR_MSG_TEST_STATUS,NULL,0,reply,sizeof reply,&n,30*IRR_NS_PER_MS);
                if (trial_rc || (n==16 && !ipc_get32(reply))) break;
                mono_sleep_until(mono_now_ns()+IRR_NS_PER_MS);
            } while (mono_now_ns()<end);
            if (!trial_rc && (n!=16 || ipc_get32(reply) || ipc_get32(reply+4))) trial_rc=ETIMEDOUT;
        }
        fprintf(results,"%d,%s,%d,%llu,%llu,%llu,%d,%u,%llu,%llu,%llu,%d,%llu,%d,%s\n",trial,
            t.cancel ? "cancel":"contention",protocol,(unsigned long long)t.send,(unsigned long long)t.returned,
            (unsigned long long)(t.returned-t.send),t.rpc_rc,(unsigned)t.reply_len,(unsigned long long)t.stress_start,
            (unsigned long long)t.stress_end,(unsigned long long)t.stress_cpu,t.stress_rc,
            (unsigned long long)safety_ns,safety_rc,trial_rc ? "FAIL":"PASS");
        fflush(results); fflush(states);
        printf("P3-07 %s trial=%d scenario=%s rpc=%d ipc_us=%llu result=%s rc=%d\n",run_mode_name(cfg.mode),trial,
            t.cancel ? "cancel":"contention",t.rpc_rc,(unsigned long long)((t.returned-t.send)/1000),trial_rc ? "FAIL":"PASS",trial_rc);
        fflush(stdout);
        if (trial_rc) { failed++; break; }
    }
done:
    if (tracing && TraceEvent(_NTO_TRACE_STOP)==-1 && !rc) rc=errno;
    if (rc) fprintf(stderr,"p3 contention setup rc=%d\n",rc);
    if (meta) fclose(meta);
    if (results) fclose(results);
    if (states) fclose(states);
    if (edge) ipc_close(edge);
    if (client) ipc_close(client);
    if (self_coid>=0) ConnectDetach(self_coid);
    if (att) name_detach(att,0);
    if (gate_coid>=0) ConnectDetach(gate_coid);
    return rc || failed ? 1 : 0;
}

typedef struct { ipc_client_t *client; const uint8_t *payload; int rc, coid; } arm_t;
static void *arm_worker(void *arg)
{
    arm_t *a=arg; uint8_t reply[1]; size_t n=0;
    a->rc=ipc_request(a->client,IRR_MSG_TEST_ARM_CONTENTION,a->payload,16,reply,sizeof reply,&n,300*IRR_NS_PER_MS);
    MsgSendPulse(a->coid,IRR_PRIO_HARNESS_GATE,IRR_PULSE_CODE(IRR_PULSE_OFS_TEST),0);
    return NULL;
}
static int arm_while_receiving(name_attach_t *att, ipc_client_t *client, const uint8_t *payload)
{
    arm_t a={.client=client,.payload=payload}; pthread_t thread;
    int rc;
    a.coid=ConnectAttach(0,0,att->chid,_NTO_SIDE_CHANNEL,0);
    if (a.coid<0) return errno;
    rc=rt_thread_create(&thread,"p3_arm",IRR_PRIO_MAIN,arm_worker,&a);
    if (!rc) {
        rc=receive(att,IRR_PULSE_CODE(IRR_PULSE_OFS_TEST),0);
        pthread_join(thread,NULL);
        if (!rc) rc=a.rc;
    }
    ConnectDetach(a.coid); return rc;
}
