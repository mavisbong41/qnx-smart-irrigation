#include "sensor_core.h"
#include "irrigation/rt.h"

enum { PERCENT_BP = 10000, SIMULATED_NOISE_BP = 80 };

/* Index the stream by scheduled tick so skipped releases never shift later input. */
static uint64_t sample_bits(uint64_t seed, uint64_t tick)
{
    uint64_t bits = seed + UINT64_C(0x9e3779b97f4a7c15) * tick;
    bits = (bits ^ (bits >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    bits = (bits ^ (bits >> 27)) * UINT64_C(0x94d049bb133111eb);
    return bits ^ (bits >> 31);
}

static int32_t clamp(int32_t value, int32_t low, int32_t high)
{
    if (value < low)
        return low;
    return value > high ? high : value;
}

sensor_sample_t sensor_simulate(const run_config_t *cfg, uint64_t elapsed_ns,
                               uint64_t sampled_ns, uint64_t seq)
{
    uint64_t period_ns = cfg->sensor_period_ms * IRR_NS_PER_MS;
    uint64_t tick = elapsed_ns / period_ns;
    uint64_t bits = sample_bits(cfg->seed, tick);
    int32_t noise = (int32_t)(bits % (2 * SIMULATED_NOISE_BP + 1)) - SIMULATED_NOISE_BP;
    int32_t on = (int32_t)cfg->moisture_on_bp;
    int32_t off = (int32_t)cfg->moisture_off_bp;
    bool hot = tick % 10 >= 5;
    sensor_sample_t sample = {
        .seq = seq,
        .sampled_ns = sampled_ns,
        .moisture_bp = clamp(on - 300 + noise, 0, on),
        .humidity_bp = (hot ? 4500 : 6000) + (int32_t)((bits >> 16) % 301) - 150,
        .temp_centi = (hot ? 3200 : 2450) + (int32_t)((bits >> 32) % 101) - 50,
        .has_moisture = true,
    };

    if (cfg->mode == RUN_MODE_NORMAL) {
        uint64_t duration_ns = cfg->run_duration_ms * IRR_NS_PER_MS;
        if (elapsed_ns >= duration_ns / 2 && tick != 1)
            sample.moisture_bp = clamp(off + 300 + noise, off, PERCENT_BP);
        else if (elapsed_ns >= duration_ns / 4 && tick != 1 && off - on > 1)
            sample.moisture_bp = clamp((on + off) / 2 + noise, on + 1, off - 1);
    } else {
        uint64_t fault_ns = cfg->fault_after_ms * IRR_NS_PER_MS;
        uint64_t outage_ns = ((uint64_t)cfg->stale_ms + cfg->shutdown_deadline_ms) * IRR_NS_PER_MS;

        /* Sampling starts at tick 1. Measure the outage from the first missing sample. */
        uint64_t fault_tick = fault_ns == 0 ? 1 : 1 + (fault_ns - 1) / period_ns;
        uint64_t outage_ticks = (outage_ns + period_ns - 1) / period_ns + 3;
        uint64_t restored_tick = fault_tick + outage_ticks;
        if (tick >= fault_tick && tick < restored_tick)
            sample.has_moisture = false;
        else if (tick == restored_tick + cfg->recovery_samples)
            sample.moisture_bp = PERCENT_BP + 1 + (int32_t)(bits % 500);
    }
    return sample;
}

bool sensor_ring_push(sensor_ring_t *ring, const sensor_sample_t *sample)
{
    bool full = ring->count == SENSOR_RING_CAPACITY;
    if (full) {
        ring->head = (ring->head + 1) % SENSOR_RING_CAPACITY;
        ring->dropped++;
        ring->count--;
    }
    ring->slots[(ring->head + ring->count) % SENSOR_RING_CAPACITY] = *sample;
    ring->count++;
    return full;
}

bool sensor_ring_pop(sensor_ring_t *ring, sensor_sample_t *sample)
{
    if (ring->count == 0)
        return false;
    *sample = ring->slots[ring->head];
    ring->head = (ring->head + 1) % SENSOR_RING_CAPACITY;
    ring->count--;
    return true;
}

static uint16_t median_three(uint16_t a, uint16_t b, uint16_t c)
{
    if (a > b) {
        uint16_t swap = a;
        a = b;
        b = swap;
    }
    if (c < a)
        return a;
    return c < b ? c : b;
}

void sensor_snapshot_age(sensor_snapshot_t *snapshot, uint64_t now_ns, uint64_t stale_ns)
{
    uint64_t last_valid = snapshot->last_valid_moisture_ns;
    if (last_valid == 0 || (now_ns >= last_valid && now_ns - last_valid >= stale_ns)) {
        snapshot->quality_flags &= (uint16_t)~SENSOR_Q_VALID;
        snapshot->quality_flags |= SENSOR_Q_STALE;
    }
}

enum sensor_result sensor_filter_sample(sensor_filter_t *filter,
                                       const sensor_sample_t *sample,
                                       uint64_t published_ns, uint64_t stale_ns)
{
    sensor_snapshot_t *latest = &filter->latest;
    enum sensor_result result;

    if (sample->seq <= latest->seq || sample->sampled_ns <= latest->sampled_ns ||
        sample->sampled_ns > published_ns)
        return SENSOR_IGNORED;

    bool ambient_valid = sample->humidity_bp >= 0 && sample->humidity_bp <= PERCENT_BP &&
                         sample->temp_centi >= -4000 && sample->temp_centi <= 8000;
    if (ambient_valid) {
        latest->humidity_bp = (uint16_t)sample->humidity_bp;
        latest->temp_centi = (int16_t)sample->temp_centi;
    }
    filter->high_evaporation = ambient_valid && sample->temp_centi >= 3000 &&
                               sample->humidity_bp <= 5000;

    latest->seq = sample->seq;
    latest->sampled_ns = sample->sampled_ns;
    latest->published_ns = published_ns;
    latest->quality_flags = 0;

    if (!sample->has_moisture) {
        latest->quality_flags = SENSOR_Q_FAULT;
        filter->count = 0;
        filter->next = 0;
        result = SENSOR_DROPOUT;
    } else if (!ambient_valid || sample->moisture_bp < 0 || sample->moisture_bp > PERCENT_BP) {
        latest->quality_flags = SENSOR_Q_OUTLIER;
        result = SENSOR_OUT_OF_RANGE;
    } else if (published_ns - sample->sampled_ns >= stale_ns) {
        latest->quality_flags = SENSOR_Q_STALE;
        result = SENSOR_EXPIRED;
    } else {
        if (latest->last_valid_moisture_ns != 0 &&
            sample->sampled_ns - latest->last_valid_moisture_ns >= stale_ns) {
            filter->count = 0;
            filter->next = 0;
        }
        uint16_t moisture = (uint16_t)sample->moisture_bp;
        filter->window[filter->next] = moisture;
        filter->next = (filter->next + 1) % SENSOR_WINDOW_SIZE;
        if (filter->count < SENSOR_WINDOW_SIZE)
            filter->count++;
        latest->last_valid_moisture_ns = sample->sampled_ns;
        latest->quality_flags = SENSOR_Q_VALID;
        if (filter->count == SENSOR_WINDOW_SIZE) {
            moisture = median_three(filter->window[0], filter->window[1], filter->window[2]);
            latest->quality_flags |= SENSOR_Q_FILTERED;
        }
        latest->moisture_bp = moisture;
        result = SENSOR_ACCEPTED;
    }
    sensor_snapshot_age(latest, published_ns, stale_ns);
    return result;
}
