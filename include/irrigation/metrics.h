/* Shared event and job logging (contract v1, section 5). src/common/evlog.c
 *
 * events-<proc>.csv: run_id,mode,mono_ns,pid,tid,task,event,job_id,sample_seq,detail
 * jobs-<proc>.csv:   run_id,mode,task,job_id,release_ns,start_ns,finish_ns,cpu_ns,
 *                    deadline_ns,blocking_ns,outcome
 *
 * Producers append into a preallocated bounded queue (short PI lock, no I/O);
 * a low-priority writer thread does the file I/O. Ordinary events are dropped
 * (and counted, LOG_DROP emitted) when the queue is nearly full; critical
 * (safety) events use a reserved region and are only dropped when it is also
 * exhausted, which is reported as a critical drop.
 */
#ifndef IRRIGATION_METRICS_H
#define IRRIGATION_METRICS_H

#include <stdint.h>
#include "irrigation/config.h"

#define EVLOG_TASK_MAX   24
#define EVLOG_EVENT_MAX  24
#define EVLOG_DETAIL_MAX 120
#define EVLOG_NO_SEQ     (-1)

typedef struct evlog evlog_t;

typedef struct {
    char task[EVLOG_TASK_MAX];
    uint64_t job_id;
    uint64_t release_ns, start_ns, finish_ns;
    uint64_t cpu_ns, deadline_ns, blocking_ns;
    const char *outcome; /* "OK", "MISS", "ABORTED" (static string) */
} job_record_t;

/* proc_tag: "edge", "broker", "telemetry", "qnx_tests" */
int evlog_open(evlog_t **out, const run_config_t *cfg, const char *proc_tag,
               uint32_t capacity, uint32_t critical_reserve);
int evlog_start_writer(evlog_t *l, int prio);
void evlog_event(evlog_t *l, const char *task, const char *event,
                 uint64_t job_id, int64_t sample_seq, const char *detail);
/* Same as evlog_event but uses the reserved critical region when full. */
void evlog_critical(evlog_t *l, const char *task, const char *event,
                    uint64_t job_id, int64_t sample_seq, const char *detail);
/* Event with explicit timestamp (e.g. time captured before a lock). */
void evlog_event_at(evlog_t *l, uint64_t mono_ns, int critical, const char *task,
                    const char *event, uint64_t job_id, int64_t sample_seq,
                    const char *detail);
void evlog_job(evlog_t *l, const job_record_t *j);
uint64_t evlog_dropped(evlog_t *l, uint64_t *critical_dropped);
/* Stops writer, flushes everything, closes files. */
void evlog_close(evlog_t *l);

/* CSV-escape src into dst (always NUL-terminated). Exposed for tests. */
void evlog_csv_escape(char *dst, size_t cap, const char *src);

#endif
