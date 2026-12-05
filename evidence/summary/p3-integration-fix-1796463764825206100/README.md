# Integration-fix attempt — 2026-12-05

Native P3 10/10 PASS; all nine real P1/P2/P3 CP2 safety smoke cases PASS; stale-latch alignment PASS, 214 APPLICATION packets and zero invalid packets. Overall FAIL because pi_only CP1 received LOCK_ATTEMPT before its late timer-based LOCK_HELD; other three CP1 modes passed. Later source acquires on acknowledged ARM readiness. Watchdog misses are explicitly recorded in integrated-trials.csv; safety PASS is not all-task timing PASS. Target cleanup completed.

Source/binary hashes and exact configurations are in manifest.json and the collected config files. Logs/capture/exit codes are actual vm1 execution as qnxuser, pinned to CPU 0 on the unchanged two-CPU image. One trial per mode; no .kev captured. CP2 is not requested in --cp1-only runs. CP1 and CP2 have exclusive test-channel ownership.

See docs/design/integration_fixes.md for the sequence of fixes and the remaining timing/trace/repeated-experiment requirements. Codex performed this work at Member C request; results are not independent student review.
