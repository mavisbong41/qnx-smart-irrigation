/* P3-only QNX helper; shared ipc.h API and wire contract stay unchanged. */
#ifndef IRR_IPC_NATIVE_H
#define IRR_IPC_NATIVE_H
#include "irrigation/ipc.h"
#ifdef __QNX__
#include <sys/neutrino.h>
/* TELEMETRY only. Supply a zero-initialized SIGEV_PULSE event. Keep its receive
 * channel/connection alive until ipc_close(). This helper owns unregistering the
 * resulting handle. Call between requests, not concurrently with close/register. */
int ipc_register_event(ipc_client_t *client, const struct sigevent *pulse,
                        uint64_t timeout_ns);
#endif
#endif
