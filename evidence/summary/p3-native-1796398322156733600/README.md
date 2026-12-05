# P3-07 control-endpoint attempt

Actual QNX execution: eight original application probes PASS. Changing the
thread-status query from `/proc/<pid>/as` to the documented `/proc/<pid>/ctl`
still returns EPERM (1) to qnxuser; each mode's first diagnostic trial FAILS.
The VM permission issue was addressed in later attempts by using development
root for isolated diagnostics, without changing system permissions. Raw failed
results remain separate from subsequent PASS runs.
