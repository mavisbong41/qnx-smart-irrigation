/* P2 virtual pump state machine. See pump_core.h.
 *
 * Rules (contract v1, section 2):
 *  - startup stays OFF until a valid sample;
 *  - moisture <= on_bp -> ON, >= off_bp -> OFF, in between retains state;
 *  - stale (now - last_valid >= stale) latches OFF (PUMP_FAULT_LATCHED);
 *  - the latch clears to OFF only after recovery_needed consecutive, distinct,
 *    fresh valid moisture acquisitions newer than the latch, then the normal
 *    hysteresis is re-evaluated;
 *  - any stale/invalid condition takes precedence over ON; replies from the
 *    broker can never turn the pump ON.
 */
#include <string.h>
#include "pump_core.h"

static void set_state(pump_core_t *p, pump_state_t st, pump_reason_t why, uint64_t now)
{
    p->state = st;
    p->reason = why;
    p->changed_ns = now;
    p->seq++;
}

void pump_core_init(pump_core_t *p, uint16_t on_bp, uint16_t off_bp,
                    uint32_t recovery_needed, uint64_t stale_ns, uint64_t now_ns)
{
    memset(p, 0, sizeof *p);
    p->on_bp = on_bp;
    p->off_bp = off_bp;
    p->recovery_needed = recovery_needed ? recovery_needed : 1;
    p->stale_ns = stale_ns;
    p->state = PUMP_OFF;
    p->reason = REASON_BOOT;
    p->changed_ns = now_ns;
    p->seq = 0;
}

int pump_core_is_stale(uint64_t last_valid_ns, int have_valid, uint64_t stale_ns,
                       uint64_t now_ns)
{
    if (!have_valid || last_valid_ns == 0)
        return 0;
    if (now_ns < last_valid_ns)
        return 0; /* clock domain violation: treated as not stale here, logged by caller */
    return (now_ns - last_valid_ns) >= stale_ns;
}

int pump_core_sample_fresh(const pump_core_t *p, const sensor_snapshot_t *s, uint64_t now_ns)
{
    if (!(s->quality_flags & SENSOR_Q_VALID))
        return 0;
    if (s->quality_flags & (SENSOR_Q_STALE | SENSOR_Q_FAULT))
        return 0;
    if (s->moisture_bp > 10000)
        return 0;
    if (s->last_valid_moisture_ns == 0)
        return 0;
    return !pump_core_is_stale(s->last_valid_moisture_ns, 1, p->stale_ns, now_ns);
}

static unsigned hysteresis(pump_core_t *p, uint64_t now)
{
    if (p->state == PUMP_OFF && p->moisture_bp <= p->on_bp) {
        set_state(p, PUMP_ON, REASON_DRY, now);
        return PC_EV_ON;
    }
    if (p->state == PUMP_ON && p->moisture_bp >= p->off_bp) {
        set_state(p, PUMP_OFF, REASON_WET, now);
        return PC_EV_OFF;
    }
    return 0;
}

unsigned pump_core_on_sample(pump_core_t *p, const sensor_snapshot_t *s, uint64_t now_ns)
{
    unsigned ev = 0;

    if (!pump_core_sample_fresh(p, s, now_ns)) {
        /* invalid or stale input: never ON; breaks a recovery sequence */
        if (p->state == PUMP_FAULT_LATCHED)
            p->recovery_count = 0;
        return 0;
    }
    if (p->stop_pending)
        return 0; /* baseline reservation: input cannot mask the fault experiment */

    if (s->last_valid_moisture_ns >= p->last_valid_moisture_ns) {
        p->last_valid_moisture_ns = s->last_valid_moisture_ns;
        p->moisture_bp = s->moisture_bp;
    }
    p->ever_valid = 1;

    if (p->state == PUMP_FAULT_LATCHED) {
        if (s->last_valid_moisture_ns > p->recovery_last_valid_ns) {
            p->recovery_count++;
            p->recovery_last_valid_ns = s->last_valid_moisture_ns;
        }
        if (p->recovery_count < p->recovery_needed)
            return 0;
        p->recovery_count = 0;
        set_state(p, PUMP_OFF, REASON_RECOVERED, now_ns);
        ev |= PC_EV_RECOVERED;
    }
    ev |= hysteresis(p, now_ns);
    return ev;
}

unsigned pump_core_on_stale(pump_core_t *p, uint64_t now_ns)
{
    unsigned ev;
    if (!p->ever_valid || p->state == PUMP_FAULT_LATCHED)
        return 0;
    ev = (p->state == PUMP_ON) ? (PC_EV_OFF | PC_EV_LATCH) : PC_EV_LATCH;
    set_state(p, PUMP_FAULT_LATCHED, REASON_STALE, now_ns);
    p->stop_pending = 0;
    p->recovery_count = 0;
    p->recovery_last_valid_ns = p->last_valid_moisture_ns;
    return ev;
}

unsigned pump_core_reserve_stop(pump_core_t *p, uint64_t now_ns)
{
    (void)now_ns;
    if (!p->ever_valid || p->state == PUMP_FAULT_LATCHED || p->stop_pending)
        return 0;
    p->stop_pending = 1;
    return PC_EV_STOP_RESERVED;
}

unsigned pump_core_complete_stop(pump_core_t *p, uint64_t now_ns, int ipc_status)
{
    unsigned ev;
    if (!p->stop_pending)
        return 0; /* late or duplicate completion: no effect, never ON */
    p->stop_pending = 0;
    ev = pump_core_on_stale(p, now_ns);
    if (ev && ipc_status != 0)
        p->reason = REASON_IPC_FAIL;
    return ev;
}

unsigned pump_core_shutdown(pump_core_t *p, uint64_t now_ns)
{
    if (p->state != PUMP_ON)
        return 0;
    set_state(p, PUMP_OFF, REASON_SHUTDOWN, now_ns);
    return PC_EV_OFF;
}

int pump_core_output_on(const pump_core_t *p)
{
    return p->state == PUMP_ON;
}

void pump_core_snapshot(const pump_core_t *p, pump_snapshot_t *out)
{
    memset(out, 0, sizeof *out);
    out->seq = p->seq;
    out->changed_ns = p->changed_ns;
    out->last_valid_moisture_ns = p->last_valid_moisture_ns;
    out->moisture_bp = p->moisture_bp;
    out->state = (uint16_t)p->state;
    out->reason = (uint16_t)p->reason;
    out->flags = (uint16_t)((p->state == PUMP_FAULT_LATCHED ? PUMP_F_LATCHED : 0) |
                            (p->stop_pending ? PUMP_F_STOP_PENDING : 0) |
                            (p->ever_valid ? PUMP_F_EVER_VALID : 0));
}
