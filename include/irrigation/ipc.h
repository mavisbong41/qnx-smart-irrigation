/* P3 IPC client API (contract v1, section 3). Implemented in src/common/ by P3. */
#ifndef IRRIGATION_IPC_H
#define IRRIGATION_IPC_H

#include "irrigation/contract.h"

/* 0 or positive errno. One logical serialized sender per role. */
int ipc_open(ipc_client_t **out, uint16_t role, const run_config_t *cfg);
void ipc_close(ipc_client_t *client);
/* timeout_ns == 0 means unbounded; permitted only for SAFETY_STOP_REQUEST in
 * baseline/pi_only. Every other call must be bounded. On success *reply_len
 * holds the verified reply payload length and the return value is the
 * reply status (0 or positive errno from the broker). */
int ipc_request(ipc_client_t *client, uint16_t type,
                const void *payload, size_t len, void *reply,
                size_t cap, size_t *reply_len, uint64_t timeout_ns);

#endif
