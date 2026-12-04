# Early traced P3-07 attempt — retained failures/exclusions

Actual QNX 8.0 execution: eight application probes PASS; all 16 native harness
cases report PASS. Independent analysis is **FAIL** because ipc_only cancellation
trial 4 used 26.438696 ms audit CPU versus 15 ms configured, exceeding the
predeclared +5 ms tolerance. The cause is unestablished. All CSV observations
remain unchanged; do not merge these samples with untraced timing statistics.

Four genuine .kev files were captured and QNX traceprinter parsed each with
exit 0. The retained trace verification and unmodified thread-event excerpts
record actual states, priorities and CPU-0 running transitions. However, a later
scan found ephemeral test-key fragments from key-file reads in the wide capture.
Those raw .kev/decoded-text copies and the sensitive partial archive were removed,
as was the retired target deployment. They are excluded from the submission.
Hashes and non-secret observations remain to identify the excluded attempt.

The original archive also hit the VM's 63 MB disk partition limit. The same
target results were recovered via a RAM archive and separate file downloads,
without rerunning/replacing observations. The manifest records that recovery.
An accepted, gated capture is in `p3-native-1796399244203901400`; its actual
capture window starts after key loading and the key-fragment scan passes.
