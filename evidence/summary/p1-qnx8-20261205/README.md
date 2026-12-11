# P1 validation on QNX8

The target ran QNX 8.0.0 on VirtualBox with two virtual CPUs. See
[target information](p1-target-info.txt) and the
[unmodified suite result CSV](p1-results.csv) from `./qnx_tests p1 --out p1-results.csv`.
The x86-64 binary was built with QNX SDP 8.0 and `qcc -Vgcc_ntox86_64` from the
Part A working tree based on `3af7406`. Its SHA-256 is
`d5ab450eee8acfd1a3e79735f5bcf994dcf115e72c447b390714d22e2aedf515`.

The separate Windows/MinGW run passed 34 config assertions and 901 portable
sensor assertions. The guest suite passed all four target cases. T02 observed
eight timer-driven samples and a maximum interval error of 4.367 ms relative to
the 100 ms schedule. T05 ran twice on the same sensor context, received four
anomaly pulses and validated the test harness acknowledgment and freshness checks.
These observations characterize the test VM.

A separate normal-mode smoke run paired P1 with P2 from `364c872` in an isolated
build. The virtual pump turned ON for dry soil and OFF for wet soil, and the
process exited with status 0. All 40 acquisition jobs and 40 filter jobs finished
within their deadlines. The P2 watchdog recorded 50 misses, including 46 skipped
releases. The broker and telemetry were outside this smoke run, and the
two-vCPU target leaves the single-vCPU baseline and resolution trials open.

## Component test logs

The following files were copied from the saved QNX run
`evidence/p1-validation.Ux3xAE/`. The directory names match the `logs=` fields
in the suite result CSV. T03 reports its fixture checks in that CSV.

| Test | Event log | Job log |
|---|---|---|
| T02 periodic sampling | [Events](p1-periodic-DjhgrK/events-edge-sensor.csv) | [Jobs](p1-periodic-DjhgrK/jobs-edge-sensor.csv) |
| T04 concurrent readers | [Events](p1-readers-wUyG11/events-edge-sensor.csv) | [Jobs](p1-readers-wUyG11/jobs-edge-sensor.csv) |
| T05 dropout and recovery | [Events](p1-fault-AkEWiN/events-edge-sensor.csv) | [Jobs](p1-fault-AkEWiN/jobs-edge-sensor.csv) |

The combined P1/P2 smoke logs remain in the local run directory. See the
[one-vCPU report](../onecpu-20261206/README.md) for the later integrated trials.

## Timing checks from the saved logs

Run the [P1 evidence checker](../../../src/edge/sensor/check_evidence.py) from
the repository root to recalculate the timer and dropout values below.

```sh
python src/edge/sensor/check_evidence.py evidence/summary/p1-qnx8-20261205/p1-results.csv
```

For a fresh capture, pass its `p1-results.csv` and keep the event-log
directories beside it under the names recorded in `logs=`. The checker emits
T02 and T05 timing in nanoseconds and returns a nonzero exit code when the
release times, acknowledgment, or restoration records disagree. Use the
[target validation steps](../../../src/edge/sensor/README.md#reproduce-p1-validation)
to capture new QNX results.

In T02, the eight `SENSOR_RELEASE` timestamps yield seven adjacent intervals.
The largest absolute difference between one interval and the nominal 100 ms
period was **4.367330 ms**, matching the suite result. Use `mono_ns` from the
event log and divide each timestamp difference by 1,000,000 to get milliseconds.

In T05, match `SENSOR_FAULT` to `FAULT_ACK` by `sample_seq`. Each acknowledgment
reported `trial=7 rc=0`. Then match the first `SENSOR_RESTORED` after that fault.

| Fault sample sequence | Fault to acknowledgment | Fault to restored moisture |
|---|---:|---:|
| 4 | 0.614080 ms | 781.593401 ms |
| 19 | 0.769395 ms | 799.653120 ms |

Across the three job logs, all 46 acquisition jobs and 46 filter jobs finished
by their recorded deadlines. The largest logged `cpu_ns` was 0.478491 ms for
acquisition and 0.129316 ms for filtering. The largest `finish_ns - release_ns`
was 19.775760 ms for acquisition and 1.269233 ms for filtering. These are
observed component costs and response times on the two-vCPU VM. The integrated
report separately measures the stale-onset-to-pump-OFF deadline.
