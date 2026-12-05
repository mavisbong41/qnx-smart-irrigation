/* SCHED_FIFO thread creation with readback, explicit mutex protocols and
 * monotonic condition variables (shared). */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <string.h>
#include <stdlib.h>
#ifdef __QNX__
#include <sys/neutrino.h>
#endif
#include "irrigation/rt.h"

int rt_thread_create(pthread_t *tid, const char *name, int prio,
                     void *(*fn)(void *), void *arg)
{
    pthread_attr_t attr;
    struct sched_param sp;
    int rc;

    rc = pthread_attr_init(&attr);
    if (rc != 0)
        return rc;
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_JOINABLE);
#ifdef __QNX__
    rc = pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    if (rc == 0)
        rc = pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
    if (rc == 0) {
        memset(&sp, 0, sizeof sp);
        sp.sched_priority = prio;
        rc = pthread_attr_setschedparam(&attr, &sp);
    }
    if (rc != 0) {
        pthread_attr_destroy(&attr);
        return rc;
    }
#else
    (void)sp;
    (void)prio;
#endif
    rc = pthread_create(tid, &attr, fn, arg);
    pthread_attr_destroy(&attr);
#ifdef __QNX__
    if (rc == 0 && name != NULL)
        (void)pthread_setname_np(*tid, name);
#else
    (void)name;
#endif
    return rc;
}

int rt_verify_self(int expected_prio, int *actual_prio)
{
    int policy = -1;
    struct sched_param sp;
    int rc = pthread_getschedparam(pthread_self(), &policy, &sp);
    if (rc != 0)
        return rc;
    if (actual_prio != NULL)
        *actual_prio = sp.sched_priority;
#ifdef __QNX__
    if (policy != SCHED_FIFO || sp.sched_priority != expected_prio)
        return EPERM;
    /* Controlled experiments use one verified CPU on an SMP image. A zero
     * argument reads the current runmask without changing it. Preserve the
     * original CPU0 diagnostic switch for older recorded runs. */
    {
        const char *requested = getenv("IRR_P3_REQUIRE_CPU");
        int legacy_cpu0 = getenv("IRR_P3_REQUIRE_CPU0") != NULL;
        unsigned wanted = 0;
        unsigned mask = 0;
        if (requested) {
            char *end;
            unsigned long cpu;
            if (!*requested)
                return EINVAL;
            cpu = strtoul(requested, &end, 10);
            if (*end || cpu >= 32)
                return EINVAL;
            wanted = 1u << cpu;
        }
        if (legacy_cpu0 && wanted && wanted != 1)
            return EINVAL;
        if (legacy_cpu0)
            wanted = 1;
        if (wanted) {
            if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &mask) == -1)
                return errno;
            if (mask != wanted)
                return EINVAL;
        }
    }
#else
    (void)expected_prio;
#endif
    return 0;
}

int rt_set_self(int prio)
{
#ifdef __QNX__
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = prio;
    return pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
#else
    (void)prio;
    return 0;
#endif
}

int rt_mutex_init(pthread_mutex_t *m, int protocol)
{
    pthread_mutexattr_t a;
    int rc = pthread_mutexattr_init(&a);
    if (rc != 0)
        return rc;
#if defined(__QNX__) || defined(_POSIX_THREAD_PRIO_INHERIT)
    {
        int want = (protocol == RT_MUTEX_INHERIT) ? PTHREAD_PRIO_INHERIT : PTHREAD_PRIO_NONE;
        int got = -1;
        rc = pthread_mutexattr_setprotocol(&a, want);
        if (rc == 0)
            rc = pthread_mutexattr_getprotocol(&a, &got);
        if (rc == 0 && got != want)
            rc = EINVAL;
    }
#else
    (void)protocol;
#endif
    if (rc == 0)
        rc = pthread_mutex_init(m, &a);
    pthread_mutexattr_destroy(&a);
    return rc;
}

int rt_cond_init(pthread_cond_t *c)
{
    pthread_condattr_t a;
    int rc = pthread_condattr_init(&a);
    if (rc != 0)
        return rc;
    rc = pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    if (rc == 0)
        rc = pthread_cond_init(c, &a);
    pthread_condattr_destroy(&a);
    return rc;
}

int rt_cond_wait_until(pthread_cond_t *c, pthread_mutex_t *m, uint64_t abs_ns)
{
    struct timespec ts;
    int rc;
    ns_to_timespec(abs_ns, &ts);
    rc = pthread_cond_timedwait(c, m, &ts);
    return (rc == ETIMEDOUT) ? ETIMEDOUT : rc;
}
