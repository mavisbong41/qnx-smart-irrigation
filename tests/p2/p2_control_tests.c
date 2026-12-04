/* P2 control component tests on QNX (P2-03, P2-05, P2-07, P2-10).
 *
 * Runs the real control module (src/edge/control/control.c: watchdog 40,
 * actuator 38, notify 32, PI ctl lock) and the real M4 stress worker (prio 20)
 * against a scripted sensor TEST DOUBLE (tests/p2/sensor_double.c).
 *
 * Without --broker-pid every case runs with no broker client (NULL), i.e. the
 * broker is unavailable for the whole run. With --broker-pid PID the B-* cases
 * open a real EDGE client (P3's ipc_client.c) to the running P3
 * ipc_security_broker and may freeze (SIGSTOP/SIGCONT) or kill (SIGKILL) that
 * broker process around the stale onset. The broker must have been started
 * with the same --run-id and with the case's mode (tests/p2/run_broker_cases.sh).
 *
 * This is component-level evidence for the P2 safety path. It is NOT the
 * integrated three-process experiment: P1's sensor is a test double and the
 * P3-07 contended broker mutex does not exist yet, so CP1 (priority inversion)
 * is not exercised; the B-*-stall cases exercise CP2 (blocking synchronous IPC).
 *
 *   p2_control_tests --config FILE --run-id NONCE-NAME --mode resolution
 *                    --evidence-dir DIR [--out results.csv] [--trials N]
 *                    [--only CASE] [--broker-pid PID]
 *
 * Writes DIR/<case>/events-p2ctl.csv + jobs-p2ctl.csv (evlog, raw QNX
 * timestamps), DIR/stale-trials.csv (one row per stale trial) and the
 * RESULT lines (stdout and --out). Exit 0 only if every case PASSes. */
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/stat.h>

#include "irrigation/config.h"
#include "irrigation/contract.h"
#include "irrigation/control.h"
#include "irrigation/ipc.h"
#include "irrigation/metrics.h"
#include "irrigation/rt.h"
#include "irrigation/stress.h"
#include "../../src/edge/control/control_internal.h"
#include "sensor_double.h"

#define MS(x) ((uint64_t)(x) * IRR_NS_PER_MS)
#define DRY_BP 1500
#define WET_BP 9000
#define MAX_TRIALS 200
#define MONITOR_PRIO 14 /* below main (15): observes, never perturbs the RT set */
#define LOG_CAP 16384
#define LOG_RESERVE 512

typedef enum { V_PASS = 0, V_FAIL = 1, V_BLOCKED = 2 } verdict_t;

static run_config_t g_base;
static FILE *g_out, *g_trials;
static int g_trials_n = 20;
static pid_t g_broker_pid = 0; /* --broker-pid: real P3 broker for B-* cases */

/* ------------------------------------------------------------ fixture */

typedef struct {
    run_config_t cfg;
    evlog_t *log;
    sensor_ctx_t *s;
    control_ctx_t *c;
    stress_t *st;
    ipc_client_t *ipc;   /* real EDGE client when the case uses the broker */
    /* invariant monitor */
    pthread_t mon;
    int mon_started;
    volatile int mon_stop;
    uint64_t mon_polls, mon_violations, mon_first_violation_age;
    uint64_t wd_period_ns, stale_ns;
} fx_t;

static void *monitor_main(void *arg)
{
    fx_t *f = arg;
    /* Safety invariant: the pump must never stay ON with moisture data older
     * than stale + one watchdog period + 10 ms dispatch tolerance. */
    const uint64_t limit = f->stale_ns + f->wd_period_ns + MS(10);
    while (!f->mon_stop) {
        pump_snapshot_t ps;
        uint64_t now;
        if (control_snapshot(f->c, &ps) == 0) {
            now = mono_now_ns();
            f->mon_polls++;
            if (ps.state == PUMP_ON && ps.last_valid_moisture_ns != 0 &&
                now > ps.last_valid_moisture_ns &&
                now - ps.last_valid_moisture_ns > limit) {
                if (f->mon_violations == 0)
                    f->mon_first_violation_age = now - ps.last_valid_moisture_ns;
                f->mon_violations++;
            }
        }
        mono_sleep_until(mono_now_ns() + MS(2));
    }
    return NULL;
}

static int fx_open(fx_t *f, const char *tag, run_mode_t mode, int with_stress, int broker,
                   char *err, size_t cap)
{
    int rc;
    memset(f, 0, sizeof *f);
    f->cfg = g_base;
    f->cfg.mode = mode;
    if (snprintf(f->cfg.evidence_dir, sizeof f->cfg.evidence_dir, "%s/%s",
                 g_base.evidence_dir, tag) >= (int)sizeof f->cfg.evidence_dir) {
        snprintf(err, cap, "evidence path too long");
        return ENAMETOOLONG;
    }
    f->wd_period_ns = MS(f->cfg.watchdog_period_ms);
    f->stale_ns = MS(f->cfg.stale_ms);
    if ((rc = evlog_open(&f->log, &f->cfg, "p2ctl", LOG_CAP, LOG_RESERVE)) != 0 ||
        (rc = evlog_start_writer(f->log, IRR_PRIO_LOG_WRITER)) != 0) {
        snprintf(err, cap, "evlog rc=%d", rc);
        return rc;
    }
    if ((rc = sensor_create(&f->s, &f->cfg, -1)) != 0) {
        snprintf(err, cap, "sensor_double create rc=%d", rc);
        return rc;
    }
    if (broker) {
        int i;
        for (i = 0, rc = ESRCH; i < 20 && rc != 0; i++) {
            rc = ipc_open(&f->ipc, IRR_ROLE_EDGE, &f->cfg);
            if (rc != 0)
                mono_sleep_until(mono_now_ns() + MS(100));
        }
        if (rc != 0) {
            snprintf(err, cap, "ipc_open EDGE rc=%d", rc);
            return rc;
        }
    }
    if ((rc = control_create(&f->c, &f->cfg, f->s, f->ipc)) != 0) {
        snprintf(err, cap, "control_create rc=%d", rc);
        return rc;
    }
    control_attach_log(f->c, f->log);
    if (with_stress) {
        if ((rc = stress_create(&f->st, &f->cfg, f->log)) != 0 ||
            (rc = stress_start(f->st)) != 0) {
            snprintf(err, cap, "stress rc=%d", rc);
            return rc;
        }
    }
    if ((rc = sensor_start(f->s)) != 0) {
        snprintf(err, cap, "sensor_double start rc=%d", rc);
        return rc;
    }
    if ((rc = control_start(f->c)) != 0) {
        snprintf(err, cap, "control_start rc=%d", rc);
        return rc;
    }
    if ((rc = rt_thread_create(&f->mon, "p2ctl_monitor", MONITOR_PRIO, monitor_main, f)) != 0) {
        snprintf(err, cap, "monitor rc=%d", rc);
        return rc;
    }
    f->mon_started = 1;
    return 0;
}

static void fx_close(fx_t *f)
{
    if (f->mon_started) {
        f->mon_stop = 1;
        pthread_join(f->mon, NULL);
        f->mon_started = 0;
    }
    if (f->s)
        sensor_stop(f->s);
    if (f->c) {
        control_stop(f->c);
        control_destroy(f->c);
        f->c = NULL;
    }
    if (f->st) {
        stress_stop(f->st);
        stress_destroy(f->st);
        f->st = NULL;
    }
    if (f->s) {
        sensor_destroy(f->s);
        f->s = NULL;
    }
    if (f->ipc) {
        ipc_close(f->ipc); /* control threads are joined: no request in flight */
        f->ipc = NULL;
    }
    if (f->log) {
        evlog_close(f->log);
        f->log = NULL;
    }
}

static int wait_state(fx_t *f, uint16_t want, uint64_t abs_ns, pump_snapshot_t *out)
{
    for (;;) {
        control_snapshot(f->c, out);
        if (out->state == want)
            return 0;
        if (mono_now_ns() >= abs_ns)
            return ETIMEDOUT;
        mono_sleep_until(mono_now_ns() + MS(2));
    }
}

static void settle(void) { mono_sleep_until(mono_now_ns() + MS(25)); }

static int cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

/* nearest-rank percentile on a sorted array */
static uint64_t pct(const uint64_t *v, int n, int p)
{
    int k = (p * n + 99) / 100;
    if (k < 1)
        k = 1;
    return v[k - 1];
}

/* Common end-of-case checks: thread health (priority readback), log drops,
 * invariant monitor. Appends to the observation. Returns failures. */
static int fx_checks(fx_t *f, char *o, size_t cap, int expect_violations)
{
    uint64_t crit = 0, drop = evlog_dropped(f->log, &crit);
    control_stats_t cs;
    int h = control_health(f->c), bad = 0;
    size_t n = strlen(o);
    control_get_stats(f->c, &cs);
    bad += h != 0;
    bad += crit != 0;
    bad += !expect_violations && f->mon_violations != 0;
    snprintf(o + n, n < cap ? cap - n : 0,
             "; health=%d wd_jobs=%llu wd_miss=%llu act_jobs=%llu act_miss=%llu"
             " notify_sent=%llu notify_failed=%llu notify_timeouts=%llu log_drop=%llu"
             " crit_drop=%llu monitor_polls=%llu stale_on_violations=%llu",
             h, (unsigned long long)cs.watchdog_jobs, (unsigned long long)cs.watchdog_misses,
             (unsigned long long)cs.actuator_jobs, (unsigned long long)cs.actuator_misses,
             (unsigned long long)cs.notify_sent, (unsigned long long)cs.notify_failed,
             (unsigned long long)cs.notify_timeouts, (unsigned long long)drop,
             (unsigned long long)crit, (unsigned long long)f->mon_polls,
             (unsigned long long)f->mon_violations);
    return bad;
}

/* -------------------------------- T07-C / T21-C / CP2: stale -> OFF */

typedef enum { INJ_NONE = 0, INJ_STALL = 1, INJ_KILL = 2 } inj_t;

typedef struct {
    run_mode_t mode;
    const char *tag;
    int broker;       /* real EDGE client to the P3 broker */
    inj_t inj;        /* broker fault injected 30 ms before each stale onset */
    uint32_t hold_ms; /* STALL: SIGCONT this long after onset */
    int expect_miss;  /* baseline/pi_only + STALL: OFF must wait for the broker */
    int trials;       /* 0 = --trials */
} scen_t;

static int broker_signal(int sig)
{
    if (g_broker_pid <= 0)
        return ESRCH;
    return kill(g_broker_pid, sig) == 0 ? 0 : errno;
}

/* Broker thread states as reported by the QNX pidin utility (the same
 * kernel view pidin prints; qnxuser may not devctl another process's
 * /proc/<pid>/ctl on QNX 8). No message is sent to the broker, so the check
 * cannot itself be captured by a stopped server.
 * 1 = the receive thread (tid 1, the broker's MsgReceive loop) is STOPPED,
 * 2 = no threads (process gone), 0 = otherwise. Other broker threads (its
 * prio-8 log writer) may stop later; they never reply to clients.
 * *nthreads gets the thread count (negative errno if pidin could not run). */
static int broker_proc_state(int *nthreads)
{
    char cmd[64], line[128];
    FILE *p;
    int n = 0, rx_stopped = 0;
    *nthreads = 0;
    snprintf(cmd, sizeof cmd, "pidin -p %ld -F \"%%I %%J\" 2>/dev/null", (long)g_broker_pid);
    p = popen(cmd, "r");
    if (p == NULL) {
        *nthreads = -errno;
        return 0;
    }
    while (fgets(line, sizeof line, p) != NULL) {
        long pid = 0;
        int tid = 0;
        char state[24] = "";
        if (sscanf(line, "%ld-%d %23s", &pid, &tid, state) != 3)
            continue; /* header */
        n++;
        if (tid == 1 && strcmp(state, "STOPPED") == 0)
            rx_stopped = 1;
    }
    pclose(p);
    *nthreads = n;
    if (n == 0)
        return 2;
    return rx_stopped ? 1 : 0;
}

/* After SIGSTOP/SIGKILL, prove the fault is in force before the stale onset.
 * Returns microseconds until it was observed, or -1 if not by abs_limit. */
static int verify_broker_fault(inj_t inj, uint64_t t_signal, uint64_t abs_limit, int *nthreads)
{
    for (;;) {
        int stt = broker_proc_state(nthreads);
        uint64_t now = mono_now_ns();
        if ((inj == INJ_STALL && stt == 1) || (inj == INJ_KILL && stt == 2))
            return (int)((now - t_signal) / 1000);
        if (now >= abs_limit)
            return -1;
        mono_sleep_until(now + MS(1));
    }
}

/* N stale trials, the medium-priority M4 burn (stress_cpu_us of thread CPU at
 * prio 20) released 50 ms before each onset.
 * expect_miss == 0: every trial latches OFF (reason STALE) no earlier than
 *   onset and within shutdown_deadline_ms of onset.
 * expect_miss == 1: the deliberately unsafe baseline/pi_only path with a
 *   frozen broker: at onset + deadline the pump must still be ON with the OFF
 *   reserved (deadline miss reproduced), and OFF may only happen after the
 *   broker is resumed. Never ON again before recovery in either case. */
static verdict_t stale_run(const scen_t *sc, char *o, size_t cap)
{
    fx_t f;
    uint64_t lat[MAX_TRIALS];
    int n = 0, bad = 0, t, rc, miss_seen = 0, killed = 0;
    int trials = sc->trials ? sc->trials : g_trials_n;
    const uint64_t deadline = MS(g_base.shutdown_deadline_ms);
    char err[96] = "";
    size_t off;

    if (sc->broker && g_broker_pid <= 0) {
        snprintf(o, cap, "needs --broker-pid (P3 ipc_security_broker running in mode %s)",
                 run_mode_name(sc->mode));
        return V_BLOCKED;
    }
    if (fx_open(&f, sc->tag, sc->mode, 1, sc->broker, err, sizeof err) != 0) {
        snprintf(o, cap, "setup failed: %s", err);
        fx_close(&f);
        return V_FAIL;
    }
    for (t = 0; t < trials; t++) {
        pump_snapshot_t ps, mid;
        uint64_t lv, onset, off_ns, l, resumed = 0, t_sig = 0;
        uint64_t cpu = 0, wall = 0;
        int ok = 1, src, stopped = 0, sig_rc = 0, probe_n = 0, probe_rc = 0;

        memset(&mid, 0, sizeof mid);
        sd_set_feed(f.s, SD_FRESH, DRY_BP);
        if (wait_state(&f, PUMP_ON, mono_now_ns() + MS(1500), &ps) != 0) {
            bad++;
            fprintf(g_trials, "%s,%d,,,,,NO_ON,case=%s state=%u reason=%u\n",
                    run_mode_name(sc->mode), t, sc->tag, ps.state, ps.reason);
            continue;
        }
        mono_sleep_until(mono_now_ns() + MS(200));
        lv = sd_set_feed(f.s, SD_DROPOUT, 0); /* moisture stops; ambient continues */
        onset = lv + f.stale_ns;
        /* inject the broker fault before the M4 burn, then prove it is in force */
        mono_sleep_until(onset - MS(140)); /* after reports pause (onset-150) */
        t_sig = mono_now_ns();
        if (sc->inj == INJ_STALL) {
            sig_rc = broker_signal(SIGSTOP);
            stopped = (sig_rc == 0);
        } else if (sc->inj == INJ_KILL && !killed) {
            sig_rc = broker_signal(SIGKILL);
            killed = (sig_rc == 0);
        }
        if (sc->inj != INJ_NONE) {
            probe_n = verify_broker_fault(sc->inj, t_sig, onset - MS(55), &probe_rc);
            if (probe_n < 0)
                ok = 0; /* fault not proven before onset: trial is not valid */
        }
        mono_sleep_until(onset - MS(50));
        src = stress_trigger(f.st, (uint32_t)t);
        if (sc->expect_miss) {
            mono_sleep_until(onset + deadline + MS(5));
            control_snapshot(f.c, &mid);
            if (mid.state == PUMP_ON && (mid.flags & PUMP_F_STOP_PENDING))
                miss_seen++;
            else
                ok = 0;
            mono_sleep_until(onset + MS(sc->hold_ms));
            if (stopped) {
                resumed = mono_now_ns();
                broker_signal(SIGCONT);
                stopped = 0;
            }
            if (wait_state(&f, PUMP_FAULT_LATCHED, mono_now_ns() + MS(1500), &ps) != 0)
                ok = 0;
        } else {
            mono_sleep_until(onset + MS(250));
            control_snapshot(f.c, &ps);
            if (stopped) {
                mono_sleep_until(onset + MS(sc->hold_ms));
                resumed = mono_now_ns();
                broker_signal(SIGCONT);
                stopped = 0;
            }
        }
        off_ns = ps.changed_ns;
        if (ps.state != PUMP_FAULT_LATCHED || off_ns < onset || sig_rc != 0)
            ok = 0;
        if (!sc->expect_miss && ps.reason != REASON_STALE)
            ok = 0;
        if (sc->expect_miss && ps.reason != REASON_STALE && ps.reason != REASON_IPC_FAIL)
            ok = 0;
        l = off_ns >= onset ? off_ns - onset : 0;
        if (!sc->expect_miss && l > deadline)
            ok = 0;
        if (sc->expect_miss && (off_ns < resumed || l <= deadline))
            ok = 0;
        if (ok)
            lat[n++] = l;
        rc = stress_wait_done(f.st, (uint32_t)t + 1, mono_now_ns() + MS(2000), &cpu, &wall);
        fprintf(g_trials, "%s,%d,%llu,%llu,%llu,%llu,%s,case=%s inject=%d signal_rc=%d fault_seen_after_us=%d broker_threads=%d "
                "state=%u reason=%u at_deadline_state=%u at_deadline_flags=%u resumed_ns=%llu "
                "stress_rc=%d/%d stress_cpu_ns=%llu stress_wall_ns=%llu\n",
                run_mode_name(sc->mode), t, (unsigned long long)lv, (unsigned long long)onset,
                (unsigned long long)off_ns, (unsigned long long)l, ok ? "OK" : "FAIL", sc->tag,
                (int)sc->inj, sig_rc, probe_n, probe_rc, ps.state, ps.reason, mid.state, mid.flags,
                (unsigned long long)resumed, src, rc, (unsigned long long)cpu,
                (unsigned long long)wall);
        bad += !ok;
        /* recovery: 3 distinct fresh wet samples clear the latch to OFF */
        sd_set_feed(f.s, SD_FRESH, WET_BP);
        if (wait_state(&f, PUMP_OFF, mono_now_ns() + MS(1000), &ps) != 0 ||
            ps.reason != REASON_RECOVERED) {
            bad++;
            fprintf(g_trials, "%s,%d,,,,,NO_RECOVERY,case=%s state=%u reason=%u\n",
                    run_mode_name(sc->mode), t, sc->tag, ps.state, ps.reason);
        }
    }
    fflush(g_trials);
    qsort(lat, (size_t)n, sizeof lat[0], cmp_u64);
    off = (size_t)snprintf(o, cap, "mode=%s broker=%s inject=%s trials=%d ok=%d",
                           run_mode_name(sc->mode), sc->broker ? "P3" : "none",
                           sc->inj == INJ_STALL ? "SIGSTOP"
                           : sc->inj == INJ_KILL ? "SIGKILL" : "none",
                           trials, n);
    if (sc->expect_miss)
        off += (size_t)snprintf(o + off, off < cap ? cap - off : 0,
                                " deadline_miss_reproduced=%d hold_ms=%u", miss_seen, sc->hold_ms);
    if (n > 0)
        snprintf(o + off, off < cap ? cap - off : 0,
                 " onset_to_OFF_us min=%llu median=%llu p95=%llu max=%llu limit_us=%llu"
                 " (nearest-rank; M4 burn %u us at prio 20 overlapping onset)",
                 (unsigned long long)(lat[0] / 1000), (unsigned long long)(pct(lat, n, 50) / 1000),
                 (unsigned long long)(pct(lat, n, 95) / 1000),
                 (unsigned long long)(lat[n - 1] / 1000), (unsigned long long)(deadline / 1000),
                 g_base.stress_cpu_us);
    bad += fx_checks(&f, o, cap, sc->expect_miss);
    fx_close(&f);
    return (bad || n != trials) ? V_FAIL : V_PASS;
}

#define SCEN_CASE(fn, ...)                                       \
    static verdict_t fn(char *o, size_t cap)                     \
    {                                                            \
        static const scen_t sc = { __VA_ARGS__ };                \
        return stale_run(&sc, o, cap);                           \
    }

SCEN_CASE(t07_resolution, RUN_MODE_RESOLUTION, "t07-resolution", 0, INJ_NONE, 0, 0, 0)
SCEN_CASE(t07_ipc_only, RUN_MODE_IPC_ONLY, "t07-ipc_only", 0, INJ_NONE, 0, 0, 0)
SCEN_CASE(t07_normal, RUN_MODE_NORMAL, "t07-normal", 0, INJ_NONE, 0, 0, 0)
/* real P3 broker, same fault and the same M4 load */
SCEN_CASE(b_resolution, RUN_MODE_RESOLUTION, "b-resolution", 1, INJ_NONE, 0, 0, 0)
SCEN_CASE(b_baseline, RUN_MODE_BASELINE, "b-baseline", 1, INJ_NONE, 0, 0, 0)
SCEN_CASE(b_pi_only, RUN_MODE_PI_ONLY, "b-pi_only", 1, INJ_NONE, 0, 0, 0)
SCEN_CASE(b_resolution_stall, RUN_MODE_RESOLUTION, "b-resolution-stall", 1, INJ_STALL, 300, 0, 0)
SCEN_CASE(b_ipc_only_stall, RUN_MODE_IPC_ONLY, "b-ipc_only-stall", 1, INJ_STALL, 300, 0, 0)
SCEN_CASE(b_baseline_stall, RUN_MODE_BASELINE, "b-baseline-stall", 1, INJ_STALL, 500, 1, 0)
SCEN_CASE(b_pi_only_stall, RUN_MODE_PI_ONLY, "b-pi_only-stall", 1, INJ_STALL, 500, 1, 0)
SCEN_CASE(b_resolution_kill, RUN_MODE_RESOLUTION, "b-resolution-kill", 1, INJ_KILL, 0, 0, 0)

/* ---------------------------------- T08-C: recovery with real threads */

static verdict_t t08_recovery(char *o, size_t cap)
{
    fx_t f;
    pump_snapshot_t ps;
    char err[96] = "";
    int bad = 0;
    uint64_t p, lv;
    size_t off = 0;
#define STEP(cond, label)                                                            \
    do {                                                                              \
        int ok_ = (cond);                                                             \
        bad += !ok_;                                                                  \
        off += (size_t)snprintf(o + off, off < cap ? cap - off : 0, "%s%s=%s",        \
                                off ? " " : "", label, ok_ ? "ok" : "FAIL");          \
    } while (0)

    if (fx_open(&f, "t08-recovery", RUN_MODE_RESOLUTION, 0, 0, err, sizeof err) != 0) {
        snprintf(o, cap, "setup failed: %s", err);
        fx_close(&f);
        return V_FAIL;
    }
    sd_set_feed(f.s, SD_FRESH, DRY_BP);
    STEP(wait_state(&f, PUMP_ON, mono_now_ns() + MS(1500), &ps) == 0, "dry_on");
    lv = sd_set_feed(f.s, SD_SILENT, 0);
    STEP(wait_state(&f, PUMP_FAULT_LATCHED, lv + f.stale_ns + MS(200), &ps) == 0 &&
             ps.reason == REASON_STALE, "stale_latch");

    /* one fresh acquisition, then duplicates of it (new seq, same acquisition) */
    p = sd_published(f.s);
    sd_set_feed(f.s, SD_FRESH, DRY_BP);
    sd_wait_published(f.s, p + 1, mono_now_ns() + MS(500));
    sd_set_feed(f.s, SD_DUPLICATE, 0);
    p = sd_published(f.s);
    sd_wait_published(f.s, p + 5, mono_now_ns() + MS(1000));
    settle();
    control_snapshot(f.c, &ps);
    STEP(ps.state == PUMP_FAULT_LATCHED, "1fresh+5dup_stay_latched");

    /* invalid sample breaks the sequence */
    sd_set_feed(f.s, SD_DROPOUT, 0);
    p = sd_published(f.s);
    sd_wait_published(f.s, p + 1, mono_now_ns() + MS(500));
    sd_set_feed(f.s, SD_FRESH, DRY_BP);
    p = sd_published(f.s);
    sd_wait_published(f.s, p + 2, mono_now_ns() + MS(500));
    sd_set_feed(f.s, SD_SILENT, 0); /* hold after exactly two fresh */
    settle();
    control_snapshot(f.c, &ps);
    STEP(ps.state == PUMP_FAULT_LATCHED, "invalid_then_2fresh_stay_latched");

    /* third distinct fresh sample: clear to OFF, then normal evaluation (dry -> ON) */
    sd_set_feed(f.s, SD_FRESH, DRY_BP);
    p = sd_published(f.s);
    sd_wait_published(f.s, p + 1, mono_now_ns() + MS(500));
    settle();
    control_snapshot(f.c, &ps);
    STEP(ps.state == PUMP_ON && ps.reason == REASON_DRY, "3rd_fresh_recover_then_dry_on");
#undef STEP
    bad += fx_checks(&f, o, cap, 0);
    fx_close(&f);
    return bad ? V_FAIL : V_PASS;
}

/* ------------------- T08-race: feed gaps straddling the stale threshold */

static verdict_t t08_race(char *o, size_t cap)
{
    fx_t f;
    pump_snapshot_t ps;
    char err[96] = "";
    int i, cycles = 40, latched = 0, not_latched = 0, bad = 0;

    if (fx_open(&f, "t08-race", RUN_MODE_RESOLUTION, 0, 0, err, sizeof err) != 0) {
        snprintf(o, cap, "setup failed: %s", err);
        fx_close(&f);
        return V_FAIL;
    }
    for (i = 0; i < cycles; i++) {
        /* deterministic gaps 300..400 ms around stale_ms = 350 */
        uint64_t gap = MS(300) + MS((uint64_t)((i * 37) % 101));
        uint64_t p;
        sd_set_feed(f.s, SD_FRESH, DRY_BP);
        if (wait_state(&f, PUMP_ON, mono_now_ns() + MS(1500), &ps) != 0) {
            bad++;
            continue;
        }
        p = sd_published(f.s);
        sd_wait_published(f.s, p + 1, mono_now_ns() + MS(500));
        sd_set_feed(f.s, SD_SILENT, 0);
        mono_sleep_until(sd_last_valid(f.s) + gap);
        control_snapshot(f.c, &ps);
        if (ps.state == PUMP_FAULT_LATCHED) {
            latched++;
            sd_set_feed(f.s, SD_FRESH, DRY_BP); /* recovers after 3 fresh, then ON */
        } else {
            not_latched++;
        }
    }
    snprintf(o, cap, "cycles=%d gap_ms=300..400 latched=%d not_latched=%d setup_fail=%d",
             cycles, latched, not_latched, bad);
    bad += fx_checks(&f, o, cap, 0);
    fx_close(&f);
    return bad ? V_FAIL : V_PASS;
}

/* ------------------ CTL-MODE: baseline/pi_only refuse a missing broker */

static verdict_t ctl_mode_guard(char *o, size_t cap)
{
    run_config_t cfg = g_base;
    sensor_ctx_t *s = NULL;
    control_ctx_t *c = NULL;
    int rb, rp, rr, bad = 0;
    if (sensor_create(&s, &cfg, -1) != 0) {
        snprintf(o, cap, "sensor_double create failed");
        return V_FAIL;
    }
    cfg.mode = RUN_MODE_BASELINE;
    rb = control_create(&c, &cfg, s, NULL);
    bad += rb != EINVAL || c != NULL;
    cfg.mode = RUN_MODE_PI_ONLY;
    rp = control_create(&c, &cfg, s, NULL);
    bad += rp != EINVAL || c != NULL;
    cfg.mode = RUN_MODE_RESOLUTION;
    rr = control_create(&c, &cfg, s, NULL);
    bad += rr != 0 || c == NULL;
    control_destroy(c);
    sensor_destroy(s);
    snprintf(o, cap, "baseline_no_client rc=%d pi_only_no_client rc=%d resolution_no_client rc=%d",
             rb, rp, rr);
    return bad ? V_FAIL : V_PASS;
}

/* ------------------------- T23-C: bounded shutdown with the pump ON */

static verdict_t t23_shutdown(char *o, size_t cap)
{
    uint64_t d[5], off_lat[5], sens[5];
    int i, bad = 0, n = 0;
    for (i = 0; i < 5; i++) {
        fx_t f;
        pump_snapshot_t ps;
        char err[96] = "", tag[32];
        uint64_t t0, ts, t1;
        snprintf(tag, sizeof tag, "t23-shutdown-%d", i);
        if (fx_open(&f, tag, RUN_MODE_RESOLUTION, 0, 0, err, sizeof err) != 0) {
            fx_close(&f);
            bad++;
            continue;
        }
        sd_set_feed(f.s, SD_FRESH, DRY_BP);
        if (wait_state(&f, PUMP_ON, mono_now_ns() + MS(1500), &ps) != 0) {
            fx_close(&f);
            bad++;
            continue;
        }
        f.mon_stop = 1;
        pthread_join(f.mon, NULL);
        f.mon_started = 0;
        /* same order as irrigation_edge: sensor first, then control */
        t0 = mono_now_ns();
        sensor_stop(f.s);
        ts = mono_now_ns();
        control_stop(f.c); /* pump OFF first, then bounded joins */
        t1 = mono_now_ns();
        control_snapshot(f.c, &ps);
        bad += ps.state != PUMP_OFF || ps.reason != REASON_SHUTDOWN;
        bad += ps.changed_ns < ts;
        bad += control_health(f.c) != 0;
        bad += t1 - t0 > MS(g_base.shutdown_deadline_ms);
        sens[n] = ts - t0;
        off_lat[n] = ps.changed_ns >= t0 ? ps.changed_ns - t0 : 0;
        d[n++] = t1 - t0;
        control_destroy(f.c);
        f.c = NULL;
        sensor_destroy(f.s);
        f.s = NULL;
        evlog_close(f.log);
        f.log = NULL;
    }
    qsort(d, (size_t)n, sizeof d[0], cmp_u64);
    qsort(off_lat, (size_t)n, sizeof off_lat[0], cmp_u64);
    qsort(sens, (size_t)n, sizeof sens[0], cmp_u64);
    if (n > 0)
        snprintf(o, cap,
                 "runs=%d total_stop_us min=%llu max=%llu (sensor_double_stop_us max=%llu;"
                 " pump_OFF_after_request_us max=%llu) limit_us=%llu state=OFF/SHUTDOWN"
                 " checks_failed=%d",
                 n, (unsigned long long)(d[0] / 1000), (unsigned long long)(d[n - 1] / 1000),
                 (unsigned long long)(sens[n - 1] / 1000),
                 (unsigned long long)(off_lat[n - 1] / 1000),
                 (unsigned long long)g_base.shutdown_deadline_ms * 1000, bad);
    else
        snprintf(o, cap, "no run completed");
    return (bad || n != 5) ? V_FAIL : V_PASS;
}

/* ------------------------------------------------------------- runner */

typedef struct {
    const char *id, *name;
    verdict_t (*fn)(char *, size_t);
} case_t;

static const case_t k_cases[] = {
    { "CTL-MODE", "baseline/pi_only need the broker path; local modes do not", ctl_mode_guard },
    { "T07-C-resolution", "stale->local OFF within deadline under M4 load (no broker)", t07_resolution },
    { "T07-C-ipc_only", "stale->local OFF within deadline under M4 load (no broker)", t07_ipc_only },
    { "T07-C-normal", "stale->local OFF within deadline under M4 load (no broker)", t07_normal },
    { "T08-C-recovery", "duplicate/invalid do not clear latch; 3 distinct fresh do", t08_recovery },
    { "T08-C-race", "gaps around stale threshold never leave pump ON on stale data", t08_race },
    { "T23-C-shutdown", "sensor+control stop with pump ON: OFF and joined within deadline", t23_shutdown },
    /* --broker-pid required; run one per fresh broker (tests/p2/run_broker_cases.sh) */
    { "B-resolution", "real P3 broker: local OFF within deadline, notifications acked", b_resolution },
    { "B-baseline", "real P3 broker, uncontended: synchronous SAFETY_STOP then OFF", b_baseline },
    { "B-pi_only", "real P3 broker, uncontended: synchronous SAFETY_STOP then OFF", b_pi_only },
    { "B-resolution-stall", "T21: broker frozen over onset, local OFF within deadline", b_resolution_stall },
    { "B-ipc_only-stall", "T21: broker frozen over onset, local OFF within deadline", b_ipc_only_stall },
    { "B-baseline-stall", "CP2: broker frozen, watchdog blocked, deadline miss reproduced", b_baseline_stall },
    { "B-pi_only-stall", "CP2: broker frozen, watchdog blocked, deadline miss reproduced", b_pi_only_stall },
    { "B-resolution-kill", "T21: broker killed before onset, local OFF within deadline", b_resolution_kill },
};

static void csv_clean(char *s)
{
    for (; *s; s++)
        if (*s == ',' || *s == '\n' || *s == '\r')
            *s = ';';
}

int main(int argc, char **argv)
{
    char err[256] = "", path[IRR_PATH_MAX + 32];
    const char *out_path = NULL, *only = NULL;
    char *args[16];
    int nargs = 0, i, failed = 0, rc;
    size_t k;

    args[nargs++] = argv[0];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            out_path = argv[++i];
        else if (strcmp(argv[i], "--trials") == 0 && i + 1 < argc)
            g_trials_n = atoi(argv[++i]);
        else if (strcmp(argv[i], "--only") == 0 && i + 1 < argc)
            only = argv[++i];
        else if (strcmp(argv[i], "--broker-pid") == 0 && i + 1 < argc)
            g_broker_pid = (pid_t)atol(argv[++i]);
        else if (nargs < (int)(sizeof args / sizeof args[0]))
            args[nargs++] = argv[i];
    }
    if (g_trials_n < 1 || g_trials_n > MAX_TRIALS) {
        fprintf(stderr, "--trials must be 1..%d\n", MAX_TRIALS);
        return 2;
    }
    if ((rc = config_from_args(&g_base, nargs, args, err, sizeof err)) != 0) {
        fprintf(stderr, "config: %s (rc=%d)\n", err, rc);
        return 2;
    }
    if ((rc = rt_set_self(IRR_PRIO_MAIN)) != 0) {
        fprintf(stderr, "rt_set_self(%d) rc=%d\n", IRR_PRIO_MAIN, rc);
        return 4;
    }
    mkdir(g_base.evidence_dir, 0750);
    snprintf(path, sizeof path, "%s/stale-trials.csv", g_base.evidence_dir);
    g_trials = fopen(path, "w");
    if (g_trials == NULL) {
        perror(path);
        return 3;
    }
    fputs("mode,trial,last_valid_ns,stale_onset_ns,off_ns,onset_to_off_ns,outcome,detail\n",
          g_trials);
    if (out_path != NULL) {
        g_out = fopen(out_path, "w");
        if (g_out == NULL) {
            perror(out_path);
            return 3;
        }
        fputs("suite,id,name,verdict,observed\n", g_out);
    }
    printf("# p2_control_tests run_id=%s trials=%d sensor=TEST_DOUBLE broker_pid=%ld\n",
           g_base.run_id, g_trials_n, (long)g_broker_pid);
    for (k = 0; k < sizeof k_cases / sizeof k_cases[0]; k++) {
        char obs[1024] = "";
        verdict_t v;
        if (only != NULL && strcmp(only, k_cases[k].id) != 0)
            continue;
        /* B-* cases each need their own fresh broker: only via --only */
        if (only == NULL && strncmp(k_cases[k].id, "B-", 2) == 0)
            continue;
        v = k_cases[k].fn(obs, sizeof obs);
        csv_clean(obs);
        printf("RESULT,p2ctl,%s,%s,%s\n", k_cases[k].id,
               v == V_PASS ? "PASS" : v == V_FAIL ? "FAIL" : "BLOCKED", obs);
        fflush(stdout);
        if (g_out)
            fprintf(g_out, "p2ctl,%s,%s,%s,%s\n", k_cases[k].id, k_cases[k].name,
                    v == V_PASS ? "PASS" : v == V_FAIL ? "FAIL" : "BLOCKED", obs);
        failed += v != V_PASS;
    }
    if (g_out)
        fclose(g_out);
    fclose(g_trials);
    return failed ? 1 : 0;
}
