# Target test run, 2026-12-03 (P2 member's VM)

Real output from `qnx_tests` on QNX Neutrino 8.0.0 x86_64 under VMware Workstation,
copied back with `scp`. Nothing in this folder was edited or generated on the host.

| File | Content |
|---|---|
| `target-info.txt` | `date -u`, `uname -a`, `pidin info`, `cksum` of the deployed binaries |
| `host-build-cksum.txt` | `cksum` of `build/qnx/*` on the host (matches the target) |
| `commit.txt` | commit the binaries were built from (`feature/p2-control`) |
| `g0-results.csv`, `p2-results.csv` | `qnx_tests g0` / `qnx_tests p2 --out ...`, unpinned |
| `events-p2_tests.csv`, `jobs-p2_tests.csv` | M4-STRESS event/job log (`/tmp/irr-p2-tests`), unpinned run |
| `cpu0/` | same two suites re-run under `on -C 0` (CPU affinity 0), with console output |

Build: `make all` with `qcc -Vgcc_ntox86_64` (SDP 8.0, gcc 12.2.0), 0 warnings.
Deploy: `scp build/qnx/* qnxuser@<vm>:irrigation/bin/` (under `/data/home/qnxuser`,
because `qnxuser` cannot create `/data/irrigation`).

## Important: the VM has 2 vCPUs

`pidin info` lists `Processor1` and `Processor2`. The specification requires a
single-vCPU target (G0 item 2), and the CP1 priority-inversion demonstration depends on
one CPU. The `cpu0/` run pins the test process to CPU 0 with `on -C 0`; it is a
workaround for these probes, not a substitute for reconfiguring the VM to 1 vCPU before
recorded experiment runs.

## Results

Unpinned and `on -C 0` runs gave the same verdicts.

| ID | Verdict | Observed (unpinned / CPU 0) |
|---|---|---|
| G0-01 | PASS | `CLOCK_MONOTONIC` resolution 1 ms (both) |
| G0-02 | PASS | FIFO 40 read back as 40 |
| G0-03 | PASS | low owner effective prio NONE=10, INHERIT=40 |
| G0-04 | PASS | 50/50 pulses at 20 ms; release latency mean/max 1334/6219 us; 641/1160 us |
| G0-05 | PASS | name_attach/MsgSend/MsgReply, rtt 6 us / 4 us |
| G0-06 | PASS | TimerTimeout 30 ms: cooperative server ETIMEDOUT after ~31.5 ms; non-cooperative server not unblocked until it replied (~205 / 201 ms) |
| G0-07 | PASS | monotonic condvar 20 ms wait took 21.5 / 20.8 ms |
| G0-08 | PASS | 5 ms busy -> thread CPU 4962 / 4937 us |
| G0-09 | BLOCKED | UDP to host not attempted (needs `IRR_HOST_ADDR`/`IRR_HOST_PORT`, P3) |
| G0-10 | BLOCKED | manual: crypto, MsgRegisterEvent (P3), `.kev` in System Profiler |
| T06 | PASS | `pump_core` boundaries in the target build: boot OFF, 2001 OFF, 2000 ON, 7999 ON, 8000 OFF |
| T08 (logic) | PASS | latch on stale; duplicate/invalid do not recover; 3 distinct recover |
| T09a | PASS | FIFO readback 40,38,32,31,20,8,42 all exact |
| T09b | PASS | prio-40 timer 25/25 jobs while prio-20 thread busy; max release latency 982 / 1456 us |
| M4-STRESS | PASS | budget 50 ms -> thread CPU 50.005 / 50.002 ms, wall 50.3 / 50.4 ms |
| T25 | PASS | AB/BA cycle: one side timed out at 200 ms (ETIMEDOUT) and released, the other then acquired (~201 ms); ordered locking 2x1000 completed |

Observations relevant to the design:

* 1 ms clock resolution: 20 ms timers and the 20 ms watchdog period carry up to about 1 ms
  of quantisation; G0-04 unpinned max release latency 6.2 ms (one outlier, 2 vCPUs, no
  load) is worth re-measuring on the 1-vCPU VM.
* G0-06 confirms CP2 on this target: `TimerTimeout` on SEND/REPLY only bounds the client
  wait when the server cooperates with the unblock pulse (`_NTO_CHF_UNBLOCK`). A server
  that ignores it keeps the client blocked (205 ms here). The broker must honour unblock,
  and the safety path must not rely on it (local OFF first).

## Not covered here

T06/T08 here exercise the state machine compiled for QNX, not the integrated
`irrigation_edge` process, which still exits with code 4 at `sensor_create` (P1/P3
placeholders). A smoke run of `scripts/run_experiment.sh normal smoke` on the target
confirmed the runner lifecycle (3 processes started, exit codes and manifest recorded,
`collect_run.sh` + `analyze_run.py` produced `summary.json`); that run is kept locally
under `evidence/<run-id>/` (git-ignored) because it contains no experiment data.
