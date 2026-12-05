/* P2 target tests (qnx_tests p2). Run on the QNX target:
 *     qnx_tests p2 --out p2-results.csv
 * These cover the target-side parts of T06, T08, T09, the M4 stress budget
 * and T25. T07, T16-T19 and T21 need the integrated three-process run. */
#include "qnx_tests.h"

#ifdef __QNX__
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/wait.h>

#include "irrigation/config.h"
#include "irrigation/contract.h"
#include "irrigation/metrics.h"
#include "irrigation/rt.h"
#include "irrigation/stress.h"
#include "../../src/edge/control/pump_core.h"

#define MS(x) ((uint64_t)(x) * IRR_NS_PER_MS)

/* ---- T06/T08 (target build of the pump state machine) -------------------- */
static sensor_snapshot_t snap(uint64_t seq, uint16_t m, uint64_t lv, uint16_t f)
{
    sensor_snapshot_t s;
    memset(&s, 0, sizeof s);
    s.seq = seq;
    s.last_valid_moisture_ns = lv;
    s.sampled_ns = s.published_ns = lv;
    s.moisture_bp = m;
    s.quality_flags = f;
    return s;
}

static qt_verdict_t p2_t06(char *o, size_t cap)
{
    pump_core_t p;
    sensor_snapshot_t s;
    int bad = 0;
    pump_core_init(&p, 2000, 8000, 3, MS(350), MS(1));
    bad += p.state != PUMP_OFF;
    s = snap(1, 2001, MS(100), SENSOR_Q_VALID);
    pump_core_on_sample(&p, &s, MS(101));
    bad += p.state != PUMP_OFF;
    s = snap(2, 2000, MS(200), SENSOR_Q_VALID);
    pump_core_on_sample(&p, &s, MS(201));
    bad += p.state != PUMP_ON;
    s = snap(3, 7999, MS(300), SENSOR_Q_VALID);
    pump_core_on_sample(&p, &s, MS(301));
    bad += p.state != PUMP_ON;
    s = snap(4, 8000, MS(400), SENSOR_Q_VALID);
    pump_core_on_sample(&p, &s, MS(401));
    bad += p.state != PUMP_OFF;
    snprintf(o, cap, "boot OFF; 2001 OFF; 2000 ON; 7999 ON; 8000 OFF; failures=%d", bad);
    return bad ? QT_FAIL : QT_PASS;
}

static qt_verdict_t p2_t08(char *o, size_t cap)
{
    pump_core_t p;
    sensor_snapshot_t s;
    int bad = 0;
    pump_core_init(&p, 2000, 8000, 3, MS(350), MS(1));
    s = snap(1, 1500, MS(1000), SENSOR_Q_VALID);
    pump_core_on_sample(&p, &s, MS(1001));
    bad += pump_core_on_stale(&p, MS(1350)) != (PC_EV_OFF | PC_EV_LATCH);
    s = snap(2, 1500, MS(2000), SENSOR_Q_VALID);
    pump_core_on_sample(&p, &s, MS(2001));
    s = snap(3, 1500, MS(2000), SENSOR_Q_VALID); /* duplicate acquisition */
    pump_core_on_sample(&p, &s, MS(2002));
    s = snap(4, 1500, MS(2100), SENSOR_Q_VALID);
    pump_core_on_sample(&p, &s, MS(2101));
    bad += p.state != PUMP_FAULT_LATCHED;        /* only 2 distinct so far */
    s = snap(5, 0, MS(2100), 0);                 /* invalid resets */
    pump_core_on_sample(&p, &s, MS(2150));
    bad += p.recovery_count != 0;
    s = snap(6, 1500, MS(2200), SENSOR_Q_VALID);
    pump_core_on_sample(&p, &s, MS(2201));
    s = snap(7, 1500, MS(2300), SENSOR_Q_VALID);
    pump_core_on_sample(&p, &s, MS(2301));
    s = snap(8, 1500, MS(2400), SENSOR_Q_VALID);
    bad += pump_core_on_sample(&p, &s, MS(2401)) != (PC_EV_RECOVERED | PC_EV_ON);
    snprintf(o, cap, "latch on stale; duplicate/invalid do not recover; 3 distinct recover; failures=%d", bad);
    return bad ? QT_FAIL : QT_PASS;
}

/* ---- T09a: FIFO priority readback for the P2 thread set ------------------- */
struct pr { int want, got, rc; };
static void *pr_main(void *a)
{
    struct pr *p = a;
    p->rc = rt_verify_self(p->want, &p->got);
    return NULL;
}
static qt_verdict_t p2_t09_prio(char *o, size_t cap)
{
    int prios[] = { IRR_PRIO_WATCHDOG, IRR_PRIO_ACTUATOR, IRR_PRIO_SAFETY_NOTIFY,
                    IRR_PRIO_ANOMALY_RX, IRR_PRIO_STRESS, IRR_PRIO_LOG_WRITER,
                    IRR_PRIO_HARNESS_GATE };
    size_t i, n = sizeof prios / sizeof prios[0];
    size_t off = 0;
    int bad = 0;
    for (i = 0; i < n; i++) {
        pthread_t t;
        struct pr p = { prios[i], -1, -1 };
        if (rt_thread_create(&t, "p2_prio", p.want, pr_main, &p) != 0) {
            bad++;
            continue;
        }
        pthread_join(t, NULL);
        bad += p.rc != 0;
        off += (size_t)snprintf(o + off, off < cap ? cap - off : 0, "%d->%d ", p.want, p.got);
    }
    return bad ? QT_FAIL : QT_PASS;
}

/* ---- T09b: preemption of a busy medium thread by the periodic watchdog ---- */
static volatile int busy_stop;
static void *busy_main(void *a)
{
    volatile uint64_t x = 0;
    (void)a;
    while (!busy_stop)
        x++;
    return NULL;
}
static qt_verdict_t p2_t09_preempt(char *o, size_t cap)
{
    const uint64_t period = MS(20);
    const int n = 25;
    struct sigevent ev;
    struct itimerspec its;
    struct _pulse p;
    timer_t tid;
    pthread_t busy;
    uint64_t start, max_lat = 0;
    int chid, coid, k, got = 0;

    if (rt_set_self(IRR_PRIO_WATCHDOG) != 0) {
        snprintf(o, cap, "cannot set prio %d", IRR_PRIO_WATCHDOG);
        return QT_BLOCKED;
    }
    chid = ChannelCreate(0);
    coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    SIGEV_PULSE_INIT(&ev, coid, IRR_PRIO_WATCHDOG, IRR_PULSE_CODE(IRR_PULSE_OFS_TIMER), 0);
    if (chid == -1 || coid == -1 || timer_create(CLOCK_MONOTONIC, &ev, &tid) != 0) {
        snprintf(o, cap, "setup errno=%d", errno);
        return QT_FAIL;
    }
    busy_stop = 0;
    if (rt_thread_create(&busy, "p2_busy20", IRR_PRIO_STRESS, busy_main, NULL) != 0) {
        snprintf(o, cap, "busy thread create failed");
        return QT_FAIL;
    }
    start = mono_now_ns() + period;
    ns_to_timespec(start, &its.it_value);
    ns_to_timespec(period, &its.it_interval);
    timer_settime(tid, TIMER_ABSTIME, &its, NULL);
    for (k = 0; k < n; k++) {
        uint64_t lat;
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1)
            break;
        lat = mono_now_ns() - (start + (uint64_t)k * period);
        if (lat > max_lat)
            max_lat = lat;
        got++;
    }
    busy_stop = 1;
    pthread_join(busy, NULL);
    timer_delete(tid);
    ConnectDetach(coid);
    ChannelDestroy(chid);
    snprintf(o, cap, "prio-40 timer jobs=%d/%d while prio-20 busy; max release latency_us=%llu",
             got, n, (unsigned long long)(max_lat / 1000));
    /* criterion: every release served within its own 20 ms period */
    return (got == n && max_lat < period) ? QT_PASS : QT_FAIL;
}

/* ---- M4 stress budget ------------------------------------------------------ */
static qt_verdict_t p2_stress_budget(char *o, size_t cap)
{
    run_config_t cfg;
    evlog_t *log = NULL;
    stress_t *s = NULL;
    uint64_t cpu = 0, wall = 0;
    int rc;
    memset(&cfg, 0, sizeof cfg);
    cfg.stress_cpu_us = 50000;
    cfg.mode = RUN_MODE_BASELINE;
    snprintf(cfg.run_id, sizeof cfg.run_id, "1-p2-tests");
    snprintf(cfg.evidence_dir, sizeof cfg.evidence_dir, "/tmp/irr-p2-tests");
    if ((rc = evlog_open(&log, &cfg, "p2_tests", 1024, 64)) != 0 ||
        (rc = stress_create(&s, &cfg, log)) != 0 || (rc = stress_start(s)) != 0) {
        snprintf(o, cap, "setup rc=%d", rc);
        return QT_FAIL;
    }
    rc = stress_trigger(s, 1);
    if (rc == 0)
        rc = stress_wait_done(s, 1, mono_now_ns() + MS(3000), &cpu, &wall);
    stress_stop(s);
    stress_destroy(s);
    evlog_close(log);
    snprintf(o, cap, "budget_us=50000 cpu_us=%llu wall_us=%llu rc=%d",
             (unsigned long long)(cpu / 1000), (unsigned long long)(wall / 1000), rc);
    return (rc == 0 && cpu >= MS(50) && cpu < MS(60)) ? QT_PASS : QT_FAIL;
}

/* ---- T25: isolated bounded lock-cycle diagnostic (child process) ---------- */
static pthread_mutex_t mA, mB;
static pthread_barrier_t bar;
struct cyc { int first_a, timed_out; uint64_t wait_ns; };

static void *cyc_main(void *arg)
{
    struct cyc *c = arg;
    pthread_mutex_t *first = c->first_a ? &mA : &mB, *second = c->first_a ? &mB : &mA;
    struct timespec abs;
    uint64_t t0;
    int rc;
    pthread_mutex_lock(first);
    pthread_barrier_wait(&bar); /* both hold their first lock: a real cycle */
    t0 = mono_now_ns();
    ns_to_timespec(t0 + MS(200), &abs);
    rc = pthread_mutex_timedlock_monotonic(second, &abs);
    c->wait_ns = mono_now_ns() - t0;
    c->timed_out = (rc == ETIMEDOUT);
    if (rc == 0)
        pthread_mutex_unlock(second);
    pthread_mutex_unlock(first);
    return NULL;
}

static void *ordered_main(void *arg)
{
    int i;
    (void)arg;
    for (i = 0; i < 1000; i++) {
        pthread_mutex_lock(&mA); /* global order: A then B */
        pthread_mutex_lock(&mB);
        pthread_mutex_unlock(&mB);
        pthread_mutex_unlock(&mA);
    }
    return NULL;
}

static int t25_child(void)
{
    pthread_t t1, t2;
    struct cyc c1 = { 1, 0, 0 }, c2 = { 0, 0, 0 };
    rt_mutex_init(&mA, RT_MUTEX_INHERIT);
    rt_mutex_init(&mB, RT_MUTEX_INHERIT);
    pthread_barrier_init(&bar, NULL, 2);
    pthread_create(&t1, NULL, cyc_main, &c1);
    pthread_create(&t2, NULL, cyc_main, &c2);
    pthread_join(t1, NULL);
    pthread_join(t2, NULL);
    printf("T25 cycle: A->B timed_out=%d wait_us=%llu; B->A timed_out=%d wait_us=%llu\n",
           c1.timed_out, (unsigned long long)(c1.wait_ns / 1000), c2.timed_out,
           (unsigned long long)(c2.wait_ns / 1000));
    pthread_create(&t1, NULL, ordered_main, NULL);
    pthread_create(&t2, NULL, ordered_main, NULL);
    pthread_join(t1, NULL);
    pthread_join(t2, NULL);
    printf("T25 ordered: 2x1000 A->B acquisitions completed\n");
    fflush(stdout);
    /* exit 0 only if the cycle was really observed (at least one timed out) */
    return (c1.timed_out || c2.timed_out) ? 0 : 1;
}

static qt_verdict_t p2_t25(char *o, size_t cap)
{
    pid_t pid = fork();
    uint64_t deadline;
    int status = 0;
    if (pid < 0) {
        snprintf(o, cap, "fork errno=%d", errno);
        return QT_FAIL;
    }
    if (pid == 0)
        _exit(t25_child());
    deadline = mono_now_ns() + MS(3000);
    for (;;) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid)
            break;
        if (mono_now_ns() > deadline) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            snprintf(o, cap, "child exceeded external 3 s timeout; killed");
            return QT_FAIL;
        }
        delay(10);
    }
    snprintf(o, cap, "isolated child exit=%d (see child stdout for wait times)",
             WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? QT_PASS : QT_FAIL;
}

static const qt_case_t P2_CASES[] = {
    { "T06", "pump boundaries (target build)", p2_t06 },
    { "T08", "latch and recovery (target build)", p2_t08 },
    { "T09a", "FIFO priority readback for P2 threads", p2_t09_prio },
    { "T09b", "prio-40 timer preempts prio-20 busy thread", p2_t09_preempt },
    { "M4-STRESS", "stress worker CPU budget", p2_stress_budget },
    { "T25", "isolated bounded lock-cycle diagnostic", p2_t25 },
};

const qt_suite_t p2_suite = { "p2", P2_CASES, sizeof P2_CASES / sizeof P2_CASES[0] };

#endif /* __QNX__ */
