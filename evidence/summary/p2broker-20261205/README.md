# P2 control against P3's real broker on QNX, 2026-12-05 (target clock 2026-12-04 UTC)

This run covers the P2 control safety path with the real P3 `ipc_security_broker` (merged from
`feature/p3-ipc-security` in `d9887c4`) and repeats the no-broker suite from
`p2ctl-20261205/` on the same binary.

* Commit: `116487d` (`commit.txt`).
* Build: `p2_control_tests` and `ipc_security_broker` were built with `qcc` from SDP 8.0
  (`-Vgcc_ntox86_64 ... -Werror`) from a clean tree at that commit.
* Checksums: `host-build-cksum.txt` equals the target copies in `target-info.txt`.
  * `p2_control_tests`: `108633129 262720`
  * `ipc_security_broker`: `4119221176 140480`
* `libcrypto.so.3` was copied from the SDP (`target/qnx/x86_64/usr/lib`) and loaded via
  `LD_LIBRARY_PATH`. It is not committed.
* Target: QNX 8.0.0 x86_64 VMware VM, one processor (`Processor1`), run as `qnxuser` (UID 1000).
* Raw files were copied back with `ssh ... tar`. Only `commit.txt`, `host-build-cksum.txt` and
  this README were written on the host.

## Commands (on the target)

```sh
./bin/p2_control_tests --config experiment.conf --run-id $(date +%s)-p2ctl \
    --mode resolution --evidence-dir $PWD/evidence-nobroker --out p2ctl-results.csv --trials 20
sh run_broker_cases.sh 20
```

`experiment.conf` is the unchanged shared `config/experiment.conf`. `run_broker_cases.sh` (copy of
`tests/p2/run_broker_cases.sh`) writes `b.conf` from it, changing only two keys:

* `role_key_dir`: a per-run directory. The shared `/data/irrigation/keys` is not writable by `qnxuser`.
* `run_duration_ms=600000`: the broker must outlive a case.

Every timing parameter is identical (stale 350 ms, watchdog 20 ms, deadline 100 ms, IPC timeout 30 ms,
M4 burn 180 ms).

The role keys (`edge.key`, `telemetry.key`, `test.key`) were 32 random bytes made on the target from
`/dev/urandom`, mode 600. The script deleted them on exit. They were never copied off the target and
are not in this folder.

For each B case the script:

* starts a fresh broker in that case's mode with its own run id;
* gives the test the broker PID;
* stops the case with an external cutoff at 300 s;
* afterwards sends `SIGCONT` and then `SIGTERM` to the broker.

## What is real and what is a double

Real components:

* P2 control: watchdog 40, actuator 38, notify 32, PI ctl lock, `pump_core`;
* M4 stress (prio 20, 180 ms CPU per burn);
* `evlog`;
* P3's IPC client (`ipc_open(EDGE)`, HMAC, replay window, `TimerTimeout`) and broker (prio 26), in
  the mode named by the case.

Test double: the moisture feed is `tests/p2/sensor_double.c` (prio 30, 100 ms absolute period), not
P1's sensor. No kernel trace was taken (`tracelogger` needs root).

## Fault injection and its proof

Per trial:

1. The test makes the pump ON with dry samples.
2. It switches the double to dropout (FAULT flag, `last_valid` frozen), so
   stale onset = `last_valid + 350 ms`.
3. **Stall/kill cases:**
   * The test sends `SIGSTOP` or `SIGKILL` to the broker at onset − 140 ms.
   * It then polls `pidin -p PID -F "%I %J"` until thread 1 (the `MsgReceive` thread) is STOPPED,
     or until the process has no threads.
   * A fault not proven by onset − 55 ms fails the trial.
4. At onset − 50 ms it releases an M4 burn, so every onset falls inside a burn. The cross check
   re-verifies this from the raw logs.

`fault_seen_after_us` (first and last value in each `stale-trials.csv`):

| Case | Fault proven after |
|---|---|
| B-resolution-stall | 2.3–55.8 ms |
| B-ipc_only-stall | 3.6–54.6 ms |
| B-baseline-stall | 5.1–54.8 ms |
| B-pi_only-stall | 6.0–55.2 ms |
| B-resolution-kill | 2.1–11.2 ms |

All 140 injected trials were proven before the burn.

Why inject this early: in a first smoke run the signal was sent at onset − 30 ms, during the burn.
There, `SIGSTOP`/`SIGKILL` took effect late. Our explanation is that delivery is done at a
priority below the prio-20 burn, but we did not trace it. Also, a broker thread blocked in
`MsgReceive` only stops when it leaves the kernel, which takes up to its 50 ms receive timeout. As a
result, the broker still acked `SAFETY_STOP` and those stall "PASS" results were not real. That smoke
run is not committed. This run uses the verified early injection.

## Results (exit 0, every case PASS)

Latency is stale onset → watchdog `PUMP_OFF`, 20 trials per case. min / median / p95 / max in µs,
nearest-rank.

| Case | Broker | Mode | Injection | onset→OFF | Notes |
|---|---|---|---|---|---|
| B-resolution | P3 | resolution | none | 9050 / 9808 / 10373 / 10407 | notify sent 276, failed 0 |
| B-baseline | P3 | baseline | none | 8861 / 9843 / 10462 / 10564 | OFF after the broker's `SAFETY_STOP` reply |
| B-pi_only | P3 | pi_only | none | 9103 / 9992 / 10234 / 10547 | as baseline |
| B-resolution-stall | P3 | resolution | SIGSTOP, hold 300 ms | 9073 / 9826 / 10411 / 10707 | local OFF; 80 notifications timed out (30 ms) |
| B-ipc_only-stall | P3 | ipc_only | SIGSTOP, hold 300 ms | 9311 / 9797 / 10223 / 10246 | local OFF; 80 timed out |
| **B-baseline-stall** | P3 | baseline | SIGSTOP, hold 500 ms | **500602 / 500951 / 501663 / 501951** | **deadline miss reproduced 20/20** |
| **B-pi_only-stall** | P3 | pi_only | SIGSTOP, hold 500 ms | **500740 / 501259 / 502266 / 502547** | **deadline miss reproduced 20/20** |
| B-resolution-kill | P3 | resolution | SIGKILL | 9065 / 9598 / 10021 / 10123 | broker gone: 268 notify failed |

Common to all B cases:

* Every trial ended with reason STALE (`reason=3` in `stale-trials.csv`).
* Thread health was 0.
* There were 0 actuator misses and 0 log drops.

In every case except the two baseline/pi_only stall cases:

* the watchdog had 0 misses;
* the invariant monitor (prio 14, 2 ms polling) saw 0 moments with the pump ON and data older than
  stale + 30 ms.

`B-baseline-stall` and `B-pi_only-stall` are the expected CP2 failure, reproduced on purpose:

* At onset + 105 ms the test checked the state. The pump was still ON with STOP_PENDING in every trial.
* The watchdog sat blocked in its `SAFETY_STOP` call to the frozen broker. This gave 480 watchdog
  misses per case, and
  the monitor flagged the pump ON with stale data (2407 and 2351 polls).
* OFF came only after `SIGCONT` at onset + 500 ms, when the broker replied. The OFF timestamp is after
  `resumed_ns` in every row.

So in baseline and pi_only, a stalled server holds the actuator ON for as long as it stays stalled.
This is by design: in these two modes the watchdog's `SAFETY_STOP_REQUEST` is the one call that the
shared contract leaves explicitly unbounded (`timeout_ns=0`, no `TimerTimeout`; `control.c` logs
`timeout_ns=0 path=baseline`). resolution and ipc_only switch OFF locally first and are unaffected by a
stalled or dead broker.

**Correction (2026-12-05).** An earlier version of this paragraph said that the 30 ms `TimerTimeout`
"did not fire" and guessed that the stopped broker had already received the message. That was wrong.
The kernel traces in `../p2trace-20261205/attempt-02/` show what actually happens in baseline:
* no timeout is armed;
* the watchdog is **SEND-blocked** for 490.4 ms because the stopped broker never called `MsgReceive`;
* on `SIGCONT` the broker's receive thread runs at the watchdog's priority, 40.

In resolution, only the notify thread blocks: it is SEND-blocked on the stopped broker and returns
ETIMEDOUT after 30.7–31.6 ms.

The no-broker suite (`p2ctl-console.txt`, `evidence-nobroker/`) passed all seven cases:

| Case | Result |
|---|---|
| CTL-MODE | baseline/pi_only refuse a NULL client (rc 22) |
| T07-C | onset→OFF max: resolution 11315 µs, ipc_only 11630 µs, normal 11374 µs (20/20 each) |
| T08-C-recovery | PASS |
| T08-C-race | 40 cycles: 25 latched, 15 not latched; 0 violations |
| T23-C-shutdown | total stop 102–228 µs; OFF at most 110 µs after the request |

## Cross check

`scripts/p2ctl_crosscheck.py` was run on `evidence-nobroker/` and on each `evidence/<run-id>/`. For
every trial it re-derives the latency from the raw `events-p2ctl.csv`: it pairs the watchdog
`STALE_DETECTED` with the next `PUMP_OFF` whose reason is STALE or IPC_FAIL. It then checks:

* that an M4 burn covers the onset;
* that the latency equals `stale-trials.csv`;
* that it is within 100 ms, except for baseline/pi_only stall, which must exceed it.

Result: `crosscheck: PASS` for all nine directories, with the same min/median/p95/max as the table.

## Limits

* This is component evidence for P2 with P3's real broker but a test-double sensor. It is not the
  integrated P1+P2+P3 run.
* CP1 (priority inversion on the broker's arm mutex, T16/T17 contention and the PI comparison)
  needs P3-07 (`TEST_ARM_CONTENTION`). P3-07 is P3's work and returns ENOTSUP in this broker, so CP1
  was not run.
* The CP2 miss here comes from a stalled server (SIGSTOP), not from a priority-inversion chain.
* The double and the watchdog keep a fixed phase, so the ~10 ms values sample one phase of the
  0–20 ms detection quantisation. The analytical bound in `timing_analysis.md` (22.5 ms) still applies.
* 20 trials per case on a one-core VM are measurements, not a WCET. There is no `.kev` kernel trace.
