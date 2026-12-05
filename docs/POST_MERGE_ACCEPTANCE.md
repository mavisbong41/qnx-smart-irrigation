# Post-merge QNX acceptance — 2026-12-05

This records the fresh `main` clone at commit `5a8e70c` (merge of PR #6),
tested on QNX 8.0 x86_64 vm1. The clone was made at a short Windows path
with `core.longpaths=true`. Its tracked QNX shell scripts checked out as LF.
The real P1 sensor, P2 controller/stress and P3 broker/telemetry ran together.
Critical threads requested CPU1 on a two-vCPU VM. The one-vCPU protocol
deviation remains as described in [the earlier acceptance](PRE_VIDEO_ACCEPTANCE.md).
A later one-vCPU rerun of the same matrix passed 61/61
([onecpu-20261206](../evidence/summary/onecpu-20261206/README.md)).

## Build and test result

- A fresh `main` clone built all QNX binaries and target tests. A forced
  `-Werror` rebuild passed [with its saved console](../evidence/summary/pvmain-20261205/paired-strict-build-console.txt).
- Host tests passed 34 config, 187 IPC, 77 pump, 901 sensor and 20 telemetry
  JSON checks; 11 Python tests passed. [Console](../evidence/summary/pvmain-20261205/host-tests-console.txt).
- Native P3 regression passed its ten recorded cases, including HMAC,
  rejection/no-state-mutation, event delivery, reconnect and T15 timeout/
  cancellation. [Target CSV](../evidence/summary/pvmain-20261205/paired-native-p3-results.csv).
- The 61-trial paired integration runner returned `PASS`, pump-state alignment
  returned `PASS`, and all 61 telemetry processes exited 0. [Runner summary](../evidence/summary/pvmain-20261205/paired-summary.json),
  [manifest](../evidence/summary/pvmain-20261205/paired-manifest.json).

## Untraced paired trials

Stale onset to pump OFF was measured on the target. All 60 fault trials met
their declared mode-specific safety criteria; the normal case observed dry ON
then wet OFF. Baseline and broker-stalled PI-only modes are deliberately unsafe
comparators. The fixed CP1/CP2 modes had zero **pump shutdown** deadline misses.

| Fault | Mode | Passed | OFF range | Watchdog job misses |
|---|---|---:|---:|---:|
| CP1 mutex contention | baseline | 10/10 | 214.107–392.661 ms | 120 |
| CP1 mutex contention | PI-only | 5/5 pump safety | 24.432–32.824 ms | 5 in one trial |
| CP1 mutex contention | IPC-only | 5/5 | 8.200–9.820 ms | 0 |
| CP1 mutex contention | resolution | 10/10 | 5.130–9.863 ms | 0 |
| CP2 broker stall | baseline | 10/10 | 501.050–502.273 ms | 240 |
| CP2 broker stall | PI-only | 5/5 | 501.091–501.630 ms | 120 |
| CP2 no broker fault | IPC-only | 5/5 | 8.363–9.800 ms | 0 |
| CP2 broker stall | resolution | 10/10 | 4.386–16.792 ms | 2 in one trial |

[Trial CSV](../evidence/summary/pvmain-20261205/paired-integrated-trials.csv)
and [CP1 safety report](../evidence/summary/pvmain-20261205/paired-cp1-safety.json)
retain every trial. The two CP2 resolution watchdog misses were skipped timer
releases about one second before stale detection; the pump still switched OFF
within 16.792 ms after stale onset. In the one CP1 PI-only trial with five
watchdog misses, four were skipped releases before stale detection; one job
finished 6.754 ms after its 20 ms job deadline while waiting 17.037 ms for
broker IPC. Its pump shut OFF 32.824 ms after stale onset, within the separate
100 ms shutdown deadline. The original checker reported this trial as FAIL
because it required zero job misses in every fixed mode. Its
[original output](../evidence/summary/pvmain-20261205/paired-cp1-safety-strict-before-correction.json)
is retained. The corrected checker separates task and pump deadlines as
required by the [master specification](spec/00_MASTER_SPEC.md); it does not
remove the trial or its five misses.

The host received 1,093 genuine `APPLICATION` packets, including 253 events,
with zero invalid, unexpected-source or storage-drop counts. The intentional
receiver pause produced two missing CP2 resolution receptions relative to
target send logs. [Integrity report](../evidence/summary/pvmain-20261205/paired-integrity-comparison.json).
All 60 fault trials recovered after exactly three distinct valid P1 samples;
45 had invalid P1 samples before recovery, with no early pump ON.
[Recovery report](../evidence/summary/pvmain-20261205/paired-integrated-recovery.json).
No irrigation process remained in the [target process list](../evidence/summary/pvmain-20261205/paired-processes-after.txt).

## Representative kernel traces

Three additional 8-second QNX traces from this `main` commit passed
[the trace review](../evidence/summary/pvmain-20261205/trace-review.json):
baseline watchdog `THREPLY` blocked on the broker, resolution watchdog not
`THREPLY` blocked, and PI-only broker receiver `THMUTEX` wait with the audit
owner running at inherited priority 40. Every observed watchdog `THRUNNING`
transition was on CPU1. Each trace had zero dropped kernel events and exited
normally. [Trace summary and SHA-256 values](../evidence/summary/pvmain-20261205/trace-summary.json).
The traced application CSVs independently passed the integrated checker:
CP2 baseline OFF 501.111 ms and resolution OFF 9.874 ms.
[Traced CSV](../evidence/summary/pvmain-20261205/trace-integrated-trials.csv).
These traced trials are separate from the untraced 61-trial timing sample.

Raw trial files remain local in ignored
`evidence/raw-runs/pvmain-20261205-paired.tar.gz`, identified by
[this digest](../evidence/summary/pvmain-20261205/paired-raw-sha256.txt).
The three real `.kev` files remain local under ignored
`evidence/raw-traces/pvmain-20261205/`; their hashes match the trace summary.
The `.kev` key-fragment scan covered bootstrap keys only, so review raw
traces before adding them to the final submission ZIP.

## Failed attempt retained

The first merged-`main` run at `279cfd6` passed all 31 CP2 cases but CP1
produced no trials: QNX `ksh` rejected the CRLF script from a Windows clone.
PR #6 added LF checkout/upload handling and fixed QNX `ksh` behavior with
empty positional arguments. A four-mode CP1 VM smoke then passed before this
fresh `main` rerun. The failed attempt remains in a separate local clone as
diagnostic evidence; it is not included in the accepted 61-trial sample.

The implementation is runnable on this tested VM. The team still needs its
three-owner contract/config sign-off, agreement on the two-vCPU deviation,
and authentic report/video/ZIP review. These measurements are VM samples,
not proven WCET bounds.
