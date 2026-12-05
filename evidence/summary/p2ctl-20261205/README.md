# P2 control component run on QNX, 2026-12-05 (target clock 2026-12-04 UTC)

Binary: `p2_control_tests` (`tests/p2/`), built with `qcc` from SDP 8.0
(`-Vgcc_ntox86_64 ... -Werror`) on the Windows host, copied with `scp` to
`qnxuser@192.168.63.128:~/irrigation/p2ctl-*/` and run there as `qnxuser`
(UID 1000). Target: QNX 8.0.0 x86_64 under VMware, `pidin info` shows a single
processor (`Processor1`), the same one-core VM as `target-20261203-singlecore/`.
Raw files were copied back with `ssh ... tar`; nothing in this folder was
generated on the host except `commit.txt`, `host-build-cksum.txt` and this README.

Command on the target (both attempts):

```sh
./bin/p2_control_tests --config experiment.conf --run-id $(date +%s)-p2ctl \
    --mode resolution --evidence-dir $PWD/evidence --out p2ctl-results.csv --trials 20
```

`experiment.conf` is the unchanged shared `config/experiment.conf`
(stale 350 ms, watchdog 20 ms, shutdown deadline 100 ms, M4 burn 180 ms).

## What is and is not under test

Real: the P2 control module (`control.c` watchdog 40 / actuator 38 / notify 32,
PI ctl lock, `timer_create` + pulse watchdog, `pump_core.c`), the M4 stress
worker (`stress.c`, prio 20, 180 ms thread CPU per burn), `evlog` with its
prio-8 writer, QNX `CLOCK_MONOTONIC`/thread CPU clocks and SCHED_FIFO.

Test double: the moisture feed comes from `tests/p2/sensor_double.c`, a scripted
publisher at prio 30 on a 100 ms absolute period. It is **not** P1's sensor.
There is **no broker client** (`client = NULL`): every notification fails with
`ESRCH` (`notify_failed`), i.e. the broker is unavailable for the whole run.

So this is component evidence for the P2 safety path only. It is not the
integrated three-process experiment, not a baseline/PI comparison, and there is
no kernel trace (`tracelogger` still needs root; see the singlecore README).

## attempt-02 (current source, commit `a232b20`)

`target-info.txt` cksum `4083485043 208232` equals `host-build-cksum.txt`.
Exit 0, seven PASS:

| Case | Observed (from `p2ctl-console.txt`) |
|---|---|
| CTL-MODE | baseline and pi_only refuse a NULL broker client (rc 22 = EINVAL); resolution accepts it |
| T07-C-resolution | 20/20 latched OFF reason STALE; onset->OFF min 9428, median 9778, p95 10235, max 10437 us |
| T07-C-ipc_only | 20/20; min 9109, median 9709, p95 10164, max 10355 us |
| T07-C-normal | 20/20; min 10510, median 10823, p95 11065, max 11086 us |
| T08-C-recovery | 1 fresh + 5 duplicates stay latched; invalid then 2 fresh stay latched; 3rd distinct fresh clears to OFF and dry re-evaluates to ON |
| T08-C-race | 40 gaps of 300..400 ms around stale 350 ms: 25 latched, 15 not yet latched at the check; 0 invariant violations in 7380 polls |
| T23-C-shutdown | 5 runs, sensor stop + control stop 76..223 us; pump OFF reason SHUTDOWN at most 60 us after the request |

Every case: thread health 0 (all priority readbacks OK), 0 watchdog and
actuator deadline misses, 0 log drops, 0 critical drops.

Percentiles are nearest-rank over the 20 trials of each mode. In every T07
trial the M4 burn (prio 20) was released 50 ms before stale onset; the cross
check below confirms each onset lies inside a STRESS_START..STRESS_END window.

The invariant monitor (prio 14, 2 ms polling) flags any moment where the pump
is ON with moisture data older than stale + one watchdog period + 10 ms.

`scripts/p2ctl_crosscheck.py attempt-02/evidence` re-derives every latency
from the raw `events-p2ctl.csv` (STALE_DETECTED paired with PUMP_OFF in the
same watchdog job) and matches `stale-trials.csv` exactly: `crosscheck: PASS`.

### Interpretation limits

* The test double and the watchdog timer both run from fixed start times, so
  the sensor's 100 ms grid and the watchdog's 20 ms grid keep a constant phase
  within one run. The ~10 ms onset->OFF values therefore sample one phase, not
  the whole 0..20 ms detection quantisation. The analytical bound is one
  watchdog period plus the watchdog response time (`timing_analysis.md`).
* Measured maxima from 60 trials on a one-core VM are not a WCET.
* "Broker unavailable" is covered (no client). A broker that is reachable but
  stalls, and the baseline/pi_only unbounded wait, need P3's broker and P3-07.

## attempt-01 (earlier binary, superseded)

`target-info.txt` cksum `998007256 203568`. Built from a working-tree draft
that was never committed; it differs from `a232b20` only in the sensor double's
stop handling and the T23-C report. Same cases, all seven PASS, and
`p2_control_tests` exited 0; the cross check also passes. That draft's sensor
double slept for a whole period before it noticed a stop request, so T23-C
measured 97..99.6 ms of mostly test-double sleep. The committed source wakes
the double on stop and reports the pump-OFF time separately; attempt-02 is the
run to cite. attempt-01 is kept because it was a real run.
