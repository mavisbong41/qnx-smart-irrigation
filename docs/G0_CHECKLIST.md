# G0 environment and contract gate

Record real output for each item (command + output file under `evidence/g0/`, which
is git-ignored until curated). Do not tick an item without actual target evidence.

| # | Item | Who | Status | Evidence |
|---|---|---|---|---|
| 1 | QNX account + non-commercial licence, QSC, SDP 8.0 installed | each | NOT DONE | |
| 2 | x86_64 virtual target boots (hypervisor, 1 vCPU), SSH/qconn reachable | all | DONE (P2 SSH/CPU); qconn not rechecked | 2026-12-03 `uname -a`, `pidin info` and syspage `#Cpu=1`; SSH key login succeeded | `evidence/summary/target-20261203-singlecore/target-info.txt` |
| 3 | `qcc` builds Hello World, deploy, run; `uname -a`, `pidin info` saved | all | DONE (P2) | Hello World via Momentics (reported by P2); `uname`/`pidin info` saved | `evidence/summary/target-20261203/target-info.txt` |
| 4 | `make all` on fresh clone of `main` (placeholders build) | all | NOT DONE | |
| 5 | `qnx_tests g0 --out g0-results.csv` on target, all automatic probes PASS | all | DONE (P2, 1 vCPU) | G0-01..08 PASS on one-core VM; G0-09/10 remain BLOCKED, so suite exit code 1 | `evidence/summary/target-20261203-singlecore/g0-results.csv` |
| 6 | UDP target -> host received (`IRR_HOST_ADDR`/`IRR_HOST_PORT`), host address verified, `config/experiment.conf` updated | P3 | NOT DONE | |
| 7 | Crypto library on target (HMAC-SHA256 known vector), link flag added to `QNX_LDLIBS` | P3 | DONE (P3 probe) | 2026-12-04 actual QNX RFC vector PASS as qnxuser; libcrypto deployed to private app directory, Makefile links -lcrypto; evidence/summary/p3-native-20261204/attempt-02/results/p3-results.csv |
| 8 | `MsgRegisterEvent` / `MsgDeliverEvent` probe | P3 | DONE (P3 probe) | 2026-12-04 native event after ACK and query PASS as qnxuser; evidence/summary/p3-native-20261204/attempt-02/results/p3-results.csv |
| 9 | Kernel trace captured (`tracelogger` or IDE) and `.kev` opened in System Profiler | all | BLOCKED | `tracelogger` as `qnxuser`: `tracelog_start: Operation not permitted`; privileged trace setup or Momentics access and review required | `evidence/summary/target-20261203-singlecore/target-info.txt` |
| 10 | All three owners reviewed `include/irrigation/*.h` and `config/experiment.conf`; tag `contract-v1` | all | NOT DONE | |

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
