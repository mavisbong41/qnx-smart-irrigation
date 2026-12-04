/* P3 implementation detail; public API remains irrigation/ipc.h, contract v1. */
#ifndef IRR_IPC_PROTOCOL_H
#define IRR_IPC_PROTOCOL_H

#include "irrigation/config.h"

#define IPC_KEY_LEN 32u

typedef struct {
    uint16_t type, role;
    uint64_t run_nonce, seq, timestamp_ns;
    int32_t status;
    size_t payload_len;
    const uint8_t *payload; /* borrowed from authenticated input frame */
} ipc_frame_t;

typedef struct {
    uint64_t last_seq[IRR_ROLE_BROKER];
    uint8_t sensor[IRR_PAYLOAD_SENSOR_REPORT_LEN];
    uint8_t pump[IRR_PAYLOAD_PUMP_REPORT_LEN];
    int have_sensor, have_pump;
} ipc_store_t;

uint16_t ipc_get16(const uint8_t *p);
uint32_t ipc_get32(const uint8_t *p);
uint64_t ipc_get64(const uint8_t *p);
void ipc_put16(uint8_t *p, uint16_t v);
void ipc_put32(uint8_t *p, uint32_t v);
void ipc_put64(uint8_t *p, uint64_t v);
int ipc_hmac(const uint8_t *key, size_t key_len, const void *data, size_t len,
             uint8_t tag[IRR_WIRE_TAG_LEN]);
int ipc_pack(uint8_t *dst, size_t cap, const ipc_frame_t *f,
             const uint8_t key[IPC_KEY_LEN], size_t *written);
int ipc_unpack(ipc_frame_t *out, const uint8_t *src, size_t len,
               const uint8_t key[IPC_KEY_LEN]);
int ipc_request_shape(const ipc_frame_t *f, run_mode_t mode, size_t event_size);
int ipc_request_fresh(const ipc_frame_t *f, uint64_t nonce, uint64_t now);
int ipc_reply_shape(const ipc_frame_t *f, uint16_t type, uint64_t nonce, uint64_t seq);
/* Called only after authentication, authorization and connection-role binding.
 * Performs replay/semantic checks before committing any state. Event registration
 * is handled by the native broker; test contention is a separate work item. */
int ipc_store_request(ipc_store_t *s, const ipc_frame_t *f, uint64_t now,
                      uint32_t stale_ms, uint8_t *reply, size_t *reply_len);
int ipc_load_key(const run_config_t *cfg, uint16_t role, uint8_t key[IPC_KEY_LEN]);

#endif
