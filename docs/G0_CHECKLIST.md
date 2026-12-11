# G0 environment and contract gate

Record real output for each item (command + output file under `evidence/g0/`, which
is git-ignored until curated). Do not tick an item without actual target evidence.

| # | Item | Who | Status | Evidence |
|---|---|---|---|---|
| 1 | QNX account + non-commercial licence, QSC, SDP 8.0 installed | each | PARTIAL | SDP 8.0 `qcc` built the project and the QNX 8.0 VM ran it; each member's account/licence and QSC access have not been independently checked. [Fresh build](../evidence/summary/pvbuild-20261205/summary.json) |
| 2 | x86_64 virtual target boots, SSH/qconn reachable; record actual CPU count | all | DONE for current vm1 qconn and prior P2 SSH | Prior one-core target was checked 2026-12-03. Current vm1 is QNX 8.0 x86_64, two vCPUs, qconn on 192.168.56.101:8000; current tests run as qnxuser on CPU1. | [Pre-video acceptance](PRE_VIDEO_ACCEPTANCE.md), [target info](../evidence/summary/pvg0-20261205/target-info.txt) |
| 3 | `qcc` builds Hello World, deploy, run; `uname -a`, `pidin info` saved | all | DONE (P2) | Hello World via Momentics (reported by P2); `uname`/`pidin info` saved | `evidence/summary/target-20261203/target-info.txt` |
| 4 | `make all` on fresh clone of `main` | all | DONE for current main | Fresh `main` commit `5a8e70c` built all QNX binaries and tests; a forced `-Werror` rebuild passed. Windows checkout needs a short path and `core.longpaths=true`. [Post-merge build](../evidence/summary/pvmain-20261205/paired-strict-build-console.txt), [acceptance](POST_MERGE_ACCEPTANCE.md) |
| 5 | `qnx_tests g0 --out g0-results.csv` on target, all automatic probes PASS | all | PARTIAL | vm1 CPU1 G0-01..08 PASS, timer 50/50 pulses with max 3.129 ms latency. G0-09/10 are manual BLOCKED, so suite exit 1. CPU0 also counted 50/50 but had max 538.549 ms latency; pulse count is not timing acceptance. [Probe](../evidence/summary/pvg0-20261205/summary.json) |
| 6 | UDP target -> host received (`IRR_HOST_ADDR`/`IRR_HOST_PORT`), host address verified, shared config reviewed | P3 | PARTIAL (native UDP PASS; shared config review pending) | vm1 qnxuser sent 1,091 integrated APPLICATION packets to verified 192.168.56.1:43144 with a receiver pause/resume. Per-run config overrides the old NAT example; shared config remains for joint review. [Paired run](../evidence/summary/pv61-20261205/summary.json) |
| 7 | Crypto library on target (HMAC-SHA256 known vector), link flag added to `QNX_LDLIBS` | P3 | DONE (P3 probe) | 2026-12-04 actual QNX RFC vector PASS as qnxuser; libcrypto deployed to private app directory, Makefile links -lcrypto; evidence/summary/p3-native-20261204/attempt-02/results/p3-results.csv |
| 8 | `MsgRegisterEvent` / `MsgDeliverEvent` probe | P3 | DONE (P3 probe) | 2026-12-04 native event after ACK and query PASS as qnxuser; evidence/summary/p3-native-20261204/attempt-02/results/p3-results.csv |
| 9 | Kernel trace captured (`tracelogger` or IDE) and `.kev` opened in System Profiler | all | DONE for current vm1 | Three representative integrated `.kev` captured 2026-12-05 with zero dropped kernel events and decoded PID/TID, THREPLY/MUTEX, priority evidence. `resolution.kev` was imported into Momentics 8.0.3 System Profiler; its 8-second timeline loaded and the summary showed 122,181 events, 2 CPUs and 0 dropped buffers. [Profiler summary](../evidence/summary/pvtrace-20261205/momentics-resolution-summary.png), [timeline](../evidence/summary/pvtrace-20261205/momentics-resolution-timeline.png), [trace review](../evidence/summary/pvtrace-20261205/trace-review.json). Raw `.kev` files remain local under ignored `evidence/raw-traces/`. |
| 10 | All three owners reviewed `include/irrigation/*.h` and `config/experiment.conf`; tag `contract-v1` | all | PARTIAL (P2 confirmed; P1, P3 pending) | **P2 / Member B: confirmed 2026-12-06.** Checked with AI assistance: the P2-relevant contract matches `00_MASTER_SPEC.md` §5 and `01_SHARED_CONTRACT.md` §2/§4:<br>• priorities 40/38/32/30/29/26/20/12/10/8;<br>• periods 20/50/100 ms;<br>• `stale_ms=350`, `shutdown_deadline_ms=100`, `ipc_timeout_ms=30`;<br>• hysteresis 2000/8000 bp, `recovery_samples=3`;<br>• `lock_cpu_us=15000`, `stress_cpu_us=180000`;<br>• `control_*` API, `pump_snapshot_t` and pump state/reason enums.<br>Open point for P3: `host_addr=10.0.2.2` is still the TODO placeholder. Every recorded run overrides it per run (see item 6).<br>**P1: pending. P3: pending.** Tag `contract-v1` only after all three confirm. |

## Build and deploy commands (verified 2026-12-03 on the P2 VM)

`qnxuser` cannot create `/data/irrigation` (`/data` is root-owned), so the working
directory is `irrigation/` under the login home (`/data/home/qnxuser`). Windows OpenSSH
needs `-o MACs=hmac-sha2-256-etm@openssh.com` for this target ("Corrupted MAC on input"
otherwise). Paths with spaces (e.g. a Windows user name) must be quoted.

```sh
# host (Git Bash), SDP environment sourced
source /c/qnx800/qnxsdp-env.sh
make all
O='-o MACs=hmac-sha2-256-etm@openssh.com'
ssh $O qnxuser@<TARGET_IP> 'mkdir -p irrigation/bin irrigation/config'
scp $O build/qnx/* qnxuser@<TARGET_IP>:irrigation/bin/
scp $O config/experiment.conf qnxuser@<TARGET_IP>:irrigation/config/
ssh $O qnxuser@<TARGET_IP> 'cd irrigation && ./bin/qnx_tests g0 --out g0-results.csv'
```

Open discrepancy for P3 review: `config/experiment.conf` has
`role_key_dir=/data/irrigation/keys`, which `qnxuser` cannot create on this VM.

Contract items marked "bootstrap proposal" in `include/irrigation/contract.h` (test
channel name, anomaly listener priority, main priority) must be confirmed at review.
