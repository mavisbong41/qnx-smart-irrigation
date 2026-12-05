# Requirement-to-test matrix

Source: `docs/spec/04_INTEGRATION_AND_TESTING.md` and `06_LECTURER_REFERENCE_MAPPING.md`.
Every row starts **NOT RUN**. Update a row only with an actual observed result and the
evidence path. Verdicts: PASS / FAIL / BLOCKED / NOT RUN. Host unit tests are noted
separately and never count as the QNX verdict.

| ID | Req | Scenario / pass condition | Lead | Verdict | Observed | Evidence path | Host unit test |
|---|---|---|---|---|---|---|---|
| G0 | env | `qnx_tests g0` probes plus manual crypto/event/trace checks | all | BLOCKED | 2026-12-05 vm1 CPU1 G0-01..08 PASS, 50/50 timer pulses, max latency 3.129 ms. G0-09/10 are manual BLOCKED rows in the program, so suite exits 1; separate System Profiler visual review, UDP and HMAC/event checks PASS. G0-10 team contract/config sign-off remains. CPU0 timer max 538.549 ms is unsuitable. | [G0 probe](../evidence/summary/pvg0-20261205/summary.json), [Profiler](../evidence/summary/pvtrace-20261205/momentics-resolution-summary.png), [acceptance](PRE_VIDEO_ACCEPTANCE.md) | |
| T01 | FR13 | Fresh clone qcc builds/deploys; target confirms three real processes/threads | all | BLOCKED | Fresh committed feature-branch clone built all QNX binaries with strict `-Werror`; host tests PASS. Actual branch deployment showed three processes and threads. Clean `main` redeploy waits for reviewed merge; ordinary deep Windows clone needs `core.longpaths=true`. | [Fresh build](../evidence/summary/pvbuild-20261205/summary.json), [paired run](../evidence/summary/pv61-20261205/summary.json) | |
| T02 | FR01 | Real periodic timer releases and pulse; nominal 100 ms, jitter recorded | P1 | PASS | 8 samples, max interval error 4.367 ms | [Target CSV](../evidence/summary/p1-qnx8-20261205/p1-results.csv) | Scheduled input fixture |
| T03 | FR01/02 | Seeded streams, ranges, median/context fixture, invalid sample rejected | P1 | PASS | Median 1500 bp, high-evaporation marker set, invalid sample preserved freshness | [Target CSV](../evidence/summary/p1-qnx8-20261205/p1-results.csv) | Seed, bounds, filter and invalid input |
| T04 | FR02 | Ring overflow policy, concurrent publish/read consistency | P1 | PASS | 3 forced overflow drops in order, 8 coherent reads per reader | [Target CSV](../evidence/summary/p1-qnx8-20261205/p1-results.csv) | Drop-oldest fixture |
| T05 | FR01/02 | Moisture stops, ambient continues, last_valid unchanged, anomaly pulse observed | P1 | PASS | 2 dropout and recovery cycles, 4 anomaly pulses, fault acknowledgment and stale flag confirmed | [Target CSV](../evidence/summary/p1-qnx8-20261205/p1-results.csv) | Fault schedule and freshness fixture |
| T06 | FR03 | Boot OFF, <=20% ON, middle retains, >=80% OFF, both boundaries | P2 | PASS | 2026-12-03 one-core target: boot OFF, 2001 OFF, 2000 ON, 7999 ON, 8000 OFF. The current integrated P1/P2/P3 normal case also observed dry ON then wet OFF. | `evidence/summary/target-20261203-singlecore/p2-results.csv`, [integrated smoke](../evidence/summary/pvsmoke-20261205/summary.json) | tests/unit/test_pump_core.c (host logic only) |
| T07 | FR04/05 | Stale latch, local safe OFF by 100 ms; task deadlines separately | P2 | PASS | Integrated CP2 resolution-stall 10/10 OFF 7.066..10.031 ms, zero watchdog misses; baseline-stall 10/10 500.553..502.325 ms and 240 misses. CP1 combined resolution 10/10 7.720..9.991 ms, zero misses; baseline 10/10 212.052..217.018 ms and 100 misses. | [CP2 trials](../evidence/summary/pv61-20261205/integrated-trials.csv), [CP1 safety](../evidence/summary/pv61-20261205/cp1-safety.json) | tests/unit/test_pump_core.c (host logic only) |
| T08 | FR05 | Three distinct fresh valid samples recover; duplicates/invalid do not; no stale ON race | P2 | PASS | Component QNX test injected duplicates/invalid and retained the latch. In all 60 integrated CP1/CP2 fault runs, recovery matched exactly three distinct valid P1 samples; 45 had invalid P1 samples before recovery, with no early pump ON. | [Component](../evidence/summary/p2ctl-20261205/attempt-02/), [integrated recovery](../evidence/summary/pv61-20261205/integrated-recovery.json) | tests/unit/test_pump_core.c (host logic only) |
| T09 | FR04 | Real FIFO priorities, condition wait, timer and preemption visible | P2 | PASS | 2026-12-03 one-core target: T09a priorities 40/38/32/31/20/8/42 read back; T09b 25/25 watchdog probe jobs with prio-20 work, maximum release latency 1630 us before and 1059 us after log-format fix; G0-07 condition wait PASS. 2026-12-05 kernel trace (root tracelogger, B-resolution-stall, 3 trials): policy FIFO at 40/38/32/30/20 in THRUNNING events, watchdog woken by its timer pulse (`MSG_RECEIVEPULSEV`), actuator/notify CONDVAR waits, and 27 watchdog releases inside the prio-20 M4 burns each dispatched within 61.0 us (preemption visible; median dispatch 9.3 us, max 836.9 us over 337 releases) | `evidence/summary/target-20261203-singlecore/`, `evidence/summary/p2trace-20261205/attempt-02/` | |
| T10 | FR06 | Native PING, sensor/pump reports, snapshot, signed response | P3 | PASS | 2026-12-04 qnxuser: authenticated PING/reports and exact 72-byte snapshot PASS after private role-connection fix | evidence/summary/p3-native-20261204/attempt-02/results/p3-results.csv | test_ipc_protocol: 187 checks PASS |
| T11 | FR07 | HMAC known vector, corruption/wrong key rejected, no state mutation | P3 | PASS | 2026-12-05 native RFC vector/tamper and wrong-role-key rejection PASS; exact authenticated 72-byte snapshot unchanged before/after the extended attack matrix | evidence/summary/p3-native-1796459770042326700/results/p3-results.csv | test_ipc_protocol: 187 checks PASS |
| T12 | FR07 | Unauthorized command, replay, old nonce/timestamp, invalid range/size/version rejected | P3 | PASS | Native original rejection cases plus 15 extended checks PASS: version/reserved flags/header length/oversize/future time, role switching/forbidden ARM, sensor/pump ranges and consistency; snapshot unchanged | evidence/summary/p3-native-1796459770042326700/results/p3-results.csv | test_ipc_protocol: 187 checks PASS |
| T13 | FR08 | Registered event delivered and received, query confirms state | P3 | PASS | Native registered event received after ACK and a subsequent authenticated snapshot query; rc=0 | evidence/summary/p3-native-20261204/attempt-02/results/p3-results.csv | |
| T14 | FR08 | Disconnect/reconnect cleanup, no stale subscription or crash | P3 | PASS | Three EDGE reconnects plus three TELEMETRY event lifecycle cycles PASS; old channels remain alive but get no stale events, replacing registration delivers exactly once, no post-close delivery | evidence/summary/p3-native-1796459770042326700/results/p3-results.csv | |
| T15 | FR08/11 | SEND/REPLY timeout, unblock, late reply, bounded cleanup; actual return codes | P3 | PASS | 2026-12-04 native controlled peer: production client SEND/REPLY return ETIMEDOUT at 30.337/30.527 ms for 30 ms timeout; shared production unblock handler preserves signal EINTR; duplicate cancel and late reply return ESRCH; authenticated follow-ups succeed, all peers exit 0 without forced kill. P3-07/load/safety integration remains separate | evidence/summary/p3-native-1796395306404708000/results/t15-cases.csv | |
| T16 | FR11/12 | Baseline low owner, high waiter, medium preemption, blocked client and deadline miss | P2/P3 | PASS | CP1 baseline 10/10: watchdog OFF 212.052..217.018 ms after onset, 100 watchdog misses; audit owner 15 ms CPU and stress 180 ms CPU validated in every trial. CP2 baseline-stall 10/10: OFF 500.553..502.325 ms, 240 watchdog misses. Trace: stopped broker and watchdog THREPLY block. | [Paired matrix](../evidence/summary/pv61-20261205/), [trace review](../evidence/summary/pvtrace-20261205/trace-review.json) | |
| T17 | FR11/12 | PI-only contention, actual inheritance/owner progress and comparison | P2/P3 | PASS | CP1 PI-only 5/5: OFF 24.343..26.459 ms, zero watchdog misses, owner max effective priority 40, medium stress begins after OFF. Trace: broker receiver THMUTEX at 40 and audit owner THRUNNING at 40. CP2 PI-only still misses 5/5 against stopped broker, 500.715..502.246 ms. | [CP1 safety](../evidence/summary/pv61-20261205/cp1-safety.json), [trace review](../evidence/summary/pvtrace-20261205/trace-review.json), [CP2](../evidence/summary/pv61-20261205/integrated-trials.csv) | |
| T18 | FR11/12 | IPC-only local safety, bounded IPC, remaining contention | P2/P3 | PASS | CP1 IPC-only 5/5: OFF 8.858..9.928 ms, zero watchdog misses; explicit diagnostic IPC still timed out around 31 ms under contention and audit max remained 10. CP2 IPC-only 5/5 OFF 8.493..10.018 ms, zero misses. | [CP1 safety](../evidence/summary/pv61-20261205/cp1-safety.json), [CP2](../evidence/summary/pv61-20261205/integrated-trials.csv), local paired raw archive (digest in summary) | |
| T19 | FR12 | Combined resolution under identical fault/stress, safe OFF within target; disclose other misses | all | PASS | CP1 combined resolution 10/10 OFF 7.720..9.991 ms, zero watchdog misses; CP2 resolution-stall 10/10 OFF 7.066..10.031 ms, zero misses. Baselines reproduced unsafe misses. All 30 CP1 and 31 CP2 integrated trials passed their stated criteria; trace and telemetry cross-check PASS. | [Acceptance](PRE_VIDEO_ACCEPTANCE.md), [paired matrix](../evidence/summary/pv61-20261205/summary.json), [trace](../evidence/summary/pvtrace-20261205/trace-review.json) | |
| T20 | FR09 | Real UDP display, gaps, host outage/reconnect, no safety impact | P3 | PASS | Actual integrated host receiver paused about 1.2 s and resumed; target sent 140 packets in each 10-trial CP2 main group, with two received gaps in resolution and zero malformed/inconsistent packets. Local resolution OFF stayed <=10.031 ms. Earlier component outage/rebind showed four gaps. | [Integrity](../evidence/summary/pv61-20261205/integrity-comparison.json), [paired summary](../evidence/summary/pv61-20261205/summary.json), [component](../evidence/summary/p3-telemetry-1796458476239583700/summary.json) | 14 Python host tests and 20 C formatter checks PASS |
| T21 | FR04/14 | Broker dies/stalls while pump ON; resolution OFF on stale, no late ON | P2/P3 | PASS | Integrated P1/P2/P3 resolution-stall 10/10 OFF <=10.031 ms, zero watchdog misses; separate broker-kill integrated smoke OFF <=10.1 ms. No ON between onset and OFF. | [Paired](../evidence/summary/pv61-20261205/integrated-trials.csv), [earlier kill](../evidence/summary/pvsmoke-20261205/summary.json) | |
| T22 | FR10 | GenAI on actual run evidence, labeled analysis, no control | P3 | PASS | Real local model calls on actual captured facts retained, no control API; schema/fact-value/number checks plus targeted pump-state contradiction checks. Earlier incorrect prose is retained and flagged by v2 review; final Qwen response/reference check passes, with human qualitative review still required | evidence/summary/p3-telemetry-1796458476239583700/genai-qwen3-attempt-02/analysis.json | Unsupported values, pump wording, unknown deadline assertion and model unavailability tested |
| T23 | FR14 | Repeated start/stop, cleanup, no unbounded worker or silent log loss | all | PASS | 61 fresh integrated QNX trials: all telemetry exits 0, CP1 edge/broker/telemetry RUN_END present with zero edge log drops, CP2 edge health/log checks PASS, process-after list has no irrigation app. Local target deployment cleaned. | [Paired summary](../evidence/summary/pv61-20261205/summary.json), local paired raw archive (digest in summary) | |
| T24 | FR12/13 | Re-run paired matrix from clean main; .kev and CSV agree | all | NOT RUN | Paired branch matrix and representative kernel/CSV correlation PASS. Clean `main` re-run requires reviewed merge; do not claim this branch run is main. | [Branch acceptance](PRE_VIDEO_ACCEPTANCE.md) | |
| T25 | supp. | Isolated bounded lock-cycle diagnostic, timed acquisition, then consistent lock order | P2/P3 | PASS | 2026-12-03 one-core target child: B->A timed out after 201199 us and released, A->B acquired after 201233 us; ordered A->B 2x1000 completed | `evidence/summary/target-20261203-singlecore/p2-console.txt` | |

Integration-fix smoke evidence (2026-12-05): see
`docs/design/integration_fixes.md`. Real P1/P2/P3 CP2 cases pass 9/9; the targeted
CP1 adapter passes one trial in each mode; stale-latch and shutdown pump-state
alignment pass with 83 APPLICATION packets. Native P3 passes 10/10 plus all 16
standalone contention/cancellation cases. A fresh combined run from committed
source (`evidence/summary/p3-integration-fix-1796465458870709900/`) repeats
the CP2 9/9 and CP1 4/4 functional results with 218 real APPLICATION packets,
zero invalid packets/drops, and pump alignment PASS. Those earlier smoke runs
did not close repeated full-system timing/trace gates; the later 61-trial
paired matrix and representative zero-drop traces above provide that evidence.
Task misses in baseline trials remain disclosed. Prior bad-state and timing
failures are retained as historical evidence.

Data-integrity comparison (06 mapping, item 1) is recorded in the
[paired-run integrity report](../evidence/summary/pv61-20261205/integrity-comparison.json).
It counts target sends and host receptions, sequence gaps, malformed or
inconsistent packets, and storage drops by mode. The host receiver pause
produced two CP2 resolution receive gaps; no malformed or inconsistent
packets were observed. Native P3 rejection/no-state-mutation tests cover
invalid IPC messages separately; these paired trials did not inject attacks.

## P3 component diagnostic (separate from full T16–19 safety acceptance)

| ID | Verdict | Observed | Evidence |
|---|---|---|---|
| P3-07 | PASS (native component) | 2026-12-04: 3 contention + 1 real-broker cancellation trial per mode, 16 PASS. Same 15 ms audit / 180 ms stress CPU demand, CPU 0 affinity readback; server MUTEX and client REPLY observed. NONE audit priority 10, INHERIT boosts to 40. Median IPC ms: baseline 199.849, pi_only 17.994, ipc_only 200.037, resolution 17.491. Fixed-mode safety ACK bypasses audit hold; pump-OFF not tested. | evidence/summary/p3-native-1796398871065890900/contention-summary.json |

Separate traced run: real trace decoding/state presence PASS in all four modes,
but `ipc_only` cancellation trial audit CPU was 26.439 ms versus 15 ms target
and exceeded the declared +5 ms tolerance. Its analysis remains FAIL; do not
merge it into the untraced PASS sample. See
`evidence/summary/p3-native-1796398592436971500/contention-summary.json` and
`trace-verification.json`. Those component traces did not establish the
full-system verdict; later integrated T16–19 trials are reported above.

Latest gated-capture run `evidence/summary/p3-native-1796399244203901400/`:
8 application + 16 diagnostic cases PASS, contention analysis PASS, four real
trace verifications PASS and test-key fragment scan PASS. Tracing starts after
key loading. Median IPC ms: baseline 202.974, pi_only 18.360, ipc_only 201.358,
resolution 18.434. Early sensitive raw traces were removed; their non-secret
observations and failure record remain, and are not merged with this run.
This component diagnostic is separate from the later integrated T16–19 verdicts.
