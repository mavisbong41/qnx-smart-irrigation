# P3-07 untraced validation — 2026-12-04

Actual vm1/QNX 8.0 x86_64 run using `python host/run_p3_tests.py --contention`.
Strict qcc build passed. Eight application probes PASS as qnxuser (UID 1000).
The isolated development-root diagnostics PASS 3 contention + 1 real-broker
cancellation case in each of four modes, **16 PASS**. Independent CSV analysis
PASS. Relevant threads verify CPU-0 affinity on the two-vCPU VM.

| Mode | Mutex | Median IPC ms | Maximum IPC ms | Cancellation ms |
|---|---|---:|---:|---:|
| baseline | NONE | 199.849 | 201.137 | 32.837 |
| pi_only | INHERIT | 17.994 | 18.375 | 32.981 |
| ipc_only | NONE | 200.037 | 201.245 | 32.664 |
| resolution | INHERIT | 17.491 | 17.736 | 32.926 |

The same 15 ms audit and 180 ms medium CPU workload ran in every mode. Raw CSVs
record real MUTEX/REPLY states and effective audit priority 10 versus 40. Fixed
safety ACK bypass checks and follow-up authenticated requests also pass. This
is not pump-OFF timing evidence or the full T16–19 trial matrix.

Source/binary hashes, actual config, target UID, logs and exit codes are retained.
Successful target cleanup is recorded. No trace was collected in this run. The
subsequent key-safe gated trace run is `p3-native-1796399244203901400`.

Codex implemented and ran this work at Member C's request; independent Member C
and team review are still pending. No fabricated human contribution is claimed.
