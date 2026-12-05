/* M4 CPU stress worker (P2-08). See include/irrigation/stress.h.
 * Medium priority 20, gated, bounded by thread CPU time and a wall cap. */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "irrigation/contract.h"
#include "irrigation/rt.h"
#include "irrigation/stress.h"

#define STRESS_WALL_CAP_MS   5000 /* safety cap if preempted for a long time */
#define STRESS_DEADLINE_MS   500  /* master timing table: D = 500 ms */
#define STRESS_INNER_LOOP    20000

struct stress {
    const run_config_t *cfg;
    evlog_t *log;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int pending, running, started;
    volatile int stop;
    uint32_t trial;
    uint64_t trigger_ns;
    uint32_t done_count;
    uint64_t last_cpu, last_wall;
    pthread_t th;
};

static void burn(stress_t *s, uint32_t trial, uint64_t release)
{
    const uint64_t budget = (uint64_t)s->cfg->stress_cpu_us * IRR_NS_PER_US;
    const uint64_t cap = (uint64_t)STRESS_WALL_CAP_MS * IRR_NS_PER_MS;
    volatile uint64_t x = 0;
    uint64_t w0 = mono_now_ns(), c0 = thread_cpu_ns(), cpu = 0, wall = 0;
    int cpu_clock = (c0 != 0), completed = 0;
    char d[EVLOG_DETAIL_MAX];
    job_record_t j;

    snprintf(d, sizeof d, "trial=%u budget_cpu_ns=%llu cpu_clock=%d", trial,
             (unsigned long long)budget, cpu_clock);
    evlog_event_at(s->log, w0, 1, "stress", "STRESS_START", trial, EVLOG_NO_SEQ, d);
    for (;;) {
        int i;
        for (i = 0; i < STRESS_INNER_LOOP; i++)
            x += (uint64_t)i * (uint64_t)i;
        wall = mono_now_ns() - w0;
        cpu = cpu_clock ? thread_cpu_ns() - c0 : wall;
        if (cpu >= budget) {
            completed = 1;
            break;
        }
        if (wall >= cap || s->stop)
            break;
    }
    snprintf(d, sizeof d, "trial=%u cpu_ns=%llu wall_ns=%llu completed=%d", trial,
             (unsigned long long)cpu, (unsigned long long)wall, completed);
    evlog_event(s->log, "stress", "STRESS_END", trial, EVLOG_NO_SEQ, d);

    memset(&j, 0, sizeof j);
    snprintf(j.task, sizeof j.task, "stress");
    j.job_id = trial;
    j.release_ns = release;
    j.start_ns = w0;
    j.finish_ns = w0 + wall;
    j.cpu_ns = cpu;
    j.deadline_ns = release + (uint64_t)STRESS_DEADLINE_MS * IRR_NS_PER_MS;
    j.outcome = !completed ? "ABORTED" : (j.finish_ns > j.deadline_ns ? "MISS" : "OK");
    evlog_job(s->log, &j);

    pthread_mutex_lock(&s->lock);
    s->running = 0;
    s->done_count++;
    s->last_cpu = cpu;
    s->last_wall = wall;
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->lock);
}

static void *stress_main(void *arg)
{
    stress_t *s = arg;
    int actual = -1;
    char d[EVLOG_DETAIL_MAX];
    int rc = rt_verify_self(IRR_PRIO_STRESS, &actual);
    snprintf(d, sizeof d, "policy=FIFO want=%d got=%d rc=%d", IRR_PRIO_STRESS, actual, rc);
    evlog_critical(s->log, "stress", rc == 0 ? "PRIO_OK" : "PRIO_MISMATCH", 0, EVLOG_NO_SEQ, d);
    for (;;) {
        uint32_t trial;
        uint64_t release;
        pthread_mutex_lock(&s->lock);
        while (!s->pending && !s->stop)
            pthread_cond_wait(&s->cond, &s->lock);
        if (s->stop) {
            pthread_mutex_unlock(&s->lock);
            break;
        }
        s->pending = 0;
        s->running = 1;
        trial = s->trial;
        release = s->trigger_ns;
        pthread_mutex_unlock(&s->lock);
        burn(s, trial, release);
    }
    return NULL;
}

int stress_create(stress_t **out, const run_config_t *cfg, evlog_t *log)
{
    stress_t *s;
    int rc;
    *out = NULL;
    s = calloc(1, sizeof *s);
    if (s == NULL)
        return ENOMEM;
    s->cfg = cfg;
    s->log = log;
    rc = rt_mutex_init(&s->lock, RT_MUTEX_INHERIT);
    if (rc == 0 && (rc = rt_cond_init(&s->cond)) != 0)
        pthread_mutex_destroy(&s->lock);
    if (rc != 0) {
        free(s);
        return rc;
    }
    *out = s;
    return 0;
}

int stress_start(stress_t *s)
{
    int rc = rt_thread_create(&s->th, "m4_stress", IRR_PRIO_STRESS, stress_main, s);
    if (rc == 0)
        s->started = 1;
    return rc;
}

int stress_trigger(stress_t *s, uint32_t trial)
{
    int rc = 0;
    pthread_mutex_lock(&s->lock);
    if (s->pending || s->running || s->stop) {
        rc = EBUSY;
    } else {
        s->pending = 1;
        s->trial = trial;
        s->trigger_ns = mono_now_ns();
        pthread_cond_signal(&s->cond);
    }
    pthread_mutex_unlock(&s->lock);
    return rc;
}

int stress_wait_done(stress_t *s, uint32_t count, uint64_t abs_mono_ns,
                     uint64_t *cpu_ns, uint64_t *wall_ns)
{
    int rc = 0;
    pthread_mutex_lock(&s->lock);
    while (s->done_count < count && rc == 0)
        rc = rt_cond_wait_until(&s->cond, &s->lock, abs_mono_ns);
    if (s->done_count >= count)
        rc = 0;
    if (cpu_ns)
        *cpu_ns = s->last_cpu;
    if (wall_ns)
        *wall_ns = s->last_wall;
    pthread_mutex_unlock(&s->lock);
    return rc;
}

void stress_stop(stress_t *s)
{
    if (s == NULL)
        return;
    pthread_mutex_lock(&s->lock);
    s->stop = 1;
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->lock);
    if (s->started) {
        pthread_join(s->th, NULL);
        s->started = 0;
    }
}

void stress_destroy(stress_t *s)
{
    if (s == NULL)
        return;
    pthread_cond_destroy(&s->cond);
    pthread_mutex_destroy(&s->lock);
    free(s);
}
