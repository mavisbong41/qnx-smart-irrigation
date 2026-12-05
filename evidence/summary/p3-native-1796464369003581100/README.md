# P3 regression attempt — 2026-12-05

Native P3 suite 10/10 PASS and all twelve ordinary contention cases PASS after coordinator scheduling repair. Two cancellation cases FAIL against the unchanged 100 ms assertion: baseline 111.019 ms, ipc_only 116.461 ms. PI-only 94.718 ms and resolution 43.523 ms cancellation pass. Original data and failed analysis are preserved; missing load samples follow early assertion failure. The exact target deployment was retired after collection. Subsequent source shortens the broker poll slice from 10 ms to 1 ms; it does not relax client timeout/acceptance limits.

All source hashes, actual CSV/console data and positive QNX errno values remain unchanged. No trace was requested. Diagnostic mode used the documented development-root privilege for cross-process thread-state queries; the application P3 suite ran as qnxuser.
