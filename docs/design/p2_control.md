# P2 design: hard real-time actuator, safety and experiment harness

Owner: P2 (B). Scope: `src/edge/control/`, `src/stress/`, `scripts/run_experiment.sh`,
`scripts/analyze_run.py`, `scripts/summarize_trials.py`, `scripts/rta.py`,
`tests/qnx/p2_tests.c`, `tests/p2/` (control component tests and sensor test double),
`scripts/p2ctl_crosscheck.py`, `tests/unit/test_pump_core.c`, `tests/unit/test_analyze_run.py`.

Status: built with `qcc` (SDP 8.0) and the P2 target suite run on QNX 8.0
x86_64 on 2026-12-03 (`evidence/summary/target-20261203/`). The one-core rerun is in
`evidence/summary/target-20261203-singlecore/`: syspage reports `#Cpu=1`, G0-01..08
PASS, and all six `qnx_tests p2` probes PASS. G0 remains BLOCKED on host UDP,
P3 crypto/event and kernel trace review. `tracelogger` as `qnxuser` returned
`tracelog_start: Operation not permitted`, so no `.kev` was captured. The integrated
three-process experiment was later run on 2026-12-05 (`evidence/summary/integrated-20261205/`).
The test binary in that evidence folder was built from commit `693ce7d` before
the subsequent log-format warning fixes. A later `qcc` rebuild of the changed
P2 files completed without warnings, and `postfix/` contains a second target
rerun: G0-01..08 PASS, G0-09/10 BLOCKED, and all six P2 probes PASS.
Do not treat the probe runs as integrated safety timing evidence.

A component run on the same one-core VM (2026-12-05,
`evidence/summary/p2ctl-20261205/attempt-02/`) drives the real control threads
and the prio-20 M4 worker with a scripted sensor TEST DOUBLE and no broker
client: in resolution, ipc_only and normal, 20/20 stale trials each latched OFF
at most 11.1 ms after onset with the 180 ms burn overlapping onset; recovery,
a stale-threshold race and shutdown also PASS. This closes P2's own safety path
at component level; it does not replace the integrated run.

## 1. Task inventory (all SCHED_FIFO, priority read back at thread start)

| Process | Thread | Prio | Release | Work | Notes |
|---|---|---:|---|---|---|
| irrigation_edge | `ctl_watchdog` | 40 | `timer_create(CLOCK_MONOTONIC)` + pulse, 20 ms, absolute | read freshness, latch OFF (local modes) or reserve + synchronous broker call (baseline/pi_only) | backlog pulses after a blocked period are coalesced and counted as skipped jobs |
| irrigation_edge | `ctl_actuator` | 38 | `sensor_wait_next()` condition or 50 ms timeout | hysteresis 20 %/80 %, recovery counting | never turns ON when stale/invalid/latched/stop-pending |
| irrigation_edge | `ctl_notify` | 32 | notification queue (cond) / 50 ms tick | bounded IPC: SAFETY_STOP_REQUEST, PUMP_REPORT, SENSOR_REPORT (>=100 ms) | never holds the ctl lock during IPC |
| irrigation_edge | `edge_anomaly_rx` | 31 | P1 anomaly pulse | log only (advisory) | bootstrap proposal priority |
| irrigation_edge | main | 15 | 100 ms supervision | run duration, signals, thread health | |
| irrigation_edge | `log_writer` | 8 | queue cond / 100 ms | CSV file I/O | see 5. |
| telemetry_genai_client | `m4_stress` | 20 | harness gate | burn exactly `stress_cpu_us` thread CPU | wall cap 5 s, logs STRESS_START/END + job |
| telemetry_genai_client | `harness_gate` | 42 | test-channel pulses | bounded: record, release pulse, trigger stress | never does blocking IPC |
| telemetry_genai_client | `harness_ctl` | 12 | FAULT_ACK | GET_SNAPSHOT, TEST_ARM_CONTENTION, verdict | all blocking IPC at low priority (no donation of a high priority to the broker) |

## 2. Locks

* `ctl lock` (edge, `PTHREAD_PRIO_INHERIT`): pump state machine + notification queue. Held
  only for a few hundred instructions. Never held across IPC, sensor calls or file I/O.
* `evlog lock` (per process, INHERIT): append into a preallocated ring; the writer copies a
  batch out under the lock and writes files outside it. Lock order: ctl -> evlog, never
  the reverse.
* The contended experiment mutex lives in the broker (P3-07). P2 does not own it; P2's
  modes select NONE/INHERIT through `run_mode_policy()` and the analysis checks the effect.

## 3. Behaviour per mode (`run_mode_policy`)

| Mode | Watchdog on stale | Broker test mutex | Safety IPC |
|---|---|---|---|
| normal | local latch OFF, enqueue notification | INHERIT | bounded 30 ms, off the safety path |
| baseline | reserve OFF, call broker `SAFETY_STOP_REQUEST` with timeout 0, apply OFF after reply | NONE | unbounded until harness cutoff |
| pi_only | same as baseline | INHERIT | unbounded |
| ipc_only | local latch OFF first | NONE | bounded |
| resolution | local latch OFF first | INHERIT | bounded |

Baseline/pi_only are deliberately unsafe lab paths for the CP1/CP2 demonstration. While the
OFF is reserved, no input can turn the pump ON or clear the condition, and a late or
duplicate reply cannot turn it ON (`pump_core_complete_stop`). A hung baseline is ended by
the external cutoff in `scripts/run_experiment.sh` and analysed as a censored miss.

Ordinary reports are paused in baseline/pi_only once moisture age reaches
`stale_ms - 150 ms`, so the watchdog's broker call is not queued behind an unrelated edge
report on the shared EDGE client (contract section 3).

## 4. Contention handshake (implemented with P3's broker gate; used by `run_cp1.sh`)

```
edge (P1 sensor)  --FAULT_ACK pulse (prio 42, value=trial)-->        harness_gate
harness_ctl       --GET_SNAPSHOT (TEST role, 30 ms)-->                broker   -> actual last_valid
harness_ctl       --TEST_ARM_CONTENTION(onset=last_valid+350 ms)-->   broker
broker audit(10)  locks test mutex, --LOCK_HELD pulse (prio 42)-->    harness_gate
watchdog(40)      --SAFETY_STOP_REQUEST-->                            broker server (inherits 40)
broker server     --BROKER_LOCK_ATTEMPT pulse (prio 42)-->            harness_gate, then tries mutex
harness_gate      --RELEASE_TEST_LOAD pulse (prio 10)-->              broker (low owner may continue)
harness_gate      stress_trigger() -> m4_stress(20) burns 180 ms CPU
```

Asks for P3: send harness pulses with priority `IRR_PRIO_HARNESS_GATE`; handle
`RELEASE_TEST_LOAD` on the broker channel without boosting the low owner; emit
`LOCK_WAIT`/`LOCK_ACQUIRE`/`LOCK_RELEASE` events with the same `job_id` so
`analyze_run.py` can compute mutex wait. Asks for P1: send `FAULT_ACK` (and log
`SENSOR_FAULT`) when the planned moisture dropout starts; edge test-channel `coid` is
obtained by `name_open(IRR_TEST_CHANNEL_NAME)` after the harness is up (it starts last).

Validity: a trial is INVALID (kept, with reason) if the pump is not ON at stale onset, the
snapshot's `last_valid` is inconsistent with the fault ack, `LOCK_HELD` or
`BROKER_LOCK_ATTEMPT` is missing/misordered, or the gate times out.

## 5. Event detail conventions (for all producers)

`detail` is space-separated `key=value`. `analyze_run.py` relies on:

| Event | Required keys |
|---|---|
| STALE_DETECTED | `last_valid` `stale_onset` `action=LOCAL_OFF|WAIT_BROKER` |
| PUMP_OFF | `reason` `edge=ON_TO_OFF|ALREADY_OFF` `path` |
| PUMP_ON | `reason` `moisture_bp` |
| IPC_RETURN / IPC_TIMEOUT | `type` `rc` `wait_ns` |
| DEADLINE_MISS | `task` and `lateness_ns` or `skipped_jobs` |
| LOG_DROP | `dropped` `critical_dropped` |
| TRIAL_RESULT | `valid=0|1` `reason` |
| LOCK_WAIT / LOCK_ACQUIRE (P3) | same `job_id` and `tid` for a pair |

Analytical finding (`docs/design/timing_analysis.md`): under the test load the prio-8 log
writer's response time (about 348 ms) exceeds its 100 ms period, so the edge log ring
(16384 records, 512 reserved for critical events) must absorb roughly 350 ms of events.
Drops are counted and reported (`LOG_DROP`), never silent; check the count in every run.

## 6. P2 work-package status

| ID | Implementation | Verification so far |
|---|---|---|
| P2-01 | `edge_main.c` | qcc build; with P1's sensor merged, the integrated run starts sensor + control + P3 client and exits 0 in 90/90 trials (`integrated-20261205`) |
| P2-02 | `pump_core.c` | earlier host: 77 checks pass; one-core target T06 PASS |
| P2-03 | `control.c` FIFO threads, readback, timer/pulse watchdog, cond actuator | one-core target T09a/T09b PASS (probe level); component run: real threads, health 0, 0 watchdog/actuator misses under M4 load; kernel trace shows FIFO priorities, timer-pulse release and preemption of the burn (T09 PASS); integrated run: 0 actuator misses in 90 trials |
| P2-04 | baseline reserve + unbounded broker call | with P3's broker: live broker OFF <= 10.6 ms after onset (20/20); stalled broker reproduces the CP2 miss 20/20 (pump ON for the whole 500 ms stall). Integrated CP1 baseline: miss reproduced 10/10 on two vCPU (214.1..392.7 ms) and 10/10 on one vCPU (219.8..229.0 ms); latency = 203..217 ms chain + time stolen from the M4 burn (`onecpu-20261206`) |
| P2-05 | local OFF + queued bounded notification | component runs: OFF <= 11.6 ms after onset with the broker unavailable, live, stalled (SIGSTOP) or killed (SIGKILL), 20 trials each; stalled-broker notifications time out at 30 ms without touching the watchdog. Integrated T07 PASS: OFF <= 10.6 ms with the P1 sensor |
| P2-06 | PI on edge locks; NONE/INHERIT mode selection | pi_only against P3's broker: live OFF <= 10.5 ms; stalled broker misses like baseline (PI does not bound a stalled server). Integrated CP1 PI-only: audit owner inherits 40, OFF 24.4..32.8 ms (two vCPU) and 25.0..28.2 ms (one vCPU), against 214..393 / 220..229 ms in baseline (T17 PASS) |
| P2-07 | 3 distinct fresh samples recovery | host checks pass; one-core target T08 logic PASS; component T08-C recovery and 40-cycle stale-threshold race PASS (0 invariant violations); integrated: RECOVERY after P1 dropout in 80/80 fault trials |
| P2-08 | `stress.c` | one-core target M4-STRESS PASS (50 ms budget -> 50.001 ms thread CPU) |
| P2-09 | `run_experiment.sh`, `harness.c`, `analyze_run.py`, `summarize_trials.py`, `tests/integration/` (`m4_load`, `run_integrated.sh`), `integrated_check.py` | integrated P1+P2+P3 run 90/90 PASS (`integrated-20261205`); `harness.c` CP1 path wired to P3's gate and telemetry by Member C, paired matrix PASS on two vCPU (`pvmain-20261205`) and one vCPU (`onecpu-20261206`, `scripts/run_onecpu_paired.py`) |
| P2-10 | `rta.py`, `timing_analysis.md`, `tests/p2/p2_control_tests.c`, `p2ctl_crosscheck.py` | analytical bounds compared with integrated CP1/CP2 measurements on two and one vCPU; `cp1_baseline_decompose.py` shows where the baseline bound fails (platform time taken from the M4 burn) |
| P2-11 | `docs/literature/P2.md` | notes on Al Arafat et al. 2024, Becker et al. 2023 and PASAN 2021 written from the full texts with page references; reading dates and annotations to be added by the P2 member |
| T25 | `p2_tests.c` isolated lock-cycle child | one-core target PASS |

Evidence with P3's real broker: `evidence/summary/p2broker-20261205/`.

Integrated run (2026-12-05, `evidence/summary/integrated-20261205/`): real broker +
`irrigation_edge` (P1 sensor, P2 control, P3 client) + P2's test-only `m4_load`
(`tests/integration/`), 9 cases x 10 trials, `scripts/integrated_check.py` PASS 90/90.
Local-OFF modes switch OFF <= 10.6 ms after the P1 stale onset under the M4 burn,
also with the broker stalled or killed; baseline/pi_only with a stalled broker
reproduce the CP2 miss (500.4..502.4 ms). That historical run excluded telemetry.
The Member C integration branch now includes the real telemetry entry point and
an opt-in CP1 adapter, documented in `p3_contention.md`/`p3_telemetry.md`.

During actual integration, local-OFF modes captured the latched pump snapshot
but `send_notif()` sent only SAFETY_STOP_REQUEST, leaving the broker cache ON.
At Member C's request the notification worker now sends the captured PUMP_REPORT
before that advisory request, and retries the latest unacknowledged pump state
on later bounded worker releases. This does not add IPC to the watchdog or keep
the control lock across IPC. Cache/event ordering and actual edge-to-host state
are covered by the new telemetry crosscheck. The targeted P2 changes and private
CP1 metadata/gate adapter still need Member B's coursework review; no
personal authorship/review is asserted by these notes.

## 7. One-vCPU rerun and review of Member C's changes to P2 files (2026-12-06)

**One-vCPU rerun.** `docs/PRE_VIDEO_ACCEPTANCE.md` left one item open: the one-vCPU protocol
deviation. The paired matrix was repeated on a one-vCPU QNX 8.0 VM from `main` at `602861d`
(`evidence/summary/onecpu-20261206/`). All 61 trials and all checkers PASS. Numbers and the CP1
baseline decomposition are in `timing_analysis.md`.

**Review of Member C's changes to P2-owned files** (`bed0b75..602861d`). These notes were prepared
with AI assistance. Member B must still read the diff and confirm or correct them.

| File | Change | Finding |
|---|---|---|
| `control.c` | Notify worker sends the captured `PUMP_REPORT` before the advisory `SAFETY_STOP_REQUEST`. It retries the latest unacknowledged pump state on idle releases. `control_stop` enqueues a final OFF report, and the report pause is lifted once stopping. | Keeps the P2 rules: no IPC on the watchdog; the `ctl lock` is held only to copy a snapshot, never across IPC; every request is bounded by `ipc_timeout_ms`. The retry still respects the baseline/pi_only pre-stale pause. A failed retry blocks only the notify thread, for at most 30 ms. No defect found. |
| `harness.c` | Gate discovery through `p3-broker-meta.csv` and `ConnectAttach`. LOCK_HELD/ATTEMPT pulses must match the trial. The verdict waits for `stress_wait_done` and checks the full CPU budget. New prio-40 diagnostic `GET_SNAPSHOT` probe in local-OFF modes. `harness_stop` now joins ctl/probe before the gate. | The probe is test-only, bounded, and separate from the edge watchdog. Its ETIMEDOUT is accepted only in ipc_only, which matches T18. The deadline arithmetic is unsigned 64-bit (`IRR_NS_PER_MS` is `ull`). Join order: ctl and probe wake on `stop` + broadcast, and ctl's longest wait is bounded by onset + 2 s. No defect found. |
| `stress.h` | Comment-only: documents the opt-in `IRR_CP1_HARNESS`, the private gate and exclusivity with `m4_load`. | Matches the code. |
| `rt.c` | `rt_verify_self` optionally checks the runmask against `IRR_P3_REQUIRE_CPU`. | Off unless the variable is set. Used for both the two-vCPU (CPU1) and one-vCPU (CPU0) runs. No defect found. |

