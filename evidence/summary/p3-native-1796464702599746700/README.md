# Final P3 gate/cancellation regression — 2026-12-05

Native P3 suite: 10 PASS, zero FAIL/BLOCKED. Actual standalone contention suite:
12 ordinary contention + 4 cancellation cases PASS; independent analysis PASS
(contention-summary.json). SDK 8.0 strict qcc build, actual CPU-0 affinity and
cross-process thread-state verification. Diagnostic runs use development root;
the ordinary P3 application suite runs as qnxuser. No trace was requested.

This run uses immediate post-ARM lock readiness, explicit native coordinator
scheduling and 1 ms timed-lock cancellation slices. Original 30 ms client timeout,
100 ms cancellation allowance, 15 ms audit and 180 ms stress CPU work remain
unchanged. Cancellation observed ms: baseline 82.385, pi_only 90.273, ipc_only
56.350, resolution 86.334. Do not claim exact 30 ms wall-clock return or pump
safety acceptance from these standalone diagnostics. All source/binary hashes,
raw states/events/audit/IPC CSV and actual errno values are retained.

The earlier failed attempts 1796464124050056200 and 1796464369003581100 remain
separate and unchanged, with their exact target deployments later retired.
This accepted run cleaned its own target after analysis (cleanup-console.txt).
See docs/design/integration_fixes.md for actual P1/P2/telemetry integration,
remaining task deadline misses, repeated-experiment/trace gates and AI use.
