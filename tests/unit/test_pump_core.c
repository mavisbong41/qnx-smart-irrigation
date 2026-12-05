/* Host tests for the P2 pump state machine (logic part of T06, T07, T08).
 * These are portable logic checks only; the QNX verdicts for T06-T09 come
 * from the target run (tests/qnx/p2_tests.c and integrated runs). */
#include <string.h>
#include "../../src/edge/control/pump_core.h"
#include "test_util.h"

#define MS(x) ((uint64_t)(x) * 1000000ull)
#define STALE MS(350)

static sensor_snapshot_t snap(uint64_t seq, uint16_t moist, uint64_t last_valid, uint16_t flags)
{
    sensor_snapshot_t s;
    memset(&s, 0, sizeof s);
    s.seq = seq;
    s.sampled_ns = last_valid;
    s.published_ns = last_valid;
    s.last_valid_moisture_ns = last_valid;
    s.moisture_bp = moist;
    s.quality_flags = flags;
    return s;
}

static pump_core_t fresh_core(void)
{
    pump_core_t p;
    pump_core_init(&p, 2000, 8000, 3, STALE, MS(1));
    return p;
}

static void test_boot_and_hysteresis(void)
{
    pump_core_t p = fresh_core();
    sensor_snapshot_t s;

    CHECK_EQ(p.state, PUMP_OFF);
    CHECK_EQ(p.reason, REASON_BOOT);
    CHECK(!pump_core_output_on(&p));

    /* invalid before first valid sample: stays OFF, no latch */
    s = snap(1, 1000, MS(100), 0);
    CHECK_EQ(pump_core_on_sample(&p, &s, MS(101)), 0);
    CHECK_EQ(pump_core_on_stale(&p, MS(2000)), 0);
    CHECK_EQ(p.state, PUMP_OFF);

    /* 2001 bp (just above ON threshold) from OFF: stays OFF */
    s = snap(2, 2001, MS(200), SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, MS(201)), 0);
    CHECK_EQ(p.state, PUMP_OFF);

    /* exactly 2000 bp: ON (boundary inclusive) */
    s = snap(3, 2000, MS(300), SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, MS(301)), PC_EV_ON);
    CHECK_EQ(p.state, PUMP_ON);
    CHECK_EQ(p.reason, REASON_DRY);

    /* middle band retains ON */
    s = snap(4, 5000, MS(400), SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, MS(401)), 0);
    s = snap(5, 7999, MS(500), SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, MS(501)), 0);
    CHECK_EQ(p.state, PUMP_ON);

    /* exactly 8000 bp: OFF (boundary inclusive) */
    s = snap(6, 8000, MS(600), SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, MS(601)), PC_EV_OFF);
    CHECK_EQ(p.state, PUMP_OFF);
    CHECK_EQ(p.reason, REASON_WET);

    /* middle band retains OFF */
    s = snap(7, 5000, MS(700), SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, MS(701)), 0);
    CHECK_EQ(p.state, PUMP_OFF);
}

static void test_invalid_never_on(void)
{
    pump_core_t p = fresh_core();
    sensor_snapshot_t s;
    uint16_t bad[] = { SENSOR_Q_VALID | SENSOR_Q_STALE, SENSOR_Q_VALID | SENSOR_Q_FAULT,
                       SENSOR_Q_OUTLIER, 0 };
    size_t i;
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        s = snap(i + 1, 500, MS(100), bad[i]);
        CHECK_EQ(pump_core_on_sample(&p, &s, MS(101)), 0);
        CHECK_EQ(p.state, PUMP_OFF);
    }
    /* out-of-range moisture */
    s = snap(10, 10001, MS(100), SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, MS(101)), 0);
    /* valid flag but last_valid already stale by time: no ON */
    s = snap(11, 500, MS(100), SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, MS(100) + STALE), 0);
    CHECK_EQ(p.state, PUMP_OFF);
    /* one ns before stale threshold is still fresh */
    s = snap(12, 500, MS(100), SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, MS(100) + STALE - 1), PC_EV_ON);
}

static void test_stale_rule(void)
{
    CHECK_EQ(pump_core_is_stale(MS(1000), 1, STALE, MS(1349)), 0);
    CHECK_EQ(pump_core_is_stale(MS(1000), 1, STALE, MS(1350)), 1); /* >= 350 ms */
    CHECK_EQ(pump_core_is_stale(MS(1000), 0, STALE, MS(9000)), 0); /* no valid yet */
    CHECK_EQ(pump_core_is_stale(MS(1000), 1, STALE, MS(999)), 0);  /* clock anomaly */
}

static pump_core_t pump_on_at(uint64_t t)
{
    pump_core_t p = fresh_core();
    sensor_snapshot_t s = snap(1, 1500, t, SENSOR_Q_VALID);
    pump_core_on_sample(&p, &s, t + 1);
    return p;
}

static void test_local_latch_and_recovery(void)
{
    pump_core_t p = pump_on_at(MS(1000));
    sensor_snapshot_t s;
    uint64_t t;

    CHECK_EQ(p.state, PUMP_ON);
    CHECK_EQ(pump_core_on_stale(&p, MS(1350)), PC_EV_OFF | PC_EV_LATCH);
    CHECK_EQ(p.state, PUMP_FAULT_LATCHED);
    CHECK_EQ(p.reason, REASON_STALE);
    CHECK(!pump_core_output_on(&p));
    /* second detection is a no-op */
    CHECK_EQ(pump_core_on_stale(&p, MS(1370)), 0);

    /* dry fresh samples: first two do not recover or turn ON */
    t = MS(2000);
    s = snap(10, 1500, t, SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, t + 1), 0);
    /* duplicate of the same acquisition does not count */
    s = snap(11, 1500, t, SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, t + 2), 0);
    CHECK_EQ(p.recovery_count, 1);
    /* invalid sample breaks the consecutive sequence */
    s = snap(12, 0, t, 0);
    CHECK_EQ(pump_core_on_sample(&p, &s, t + 3), 0);
    CHECK_EQ(p.recovery_count, 0);
    CHECK_EQ(p.state, PUMP_FAULT_LATCHED);

    s = snap(13, 1500, MS(2100), SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, MS(2101)), 0);
    s = snap(14, 1500, MS(2200), SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, MS(2201)), 0);
    CHECK_EQ(p.state, PUMP_FAULT_LATCHED);
    /* third distinct fresh sample: clear to OFF, then re-evaluate -> ON (dry) */
    s = snap(15, 1500, MS(2300), SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, MS(2301)), PC_EV_RECOVERED | PC_EV_ON);
    CHECK_EQ(p.state, PUMP_ON);
}

static void test_recovery_middle_band_stays_off(void)
{
    pump_core_t p = pump_on_at(MS(1000));
    sensor_snapshot_t s;
    int i;
    pump_core_on_stale(&p, MS(1400));
    for (i = 0; i < 3; i++) {
        s = snap(20 + i, 5000, MS(2000) + MS(100) * i, SENSOR_Q_VALID);
        pump_core_on_sample(&p, &s, MS(2001) + MS(100) * i);
    }
    CHECK_EQ(p.state, PUMP_OFF);
    CHECK_EQ(p.reason, REASON_RECOVERED);
}

static void test_latched_from_off(void)
{
    pump_core_t p = fresh_core();
    sensor_snapshot_t s = snap(1, 5000, MS(100), SENSOR_Q_VALID);
    pump_core_on_sample(&p, &s, MS(101));
    CHECK_EQ(p.state, PUMP_OFF);
    CHECK_EQ(pump_core_on_stale(&p, MS(450)), PC_EV_LATCH); /* no OFF edge, still latches */
    CHECK_EQ(p.state, PUMP_FAULT_LATCHED);
}

static void test_baseline_reservation(void)
{
    pump_core_t p = pump_on_at(MS(1000));
    sensor_snapshot_t s;

    CHECK_EQ(pump_core_reserve_stop(&p, MS(1360)), PC_EV_STOP_RESERVED);
    CHECK_EQ(pump_core_reserve_stop(&p, MS(1380)), 0);
    /* still physically ON while waiting for the broker (the baseline flaw) */
    CHECK_EQ(p.state, PUMP_ON);
    /* fresh wet data cannot mask the experiment while reserved */
    s = snap(5, 9000, MS(1390), SENSOR_Q_VALID);
    CHECK_EQ(pump_core_on_sample(&p, &s, MS(1391)), 0);
    CHECK_EQ(p.state, PUMP_ON);

    CHECK_EQ(pump_core_complete_stop(&p, MS(1600), 0), PC_EV_OFF | PC_EV_LATCH);
    CHECK_EQ(p.state, PUMP_FAULT_LATCHED);
    CHECK_EQ(p.reason, REASON_STALE);
    /* late duplicate reply: no effect, never ON */
    CHECK_EQ(pump_core_complete_stop(&p, MS(1700), 0), 0);
    CHECK_EQ(p.state, PUMP_FAULT_LATCHED);
}

static void test_baseline_ipc_failure(void)
{
    pump_core_t p = pump_on_at(MS(1000));
    pump_core_reserve_stop(&p, MS(1360));
    CHECK_EQ(pump_core_complete_stop(&p, MS(1500), 110), PC_EV_OFF | PC_EV_LATCH);
    CHECK_EQ(p.reason, REASON_IPC_FAIL);
    CHECK(!pump_core_output_on(&p));
}

static void test_shutdown_and_snapshot(void)
{
    pump_core_t p = pump_on_at(MS(1000));
    pump_snapshot_t ps;
    uint64_t seq_before = p.seq;
    CHECK_EQ(pump_core_shutdown(&p, MS(1100)), PC_EV_OFF);
    CHECK_EQ(p.reason, REASON_SHUTDOWN);
    CHECK_EQ(p.seq, seq_before + 1);
    CHECK_EQ(pump_core_shutdown(&p, MS(1200)), 0);
    pump_core_snapshot(&p, &ps);
    CHECK_EQ(ps.state, PUMP_OFF);
    CHECK_EQ(ps.flags & PUMP_F_EVER_VALID, PUMP_F_EVER_VALID);
    CHECK_EQ(ps.last_valid_moisture_ns, MS(1000));
}

int main(void)
{
    test_boot_and_hysteresis();
    test_invalid_never_on();
    test_stale_rule();
    test_local_latch_and_recovery();
    test_recovery_middle_band_stays_off();
    test_latched_from_off();
    test_baseline_reservation();
    test_baseline_ipc_failure();
    test_shutdown_and_snapshot();
    TEST_MAIN_END("test_pump_core");
}
