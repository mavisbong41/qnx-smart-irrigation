/* m4_load: P2 test-only load and fault driver for the integrated run (P2-09).
 * QNX Neutrino only. Never part of the product processes.
 *
 * It runs beside the real ipc_security_broker (P3) and the real irrigation_edge
 * (P1 sensor + P2 control + P3 client). The edge's own P1 sensor makes the
 * moisture dropout (fault_after_ms in the shared config); this process only:
 *   1. owns IRR_TEST_CHANNEL_NAME and receives the sensor's FAULT_ACK pulse
 *      (gate thread, prio IRR_PRIO_HARNESS_GATE, bounded work);
 *   2. reads the edge's final valid moisture time from the broker
 *      (GET_SNAPSHOT as TEST_HARNESS, bounded by ipc_timeout_ms): it polls
 *      until the edge's sensor report carries a last_valid less than 1.5
 *      sensor periods before the ack, i.e. the real final valid sample;
 *   3. optionally freezes (SIGSTOP) or kills (SIGKILL) the broker at
 *      onset - 140 ms and proves it with pidin by onset - 55 ms;
 *   4. releases the M4 burn (stress.c, prio 20, stress_cpu_us of CPU) at
 *      onset - 50 ms, so the stale onset falls inside the burn;
 *   5. for a stall, sends SIGCONT at onset + hold_ms.
 * onset = last_valid + stale_ms. Every step is logged with its monotonic time
 * in events-m4load.csv (BROKER_FAULT, BURN_RELEASE and BROKER_RESUMED carry the
 * time of the kill()/stress_trigger() call, not of the log call). A step that fails or is late marks the trial INVALID;
 * nothing is retried or invented. The pass/fail verdict is computed afterwards
 * from the raw logs by scripts/integrated_check.py.
 *
 * Usage: m4_load --config F --run-id ID --mode M --evidence-dir D
 *                [--inject none|stop|kill] [--broker-pid PID] [--hold-ms N]
 * Exit: 0 trial valid, 1 trial INVALID, 2 usage, 4 setup. CP1 (P3-07
 * TEST_ARM_CONTENTION) is not used here. */
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <unistd.h>

#include "irrigation/config.h"
#include "irrigation/contract.h"
#include "irrigation/ipc.h"
#include "irrigation/metrics.h"
#include "irrigation/rt.h"
#include "irrigation/stress.h"

#define MS(x) ((uint64_t)(x) * IRR_NS_PER_MS)
#define L_PULSE_STOP_OFS   23
#define L_ACK_WAIT_MS      15000
#define L_POLL_MS          10
#define L_INJECT_BEFORE_MS 140
#define L_PROVE_BEFORE_MS  55
#define L_BURN_BEFORE_MS   50

enum inj { INJ_NONE, INJ_STOP, INJ_KILL };

typedef union {
    uint16_t type;
    struct _pulse pulse;
    uint8_t raw[64];
} rx_t;

static struct {
    evlog_t *log;
    name_attach_t *att;
    int self_coid;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int acked;
    uint64_t t_ack;
    int trial;
} g;

static uint64_t get_u64(const uint8_t *p)
{
    uint64_t v = 0;
    int i;
    for (i = 7; i >= 0; i--)
        v = (v << 8) | p[i];
    return v;
}

static void *gate_main(void *arg)
{
    (void)arg;
    for (;;) {
        rx_t rx;
        uint64_t now;
        char d[EVLOG_DETAIL_MAX];
        int rcvid = MsgReceive(g.att->chid, &rx, sizeof rx, NULL);
        if (rcvid == -1) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (rcvid > 0) {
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
        if (rx.pulse.code == IRR_PULSE_CODE(L_PULSE_STOP_OFS))
            break;
        if (rx.pulse.code == IRR_PULSE_CODE(IRR_PULSE_OFS_FAULT_ACK)) {
            pthread_mutex_lock(&g.lock);
            if (!g.acked) {
                g.acked = 1;
                g.t_ack = now;
                g.trial = rx.pulse.value.sival_int;
                pthread_cond_broadcast(&g.cond);
            }
            pthread_mutex_unlock(&g.lock);
            snprintf(d, sizeof d, "trial=%d", rx.pulse.value.sival_int);
            evlog_event_at(g.log, now, 1, "m4load_gate", "FAULT_ACK_RX", 0, EVLOG_NO_SEQ, d);
        }
    }
    return NULL;
}

/* 1 = broker tid 1 STOPPED, 2 = no threads, 0 = otherwise (pidin, no IPC) */
static int broker_state(long pid)
{
    char cmd[64], line[128];
    int n = 0, stopped = 0;
    FILE *p;
    snprintf(cmd, sizeof cmd, "pidin -p %ld -F \"%%I %%J\" 2>/dev/null", pid);
    p = popen(cmd, "r");
    if (p == NULL)
        return 0;
    while (fgets(line, sizeof line, p) != NULL) {
        long ppid = 0;
        int tid = 0;
        char st[24] = "";
        if (sscanf(line, "%ld-%d %23s", &ppid, &tid, st) != 3)
            continue;
        n++;
        if (tid == 1 && strcmp(st, "STOPPED") == 0)
            stopped = 1;
    }
    pclose(p);
    return n == 0 ? 2 : stopped;
}

int main(int argc, char **argv)
{
    run_config_t cfg;
    mode_policy_t pol;
    ipc_client_t *test = NULL;
    stress_t *st = NULL;
    pthread_t th_gate;
    int have_gate = 0, valid = 1, rc, i, nargs = 0, cont_sent = 0;
    enum inj inj = INJ_NONE;
    long bpid = 0;
    uint32_t hold_ms = 500;
    char *args[16], err[200], d[EVLOG_DETAIL_MAX], why[64] = "ok";
    uint64_t t_ack = 0, last_valid = 0, sampled = 0, onset = 0, t_sig = 0, t_seen = 0;
    uint64_t t_burn = 0, t_cont = 0, cpu = 0, wall = 0;

    args[nargs++] = argv[0];
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--inject") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcmp(v, "stop") == 0) inj = INJ_STOP;
            else if (strcmp(v, "kill") == 0) inj = INJ_KILL;
            else if (strcmp(v, "none") != 0) { fprintf(stderr, "m4_load: bad --inject %s\n", v); return 2; }
        } else if (strcmp(argv[i], "--broker-pid") == 0 && i + 1 < argc) {
            bpid = atol(argv[++i]);
        } else if (strcmp(argv[i], "--hold-ms") == 0 && i + 1 < argc) {
            hold_ms = (uint32_t)atol(argv[++i]);
        } else if (nargs < 15) {
            args[nargs++] = argv[i];
        }
    }
    if (inj != INJ_NONE && bpid <= 0) {
        fprintf(stderr, "m4_load: --inject needs --broker-pid\n");
        return 2;
    }
    if (config_from_args(&cfg, nargs, args, err, sizeof err) != 0) {
        fprintf(stderr, "m4_load: %s\n", err);
        return 2;
    }
    run_mode_policy(cfg.mode, &pol);
    if (!pol.test_channels_enabled) {
        fprintf(stderr, "m4_load: mode %s has no test channel\n", run_mode_name(cfg.mode));
        return 2;
    }
    if ((rc = rt_set_self(IRR_PRIO_MAIN)) != 0) {
        fprintf(stderr, "m4_load: SCHED_FIFO %d rc=%d\n", IRR_PRIO_MAIN, rc);
        return 4;
    }
    rc = evlog_open(&g.log, &cfg, "m4load", 1024, 64);
    if (rc == 0)
        rc = evlog_start_writer(g.log, IRR_PRIO_LOG_WRITER);
    if (rc != 0) {
        fprintf(stderr, "m4_load: log setup rc=%d\n", rc);
        return 4;
    }
    snprintf(d, sizeof d, "mode=%s inject=%s broker_pid=%ld hold_ms=%u", run_mode_name(cfg.mode),
             inj == INJ_STOP ? "SIGSTOP" : inj == INJ_KILL ? "SIGKILL" : "none", bpid, hold_ms);
    evlog_critical(g.log, "m4load", "RUN_START", 0, EVLOG_NO_SEQ, d);

    g.self_coid = -1;
    if ((rc = rt_mutex_init(&g.lock, RT_MUTEX_INHERIT)) != 0 || (rc = rt_cond_init(&g.cond)) != 0)
        goto setup_fail;
    if ((rc = stress_create(&st, &cfg, g.log)) != 0 || (rc = stress_start(st)) != 0)
        goto setup_fail;
    for (i = 0; i < 20; i++) {
        if ((rc = ipc_open(&test, IRR_ROLE_TEST_HARNESS, &cfg)) == 0)
            break;
        test = NULL;
        mono_sleep_until(mono_now_ns() + MS(100));
    }
    if (rc != 0)
        goto setup_fail;
    g.att = name_attach(NULL, IRR_TEST_CHANNEL_NAME, 0);
    if (g.att == NULL) {
        rc = errno;
        goto setup_fail;
    }
    g.self_coid = ConnectAttach(0, 0, g.att->chid, _NTO_SIDE_CHANNEL, 0);
    if ((rc = rt_thread_create(&th_gate, "m4load_gate", IRR_PRIO_HARNESS_GATE, gate_main, NULL)) != 0)
        goto setup_fail;
    have_gate = 1;
    evlog_critical(g.log, "m4load", "READY", 0, EVLOG_NO_SEQ, IRR_TEST_CHANNEL_NAME);

    /* 1. FAULT_ACK from the P1 sensor */
    pthread_mutex_lock(&g.lock);
    while (!g.acked && rc == 0)
        rc = rt_cond_wait_until(&g.cond, &g.lock, mono_now_ns() + MS(L_ACK_WAIT_MS));
    t_ack = g.t_ack;
    pthread_mutex_unlock(&g.lock);
    if (!t_ack) {
        valid = 0;
        snprintf(why, sizeof why, "no_fault_ack");
        goto verdict;
    }

    /* 2. final valid moisture time, from a dropout-sample report at the broker */
    for (;;) {
        uint8_t reply[IRR_WIRE_MAX_PAYLOAD];
        size_t rlen = 0;
        uint64_t now = mono_now_ns();
        rc = ipc_request(test, IRR_MSG_GET_SNAPSHOT, NULL, 0, reply, sizeof reply, &rlen,
                         MS(cfg.ipc_timeout_ms));
        if (rc == 0 && rlen == IRR_PAYLOAD_SNAPSHOT_REPLY_LEN && reply[0] != 0) {
            uint64_t sn = get_u64(reply + 8 + 8), lv = get_u64(reply + 8 + 16);
            /* FAULT_ACK follows the first dropout sample, one period after the
             * final valid one. Every report of that sample or a later one
             * carries last_valid = final valid; an older report's last_valid
             * is >= 2 periods before the ack and is rejected. */
            if (lv != 0 && lv <= t_ack && sn >= lv &&
                t_ack - lv < MS(cfg.sensor_period_ms) * 3 / 2) {
                last_valid = lv;
                sampled = sn;
                break;
            }
        }
        if (now > t_ack + MS(2 * cfg.sensor_period_ms)) {
            snprintf(d, sizeof d, "GET_SNAPSHOT rc=%d len=%u: no dropout report by ack+%u ms", rc,
                     (unsigned)rlen, 2 * cfg.sensor_period_ms);
            evlog_critical(g.log, "m4load", "LOAD_ERROR", 0, EVLOG_NO_SEQ, d);
            valid = 0;
            snprintf(why, sizeof why, "last_valid_unavailable");
            goto verdict;
        }
        mono_sleep_until(now + MS(L_POLL_MS));
    }
    onset = last_valid + MS(cfg.stale_ms);
    snprintf(d, sizeof d, "last_valid=%llu dropout_sample=%llu stale_onset=%llu ack=%llu",
             (unsigned long long)last_valid, (unsigned long long)sampled,
             (unsigned long long)onset, (unsigned long long)t_ack);
    evlog_critical(g.log, "m4load", "ONSET_KNOWN", 0, EVLOG_NO_SEQ, d);
    if (mono_now_ns() > onset - MS(inj != INJ_NONE ? L_INJECT_BEFORE_MS + 5 : L_BURN_BEFORE_MS + 5)) {
        valid = 0;
        snprintf(why, sizeof why, "onset_known_too_late");
        goto verdict;
    }

    /* 3. broker fault, proven before the burn */
    if (inj != INJ_NONE) {
        int want = inj == INJ_STOP ? 1 : 2, seen = -1;
        mono_sleep_until(onset - MS(L_INJECT_BEFORE_MS));
        t_sig = mono_now_ns();
        rc = kill((pid_t)bpid, inj == INJ_STOP ? SIGSTOP : SIGKILL) == 0 ? 0 : errno;
        while (rc == 0) {
            seen = broker_state(bpid);
            t_seen = mono_now_ns();
            if (seen == want || t_seen >= onset - MS(L_PROVE_BEFORE_MS))
                break;
            mono_sleep_until(t_seen + MS(1));
        }
        snprintf(d, sizeof d, "signal=%s rc=%d state=%d seen_after_us=%llu",
                 inj == INJ_STOP ? "SIGSTOP" : "SIGKILL", rc, seen,
                 (unsigned long long)((t_seen - t_sig) / 1000));
        evlog_event_at(g.log, t_sig, 1, "m4load", "BROKER_FAULT", 0, EVLOG_NO_SEQ, d);
        if (rc != 0 || seen != want) {
            valid = 0;
            snprintf(why, sizeof why, "broker_fault_not_proven");
        }
    }

    /* 4. M4 burn over the onset */
    mono_sleep_until(onset - MS(L_BURN_BEFORE_MS));
    t_burn = mono_now_ns();
    rc = stress_trigger(st, (uint32_t)g.trial);
    snprintf(d, sizeof d, "stress_rc=%d onset_minus_us=%lld", rc,
             (long long)((int64_t)(onset - t_burn) / 1000));
    evlog_event_at(g.log, t_burn, 1, "m4load", "BURN_RELEASE", 0, EVLOG_NO_SEQ, d);
    if (rc != 0) {
        valid = 0;
        snprintf(why, sizeof why, "stress_busy");
    }

    /* 5. resume a frozen broker */
    if (inj == INJ_STOP) {
        mono_sleep_until(onset + MS(hold_ms));
        t_cont = mono_now_ns();
        rc = kill((pid_t)bpid, SIGCONT) == 0 ? 0 : errno;
        cont_sent = 1;
        snprintf(d, sizeof d, "rc=%d onset_plus_us=%llu", rc,
                 (unsigned long long)((t_cont - onset) / 1000));
        evlog_event_at(g.log, t_cont, 1, "m4load", "BROKER_RESUMED", 0, EVLOG_NO_SEQ, d);
    }
    if (stress_wait_done(st, 1, mono_now_ns() + MS(3000), &cpu, &wall) != 0) {
        valid = 0;
        snprintf(why, sizeof why, "burn_not_done");
    }

verdict:
    if (inj == INJ_STOP && t_sig && !cont_sent)
        (void)kill((pid_t)bpid, SIGCONT); /* never leave the broker frozen */
    snprintf(d, sizeof d, "valid=%d reason=%s burn_cpu_ns=%llu burn_wall_ns=%llu", valid, why,
             (unsigned long long)cpu, (unsigned long long)wall);
    evlog_critical(g.log, "m4load", "TRIAL_RESULT", 0, EVLOG_NO_SEQ, d);
    rc = valid ? 0 : 1;
    goto out;

setup_fail:
    snprintf(d, sizeof d, "rc=%d", rc);
    evlog_critical(g.log, "m4load", "SETUP_FAIL", 0, EVLOG_NO_SEQ, d);
    rc = 4;
out:
    if (have_gate) {
        (void)MsgSendPulse(g.self_coid, IRR_PRIO_HARNESS_GATE, IRR_PULSE_CODE(L_PULSE_STOP_OFS), 0);
        pthread_join(th_gate, NULL);
    }
    if (st) {
        stress_stop(st);
        stress_destroy(st);
    }
    if (test)
        ipc_close(test);
    if (g.self_coid != -1)
        ConnectDetach(g.self_coid);
    if (g.att)
        name_detach(g.att, 0);
    evlog_close(g.log);
    return rc;
}
