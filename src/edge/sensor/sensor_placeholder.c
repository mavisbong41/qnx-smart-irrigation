/* PLACEHOLDER - NOT IMPLEMENTED. Owner: P1 (feature/p1-sensor).
 * Exists only so the bootstrap links. P1 deletes this file when adding the
 * real sensor module (P1-01..P1-09). Every call fails with ENOSYS. */
#include <errno.h>
#include <stddef.h>
#include "irrigation/sensor.h"

int sensor_create(sensor_ctx_t **out, const run_config_t *cfg, int anomaly_coid)
{
    (void)cfg; (void)anomaly_coid;
    if (out) *out = NULL;
    return ENOSYS;
}
int sensor_start(sensor_ctx_t *s) { (void)s; return ENOSYS; }
int sensor_latest(sensor_ctx_t *s, sensor_snapshot_t *out) { (void)s; (void)out; return ENOSYS; }
int sensor_wait_next(sensor_ctx_t *s, uint64_t after_seq, uint64_t abs_mono_ns,
                     sensor_snapshot_t *out)
{
    (void)s; (void)after_seq; (void)abs_mono_ns; (void)out;
    return ENOSYS;
}
void sensor_stop(sensor_ctx_t *s) { (void)s; }
void sensor_destroy(sensor_ctx_t *s) { (void)s; }
