# P3-07 accepted gated trace run — 2026-12-04

Actual QNX 8.0 x86_64 execution on vm1 (192.168.56.101), based on commit
35d863c plus the source hashes in `manifest.json`:

```powershell
python host/run_p3_tests.py --target 192.168.56.101 --contention --trace
python host/inspect_p3_traces.py evidence/summary/p3-native-1796399244203901400 evidence/p3-raw-1796399244203901400
```

Strict qcc build PASS; eight application cases PASS as UID 1000; 16 diagnostic
cases PASS under development root; independent contention analysis PASS; four
QNX traceprinter/state verifications PASS; ephemeral-key-fragment scan PASS.
The diagnostic broker and harness use verified CPU-0 affinity on the two-vCPU VM.
Root is used for this VM's restricted `/proc` introspection, not claimed as a
least-privilege application deployment.

| Mode | Protocol | Contention samples | Median IPC ms | Maximum IPC ms | Cancellation ms |
|---|---|---:|---:|---:|---:|
| baseline | NONE | 3 | 202.974 | 203.020 | 32.857 |
| pi_only | INHERIT | 3 | 18.360 | 19.380 | 32.789 |
| ipc_only | NONE | 3 | 201.358 | 202.229 | 32.823 |
| resolution | INHERIT | 3 | 18.434 | 18.970 | 32.632 |

The same 15 ms audit / 180 ms stress CPU demand was measured in every mode. Real
server MUTEX, client REPLY and audit priority 10/40 appear in both state CSV and
trace events. Every mode also passes a 30 ms real-broker cancellation and an
authenticated follow-up. Fixed-mode safety ACKs bypass the audit gate; actual
local safe pump-OFF remains P2-owned and untested here.

Tracelogger runs in passive daemon mode. The native harness issues START only
after role-key loading and STOP before teardown, preventing capture of key-file
read payloads. The runner checks every raw trace against all 8-byte windows of
the actual temporary role keys without printing them. Four unedited raw .kev
files and complete decoded text remain locally in Git-ignored
`evidence/p3-raw-1796399244203901400/`. Small actual event excerpts, SHA-256s and
counts are curated here; raw binaries stay out of Git. `trace-verification.json`
checks actual THRUNNING CPUs (wake events can be emitted on another CPU).

The runner collected via a RAM archive, validated results and removed its own
temporary target deployment; `cleanup-console.txt` records successful cleanup.
Earlier failed/excluded attempts remain documented separately, including the
CPU overrun and early capture that contained ephemeral test-key fragments. Those
sensitive raw copies were removed, rather than edited or submitted.

System Profiler visual review, P1/P2 stress/sensor/pump integration, full T16–19
counts/safety deadlines, integrity comparison and P3 telemetry/GenAI remain
pending. These observations are not proven WCET/response-time bounds.

AI/contribution record: Codex implemented the P3 component, tests, runner,
analysis and documentation and executed the real native workflow at Member C's
request. Independent personal/team review is not claimed. Source changes were
uncommitted at execution time; see Git history for subsequent commits.
