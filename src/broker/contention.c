/* A real audit transaction and shared mutex. No production safety state here. */
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include "irrigation/rt.h"
#include "contention.h"

struct broker_contention {
    run_config_t cfg;
    evlog_t *log;
    pthread_mutex_t mutex;
    sem_t arm_gate, release_gate;
    pthread_t audit, listener;
    int audit_started, listener_started, harness, protocol;
    int gate_chid;
    atomic_int stop, armed, held, released, error, attempted, ready;
    atomic_uint trial;
    uint64_t target, generation; /* generation is protected by the tested mutex */
    FILE *results;
};

static struct timespec monotonic_after(unsigned ms)
{
    struct timespec t;
    ns_to_timespec(mono_now_ns()+(uint64_t)ms*IRR_NS_PER_MS,&t);
    return t;
}

static int verify_worker(int priority)
{
    unsigned mask=0;
    int rc=rt_verify_self(priority,NULL);
    if (!rc && getenv("IRR_P3_REQUIRE_CPU0")) {
        if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET,&mask)==-1) rc=errno;
        else if (mask!=1) rc=EINVAL;
    }
    return rc;
}

static int gate_wait(broker_contention_t *c, sem_t *gate, uint64_t end)
{
    while (!atomic_load(&c->stop) && mono_now_ns()<end) {
        struct timespec to=monotonic_after(20);
        if (!sem_timedwait_monotonic(gate,&to)) return 0;
        if (errno!=EINTR && errno!=ETIMEDOUT) return errno;
    }
    return atomic_load(&c->stop) ? ECANCELED : ETIMEDOUT;
}

static int notify(broker_contention_t *c, int offset)
{
    if (c->harness<0) return ENOTCONN;
    return MsgSendPulse(c->harness,IRR_PRIO_HARNESS_GATE,IRR_PULSE_CODE(offset),(int)c->trial)==-1 ? errno : 0;
}

static void *gate_listener(void *arg)
{
    broker_contention_t *c=arg;
    int rc=verify_worker(IRR_PRIO_HARNESS_GATE);
    if (rc) { atomic_store(&c->error,rc); return NULL; }
    atomic_fetch_add(&c->ready,1);
    while (!atomic_load(&c->stop)) {
        union { struct _pulse pulse; uint16_t type; } rx;
        uint64_t to=20*IRR_NS_PER_MS;
        rcvid_t id;
        TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_RECEIVE,NULL,&to,NULL);
        id=MsgReceive(c->gate_chid,&rx,sizeof rx,NULL);
        if (id<0) {
            if (errno==ETIMEDOUT || errno==EINTR) continue;
            atomic_store(&c->error,errno); break;
        }
        if (id>0) { MsgError(id,ENOSYS); continue; } /* direct side connection only */
        if (rx.pulse.code==IRR_PULSE_CODE(IRR_PULSE_OFS_RELEASE_TEST_LOAD) &&
            (unsigned)rx.pulse.value.sival_int==c->trial && atomic_load(&c->held) &&
            !atomic_exchange(&c->released,1)) {
            /* A semaphore has no priority donation to the audit owner. */
            sem_post(&c->release_gate);
        }
    }
    return NULL;
}

static void *audit_worker(void *arg)
{
    broker_contention_t *c=arg;
    int rc=verify_worker(IRR_PRIO_AUDIT);
    if (rc) { atomic_store(&c->error,rc); return NULL; }
    atomic_fetch_add(&c->ready,1);
    while (!atomic_load(&c->stop)) {
        uint64_t acquired=0, released=0, work_start=0, cpu=0, begin=0, generation=0;
        int max_prio=IRR_PRIO_AUDIT, trial_rc=0;
        unsigned trial;
        if (gate_wait(c,&c->arm_gate,mono_now_ns()+100*IRR_NS_PER_MS)) continue;
        if (atomic_load(&c->stop)) break;
        trial=c->trial;
        /* ARM has already been acknowledged. Acquire now and announce actual
         * readiness; a timer wake 20 ms before onset can arrive after the high
         * request on a jittery VM. The real request/LOCK_ATTEMPT handshake still
         * gates release and the identical 15 ms CPU work. No busy-wait lead-in. */
        trial_rc=pthread_mutex_lock(&c->mutex);
        if (trial_rc) { atomic_store(&c->error,trial_rc); atomic_store(&c->armed,0); continue; }
        acquired=mono_now_ns();
        atomic_store(&c->held,1);
        trial_rc=notify(c,IRR_PULSE_OFS_LOCK_HELD);
        if (!trial_rc) trial_rc=gate_wait(c,&c->release_gate,acquired+1000*IRR_NS_PER_MS);
        work_start=mono_now_ns(); begin=thread_cpu_ns();
        if (!begin) trial_rc=ENOTSUP;
        while (!trial_rc && !atomic_load(&c->stop)) {
            int policy; struct sched_param sp;
            /* Real finite thread-CPU demand, identical in every mode. */
            for (volatile unsigned i=0;i<256;i++) { }
            if (pthread_getschedparam(pthread_self(),&policy,&sp)) { trial_rc=EPERM; break; }
            if (sp.sched_curpriority>max_prio) max_prio=sp.sched_curpriority;
            cpu=thread_cpu_ns()-begin;
            if (cpu>=(uint64_t)c->cfg.lock_cpu_us*1000) break;
            if (mono_now_ns()-work_start>1000*IRR_NS_PER_MS) { trial_rc=ETIMEDOUT; break; }
        }
        if (!trial_rc && atomic_load(&c->stop)) trial_rc=ECANCELED;
        if (!trial_rc) c->generation++;
        generation=c->generation;
        released=mono_now_ns();
        atomic_store(&c->held,0);
        pthread_mutex_unlock(&c->mutex);
        /* All logging/file I/O is AFTER releasing the experimental mutex. */
        {
            char d[EVLOG_DETAIL_MAX];
            snprintf(d,sizeof d,"trial=%u protocol=%d prio_max=%d cpu_ns=%llu rc=%d",trial,c->protocol,max_prio,(unsigned long long)cpu,trial_rc);
            evlog_event_at(c->log,acquired,0,"broker_audit","LOCK_ACQUIRE",trial,EVLOG_NO_SEQ,d);
            evlog_event_at(c->log,released,0,"broker_audit","LOCK_RELEASE",trial,EVLOG_NO_SEQ,d);
            fprintf(c->results,"%u,%d,%llu,%llu,%llu,%llu,%d,%llu,%d\n",trial,c->protocol,
                (unsigned long long)acquired,(unsigned long long)work_start,(unsigned long long)released,
                (unsigned long long)cpu,max_prio,(unsigned long long)generation,trial_rc);
            fflush(c->results);
        }
        if (trial_rc) atomic_store(&c->error,trial_rc);
        atomic_store(&c->armed,0);
    }
    return NULL;
}

int broker_contention_create(broker_contention_t **out, const run_config_t *cfg, evlog_t *log)
{
    broker_contention_t *c=calloc(1,sizeof *c);
    mode_policy_t policy;
    char path[IRR_PATH_MAX+64], detail[100];
    int rc;
    *out=NULL;
    if (!c) return ENOMEM;
    c->cfg=*cfg; c->log=log; c->harness=-1; c->gate_chid=-1;
    atomic_init(&c->stop,0); atomic_init(&c->armed,0); atomic_init(&c->held,0);
    atomic_init(&c->released,0); atomic_init(&c->error,0); atomic_init(&c->attempted,0);
    atomic_init(&c->ready,0); atomic_init(&c->trial,0);
    rc=verify_worker(IRR_PRIO_BROKER);
    if (rc) { free(c); return rc; }
    run_mode_policy(cfg->mode,&policy);
    c->protocol=policy.broker_mutex_inherit ? RT_MUTEX_INHERIT : RT_MUTEX_NONE;
    rc=rt_mutex_init(&c->mutex,c->protocol); /* explicitly set AND read back */
    if (rc) { free(c); return rc; }
    if (sem_init(&c->arm_gate,0,0)==-1) { rc=errno; goto fail_mutex; }
    if (sem_init(&c->release_gate,0,0)==-1) { rc=errno; goto fail_arm; }
    snprintf(path,sizeof path,"%s/p3-audit.csv",cfg->evidence_dir);
    c->results=fopen(path,"w");
    if (!c->results) { rc=errno; goto fail_release; }
    fputs("trial,protocol,acquired_ns,work_start_ns,released_ns,cpu_ns,max_priority,generation,rc\n",c->results);
    if (policy.test_channels_enabled) {
        /* No kernel IPC priority inheritance on this control-only channel.
         * The application broker channel retains its default inheritance. */
        c->gate_chid=ChannelCreate(_NTO_CHF_FIXED_PRIORITY);
        if (c->gate_chid==-1) { rc=errno; goto fail; }
        /* Gate is addressed by chid from the metadata, never via name_open. */
        rc=rt_thread_create(&c->listener,"p3_gate",IRR_PRIO_HARNESS_GATE,gate_listener,c);
        if (rc) goto fail;
        c->listener_started=1;
    }
    rc=rt_thread_create(&c->audit,"p3_audit",IRR_PRIO_AUDIT,audit_worker,c);
    if (rc) goto fail;
    c->audit_started=1;
    {
        uint64_t end=mono_now_ns()+1000*IRR_NS_PER_MS;
        while (atomic_load(&c->ready)!=(1+c->listener_started) && !atomic_load(&c->error) && mono_now_ns()<end)
            mono_sleep_until(mono_now_ns()+IRR_NS_PER_MS);
        rc=atomic_load(&c->error);
        if (!rc && atomic_load(&c->ready)!=(1+c->listener_started)) rc=ETIMEDOUT;
        if (rc) goto fail;
    }
    snprintf(path,sizeof path,"%s/p3-broker-meta.csv",cfg->evidence_dir);
    {
        FILE *f=fopen(path,"w");
        if (!f) { rc=errno; goto fail; }
        fprintf(f,"pid,receiver_tid,audit_tid,gate_chid,protocol\n%d,%llu,%llu,%d,%d\n",getpid(),
            (unsigned long long)(uintptr_t)pthread_self(),(unsigned long long)(uintptr_t)c->audit,
            c->gate_chid,c->protocol);
        if (fclose(f)) { rc=EIO; goto fail; }
    }
    snprintf(detail,sizeof detail,"protocol=%s readback=verified audit_prio=10 gate_prio=42",c->protocol ? "INHERIT":"NONE");
    evlog_event(log,"broker","MUTEX_PROTOCOL",0,EVLOG_NO_SEQ,detail);
    *out=c; return 0;
fail:
    broker_contention_destroy(c); return rc;
fail_release: sem_destroy(&c->release_gate);
fail_arm: sem_destroy(&c->arm_gate);
fail_mutex: pthread_mutex_destroy(&c->mutex); free(c); return rc;
}

void broker_contention_destroy(broker_contention_t *c)
{
    if (!c) return;
    atomic_store(&c->stop,1);
    sem_post(&c->arm_gate); sem_post(&c->release_gate);
    if (c->listener_started) pthread_join(c->listener,NULL);
    if (c->audit_started) pthread_join(c->audit,NULL);
    if (c->gate_chid>=0) ChannelDestroy(c->gate_chid);
    if (c->harness>=0) name_close(c->harness);
    if (c->results) fclose(c->results);
    sem_destroy(&c->release_gate); sem_destroy(&c->arm_gate);
    pthread_mutex_destroy(&c->mutex); free(c);
}

int broker_contention_arm(broker_contention_t *c, const uint8_t *p)
{
    uint64_t now=mono_now_ns(), to=100*IRR_NS_PER_MS, target=ipc_get64(p);
    int rc;
    if (c->cfg.mode==RUN_MODE_NORMAL) return EACCES;
    if (atomic_load(&c->error)) return atomic_load(&c->error);
    if (target<now+20*IRR_NS_PER_MS || target>now+2000*IRR_NS_PER_MS ||
        ipc_get32(p+8)!=c->cfg.lock_cpu_us || ipc_get32(p+12)!=c->cfg.stress_cpu_us) return EINVAL;
    if (atomic_load(&c->armed)) return EBUSY;
    /* One receiver owns arm/sequence; release/acquire publication via semaphore. */
    if (c->harness<0) {
        if (TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_SEND|_NTO_TIMEOUT_REPLY,NULL,&to,NULL)==-1) return errno;
        c->harness=name_open(IRR_TEST_CHANNEL_NAME,_NAME_FLAG_COF_CLOEXEC);
        rc=c->harness<0 ? errno : 0;
        TimerTimeout(CLOCK_MONOTONIC,0,NULL,NULL,NULL);
        if (rc) return rc;
    }
    c->trial++; c->target=target;
    atomic_store(&c->released,0); atomic_store(&c->attempted,0); atomic_store(&c->armed,1);
    return 0;
}
void broker_contention_commit_arm(broker_contention_t *c) { sem_post(&c->arm_gate); }
void broker_contention_abort_arm(broker_contention_t *c) { atomic_store(&c->armed,0); }
void broker_contention_status(broker_contention_t *c, uint8_t *p)
{
    ipc_put32(p,(uint32_t)atomic_load(&c->armed));
    ipc_put32(p+4,(uint32_t)atomic_load(&c->held));
    /* Stress runs in another process; release of our gate is not proof it ran. */
    ipc_put32(p+8,0); ipc_put32(p+12,0);
}

int broker_contention_access(broker_contention_t *c, rcvid_t id, const ipc_frame_t *f)
{
    uint64_t start=mono_now_ns(), end=start+2000*IRR_NS_PER_MS, acquired;
    int rc, diagnostic=f->type==IRR_MSG_GET_SNAPSHOT && f->role==IRR_ROLE_TEST_HARNESS;
    int baseline=c->cfg.mode==RUN_MODE_BASELINE || c->cfg.mode==RUN_MODE_PI_ONLY;
    int wait=atomic_load(&c->armed) && (diagnostic || (baseline && f->type==IRR_MSG_SAFETY_STOP_REQUEST));
    if (!wait) return 0; /* fixed safety ACK never waits on the injected audit hold */
    if (!atomic_exchange(&c->attempted,1)) {
        rc=notify(c,IRR_PULSE_OFS_BROKER_LOCK_ATTEMPT);
        if (rc) return rc;
    }
    do {
        struct _msg_info info;
        struct timespec to=monotonic_after(1);
        /* Slices let the real receiver return to service cancellation pulses.
         * No deferred worker retains rcvid or replies after cancellation. */
        if (MsgInfo(id,&info)==-1) return -1;
        if (info.flags&_NTO_MI_UNBLOCK_REQ) return -1;
        rc=pthread_mutex_timedlock_monotonic(&c->mutex,&to);
        if (!rc) break;
        if (rc!=ETIMEDOUT) return rc;
    } while (!atomic_load(&c->stop) && mono_now_ns()<end);
    acquired=mono_now_ns();
    if (!rc) {
        uint64_t generation=c->generation;
        char d[EVLOG_DETAIL_MAX];
        pthread_mutex_unlock(&c->mutex);
        snprintf(d,sizeof d,"wait_ns=%llu generation=%llu",(unsigned long long)(acquired-start),(unsigned long long)generation);
        evlog_event_at(c->log,start,0,"broker","LOCK_WAIT",f->seq,EVLOG_NO_SEQ,d);
        evlog_event_at(c->log,acquired,0,"broker","LOCK_ACQUIRE",f->seq,EVLOG_NO_SEQ,d);
    }
    return atomic_load(&c->stop) ? ECANCELED : rc;
}
