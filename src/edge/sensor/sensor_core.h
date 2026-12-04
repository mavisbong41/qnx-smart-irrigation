#ifndef IRRIGATION_SENSOR_CORE_H
#define IRRIGATION_SENSOR_CORE_H

#include <stdbool.h>
#include "irrigation/config.h"

enum { SENSOR_RING_CAPACITY = 64, SENSOR_WINDOW_SIZE = 3 };

typedef struct {
    uint64_t seq;
    uint64_t sampled_ns;
    int32_t moisture_bp;
    int32_t humidity_bp;
    int32_t temp_centi;
    bool has_moisture;
} sensor_sample_t;

typedef struct {
    sensor_sample_t slots[SENSOR_RING_CAPACITY];
    unsigned head;
    unsigned count;
    uint64_t dropped;
} sensor_ring_t;

typedef struct {
    sensor_snapshot_t latest;
    uint16_t window[SENSOR_WINDOW_SIZE];
    unsigned count;
    unsigned next;
    bool high_evaporation;
} sensor_filter_t;

enum sensor_result {
    SENSOR_ACCEPTED,
    SENSOR_DROPOUT,
    SENSOR_OUT_OF_RANGE,
    SENSOR_EXPIRED,
    SENSOR_IGNORED
};

sensor_sample_t sensor_simulate(const run_config_t *cfg, uint64_t elapsed_ns,
                               uint64_t sampled_ns, uint64_t seq);
/* Caller supplies synchronization. Push returns true when it drops the oldest. */
bool sensor_ring_push(sensor_ring_t *ring, const sensor_sample_t *sample);
bool sensor_ring_pop(sensor_ring_t *ring, sensor_sample_t *sample);
enum sensor_result sensor_filter_sample(sensor_filter_t *filter,
                                       const sensor_sample_t *sample,
                                       uint64_t published_ns, uint64_t stale_ns);
void sensor_snapshot_age(sensor_snapshot_t *snapshot, uint64_t now_ns, uint64_t stale_ns);

#endif
