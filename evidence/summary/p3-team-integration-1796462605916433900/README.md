# Member C integration review — 2026-12-05

**Verdict: core IPC/UDP interoperates, but integration needs fixes.** The team's
safety checker passes all nine smoke scenarios; an additional crosscheck exposes
incorrect cached pump state in three fixed-mode scenarios. Do not present the
safety checker's PASS as full monitoring or project acceptance.

## Exact versions and isolation

- Member C: `d8dc142` (`feature/p3-ipc-security`).
- Team main after successful `git fetch origin --prune`: `6d46137`, containing
  Member A sensor and Member B control/stress/integration work.
- The GitHub connector returned 404; the existing local Git remote access worked.
- A detached worktree at `../qnx-integration-check-20261205` holds the trial merge.
  The Member C branch was not merged, committed or pushed during this review.
- Trial merge conflicts: `Makefile`, `docs/G0_CHECKLIST.md`, `docs/TEST_MATRIX.md`.
  The isolated Makefile combines both owners' targets; its exact tested contents
  are in `merged-Makefile.txt`. Status-document conflicts remain for joint review.
  Public IPC headers and application source needed no merge conflict resolution.
- `manifest.json` records both heads and actual combined source/binary hashes.

## Finding 1: fixed-mode OFF is missing from broker/dashboard state

P2's watchdog locally switches OFF and captures `n.pump` for
`NOTIF_SAFETY_STOP` (`src/edge/control/control.c:213–223`). However,
`send_notif()` sends the safety request and immediately returns
(`control.c:458–464`), discarding that captured pump snapshot. The broker updates
its pump cache only from `PUMP_REPORT`; a safety acknowledgement does not assert
or change the physical/virtual pump state. The telemetry process consequently
forwards an authenticated but outdated ON report.

Actual resolution run `17964626152494490-I-resolution-t01`:

- Edge `PUMP_OFF`, latched, pump sequence 2: QNX monotonic `5659091997315` ns.
- Event-triggered UDP at `5659092266183` ns still reports state 1 (ON), changed
  time `5656922962652` ns (the preceding ON).
- Subsequent polls during the same OFF interval also report ON.
- Edge recovers at `5659822989434` ns; its new ON report is then sent normally.

`pump-state-crosscheck.csv` compares successful snapshots inside actual edge
OFF-to-recovery intervals. Seven packets disagree across resolution (3),
ipc_only (3), and resolution-stall (1). Baseline/pi_only already enqueue a
`PUMP_REPORT` after their broker-dependent stop and do not show this discrepancy.
Broker-kill packets with unknown pump state are excluded from this mismatch
count rather than interpreted as ON/OFF.

**Joint fix needed with Member B:** publish the captured local OFF state through
the bounded notification worker, preserving the existing `PUMP_REPORT` contract.
Keep blocking IPC outside the watchdog and control lock. Coordinate report/event
ordering or notify on the accepted pump report so the event query can see the
new state. Never infer actual OFF solely from a safety-request acknowledgement.
Re-run an assertion that dashboard snapshots reflect each observable local latch
before recovery, in addition to the existing safe-OFF checker.

## Finding 2: the CP1 harness is not connected to the new telemetry entry point

P2's `src/stress/{stress,harness}.c` is linked into `telemetry_genai_client`, but
its main currently invokes neither `stress_start()` nor `harness_start()`.
The team's integration script still describes telemetry as a placeholder and
does not start it. This review starts telemetry using a deployment-only script
copy, without changing team-owned source.

Simply calling the existing harness is insufficient: P2's harness sends
`RELEASE_TEST_LOAD` through a `name_open(IRR_BROKER_NAME)` connection to the main
receiver (`src/stress/harness.c:151–153,299`). P3's contention implementation
receives that pulse on a separate `gate_chid`
(`src/broker/contention.c:74–84`); its native diagnostic explicitly uses
`ConnectAttach()` to that channel (`tests/p3/contention_main.c:146–150`). A
coordinated test-gate attachment contract is needed. The test-channel name is
also exclusive: `m4_load` and the CP1 harness must not own it simultaneously.

The current P2 `m4_load` scenarios deliberately test CPU load and stopped/killed
broker behavior, not CP1 mutex inversion. The standalone P3 CP1 diagnostic is
separate evidence, not proof that this combined harness already works.

## Actual compatibility checks

- All nine combined QNX binaries compile using SDP 8.0 `qcc`, x86_64, `-Werror`:
  product edge/broker/telemetry, qnx_tests, timeout peer, P3 contention diagnostic,
  P3 telemetry fixture, P2 control tests, m4_load. See `integration-build.txt`.
- The real edge uses Member A sensor and Member B controller, without a sensor
  test double or P3 report fixture. All apps run as qnxuser UID/GID 1000.
- Nine cases, **one trial each**, using a deployment copy of the team's script
  with telemetry startup/reaping added. Original shared timing values are
  retained; per-run network/key paths are overridden. `run_integrated.sh`
  preserves the exact script used; `review-driver.py` records host orchestration.
- All nine P2 safety-checker verdicts PASS (`integrated-check.txt`,
  `integrated-trials.csv`). All nine telemetry exit codes are 0.
- Host received 110 packets labeled **APPLICATION**, not COMPONENT_TEST; zero
  invalid packets, unexpected sources or storage drops; four event queries.
- The host receiver was paused for about 1.2 seconds and resumed. The normal
  capture shows two sequence gaps; packet capture continues afterward. Because
  dashboard state retains at most eight runs, the first of these nine runs is
  evicted from final state; its immutable packets remain in `host/capture.jsonl`.

| Scenario | Safe-OFF latency from stale onset, microseconds | Watchdog job misses |
|---|---:|---:|
| normal, no dropout | not applicable | 10 |
| resolution | 18973 | 0 |
| ipc_only | 17174 | 0 |
| baseline, live broker | 8627 | 2 |
| pi_only, live broker | 9160 | 0 |
| resolution, broker stalled 500 ms | 10069 | 0 |
| baseline, broker stalled 500 ms | 500981 | 47 |
| pi_only, broker stalled 500 ms | 501273 | 24 |
| resolution, broker killed | 9084 | 0 |

The two baseline/pi_only stall cases intentionally reproduce the broker-blocking
defect. Their approximately 501 ms OFF latency is an expected defect-reproduction
PASS, not safe control. Normal/live-baseline job misses remain unresolved; the
checker does not require all watchdog jobs to meet deadline. All nine runs report
zero actuator misses and zero dropped edge log records. Skipped releases are
included in watchdog statistics and must not be omitted by counting only
completed `jobs-edge.csv` rows with outcome MISS.

## Limits and handoff

This vm1 reports **two CPUs** (`results/target-info.txt`). The team's earlier
90-trial run was on its one-vCPU VMware target. This compatibility smoke run is
not the required one-CPU paired performance experiment. No VM settings were
changed, no kernel trace was collected, and no cause is assigned to the observed
extra watchdog misses. Host-disconnect safety independence needs repeated,
controlled timing comparison before a complete T20 acceptance claim.

The six Python analysis-script tests and fourteen telemetry/dashboard host tests
passed against the combined checkout; their actual outputs are retained in
`analysis-script-tests.txt` and `telemetry-host-tests.txt`. An additional combined MinGW C
host-test build encountered `collect2.exe: error: ld returned 1/5 exit status`
even outside the restricted process sandbox; diagnostics are retained in
`host-checks.txt`, `host-build-unrestricted.txt`, `gcc-verbose.txt`. It is not
reported as a C source failure or a passing combined host suite. The actual QNX
cross-build and runtime checks above succeeded.

Next joint steps: fix/report local OFF to the cache; connect one agreed CP1 test
harness/gate; update the integration runner to launch telemetry; combine both
owners' Makefile targets and evidence-backed status rows; agree verified host
address instead of shared config's old `10.0.2.2` example; then repeat the full
one-vCPU matrix and trace review. Existing collected failures remain intact.

The temporary target deployment was cleaned after collection (`cleanup-console.txt`).
The review report/results are new, uncommitted files on Member C's branch;
team-owned source was not edited. Codex performed this review and execution at
Member C's request; independent student review is not claimed.
