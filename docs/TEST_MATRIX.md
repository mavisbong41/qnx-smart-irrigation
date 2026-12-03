# Requirement-to-test matrix

Source: `docs/spec/04_INTEGRATION_AND_TESTING.md` and `06_LECTURER_REFERENCE_MAPPING.md`.
Every row starts **NOT RUN**. Update a row only with an actual observed result and the
evidence path. Verdicts: PASS / FAIL / BLOCKED / NOT RUN. Host unit tests are noted
separately and never count as the QNX verdict.

| ID | Req | Scenario / pass condition | Lead | Verdict | Observed | Evidence path | Host unit test |
|---|---|---|---|---|---|---|---|
| G0 | env | `qnx_tests g0` probes + manual crypto/event/.kev checks | all | BLOCKED | 2026-12-03, P2 VM: G0-01..08 PASS (unpinned and `on -C 0`); G0-09 UDP and G0-10 manual items not done; VM has 2 vCPUs, spec needs 1 | `evidence/summary/target-20261203/` | |
| T01 | FR13 | Fresh clone qcc builds and deploys; uname/pidin show 3 processes, real threads | all | NOT RUN | | | |
| T02 | FR01 | Real periodic timer releases and pulse; nominal 100 ms, jitter recorded | P1 | NOT RUN | | | |
| T03 | FR01/02 | Seeded streams, ranges, median/context fixture, invalid sample rejected | P1 | NOT RUN | | | |
| T04 | FR02 | Ring overflow policy, concurrent publish/read consistency | P1 | NOT RUN | | | |
| T05 | FR01/02 | Moisture stops, ambient continues, last_valid unchanged, anomaly pulse observed | P1 | NOT RUN | | | |
| T06 | FR03 | Boot OFF, <=20% ON, middle retains, >=80% OFF, both boundaries | P2 | PASS | 2026-12-03 `qnx_tests p2` T06 (pump_core in target build): boot OFF, 2001 OFF, 2000 ON, 7999 ON, 8000 OFF. Integrated edge run still blocked on P1/P3 | `evidence/summary/target-20261203/p2-results.csv` | tests/unit/test_pump_core.c (host logic only) |
| T07 | FR04/05 | Stale latch, local safe OFF by 100 ms after onset; task deadlines separately | P2 | NOT RUN | | |  tests/unit/test_pump_core.c (host logic only) |
| T08 | FR05 | Three distinct fresh valid samples recover; duplicates/invalid do not; no stale ON race | P2 | BLOCKED | 2026-12-03 recovery logic PASS on target (`qnx_tests p2` T08); stale-ON race needs integrated edge with P1 sensor | `evidence/summary/target-20261203/p2-results.csv` | tests/unit/test_pump_core.c (host logic only) |
| T09 | FR04 | Real FIFO priorities, condition wait, timer and preemption visible | P2 | PASS | 2026-12-03: T09a readback 40/38/32/31/20/8/42 exact; T09b prio-40 timer 25/25 jobs while prio-20 busy, max release latency 982 us (1456 us on CPU 0); condvar G0-07 PASS. Kernel-trace view pending G0 item 9 | `evidence/summary/target-20261203/` | |
| T10 | FR06 | Native PING, sensor/pump reports, snapshot, signed response | P3 | NOT RUN | | | |
| T11 | FR07 | HMAC known vector, corruption/wrong key rejected, no state mutation | P3 | NOT RUN | | | |
| T12 | FR07 | Unauthorized command, replay, old nonce/timestamp, invalid range/size/version rejected | P3 | NOT RUN | | | |
| T13 | FR08 | Registered event delivered and received, query confirms state | P3 | NOT RUN | | | |
| T14 | FR08 | Disconnect/reconnect cleanup, no stale subscription or crash | P3 | NOT RUN | | | |
| T15 | FR08/11 | SEND/REPLY timeout, unblock, late reply, bounded cleanup; actual return codes | P3 | NOT RUN | | | |
| T16 | FR11/12 | Baseline: low owner, high server waiter, medium preemption, blocked client, deadline miss reproduced | P2/P3 | NOT RUN | | | |
| T17 | FR11/12 | PI-only same contention, actual inheritance and comparison | P2/P3 | NOT RUN | | | |
| T18 | FR11/12 | IPC-only local safety, bounded IPC, remaining contention measured | P2/P3 | NOT RUN | | | |
| T19 | FR12 | Resolution under identical fault and stress, safe OFF within target; other misses disclosed | all | NOT RUN | | | |
| T20 | FR09 | Real UDP data displayed; gaps, host disconnect/reconnect, no safety impact | P3 | NOT RUN | | | |
| T21 | FR04/14 | Broker dies/stalls while pump ON; resolution still OFF on stale, no late ON | P2/P3 | NOT RUN | | | |
| T22 | FR10 | GenAI on actual run evidence, labeled analysis, no control | P3 | NOT RUN | | | |
| T23 | FR14 | Repeated start/stop, failure cleanup, no unbounded worker or silent log loss | all | NOT RUN | | | |
| T24 | FR12/13 | Re-run paired matrix from clean main; .kev and CSV agree | all | NOT RUN | | | |
| T25 | supp. | Isolated bounded lock-cycle diagnostic, timed acquisition, then consistent lock order | P2/P3 | PASS | 2026-12-03 child process: B->A timed out at 200 ms (ETIMEDOUT) and released; A->B then acquired at ~201 ms; ordered A->B 2x1000 completed | `evidence/summary/target-20261203/cpu0/p2-console-cpu0.txt` | |

Data-integrity comparison (06 mapping, item 1), per baseline/resolution pair: malformed or
inconsistent snapshots, invalid accepted messages, sequence gaps/rejections, stale data
accepted. Record counts from logs; NOT RUN.
