# Wong Zi Qi — P1 contribution record

Use this record when preparing the author contribution matrix in §4 and the
Git evidence for the implementation ZIP in §5 of the assignment brief.

| Contribution | Evidence for the report |
|---|---|
| Simulated moisture, temperature and humidity, with a seeded stream, planned dropout and rejection of invalid readings. | [Portable sensor implementation](../../src/edge/sensor/sensor_core.c) and [host tests](../../tests/unit/test_sensor_core.c). |
| Periodic QNX acquisition, priority-inheriting ring protection, coherent snapshots and native anomaly/fault pulses. | [Native sensor implementation](../../src/edge/sensor/sensor.c) and [target test suite](../../tests/qnx/p1_sensor_tests.c). |
| Component validation of the timer, filter, concurrent readers and dropout recovery. | [T02–T05 verdicts and timing evidence](../../evidence/summary/p1-qnx8-20261205/README.md). |
| Literature work on the irrigation adaptation, the PASAN concurrency case and FreeRTOS. | [P1 literature notes](../literature/P1.md). |
| Recorded demonstration of the sensor and fault-injection behavior. | [Demo guide](DEMO_GUIDE.md), especially the sensor segment around 2:00. |
| Documentation and evidence handoff. | [PR #11](https://github.com/mavisbong41/qnx-smart-irrigation/pull/11) and the follow-up component logs and timing checks linked above. |

The original P1 implementation, portable and target tests, results, and
literature notes were submitted together in [commit `3dcfa40`](https://github.com/mavisbong41/qnx-smart-irrigation/commit/3dcfa40).
The [one-vCPU matrix](../../evidence/summary/onecpu-20261206/README.md) records the integrated team's results.

Codex assisted with the README, demo guide, P1 validation and contribution
documentation, and cross-checking the saved QNX logs. Include that use when
finalizing the report's AI declaration.
