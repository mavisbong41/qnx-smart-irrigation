# QNX kernel traces of the P2 broker-stall cases, 2026-12-05 (target clock 2026-12-04 UTC)

The first `.kev` kernel traces of this project. They cover two P2 component cases against P3's real
broker, B-baseline-stall and B-resolution-stall, with 3 trials each.

Until now `tracelogger` gave `Operation not permitted` for `qnxuser` (see
`target-20261203-singlecore/`). For this run the team member added the session's SSH key to `root` on
the VM, and `tracelogger` was run as root. The tests themselves still ran as `qnxuser`.

* Binaries: the same `p2_control_tests` and `ipc_security_broker` as `../p2broker-20261205/`
  (cksum `108633129` and `4119221176`, equal to `host-build-cksum.txt`).
* Commit: `commit.txt`.
* `run_broker_cases.sh` gained an optional case filter. Nothing else changed.
* Target: one-vCPU QNX 8.0.0 VM (`target-info.txt`).
* Decoding: `.kev` files were decoded on the host with the SDP's
  `host/win64/x86_64/usr/bin/traceprinter.exe` and summarised by `scripts/p2_kev_analyze.py`. The
  decoded text (about 100 MB per trace) is not committed; re-create it with
  `traceprinter -f X.kev > X.txt` after `gunzip`.

## attempt-02 (valid)

```sh
# as root, while the case runs as qnxuser in another session:
on -p 25 tracelogger -w -k 64 -b 512 -s 20 -f /dev/shmem/<case>.kev
# as qnxuser:
sh run_broker_cases.sh 3 <case>
```

`tracelogger` ran at priority 25:
* above the M4 burn (20), so it can drain the kernel buffers during a burn;
* below the broker (26) and every P2 control thread (30–40).

It wrote to RAM (`/dev/shmem`), and the file was copied off afterwards. The largest gap between
consecutive events is 121 ms, and every such gap is an idle stretch (`THRUNNING` idle → interrupt),
not a hole during a burn. The m4_stress thread shows 540.0 ms RUNNING in each trace, which is
3 × 180 ms as configured.

Both cases passed under tracing (`b2-console-*.txt`), and `scripts/p2ctl_crosscheck.py` passes on both
`evidence/<run-id>/` directories:

| Case | Result |
|---|---|
| baseline-stall | 3/3 deadline miss reproduced, onset→OFF 500977–501195 µs |
| resolution-stall | 3/3 local OFF, 9588–10785 µs |

What the traces show (`*-analysis.txt`):

**B-baseline-stall**
* The watchdog (`ctl_watchdog`, priority 40) calls `MsgSendv` to the broker and is
  **SEND-blocked** for 490.38 / 490.37 / 490.32 ms, one per trial.
  * No `TimerTimeout` is armed before that send. The baseline `SAFETY_STOP_REQUEST` is unbounded by
    design (`timeout_ns=0`).
  * For the whole interval the broker's receive thread (tid 1) is STOPPED (`SIGSTOP`), so it never
    calls `MsgReceive`.
  * The send returns normally after `SIGCONT`.
* On `SIGCONT` the broker's receive thread becomes READY and runs **at priority 40**. Its own
  priority is 26, and it was stopped at 32. So it inherits the watchdog's priority on receipt of the
  message. This is Becker et al.'s rule R8 (see `docs/literature/P2.md`).
* During the 490 ms the watchdog cannot run its 20 ms jobs. This matches the `wd_miss=480` over 20
  trials in `../p2broker-20261205/`.

**B-resolution-stall**
* The watchdog never blocks on IPC: 0 SEND/REPLY-blocked intervals ≥ 1 ms.
* Only the notification worker (`ctl_notify`, priority 32) talks to the broker. While the broker is
  stopped, 12 of its calls are SEND-blocked with a 30 ms `TimerTimeout` armed, and each returns
  `-1 errno=260` (ETIMEDOUT) after 30.69–31.59 ms.
* Watchdog dispatch latency (READY→RUNNING): median 9.3 µs, max 836.9 µs over 337 releases.
* **Preemption:** 27 watchdog releases fall inside the three M4 burn windows (about 185 ms each), 9
  per burn as expected for a 20 ms period. Each was dispatched within at most 61.0 µs, i.e. the
  priority-40 watchdog preempts the priority-20 burn on the single CPU.

## attempt-01 (invalid, kept)

Same cases and binaries, but `tracelogger -w -s 20 -f -` was streamed to the host over `ssh` at its
default priority. During every M4 burn the trace has a hole of 159–167 ms that starts at a
`BUFFER_END`: tracelogger runs below priority 20, so it could not drain the kernel buffers while the
burn ran, and those events were lost. The buffer sequence numbers have no gaps, so the loss is
invisible unless you check the time gaps.

The analysis from these files is misleading. For example, it shows the m4_stress thread "RUNNING"
for 1.38 s and the watchdog with no IPC block at all. It is kept only as a record of the mistake.
Both cases still passed and the cross check passes on their raw logs. Only the trace is unusable.

## Limits

* Two cases, 3 trials each, one VM. These traces explain the mechanism; they are not a statistical
  sample.
* The traced runs are not the 20-trial runs of `../p2broker-20261205/`. They are new runs of the
  same binaries.
* `tracelogger` at priority 25 adds a small load above the burn. It is below every control thread.
* CP1 (priority inversion on the broker mutex) is still not covered. It needs P3-07.
