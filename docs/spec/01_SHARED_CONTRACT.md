# Shared interface and protocol contract v1

Freeze this contract before parallel coding. Implementation details below are design decisions, not lecturer-prescribed values. All names and fields are normative for this project; changes require all owners' review and version update.

## 1. Build and process lifecycle
One root Makefile: `make all` cross-builds `build/qnx/irrigation_edge`, `ipc_security_broker`, `telemetry_genai_client`, `qnx_tests`; `make test-host` runs portable codec/logic tests (not QNX evidence), `make test-qnx` builds target test binary; scripts documented for deploy/run/collect.
All three binaries take `--config PATH --run-id ID --mode MODE`; modes normal, baseline, pi_only, ipc_only, resolution. Same agreed `run-id` (numeric u64 nonce plus human-readable directory name) and config for a run. Broker starts first, edge starts second, telemetry/harness last; readiness handshake, bounded retry and fail-safe OFF on startup failure. Shutdown signal sets stop flag, unblocks waits safely, joins workers, destroys timers/channels/mutexes, flushes logs. No detached orphan threads. Host starts before telemetry when needed; optional host loss tolerated. Never call blocking IPC or filesystem I/O while holding an edge data lock.

## 2. C module API (headers under include/irrigation/)
Use opaque context types; main owns their lifecycle. `int` functions return 0 or positive errno-style code, unless explicitly a count; do not mix with native QNX -1/errno. Thread functions use POSIX signatures. Times are unsigned nanoseconds in one QNX `CLOCK_MONOTONIC` boot domain; temperature signed centi-degrees, moisture/humidity unsigned basis points (0..10000); no floats on wire.

```c
typedef struct {
    uint64_t seq, sampled_ns, published_ns, last_valid_moisture_ns;
    uint16_t moisture_bp, humidity_bp;
    int16_t temp_centi;
    uint16_t quality_flags; /* VALID=1, FILTERED=2, OUTLIER=4, STALE=8, FAULT=16 */
} sensor_snapshot_t;
typedef struct sensor_ctx sensor_ctx_t;
typedef struct control_ctx control_ctx_t;
typedef struct ipc_client ipc_client_t;
typedef struct run_config run_config_t;
typedef enum { PUMP_OFF=0, PUMP_ON=1, PUMP_FAULT_LATCHED=2 } pump_state_t;
typedef enum { REASON_BOOT=0, REASON_DRY=1, REASON_WET=2,
    REASON_STALE=3, REASON_IPC_FAIL=4, REASON_RECOVERED=5,
    REASON_SHUTDOWN=6 } pump_reason_t;
typedef struct {
    uint64_t seq, changed_ns, last_valid_moisture_ns;
    uint16_t moisture_bp, state, reason, flags;
} pump_snapshot_t;
int sensor_create(sensor_ctx_t **out, const run_config_t *cfg, int anomaly_coid);
int sensor_start(sensor_ctx_t *s);
int sensor_latest(sensor_ctx_t *s, sensor_snapshot_t *out);
int sensor_wait_next(sensor_ctx_t *s, uint64_t after_seq,
                     uint64_t abs_mono_ns, sensor_snapshot_t *out);
void sensor_stop(sensor_ctx_t *s);
void sensor_destroy(sensor_ctx_t *s);
int control_create(control_ctx_t **out, const run_config_t *cfg,
                   sensor_ctx_t *s, ipc_client_t *client);
int control_start(control_ctx_t *c);
int control_snapshot(control_ctx_t *c, pump_snapshot_t *out);
void control_stop(control_ctx_t *c);
void control_destroy(control_ctx_t *c);
```
`ENODATA` before initial valid snapshot, `ETIMEDOUT` on wait expiry, `ECANCELED` on shutdown. Snapshot copy is coherent under mutex, condition predicate checked in a loop. Monotonic condvar clock if supported; verify on target or document clock-conversion strategy and test. Freshness is derived from last genuine valid moisture acquisition; other sensors/invalid samples never refresh it. Filter consumes raw ring, publishes latest valid snapshot; on moisture dropout temperature/humidity may continue but moisture valid bit and timestamp must correctly reflect loss. Atomically publish freshness/pump latch for safety path if needed; validate consistency and bounded latency. P2 owns virtual pump state transition function; no competing module directly writes pump state.
`PUMP_FAULT_LATCHED` means physical-model output OFF. Startup stays OFF until valid data. At/below 2000 -> ON, at/above 8000 -> OFF, middle retains state. Once stale, latch OFF; after three consecutive fresh accepted moisture samples, clear latch to OFF and reevaluate. Any stale/invalid condition takes precedence over ON; late IPC reply cannot restart pump. 
Use condition wait for actuator wakeup on new snapshot or periodic deadline, plus independent monotonic watchdog check (20 ms). Anomaly pulses are advisory wakeups, not authenticated commands.

## 3. Native IPC service
Broker named `scse3143.irrigation.v1` via `name_attach(NULL,...,0)`; clients `name_open`; `MsgSend`/`MsgReceive`/`MsgReply`; handle reserved system messages as required by QNX. Check native return values. Receive buffer union large enough for `_pulse` and maximum frame; `rcvid==0` is a pulse, >0 is a request, <0 error. Read actual lengths from message info; reject truncation/oversize safely. Never reply to pulse. For disconnect use server-side scoid cleanup and remove client registrations. For unblock, coordinate reply/cancel exactly once; see P3. Do not make up success for expired requests.
Application message type > `_IO_MAX` (512+). Protocol uses explicit little-endian encoding (target x86_64 agreed); no C struct padding as wire format. Max payload 256 bytes. 40-byte header plus payload plus 32-byte HMAC tag, max 328. Offsets:

| Offset | Field | Type |
|---:|---|---|
| 0 | type | u16 |
| 2 | version = 1 | u16 |
| 4 | payload_len | u32 |
| 8 | run_nonce | u64 |
| 16 | seq (unique increasing per role sender; serialized allocation/send or per-connection replay state) | u64 |
| 24 | timestamp_ns | u64 |
| 32 | role | u16 |
| 34 | flags (0 for v1 normal) | u16 |
| 36 | status (0 requests; signed app errno code replies) | i32 |
| 40 | payload | payload_len bytes |
| 40+payload_len | tag | HMAC-SHA256 over header+payload |

Roles: 1 EDGE (only trusted combined P1/P2 process), 2 TELEMETRY, 3 TEST_HARNESS, 4 BROKER (replies). Use distinct keys per client role from local protected files; response HMAC uses authenticated request role's key and role=4. Test client has no direct pump ON command. No external broker command can directly set pump ON. Authentication confirms possession of role key, not human identity; bind accepted role to connection/peer identity as available, track replay per role/run/session, reject duplicates and expired frames. Reject requests older than 2 s or more than 100 ms ahead of broker monotonic time, evaluated at initial receipt before any deliberate contention. Replies are matched to outstanding request sequence and run nonce, not used to change pump state. For simultaneous clients of one role, serialize sends via one worker or define separate authenticated session IDs in a versioned revision; v1 assumes one logical serialized sender per role. Verify actual target cryptography support (e.g. QNX-supported OpenSSL/libcrypto HMAC); no homemade crypto or hardcoded production secret. Host telemetry is read-only local lab data, no secrets. If using CRC as optional diagnostic it never substitutes for HMAC.

| Type | Name | Role | Payload (LE, fixed unless noted) |
|---:|---|---|---|
| 512 | PING | all clients | empty |
| 513 | SENSOR_REPORT | EDGE | u64 sample_seq, u64 sampled_ns, u64 last_valid_moisture_ns, u16 moisture_bp, u16 humidity_bp, i16 temp_centi, u16 quality_flags (32 bytes) |
| 514 | PUMP_REPORT | EDGE | u64 pump_seq, u64 changed_ns, u64 last_valid_moisture_ns, u16 moisture_bp, u16 state, u16 reason, u16 flags (32 bytes) |
| 515 | SAFETY_STOP_REQUEST | EDGE | u64 stale_onset_ns, u64 last_valid_moisture_ns (16 bytes); baseline waits for broker ack; resolution local OFF first |
| 516 | GET_SNAPSHOT | TELEMETRY/TEST | empty |
| 517 | REGISTER_EVENT | TELEMETRY | registered native `struct sigevent` bytes, same QNX ABI, zero initialized, copy to aligned local storage; exact length sizeof(sigevent), HMAC over exact bytes |
| 518 | TEST_ARM_CONTENTION | TEST | u64 target_stale_onset_ns, u32 lock_cpu_us, u32 stress_cpu_us (16 bytes) |
| 519 | TEST_STATUS | TEST | empty |
| 520 | TEST_START_STRESS | TEST | empty; test coordination only, no remote control |
| 521 | TEST_TRIGGER_EVENT | TEST | empty; registered event test |
| 522 | TEST_INJECT_SENSOR_FAULT | TEST | optional harness coordination only; not used for main periodic fault schedule; disable outside test mode |

Reply type = request type, role=4, seq = request seq, status=0 success or agreed positive errno. Empty payload for ACK; GET_SNAPSHOT response 72 bytes = u32 have_sensor, u32 have_pump, 32-byte sensor report, 32-byte pump report; absent sections zero. TEST_STATUS response 16 bytes = u32 contention_armed, u32 lock_held, u32 stress_started, u32 reserved_zero. If extra status needed, update contract. Authentication failures before trusted role identification may use native `MsgError(EACCES)` without signed reply. Known authenticated malformed request can get signed error. Status: EPROTO version/shape, EINVAL values, EACCES role/key, EALREADY replay, ETIMEDOUT expiry, EBUSY bounded queue. Validate frame size, reserved fields, role, tag (constant-time), replay and permissions before applying side effects; never log key/tag.

Client API P3 supplies the following header signatures (0/positive errno):
```c
int ipc_open(ipc_client_t **out, uint16_t role, const run_config_t *cfg);
void ipc_close(ipc_client_t *client);
int ipc_request(ipc_client_t *client, uint16_t type,
                const void *payload, size_t len, void *reply,
                size_t cap, size_t *reply_len, uint64_t timeout_ns);
```
Use a single serialized logical sender per role; in baseline pause and drain ordinary edge reporting before contention so the watchdog is not waiting on an unrelated client serialization lock. Verify in trace. Resolution notification worker owns regular IPC and watchdog does not call it. Timeout 0 means explicitly unbounded only in baseline/pi_only SAFETY_STOP_REQUEST; every other call bounded. Resolution/IPC-only use 30 ms with `TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND|_NTO_TIMEOUT_REPLY, ...)` just before MsgSend. Use correct signature for selected SDP and handle ETIMEDOUT/ESRCH/EINTR. Unblock pulses can require server cooperation; bound mutex wait/work in fixed service and ensure cancellation while waiting, or avoid deferred reply and acknowledge immediately. Do not claim TimerTimeout alone always guarantees return at exact deadline. Broker work after timeout must be idempotent; no duplicate reply or side effect.

Asynchronous notification: telemetry creates receive channel/side connection, initializes SIGEV_PULSE and calls MsgRegisterEvent for broker connection; sends authenticated REGISTER_EVENT; server retains validated event and associated rcvid/connection per official QNX supported lifetime, returns acknowledgement, and uses MsgDeliverEvent for safety or TEST_TRIGGER_EVENT notification. Verify registration, delivery after reply and cleanup on actual target; if API lifetime differs, use documented dedicated registration/subscription transaction and update contract jointly. Pulse codes defined relative to `_PULSE_CODE_MINAVAIL` (ANOMALY +1, SAFETY +2, TIMER +3, TEST +4). Client gets actual event pulse; it then queries authenticated state, never trusts pulse payload alone.

## 4. Config (key=value, strict parsing; unknown/duplicate key fail)
`schema_version=1`, `sensor_period_ms=100`, `actuator_period_ms=50`, `watchdog_period_ms=20`, `stale_ms=350`, `shutdown_deadline_ms=100`, `ipc_timeout_ms=30`, `moisture_on_bp=2000`, `moisture_off_bp=8000`, `recovery_samples=3`, `ring_capacity=64`, `telemetry_period_ms=500`, `seed=3143`, `fault_after_ms=2000`, `lock_cpu_us=15000`, `stress_cpu_us=180000`, `run_duration_ms=6000`, `host_addr=<verified IP>`, `host_port=43143`, `role_key_dir=<local protected path>`. Priorities and modes in master. Store one common config; run mode only changes declared intervention toggles. Fault timing relative to agreed run start; actual event timestamps authoritative. `fault_after_ms` marks planned fault injection, not guaranteed last-valid sample time. Harness computes stale onset from actual final accepted sample after fault ack; if synchronization misses window, mark trial invalid. Store exact final config in every run manifest.

## 5. Logging, telemetry and result contract
All producer events include run_id, mode, QNX mono_ns, pid, tid, task, event, job_id, sample_seq (nullable), detail. CSV `events.csv` with header `run_id,mode,mono_ns,pid,tid,task,event,job_id,sample_seq,detail`; escape CSV correctly, per-process output files with identical schema; merge by timestamp offline. Use bounded memory queue; log writer low priority; report dropped records. Safety event record must survive telemetry outage (preallocated critical buffer or independent logging).
Required event names: RUN_START/END, SENSOR_RELEASE/START/END, SAMPLE_VALID/INVALID, SENSOR_FAULT, ANOMALY_PULSE, FILTER_PUBLISH, WATCHDOG_RELEASE/START/END, STALE_ONSET (derived offline if needed), STALE_DETECTED, PUMP_ON/OFF, RECOVERY, IPC_SEND/RECEIVE/REPLY/RETURN/TIMEOUT, LOCK_ACQUIRE/WAIT/RELEASE, STRESS_START/END, SECURITY_REJECT, EVENT_DELIVER/RECEIVE, DEADLINE_MISS, LOG_DROP.
`jobs.csv`: run_id,mode,task,job_id,release_ns,start_ns,finish_ns,cpu_ns,deadline_ns,blocking_ns,outcome. Capture thread CPU clock around job where supported; validate against trace. 
Host UDP JSON v1: `{schema_version,run_id,mode,packet_seq,qnx_mono_ns,sensor:{seq,moisture_bp,temp_centi,humidity_bp,last_valid_moisture_ns,quality_flags},pump:{state,reason,changed_ns},metrics:{deadline_misses,ipc_timeouts},event:<optional object>}`. Unknown/unavailable values null; display OFF-latched distinct; host records arrival time separately; no subtraction between host and QNX clocks. Validate size/schema/run ID, detect gaps/out-of-order and stale data. No host-generated pump state or experimental values. Host may read actual local merged evidence after run for summary/graphs.

## 6. Experiment synchronization contract (test modes only)
Use separate native pulse channels/connections (or explicitly verified QNX process-shared synchronization), not ordinary blocking broker status calls to coordinate contention. Harness owns a receive channel; edge and broker obtain its connection during startup through a documented named test channel. Add pulse codes `_PULSE_CODE_MINAVAIL+5` LOCK_HELD, +6 BROKER_LOCK_ATTEMPT, +7 RELEASE_TEST_LOAD, +8 FAULT_ACK; pulse value is trial index (int32), full timestamps in logs. All test channels disabled in normal mode. Arm via authenticated TEST_ARM_CONTENTION and acknowledge before acquiring lock; low owner locks, emits LOCK_HELD, waits on a bounded test-only release gate while holding the experimental mutex. At stale onset watchdog sends request; broker emits BROKER_LOCK_ATTEMPT immediately before trying lock. Harness at priority 42 briefly releases low gate and starts medium stress via local condition/pulse; then blocks. The release-gate listener must have bounded work and must not inherit/donate priority to the low owner. High server must actually enter mutex wait; verify ordering with trace, including whether medium preempts low after release. In local-OFF modes, use the diagnostic request to exercise identical contention with safety independent. Gate timeout or incorrect ordering invalidates the trial and is logged, not hidden. No production lock holds a gate. Exact implementation uses actual QNX channel IDs/connection cleanup; verify with probes at G0. If gate mechanism differs, freeze revised handshake before parallel implementation.
