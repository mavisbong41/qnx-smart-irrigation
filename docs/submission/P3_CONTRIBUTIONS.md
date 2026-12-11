# Tang Yu Shan — P3 contribution record

Use this record when preparing the author contribution matrix in §4 and the
Git evidence for the implementation ZIP in §5 of the assignment brief.

| Contribution | Evidence for the report |
|---|---|
| Authenticated QNX broker and client with HMAC verification, role permissions, replay rejection, and registered event delivery. | [Broker implementation](../../src/broker/broker_main.c), [IPC client](../../src/common/ipc_client.c), and [native tests and IPC design](../design/p3_ipc.md). |
| Broker contention and IPC cancellation diagnostics for the shared CP1 and CP2 experiments. | [Broker contention code](../../src/broker/contention.c), [native contention tests](../../tests/p3/contention_main.c), and [target evidence](../design/p3_contention.md). |
| QNX telemetry process and host dashboard with live and replay modes, bounded capture, and local GenAI analysis. | [Telemetry process](../../src/telemetry/telemetry_main.c), [dashboard](../../host/telemetry_dashboard.py), and [recorded telemetry and model tests](../design/p3_telemetry.md). |
| Integration fixes, including reporting the actual pump state before advisory events and wiring the CP1 gate to the stress harness. | [Joint integration changes and test evidence](../design/integration_fixes.md) and [post-merge QNX runs and traces](../POST_MERGE_ACCEPTANCE.md). |
| QNX synchronous IPC predictability and µC/OS-II comparison notes for the report. | [P3 literature notes](../literature/P3.md). |
| Demo explanation of broker authentication, native IPC tests, and the read-only dashboard. | [Demo guide](DEMO_GUIDE.md), around 3:15 and 5:15. |

See the [P3 implementation PR](https://github.com/mavisbong41/qnx-smart-irrigation/pull/3),
[Module 4 integration PR](https://github.com/mavisbong41/qnx-smart-irrigation/pull/5),
and [post-merge evidence update](https://github.com/mavisbong41/qnx-smart-irrigation/pull/7).
The integration trials combine work from all three members.

Codex drafted this record from repository evidence. Tang Yu Shan should review
it and confirm the final attribution and AI-use declaration for the report.
