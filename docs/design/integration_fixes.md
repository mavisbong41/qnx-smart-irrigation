# P1/P2/P3 integration fixes — 2026-12-05

Team main `6d46137` was merged locally into Member C's branch in merge commit
`b71da39`. The three conflicts in Makefile/G0_CHECKLIST/TEST_MATRIX were resolved
by retaining both owners' targets and evidence-backed status rows. No teammate
branch or uncommitted teammate file was overwritten. The subsequent source fixes
were committed separately and verified in a new combined QNX run.

## Pump state and advisory event ordering

The original real-edge review is retained at
`evidence/summary/p3-team-integration-1796462605916433900/`. Fixed-mode local OFF
was successful, but the background worker discarded the captured pump snapshot
when sending SAFETY_STOP_REQUEST. The broker therefore legitimately retained an
old ON report. The original capture has seven disagreeing packets in three runs;
five fall outside the regression checker's explicit 100 ms monitoring grace.

The targeted P2 notification-worker fix sends the actual captured PUMP_REPORT
before the safety request, and remembers only successfully acknowledged pump
sequences. Idle worker releases retry the latest unsent local snapshot after a
timeout. Snapshot copying ends before IPC begins. Queued older snapshots never
roll the broker backward. The watchdog still switches OFF locally without IPC.
The broker also sends registered advisory events after accepted changed pump
reports, so telemetry queries the already committed state. A safety ACK alone
never fabricates OFF, and a broker outage still displays unknown data.

`scripts/check_telemetry_state.py` compares immutable packets with actual edge
latch-to-recovery intervals. The 100 ms monitoring propagation allowance is
separate from the 100 ms local shutdown target; it is not used to calculate
safety latency. Successful-but-incorrect state fails; unknown snapshots are
counted without claiming that OFF was observed. The worker also drains a captured
OFF/SHUTDOWN report before it joins, so a clean edge exit does not leave ON cached.
The checker covers this final transition when telemetry can still observe it.
Five synthetic checker tests cover the original defect, correct recovery,
propagation delay, unknown data and shutdown state (11 analysis tests total).

## CP1 connection, lifecycle and readiness

`IRR_CP1_HARNESS=1` explicitly starts P2's stress worker and harness inside P3's
telemetry process, only in test modes. The adapter attaches to the private
`gate_chid` in the broker's per-run metadata, rather than sending release pulses
to the named request receiver. Fixed modes use a separate priority-40 bounded
TEST snapshot probe; baseline/pi_only use the real watchdog safety request.
The priority-42 gate listener starts the real P2 stress worker, releases the
audit gate and wakes the verdict condition. Completion checks actual stress CPU
work and the probe result. All workers are stopped/joined before logs/clients
are destroyed. CP1 must not share the named test channel with CP2's m4_load.

The CP1 runner uses fresh brokers and run IDs ending in `-t01`. This matches
P1's parsed fault trial index to the broker's first ARM index. A first attempt
without this suffix failed honestly; its logs are preserved.

A second attempt exposed a late timer wake: LOCK_ATTEMPT preceded LOCK_HELD in
pi_only. The audit worker now acquires after ARM is acknowledged and announces
actual readiness immediately, then waits on the existing bounded release gate.
It does no busy waiting before the request, and both audit/stress CPU budgets
remain 15 ms/180 ms in every mode. This changes gate staging, not the wire API
or the stale/safety thresholds. Earlier timing results retain their original
source hashes and are not relabeled as runs of the new source.

## Actual results and retained attempts

| Evidence directory under evidence/summary | Observation |
|---|---|
| p3-integration-fix-1796463639289699300 | Native P3 10/10 PASS, pump alignment PASS; four CP1 runs FAIL because P1 fault trial 0 did not match broker ARM 1. Target cleaned. |
| p3-integration-fix-1796463764825206100 | Native P3 10/10 PASS; nine CP2 safety smoke scenarios PASS; 214 APPLICATION packets, zero invalid; pump alignment PASS. Overall FAIL because CP1 pi_only hit late LOCK_HELD; other three CP1 modes passed. Target cleaned. |
| p3-integration-fix-1796463988295768900 | Final CP1 functional smoke PASS in four modes; native P3 10/10 PASS; 80 APPLICATION packets, zero invalid; all four telemetry exits 0; pump alignment PASS. Target cleaned. |
| p3-integration-fix-1796464586476279200 | Shutdown-report extension: four CP1 modes PASS, native P3 10/10 PASS; 83 APPLICATION packets, zero invalid; all four actual latches and all four final OFF/SHUTDOWN reports observed. Extended pump alignment PASS. Target cleaned. |
| p3-native-1796464124050056200 | Native P3 10/10 PASS, standalone diagnostic FAIL on brittle fixed-delay state samples; preserved and target retired. |
| p3-native-1796464369003581100 | After explicit scheduling coordination, all 12 ordinary contention cases PASS; two cancellation cases exceed unchanged 100 ms bound (111.019/116.461 ms). Overall FAIL; target retired. |
| p3-native-1796464702599746700 | Final shorter cancellation slices: native P3 10/10, all 12 contention + 4 cancellation cases PASS, independent analysis PASS, target cleanup PASS. |
| p3-integration-fix-1796465458870709900 | Fresh combined run from committed source: native P3 10/10, nine CP2 scenarios PASS, four CP1 modes PASS, 218 APPLICATION packets with zero invalid/drops, pump alignment PASS, all 13 telemetry exits 0, target cleanup PASS. |

Final CP1 run, one trial per mode (observations, not WCET):

| Mode | Actual stale-onset to OFF | Audit maximum priority | Observed order / probe |
|---|---:|---:|---|
| baseline | 234.828 ms | 10 | medium work ends before audit CPU work starts; expected safety miss |
| pi_only | 46.644 ms | 40 | audit finishes before medium work starts |
| ipc_only | 11.426 ms | 10 | medium first; bounded diagnostic ETIMEDOUT in 32.622 ms |
| resolution | 2.286 ms | 40 | audit first; authenticated 72-byte diagnostic reply in 15.842 ms |

All final audit rows report generation 1, rc 0 and approximately 15.00 ms CPU;
all stress jobs complete approximately 180 ms CPU. These are actual P2 stress
workers, not the standalone P3 diagnostic substituting for the production worker.
No .kev was captured in these smoke runs, so logs/priority readback do not close
the required trace review gate.

**Timing is still not fully accepted.** The two-CPU vm1 image is unchanged. The
test shell uses `on -C0`; RT-thread verification reads back actual CPU-0 masks
under IRR_P3_REQUIRE_CPU0=1, which is absent from ordinary runs. On this setup the
final CP1 runs still record watchdog misses 161/149/158/156 and actuator misses
3/2/3/1 (baseline/pi_only/ipc_only/resolution). Those include skipped releases,
not just completed jobs marked MISS. The preceding full CP2 smoke run also has
watchdog misses, despite all safe-OFF criteria passing. Their cause is not
established; no timing guarantee or telemetry noninterference proof is claimed.

The final CP2 functional checks occurred before the last ARM-staging adjustment;
CP2 does not arm the audit gate. The subsequent targeted CP1/native regression
covers that changed path. A full clean-main repeated matrix and trace review
remain necessary before submission.

The later shutdown extension records watchdog misses 163/151/157/156 and actuator
misses 1/1/4/0 across its four modes. These are disclosed alongside the earlier
counts, not replaced with a favorable subset. The final standalone regression
uses 1 ms mutex-wait slices while preserving real PI waits, the 30 ms client
timeout and existing 100 ms cancellation assertion. Observed cancellation ms:
baseline 82.385, pi_only 90.273, ipc_only 56.350, resolution 86.334. Thus it passes
the declared diagnostic allowance, but does not establish a 30 ms wall-time
guarantee. All earlier failed attempts remain unchanged. The native coordinator
now lets receiver/owner reach their real waits by briefly lowering its own
priority; after gate release it yields to the equal-priority listener before
sampling real READY workers. No synthetic thread states replace failed samples.

The fresh combined run after separate source commits passed its functional
checks, including all four CP1 modes and all nine CP2 scenarios. Its CP2
watchdog-miss counts were 158/152/155/150/154/144/167/150/152 across the nine
cases. Host pump alignment observed OFF latches where a valid broker snapshot
was available; broker-stall/kill intervals were treated as unknown rather than
invented OFF observations. All four CP1 final OFF/SHUTDOWN reports were observed.
These smoke results do not resolve the task timing or profiler-trace gate.

The final local dashboard at http://127.0.0.1:8013 replays the 83-packet APPLICATION
capture and displays the latest separately measured P3 diagnostic comparison.
It is explicitly REPLAY, not a claim that the stopped VM applications remain live.
The 14 host-dashboard tests and 11 analysis tests pass. A fresh combined MinGW C
host build still fails in the Windows linker (`ld returned 5 exit status`); its
output is retained instead of presenting old binaries as a new passing build.
Strict QNX cross-builds and the actual native checks above succeeded.

## Reproduction and review

From this Windows checkout with installed SDP/MinGW and vm1 running:

```powershell
python host/run_team_integration.py
python host/run_team_integration.py --cp1-only
python -m unittest discover -s tests/unit -p "test_*.py"
python -m unittest discover -s tests/host
```

The runner strict-cross-builds all targets, uses app-local SDK libraries,
executes as qnxuser via the existing development qconn service, records actual
UDP/cutoffs/process exits/source hashes and cleans only its own target directory.
The fixed lab addresses are 192.168.56.101/192.168.56.1 and UDP 43144; the shared
config is not changed to assume all team machines use this network.

Member B should review the targeted control/harness changes and all members
should review shared build/header-comment/RT-test changes for coursework handoff.
No API signatures or v1 payload shapes changed. Codex implemented and tested
these integration fixes at Member C's request; personal review/authorship and
unperformed coursework are not invented.
