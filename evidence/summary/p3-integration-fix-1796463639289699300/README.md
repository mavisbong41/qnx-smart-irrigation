# Integration-fix attempt — 2026-12-05

Native P3 10/10 PASS and stale-latch telemetry alignment PASS. CP1 overall FAIL: run IDs lacked -t01, so P1 emitted fault trial 0 while the fresh broker ARM was trial 1. All original failures and zero-CPU audit timeouts are preserved. The runner suffix was corrected for later attempts. Target cleanup completed.

Source/binary hashes and exact configurations are in manifest.json and the collected config files. Logs/capture/exit codes are actual vm1 execution as qnxuser, pinned to CPU 0 on the unchanged two-CPU image. One trial per mode; no .kev captured. CP2 is not requested in --cp1-only runs. CP1 and CP2 have exclusive test-channel ownership.

See docs/design/integration_fixes.md for the sequence of fixes and the remaining timing/trace/repeated-experiment requirements. Codex performed this work at Member C request; results are not independent student review.
