# SIL demo guide

Use this guide alongside the 7:45 `QNX_DEMO.mp4` recording. The timestamps are
seek points within each segment.

| Seek to | What to look for | Repository reference |
|---|---|---|
| 0:30 | Published ESP32 irrigation design and its adaptation to a QNX virtual target. | [Application background](../literature/P1.md#section-31i-iot-edge-adaptation) |
| 1:15 | Three QNX processes and the pump safety path. | [System architecture](../spec/00_MASTER_SPEC.md) |
| 2:00 | P1's periodic sensor, timed moisture dropout and fault acknowledgment. | [Sensor module](../../src/edge/sensor/README.md), [target results](../../evidence/summary/p1-qnx8-20261205/p1-results.csv) |
| 2:30 | Task priorities and the 100 ms pump-off deadline after moisture becomes stale. | [Timing analysis](../design/timing_analysis.md) |
| 3:15 | Authenticated IPC, timeout behavior and native QNX tests. | [IPC design and tests](../design/p3_ipc.md) |
| 4:00 | CP2 baseline with a stalled broker. `STALE_DETECTED` precedes a late `PUMP_OFF`. | [CP2 runner](../../tests/integration/run_integrated.sh) |
| 4:30 | CP2 resolution. The watchdog can switch the pump OFF locally while the broker is stalled. | [Controller design](../design/p2_control.md) |
| 4:45 | CP1 comparison. The low-priority mutex owner is delayed by CPU load in baseline. | [CP1 runner](../../tests/integration/run_cp1.sh) |
| 5:15 | Read-only host dashboard showing stale moisture and the pump OFF. | [Telemetry guide](../design/p3_telemetry.md) |
| 5:45 | Momentics System Profiler timeline and trace review. | [Trace evidence](../POST_MERGE_ACCEPTANCE.md#representative-kernel-traces) |
| 6:30 | The 61-trial one-vCPU matrix and its baseline versus resolution results. | [One-vCPU report](../../evidence/summary/onecpu-20261206/README.md) |
| 7:00 | FreeRTOS, µC/OS-II and QNX Neutrino comparison. | [P1](../literature/P1.md), [P2](../literature/P2.md) and [P3](../literature/P3.md) literature notes |

## Follow the timing evidence

The terminal segment shows individual demonstrations. The one-vCPU report
summarizes the separately recorded 61-trial matrix with mode-specific pass
criteria. In baseline, a deliberate miss of the 100 ms deadline satisfies the
test criterion. In resolution, shutting off within 100 ms satisfies it.

Start with the [CP1 checker output](../../evidence/summary/onecpu-20261206/cp1-safety.json)
or the [CP2 trial CSV](../../evidence/summary/onecpu-20261206/integrated-trials.csv)
to inspect individual trials. For sensor recovery, the
[recovery checker output](../../evidence/summary/onecpu-20261206/integrated-recovery.json)
records when three distinct valid readings allowed the safety latch to clear.
The [build and run instructions](../../README.md#one-vcpu-target-over-ssh-p2-vm)
describe how to reproduce the paired matrix on a QNX target.
