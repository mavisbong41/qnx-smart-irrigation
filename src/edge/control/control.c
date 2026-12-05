/* P2 control module: watchdog, actuator and safety-notification threads
 * (P2-03, P2-04, P2-05, P2-06, P2-07). QNX Neutrino only.
 *
 * Threads (SCHED_FIFO, verified by readback, mismatch fails the run):
 *   watchdog   prio 40  periodic 20 ms: timer_create(CLOCK_MONOTONIC) + pulse
 *   actuator   prio 38  condition-based: new snapshot or 50 ms timeout
 *   notify     prio 32  queued, bounded IPC notifications and reports
 *
 * One PI mutex (ctl lock) protects the pump state machine and the
 * notification queue. Never held across IPC, file I/O or sensor calls.
 *
 * Modes (run_mode_policy):
 *   local_off_first (normal/ipc_only/resolution): watchdog latches OFF under
 *     the ctl lock and only enqueues the SAFETY_STOP_REQUEST notification.
 *   baseline/pi_only: watchdog reserves the OFF transition, then itself calls
 *     the broker synchronously with timeout 0 (unbounded) and only applies OFF
 *     after the reply. Deliberately unsafe, lab-only, for the CP1/CP2 demo.
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/neutrino.h>

#include "irrigation/config.h"
#include "irrigation/contract.h"
#include "irrigation/ipc.h"
#include "irrigation/rt.h"
#include "irrigation/sensor.h"
#include "control_internal.h"
#include "pump_core.h"

#define CTL_PULSE_STOP_OFS          20  /* private watchdog channel only */
#define CTL_NOTIFY_CAP              16
#define CTL_REPORT_PAUSE_MARGIN_MS  150 /* baseline/pi_only: pause ordinary reports
                                           once moisture age >= stale - margin */
#define CTL_SENSOR_REPORT_MIN_MS    100
#define CTL_JOIN_TIMEOUT_MS         2000

enum notif_kind { NOTIF_SAFETY_STOP = 1, NOTIF_PUMP_REPORT = 2 };

typedef struct {
    enum notif_kind kind;
    uint64_t stale_onset_ns, last_valid_ns, enqueued_ns;
    pump_snapshot_t pump;
} notif_t;

struct control_ctx {
    const run_config_t *cfg;
    mode_policy_t pol;
    sensor_ctx_t *sensor;
    ipc_client_t *ipc;
    evlog_t *log;

    pthread_mutex_t lock; /* PTHREAD_PRIO_INHERIT */
    pthread_cond_t ncond;
    pump_core_t core;
    notif_t nq[CTL_NOTIFY_CAP];
    unsigned nq_head, nq_count;
    control_stats_t st;
    int health;
    volatile int stop;
    int leaked;

    int wd_chid, wd_coid;
    timer_t wd_timer;
    int timer_ok;
    uint64_t wd_t0, wd_period_ns, act_period_ns, stale_ns;

    pthread_t th_wd, th_act, th_notify;
    int have_wd, have_act, have_notify;
    int initialized;
};

/* ---------------------------------------------------------------- helpers */

static void put_u16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put_u64(uint8_t *p, uint64_t v)
{
    int i;
    for (i = 0; i < 8; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static const char *reason_name(unsigned r)
{
    static const char *const n[] = { "BOOT", "DRY", "WET", "STALE", "IPC_FAIL", "RECOVERED", "SHUTDOWN" };
    return r < sizeof n / sizeof n[0] ? n[r] : "UNKNOWN";
}

static void set_health(control_ctx_t *c, int err)
{
    pthread_mutex_lock(&c->lock);
    if (c->health == 0)
        c->health = err ? err : EIO;
    pthread_mutex_unlock(&c->lock);
}

static int verify_prio(control_ctx_t *c, const char *task, int want)
{
    int actual = -1;
    char d[EVLOG_DETAIL_MAX];
    int rc = rt_verify_self(want, &actual);
    snprintf(d, sizeof d, "policy=FIFO want=%d got=%d rc=%d", want, actual, rc);
    evlog_critical(c->log, task, rc == 0 ? "PRIO_OK" : "PRIO_MISMATCH", 0, EVLOG_NO_SEQ, d);
    if (rc != 0)
        set_health(c, rc);
    return rc;
}

/* Caller holds c->lock. Returns 0, or ENOSPC when an item had to be dropped. */
static int enqueue_locked(control_ctx_t *c, const notif_t *n)
{
    unsigned i;
    if (n->kind == NOTIF_PUMP_REPORT) {
        /* coalesce: keep only the newest queued pump report */
        for (i = 0; i < c->nq_count; i++) {
            notif_t *q = &c->nq[(c->nq_head + i) % CTL_NOTIFY_CAP];
            if (q->kind == NOTIF_PUMP_REPORT) {
                *q = *n;
                pthread_cond_signal(&c->ncond);
                return 0;
            }
        }
    }
    if (c->nq_count == CTL_NOTIFY_CAP) {
        c->st.notify_dropped++;
        return ENOSPC;
    }
    c->nq[(c->nq_head + c->nq_count) % CTL_NOTIFY_CAP] = *n;
    c->nq_count++;
    pthread_cond_signal(&c->ncond);
    return 0;
}

static void log_transition(control_ctx_t *c, const char *task, unsigned ev,
                           const pump_snapshot_t *ps, uint64_t t, int64_t sample_seq,
                           const char *extra)
{
    char d[EVLOG_DETAIL_MAX];
    if (ev & PC_EV_RECOVERED) {
        snprintf(d, sizeof d, "pump_seq=%llu last_valid=%llu %s",
                 (unsigned long long)ps->seq, (unsigned long long)ps->last_valid_moisture_ns,
                 extra ? extra : "");
        evlog_event_at(c->log, t, 1, task, "RECOVERY", ps->seq, sample_seq, d);
    }
    if (ev & PC_EV_ON) {
        snprintf(d, sizeof d, "reason=%s moisture_bp=%u pump_seq=%llu",
                 reason_name(ps->reason), ps->moisture_bp, (unsigned long long)ps->seq);
        evlog_event_at(c->log, t, 1, task, "PUMP_ON", ps->seq, sample_seq, d);
    }
    if (ev & (PC_EV_OFF | PC_EV_LATCH)) {
        snprintf(d, sizeof d, "reason=%s edge=%s latched=%d last_valid=%llu pump_seq=%llu %s",
                 reason_name(ps->reason), (ev & PC_EV_OFF) ? "ON_TO_OFF" : "ALREADY_OFF",
                 (ps->flags & PUMP_F_LATCHED) ? 1 : 0,
                 (unsigned long long)ps->last_valid_moisture_ns, (unsigned long long)ps->seq,
                 extra ? extra : "");
        evlog_event_at(c->log, t, 1, task, "PUMP_OFF", ps->seq, sample_seq, d);
    }
}

static void job_done(control_ctx_t *c, const char *task, uint64_t job, uint64_t release,
                     uint64_t start, uint64_t cpu0, uint64_t deadline_rel, uint64_t blocking,
                     uint64_t *miss_counter)
{
    job_record_t j;
    uint64_t finish = mono_now_ns();
    uint64_t cpu1 = thread_cpu_ns();
    memset(&j, 0, sizeof j);
    snprintf(j.task, sizeof j.task, "%s", task);
    j.job_id = job;
    j.release_ns = release;
    j.start_ns = start;
    j.finish_ns = finish;
    j.cpu_ns = (cpu0 && cpu1 >= cpu0) ? cpu1 - cpu0 : 0;
    j.deadline_ns = release + deadline_rel;
    j.blocking_ns = blocking;
    j.outcome = finish > j.deadline_ns ? "MISS" : "OK";
    evlog_job(c->log, &j);
    if (finish > j.deadline_ns) {
        char d[EVLOG_DETAIL_MAX];
        (*miss_counter)++;
        snprintf(d, sizeof d, "task=%s lateness_ns=%llu blocking_ns=%llu", task,
                 (unsigned long long)(finish - j.deadline_ns), (unsigned long long)blocking);
        evlog_event_at(c->log, finish, 1, task, "DEADLINE_MISS", job, EVLOG_NO_SEQ, d);
    }
}

/* --------------------------------------------------------------- watchdog */

static void watchdog_job(control_ctx_t *c, uint64_t k, uint64_t release)
{
    sensor_snapshot_t s;
    pump_snapshot_t ps;
    char d[EVLOG_DETAIL_MAX];
    uint64_t start = mono_now_ns(), cpu0 = thread_cpu_ns(), blocking = 0, now;
    unsigned ev = 0;
    int have, stale, rc;

    evlog_event_at(c->log, release, 0, "watchdog", "WATCHDOG_RELEASE", k, EVLOG_NO_SEQ, NULL);
    evlog_event_at(c->log, start, 0, "watchdog", "WATCHDOG_START", k, EVLOG_NO_SEQ, NULL);

    rc = sensor_latest(c->sensor, &s);
    have = (rc == 0 && s.last_valid_moisture_ns != 0);
    now = mono_now_ns();
    stale = pump_core_is_stale(s.last_valid_moisture_ns, have, c->stale_ns, now);

    if (stale) {
        uint64_t onset = s.last_valid_moisture_ns + c->stale_ns;
        pthread_mutex_lock(&c->lock);
        if (c->pol.local_off_first) {
            ev = pump_core_on_stale(&c->core, now);
            if (ev) {
                notif_t n;
                memset(&n, 0, sizeof n);
                n.kind = NOTIF_SAFETY_STOP;
                n.stale_onset_ns = onset;
                n.last_valid_ns = s.last_valid_moisture_ns;
                n.enqueued_ns = now;
                pump_core_snapshot(&c->core, &n.pump);
                if (enqueue_locked(c, &n) != 0)
                    ev |= 0x100u; /* remember drop for logging below */
            }
        } else {
            ev = pump_core_reserve_stop(&c->core, now);
        }
        pump_core_snapshot(&c->core, &ps);
        pthread_mutex_unlock(&c->lock);

        if (ev & (PC_EV_LATCH | PC_EV_STOP_RESERVED)) {
            snprintf(d, sizeof d, "last_valid=%llu stale_onset=%llu detect_after_onset_ns=%llu action=%s",
                     (unsigned long long)s.last_valid_moisture_ns, (unsigned long long)onset,
                     (unsigned long long)(now - onset),
                     c->pol.local_off_first ? "LOCAL_OFF" : "WAIT_BROKER");
            evlog_event_at(c->log, now, 1, "watchdog", "STALE_DETECTED", k,
                           (int64_t)s.seq, d);
        }
        if (ev & PC_EV_LATCH)
            log_transition(c, "watchdog", ev, &ps, now, (int64_t)s.seq, "path=local");
        if (ev & 0x100u)
            evlog_critical(c->log, "watchdog", "NOTIFY_DROP", k, EVLOG_NO_SEQ,
                           "kind=SAFETY_STOP queue_full=1");

        if (ev & PC_EV_STOP_RESERVED) {
            /* baseline / pi_only: synchronous, unbounded broker approval */
            uint8_t pl[IRR_PAYLOAD_SAFETY_STOP_LEN];
            uint8_t reply[IRR_WIRE_MAX_PAYLOAD];
            size_t rlen = 0;
            uint64_t ts, tr;
            int irc;
            unsigned ev2;
            put_u64(pl, onset);
            put_u64(pl + 8, s.last_valid_moisture_ns);
            ts = mono_now_ns();
            evlog_event_at(c->log, ts, 1, "watchdog", "IPC_SEND", k, (int64_t)s.seq,
                           "type=SAFETY_STOP_REQUEST timeout_ns=0 path=baseline");
            irc = c->ipc ? ipc_request(c->ipc, IRR_MSG_SAFETY_STOP_REQUEST, pl, sizeof pl,
                                       reply, sizeof reply, &rlen, 0)
                         : ESRCH;
            tr = mono_now_ns();
            blocking = tr - ts;
            snprintf(d, sizeof d, "type=SAFETY_STOP_REQUEST rc=%d wait_ns=%llu", irc,
                     (unsigned long long)blocking);
            evlog_event_at(c->log, tr, 1, "watchdog", "IPC_RETURN", k, (int64_t)s.seq, d);

            pthread_mutex_lock(&c->lock);
            ev2 = pump_core_complete_stop(&c->core, tr, irc);
            pump_core_snapshot(&c->core, &ps);
            if (ev2) {
                notif_t n;
                memset(&n, 0, sizeof n);
                n.kind = NOTIF_PUMP_REPORT;
                n.enqueued_ns = tr;
                n.pump = ps;
                (void)enqueue_locked(c, &n);
            }
            pthread_mutex_unlock(&c->lock);
            snprintf(d, sizeof d, "path=after_broker ipc_rc=%d", irc);
            log_transition(c, "watchdog", ev2, &ps, tr, (int64_t)s.seq, d);
        }
    }
    job_done(c, "watchdog", k, release, start, cpu0, c->wd_period_ns, blocking,
             &c->st.watchdog_misses);
    c->st.watchdog_jobs++;
    evlog_event(c->log, "watchdog", "WATCHDOG_END", k, EVLOG_NO_SEQ, NULL);
}

static void *watchdog_main(void *arg)
{
    control_ctx_t *c = arg;
    int64_t k_last = -1;
    if (verify_prio(c, "watchdog", IRR_PRIO_WATCHDOG) != 0)
        return NULL;
    for (;;) {
        struct _pulse p;
        uint64_t now;
        int64_t k;
        if (MsgReceivePulse(c->wd_chid, &p, sizeof p, NULL) == -1) {
            if (errno == EINTR)
                continue;
            set_health(c, errno);
            evlog_critical(c->log, "watchdog", "WATCHDOG_ERROR", 0, EVLOG_NO_SEQ,
                           "MsgReceivePulse failed");
            break;
        }
        if (p.code == IRR_PULSE_CODE(CTL_PULSE_STOP_OFS) || c->stop)
            break;
        if (p.code != IRR_PULSE_CODE(IRR_PULSE_OFS_TIMER))
            continue;
        now = mono_now_ns();
        if (now < c->wd_t0)
            continue;
        k = (int64_t)((now - c->wd_t0) / c->wd_period_ns);
        if (k <= k_last) {
            /* backlog of timer pulses queued while this thread was blocked */
            c->st.watchdog_coalesced++;
            continue;
        }
        if (k_last >= 0 && k > k_last + 1) {
            char d[EVLOG_DETAIL_MAX];
            uint64_t skipped = (uint64_t)(k - k_last - 1);
            c->st.watchdog_skipped += skipped;
            c->st.watchdog_misses += skipped;
            snprintf(d, sizeof d, "task=watchdog skipped_jobs=%llu first_job=%lld",
                     (unsigned long long)skipped, (long long)(k_last + 1));
            evlog_event_at(c->log, now, 1, "watchdog", "DEADLINE_MISS", (uint64_t)k_last + 1,
                           EVLOG_NO_SEQ, d);
        }
        watchdog_job(c, (uint64_t)k, c->wd_t0 + (uint64_t)k * c->wd_period_ns);
        k_last = k;
    }
    return NULL;
}

/* --------------------------------------------------------------- actuator */

static void *actuator_main(void *arg)
{
    control_ctx_t *c = arg;
    uint64_t next, last_seq = 0, job = 0;
    if (verify_prio(c, "actuator", IRR_PRIO_ACTUATOR) != 0)
        return NULL;
    next = mono_now_ns() + c->act_period_ns;
    while (!c->stop) {
        sensor_snapshot_t s;
        pump_snapshot_t ps;
        uint64_t now, release, start, cpu0;
        unsigned ev = 0;
        int newsnap = 0;
        int rc = sensor_wait_next(c->sensor, last_seq, next, &s);
        now = mono_now_ns();
        if (c->stop || rc == ECANCELED)
            break;
        if (rc == 0) {
            newsnap = 1;
            last_seq = s.seq;
            release = (s.published_ns && s.published_ns <= now) ? s.published_ns : now;
        } else {
            if (rc != ETIMEDOUT && rc != ENODATA) {
                char d[EVLOG_DETAIL_MAX];
                snprintf(d, sizeof d, "sensor_wait_next rc=%d", rc);
                evlog_event(c->log, "actuator", "SENSOR_WAIT_ERROR", job, EVLOG_NO_SEQ, d);
            }
            if (now < next) /* never spin on an early error return */
                mono_sleep_until(next);
            now = mono_now_ns();
            release = next;
        }
        start = now;
        cpu0 = thread_cpu_ns();
        pthread_mutex_lock(&c->lock);
        if (newsnap)
            ev = pump_core_on_sample(&c->core, &s, now);
        pump_core_snapshot(&c->core, &ps);
        if (ev) {
            notif_t n;
            memset(&n, 0, sizeof n);
            n.kind = NOTIF_PUMP_REPORT;
            n.enqueued_ns = now;
            n.pump = ps;
            (void)enqueue_locked(c, &n);
        }
        pthread_mutex_unlock(&c->lock);
        if (ev)
            log_transition(c, "actuator", ev, &ps, now, newsnap ? (int64_t)s.seq : EVLOG_NO_SEQ, NULL);
        job_done(c, "actuator", job, release, start, cpu0, c->act_period_ns, 0,
                 &c->st.actuator_misses);
        c->st.actuator_jobs++;
        job++;
        if (!newsnap || now >= next) {
            while (next <= now)
                next += c->act_period_ns;
        }
    }
    return NULL;
}

/* ----------------------------------------------------------------- notify */

static int ordinary_reports_paused(control_ctx_t *c, uint64_t now)
{
    sensor_snapshot_t s;
    int pending, latched, stopped;
    uint64_t margin = (uint64_t)CTL_REPORT_PAUSE_MARGIN_MS * IRR_NS_PER_MS;
    if (!c->pol.safety_ipc_unbounded)
        return 0;
    pthread_mutex_lock(&c->lock);
    pending = c->core.stop_pending;
    latched = (c->core.state == PUMP_FAULT_LATCHED);
    stopped = c->stop;
    pthread_mutex_unlock(&c->lock);
    if (stopped)
        return 0; /* final OFF report is drained before notify joins */
    if (pending)
        return 1;
    if (latched)
        return 0;
    if (sensor_latest(c->sensor, &s) != 0 || s.last_valid_moisture_ns == 0)
        return 0;
    return now >= s.last_valid_moisture_ns &&
           now - s.last_valid_moisture_ns + margin >= c->stale_ns;
}

static int bounded_request(control_ctx_t *c, uint16_t type, const uint8_t *pl, size_t len,
                           const char *tname, int critical, int64_t seq)
{
    uint8_t reply[IRR_WIRE_MAX_PAYLOAD];
    size_t rlen = 0;
    char d[EVLOG_DETAIL_MAX];
    uint64_t to = (uint64_t)c->cfg->ipc_timeout_ms * IRR_NS_PER_MS, ts, tr;
    int rc;
    if (c->ipc == NULL) {
        c->st.notify_failed++;
        snprintf(d, sizeof d, "type=%s rc=%d no_client=1", tname, ESRCH);
        evlog_event_at(c->log, mono_now_ns(), critical, "notify", "IPC_RETURN", 0, seq, d);
        return ESRCH;
    }
    ts = mono_now_ns();
    snprintf(d, sizeof d, "type=%s timeout_ns=%llu", tname, (unsigned long long)to);
    evlog_event_at(c->log, ts, critical, "notify", "IPC_SEND", 0, seq, d);
    rc = ipc_request(c->ipc, type, pl, len, reply, sizeof reply, &rlen, to);
    tr = mono_now_ns();
    snprintf(d, sizeof d, "type=%s rc=%d wait_ns=%llu", tname, rc, (unsigned long long)(tr - ts));
    evlog_event_at(c->log, tr, critical, "notify", rc == ETIMEDOUT ? "IPC_TIMEOUT" : "IPC_RETURN",
                   0, seq, d);
    if (rc == 0)
        c->st.notify_sent++;
    else {
        c->st.notify_failed++;
        if (rc == ETIMEDOUT)
            c->st.notify_timeouts++;
    }
    return rc;
}

static void send_pump_report(control_ctx_t *c, const pump_snapshot_t *p, uint64_t *last_seq)
{
    uint8_t pl[32];
    if (*last_seq != UINT64_MAX && p->seq <= *last_seq)
        return;
    put_u64(pl, p->seq);
    put_u64(pl + 8, p->changed_ns);
    put_u64(pl + 16, p->last_valid_moisture_ns);
    put_u16(pl + 24, p->moisture_bp);
    put_u16(pl + 26, p->state);
    put_u16(pl + 28, p->reason);
    put_u16(pl + 30, p->flags);
    if (bounded_request(c, IRR_MSG_PUMP_REPORT, pl, IRR_PAYLOAD_PUMP_REPORT_LEN,
                        "PUMP_REPORT", 0, EVLOG_NO_SEQ) == 0)
        *last_seq = p->seq;
}

static void send_notif(control_ctx_t *c, const notif_t *n, uint64_t *last_pump_seq)
{
    uint8_t pl[IRR_PAYLOAD_SAFETY_STOP_LEN];
    if (n->kind == NOTIF_SAFETY_STOP) {
        /* The watchdog has already switched OFF locally. Publish its captured
         * state before the advisory event, entirely on this bounded worker. */
        send_pump_report(c, &n->pump, last_pump_seq);
        put_u64(pl, n->stale_onset_ns);
        put_u64(pl + 8, n->last_valid_ns);
        (void)bounded_request(c, IRR_MSG_SAFETY_STOP_REQUEST, pl, IRR_PAYLOAD_SAFETY_STOP_LEN,
                              "SAFETY_STOP_REQUEST", 1, EVLOG_NO_SEQ);
        return;
    }
    if (ordinary_reports_paused(c, mono_now_ns())) {
        c->st.reports_paused++;
        return;
    }
    send_pump_report(c, &n->pump, last_pump_seq);
}

static void maybe_sensor_report(control_ctx_t *c, uint64_t *last_ns, uint64_t *last_seq)
{
    sensor_snapshot_t s;
    uint8_t pl[32];
    uint64_t now = mono_now_ns();
    if (now - *last_ns < (uint64_t)CTL_SENSOR_REPORT_MIN_MS * IRR_NS_PER_MS)
        return;
    if (sensor_latest(c->sensor, &s) != 0 || s.seq == *last_seq)
        return;
    if (ordinary_reports_paused(c, now)) {
        c->st.reports_paused++;
        return;
    }
    *last_ns = now;
    *last_seq = s.seq;
    put_u64(pl, s.seq);
    put_u64(pl + 8, s.sampled_ns);
    put_u64(pl + 16, s.last_valid_moisture_ns);
    put_u16(pl + 24, s.moisture_bp);
    put_u16(pl + 26, s.humidity_bp);
    put_u16(pl + 28, (uint16_t)s.temp_centi);
    put_u16(pl + 30, s.quality_flags);
    (void)bounded_request(c, IRR_MSG_SENSOR_REPORT, pl, IRR_PAYLOAD_SENSOR_REPORT_LEN,
                          "SENSOR_REPORT", 0, (int64_t)s.seq);
}

static void *notify_main(void *arg)
{
    control_ctx_t *c = arg;
    uint64_t last_report_ns = 0, last_report_seq = 0;
    uint64_t last_pump_seq = UINT64_MAX;
    if (verify_prio(c, "notify", IRR_PRIO_SAFETY_NOTIFY) != 0)
        return NULL;
    for (;;) {
        notif_t n;
        int have = 0, stop;
        pthread_mutex_lock(&c->lock);
        while (!c->stop && c->nq_count == 0) {
            if (rt_cond_wait_until(&c->ncond, &c->lock,
                                   mono_now_ns() + 50 * IRR_NS_PER_MS) == ETIMEDOUT)
                break;
        }
        if (c->nq_count > 0) {
            n = c->nq[c->nq_head];
            c->nq_head = (c->nq_head + 1) % CTL_NOTIFY_CAP;
            c->nq_count--;
            have = 1;
        }
        stop = c->stop;
        pthread_mutex_unlock(&c->lock);
        if (have)
            send_notif(c, &n, &last_pump_seq);
        else if (stop)
            break;
        else {
            pump_snapshot_t current;
            /* Retry the latest authoritative state after a bounded failure.
             * Copy under the local lock; never keep that lock across IPC. */
            if (!ordinary_reports_paused(c, mono_now_ns()) &&
                control_snapshot(c, &current) == 0)
                send_pump_report(c, &current, &last_pump_seq);
            maybe_sensor_report(c, &last_report_ns, &last_report_seq);
        }
    }
    return NULL;
}

/* -------------------------------------------------------------- lifecycle */

int control_create(control_ctx_t **out, const run_config_t *cfg,
                   sensor_ctx_t *s, ipc_client_t *client)
{
    control_ctx_t *c;
    int rc;
    if (out == NULL || cfg == NULL || s == NULL)
        return EINVAL;
    *out = NULL;
    c = calloc(1, sizeof *c);
    if (c == NULL)
        return ENOMEM;
    c->cfg = cfg;
    run_mode_policy(cfg->mode, &c->pol);
    if (!c->pol.local_off_first && client == NULL) {
        free(c); /* baseline/pi_only need the broker path by design */
        return EINVAL;
    }
    c->sensor = s;
    c->ipc = client;
    c->wd_chid = c->wd_coid = -1;
    c->wd_period_ns = (uint64_t)cfg->watchdog_period_ms * IRR_NS_PER_MS;
    c->act_period_ns = (uint64_t)cfg->actuator_period_ms * IRR_NS_PER_MS;
    c->stale_ns = (uint64_t)cfg->stale_ms * IRR_NS_PER_MS;
    rc = rt_mutex_init(&c->lock, RT_MUTEX_INHERIT);
    if (rc == 0) {
        rc = rt_cond_init(&c->ncond);
        if (rc != 0)
            pthread_mutex_destroy(&c->lock);
    }
    if (rc != 0) {
        free(c);
        return rc;
    }
    pump_core_init(&c->core, (uint16_t)cfg->moisture_on_bp, (uint16_t)cfg->moisture_off_bp,
                   cfg->recovery_samples, c->stale_ns, mono_now_ns());
    c->initialized = 1;
    *out = c;
    return 0;
}

void control_attach_log(control_ctx_t *c, evlog_t *log)
{
    c->log = log;
}

int control_start(control_ctx_t *c)
{
    struct sigevent ev;
    struct itimerspec its;
    char d[EVLOG_DETAIL_MAX];
    int rc;

    c->wd_chid = ChannelCreate(0);
    if (c->wd_chid == -1)
        return errno;
    c->wd_coid = ConnectAttach(0, 0, c->wd_chid, _NTO_SIDE_CHANNEL, 0);
    if (c->wd_coid == -1)
        return errno;
    SIGEV_PULSE_INIT(&ev, c->wd_coid, IRR_PRIO_WATCHDOG, IRR_PULSE_CODE(IRR_PULSE_OFS_TIMER), 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &c->wd_timer) != 0)
        return errno;
    c->timer_ok = 1;

    rc = rt_thread_create(&c->th_notify, "ctl_notify", IRR_PRIO_SAFETY_NOTIFY, notify_main, c);
    if (rc != 0)
        return rc;
    c->have_notify = 1;
    rc = rt_thread_create(&c->th_act, "ctl_actuator", IRR_PRIO_ACTUATOR, actuator_main, c);
    if (rc != 0)
        return rc;
    c->have_act = 1;

    c->wd_t0 = mono_now_ns() + c->wd_period_ns;
    rc = rt_thread_create(&c->th_wd, "ctl_watchdog", IRR_PRIO_WATCHDOG, watchdog_main, c);
    if (rc != 0)
        return rc;
    c->have_wd = 1;
    ns_to_timespec(c->wd_t0, &its.it_value);
    ns_to_timespec(c->wd_period_ns, &its.it_interval);
    if (timer_settime(c->wd_timer, TIMER_ABSTIME, &its, NULL) != 0)
        return errno;

    snprintf(d, sizeof d,
             "mode=%s local_off_first=%d safety_ipc_unbounded=%d wd_period_ns=%llu stale_ns=%llu",
             run_mode_name(c->cfg->mode), c->pol.local_off_first, c->pol.safety_ipc_unbounded,
             (unsigned long long)c->wd_period_ns, (unsigned long long)c->stale_ns);
    evlog_critical(c->log, "control", "CONTROL_START", 0, EVLOG_NO_SEQ, d);
    return 0;
}

int control_snapshot(control_ctx_t *c, pump_snapshot_t *out)
{
    if (c == NULL || out == NULL)
        return EINVAL;
    pthread_mutex_lock(&c->lock);
    pump_core_snapshot(&c->core, out);
    pthread_mutex_unlock(&c->lock);
    return 0;
}

int control_health(control_ctx_t *c)
{
    int h;
    pthread_mutex_lock(&c->lock);
    h = c->health;
    pthread_mutex_unlock(&c->lock);
    return h;
}

void control_get_stats(control_ctx_t *c, control_stats_t *out)
{
    pthread_mutex_lock(&c->lock);
    *out = c->st;
    pthread_mutex_unlock(&c->lock);
}

static int join_bounded(control_ctx_t *c, pthread_t t, const char *name)
{
    struct timespec abs;
    int rc;
    ns_to_timespec(mono_now_ns() + (uint64_t)CTL_JOIN_TIMEOUT_MS * IRR_NS_PER_MS, &abs);
    rc = pthread_timedjoin_monotonic(t, NULL, &abs);
    if (rc != 0) {
        char d[EVLOG_DETAIL_MAX];
        snprintf(d, sizeof d, "thread=%s rc=%d (blocked, e.g. unbounded baseline IPC)", name, rc);
        evlog_critical(c->log, "control", "JOIN_TIMEOUT", 0, EVLOG_NO_SEQ, d);
        c->leaked = 1;
    }
    return rc;
}

void control_stop(control_ctx_t *c)
{
    pump_snapshot_t ps;
    unsigned ev;
    uint64_t now;
    if (c == NULL || !c->initialized)
        return;
    now = mono_now_ns();
    pthread_mutex_lock(&c->lock);
    c->stop = 1;
    ev = pump_core_shutdown(&c->core, now);
    pump_core_snapshot(&c->core, &ps);
    if (c->have_notify) {
        notif_t final = {0};
        final.kind = NOTIF_PUMP_REPORT;
        final.enqueued_ns = now;
        final.pump = ps;
        (void)enqueue_locked(c, &final);
    }
    pthread_cond_broadcast(&c->ncond);
    pthread_mutex_unlock(&c->lock);
    if (ev)
        log_transition(c, "control", ev, &ps, now, EVLOG_NO_SEQ, "path=shutdown");
    if (c->timer_ok) {
        timer_delete(c->wd_timer);
        c->timer_ok = 0;
    }
    if (c->wd_coid != -1)
        (void)MsgSendPulse(c->wd_coid, IRR_PRIO_WATCHDOG, IRR_PULSE_CODE(CTL_PULSE_STOP_OFS), 0);
    if (c->have_wd && join_bounded(c, c->th_wd, "watchdog") == 0)
        c->have_wd = 0;
    if (c->have_act && join_bounded(c, c->th_act, "actuator") == 0)
        c->have_act = 0;
    if (c->have_notify && join_bounded(c, c->th_notify, "notify") == 0)
        c->have_notify = 0;
}

void control_destroy(control_ctx_t *c)
{
    if (c == NULL)
        return;
    if (c->leaked)
        return; /* a thread is still blocked; resources are reclaimed at process exit */
    if (c->wd_coid != -1)
        ConnectDetach(c->wd_coid);
    if (c->wd_chid != -1)
        ChannelDestroy(c->wd_chid);
    if (c->initialized) {
        pthread_cond_destroy(&c->ncond);
        pthread_mutex_destroy(&c->lock);
    }
    free(c);
}
