/* irrigation_edge entry point (P2-01). QNX Neutrino only.
 *
 * One process, P1 sensor threads + P2 control threads, common config.
 * Startup: broker is expected first (bounded retry). The pump starts OFF and
 * stays OFF on any startup failure. Shutdown on SIGINT/SIGTERM, run duration
 * expiry or a control thread error: stop sensor, stop control (pump OFF),
 * join, flush logs. Exit codes: 0 ok, 2 usage/config, 4 setup, 5 broker
 * unavailable in a mode whose safety path needs it, 6 thread health failure.
 */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "irrigation/config.h"
#include "irrigation/contract.h"
#include "irrigation/ipc.h"
#include "irrigation/metrics.h"
#include "irrigation/rt.h"
#include "irrigation/sensor.h"
#include "control_internal.h"

#define EDGE_IPC_OPEN_ATTEMPTS   20
#define EDGE_IPC_OPEN_RETRY_MS   100
#define EDGE_ANOMALY_STOP_OFS    21
#define EDGE_LOG_CAPACITY        16384
#define EDGE_LOG_CRIT_RESERVE    512

struct anomaly_rx {
    evlog_t *log;
    int chid, coid;
    pthread_t th;
    int started;
    volatile uint64_t received;
};

static void *anomaly_main(void *arg)
{
    struct anomaly_rx *a = arg;
    int actual = -1;
    char d[EVLOG_DETAIL_MAX];
    if (rt_verify_self(IRR_PRIO_ANOMALY_RX, &actual) != 0) {
        snprintf(d, sizeof d, "want=%d got=%d", IRR_PRIO_ANOMALY_RX, actual);
        evlog_critical(a->log, "anomaly_rx", "PRIO_MISMATCH", 0, EVLOG_NO_SEQ, d);
    }
    for (;;) {
        struct _pulse p;
        if (MsgReceivePulse(a->chid, &p, sizeof p, NULL) == -1) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (p.code == IRR_PULSE_CODE(EDGE_ANOMALY_STOP_OFS))
            break;
        if (p.code == IRR_PULSE_CODE(IRR_PULSE_OFS_ANOMALY)) {
            /* advisory only: never a command, never needed for safety */
            a->received++;
            snprintf(d, sizeof d, "value=%d advisory=1", p.value.sival_int);
            evlog_event(a->log, "anomaly_rx", "ANOMALY_PULSE", a->received,
                        (int64_t)p.value.sival_int, d);
        }
    }
    return NULL;
}

static int anomaly_start(struct anomaly_rx *a, evlog_t *log)
{
    int rc;
    memset(a, 0, sizeof *a);
    a->log = log;
    a->chid = ChannelCreate(0);
    if (a->chid == -1)
        return errno;
    a->coid = ConnectAttach(0, 0, a->chid, _NTO_SIDE_CHANNEL, 0);
    if (a->coid == -1)
        return errno;
    rc = rt_thread_create(&a->th, "edge_anomaly_rx", IRR_PRIO_ANOMALY_RX, anomaly_main, a);
    if (rc == 0)
        a->started = 1;
    return rc;
}

static void anomaly_stop(struct anomaly_rx *a)
{
    if (a->started) {
        (void)MsgSendPulse(a->coid, IRR_PRIO_ANOMALY_RX, IRR_PULSE_CODE(EDGE_ANOMALY_STOP_OFS), 0);
        pthread_join(a->th, NULL);
        a->started = 0;
    }
    if (a->coid != -1)
        ConnectDetach(a->coid);
    if (a->chid != -1)
        ChannelDestroy(a->chid);
}

static int open_broker(const run_config_t *cfg, evlog_t *log, ipc_client_t **out)
{
    int i, rc = EAGAIN;
    char d[EVLOG_DETAIL_MAX];
    for (i = 0; i < EDGE_IPC_OPEN_ATTEMPTS; i++) {
        rc = ipc_open(out, IRR_ROLE_EDGE, cfg);
        if (rc == 0)
            break;
        mono_sleep_until(mono_now_ns() + (uint64_t)EDGE_IPC_OPEN_RETRY_MS * IRR_NS_PER_MS);
    }
    snprintf(d, sizeof d, "role=EDGE rc=%d attempts=%d", rc, i < EDGE_IPC_OPEN_ATTEMPTS ? i + 1 : i);
    evlog_critical(log, "edge_main", rc == 0 ? "IPC_READY" : "IPC_UNAVAILABLE", 0, EVLOG_NO_SEQ, d);
    return rc;
}

int main(int argc, char **argv)
{
    run_config_t cfg;
    mode_policy_t pol;
    evlog_t *log = NULL;
    ipc_client_t *ipc = NULL;
    sensor_ctx_t *sensor = NULL;
    control_ctx_t *ctl = NULL;
    struct anomaly_rx arx;
    sigset_t sigs;
    char err[200], d[EVLOG_DETAIL_MAX];
    uint64_t t_start, t_end;
    int rc, exit_code = 0, health = 0, sig = 0;

    memset(&arx, 0, sizeof arx);
    arx.chid = arx.coid = -1;

    rc = config_from_args(&cfg, argc, argv, err, sizeof err);
    if (rc != 0) {
        fprintf(stderr, "irrigation_edge: %s\n", err);
        return 2;
    }
    run_mode_policy(cfg.mode, &pol);

    /* All threads inherit this mask; main waits for the signals synchronously. */
    sigemptyset(&sigs);
    sigaddset(&sigs, SIGINT);
    sigaddset(&sigs, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &sigs, NULL);

    rc = rt_set_self(IRR_PRIO_MAIN);
    if (rc != 0) {
        fprintf(stderr, "irrigation_edge: cannot set SCHED_FIFO %d (rc=%d)\n", IRR_PRIO_MAIN, rc);
        return 4;
    }
    rc = evlog_open(&log, &cfg, "edge", EDGE_LOG_CAPACITY, EDGE_LOG_CRIT_RESERVE);
    if (rc == 0)
        rc = evlog_start_writer(log, IRR_PRIO_LOG_WRITER);
    if (rc != 0) {
        fprintf(stderr, "irrigation_edge: event log setup failed rc=%d dir=%s\n", rc, cfg.evidence_dir);
        if (log)
            evlog_close(log);
        return 4;
    }
    t_start = mono_now_ns();
    snprintf(d, sizeof d, "mode=%s nonce=%llu pid=%d config=%s", run_mode_name(cfg.mode),
             (unsigned long long)cfg.run_nonce, (int)getpid(), cfg.config_path);
    evlog_event_at(log, t_start, 1, "edge_main", "RUN_START", 0, EVLOG_NO_SEQ, d);

    rc = anomaly_start(&arx, log);
    if (rc != 0) {
        snprintf(d, sizeof d, "anomaly listener rc=%d", rc);
        evlog_critical(log, "edge_main", "SETUP_FAIL", 0, EVLOG_NO_SEQ, d);
        exit_code = 4;
        goto out;
    }

    rc = open_broker(&cfg, log, &ipc);
    if (rc != 0) {
        ipc = NULL;
        if (!pol.local_off_first) {
            /* baseline/pi_only depend on the broker by design: fail safe (pump never ON) */
            exit_code = 5;
            goto out;
        }
    }

    rc = sensor_create(&sensor, &cfg, arx.coid);
    if (rc != 0) {
        snprintf(d, sizeof d, "sensor_create rc=%d", rc);
        evlog_critical(log, "edge_main", "SETUP_FAIL", 0, EVLOG_NO_SEQ, d);
        sensor = NULL;
        exit_code = 4;
        goto out;
    }
    rc = control_create(&ctl, &cfg, sensor, ipc);
    if (rc == 0) {
        control_attach_log(ctl, log);
        rc = control_start(ctl);
    }
    if (rc != 0) {
        snprintf(d, sizeof d, "control setup rc=%d", rc);
        evlog_critical(log, "edge_main", "SETUP_FAIL", 0, EVLOG_NO_SEQ, d);
        exit_code = 4;
        goto out;
    }
    rc = sensor_start(sensor);
    if (rc != 0) {
        snprintf(d, sizeof d, "sensor_start rc=%d", rc);
        evlog_critical(log, "edge_main", "SETUP_FAIL", 0, EVLOG_NO_SEQ, d);
        exit_code = 4;
        goto out;
    }
    evlog_critical(log, "edge_main", "READY", 0, EVLOG_NO_SEQ, NULL);

    /* Supervise: run duration, signals, thread health. */
    t_end = t_start + (uint64_t)cfg.run_duration_ms * IRR_NS_PER_MS;
    for (;;) {
        struct timespec to = { 0, 100 * 1000 * 1000 };
        siginfo_t si;
        sig = sigtimedwait(&sigs, &si, &to);
        if (sig > 0)
            break;
        sig = 0;
        health = control_health(ctl);
        if (health != 0) {
            exit_code = 6;
            break;
        }
        if (mono_now_ns() >= t_end)
            break;
    }
    snprintf(d, sizeof d, "cause=%s signal=%d health=%d",
             sig ? "signal" : (health ? "health" : "duration"), sig, health);
    evlog_critical(log, "edge_main", "SHUTDOWN_BEGIN", 0, EVLOG_NO_SEQ, d);

out:
    if (sensor)
        sensor_stop(sensor);
    if (ctl) {
        control_stats_t st;
        control_stop(ctl);
        control_get_stats(ctl, &st);
        snprintf(d, sizeof d,
                 "wd_jobs=%llu wd_miss=%llu wd_skipped=%llu act_jobs=%llu act_miss=%llu "
                 "notify_ok=%llu notify_fail=%llu notify_timeout=%llu",
                 (unsigned long long)st.watchdog_jobs, (unsigned long long)st.watchdog_misses,
                 (unsigned long long)st.watchdog_skipped, (unsigned long long)st.actuator_jobs,
                 (unsigned long long)st.actuator_misses, (unsigned long long)st.notify_sent,
                 (unsigned long long)st.notify_failed, (unsigned long long)st.notify_timeouts);
        evlog_critical(log, "edge_main", "CONTROL_STATS", 0, EVLOG_NO_SEQ, d);
    }
    if (sensor)
        sensor_destroy(sensor);
    if (ctl)
        control_destroy(ctl);
    if (ipc)
        ipc_close(ipc);
    anomaly_stop(&arx);
    {
        uint64_t crit = 0, drop = evlog_dropped(log, &crit);
        snprintf(d, sizeof d, "exit_code=%d log_dropped=%llu log_critical_dropped=%llu", exit_code,
                 (unsigned long long)drop, (unsigned long long)crit);
        evlog_critical(log, "edge_main", "RUN_END", 0, EVLOG_NO_SEQ, d);
    }
    evlog_close(log);
    return exit_code;
}
