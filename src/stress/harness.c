/* M4 contention harness (P2-09, joint M4). QNX Neutrino only.
 * See include/irrigation/stress.h for the handshake. */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>

#include "irrigation/contract.h"
#include "irrigation/rt.h"
#include "irrigation/stress.h"

#define H_PULSE_STOP_OFS        22  /* private: wakes the gate listener */
#define H_SNAPSHOT_DELAY_MS     150 /* let the edge report its final valid sample */
#define H_VERDICT_AFTER_ONSET_MS 2000
#define H_OPEN_ATTEMPTS         20

typedef union {
    uint16_t type;
    struct _pulse pulse;
    uint8_t raw[64];
} h_rx_t;

struct harness {
    const run_config_t *cfg;
    mode_policy_t pol;
    evlog_t *log;
    ipc_client_t *test;
    stress_t *stress;

    name_attach_t *att;
    int self_coid, broker_coid;
    pthread_t th_gate, th_ctl, th_probe;
    int have_gate, have_ctl, have_probe;

    pthread_mutex_t lock;
    pthread_cond_t cond;
    volatile int stop;
    uint32_t trial;
    int fault_acked, lock_held, lock_attempt, released, verdict, valid;
    int arm_acked, probe_done, probe_rc;
    uint64_t t_fault_ack, t_lock_held, t_lock_attempt, t_release, onset;
    char reason[64];
};

static uint64_t get_u64(const uint8_t *p)
{
    uint64_t v = 0;
    int i;
    for (i = 7; i >= 0; i--)
        v = (v << 8) | p[i];
    return v;
}
static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void put_u64(uint8_t *p, uint64_t v)
{
    int i;
    for (i = 0; i < 8; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}
static void put_u32(uint8_t *p, uint32_t v)
{
    int i;
    for (i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

/* caller holds lock */
static void invalidate_locked(harness_t *h, const char *why)
{
    if (!h->verdict) {
        h->verdict = 1;
        h->valid = 0;
        snprintf(h->reason, sizeof h->reason, "%s", why);
        pthread_cond_broadcast(&h->cond);
    }
}

/* ---- gate listener, prio 42, bounded work, never blocks on IPC ---------- */
static void *gate_main(void *arg)
{
    harness_t *h = arg;
    int actual = -1;
    char d[EVLOG_DETAIL_MAX];
    if (rt_verify_self(IRR_PRIO_HARNESS_GATE, &actual) != 0) {
        snprintf(d, sizeof d, "want=%d got=%d", IRR_PRIO_HARNESS_GATE, actual);
        evlog_critical(h->log, "harness_gate", "PRIO_MISMATCH", 0, EVLOG_NO_SEQ, d);
    }
    for (;;) {
        h_rx_t rx;
        uint64_t now;
        int rcvid = MsgReceive(h->att->chid, &rx, sizeof rx, NULL);
        if (rcvid == -1) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (rcvid > 0) {
            /* name_open() connect handshake; nothing else is served here */
            if (rx.type == _IO_CONNECT)
                MsgReply(rcvid, EOK, NULL, 0);
            else
                MsgError(rcvid, ENOSYS);
            continue;
        }
        now = mono_now_ns();
        if (rx.pulse.code == _PULSE_CODE_DISCONNECT) {
            ConnectDetach(rx.pulse.scoid);
            continue;
        }
        if (rx.pulse.code == IRR_PULSE_CODE(H_PULSE_STOP_OFS))
            break;

        if (rx.pulse.code == IRR_PULSE_CODE(IRR_PULSE_OFS_FAULT_ACK)) {
            pthread_mutex_lock(&h->lock);
            h->trial = (uint32_t)rx.pulse.value.sival_int;
            h->fault_acked = 1;
            h->t_fault_ack = now;
            pthread_cond_broadcast(&h->cond);
            pthread_mutex_unlock(&h->lock);
            snprintf(d, sizeof d, "trial=%d", rx.pulse.value.sival_int);
            evlog_event_at(h->log, now, 1, "harness_gate", "FAULT_ACK_RX", 0, EVLOG_NO_SEQ, d);
        } else if (rx.pulse.code == IRR_PULSE_CODE(IRR_PULSE_OFS_LOCK_HELD)) {
            pthread_mutex_lock(&h->lock);
            if ((uint32_t)rx.pulse.value.sival_int != h->trial)
                invalidate_locked(h, "lock_held_trial_mismatch");
            else {
                h->lock_held = 1;
                h->t_lock_held = now;
                pthread_cond_broadcast(&h->cond);
            }
            pthread_mutex_unlock(&h->lock);
            evlog_event_at(h->log, now, 1, "harness_gate", "LOCK_HELD_RX", 0, EVLOG_NO_SEQ, NULL);
        } else if (rx.pulse.code == IRR_PULSE_CODE(IRR_PULSE_OFS_BROKER_LOCK_ATTEMPT)) {
            int ok, prc = 0, src = 0;
            uint32_t trial;
            pthread_mutex_lock(&h->lock);
            h->lock_attempt = 1;
            h->t_lock_attempt = now;
            ok = h->lock_held && !h->released &&
                 (uint32_t)rx.pulse.value.sival_int == h->trial;
            trial = h->trial;
            if (!ok)
                invalidate_locked(h, h->lock_held ? "duplicate_lock_attempt" : "lock_attempt_before_lock_held");
            pthread_mutex_unlock(&h->lock);
            evlog_event_at(h->log, now, 1, "harness_gate", "BROKER_LOCK_ATTEMPT_RX", trial,
                           EVLOG_NO_SEQ, NULL);
            if (ok) {
                /* Separate FIXED_PRIORITY control channel, not the broker's
                 * request receiver. No donation to the low audit owner. */
                if (h->broker_coid != -1)
                    prc = MsgSendPulse(h->broker_coid, IRR_PRIO_AUDIT,
                                       IRR_PULSE_CODE(IRR_PULSE_OFS_RELEASE_TEST_LOAD), (int)trial);
                else
                    prc = -1;
                src = stress_trigger(h->stress, trial);
                pthread_mutex_lock(&h->lock);
                h->released = 1;
                h->t_release = mono_now_ns();
                if (prc == -1 || src != 0)
                    invalidate_locked(h, prc == -1 ? "release_pulse_failed" : "stress_busy");
                pthread_cond_broadcast(&h->cond);
                pthread_mutex_unlock(&h->lock);
                snprintf(d, sizeof d, "trial=%u release_pulse_rc=%d stress_rc=%d", trial, prc, src);
                evlog_critical(h->log, "harness_gate", "GATE_RELEASE", trial, EVLOG_NO_SEQ, d);
            }
        }
    }
    return NULL;
}

/* Fixed modes keep local OFF independent. This explicit test-only high-priority
 * request exercises the same mutex with the configured bounded timeout. It is
 * not the ordinary low-priority telemetry poller or an unbounded safety call. */
static void *probe_main(void *arg)
{
    harness_t *h = arg;
    uint8_t reply[IRR_PAYLOAD_SNAPSHOT_REPLY_LEN];
    size_t n = 0;
    uint64_t sent, returned;
    int rc;
    char d[EVLOG_DETAIL_MAX];
    pthread_mutex_lock(&h->lock);
    while (!h->stop && !h->verdict && !(h->arm_acked && h->lock_held))
        pthread_cond_wait(&h->cond, &h->lock);
    if (h->stop || h->verdict) {
        pthread_mutex_unlock(&h->lock);
        return NULL;
    }
    pthread_mutex_unlock(&h->lock);
    sent = mono_now_ns();
    rc = ipc_request(h->test, IRR_MSG_GET_SNAPSHOT, NULL, 0, reply, sizeof reply, &n,
                     (uint64_t)h->cfg->ipc_timeout_ms * IRR_NS_PER_MS);
    returned = mono_now_ns();
    snprintf(d, sizeof d, "rc=%d wait_ns=%llu bytes=%u priority=%d", rc,
             (unsigned long long)(returned-sent), (unsigned)n, IRR_PRIO_WATCHDOG);
    evlog_critical(h->log, "harness_probe", "DIAGNOSTIC_RETURN", 1, EVLOG_NO_SEQ, d);
    pthread_mutex_lock(&h->lock);
    h->probe_rc = rc;
    h->probe_done = 1;
    pthread_cond_broadcast(&h->cond);
    pthread_mutex_unlock(&h->lock);
    return NULL;
}

/* ---- control thread, low priority: all blocking IPC lives here ---------- */
static void *ctl_main(void *arg)
{
    harness_t *h = arg;
    char d[EVLOG_DETAIL_MAX];
    for (;;) {
        uint8_t reply[IRR_WIRE_MAX_PAYLOAD], pl[IRR_PAYLOAD_ARM_CONTENTION_LEN];
        size_t rlen = 0;
        uint64_t t_ack, last_valid, onset, to = (uint64_t)h->cfg->ipc_timeout_ms * IRR_NS_PER_MS;
        uint32_t trial;
        int rc;

        pthread_mutex_lock(&h->lock);
        while (!h->fault_acked && !h->stop)
            pthread_cond_wait(&h->cond, &h->lock);
        if (h->stop) {
            pthread_mutex_unlock(&h->lock);
            break;
        }
        t_ack = h->t_fault_ack;
        trial = h->trial;
        pthread_mutex_unlock(&h->lock);

        mono_sleep_until(t_ack + (uint64_t)H_SNAPSHOT_DELAY_MS * IRR_NS_PER_MS);
        rc = ipc_request(h->test, IRR_MSG_GET_SNAPSHOT, NULL, 0, reply, sizeof reply, &rlen, to);
        if (rc != 0 || rlen != IRR_PAYLOAD_SNAPSHOT_REPLY_LEN || get_u32(reply) == 0) {
            snprintf(d, sizeof d, "trial=%u GET_SNAPSHOT rc=%d len=%u", trial, rc, (unsigned)rlen);
            evlog_critical(h->log, "harness_ctl", "HARNESS_ERROR", trial, EVLOG_NO_SEQ, d);
            pthread_mutex_lock(&h->lock);
            invalidate_locked(h, "snapshot_unavailable");
            pthread_mutex_unlock(&h->lock);
            break;
        }
        /* reply: u32 have_sensor, u32 have_pump, sensor report (32 B), pump report (32 B);
         * sensor report: u64 sample_seq, u64 sampled_ns, u64 last_valid_moisture_ns ... */
        last_valid = get_u64(reply + 8 + 16);
        onset = last_valid + (uint64_t)h->cfg->stale_ms * IRR_NS_PER_MS;
        if (last_valid == 0 || last_valid > t_ack ||
            t_ack - last_valid > 2ull * h->cfg->sensor_period_ms * IRR_NS_PER_MS) {
            snprintf(d, sizeof d, "trial=%u last_valid=%llu fault_ack=%llu", trial,
                     (unsigned long long)last_valid, (unsigned long long)t_ack);
            evlog_critical(h->log, "harness_ctl", "HARNESS_ERROR", trial, EVLOG_NO_SEQ, d);
            pthread_mutex_lock(&h->lock);
            invalidate_locked(h, "last_valid_inconsistent");
            pthread_mutex_unlock(&h->lock);
            break;
        }
        put_u64(pl, onset);
        put_u32(pl + 8, h->cfg->lock_cpu_us);
        put_u32(pl + 12, h->cfg->stress_cpu_us);
        pthread_mutex_lock(&h->lock);
        h->onset = onset;
        pthread_mutex_unlock(&h->lock);
        rc = ipc_request(h->test, IRR_MSG_TEST_ARM_CONTENTION, pl, sizeof pl, reply, sizeof reply,
                         &rlen, to);
        snprintf(d, sizeof d, "trial=%u rc=%d last_valid=%llu stale_onset=%llu lock_cpu_us=%u stress_cpu_us=%u",
                 trial, rc, (unsigned long long)last_valid, (unsigned long long)onset,
                 h->cfg->lock_cpu_us, h->cfg->stress_cpu_us);
        evlog_critical(h->log, "harness_ctl", "ARM_CONTENTION", trial, EVLOG_NO_SEQ, d);

        pthread_mutex_lock(&h->lock);
        h->onset = onset;
        if (rc != 0)
            invalidate_locked(h, "arm_failed");
        else {
            h->arm_acked = 1;
            pthread_cond_broadcast(&h->cond);
        }
        while (!h->verdict && !h->stop) {
            if (h->released) {
                break;
            }
            if (rt_cond_wait_until(&h->cond, &h->lock,
                                   onset + (uint64_t)H_VERDICT_AFTER_ONSET_MS * IRR_NS_PER_MS) == ETIMEDOUT) {
                if (!h->released)
                    invalidate_locked(h, !h->lock_held ? "gate_timeout_no_lock_held"
                                                       : "gate_timeout_no_lock_attempt");
            }
        }
        if (!h->verdict && h->released && !h->stop) {
            uint64_t cpu = 0, wall = 0;
            pthread_mutex_unlock(&h->lock);
            rc = stress_wait_done(h->stress, 1, onset + H_VERDICT_AFTER_ONSET_MS * IRR_NS_PER_MS,
                                  &cpu, &wall);
            pthread_mutex_lock(&h->lock);
            if (rc || cpu < (uint64_t)h->cfg->stress_cpu_us * 1000)
                invalidate_locked(h, "stress_incomplete");
            while (h->have_probe && !h->probe_done && !h->verdict && !h->stop) {
                rc = rt_cond_wait_until(&h->cond, &h->lock,
                                       onset + H_VERDICT_AFTER_ONSET_MS * IRR_NS_PER_MS);
                if (rc) invalidate_locked(h, "probe_incomplete");
            }
            if (h->have_probe && h->probe_done && h->probe_rc != 0 &&
                !(h->cfg->mode == RUN_MODE_IPC_ONLY && h->probe_rc == ETIMEDOUT))
                invalidate_locked(h, "probe_failed");
            if (!h->verdict && !h->stop) {
                h->verdict = h->valid = 1;
                snprintf(h->reason, sizeof h->reason, "ok");
                pthread_cond_broadcast(&h->cond);
            }
        }
        /* Gate events carry their own timestamps. Keep verdict fields intact in
         * the fixed-size event detail, including the longest failure reason. */
        snprintf(d, sizeof d, "trial=%u valid=%d reason=%s",
                 trial, h->valid, h->reason);
        pthread_mutex_unlock(&h->lock);
        evlog_critical(h->log, "harness_ctl", "TRIAL_RESULT", trial, EVLOG_NO_SEQ, d);
        break; /* one fault trial per run */
    }
    return NULL;
}

int harness_create(harness_t **out, const run_config_t *cfg, evlog_t *log,
                   ipc_client_t *test_client, stress_t *stress)
{
    harness_t *h;
    int rc;
    *out = NULL;
    h = calloc(1, sizeof *h);
    if (h == NULL)
        return ENOMEM;
    h->cfg = cfg;
    run_mode_policy(cfg->mode, &h->pol);
    h->log = log;
    h->test = test_client;
    h->stress = stress;
    h->self_coid = h->broker_coid = -1;
    rc = rt_mutex_init(&h->lock, RT_MUTEX_INHERIT);
    if (rc == 0 && (rc = rt_cond_init(&h->cond)) != 0)
        pthread_mutex_destroy(&h->lock);
    if (rc != 0) {
        free(h);
        return rc;
    }
    *out = h;
    return 0;
}

int harness_start(harness_t *h)
{
    int rc, i;
    char path[512], header[128];
    int pid = 0, chid = -1, protocol = -1;
    unsigned long long receiver, audit;
    if (!h->pol.test_channels_enabled) {
        evlog_critical(h->log, "harness", "HARNESS_DISABLED", 0, EVLOG_NO_SEQ, "mode=normal");
        return 0;
    }
    if (h->test == NULL || h->stress == NULL)
        return EINVAL;
    h->att = name_attach(NULL, IRR_TEST_CHANNEL_NAME, 0);
    if (h->att == NULL)
        return errno;
    h->self_coid = ConnectAttach(0, 0, h->att->chid, _NTO_SIDE_CHANNEL, 0);
    if (h->self_coid == -1)
        return errno;
    /* Same private metadata discovery as the P3 native diagnostic. The gate is
     * deliberately not published as the application request channel. */
    if ((size_t)snprintf(path, sizeof path, "%s/p3-broker-meta.csv", h->cfg->evidence_dir) >= sizeof path)
        return ENAMETOOLONG;
    for (i = 0; i < H_OPEN_ATTEMPTS && h->broker_coid == -1; i++) {
        FILE *f = fopen(path, "r");
        if (f) {
            if (fgets(header, sizeof header, f) &&
                fscanf(f, "%d,%llu,%llu,%d,%d", &pid, &receiver, &audit, &chid, &protocol) == 5 &&
                pid > 0 && chid >= 0 && protocol == (h->pol.broker_mutex_inherit ? RT_MUTEX_INHERIT : RT_MUTEX_NONE))
                h->broker_coid = ConnectAttach(0, pid, chid, _NTO_SIDE_CHANNEL,
                                              _NTO_COF_CLOEXEC | _NTO_COF_NOSHARE);
            fclose(f);
        }
        if (h->broker_coid == -1)
            mono_sleep_until(mono_now_ns() + 100 * IRR_NS_PER_MS);
    }
    if (h->broker_coid == -1)
        return ESRCH;
    rc = rt_thread_create(&h->th_gate, "harness_gate", IRR_PRIO_HARNESS_GATE, gate_main, h);
    if (rc != 0)
        return rc;
    h->have_gate = 1;
    if (h->pol.local_off_first) {
        rc = rt_thread_create(&h->th_probe, "harness_probe", IRR_PRIO_WATCHDOG, probe_main, h);
        if (rc) return rc;
        h->have_probe = 1;
    }
    rc = rt_thread_create(&h->th_ctl, "harness_ctl", IRR_PRIO_TELEMETRY, ctl_main, h);
    if (rc != 0)
        return rc;
    h->have_ctl = 1;
    evlog_critical(h->log, "harness", "HARNESS_READY", 0, EVLOG_NO_SEQ, IRR_TEST_CHANNEL_NAME);
    return 0;
}

int harness_wait(harness_t *h, uint64_t abs_mono_ns, int *valid)
{
    int rc = 0;
    pthread_mutex_lock(&h->lock);
    while (!h->verdict && rc == 0)
        rc = rt_cond_wait_until(&h->cond, &h->lock, abs_mono_ns);
    if (h->verdict)
        rc = 0;
    if (valid)
        *valid = h->valid;
    pthread_mutex_unlock(&h->lock);
    return rc;
}

void harness_stop(harness_t *h)
{
    if (h == NULL)
        return;
    pthread_mutex_lock(&h->lock);
    h->stop = 1;
    pthread_cond_broadcast(&h->cond);
    pthread_mutex_unlock(&h->lock);
    if (h->have_ctl) {
        /* ctl may be inside a bounded ipc_request; it returns within the IPC timeout */
        pthread_join(h->th_ctl, NULL);
        h->have_ctl = 0;
    }
    if (h->have_probe) {
        pthread_join(h->th_probe, NULL);
        h->have_probe = 0;
    }
    if (h->self_coid != -1)
        (void)MsgSendPulse(h->self_coid, IRR_PRIO_HARNESS_GATE, IRR_PULSE_CODE(H_PULSE_STOP_OFS), 0);
    if (h->have_gate) {
        pthread_join(h->th_gate, NULL);
        h->have_gate = 0;
    }
}

void harness_destroy(harness_t *h)
{
    if (h == NULL)
        return;
    if (h->broker_coid != -1)
        ConnectDetach(h->broker_coid);
    if (h->self_coid != -1)
        ConnectDetach(h->self_coid);
    if (h->att)
        name_detach(h->att, 0);
    pthread_cond_destroy(&h->cond);
    pthread_mutex_destroy(&h->lock);
    free(h);
}
