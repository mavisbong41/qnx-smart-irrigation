/* Shared run configuration (contract v1, section 4). Implemented in src/common/config.c. */
#ifndef IRRIGATION_CONFIG_H
#define IRRIGATION_CONFIG_H

#include "irrigation/contract.h"

#define IRR_RUN_ID_MAX   96
#define IRR_PATH_MAX    256
#define IRR_HOST_MAX     64

struct run_config {
    /* from config file (all keys required, unknown/duplicate keys fail) */
    uint32_t schema_version;
    uint32_t sensor_period_ms;
    uint32_t actuator_period_ms;
    uint32_t watchdog_period_ms;
    uint32_t stale_ms;
    uint32_t shutdown_deadline_ms;
    uint32_t ipc_timeout_ms;
    uint32_t moisture_on_bp;
    uint32_t moisture_off_bp;
    uint32_t recovery_samples;
    uint32_t ring_capacity;
    uint32_t telemetry_period_ms;
    uint64_t seed;
    uint32_t fault_after_ms;
    uint32_t lock_cpu_us;
    uint32_t stress_cpu_us;
    uint32_t run_duration_ms;
    char host_addr[IRR_HOST_MAX];
    uint32_t host_port;
    char role_key_dir[IRR_PATH_MAX];

    /* from command line */
    run_mode_t mode;
    char run_id[IRR_RUN_ID_MAX]; /* "<u64 nonce>-<name>" */
    uint64_t run_nonce;          /* numeric prefix of run_id */
    char config_path[IRR_PATH_MAX];
    char evidence_dir[IRR_PATH_MAX]; /* --evidence-dir, default "evidence/<run_id>" */
};

/* Declared intervention toggles per mode (integration spec table). */
typedef struct {
    int broker_mutex_inherit;   /* test mutex protocol: 1 INHERIT, 0 NONE */
    int local_off_first;        /* watchdog switches OFF locally before any IPC */
    int safety_ipc_unbounded;   /* SAFETY_STOP_REQUEST waits with timeout 0 */
    int test_channels_enabled;  /* harness/test pulses enabled */
} mode_policy_t;

/* Load strict key=value file. Returns 0 or positive errno; on error writes a
 * message into err (may be NULL). */
int config_load(run_config_t *cfg, const char *path, char *err, size_t errlen);
/* Parse from an in-memory buffer (used by load and by host tests). */
int config_parse_buffer(run_config_t *cfg, const char *text, char *err, size_t errlen);
/* Parse --config PATH --run-id ID --mode MODE [--evidence-dir DIR], then load config. */
int config_from_args(run_config_t *cfg, int argc, char **argv, char *err, size_t errlen);

int run_mode_parse(const char *s, run_mode_t *out);
const char *run_mode_name(run_mode_t m);
void run_mode_policy(run_mode_t m, mode_policy_t *out);

#endif
