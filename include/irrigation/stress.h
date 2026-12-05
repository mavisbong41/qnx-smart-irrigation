/* M4 CPU stress worker and contention harness (P2 lead, P2-08/P2-09).
 * Implemented in src/stress/, linked into telemetry_genai_client.
 * P1/P2/P3 integration review required before merging to main. */
#ifndef IRRIGATION_STRESS_H
#define IRRIGATION_STRESS_H

#include <stdint.h>
#include "irrigation/config.h"
#include "irrigation/ipc.h"
#include "irrigation/metrics.h"

/* ---- CPU stress worker: medium priority (IRR_PRIO_STRESS = 20) ----------
 * Waits on a gate; when triggered, burns exactly cfg->stress_cpu_us of
 * thread CPU time (CLOCK_THREAD_CPUTIME_ID), bounded by a wall-clock cap.
 * Never sleeps instead of working. */
typedef struct stress stress_t;

int stress_create(stress_t **out, const run_config_t *cfg, evlog_t *log);
int stress_start(stress_t *s);
/* Non-blocking: releases the gate. EBUSY if a burn is pending or running. */
int stress_trigger(stress_t *s, uint32_t trial);
/* Wait until `count` burns have completed or abs_mono_ns passes.
 * 0 or ETIMEDOUT. cpu_ns/wall_ns of the last burn (may be NULL). */
int stress_wait_done(stress_t *s, uint32_t count, uint64_t abs_mono_ns,
                     uint64_t *cpu_ns, uint64_t *wall_ns);
void stress_stop(stress_t *s);
void stress_destroy(stress_t *s);

/* ---- Contention harness (test modes only) --------------------------------
 * Owns the named test channel IRR_TEST_CHANNEL_NAME. Gate listener runs at
 * IRR_PRIO_HARNESS_GATE (42) with bounded work; a low-priority control
 * thread (IRR_PRIO_TELEMETRY) does all blocking IPC so it never donates a
 * high priority to the broker. Fixed modes additionally use an explicit
 * priority-40 test GET_SNAPSHOT probe with the configured bounded timeout;
 * the local watchdog remains independent. ipc_only may time out on this probe.
 *
 * Private gate attachment reads p3-broker-meta.csv in the shared evidence
 * directory and uses ConnectAttach(pid, gate_chid), matching P3's native
 * diagnostic. Do not send release pulses to the named application receiver.
 * The harness is opt-in via IRR_CP1_HARNESS=1 in telemetry, never normal mode;
 * it must not run concurrently with m4_load (exclusive test-channel owner).
 * No public API signature, wire payload or production configuration changes.
 *
 * Handshake (joint review, docs/design/p2_control.md and p3_contention.md):
 *   edge (P1)   -> harness  FAULT_ACK pulse          (value = trial)
 *   harness ctl -> broker   GET_SNAPSHOT (TEST)      -> actual last_valid
 *   harness ctl -> broker   TEST_ARM_CONTENTION(onset = last_valid + stale)
 *   broker (P3) -> harness  LOCK_HELD pulse          (low owner holds mutex)
 *   broker (P3) -> harness  BROKER_LOCK_ATTEMPT pulse (high server about to lock)
 *   harness gate-> broker   RELEASE_TEST_LOAD pulse  (priority IRR_PRIO_AUDIT)
 *   harness gate-> stress   stress_trigger()         (medium load starts)
 * Pulses to the harness must be sent with priority IRR_PRIO_HARNESS_GATE.
 * Missing/misordered steps or gate timeout mark the trial INVALID (logged). */
typedef struct harness harness_t;

int harness_create(harness_t **out, const run_config_t *cfg, evlog_t *log,
                   ipc_client_t *test_client, stress_t *stress);
/* In normal mode this logs HARNESS_DISABLED and returns 0 without threads. */
int harness_start(harness_t *h);
/* Wait for a trial verdict or abs_mono_ns. Returns 0 (verdict available),
 * ETIMEDOUT. *valid = 1 valid trial, 0 invalid (may be NULL). */
int harness_wait(harness_t *h, uint64_t abs_mono_ns, int *valid);
void harness_stop(harness_t *h);
void harness_destroy(harness_t *h);

#endif
