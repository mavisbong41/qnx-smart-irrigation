# Initial successful native P3-07 diagnostic

Actual QNX 8.0 vm1 run: eight application probes PASS as UID 1000; four diagnostic
trials per mode PASS under development root, with the processes launched on
CPU 0. Raw state queries show server MUTEX, client REPLY and audit priority
10 versus inherited 40. This run preceded explicit per-thread affinity checks,
monotonic gate/mutex refinements and archive-space fixes. Its own source/binary
hashes are retained. It is not the full stale-to-pump-OFF acceptance experiment.
