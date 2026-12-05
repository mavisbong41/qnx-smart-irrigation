# Pre-video technical acceptance — 2026-12-05

This page records the actual QNX vm1 results on `feature/module4-integration`
(named `feature/pre-video-integration` when the build evidence was captured).
The later [fresh-`main` acceptance](POST_MERGE_ACCEPTANCE.md) is the current
release evidence and discloses watchdog job misses seen in that rerun.
The VM is QNX 8.0 x86_64 with two virtual CPUs. Experiments requested CPU1;
the critical watchdog's 511/559/554 `THRUNNING` transitions in the three
representative traces were all on CPU1. This is evidence for the tested VM,
not a portable worst-case execution-time guarantee.

## Reproducible build and environment

- A fresh, short-path clone of commit `a2125ec` built `all test-qnx` with
  `-Werror`. `test-host` passed 34 config, 187 IPC, 77 pump, 901 sensor and
  20 telemetry JSON checks; `test-scripts` passed 11 Python tests.
  [Build output](../evidence/summary/pvbuild-20261205/summary.json).
- On Windows, the repository's older deeply nested evidence filenames can
  exceed the default path limit. Use a short clone path and
  `git -c core.longpaths=true clone ...`; the failed ordinary checkout was
  observed, then this command succeeded. No source files or compiled outputs
  from the working checkout were copied into the clean build.
- vm1's G0 timer probe delivered 50/50 pulses in each placement. CPU0 had
  247.208 ms mean and 538.549 ms maximum release latency, while CPU1 had
  1.579 ms mean and 3.129 ms maximum. The G0 probe's `PASS` checks pulse
  count, **not timing suitability**. The CPU0 anomaly is observed correlation;
  its underlying hypervisor/kernel cause is unproven.
  [Probe data](../evidence/summary/pvg0-20261205/summary.json).
- The master integration protocol specifies a one-vCPU VM. This accepted
  matrix used a two-vCPU VM with critical threads requested on CPU1 because
  CPU0 showed the timer anomaly. It demonstrates the observed mechanisms on
  this target, but is a documented protocol deviation. The team must decide
  whether a separate one-vCPU rerun is required for its final claims.
  *Update 2026-12-06:* a one-vCPU rerun of the same paired matrix from
  `main` `602861d` passed 61/61 with every checker PASS
  ([summary](../evidence/summary/onecpu-20261206/README.md)). The team still
  decides which run its final claims cite.
- G0-01..08 passed on CPU1. G0-09/10 remain `BLOCKED` in `qnx_tests g0`
  because they are manual rows. G0-09 has now been checked separately: the
  accepted `resolution.kev` opened in Momentics 8.0.3 System Profiler, its
  8-second timeline loaded, and its summary reported 122,181 events, 2 CPUs
  and 0 dropped buffers. [Summary screenshot](../evidence/summary/pvtrace-20261205/momentics-resolution-summary.png)
  and [timeline screenshot](../evidence/summary/pvtrace-20261205/momentics-resolution-timeline.png).
  G0-10 still needs the three owners' contract/config sign-off.

## Actual integrated QNX matrix

The [paired run](../evidence/summary/pv61-20261205/summary.json) used the
real P1 sensor, P2 controller/stress and P3 broker/telemetry. Each trial
started fresh processes and role keys. The complete unmodified target/host
files remain in local `evidence/summary/pv61-20261205/paired-raw.tar.gz`;
its [SHA-256 digest](../evidence/summary/pv61-20261205/archive-sha256.txt)
is committed. The raw bundle stays out of Git under the team contribution
rule. This was an untraced comparison.

| CP | Mode | Trials | Stale onset → pump OFF | Watchdog misses | Result |
|---|---|---:|---:|---:|---|
| CP2 broker stall | baseline | 10/10 | 500.553–502.325 ms | 240 | expected unsafe miss reproduced |
| CP2 broker stall | resolution | 10/10 | 7.066–10.031 ms | 0 | safe within 100 ms |
| CP2 broker stall | PI-only | 5/5 | 500.715–502.246 ms | 120 | PI cannot restore a stopped broker |
| CP2 no broker fault | IPC-only | 5/5 | 8.493–10.018 ms | 0 | local safety works |
| CP1 mutex contention | baseline | 10/10 | 212.052–217.018 ms | 100 | priority inversion miss reproduced |
| CP1 mutex contention | PI-only | 5/5 | 24.343–26.459 ms | 0 | owner progressed before medium stress |
| CP1 mutex contention | IPC-only | 5/5 | 8.858–9.928 ms | 0 | local safety works; contention remains |
| CP1 mutex contention | resolution | 10/10 | 7.720–9.991 ms | 0 | combined fix works |

The CP2 suite also had one normal case with dry-ON then wet-OFF. All 61
telemetry processes exited 0, all 30 CP1 harness verdicts passed, and the
edge pump-state cross-check passed. The host received 1,091 genuine
`APPLICATION` packets (258 event packets), with zero malformed packets,
unexpected sources or storage drops. The intentional host receiver pause
lasted about 1.2 s and resulted in two missing received CP2 packets relative
to target `UDP_SEND` logs. This loss did not change local safety results.

[CP1 safety analysis](../evidence/summary/pv61-20261205/cp1-safety.json),
[integrity comparison](../evidence/summary/pv61-20261205/integrity-comparison.json)
and [integrated recovery](../evidence/summary/pv61-20261205/integrated-recovery.json)
are derived from the archived raw files. All 60 fault trials recovered after
exactly three distinct valid P1 samples; 45 contained invalid P1 samples
before recovery, with no early pump ON. The P2 component test separately
injected duplicate and invalid samples. These normal paired trials did not
inject malicious IPC messages; native P3 security tests cover rejection and
no state mutation.

## Representative kernel traces

Three separate 8-second traced trials, CP2 baseline, CP2 resolution and CP1
PI-only, passed [the trace review](../evidence/summary/pvtrace-20261205/trace-review.json).
`traceprinter` decoded real broker, edge, telemetry and stress process events
with **zero dropped kernel events**. The baseline watchdog was `THREPLY`
blocked on the stopped broker; the resolution watchdog was not. The PI-only
trace shows the broker receiver waiting on a mutex at priority 40 and the
audit owner running at inherited priority 40. The corresponding traced CP2
application logs passed `integrated_check` (501.476 ms baseline vs 9.094 ms
resolution). Filtered traces omit the kernel-call, interrupt and system event
classes; the earlier P3 component trace retains fuller IPC detail.

Raw `.kev` files remain local under
`evidence/raw-traces/integration-trace-1796468688925438600/traces/`; their
SHA-256 values are in the [trace summary](../evidence/summary/pvtrace-20261205/summary.json).
The traced application CSV archive is local, outside Git and contains no
`.kev` files; the committed
[digest](../evidence/summary/pvtrace-20261205/archive-sha256.txt) identifies it.
The bootstrap-key fragment scan is limited: per-trial keys were ephemeral and
were not scanned. Review raw traces before adding them to a final ZIP. A first
trace attempt failed because daemon mode awaited an application start event;
a second decoded but dropped kernel events. Both attempts are retained in
local ignored `evidence/raw-runs/`, and neither counts as accepted evidence.

## Gates before recording the team video

1. One teammate reviews this joint integration branch and the shared
   `src/common/rt.c`/`tests/integration` changes, then merges it to `main`.
   Re-run a clean `main` build/deploy and the paired matrix for T24 if code
   changes during review. The recorded matrix above is from the branch.
2. All three owners review the public contract/config and record their
   decision on the `contract-v1` tag. Do not claim team sign-off from this
   automated run.
3. Review the one-vCPU protocol deviation above and either accept the scope
   of the two-vCPU CPU1 results or repeat the matrix on a suitable one-vCPU
   target. Do not describe the current run as a one-vCPU experiment.
4. Confirm the final literature citations and unavailable lecturer material,
   report, all-three-member video narration, reflections and submission ZIP
   with actual `.kev`/CSV. These are team deliverables after code acceptance.
