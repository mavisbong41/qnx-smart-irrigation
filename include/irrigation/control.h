/* P2 control module API (contract v1, section 2). Implemented in src/edge/control/. */
#ifndef IRRIGATION_CONTROL_H
#define IRRIGATION_CONTROL_H

#include "irrigation/contract.h"

/* client may be NULL only in modes whose safety path is local
 * (normal, ipc_only, resolution); then notifications are counted as failed. */
int control_create(control_ctx_t **out, const run_config_t *cfg,
                   sensor_ctx_t *s, ipc_client_t *client);
int control_start(control_ctx_t *c);
int control_snapshot(control_ctx_t *c, pump_snapshot_t *out);
void control_stop(control_ctx_t *c);
void control_destroy(control_ctx_t *c);

#endif
