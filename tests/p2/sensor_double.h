/* TEST DOUBLE - NOT the P1 sensor module.
 *
 * Scripted implementation of the frozen sensor.h API, linked only into the
 * p2_control_tests binary so the real P2 control threads (control.c) can be
 * exercised on QNX before P1's sensor exists. It is never linked into
 * irrigation_edge and its output is never presented as sensor evidence.
 *
 * A publisher thread at IRR_PRIO_SENSOR releases on an absolute
 * CLOCK_MONOTONIC period (cfg->sensor_period_ms) and publishes according to
 * the current feed mode. The test thread changes the mode between periods. */
#ifndef IRR_TESTS_P2_SENSOR_DOUBLE_H
#define IRR_TESTS_P2_SENSOR_DOUBLE_H

#include <stdint.h>
#include "irrigation/sensor.h"

typedef enum {
    SD_SILENT = 0,    /* publish nothing (no new snapshot) */
    SD_FRESH = 1,     /* new valid moisture acquisition, last_valid = now */
    SD_DROPOUT = 2,   /* moisture stops, ambient continues: new seq, no VALID
                         flag, last_valid and moisture unchanged */
    SD_DUPLICATE = 3  /* new seq, VALID, but the same acquisition (last_valid
                         unchanged): must not count towards recovery */
} sd_mode_t;

/* Change the feed from the next period on. Returns the last valid moisture
 * acquisition time at the moment of the switch (0 if none yet). */
uint64_t sd_set_feed(sensor_ctx_t *s, sd_mode_t mode, uint16_t moisture_bp);
uint64_t sd_last_valid(sensor_ctx_t *s);
/* Number of snapshots published so far. */
uint64_t sd_published(sensor_ctx_t *s);
/* Wait until at least `count` snapshots have been published in total or
 * abs_mono_ns passes. 0 or ETIMEDOUT. */
int sd_wait_published(sensor_ctx_t *s, uint64_t count, uint64_t abs_mono_ns);

#endif
