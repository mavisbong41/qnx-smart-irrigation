# P3 regression attempt — 2026-12-05

Native P3 suite 10/10 PASS. Overall standalone contention diagnostic FAIL: fixed-delay state sampling observed READY instead of the required MUTEX/SEM waits in some trials. Source later replaces fixed sleeps with explicit scheduling coordination; no failed samples were replaced. The exact old target deployment was retired after collection; see retired-cleanup-console.txt.

All source hashes, actual CSV/console data and positive QNX errno values remain unchanged. No trace was requested. Diagnostic mode used the documented development-root privilege for cross-process thread-state queries; the application P3 suite ran as qnxuser.
