#ifndef P3_TELEMETRY_JSON_H
#define P3_TELEMETRY_JSON_H
#include "irrigation/config.h"
#define TELEMETRY_JSON_CAP 1400u
/* Snapshot is the verified 72-byte shared-contract response, never a C struct. */
int telemetry_json(char *out, size_t cap, size_t *written, const run_config_t *cfg,
    uint64_t packet_seq, uint64_t now, const uint8_t *snapshot, size_t snapshot_len,
    int snapshot_rc, uint64_t timeouts, uint64_t local_misses, uint64_t udp_errors,
    const char *event, const char *source);
#endif
