/* P1 sensor module API (contract v1, section 2). Implemented in src/edge/sensor/. */
#ifndef IRRIGATION_SENSOR_H
#define IRRIGATION_SENSOR_H

#include "irrigation/contract.h"

/* All int functions return 0 or a positive errno-style code.
 * ENODATA before first valid snapshot, ETIMEDOUT on wait expiry,
 * ECANCELED on shutdown. */
int sensor_create(sensor_ctx_t **out, const run_config_t *cfg, int anomaly_coid);
int sensor_start(sensor_ctx_t *s);
int sensor_latest(sensor_ctx_t *s, sensor_snapshot_t *out);
/* Wait for a snapshot with seq > after_seq, until absolute CLOCK_MONOTONIC ns. */
int sensor_wait_next(sensor_ctx_t *s, uint64_t after_seq,
                     uint64_t abs_mono_ns, sensor_snapshot_t *out);
void sensor_stop(sensor_ctx_t *s);
void sensor_destroy(sensor_ctx_t *s);

#endif
