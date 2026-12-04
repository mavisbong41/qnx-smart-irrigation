# Native P3 T15 run — 2026-12-04

Actual QNX 8.0 x86_64 execution on vm1, 192.168.56.101, two vCPUs,
qnxuser UID/GID 1000. Built and deployed with:

```powershell
python host/run_p3_tests.py --target 192.168.56.101
```

The tested working tree is based on commit
`0607eba4e56926a87c574691c3ae3b919b9fb739`, with the T15 implementation uncommitted
at execution time. `manifest.json` records source and deployed binary SHA-256
hashes. The build log records the actual compiler command and output.

The suite returned **8 PASS, 0 FAIL, 0 BLOCKED**, exit code 0. Raw results are in
`results/p3-results.csv`, and timeout measurements are in `results/t15-cases.csv`.

| Case | Configured timeout | Observed duration | Actual client result | Recovery |
|---|---|---|---|---|
| SEND | 30 ms | 30.336843 ms | ETIMEDOUT (260) | Follow-up succeeds; expired request never received |
| REPLY | 30 ms | 30.527293 ms | ETIMEDOUT (260) | One unblock; duplicate cancellation and late reply rejected; follow-up succeeds |
| EINTR | 30 ms | 3.697973 ms | EINTR (4) | One unblock; duplicate cancellation and late reply rejected; follow-up succeeds |

For REPLY and EINTR, duplicate cancellation returned ESRCH (3); late MsgReply
returned -1 with errno ESRCH (3). The observed 64-bit rcvid was
4611686022722355202 in each independent case. All child exit statuses were 0;
no forced kill was needed. Tests also checked zero reply length, unchanged reply
buffer, receive/cancellation counts and removal of each peer's named channel.

T15 uses separate native controlled peers with the production IPC client, codec
and cancellation handler shared by the broker. The fixture deliberately gates
receives or withholds replies; these are test inputs, not production workload
measurements. The application broker still runs the other five native probes.
The test's timeout acceptance range is timeout/2 through timeout+100 ms, with
separate bounded control, receive and child cleanup waits. See
`docs/design/p3_ipc.md` for the method.

The runner used GDB/qconn to stage the binaries and an application-local SDK
libcrypto runtime. Tests ran as qnxuser, and the broker was stopped at suite end.
Role keys are excluded from this evidence directory. Raw target output, build
output, runtime config and client/broker logs are retained alongside the results.

No .kev trace was collected. This is functional timeout/cancellation evidence;
P3-07 priority inversion, full negative/security/reconnect acceptance and
integration with P1/P2/telemetry remain separate work. Historical evidence in
other run directories is preserved unchanged. Host unit tests were not rerun for
this native-only change.

AI usage/contribution record: Codex implemented the T15 native fixture and tests,
extracted the shared unblock handler, updated the runner and documentation, and
executed the build/deploy/test workflow at Member C's request. Member C supplied
the project environment and authorized this work. This record does not claim
Member C has independently reviewed or authored the generated implementation;
their review and the final team contribution matrix are still required.
