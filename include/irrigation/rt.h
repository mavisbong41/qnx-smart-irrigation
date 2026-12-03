/* Shared real-time helpers: monotonic time, thread CPU time, SCHED_FIFO threads
 * with priority readback, mutexes with explicit protocol. src/common/{clock,rt}.c */
#ifndef IRRIGATION_RT_H
#define IRRIGATION_RT_H

#include <stdint.h>
#include <pthread.h>
#include <time.h>

#define IRR_NS_PER_MS 1000000ull
#define IRR_NS_PER_US 1000ull

uint64_t mono_now_ns(void);          /* CLOCK_MONOTONIC */
uint64_t thread_cpu_ns(void);        /* CLOCK_THREAD_CPUTIME_ID, 0 if unsupported */
void ns_to_timespec(uint64_t ns, struct timespec *ts);
uint64_t timespec_to_ns(const struct timespec *ts);
/* Sleep until absolute CLOCK_MONOTONIC ns (restarts on EINTR). */
void mono_sleep_until(uint64_t abs_ns);

/* Create a joinable SCHED_FIFO thread at prio (explicit sched, no inheritance
 * from creator). On non-QNX hosts the policy request is best effort.
 * Returns 0 or positive errno. */
int rt_thread_create(pthread_t *tid, const char *name, int prio,
                     void *(*fn)(void *), void *arg);
/* Called from inside a thread: read back policy/priority. Returns 0 when it is
 * SCHED_FIFO at expected prio, EPERM-like positive errno otherwise.
 * *actual_prio receives the observed priority (may be NULL). */
int rt_verify_self(int expected_prio, int *actual_prio);
/* Set calling thread to SCHED_FIFO prio (used by main threads). */
int rt_set_self(int prio);

#define RT_MUTEX_NONE    0
#define RT_MUTEX_INHERIT 1
/* Init mutex with explicit protocol and read it back. 0 or positive errno. */
int rt_mutex_init(pthread_mutex_t *m, int protocol);
/* Init condvar on CLOCK_MONOTONIC. 0 or positive errno. */
int rt_cond_init(pthread_cond_t *c);
/* Wait on cond until absolute monotonic ns; returns 0 or ETIMEDOUT. */
int rt_cond_wait_until(pthread_cond_t *c, pthread_mutex_t *m, uint64_t abs_ns);

#endif
