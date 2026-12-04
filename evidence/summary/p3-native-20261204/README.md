# Actual Member C native QNX tests - 4 December 2026

Target: existing `vm1`, QNX Neutrino 8.0 x86_64, two vCPUs, VirtualBox host-only
address `192.168.56.101`. Connected with the official SDK GDB/qconn development
workflow on port 8000. Test processes ran as UID/GID 1000 (`qnxuser`), verified in
the captured `target-info.txt`. No `.kev` was collected. This is module evidence,
not the final three-process integration or single-core timing experiment.

The VM was started using its existing VirtualBox registration. Its supplied SSH
key was not accepted for qnxuser; no SSH authentication settings were changed.
The crypto runtime was missing from the image's standard library paths, so the
SDP's `libcrypto.so.3` was deployed only into the isolated application directory
and selected with `LD_LIBRARY_PATH`. Private role keys are NOT in this evidence.

| Run | Source | Actual result |
|---|---|---|
| `attempt-01` | committed `f64cb2d` | 3 PASS, 2 FAIL, 1 BLOCKED |
| `attempt-02` | `f64cb2d` + recorded `source.diff` | 5 PASS, 0 FAIL, 1 BLOCKED |
| `../p3-native-1796390725757264100/` | source hashes in that manifest; reusable runner | 5 PASS, 0 FAIL, 1 BLOCKED |

T10/T13 initially failed with EACCES because different role clients in one process
shared the same kernel server connection. The client now discovers the named
server and creates a separate `_NTO_COF_NOSHARE` side channel for each role, with
flag readback. The public API/wire contract and role authorization are unchanged.
Both failed and corrected results are kept; no failed attempt was relabeled.

Passing native probes cover authenticated requests/replies and exact snapshots,
the HMAC known vector, the implemented replay/tamper/truncation/expiry/nonce/
permission/range cases, registered event delivery after ACK plus a later query,
and three disconnect/reconnect cycles. Full T11/T12/T14 acceptance also requires
the additional negative/state-mutation/subscription checks in the project spec.

T15 remains BLOCKED because controlled SEND/REPLY stalls, cancellation and late
reply behavior have not yet been implemented/tested. The native suite's exit code
is therefore 1. P3-07 contention, P3-09..11 telemetry/dashboard/GenAI, profiler
evidence and integration with P1/P2 remain outstanding.

`attempt-02` includes real CSVs and logs from both target run IDs, because the
same isolated target directory retained the first run. Its `results/` contains
only the corrected run verdicts. The final archive was collected after broker
shutdown to include the fully flushed RUN_END records. `build-manifest.json`
and `source.diff` identify the uncommitted fix that produced the tested binaries.

Reproduce from the repository on Windows while vm1 is running:

```powershell
python host/run_p3_tests.py --target 192.168.56.101
```

The runner creates a new isolated target directory and a new evidence directory
per invocation. It reports BLOCKED separately rather than treating it as PASS.
