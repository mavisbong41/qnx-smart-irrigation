# Fresh combined QNX integration run

Run from Member C's committed source head `55ceb45` on QNX 8 vm1. See
`manifest.json` for exact source and binary hashes, `summary.json` for the
machine-checked result, and `results/` plus `host/` for original target and UDP
records. `cleanup-console.txt` records removal of this deployment's target files.

Functional smoke result: native P3 10/10, CP2 9/9 scenarios, CP1 4/4 modes,
218 real APPLICATION packets (zero invalid, unexpected-source or storage-drop),
13 telemetry process exits 0, and pump-state crosscheck PASS. The four CP1
shutdown OFF reports were observable. Broker outage cases may have no valid
snapshot during the latch; the crosscheck counts that as unknown, not observed
OFF. The host receiver was paused and rebound during the run.

This is one trial per scenario. The CP2 target logs record 144–167 watchdog
misses per case under this VM setup, so task timing and noninterference remain
unaccepted. No System Profiler `.kev` was captured in this run. The full repeated
experiment and trace review remain open; no deadline guarantee is inferred from
these smoke results.
