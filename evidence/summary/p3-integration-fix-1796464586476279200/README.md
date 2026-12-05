# Integration-fix attempt — 2026-12-05

Final local-OFF and shutdown-state functional regression: four CP1 modes PASS, native P3 10/10 PASS, 83 APPLICATION packets, zero invalid, 24 event-query packets; all telemetry exits 0. Pump-state crosscheck PASS includes stale latch and actual OFF/SHUTDOWN after edge exit. This run used 10 ms broker cancellation slices; the subsequent targeted standalone diagnostic evaluates the later 1 ms slice. Task deadline misses remain recorded, so this is not full timing acceptance. Target cleanup completed.

Source/binary hashes and exact configurations are in manifest.json and the collected config files. Logs/capture/exit codes are actual vm1 execution as qnxuser, pinned to CPU 0 on the unchanged two-CPU image. One trial per mode; no .kev captured. CP2 is not requested in --cp1-only runs. CP1 and CP2 have exclusive test-channel ownership.

See docs/design/integration_fixes.md for the sequence of fixes and the remaining timing/trace/repeated-experiment requirements. Codex performed this work at Member C request; results are not independent student review.
