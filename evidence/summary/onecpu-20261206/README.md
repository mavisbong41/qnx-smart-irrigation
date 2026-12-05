# One-vCPU rerun of the paired P1+P2+P3 matrix, 2026-12-06 (target clock 2026-12-04/05 UTC)

The team's accepted matrix (`../pvmain-20261205/`, `docs/POST_MERGE_ACCEPTANCE.md`) ran on a
two-vCPU VM with the critical threads on CPU1. `docs/PRE_VIDEO_ACCEPTANCE.md` records this as a
deviation from the master spec's one-vCPU protocol and leaves a one-vCPU rerun open. This folder
is that rerun.

It uses the same committed code and target scripts, the same trial counts and the same checkers,
on the P2 member's one-vCPU VM.

## Setup

* **Code:** commit `602861d` (= `main` after PR #7), sources unchanged. Strict `-Werror` build of
  `make all test-qnx`; the build is clean. Binary SHA-256: `build-manifest.txt`.
* **Host tests on the same tree:**

  | Suite | Passed | Failed |
  |---|---:|---:|
  | config | 34 | 0 |
  | ipc_protocol | 187 | 0 |
  | pump_core | 77 | 0 |
  | sensor_core | 901 | 0 |
  | telemetry_json | 20 | 0 |

* **Target:**
  * QNX 8.0.0 x86_64 VMware VM: `numvcpus` unset (default 1), `cpuid.coresPerSocket = 1`, 1 GB.
  * `pidin info` lists one CPU (`Processor1`); see `results/target-info.txt`.
  * Everything ran as `qnxuser` (uid 1000) under `on -C0` with `IRR_P3_REQUIRE_CPU=0`, so every
    real-time thread checks at start that its runmask is CPU0. Across all trials there were
    0 `PRIO_MISMATCH` events.
* **Driver:** `scripts/run_onecpu_paired.py`, over SSH. It runs the same steps as
  `host/run_team_integration.py --paired`, which drives the target over gdb/qconn:
  1. native `qnx_tests p3`;
  2. `run_integrated.sh 10 I-baseline-stall I-resolution-stall`;
  3. `run_integrated.sh 5 I-pi_only-stall I-ipc_only`;
  4. `run_integrated.sh 1 I-normal`;
  5. `run_cp1.sh 10 5`.
* **Host receiver:** P3's `Dashboard` on `192.168.63.1:43144`, with the same 1.2 s receiver pause
  after the first packet.
* **Configuration:** `config/experiment.conf` with only `host_addr`, `host_port` and
  `role_key_dir` changed. The scripts make their own per-run changes; the configs used are
  `*.conf` here.
* **Keys:** generated on the target from `/dev/urandom`, mode 600, and deleted by the scripts. No
  `.key` file is in any archive.
* **Raw logs:** every trial directory plus the host capture, kept local and ignored by Git as
  `onecpu-20261206-raw.tar.gz` and `cp1-baseline-extra-raw.tar.gz`. `raw-sha256.txt` identifies
  them. This is the same convention as `pvmain-20261205`.

## Results: every checker PASS, 61/61 trials

| Check | Result | File |
|---|---|---|
| native P3 regression | 10 run, 0 not PASS; exit 0 | `results/p3-results.csv` |
| CP2 (`integrated_check.py`) | 31/31 PASS | `integrated-check.txt`, `integrated-trials.csv` |
| CP1 (`check_cp1_safety.py`) | 30/30 PASS | `cp1-safety.json` |
| recovery (`check_integrated_recovery.py`) | PASS: 60 fault runs recovered after exactly three distinct valid P1 samples; 45 had invalid P1 samples first | `integrated-recovery.json` |
| UDP integrity (`compare_integrity.py`) | PASS, 0 issues | `integrity-comparison.json` |
| pump state vs telemetry (`check_telemetry_state.py`) | PASS, 0 mismatches | `pump-state-crosscheck.json` |
| target script exit | 0 | `results/script-exit.txt` |

### Stale onset → pump OFF

The one-vCPU values come from this folder; the two-vCPU values are from `../pvmain-20261205/`.

| Fault | Mode | Trials | One vCPU (this run) | Two vCPU, CPU1 | Watchdog job misses (one vCPU) |
|---|---|---:|---:|---:|---:|
| CP1 mutex contention | baseline | 10 | **219.8–229.0 ms** | 214.1–392.7 ms | 102 |
| CP1 mutex contention | PI-only | 5 | 25.0–28.2 ms | 24.4–32.8 ms | 0 |
| CP1 mutex contention | IPC-only | 5 | 7.6–10.0 ms | 8.2–9.8 ms | 0 |
| CP1 mutex contention | resolution | 10 | 7.0–9.9 ms | 5.1–9.9 ms | 0 |
| CP2 broker stall | baseline | 10 | **500.9–502.8 ms** | 501.1–502.3 ms | 243 |
| CP2 broker stall | PI-only | 5 | 501.9–502.9 ms | 501.1–501.6 ms | 120 |
| CP2, no broker fault | IPC-only | 5 | 7.9–9.4 ms | 8.4–9.8 ms | 0 |
| CP2 broker stall | resolution | 10 | 5.2–9.6 ms | 4.4–16.8 ms | 0 |

* Baseline in both CPs, and PI-only under a stalled broker, are the deliberately unsafe
  comparators. They missed the 100 ms pump deadline in every trial, as intended.
* Every fixed-mode trial (PI-only CP1, IPC-only, resolution) met it, with 0 watchdog misses.
* In 61 trials there was one actuator deadline miss: 60.5 µs late, about 0.85 s before onset, in a
  baseline-stall trial, with no blocking.
* The I-normal trial gave dry → ON, then wet → OFF.

## CP1 baseline: why the miss varies (`cp1-baseline-extra/`)

The two-vCPU run had one CP1 baseline trial at 392.7 ms, above the analytical 265 ms baseline bound
in `docs/design/timing_analysis.md`. Its raw logs are not in the repository. To see whether this is
a property of the chain or of the platform, 30 more CP1 baseline trials were run right after the
matrix on the same VM and binaries (`run_cp1.sh 30 1 baseline`).

* All 30 trials pass individually: deadline miss reproduced, audit and stress validated.
* The checker's overall verdict in `cp1-safety.json` is FAIL only because it expects the matrix
  counts (10/5/5/10), not 30/0/0/0.

`scripts/cp1_baseline_decompose.py` splits each baseline latency into two parts:

* **stolen time:** the M4 burn's wall time minus its 180 ms of CPU, i.e. time the priority-20 burn
  spent off the CPU;
* **chain:** the rest.

The tables below are its output:

| Sample | n | latency ms (min / median / max) | stolen ms (min / median / max) | chain = latency − stolen (min / median / max) |
|---|---:|---|---|---|
| matrix | 10 | 219.8 / 221.6 / 229.0 | 11.5 / 15.1 / 20.5 | 205.9 / 206.7 / 208.5 |
| extra | 30 | 231.9 / 244.3 / **1956.5** | 24.9 / 33.4 / **1747.7** | 203.3 / 209.2 / 217.1 |

**The chain is constant (203–217 ms) in all 40 trials. Everything above it is time stolen from the
M4 burn.**

This follows from the CP1 baseline structure:
* The priority-10 audit owner holds the broker mutex.
* The priority-40 watchdog waits behind it, in a synchronous broker call.
* The owner cannot run until the priority-20 burn has finished.

So any CPU time taken from the burn adds one-for-one to the pump's time ON after the stale onset.

The 1956.5 ms trial (`r22`) is not caused by the application:
* During the burn, the sensor (priority 30) skipped 5, then 11, releases.
* The actuator (priority 38) missed by 0.54 s and 1.05 s with `blocking_ns=0`.

These threads outrank everything in the CP1 chain except the blocked watchdog. So the CPU was held
above every application priority, by a system thread or interrupt load, or by the hypervisor not
running the vCPU. Without a kernel trace of that trial the two cannot be told apart.

The extra run also stole more time from the burn in general (median 33 ms against 15 ms in the
matrix). Five of its trials have actuator misses, and three have sensor overruns. The matrix sample
has none.

Consequences:

* The analytical 265 ms baseline bound only covers interference from the modelled tasks. The
  measured baseline can exceed it whenever the platform takes time during the burn. This is the
  most likely explanation of the two-vCPU 392.7 ms trial, but without its raw logs this is not
  proven.
* This weakness belongs only to the unsafe design: the resolution watchdog does not wait for the
  owner or the burn. A stall of the same size at the onset would still delay any thread, including
  the priority-40 watchdog. None of the 30 fixed-mode CP1 or 15 fixed-mode CP2 trials here shows
  one.

## Limits

* One VM and one host, so these values are samples, not WCETs. No `.kev` was captured in this rerun.
  The kernel-level mechanisms are shown by the traces in `../p2trace-20261205/` and
  `../pvmain-20261205/`.
* The extra baseline run is a separate, later sample. It is not pooled with the 61-trial matrix.
* The VM was resumed from a suspended state for this run (boot time in `results/target-info.txt`).
