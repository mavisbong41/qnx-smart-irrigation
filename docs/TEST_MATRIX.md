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
| T11 | FR07 | HMAC known vector, corruption/wrong key rejected, no state mutation | P3 | PASS | 2026-12-05 native RFC vector/tamper and wrong-role-key rejection PASS; exact authenticated 72-byte snapshot unchanged before/after the extended attack matrix | evidence/summary/p3-native-1796459770042326700/results/p3-results.csv | test_ipc_protocol: 187 checks PASS |
| T12 | FR07 | Unauthorized command, replay, old nonce/timestamp, invalid range/size/version rejected | P3 | PASS | Native original rejection cases plus 15 extended checks PASS: version/reserved flags/header length/oversize/future time, role switching/forbidden ARM, sensor/pump ranges and consistency; snapshot unchanged | evidence/summary/p3-native-1796459770042326700/results/p3-results.csv | test_ipc_protocol: 187 checks PASS |
| T13 | FR08 | Registered event delivered and received, query confirms state | P3 | PASS | Native registered event received after ACK and a subsequent authenticated snapshot query; rc=0 | evidence/summary/p3-native-20261204/attempt-02/results/p3-results.csv | |
| T14 | FR08 | Disconnect/reconnect cleanup, no stale subscription or crash | P3 | PASS | Three EDGE reconnects plus three TELEMETRY event lifecycle cycles PASS; old channels remain alive but get no stale events, replacing registration delivers exactly once, no post-close delivery | evidence/summary/p3-native-1796459770042326700/results/p3-results.csv | |
| T15 | FR08/11 | SEND/REPLY timeout, unblock, late reply, bounded cleanup; actual return codes | P3 | PASS | 2026-12-04 native controlled peer: production client SEND/REPLY return ETIMEDOUT at 30.337/30.527 ms for 30 ms timeout; shared production unblock handler preserves signal EINTR; duplicate cancel and late reply return ESRCH; authenticated follow-ups succeed, all peers exit 0 without forced kill. P3-07/load/safety integration remains separate | evidence/summary/p3-native-1796395306404708000/results/t15-cases.csv | |
| T16 | FR11/12 | Baseline: low owner, high server waiter, medium preemption, blocked client, deadline miss reproduced | P2/P3 | NOT RUN | | | |
| T17 | FR11/12 | PI-only same contention, actual inheritance and comparison | P2/P3 | NOT RUN | | | |
| T18 | FR11/12 | IPC-only local safety, bounded IPC, remaining contention measured | P2/P3 | NOT RUN | | | |
| T19 | FR12 | Resolution under identical fault and stress, safe OFF within target; other misses disclosed | all | NOT RUN | | | |
| T20 | FR09 | Real UDP data displayed; gaps, host disconnect/reconnect, no safety impact | P3 | BLOCKED (integrated safety portion) | Component path PASS: 48 actual QNX UDP packets displayed/replayed; 1.3 s receiver outage/rebind gives 4 observed sequence gaps; registered events and broker loss/recovery PASS. Inputs explicitly COMPONENT_TEST; actual P2 safety independence remains untested | evidence/summary/p3-telemetry-1796458476239583700/summary.json | 14 Python host tests and 20 C formatter checks PASS |
| T21 | FR04/14 | Broker dies/stalls while pump ON; resolution still OFF on stale, no late ON | P2/P3 | NOT RUN | | | |
| T22 | FR10 | GenAI on actual run evidence, labeled analysis, no control | P3 | PASS | Real local model calls on actual captured facts retained, no control API; schema/fact-value/number checks plus targeted pump-state contradiction checks. Earlier incorrect prose is retained and flagged by v2 review; final Qwen response/reference check passes, with human qualitative review still required | evidence/summary/p3-telemetry-1796458476239583700/genai-qwen3-attempt-02/analysis.json | Unsupported values, pump wording, unknown deadline assertion and model unavailability tested |
| T23 | FR14 | Repeated start/stop, failure cleanup, no unbounded worker or silent log loss | all | NOT RUN | | | |
| T24 | FR12/13 | Re-run paired matrix from clean main; .kev and CSV agree | all | NOT RUN | | | |
| T25 | supp. | Isolated bounded lock-cycle diagnostic, timed acquisition, then consistent lock order | P2/P3 | NOT RUN | | | |

Data-integrity comparison (06 mapping, item 1), per baseline/resolution pair: malformed or
inconsistent snapshots, invalid accepted messages, sequence gaps/rejections, stale data
accepted. Record counts from logs; NOT RUN.

## P3 component diagnostic (separate from full T16–19 safety acceptance)

| ID | Verdict | Observed | Evidence |
|---|---|---|---|
| P3-07 | PASS (native component) | 2026-12-04: 3 contention + 1 real-broker cancellation trial per mode, 16 PASS. Same 15 ms audit / 180 ms stress CPU demand, CPU 0 affinity readback; server MUTEX and client REPLY observed. NONE audit priority 10, INHERIT boosts to 40. Median IPC ms: baseline 199.849, pi_only 17.994, ipc_only 200.037, resolution 17.491. Fixed-mode safety ACK bypasses audit hold; pump-OFF not tested. | evidence/summary/p3-native-1796398871065890900/contention-summary.json |

Separate traced run: real trace decoding/state presence PASS in all four modes,
but `ipc_only` cancellation trial audit CPU was 26.439 ms versus 15 ms target
and exceeded the declared +5 ms tolerance. Its analysis remains FAIL; do not
merge it into the untraced PASS sample. See
`evidence/summary/p3-native-1796398592436971500/contention-summary.json` and
`trace-verification.json`. Full T16–19 remain NOT RUN above.

Latest gated-capture run `evidence/summary/p3-native-1796399244203901400/`:
8 application + 16 diagnostic cases PASS, contention analysis PASS, four real
trace verifications PASS and test-key fragment scan PASS. Tracing starts after
key loading. Median IPC ms: baseline 202.974, pi_only 18.360, ipc_only 201.358,
resolution 18.434. Early sensitive raw traces were removed; their non-secret
observations and failure record remain, and are not merged with this run.
