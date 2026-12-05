# P3-07 native broker contention

Implemented on branch `feature/p3-ipc-security`, task base `35d863c`. Public
headers, message payloads, configuration schema and P1/P2 source are unchanged.
The shared Makefile additions and the integration handshake need team review
before merge. This is the Member C component diagnostic, not T16–19 pump safety
acceptance or the required repeated full-system experiment.

## Broker implementation

`src/broker/contention.c` creates the actual shared audit mutex with explicit
NONE for baseline/ipc_only and INHERIT for normal/pi_only/resolution. The existing
`rt_mutex_init` sets and reads back the pthread protocol; startup fails on error.
The audit worker at FIFO priority 10 owns this mutex, advances a real protected
audit generation and performs the configured finite thread-CPU workload. Native
diagnostics use the agreed 15,000 us audit and 180,000 us stress budgets unchanged
in every mode. The server reads the generation under the same mutex.

Only an authenticated TEST role can ARM in experiment modes. Payloads must have
the existing 16-byte shape, a reference time 20–2000 ms in the future, and budgets
equal to the loaded config. Overlapping arms return EBUSY. ARM is acknowledged
before releasing the audit worker. An unsuccessful reply aborts the prepared arm.
The worker now acquires after ARM acknowledgement and announces actual LOCK_HELD
readiness, then blocks on the release gate. Earlier implementation/results used
a timer wake 20 ms before the reference; integrated testing exposed a late wake
where the high request preceded LOCK_HELD. That failed attempt is retained.
The gate still controls release and the same configured audit CPU work in every
mode. In the standalone diagnostic the reference is an orchestration time, not
an observed stale onset; the integrated harness derives actual stale onset.

An armed TEST GET_SNAPSHOT deliberately exercises the same mutex in every mode.
Baseline/pi_only SAFETY_STOP_REQUEST also enters it. Fixed-mode safety ACKs
bypass the injected hold, while actual local pump-OFF remains P2's responsibility.
Ordinary snapshot/session state is still owned by the single receiver; the audit
worker does not mutate pump/sensor snapshots.

The receiver uses 1 ms monotonic timed-lock slices, with a 2-second outer cutoff.
The earlier 10 ms slicing produced two cancellations above the unchanged
100 ms diagnostic limit during integration regression; those failures remain
recorded. Shorter slices increase opportunities to observe actual unblock state;
they do not change the configured 30 ms client timeout or promise exact return.
Between slices it checks the real message's UNBLOCK flag. On cancellation it
abandons dispatch without committing the request and returns to MsgReceive to
service the actual kernel pulse through the production unblock handler. No
deferred worker keeps rcvid or replies later. This polling interval contributes
to observed cancellation latency; TimerTimeout is not an exact wall-time bound.
Audit release gates and CPU work have independent finite guards. All audit
logging and file I/O occur after releasing the experimental mutex; saved capture
timestamps identify actual lock acquisition/release, not delayed log-write time.

## Private integration handshake

The harness owns the contract name `scse3143.irrigation.test.v1` and handles
native `_IO_CONNECT` requests while another priority-15 thread sends ARM. Broker
discovery is bounded. Pulse values identify monotonically increasing arm trials,
starting at 1 per broker process. Full timestamps are saved in CSV.

The broker publishes its PID, receiver/audit TIDs, control chid and selected
protocol in `<evidence-dir>/p3-broker-meta.csv` during startup. The diagnostic
attaches a private side connection to this control chid. This is a test-only
local discovery mechanism, not a public IPC/wire change. P2's integration runner
must agree on reading this metadata or jointly revise discovery before use.

1. ARM and receive ACK; wait for LOCK_HELD (+5).
2. Release the priority-40 authenticated diagnostic request. The application
   broker retains QNX message-driven priority inheritance and emits
   BROKER_LOCK_ATTEMPT (+6) immediately before mutex acquisition.
3. Coordinator briefly lowers itself below the audit owner so the actual server
   and owner can reach their waits, then restores priority 42. Query real `/proc`
   thread states: server MUTEX priority 40, client REPLY
   priority 40, audit SEM priority 10 (NONE) or 40 (INHERIT).
4. Post the local diagnostic stress semaphore and send RELEASE_TEST_LOAD (+7) to
   the broker's separate control channel. Its priority-42 listener posts the
   audit release semaphore, then blocks. The control channel has FIXED_PRIORITY;
   it neither disables inheritance on the application channel nor donates 42 to
   the audit owner. A semaphore introduces no mutex-priority donation.
5. Coordinator yields to the equal-priority gate listener, which posts the low
   gate and blocks. Coordinator samples both lower-priority workers READY before
   their CPU work, then blocks until request and
   stress complete. Actual THRUNNING events, not wake-event emitting CPUs,
   confirm relevant threads run on CPU 0 in the trace.

The integrated adapter in `src/stress/harness.c` now reads this same metadata
and attaches directly to the private gate chid; the named application channel
is never used for RELEASE_TEST_LOAD. `IRR_CP1_HARNESS=1` enables the P2-owned
stress worker/harness inside telemetry, only in experiment modes. Ordinary
CP2 runs use `m4_load` with this option unset: the test-channel name has one owner.
`tests/integration/run_cp1.sh` uses a fresh broker per mode and run IDs ending
in `-t01`, so P1's fault-ack index and the broker's first ARM index both equal 1.

The control worker remains priority 12 for discovery/snapshot/ARM. In fixed
modes a separate priority-40 probe waits until ARM is acknowledged and the audit
lock is held, then issues TEST GET_SNAPSHOT with the configured 30 ms timeout.
This exercises residual mutex contention without moving IPC onto the local
watchdog. ipc_only may time out; that actual result is logged. Baseline/pi_only
use the real watchdog's broker-dependent request. The priority-42 listener
releases the private gate, starts the real P2 stress worker, signals the verdict
condition and blocks. Completion requires actual stress CPU work and, when used,
the diagnostic return. The broker generation/audit logs must also be checked.
These are integration adaptations for joint P1/P2/P3 review, not new wire APIs.

The standalone harness's priority-20 load is P3 test infrastructure. Production
M4 stress in `src/stress/` remains P2-owned and is not replaced. This diagnostic
does not fabricate or drive a physical pump. TEST_START_STRESS and
TEST_INJECT_SENSOR_FAULT remain ENOTSUP. TEST_STATUS reports armed/held and zeros
for stress_started/reserved: the broker does not infer that external stress ran
merely because its own release gate opened.

## Run and evidence

```powershell
python host/run_p3_tests.py --target 192.168.56.101 --contention
# Separate traced run; raw binaries stay in Git-ignored evidence/p3-raw-*.
python host/run_p3_tests.py --target 192.168.56.101 --contention --trace
python host/analyze_p3_contention.py evidence/summary/p3-native-1796398871065890900
python host/inspect_p3_traces.py evidence/summary/p3-native-1796399244203901400 evidence/p3-raw-1796399244203901400
```

The VM has two vCPUs. `on -C0` sets both runmask and inherit mask for the
diagnostic processes; server/audit/gate/request/stress verify their own mask.
The original eight application probes run as qnxuser (1000). This VM denies
qnxuser `/proc` queries with EPERM, so the isolated broker/harness diagnostics
run under development root, with separate owner-0600 key copies. No system
permissions, SSH settings, global scheduling policy or VM CPU count are changed.
Diagnostic UID and actual target identity are recorded. Do not describe the
root-only introspection run as least-privilege application acceptance.

Latest untraced results, `p3-native-1796398871065890900`:

| Mode | Protocol | Diagnostic trials | Median IPC ms | Maximum IPC ms | Cancellation ms |
|---|---|---:|---:|---:|---:|
| baseline | NONE | 3 | 199.849 | 201.137 | 32.837 |
| pi_only | INHERIT | 3 | 17.994 | 18.375 | 32.981 |
| ipc_only | NONE | 3 | 200.037 | 201.245 | 32.664 |
| resolution | INHERIT | 3 | 17.491 | 17.736 | 32.926 |

All 12 contention and 4 cancellation cases passed, as did the eight application
regressions. Analysis independently checks budgets (+5 ms declared tolerance),
generation, authenticated response size, real states/priorities, CPU and observed
execution order: NONE medium work finishes before low audit CPU starts; INHERIT
audit finishes before medium work starts. Fixed-mode safety ACKs also succeed
while the audit gate remains held; that is not a pump-OFF timing measurement.

The separate traced run `p3-native-1796398592436971500` produced four genuine
`.kev` files, parsed with QNX traceprinter. Extracted events confirm actual
server THMUTEX, client THREPLY, medium priority 20 and audit priority 10/40,
with relevant THRUNNING transitions on CPU 0. Raw traces and complete decoded
text for the accepted replacement capture remain in
`evidence/p3-raw-1796399244203901400/`; hashes, event counts and small unmodified
excerpts are curated beside its logs. System Profiler visual review is still
pending. No trace is generated or edited by Python.

That traced run is **not an overall timing PASS**: ipc_only cancellation trial 4
recorded audit CPU 26.439 ms versus 15 ms configured, beyond the predeclared +5 ms
tolerance. It remains FAIL in analysis, with all raw observations retained. The
cause of that CPU-accounting/workload overrun is not established; do not attribute
it definitively to tracing or merge it into untraced statistics. Its original
archive also filled the 63 MB disk partition; the same target results were
recovered via RAM and each trace downloaded separately, without rerunning or
replacing observations. The runner now uses a RAM archive and removes only its
own successful temporary deployment after validation.

An additional scan found ephemeral test-key fragments in that early wide capture,
because it included the diagnostic's key-file reads. Those sensitive raw `.kev`,
decoded-text and partial archive copies were removed, together with their retired
target deployment. Non-secret CSV, hashes, event excerpts and failure metadata
remain. This is a documented exclusion, not a modified or replacement trace.

The accepted gated capture `p3-native-1796399244203901400` starts tracelogger in
passive daemon mode. Only after all key loads does the native harness issue
TraceEvent(START); it issues STOP before teardown. Native requests and contention
are inside the capture window. The runner scans each raw trace against every
8-byte window of the fresh ephemeral role keys without printing key material.
This run has 8 application + 16 diagnostic cases PASS, analysis PASS, four trace
verifications PASS and key-fragment scan PASS. Median IPC ms: baseline 202.974,
pi_only 18.360, ipc_only 201.358, resolution 18.434. Its raw files remain local
and Git-ignored for final source-package preparation. The prior timing failure
and sensitive-capture exclusion are retained separately.

Earlier attempts `1796398253032671000` and `1796398322156733600` retain the
non-root query failures. `1796398398481189700` retains the initial successful
untraced diagnostic, before explicit per-thread affinity checks and monotonic
mutex/gate refinements. Every attempted run remains separate.

## Remaining acceptance and contribution

P1/P2 integration must use actual sensor dropout, observed stale onset, pump ON
precondition, P2-owned stress and real safe-OFF timestamps. T16–19, 10/10/5/5
full-system trial counts, T21, full integrity comparison, normal production task
inventory and System Profiler review remain pending. A 3-trial diagnostic median
is descriptive, not a proven response-time/WCET bound. Telemetry/UDP/dashboard
and GenAI are subsequent P3 work.

Codex implemented the broker component, native diagnostic, runner/analysis and
documentation and executed actual builds/tests at Member C's request. Member C
provided the environment and authorization; independent personal/team review is
not claimed. Recorded runs used uncommitted source based on `35d863c`; see Git
history for the subsequent implementation, test, tooling and evidence commits.

Official references: [mutex monotonic timed lock](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/pthread_mutex_timedlock.html),
[current versus assigned priority](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.prog/topic/overview_SCHEDS.html),
[CPU affinity via on](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/o/on.html),
[thread status](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.prog/topic/process_DCMD_PROC_TIDSTATUS.html),
[trace capture](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/t/tracelogger.html),
[trace decoding](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/t/traceprinter.html).
