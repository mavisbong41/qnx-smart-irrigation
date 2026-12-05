# Final P3 native security/event regression — 2026-12-05

Executed `python host/run_p3_tests.py --target 192.168.56.101` on actual QNX 8.0
vm1 as qnxuser UID/GID 1000. Strict qcc build and native suite exit 0;
**10 PASS, 0 FAIL, 0 BLOCKED**. Source and binary hashes include the new security
test implementation; successful exact-target cleanup is recorded.

- RFC HMAC vector, authenticated reports/snapshot and existing rejection checks PASS.
- Extended security matrix: 15 checks, zero failures. Wrong role key, malformed
  version/reserved flags/header size, oversize, future time, role switching,
  forbidden ARM and invalid sensor/pump values are rejected. Exact 72-byte
  authenticated state is unchanged after the attacks.
- Three EDGE reconnects and three TELEMETRY subscription lifecycle cycles PASS.
  Old channels remain alive but receive no stale pulses; replacement registration
  delivers once, and no post-close notification is delivered.
- T15 real native SEND/REPLY timeouts return ETIMEDOUT; signal cancellation returns
  EINTR. Recorded SEND/REPLY durations are 30.242/34.263 ms for a 30 ms configured
  timeout; signal return is 2.977 ms. Follow-ups, cancellation/late-reply checks
  and normal child cleanup PASS. These are observations, not exact-deadline proof.

`results/p3-results.csv`, `results/t15-cases.csv`, target identity, logs, config
and manifest contain actual observations. No .kev was captured in this run.
Native telemetry/host/model evidence is in `p3-telemetry-1796458476239583700`.
Full team safety/paired experiment acceptance and independent student review
remain separate. Codex implemented/executed these P3 tests at Member C's request.
