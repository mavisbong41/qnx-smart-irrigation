# Requirement-to-test matrix

Source: `docs/spec/04_INTEGRATION_AND_TESTING.md` and `06_LECTURER_REFERENCE_MAPPING.md`.
Every row starts **NOT RUN**. Update a row only with an actual observed result and the
evidence path. Verdicts: PASS / FAIL / BLOCKED / NOT RUN. Host unit tests are noted
separately and never count as the QNX verdict.

| ID | Req | Scenario / pass condition | Lead | Verdict | Observed | Evidence path | Host unit test |
|---|---|---|---|---|---|---|---|
| G0 | env | `qnx_tests g0` probes + manual crypto/event/.kev checks | all | NOT RUN | | | |
| T01 | FR13 | Fresh clone qcc builds and deploys; uname/pidin show 3 processes, real threads | all | NOT RUN | | | |
| T02 | FR01 | Real periodic timer releases and pulse; nominal 100 ms, jitter recorded | P1 | NOT RUN | | | |
| T03 | FR01/02 | Seeded streams, ranges, median/context fixture, invalid sample rejected | P1 | NOT RUN | | | |
| T04 | FR02 | Ring overflow policy, concurrent publish/read consistency | P1 | NOT RUN | | | |
| T05 | FR01/02 | Moisture stops, ambient continues, last_valid unchanged, anomaly pulse observed | P1 | NOT RUN | | | |
| T06 | FR03 | Boot OFF, <=20% ON, middle retains, >=80% OFF, both boundaries | P2 | NOT RUN | | | |
| T07 | FR04/05 | Stale latch, local safe OFF by 100 ms after onset; task deadlines separately | P2 | NOT RUN | | | |
| T08 | FR05 | Three distinct fresh valid samples recover; duplicates/invalid do not; no stale ON race | P2 | NOT RUN | | | |
| T09 | FR04 | Real FIFO priorities, condition wait, timer and preemption visible | P2 | NOT RUN | | | |
| T10 | FR06 | Native PING, sensor/pump reports, snapshot, signed response | P3 | PASS | 2026-12-04 qnxuser: authenticated PING/reports and exact 72-byte snapshot PASS after private role-connection fix | evidence/summary/p3-native-20261204/attempt-02/results/p3-results.csv | test_ipc_protocol: 187 checks PASS |
| T11 | FR07 | HMAC known vector, corruption/wrong key rejected, no state mutation | P3 | BLOCKED | Native RFC vector and tamper rejection PASS; full wrong-key/no-state-mutation target acceptance still pending | evidence/summary/p3-native-20261204/attempt-02/results/p3-results.csv | test_ipc_protocol: vector/wrong-key/tamper/state checks PASS |
| T12 | FR07 | Unauthorized command, replay, old nonce/timestamp, invalid range/size/version rejected | P3 | BLOCKED | Native implemented replay/truncation/expiry/nonce/permission/range cases PASS; remaining oversize/version/future-time and full negative matrix pending | evidence/summary/p3-native-20261204/attempt-02/results/p3-results.csv | test_ipc_protocol: protocol/policy checks PASS |
| T13 | FR08 | Registered event delivered and received, query confirms state | P3 | PASS | Native registered event received after ACK and a subsequent authenticated snapshot query; rc=0 | evidence/summary/p3-native-20261204/attempt-02/results/p3-results.csv | |
| T14 | FR08 | Disconnect/reconnect cleanup, no stale subscription or crash | P3 | BLOCKED | Three native reconnect cycles PASS; full stale-subscription/reconnect negative checks pending | evidence/summary/p3-native-20261204/attempt-02/results/p3-results.csv | |
| T15 | FR08/11 | SEND/REPLY timeout, unblock, late reply, bounded cleanup; actual return codes | P3 | PASS | 2026-12-04 native controlled peer: production client SEND/REPLY return ETIMEDOUT at 30.337/30.527 ms for 30 ms timeout; shared production unblock handler preserves signal EINTR; duplicate cancel and late reply return ESRCH; authenticated follow-ups succeed, all peers exit 0 without forced kill. P3-07/load/safety integration remains separate | evidence/summary/p3-native-1796395306404708000/results/t15-cases.csv | |
| T16 | FR11/12 | Baseline: low owner, high server waiter, medium preemption, blocked client, deadline miss reproduced | P2/P3 | NOT RUN | | | |
| T17 | FR11/12 | PI-only same contention, actual inheritance and comparison | P2/P3 | NOT RUN | | | |
| T18 | FR11/12 | IPC-only local safety, bounded IPC, remaining contention measured | P2/P3 | NOT RUN | | | |
| T19 | FR12 | Resolution under identical fault and stress, safe OFF within target; other misses disclosed | all | NOT RUN | | | |
| T20 | FR09 | Real UDP data displayed; gaps, host disconnect/reconnect, no safety impact | P3 | NOT RUN | | | |
| T21 | FR04/14 | Broker dies/stalls while pump ON; resolution still OFF on stale, no late ON | P2/P3 | NOT RUN | | | |
| T22 | FR10 | GenAI on actual run evidence, labeled analysis, no control | P3 | NOT RUN | | | |
| T23 | FR14 | Repeated start/stop, failure cleanup, no unbounded worker or silent log loss | all | NOT RUN | | | |
| T24 | FR12/13 | Re-run paired matrix from clean main; .kev and CSV agree | all | NOT RUN | | | |
| T25 | supp. | Isolated bounded lock-cycle diagnostic, timed acquisition, then consistent lock order | P2/P3 | NOT RUN | | | |

Data-integrity comparison (06 mapping, item 1), per baseline/resolution pair: malformed or
inconsistent snapshots, invalid accepted messages, sequence gaps/rejections, stale data
accepted. Record counts from logs; NOT RUN.
