/* PLACEHOLDER - NOT IMPLEMENTED. Owner: P3 (feature/p3-ipc-security).
 * Exists only so the bootstrap links. P3 deletes this file when adding the
 * real codec/HMAC/client (P3-01..P3-08). Every call fails with ENOSYS. */
#include <errno.h>
#include <stddef.h>
#include "irrigation/ipc.h"

int ipc_open(ipc_client_t **out, uint16_t role, const run_config_t *cfg)
{
    (void)role; (void)cfg;
    if (out) *out = NULL;
    return ENOSYS;
}
void ipc_close(ipc_client_t *client) { (void)client; }
int ipc_request(ipc_client_t *client, uint16_t type, const void *payload, size_t len,
                void *reply, size_t cap, size_t *reply_len, uint64_t timeout_ns)
{
    (void)client; (void)type; (void)payload; (void)len; (void)reply; (void)cap;
    (void)timeout_ns;
    if (reply_len) *reply_len = 0;
    return ENOSYS;
}
