# Initial P3-07 attempt

Actual QNX execution: the original eight P3 application probes PASS. Native
diagnostic trial 1 in each mode FAILS with EPERM (1) when the qnxuser harness
tries to open `/proc/<broker-pid>/as`. No real owner/waiter state was recorded,
so this attempt is not accepted as a contention PASS. Raw results are retained.
See `docs/design/p3_contention.md` for subsequent attempts and the final result.
