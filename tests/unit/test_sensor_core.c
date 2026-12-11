#include "../../src/edge/sensor/sensor_core.h"
#include "irrigation/rt.h"
#include "test_util.h"

static const run_config_t config = {
    .sensor_period_ms = 100,
    .stale_ms = 350,
    .shutdown_deadline_ms = 100,
    .moisture_on_bp = 2000,
    .moisture_off_bp = 8000,
    .recovery_samples = 3,
    .seed = 3143,
    .fault_after_ms = 2000,
    .run_duration_ms = 6000,
};

static sensor_sample_t at(const run_config_t *cfg, uint64_t ms)
{
    return sensor_simulate(cfg, ms * IRR_NS_PER_MS, (ms + 1) * IRR_NS_PER_MS, ms / 100);
}

static void simulation(void)
{
    bool different_seed = false;
    run_config_t other_seed = config;
    other_seed.seed++;
    for (unsigned ms = 100; ms <= 6000; ms += 100) {
        sensor_sample_t sample = at(&config, ms);
        sensor_sample_t same = at(&config, ms);
        CHECK(sample.has_moisture && sample.moisture_bp >= 0 && sample.moisture_bp <= 10000);
        CHECK(sample.humidity_bp >= 0 && sample.humidity_bp <= 10000);
        CHECK(sample.temp_centi >= 2400 && sample.temp_centi <= 3250);
        CHECK_EQ(sample.moisture_bp, same.moisture_bp);
        CHECK_EQ(sample.humidity_bp, same.humidity_bp);
        CHECK_EQ(sample.temp_centi, same.temp_centi);
        different_seed |= sample.moisture_bp != at(&other_seed, ms).moisture_bp;
    }
    CHECK(different_seed);
    CHECK(at(&config, 100).moisture_bp <= 2000);
    CHECK(at(&config, 2000).moisture_bp > 2000 && at(&config, 2000).moisture_bp < 8000);
    CHECK(at(&config, 3000).moisture_bp >= 8000);

    run_config_t baseline = config, resolution = config;
    baseline.mode = RUN_MODE_BASELINE;
    resolution.mode = RUN_MODE_RESOLUTION;
    for (unsigned ms = 100; ms <= 6000; ms += 100) {
        sensor_sample_t a = at(&baseline, ms), b = at(&resolution, ms);
        CHECK_EQ(a.has_moisture, b.has_moisture);
        CHECK_EQ(a.moisture_bp, b.moisture_bp);
        CHECK_EQ(a.humidity_bp, b.humidity_bp);
        CHECK_EQ(a.temp_centi, b.temp_centi);
    }
    CHECK(at(&baseline, 1900).has_moisture);
    CHECK(!at(&baseline, 2000).has_moisture);
    CHECK(!at(&baseline, 2700).has_moisture);
    CHECK(at(&baseline, 2800).has_moisture);
    CHECK(at(&baseline, 3100).moisture_bp > 10000);
    CHECK(at(&baseline, 3200).moisture_bp <= 2000);
}

static void dropout_on_scheduled_ticks(void)
{
    const run_mode_t modes[] = {
        RUN_MODE_BASELINE, RUN_MODE_PI_ONLY, RUN_MODE_IPC_ONLY, RUN_MODE_RESOLUTION,
    };
    run_config_t cfg = config;
    cfg.fault_after_ms = 2025;
    for (unsigned i = 0; i < sizeof modes / sizeof modes[0]; i++) {
        cfg.mode = modes[i];
        CHECK(at(&cfg, 2000).has_moisture);
        CHECK(!at(&cfg, 2100).has_moisture);
        CHECK(!at(&cfg, 2800).has_moisture);
        CHECK(at(&cfg, 2900).has_moisture);
        CHECK(at(&cfg, 3100).moisture_bp <= 2000);
        CHECK(at(&cfg, 3200).moisture_bp > 10000);
        CHECK(at(&cfg, 3300).moisture_bp <= 2000);
    }

    cfg.fault_after_ms = 0;
    CHECK(!at(&cfg, 100).has_moisture);
    CHECK(!at(&cfg, 800).has_moisture);
    CHECK(at(&cfg, 900).has_moisture);
}

static void filtering(void)
{
    sensor_filter_t filter = {0};
    sensor_sample_t sample = { .has_moisture = true, .humidity_bp = 5000, .temp_centi = 3000 };
    const uint64_t stale = 350 * IRR_NS_PER_MS;
    const int32_t moisture[] = {1350, 1900, 1500};

    for (unsigned i = 0; i < 3; i++) {
        sample.seq++;
        sample.sampled_ns += 100 * IRR_NS_PER_MS;
        sample.moisture_bp = moisture[i];
        CHECK_EQ(sensor_filter_sample(&filter, &sample, sample.sampled_ns + 10, stale), SENSOR_ACCEPTED);
    }

    CHECK(filter.high_evaporation);
    CHECK_EQ(filter.latest.moisture_bp, 1500);
    CHECK_EQ(filter.latest.quality_flags, SENSOR_Q_VALID | SENSOR_Q_FILTERED);
    uint64_t previous = sample.sampled_ns;
    CHECK_EQ(filter.latest.last_valid_moisture_ns, previous);

    sample.sampled_ns += 100 * IRR_NS_PER_MS;
    CHECK_EQ(sensor_filter_sample(&filter, &sample, sample.sampled_ns, stale), SENSOR_IGNORED);
    sample.seq++;
    CHECK_EQ(sensor_filter_sample(&filter, &sample, sample.sampled_ns - 1, stale), SENSOR_IGNORED);
    sample.moisture_bp = -1;
    sample.humidity_bp = 5001;
    CHECK_EQ(sensor_filter_sample(&filter, &sample, sample.sampled_ns, stale), SENSOR_OUT_OF_RANGE);
    CHECK(!filter.high_evaporation);
    CHECK_EQ(filter.latest.last_valid_moisture_ns, previous);
    CHECK_EQ(filter.latest.moisture_bp, 1500);
    CHECK_EQ(filter.latest.quality_flags, SENSOR_Q_OUTLIER);

    sample.seq++;
    sample.sampled_ns += 100 * IRR_NS_PER_MS;
    sample.has_moisture = false;
    CHECK_EQ(sensor_filter_sample(&filter, &sample, sample.sampled_ns, stale), SENSOR_DROPOUT);
    CHECK_EQ(filter.latest.last_valid_moisture_ns, previous);
    CHECK_EQ(filter.latest.humidity_bp, 5001);
    CHECK_EQ(filter.latest.quality_flags, SENSOR_Q_FAULT);
    sensor_snapshot_t view = filter.latest;
    sensor_snapshot_age(&view, previous + stale, stale);
    CHECK_EQ(view.quality_flags, SENSOR_Q_FAULT | SENSOR_Q_STALE);
    CHECK_EQ(view.last_valid_moisture_ns, previous);

    sample.seq++;
    sample.sampled_ns += 100 * IRR_NS_PER_MS;
    sample.moisture_bp = 0;
    sample.has_moisture = true;
    CHECK_EQ(sensor_filter_sample(&filter, &sample, sample.sampled_ns + stale, stale), SENSOR_EXPIRED);
    CHECK_EQ(filter.latest.last_valid_moisture_ns, previous);

    sample.seq++;
    sample.sampled_ns += 100 * IRR_NS_PER_MS;
    sample.moisture_bp = 10000;
    CHECK_EQ(sensor_filter_sample(&filter, &sample, sample.sampled_ns, stale), SENSOR_ACCEPTED);
    CHECK_EQ(filter.latest.last_valid_moisture_ns, sample.sampled_ns);
    CHECK_EQ(filter.latest.moisture_bp, 10000);
    CHECK_EQ(filter.latest.quality_flags, SENSOR_Q_VALID);

    sample.seq++;
    sample.sampled_ns += 100 * IRR_NS_PER_MS;
    sample.moisture_bp = 0;
    CHECK_EQ(sensor_filter_sample(&filter, &sample, sample.sampled_ns, stale), SENSOR_ACCEPTED);
    CHECK_EQ(filter.latest.moisture_bp, 0);
}

static void filter_after_stale_gap(void)
{
    const uint64_t stale_ns = 350 * IRR_NS_PER_MS;
    sensor_filter_t filter = {0};
    sensor_sample_t sample = { .has_moisture = true, .humidity_bp = 5000, .temp_centi = 2500 };

    for (unsigned i = 1; i <= 3; i++) {
        sample.seq = i;
        sample.sampled_ns = i * 100 * IRR_NS_PER_MS;
        sample.moisture_bp = i * 1000;
        CHECK_EQ(sensor_filter_sample(&filter, &sample, sample.sampled_ns, stale_ns), SENSOR_ACCEPTED);
    }
    const uint64_t last_valid_ns = sample.sampled_ns;
    const uint64_t stale_at_ns = last_valid_ns + stale_ns;
    sensor_snapshot_t view = filter.latest;
    sensor_snapshot_age(&view, stale_at_ns - 1, stale_ns);
    CHECK_EQ(view.quality_flags, SENSOR_Q_VALID | SENSOR_Q_FILTERED);
    sensor_snapshot_age(&view, stale_at_ns, stale_ns);
    CHECK((view.quality_flags & SENSOR_Q_STALE) != 0);
    CHECK((view.quality_flags & SENSOR_Q_VALID) == 0);
    CHECK_EQ(view.last_valid_moisture_ns, last_valid_ns);

    sensor_filter_t before_boundary = filter;
    sample.seq++;
    sample.moisture_bp = 9000;
    sample.sampled_ns = stale_at_ns - 1;
    CHECK_EQ(sensor_filter_sample(&before_boundary, &sample, sample.sampled_ns, stale_ns), SENSOR_ACCEPTED);
    CHECK_EQ(before_boundary.latest.moisture_bp, 3000);
    CHECK_EQ(before_boundary.latest.quality_flags, SENSOR_Q_VALID | SENSOR_Q_FILTERED);

    sample.sampled_ns = stale_at_ns;
    CHECK_EQ(sensor_filter_sample(&filter, &sample, sample.sampled_ns, stale_ns), SENSOR_ACCEPTED);
    CHECK_EQ(filter.latest.moisture_bp, 9000);
    CHECK_EQ(filter.latest.quality_flags, SENSOR_Q_VALID);
    CHECK_EQ(filter.latest.last_valid_moisture_ns, stale_at_ns);
}

static void overflow(void)
{
    sensor_ring_t ring = {0};
    sensor_sample_t raw = {0};
    for (uint64_t seq = 1; seq <= SENSOR_RING_CAPACITY + 5; seq++) {
        raw.seq = seq;
        raw.sampled_ns = seq * 3;
        CHECK_EQ(sensor_ring_push(&ring, &raw), seq > SENSOR_RING_CAPACITY);
    }
    CHECK_EQ(ring.dropped, 5);
    for (uint64_t seq = 6; seq <= SENSOR_RING_CAPACITY + 5; seq++) {
        CHECK(sensor_ring_pop(&ring, &raw));
        CHECK_EQ(raw.seq, seq);
        CHECK_EQ(raw.sampled_ns, seq * 3);
    }
    CHECK(!sensor_ring_pop(&ring, &raw));
}

int main(void)
{
    simulation();
    dropout_on_scheduled_ticks();
    filtering();
    filter_after_stale_gap();
    overflow();
    TEST_MAIN_END("test_sensor_core");
}
