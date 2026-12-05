# Integration-fix attempt — 2026-12-05

All four CP1 functional scenarios and native P3 10/10 PASS after deterministic ARM readiness. Stale-latch alignment PASS; 80 APPLICATION packets, zero invalid. This capture predates the subsequent clean-shutdown report/checker extension; the earlier alignment result only assessed latch intervals. See the later 1796464586476279200 run for shutdown OFF. Task deadline misses remain in raw CONTROL_STATS. Target cleanup completed.

Source/binary hashes and exact configurations are in manifest.json and the collected config files. Logs/capture/exit codes are actual vm1 execution as qnxuser, pinned to CPU 0 on the unchanged two-CPU image. One trial per mode; no .kev captured. CP2 is not requested in --cp1-only runs. CP1 and CP2 have exclusive test-channel ownership.

See docs/design/integration_fixes.md for the sequence of fixes and the remaining timing/trace/repeated-experiment requirements. Codex performed this work at Member C request; results are not independent student review.
