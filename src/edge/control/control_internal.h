/* P2-internal interfaces between edge_main.c and control.c (not public contract). */
#ifndef IRR_CONTROL_INTERNAL_H
#define IRR_CONTROL_INTERNAL_H

#include "irrigation/control.h"
#include "irrigation/metrics.h"

/* Attach the process event log before control_start(). */
void control_attach_log(control_ctx_t *c, evlog_t *log);

/* 0 while healthy; otherwise the first positive errno a control thread hit
 * (e.g. priority readback mismatch). A non-zero value fails the run. */
int control_health(control_ctx_t *c);

typedef struct {
    uint64_t watchdog_jobs, watchdog_misses, watchdog_skipped, watchdog_coalesced;
    uint64_t actuator_jobs, actuator_misses;
    uint64_t notify_sent, notify_failed, notify_timeouts, notify_dropped;
    uint64_t reports_paused;
} control_stats_t;

void control_get_stats(control_ctx_t *c, control_stats_t *out);

#endif
