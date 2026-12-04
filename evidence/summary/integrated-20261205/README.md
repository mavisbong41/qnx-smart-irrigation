# Integrated P1 + P2 + P3 run on QNX, 2026-12-05 (target clock 2026-12-04 UTC)

The first run of the project's real processes together, with no test double:

| Process | Owner | What runs |
|---|---|---|
| `ipc_security_broker` | P3 | broker, prio 26, in the trial's mode |
| `irrigation_edge` | P1 + P2 (+ P3 client) | P1 sensor (acquisition 30, filter 29) and its own dropout schedule, P2 control (watchdog 40, actuator 38, notify 32), P3 `EDGE` IPC client |
| `m4_load` | P2 (test only) | receives P1's `FAULT_ACK`, reads `last_valid` from the broker as `TEST_HARNESS`, injects the broker fault, releases the M4 burn (prio 20, 180 ms CPU) |

`telemetry_genai_client` (P3-09) is still P3's placeholder and was not started.

* **Build:**
  * binaries from commit `5a00bf4` (`qcc` SDP 8.0, `-Vgcc_ntox86_64 ... -Werror`), clean tree;
  * `run_integrated.sh` from `884a456`, a script-only fix that lets it run without case arguments.
* **Checksums** (host build = target copy):

  | Binary | cksum |
  |---|---|
  | `irrigation_edge` | `2319403903 227840` |
  | `ipc_security_broker` | `2990473340 140480` |
  | `m4_load` | `120829220 175304` |

* **Target:** one-vCPU QNX 8.0.0 VMware VM (`target-info.txt`), run as `qnxuser`. No kernel trace was taken in this run.
* **Command (on the target):** `sh run_integrated.sh 10`. Console: `i-console.txt`. Raw logs: `evidence.tar.gz`, 90 trial directories.
* **Verdicts:** computed on the host from the raw logs only:

  ```sh
  tar xzf evidence.tar.gz
  python3 scripts/integrated_check.py evidence --csv integrated-trials.csv
  ```

## Configuration and keys

`i.conf` is `config/experiment.conf` with only `role_key_dir` changed. `i-broker.conf` also sets `run_duration_ms=600000`, so the broker outlives the edge; it is stopped with SIGTERM after each trial. All timing values are the shared ones:

| Parameter | Value |
|---|---|
| sensor period | 100 ms |
| stale | 350 ms |
| deadline | 100 ms |
| watchdog | 20 ms |
| IPC timeout | 30 ms |
| `fault_after_ms` | 2000 |
| M4 burn | 180 ms |
| run | 6 s |

The role keys were 32 random bytes per run from `/dev/urandom`, mode 600. They were deleted at exit and never left the target.

## Per trial

Every trial uses fresh processes and its own run id `<nonce>-<case>-tNN`. The steps are:

1. Start the broker.
2. Start `m4_load`, which owns the test channel.
3. Start `irrigation_edge`.
4. The pump goes ON with P1's dry input.
5. At `fault_after_ms`, P1's sensor stops moisture: ambient values continue and `last_valid` freezes.
6. The edge reports to the broker. `m4_load` gets the final valid time and computes onset = `last_valid` + 350 ms.
7. Injection, depending on the case:
   * stall/kill cases: SIGSTOP or SIGKILL to the broker at onset − 140 ms, then proven with `pidin` (receive thread STOPPED, or no threads);
   * all fault cases: the M4 burn is released at onset − 50 ms;
   * stall cases: SIGCONT at onset + 500 ms.

`integrated_check.py` requires all of the following for a PASS:

* The same final valid time in three places: P1 `FAULT_ACK`, the `m4_load` value read through the P3 broker, and P2 `STALE_DETECTED`. All 80 fault trials agree.
* The pump is ON at onset, and the burn window covers the onset.
* The broker fault is proven before the burn.
* No `PUMP_ON` between onset and OFF.
* Edge exit 0, health 0, and 0 log drops.
* OFF within 100 ms of onset, except in the two baseline/pi_only stall cases. There OFF must come later than 100 ms and after `BROKER_RESUMED`: this is the reproduced CP2 miss.

## Results: 90/90 PASS (`integrated-trials.csv`)

onset → watchdog `PUMP_OFF`, µs, nearest-rank, 10 trials per case:

| Case | Mode | Broker fault | min / median / p95 / max | watchdog misses |
|---|---|---|---|---|
| I-normal | normal | none, no dropout | DRY → ON, then WET → OFF in 10/10 | 0 |
| I-resolution | resolution | none | 8416 / 9378 / 9766 / 9766 | 0 |
| I-ipc_only | ipc_only | none | 8231 / 9124 / 10487 / 10487 | 0 |
| I-baseline | baseline | none | 8396 / 9743 / 9878 / 9878 | 0 |
| I-pi_only | pi_only | none | 9158 / 9842 / 10585 / 10585 | 0 |
| I-resolution-stall | resolution | SIGSTOP, 500 ms | 7269 / 9308 / 10266 / 10266 | 0 |
| **I-baseline-stall** | baseline | SIGSTOP, 500 ms | **500429 / 501081 / 501858 / 501858** | 240 |
| **I-pi_only-stall** | pi_only | SIGSTOP, 500 ms | **500537 / 501451 / 502398 / 502398** | 240 |
| I-resolution-kill | resolution | SIGKILL | 8001 / 9315 / 10059 / 10059 | 0 |

### Supporting values from the raw logs

* **Watchdog detection:** stale onset was detected 7.3–10.5 ms after onset.
* **Timing of the fault steps:**
  * `m4_load` knew the onset 248.6–251.7 ms before it happened.
  * The burn was released 47.6–49.8 ms before onset.
  * Broker faults were proven 4.8–54.5 ms after the signal, all before the burn.
* **Baseline and pi_only stall:**
  * The watchdog's unbounded `SAFETY_STOP_REQUEST` (`timeout_ns=0`) waited 490.7–492.9 ms.
  * It missed 24 jobs per trial.
  * The pump stayed ON until the broker was resumed.
* **Resolution stall:** the watchdog switched OFF locally. Only the notify thread hit the 30 ms bound, with 5–6 notifications timed out per trial.
* **Resolution kill:** OFF was local; 39–40 notifications failed per trial after the broker died.
* **Recovery and other checks:**
  * After P1's dropout ended, the actuator logged `RECOVERY` and the pump went ON again (dry input) in all 80 fault trials.
  * There were 0 actuator misses in all 90 trials.
  * The broker exit code is 137 in the kill case (SIGKILL), 0 otherwise.

## Limits

* One VM, 10 trials per case: these are measurements, not a WCET.
* CP1 (priority inversion on the broker's arm mutex, PI comparison) still needs P3-07 `TEST_ARM_CONTENTION` and is not covered. `m4_load` does not use it.
* The CP2 miss is caused by a stopped server (SIGSTOP), as in `../p2broker-20261205/`.
  * The kernel-level mechanism is shown in `../p2trace-20261205/` for the component binary.
  * This integrated run has no `.kev`.
* Telemetry/GenAI (P3-09) and host UDP (G0-09) are not part of this run.
