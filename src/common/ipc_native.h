/* P3-only QNX helper; shared ipc.h API and wire contract stay unchanged. */
#ifndef IRR_IPC_NATIVE_H
#define IRR_IPC_NATIVE_H
#include "irrigation/ipc.h"
#ifdef __QNX__
#include <sys/neutrino.h>
#define IPC_TIMEOUT_PEER_PREFIX "scse3143.irrigation.t15."
/* Private test seam: same connection/client implementation, TEST role only,
 * test modes only, and a separate named native fixture (never the live broker). */
int ipc_open_timeout_peer(ipc_client_t **out, const run_config_t *cfg, const char *name);
/* Complete only a current UNBLOCK-requested message. MsgError(-1) preserves the
 * kernel's ETIMEDOUT vs EINTR reason. Stale/duplicate pulses return nonzero. */
int ipc_cancel_unblock(const struct _pulse *pulse);
/* TELEMETRY only. Supply a zero-initialized SIGEV_PULSE event. Keep its receive
 * channel/connection alive until ipc_close(). This helper owns unregistering the
 * resulting handle. Call between requests, not concurrently with close/register. */
int ipc_register_event(ipc_client_t *client, const struct sigevent *pulse,
                        uint64_t timeout_ns);
#endif
#endif
