/* Bounded event/job logger with a low-priority writer thread (shared).
 * See include/irrigation/metrics.h for the contract. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <pthread.h>
#include "irrigation/metrics.h"
#include "irrigation/rt.h"

enum rec_kind { REC_EVENT = 0, REC_JOB = 1 };

struct rec {
    enum rec_kind kind;
    uint64_t ns;
    uint64_t tid;
    uint64_t job_id;
    int64_t sample_seq;
    char task[EVLOG_TASK_MAX];
    char event[EVLOG_EVENT_MAX];
    char detail[EVLOG_DETAIL_MAX];
    job_record_t job;
};

struct evlog {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    struct rec *q;
    uint32_t cap, reserve, head, count;
    uint64_t dropped, crit_dropped, reported_dropped, reported_crit;
    int stop, writer_started, writer_prio;
    pthread_t writer;
    FILE *ev, *jobs;
    uint32_t pid;
    char run_id[IRR_RUN_ID_MAX];
    char mode[16];
};

void evlog_csv_escape(char *dst, size_t cap, const char *src)
{
    size_t o = 0;
    int quote = 0;
    const char *p;
    if (cap == 0)
        return;
    if (src == NULL)
        src = "";
    for (p = src; *p; p++)
        if (*p == ',' || *p == '"' || *p == '\n' || *p == '\r')
            quote = 1;
    if (quote && o + 1 < cap)
        dst[o++] = '"';
    for (p = src; *p && o + 2 < cap; p++) {
        if (*p == '"') {
            if (o + 3 >= cap)
                break;
            dst[o++] = '"';
        }
        dst[o++] = (*p == '\n' || *p == '\r') ? ' ' : *p;
    }
    if (quote && o + 1 < cap)
        dst[o++] = '"';
    dst[o] = '\0';
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    size_t n = src ? strlen(src) : 0;
    if (n >= cap)
        n = cap - 1;
    if (n)
        memcpy(dst, src, n);
    dst[n] = '\0';
}

static int mkdir_p(const char *path)
{
    char tmp[IRR_PATH_MAX];
    size_t i, n = strlen(path);
    if (n == 0 || n >= sizeof tmp)
        return ENAMETOOLONG;
    memcpy(tmp, path, n + 1);
    for (i = 1; i <= n; i++) {
        if (tmp[i] == '/' || tmp[i] == '\0') {
            char c = tmp[i];
            tmp[i] = '\0';
#ifdef _WIN32
            if (mkdir(tmp) != 0 && errno != EEXIST)
#else
            if (mkdir(tmp, 0750) != 0 && errno != EEXIST)
#endif
                return errno;
            tmp[i] = c;
        }
    }
    return 0;
}

int evlog_open(evlog_t **out, const run_config_t *cfg, const char *proc_tag,
               uint32_t capacity, uint32_t critical_reserve)
{
    evlog_t *l;
    char path[IRR_PATH_MAX + 64];
    int rc;

    *out = NULL;
    if (capacity < 8 || critical_reserve >= capacity)
        return EINVAL;
    l = calloc(1, sizeof *l);
    if (l == NULL)
        return ENOMEM;
    l->q = calloc(capacity, sizeof *l->q); /* preallocated, no allocation on hot path */
    if (l->q == NULL) {
        free(l);
        return ENOMEM;
    }
    l->cap = capacity;
    l->reserve = critical_reserve;
    l->pid = (uint32_t)getpid();
    copy_str(l->run_id, sizeof l->run_id, cfg->run_id);
    copy_str(l->mode, sizeof l->mode, run_mode_name(cfg->mode));
    rc = rt_mutex_init(&l->lock, RT_MUTEX_INHERIT);
    if (rc == 0)
        rc = rt_cond_init(&l->cond);
    if (rc == 0)
        rc = mkdir_p(cfg->evidence_dir);
    if (rc == 0) {
        snprintf(path, sizeof path, "%s/events-%s.csv", cfg->evidence_dir, proc_tag);
        l->ev = fopen(path, "w");
        snprintf(path, sizeof path, "%s/jobs-%s.csv", cfg->evidence_dir, proc_tag);
        l->jobs = fopen(path, "w");
        if (l->ev == NULL || l->jobs == NULL)
            rc = errno ? errno : EIO;
    }
    if (rc != 0) {
        if (l->ev) fclose(l->ev);
        if (l->jobs) fclose(l->jobs);
        free(l->q);
        free(l);
        return rc;
    }
    fputs("run_id,mode,mono_ns,pid,tid,task,event,job_id,sample_seq,detail\n", l->ev);
    fputs("run_id,mode,task,job_id,release_ns,start_ns,finish_ns,cpu_ns,deadline_ns,blocking_ns,outcome\n",
          l->jobs);
    *out = l;
    return 0;
}

static struct rec *reserve_slot(evlog_t *l, int critical)
{
    uint32_t limit = critical ? l->cap : l->cap - l->reserve;
    if (l->count >= limit) {
        if (critical)
            l->crit_dropped++;
        else
            l->dropped++;
        return NULL;
    }
    {
        struct rec *r = &l->q[(l->head + l->count) % l->cap];
        l->count++;
        return r;
    }
}

void evlog_event_at(evlog_t *l, uint64_t mono_ns, int critical, const char *task,
                    const char *event, uint64_t job_id, int64_t sample_seq,
                    const char *detail)
{
    struct rec *r;
    if (l == NULL)
        return;
    pthread_mutex_lock(&l->lock);
    r = reserve_slot(l, critical);
    if (r != NULL) {
        r->kind = REC_EVENT;
        r->ns = mono_ns;
        r->tid = (uint64_t)(uintptr_t)pthread_self();
        r->job_id = job_id;
        r->sample_seq = sample_seq;
        copy_str(r->task, sizeof r->task, task);
        copy_str(r->event, sizeof r->event, event);
        copy_str(r->detail, sizeof r->detail, detail);
        pthread_cond_signal(&l->cond);
    }
    pthread_mutex_unlock(&l->lock);
}

void evlog_event(evlog_t *l, const char *task, const char *event,
                 uint64_t job_id, int64_t sample_seq, const char *detail)
{
    evlog_event_at(l, mono_now_ns(), 0, task, event, job_id, sample_seq, detail);
}

void evlog_critical(evlog_t *l, const char *task, const char *event,
                    uint64_t job_id, int64_t sample_seq, const char *detail)
{
    evlog_event_at(l, mono_now_ns(), 1, task, event, job_id, sample_seq, detail);
}

void evlog_job(evlog_t *l, const job_record_t *j)
{
    struct rec *r;
    if (l == NULL)
        return;
    pthread_mutex_lock(&l->lock);
    r = reserve_slot(l, 0);
    if (r != NULL) {
        r->kind = REC_JOB;
        r->job = *j;
        if (r->job.outcome == NULL)
            r->job.outcome = "OK";
        pthread_cond_signal(&l->cond);
    }
    pthread_mutex_unlock(&l->lock);
}

uint64_t evlog_dropped(evlog_t *l, uint64_t *critical_dropped)
{
    uint64_t d;
    pthread_mutex_lock(&l->lock);
    d = l->dropped;
    if (critical_dropped)
        *critical_dropped = l->crit_dropped;
    pthread_mutex_unlock(&l->lock);
    return d;
}

static void write_rec(evlog_t *l, const struct rec *r)
{
    char a[EVLOG_TASK_MAX * 2 + 4], b[EVLOG_EVENT_MAX * 2 + 4], d[EVLOG_DETAIL_MAX * 2 + 4];
    if (r->kind == REC_EVENT) {
        evlog_csv_escape(a, sizeof a, r->task);
        evlog_csv_escape(b, sizeof b, r->event);
        evlog_csv_escape(d, sizeof d, r->detail);
        fprintf(l->ev, "%s,%s,%llu,%lu,%llu,%s,%s,%llu,", l->run_id, l->mode,
                (unsigned long long)r->ns, (unsigned long)l->pid,
                (unsigned long long)r->tid, a, b, (unsigned long long)r->job_id);
        if (r->sample_seq >= 0)
            fprintf(l->ev, "%lld", (long long)r->sample_seq);
        fprintf(l->ev, ",%s\n", d);
    } else {
        const job_record_t *j = &r->job;
        evlog_csv_escape(a, sizeof a, j->task);
        fprintf(l->jobs, "%s,%s,%s,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%s\n",
                l->run_id, l->mode, a, (unsigned long long)j->job_id,
                (unsigned long long)j->release_ns, (unsigned long long)j->start_ns,
                (unsigned long long)j->finish_ns, (unsigned long long)j->cpu_ns,
                (unsigned long long)j->deadline_ns, (unsigned long long)j->blocking_ns,
                j->outcome);
    }
}

#define BATCH 64

/* Move up to BATCH records out under the lock, then write without the lock. */
static int drain_once(evlog_t *l)
{
    struct rec batch[BATCH];
    uint32_t n = 0;
    uint64_t newdrop = 0, newcrit = 0;
    uint32_t i;

    pthread_mutex_lock(&l->lock);
    while (n < BATCH && l->count > 0) {
        batch[n++] = l->q[l->head];
        l->head = (l->head + 1) % l->cap;
        l->count--;
    }
    if (l->dropped != l->reported_dropped || l->crit_dropped != l->reported_crit) {
        newdrop = l->dropped - l->reported_dropped;
        newcrit = l->crit_dropped - l->reported_crit;
        l->reported_dropped = l->dropped;
        l->reported_crit = l->crit_dropped;
    }
    pthread_mutex_unlock(&l->lock);

    for (i = 0; i < n; i++)
        write_rec(l, &batch[i]);
    if (newdrop || newcrit) {
        struct rec r;
        memset(&r, 0, sizeof r);
        r.kind = REC_EVENT;
        r.ns = mono_now_ns();
        r.tid = (uint64_t)(uintptr_t)pthread_self();
        r.sample_seq = EVLOG_NO_SEQ;
        copy_str(r.task, sizeof r.task, "log_writer");
        copy_str(r.event, sizeof r.event, "LOG_DROP");
        snprintf(r.detail, sizeof r.detail, "dropped=%llu critical_dropped=%llu",
                 (unsigned long long)newdrop, (unsigned long long)newcrit);
        write_rec(l, &r);
    }
    return (int)n;
}

static void *writer_main(void *arg)
{
    evlog_t *l = arg;
    int actual = -1;
    if (rt_verify_self(l->writer_prio, &actual) != 0)
        fprintf(stderr, "evlog: writer priority readback %d (expected %d)\n",
                actual, l->writer_prio);
    for (;;) {
        int stop;
        pthread_mutex_lock(&l->lock);
        while (l->count == 0 && !l->stop)
            (void)rt_cond_wait_until(&l->cond, &l->lock, mono_now_ns() + 100 * IRR_NS_PER_MS);
        stop = l->stop;
        pthread_mutex_unlock(&l->lock);
        while (drain_once(l) > 0)
            ;
        fflush(l->ev);
        fflush(l->jobs);
        if (stop)
            break;
    }
    return NULL;
}

int evlog_start_writer(evlog_t *l, int prio)
{
    int rc;
    l->writer_prio = prio;
    rc = rt_thread_create(&l->writer, "log_writer", prio, writer_main, l);
    if (rc == 0)
        l->writer_started = 1;
    return rc;
}

void evlog_close(evlog_t *l)
{
    if (l == NULL)
        return;
    pthread_mutex_lock(&l->lock);
    l->stop = 1;
    pthread_cond_broadcast(&l->cond);
    pthread_mutex_unlock(&l->lock);
    if (l->writer_started)
        pthread_join(l->writer, NULL);
    while (drain_once(l) > 0)
        ;
    (void)drain_once(l); /* final LOG_DROP report if any */
    fclose(l->ev);
    fclose(l->jobs);
    pthread_cond_destroy(&l->cond);
    pthread_mutex_destroy(&l->lock);
    free(l->q);
    free(l);
}
