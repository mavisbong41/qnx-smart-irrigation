/*
 * Shared interface contract v1 (docs/spec/01_SHARED_CONTRACT.md).
 *
 * Changes to this header require review by all three owners (P1, P2, P3)
 * and a contract version bump. Values marked "bootstrap proposal" are not
 * fixed by the spec text and must be confirmed at the joint G0 review.
 */
#ifndef IRRIGATION_CONTRACT_H
#define IRRIGATION_CONTRACT_H

#include <stdint.h>
#include <stddef.h>

#define IRR_CONTRACT_VERSION 1u

/* ---- Names ------------------------------------------------------------ */
#define IRR_BROKER_NAME       "scse3143.irrigation.v1"
/* Bootstrap proposal: named test channel owned by the M4 harness (test modes only). */
#define IRR_TEST_CHANNEL_NAME "scse3143.irrigation.test.v1"

/* ---- Run modes (master spec section 4, integration matrix) -------------- */
typedef enum {
    RUN_MODE_NORMAL = 0,
    RUN_MODE_BASELINE = 1,
    RUN_MODE_PI_ONLY = 2,
    RUN_MODE_IPC_ONLY = 3,
    RUN_MODE_RESOLUTION = 4
} run_mode_t;

/* ---- Sensor snapshot ---------------------------------------------------- */
#define SENSOR_Q_VALID    0x0001u
#define SENSOR_Q_FILTERED 0x0002u
#define SENSOR_Q_OUTLIER  0x0004u
#define SENSOR_Q_STALE    0x0008u
#define SENSOR_Q_FAULT    0x0010u

/* Times: unsigned ns, one QNX CLOCK_MONOTONIC boot domain.
 * moisture/humidity: basis points 0..10000; temperature: signed centi-degC. */
typedef struct {
    uint64_t seq, sampled_ns, published_ns, last_valid_moisture_ns;
    uint16_t moisture_bp, humidity_bp;
    int16_t temp_centi;
    uint16_t quality_flags; /* VALID=1, FILTERED=2, OUTLIER=4, STALE=8, FAULT=16 */
} sensor_snapshot_t;

/* ---- Pump ---------------------------------------------------------------- */
typedef enum { PUMP_OFF = 0, PUMP_ON = 1, PUMP_FAULT_LATCHED = 2 } pump_state_t;
typedef enum {
    REASON_BOOT = 0, REASON_DRY = 1, REASON_WET = 2,
    REASON_STALE = 3, REASON_IPC_FAIL = 4, REASON_RECOVERED = 5,
    REASON_SHUTDOWN = 6
} pump_reason_t;

/* pump_snapshot_t.flags */
#define PUMP_F_LATCHED      0x0001u /* stale latch active (output OFF) */
#define PUMP_F_STOP_PENDING 0x0002u /* baseline/pi_only: OFF reserved, awaiting broker ack */
#define PUMP_F_EVER_VALID   0x0004u /* at least one valid moisture sample accepted */

typedef struct {
    uint64_t seq, changed_ns, last_valid_moisture_ns;
    uint16_t moisture_bp, state, reason, flags;
} pump_snapshot_t;

/* ---- Opaque contexts (main owns lifecycle) ------------------------------- */
typedef struct sensor_ctx sensor_ctx_t;
typedef struct control_ctx control_ctx_t;
typedef struct ipc_client ipc_client_t;
typedef struct run_config run_config_t;

/* ---- Wire protocol (little-endian, no struct padding on the wire) -------- */
#define IRR_WIRE_VERSION     1u
#define IRR_WIRE_HEADER_LEN  40u
#define IRR_WIRE_MAX_PAYLOAD 256u
#define IRR_WIRE_TAG_LEN     32u /* HMAC-SHA256 */
#define IRR_WIRE_MAX_FRAME   (IRR_WIRE_HEADER_LEN + IRR_WIRE_MAX_PAYLOAD + IRR_WIRE_TAG_LEN) /* 328 */

/* Header field offsets */
#define IRR_OFF_TYPE        0u
#define IRR_OFF_VERSION     2u
#define IRR_OFF_PAYLOAD_LEN 4u
#define IRR_OFF_RUN_NONCE   8u
#define IRR_OFF_SEQ         16u
#define IRR_OFF_TIMESTAMP   24u
#define IRR_OFF_ROLE        32u
#define IRR_OFF_FLAGS       34u
#define IRR_OFF_STATUS      36u
#define IRR_OFF_PAYLOAD     40u

/* Roles */
#define IRR_ROLE_EDGE         1u
#define IRR_ROLE_TELEMETRY    2u
#define IRR_ROLE_TEST_HARNESS 3u
#define IRR_ROLE_BROKER       4u

/* Message types (> _IO_MAX) */
#define IRR_MSG_PING                     512u
#define IRR_MSG_SENSOR_REPORT            513u /* 32 B */
#define IRR_MSG_PUMP_REPORT              514u /* 32 B */
#define IRR_MSG_SAFETY_STOP_REQUEST      515u /* 16 B */
#define IRR_MSG_GET_SNAPSHOT             516u /* reply 72 B */
#define IRR_MSG_REGISTER_EVENT           517u /* sizeof(struct sigevent) */
#define IRR_MSG_TEST_ARM_CONTENTION      518u /* 16 B */
#define IRR_MSG_TEST_STATUS              519u /* reply 16 B */
#define IRR_MSG_TEST_START_STRESS        520u
#define IRR_MSG_TEST_TRIGGER_EVENT       521u
#define IRR_MSG_TEST_INJECT_SENSOR_FAULT 522u

#define IRR_PAYLOAD_SENSOR_REPORT_LEN   32u
#define IRR_PAYLOAD_PUMP_REPORT_LEN     32u
#define IRR_PAYLOAD_SAFETY_STOP_LEN     16u
#define IRR_PAYLOAD_SNAPSHOT_REPLY_LEN  72u
#define IRR_PAYLOAD_ARM_CONTENTION_LEN  16u
#define IRR_PAYLOAD_TEST_STATUS_LEN     16u

/* Timestamp acceptance window at initial receipt */
#define IRR_REQ_MAX_AGE_NS    2000000000ull /* 2 s old */
#define IRR_REQ_MAX_FUTURE_NS  100000000ull /* 100 ms ahead */

/* ---- Pulse codes: offsets added to _PULSE_CODE_MINAVAIL ------------------- */
#define IRR_PULSE_OFS_ANOMALY            1
#define IRR_PULSE_OFS_SAFETY             2
#define IRR_PULSE_OFS_TIMER              3
#define IRR_PULSE_OFS_TEST               4
#define IRR_PULSE_OFS_LOCK_HELD          5
#define IRR_PULSE_OFS_BROKER_LOCK_ATTEMPT 6
#define IRR_PULSE_OFS_RELEASE_TEST_LOAD  7
#define IRR_PULSE_OFS_FAULT_ACK          8
#ifdef __QNX__
#include <sys/neutrino.h>
#define IRR_PULSE_CODE(ofs) ((int)(_PULSE_CODE_MINAVAIL + (ofs)))
#endif

/* ---- Nominal priorities (higher number = higher priority), master spec 5 -- */
#define IRR_PRIO_HARNESS_GATE  42 /* test-only gate listener, bounded work */
#define IRR_PRIO_WATCHDOG      40
#define IRR_PRIO_ACTUATOR      38
#define IRR_PRIO_SAFETY_NOTIFY 32
#define IRR_PRIO_ANOMALY_RX    31 /* bootstrap proposal: anomaly pulse listener */
#define IRR_PRIO_SENSOR        30
#define IRR_PRIO_FILTER        29
#define IRR_PRIO_BROKER        26
#define IRR_PRIO_STRESS        20
#define IRR_PRIO_TELEMETRY     12
#define IRR_PRIO_AUDIT         10
#define IRR_PRIO_LOG_WRITER     8
#define IRR_PRIO_MAIN          15 /* bootstrap proposal: process main/orchestration */

#endif /* IRRIGATION_CONTRACT_H */
