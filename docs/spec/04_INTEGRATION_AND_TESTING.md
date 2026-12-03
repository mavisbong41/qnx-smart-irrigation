# Module 4 — integration, experiments and test acceptance

All three own Module 4; P1 fault injection, P2 stress/runner/timing, P3 telemetry/host/GenAI. Shared integration scripts/tests reviewed jointly. No separate fourth person and no optional reduced version. Host simulation/unit tests are valuable but never replace target evidence.

## G0–G4 gates
- G0 environment + contract: master prerequisites; real native probes and public headers, agreed config; build skeleton clearly unimplemented. Every owner reviews contract.
- G1 individual: complete P files with unit + target tests; peer review and Git commits; individual paper notes.
- G2 integration: fresh clone main, cross-build all, deploy three binaries, start broker/edge/telemetry, confirm native process/thread list and shared data. Test normal pump cycles, sensor context/noise, authenticated telemetry, actual event delivery, host loss, recovery and clean shutdown.
- G3 experiments: reproduce both interacting CPs and compare resolution using raw QNX evidence; execute matrix below; review traces and timing; do not mark complete if baseline isn't actually reproduced or resolution fails.
- G4 release: all rubric rows evidenced, final code ZIP, actual .kev, report, video, reflections and individual forum. No fictitious results. Fix failures and re-run; preserve prior failures and explanations.

## Reproducible main experiment
Use same commit, build options, SDP version, VM config, one vCPU, QNX timer settings, deterministic seed and input, stale threshold, D, stress CPU work, audit CPU work. Start host, broker, edge, telemetry. Wait until PUMP_ON and valid sample. At planned fault time P1 stops moisture updates; harness captures last_valid timestamp and computes stale onset. Prepare real low-priority broker lock just before watchdog release crossing onset; use bounded synchronization signals/atomic flags and log actual lock acquired, watchdog request and server lock wait, then release medium load. A high-priority coordinator may briefly signal gates but must block promptly and not donate priority to low owner. Adjust offsets in calibration, not after seeing recorded results. No `sleep` as substitute for medium CPU work; timers/sleeps are permitted for release orchestration. Busy work measured by actual thread CPU clock, finite; don't fake scheduler events. Confirm trace shows lock held before high request and medium runnable while owner READY. In fixed modes local OFF may precede broker request; use independent scripted synchronous contention subtest to show PI effect rather than forcing unsafe safety path again.
A finite external run timeout prevents hung baseline. If timeout/no shutdown, count missed safety deadline and report right-censored shutdown latency (not zero); classify harness failures separately. Keep all attempted runs and exclusions with reasons.

| Mode | Broker test mutex | Emergency action | IPC |
|---|---|---|---|
| normal | INHERIT | local OFF | bounded |
| baseline | NONE | deliberately wait for broker then OFF | safety request unbounded until harness cutoff |
| pi_only | INHERIT | same baseline dependency | same safety request, for isolating PI |
| ipc_only | NONE | local OFF first | bounded/decoupled |
| resolution | INHERIT | local OFF first | bounded/decoupled |

Main paired comparison baseline vs resolution mandatory; both auxiliary modes retained as project acceptance for causal attribution. Same physical-model fault, work budgets and deadlines in all four. Separate normal run without injected failure; separate contention probe using same high-priority diagnostic client and same lock work across NONE/INHERIT, keeping safety independent. In baseline vs pi_only expect CP1 and CP2 reduction; in ipc_only vs resolution expect local safety preserved regardless of IPC and PI benefit in contention probe. Expectations are not results.

## Metrics and evidence
For each fault run: last_valid, planned/actual injection, stale_onset=last_valid+350ms, detected, pump_off, shutdown_latency=off-stale_onset; if already off before stale scenario, mark invalid for main CP experiment. Injection-to-off and detection-to-off reported separately. Miss if OFF absent by onset+100 ms or later than it. Jobs: R=finish-release; C=thread CPU delta; jitter=actual release minus intended release; miss if finish>absolute_deadline or job not finished by deadline (track once); mutex wait = acquired minus attempt; IPC wall wait = return minus send; distinguish SEND vs REPLY in trace. Use actual QNX monotonic timestamps, not host/network time. Report count, median, p95 (nearest-rank), max, missing/excluded, misses and rates; no claim of proven WCET. 
Project chosen minimum: 10 valid trials per baseline and resolution, 5 per auxiliary mode, normal/fault/security cases separately. Preserve every attempted trial and invalid reason; no cherry-picking. If any resolution safety miss remains, investigate and honestly report. Zero observed misses is not universal guarantee.
Capture actual `.kev` for representative valid baseline and resolution and diagnostic PI runs, plus timestamp logs every run; use QNX System Profiler or `tracelogger` with instrumented kernel; open and verify trace contents. Capture scheduling, thread states, priority changes, IPC send/receive/reply and mutex blocking; add application markers if supported. Do not run IDE trace and tracelogger simultaneously. `pidin` output and screenshots supporting evidence. Record dropped events/logs, tracing overhead; separate traced and untraced runs if overhead changes conclusions. Include real trace files in final ZIP.

## Test matrix (expected criteria, all initially NOT RUN)
| ID | Requirement | Scenario and pass condition | Lead |
|---|---|---|---|
| T01 | FR13 | Fresh clone qcc builds and deploys; target uname/pidin confirms 3 processes, real threads | all |
| T02 | FR01 | Real periodic timer releases and pulse; nominal 100ms, record jitter | P1 |
| T03 | FR01/02 | Seeded streams, ranges, median/context fixture, invalid sample rejected | P1 |
| T04 | FR02 | Ring overflow policy, concurrent publish/read consistency, no timestamp corruption | P1 |
| T05 | FR01/02 | Moisture stops, ambient continues, last_valid unchanged, anomaly pulse observed | P1 |
| T06 | FR03 | Boot OFF, <=20 ON, middle retains, >=80 OFF, both boundary tests | P2 |
| T07 | FR04/05 | Stale latch, local safe OFF by 100ms after onset; measure task deadlines separately | P2 |
| T08 | FR05 | Three distinct fresh valid samples, duplicates/invalid do not recover; no stale ON race | P2 |
| T09 | FR04 | Real FIFO priorities/condition wait, timer and preemption visible | P2 |
| T10 | FR06 | Native PING, sensor/pump reports, snapshot, signed response | P3 |
| T11 | FR07 | HMAC known vector, corruption/wrong key rejected, no state mutation | P3 |
| T12 | FR07 | Unauthorized command, replay, old nonce/timestamp, invalid range/size/version rejected | P3 |
| T13 | FR08 | Actual registered event delivered and received, query confirms state | P3 |
| T14 | FR08 | Disconnect and reconnect cleanup, no stale subscription or crash | P3 |
| T15 | FR08/11 | SEND/REPLY timeout, cancellation/unblock, late reply, bounded cleanup; actual return codes | P3 |
| T16 | FR11/12 | Baseline real low owner, high server waiter, medium preemption, blocked client and deadline miss | P2/P3 |
| T17 | FR11/12 | PI-only same contention, actual inheritance/owner progress and comparison | P2/P3 |
| T18 | FR11/12 | IPC-only local safety, bounded IPC/remaining contention measured | P2/P3 |
| T19 | FR12 | Resolution combined under identical fault and stress, actual safe OFF within target; disclose other deadline misses | all |
| T20 | FR09 | Real UDP data displayed; packet gaps, host disconnect and reconnect, no safety impact | P3 |
| T21 | FR04/14 | Broker dies/stalls while pump ON; resolution still OFF on stale, no late ON | P2/P3 |
| T22 | FR10 | GenAI receives actual run evidence and returns labeled analysis; unsupported claims flagged, no control | P3 |
| T23 | FR14 | Repeated start/stop, failure cleanup, no unbounded worker or silent log loss | all |
| T24 | FR12/13 | Re-run paired matrix from clean main and verify .kev and CSV agree | all |

T16 pass means reproducing expected defect, not safe control. If it cannot reproduce, fail T16 and investigate. Tests must record actual PASS/FAIL/BLOCKED/NOT RUN, observed value, expected criterion and artifact path. No fabricated test counts.

## Evidence layout
```
evidence/<run-id>/
  manifest.json       # commit, SDP, VM/CPU, config hash, mode, seed, actual run timestamps
  config.conf
  events-edge.csv
  events-broker.csv
  events-telemetry.csv
  jobs.csv
  summary.json
  target-info.txt
  trace.kev           # real trace when captured, manifest explicitly notes if absent
  profiler-notes.md
```
`evidence/summary/` contains all trial index, inclusion status, comparison CSV/plots, test matrix outcomes and evidence links. Record tool commands and environment to reproduce, no secrets. Save real traces for submission. A screenshot alone is not raw evidence.

## v1.1 supplementary acceptance
See `06_LECTURER_REFERENCE_MAPPING.md` for paired data-integrity metrics and T25 (isolated bounded lock-cycle diagnostic, P2/P3). Add T25 to the test matrix as NOT RUN; it is separate from the main two interacting CPs. All requirement-to-test rows record observed outcomes and evidence paths.
