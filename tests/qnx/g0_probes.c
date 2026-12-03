/* G0 environment probes (master spec section 7). Run on the actual QNX target:
 *     qnx_tests g0 --out g0-results.csv
 * Each probe reports what it actually observed. A probe that cannot run
 * reports BLOCKED with the reason. Linux/host builds do not contain probes. */
#include "qnx_tests.h"

#ifdef __QNX__
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include "irrigation/contract.h"
#include "irrigation/rt.h"

#define PROBE_NAME "scse3143.g0probe"
#define PROBE_MSG_PING 600
#define PROBE_MSG_QUIT 601
#define PROBE_MSG_HOLD 602

typedef struct { uint16_t type; uint16_t subtype; uint32_t value; } probe_msg_t;
typedef union { uint16_t type; struct _pulse pulse; probe_msg_t m; } probe_rx_t;

/* ---- G0-01 clock resolution ---------------------------------------------- */
static qt_verdict_t g0_clock(char *o, size_t cap)
{
    struct timespec r;
    if (clock_getres(CLOCK_MONOTONIC, &r) != 0) {
        snprintf(o, cap, "clock_getres errno=%d", errno);
        return QT_FAIL;
    }
    snprintf(o, cap, "CLOCK_MONOTONIC res_ns=%llu", (unsigned long long)timespec_to_ns(&r));
    return QT_PASS;
}

/* ---- G0-02 SCHED_FIFO priority readback ---------------------------------- */
struct prio_arg { int want, got, rc; };
static void *prio_thread(void *a)
{
    struct prio_arg *p = a;
    p->rc = rt_verify_self(p->want, &p->got);
    return NULL;
}
static qt_verdict_t g0_fifo(char *o, size_t cap)
{
    pthread_t t;
    struct prio_arg a = { IRR_PRIO_WATCHDOG, -1, -1 };
    int rc = rt_thread_create(&t, "g0_prio", a.want, prio_thread, &a);
    if (rc != 0) {
        snprintf(o, cap, "rt_thread_create rc=%d (check privileges for prio %d)", rc, a.want);
        return QT_FAIL;
    }
    pthread_join(t, NULL);
    snprintf(o, cap, "want=%d got=%d verify_rc=%d", a.want, a.got, a.rc);
    return a.rc == 0 ? QT_PASS : QT_FAIL;
}

/* ---- G0-03/04 mutex protocol readback and real inheritance effect --------- */
static pthread_mutex_t pi_m;
static volatile int pi_locked, pi_high_waiting, pi_release;
static int pi_low_max;

static void *pi_low(void *a)
{
    (void)a;
    pthread_mutex_lock(&pi_m);
    pi_locked = 1;
    pi_low_max = 0;
    while (!pi_release) {
        int pol;
        struct sched_param sp;
        if (pthread_getschedparam(pthread_self(), &pol, &sp) == 0 &&
            sp.sched_curpriority > pi_low_max)
            pi_low_max = sp.sched_curpriority;
        delay(1);
    }
    pthread_mutex_unlock(&pi_m);
    return NULL;
}
static void *pi_high(void *a)
{
    (void)a;
    pi_high_waiting = 1;
    pthread_mutex_lock(&pi_m);
    pthread_mutex_unlock(&pi_m);
    return NULL;
}
static qt_verdict_t run_pi(int protocol, int *eff)
{
    pthread_t lo, hi;
    int rc;
    pi_locked = pi_high_waiting = pi_release = 0;
    if (rt_mutex_init(&pi_m, protocol) != 0)
        return QT_FAIL;
    rc = rt_thread_create(&lo, "g0_pi_low", IRR_PRIO_AUDIT, pi_low, NULL);
    if (rc != 0)
        return QT_FAIL;
    while (!pi_locked)
        delay(1);
    rc = rt_thread_create(&hi, "g0_pi_high", IRR_PRIO_WATCHDOG, pi_high, NULL);
    if (rc != 0) {
        pi_release = 1;
        pthread_join(lo, NULL);
        return QT_FAIL;
    }
    delay(30);
    pi_release = 1;
    pthread_join(lo, NULL);
    pthread_join(hi, NULL);
    pthread_mutex_destroy(&pi_m);
    *eff = pi_low_max;
    return QT_PASS;
}
static qt_verdict_t g0_mutex_pi(char *o, size_t cap)
{
    int eff_none = -1, eff_inh = -1;
    if (rt_set_self(45) != 0) {
        snprintf(o, cap, "cannot set probe main to prio 45 (privileges)");
        return QT_BLOCKED;
    }
    if (run_pi(RT_MUTEX_NONE, &eff_none) != QT_PASS ||
        run_pi(RT_MUTEX_INHERIT, &eff_inh) != QT_PASS) {
        snprintf(o, cap, "thread/mutex setup failed");
        return QT_FAIL;
    }
    snprintf(o, cap, "low owner max effective prio: NONE=%d INHERIT=%d (low=%d high=%d)",
             eff_none, eff_inh, IRR_PRIO_AUDIT, IRR_PRIO_WATCHDOG);
    return (eff_none == IRR_PRIO_AUDIT && eff_inh == IRR_PRIO_WATCHDOG) ? QT_PASS : QT_FAIL;
}

/* ---- G0-05 periodic timer + pulse --------------------------------------- */
static qt_verdict_t g0_timer_pulse(char *o, size_t cap)
{
    const uint64_t period = 20 * IRR_NS_PER_MS;
    const int n = 50;
    struct sigevent ev;
    struct itimerspec its;
    struct _pulse p;
    timer_t tid;
    uint64_t start, max_j = 0, sum_j = 0;
    int chid, coid, k, got = 0;

    if (rt_set_self(IRR_PRIO_WATCHDOG) != 0) {
        snprintf(o, cap, "cannot set prio %d", IRR_PRIO_WATCHDOG);
        return QT_BLOCKED;
    }
    chid = ChannelCreate(0);
    if (chid == -1) {
        snprintf(o, cap, "ChannelCreate errno=%d", errno);
        return QT_FAIL;
    }
    coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1) {
        snprintf(o, cap, "ConnectAttach errno=%d", errno);
        ChannelDestroy(chid);
        return QT_FAIL;
    }
    SIGEV_PULSE_INIT(&ev, coid, IRR_PRIO_WATCHDOG, IRR_PULSE_CODE(IRR_PULSE_OFS_TIMER), 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) != 0) {
        snprintf(o, cap, "timer_create errno=%d", errno);
        ConnectDetach(coid);
        ChannelDestroy(chid);
        return QT_FAIL;
    }
    start = mono_now_ns() + period;
    ns_to_timespec(start, &its.it_value);
    ns_to_timespec(period, &its.it_interval);
    if (timer_settime(tid, TIMER_ABSTIME, &its, NULL) != 0) {
        snprintf(o, cap, "timer_settime errno=%d", errno);
        timer_delete(tid);
        ConnectDetach(coid);
        ChannelDestroy(chid);
        return QT_FAIL;
    }
    for (k = 0; k < n; k++) {
        uint64_t now, intended, j;
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1)
            break;
        now = mono_now_ns();
        intended = start + (uint64_t)k * period;
        j = now > intended ? now - intended : 0;
        if (j > max_j)
            max_j = j;
        sum_j += j;
        got++;
    }
    timer_delete(tid);
    ConnectDetach(coid);
    ChannelDestroy(chid);
    snprintf(o, cap, "pulses=%d/%d period_ms=20 release_latency_us mean=%llu max=%llu",
             got, n, (unsigned long long)(got ? sum_j / got / 1000 : 0),
             (unsigned long long)(max_j / 1000));
    return got == n ? QT_PASS : QT_FAIL;
}

/* ---- G0-06/07 native IPC server used by ping and timeout probes ----------- */
struct srv { name_attach_t *att; volatile int ready; int cooperative_unblock; };

static void *probe_server(void *a)
{
    struct srv *s = a;
    probe_rx_t rx;
    s->att = name_attach(NULL, PROBE_NAME, 0);
    s->ready = s->att ? 1 : -1;
    if (s->att == NULL)
        return NULL;
    for (;;) {
        int rcvid = MsgReceive(s->att->chid, &rx, sizeof rx, NULL);
        if (rcvid == -1)
            break;
        if (rcvid == 0) {
            if (rx.pulse.code == _PULSE_CODE_DISCONNECT)
                ConnectDetach(rx.pulse.scoid);
            else if (rx.pulse.code == _PULSE_CODE_UNBLOCK && s->cooperative_unblock)
                MsgError(rx.pulse.value.sival_int, ETIMEDOUT);
            continue;
        }
        if (rx.type == _IO_CONNECT) {
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        if (rx.type > _IO_BASE && rx.type <= _IO_MAX) {
            MsgError(rcvid, ENOSYS);
            continue;
        }
        if (rx.m.type == PROBE_MSG_PING) {
            probe_msg_t r = rx.m;
            r.value = rx.m.value + 1;
            MsgReply(rcvid, EOK, &r, sizeof r);
        } else if (rx.m.type == PROBE_MSG_HOLD) {
            /* deliberately do not reply: either answer the unblock pulse
             * (cooperative) or hold for 200 ms then reply late */
            if (!s->cooperative_unblock) {
                delay(200);
                MsgReply(rcvid, EOK, NULL, 0);
            }
        } else if (rx.m.type == PROBE_MSG_QUIT) {
            MsgReply(rcvid, EOK, NULL, 0);
            break;
        } else {
            MsgError(rcvid, EINVAL);
        }
    }
    name_detach(s->att, 0);
    return NULL;
}

static int start_server(struct srv *s, pthread_t *t, int coop)
{
    memset(s, 0, sizeof *s);
    s->cooperative_unblock = coop;
    if (rt_thread_create(t, "g0_srv", IRR_PRIO_BROKER, probe_server, s) != 0)
        return -1;
    while (s->ready == 0)
        delay(1);
    return s->ready == 1 ? 0 : -1;
}

static void stop_server(int coid, pthread_t t)
{
    probe_msg_t q = { PROBE_MSG_QUIT, 0, 0 };
    MsgSend(coid, &q, sizeof q, NULL, 0);
    name_close(coid);
    pthread_join(t, NULL);
}

static qt_verdict_t g0_ipc_ping(char *o, size_t cap)
{
    struct srv s;
    pthread_t t;
    probe_msg_t m = { PROBE_MSG_PING, 0, 41 }, r;
    uint64_t t0, t1;
    int coid;
    if (start_server(&s, &t, 1) != 0) {
        snprintf(o, cap, "name_attach failed errno=%d", errno);
        return QT_FAIL;
    }
    coid = name_open(PROBE_NAME, 0);
    if (coid == -1) {
        snprintf(o, cap, "name_open errno=%d", errno);
        return QT_FAIL;
    }
    t0 = mono_now_ns();
    if (MsgSend(coid, &m, sizeof m, &r, sizeof r) == -1) {
        snprintf(o, cap, "MsgSend errno=%d", errno);
        stop_server(coid, t);
        return QT_FAIL;
    }
    t1 = mono_now_ns();
    stop_server(coid, t);
    snprintf(o, cap, "name_attach/name_open/MsgSend/MsgReply ok reply=%u rtt_us=%llu",
             r.value, (unsigned long long)((t1 - t0) / 1000));
    return r.value == 42 ? QT_PASS : QT_FAIL;
}

static qt_verdict_t timeout_case(int coop, char *o, size_t cap, uint64_t *elapsed, int *err)
{
    struct srv s;
    pthread_t t;
    probe_msg_t m = { PROBE_MSG_HOLD, 0, 0 };
    uint64_t to = 30 * IRR_NS_PER_MS, t0;
    int coid, rc;
    if (start_server(&s, &t, coop) != 0)
        return QT_FAIL;
    coid = name_open(PROBE_NAME, 0);
    if (coid == -1)
        return QT_FAIL;
    t0 = mono_now_ns();
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &to, NULL);
    rc = MsgSend(coid, &m, sizeof m, NULL, 0);
    *err = (rc == -1) ? errno : 0;
    *elapsed = mono_now_ns() - t0;
    if (!coop)
        delay(250); /* let the late reply happen before shutdown */
    stop_server(coid, t);
    (void)o; (void)cap;
    return QT_PASS;
}

static qt_verdict_t g0_ipc_timeout(char *o, size_t cap)
{
    uint64_t e1 = 0, e2 = 0;
    int r1 = 0, r2 = 0;
    if (timeout_case(1, o, cap, &e1, &r1) != QT_PASS ||
        timeout_case(0, o, cap, &e2, &r2) != QT_PASS) {
        snprintf(o, cap, "server setup failed errno=%d", errno);
        return QT_FAIL;
    }
    snprintf(o, cap,
             "TimerTimeout 30ms: cooperative server errno=%d elapsed_us=%llu; "
             "non-cooperative server errno=%d elapsed_us=%llu",
             r1, (unsigned long long)(e1 / 1000), r2, (unsigned long long)(e2 / 1000));
    /* Pass criterion: the cooperative case returns ETIMEDOUT near 30 ms. The
     * non-cooperative result is recorded, not judged (documents UNBLOCK semantics). */
    return (r1 == ETIMEDOUT && e1 < 60 * IRR_NS_PER_MS) ? QT_PASS : QT_FAIL;
}

/* ---- G0-08 monotonic condvar --------------------------------------------- */
static qt_verdict_t g0_condvar(char *o, size_t cap)
{
    pthread_mutex_t m;
    pthread_cond_t c;
    uint64_t t0, t1;
    int rc;
    if (rt_mutex_init(&m, RT_MUTEX_INHERIT) != 0 || rt_cond_init(&c) != 0) {
        snprintf(o, cap, "init failed");
        return QT_FAIL;
    }
    pthread_mutex_lock(&m);
    t0 = mono_now_ns();
    rc = rt_cond_wait_until(&c, &m, t0 + 20 * IRR_NS_PER_MS);
    t1 = mono_now_ns();
    pthread_mutex_unlock(&m);
    pthread_cond_destroy(&c);
    pthread_mutex_destroy(&m);
    snprintf(o, cap, "CLOCK_MONOTONIC condvar rc=%d waited_us=%llu (target 20000)",
             rc, (unsigned long long)((t1 - t0) / 1000));
    return (rc == ETIMEDOUT && t1 - t0 >= 20 * IRR_NS_PER_MS) ? QT_PASS : QT_FAIL;
}

/* ---- G0-09 thread CPU clock ---------------------------------------------- */
static qt_verdict_t g0_thread_cpu(char *o, size_t cap)
{
    uint64_t c0 = thread_cpu_ns(), w0 = mono_now_ns(), c1;
    volatile uint64_t x = 0;
    while (mono_now_ns() - w0 < 5 * IRR_NS_PER_MS)
        x++;
    c1 = thread_cpu_ns();
    snprintf(o, cap, "busy 5ms wall -> thread cpu_us=%llu", (unsigned long long)((c1 - c0) / 1000));
    return (c0 != 0 && c1 > c0) ? QT_PASS : QT_FAIL;
}

/* ---- G0-10 UDP target -> host ----------------------------------------------- */
static qt_verdict_t g0_udp(char *o, size_t cap)
{
    const char *addr = getenv("IRR_HOST_ADDR");
    const char *port = getenv("IRR_HOST_PORT");
    struct sockaddr_in sa;
    int fd;
    const char msg[] = "{\"probe\":\"g0-udp\"}";
    if (addr == NULL || port == NULL) {
        snprintf(o, cap, "set IRR_HOST_ADDR and IRR_HOST_PORT; confirm receipt on host manually");
        return QT_BLOCKED;
    }
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)atoi(port));
    if (inet_pton(AF_INET, addr, &sa.sin_addr) != 1) {
        snprintf(o, cap, "bad IRR_HOST_ADDR");
        return QT_FAIL;
    }
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        snprintf(o, cap, "socket errno=%d", errno);
        return QT_FAIL;
    }
    if (sendto(fd, msg, sizeof msg - 1, 0, (struct sockaddr *)&sa, sizeof sa) < 0) {
        snprintf(o, cap, "sendto errno=%d", errno);
        close(fd);
        return QT_FAIL;
    }
    close(fd);
    snprintf(o, cap, "sent to %s:%s - PASS only after host confirms receipt", addr, port);
    return QT_BLOCKED;
}

static qt_verdict_t g0_manual(char *o, size_t cap)
{
    snprintf(o, cap, "manual: crypto/HMAC probe (P3), MsgRegisterEvent probe (P3), "
                     ".kev capture and open in System Profiler (all)");
    return QT_BLOCKED;
}

static const qt_case_t G0_CASES[] = {
    { "G0-01", "monotonic clock resolution", g0_clock },
    { "G0-02", "SCHED_FIFO priority readback", g0_fifo },
    { "G0-03", "mutex NONE vs INHERIT real effect", g0_mutex_pi },
    { "G0-04", "periodic timer_create + pulse", g0_timer_pulse },
    { "G0-05", "native IPC ping", g0_ipc_ping },
    { "G0-06", "TimerTimeout send/reply", g0_ipc_timeout },
    { "G0-07", "monotonic condvar", g0_condvar },
    { "G0-08", "thread CPU clock", g0_thread_cpu },
    { "G0-09", "UDP target to host", g0_udp },
    { "G0-10", "manual checks", g0_manual },
};

const qt_suite_t g0_suite = { "g0", G0_CASES, sizeof G0_CASES / sizeof G0_CASES[0] };

#endif /* __QNX__ */
