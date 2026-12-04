# P2 one-core QNX target rerun, 2026-12-03

Raw `g0-console.txt`, `g0-results.csv`, `p2-console.txt`,
`p2-results.csv`, and `target-info.txt` were copied from
`qnxuser@192.168.63.128:~/irrigation/evidence/p2-singlecore-20261203/`
with `scp`. The branch was clean at commit `693ce7d` before building and
running this test binary. `target-info.txt` records its target `cksum`.

QNX 8.0.0 x86_64 under VMware reported syspage `#Cpu=1`; SSH succeeded.
`qnx_tests g0` returned exit 1 because G0-09 and G0-10 are BLOCKED;
G0-01..08 each reported PASS. `qnx_tests p2` returned exit 0 with six
PASS verdicts: T06, T08 logic, T09a, T09b, M4-STRESS and T25.
T09b's observed maximum release latency was 1630 us for 25/25 jobs;
the M4-STRESS probe measured 50001 us thread CPU for a 50000 us budget.
These probes do not measure an integrated watchdog shutdown deadline.

Native `tracelogger` exists but returned
`tracelogger: tracelog_start: Operation not permitted` for `qnxuser`.
There is no `.kev` in this folder and no claim of profiler validation.
The P1 sensor and P3 broker/IPC modules are still placeholders, so
T07, the integrated part of T08/T09, T16-19 and T21 were not run.

After this collection, P2-only log formatting was changed to eliminate
two compiler truncation warnings; the changed files were rebuilt with
`qcc` without warnings. The raw target outputs above belong to the
pre-change binary. `postfix/` is a separately collected rerun from the
rebuilt binary (`binary-cksum.txt`): G0-01..08 PASS, G0-09/10 BLOCKED,
all six P2 probes PASS. T09b maximum release latency was 1059 us;
M4-STRESS measured 50001 us thread CPU. Neither run is an integrated
safety timing experiment.
