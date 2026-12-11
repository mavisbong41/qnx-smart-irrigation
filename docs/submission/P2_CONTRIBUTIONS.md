# Bong Zi Shan — P2 contribution record

Use this record when preparing the author contribution matrix in §4 and the
Git evidence for the implementation ZIP in §5 of the assignment brief.

| Contribution | Evidence for the report |
|---|---|
| Virtual pump state machine, dry/wet thresholds, stale latch, and three-sample recovery. | [Pump implementation](../../src/edge/control/pump_core.c) and [portable pump tests](../../tests/unit/test_pump_core.c). |
| QNX edge startup and shutdown, FIFO watchdog and actuator, and mode-specific safety notification. | [Edge entry point](../../src/edge/control/edge_main.c), [controller implementation](../../src/edge/control/control.c), and [controller design](../design/p2_control.md). |
| Bounded CPU stress and the integrated experiment workflow, shared with P1 and P3. | [CPU stress worker](../../src/stress/stress.c), [target run script](../../tests/integration/run_integrated.sh), and [one-vCPU SSH driver](../../scripts/run_onecpu_paired.py). |
| Native control tests and the one-vCPU rerun of the team's paired scenarios. | [Control component suite](../../tests/p2/p2_control_tests.c), [one-vCPU run and results](../../evidence/summary/onecpu-20261206/README.md), and [response-time analysis](../design/timing_analysis.md). |
| Concurrency review, timing analysis, and QNX comparison for the report. | [P2 literature notes and reading record](../literature/P2.md). |
| Demo explanation of task priorities and the pump shutdown deadline. | [Demo guide](DEMO_GUIDE.md), around 2:30 and 4:30. |

The [P2 implementation PR](https://github.com/mavisbong41/qnx-smart-irrigation/pull/2)
and the [one-vCPU acceptance PR](https://github.com/mavisbong41/qnx-smart-irrigation/pull/8)
show distinct implementation and verification work. The paired results cover
the integrated team system.

Codex drafted this record from repository evidence. Bong Zi Shan should review
it and confirm the final attribution and AI-use declaration for the report.
