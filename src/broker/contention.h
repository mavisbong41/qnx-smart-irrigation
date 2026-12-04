/* P3-private implementation of contract-v1 contention coordination. */
#ifndef P3_BROKER_CONTENTION_H
#define P3_BROKER_CONTENTION_H
#include "irrigation/config.h"
#include "irrigation/metrics.h"
#include "../common/ipc_protocol.h"
#include <sys/neutrino.h>
typedef struct broker_contention broker_contention_t;
int broker_contention_create(broker_contention_t **out, const run_config_t *cfg, evlog_t *log);
void broker_contention_destroy(broker_contention_t *c);
int broker_contention_arm(broker_contention_t *c, const uint8_t *payload);
/* Called only after the successful ARM acknowledgement. */
void broker_contention_commit_arm(broker_contention_t *c);
void broker_contention_abort_arm(broker_contention_t *c);
void broker_contention_status(broker_contention_t *c, uint8_t *payload);
/* -1 means an UNBLOCK request is pending: abandon this dispatch and receive its
 * kernel pulse; do not commit state or attempt another reply. */
int broker_contention_access(broker_contention_t *c, rcvid_t id, const ipc_frame_t *f);
#endif
