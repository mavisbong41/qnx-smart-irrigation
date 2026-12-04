/* P2 virtual pump state machine (P2-02, P2-05, P2-07). Portable: no QNX or
 * thread APIs, so the exact same logic is unit-tested on the host and run on
 * the target. All calls must be made under the control lock. */
#ifndef IRR_PUMP_CORE_H
#define IRR_PUMP_CORE_H

#include <stdint.h>
#include "irrigation/contract.h"

/* Event bits returned by transitions (for logging and notification). */
#define PC_EV_ON            0x01u
#define PC_EV_OFF           0x02u /* physical output went from ON to OFF */
#define PC_EV_LATCH         0x04u /* entered PUMP_FAULT_LATCHED */
#define PC_EV_RECOVERED     0x08u /* latch cleared to OFF */
#define PC_EV_STOP_RESERVED 0x10u /* baseline: OFF reserved pending broker ack */

typedef struct {
    /* configuration */
    uint16_t on_bp, off_bp;
    uint32_t recovery_needed;
    uint64_t stale_ns;
    /* state */
    pump_state_t state;
    pump_reason_t reason;
    uint64_t seq, changed_ns;
    uint64_t last_valid_moisture_ns;
    uint16_t moisture_bp;
    int ever_valid;
    int stop_pending;
    uint32_t recovery_count;
    uint64_t recovery_last_valid_ns;
} pump_core_t;

void pump_core_init(pump_core_t *p, uint16_t on_bp, uint16_t off_bp,
                    uint32_t recovery_needed, uint64_t stale_ns, uint64_t now_ns);

/* Stale rule: have a valid sample and now - last_valid >= stale. */
int pump_core_is_stale(uint64_t last_valid_ns, int have_valid, uint64_t stale_ns,
                       uint64_t now_ns);

/* Snapshot carries a genuine, fresh, in-range moisture value. */
int pump_core_sample_fresh(const pump_core_t *p, const sensor_snapshot_t *s, uint64_t now_ns);

/* Actuator: evaluate a new snapshot (hysteresis, recovery counting).
 * Never turns the pump ON while stale, invalid, latched or stop-pending. */
unsigned pump_core_on_sample(pump_core_t *p, const sensor_snapshot_t *s, uint64_t now_ns);

/* Watchdog, local-OFF modes: latch OFF now. No-op before first valid sample
 * or when already latched. */
unsigned pump_core_on_stale(pump_core_t *p, uint64_t now_ns);

/* Watchdog, baseline/pi_only: reserve the OFF transition pending broker ack.
 * While reserved, nothing can turn the pump ON or clear the condition. */
unsigned pump_core_reserve_stop(pump_core_t *p, uint64_t now_ns);

/* Baseline/pi_only: broker call returned (ipc_status 0 = acked). Applies the
 * reserved OFF + latch. A second/late completion has no effect. */
unsigned pump_core_complete_stop(pump_core_t *p, uint64_t now_ns, int ipc_status);

/* Process shutdown: ON -> OFF (REASON_SHUTDOWN). */
unsigned pump_core_shutdown(pump_core_t *p, uint64_t now_ns);

int pump_core_output_on(const pump_core_t *p);
void pump_core_snapshot(const pump_core_t *p, pump_snapshot_t *out);

#endif
