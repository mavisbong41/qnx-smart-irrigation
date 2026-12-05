# Member C: native broker and IPC client

Branch: `feature/p3-ipc-security`, based on local `main` commit `3af7406`.
This implements the broker/client, T15 and P3-07 component diagnostics, not the complete
P3 work package or an integrated irrigation experiment. The public headers and
shared config are unchanged. `Makefile` adds the required crypto linkage and
private-header build dependencies; that shared build change needs team review.

## Implemented behavior

- P3-01/02: real QNX `name_attach`/`name_open`, `MsgSend`/`MsgReceive`/`MsgReply`;
  exact little-endian v1 framing, bounded sizes, reserved system-message dispatch.
- P3-03/04: OpenSSL HMAC-SHA256 with constant-time tag checks, distinct raw role
  keys, signed replies, role/connection/PID binding, run nonce, timestamp window,
  per-role replay watermark retained across disconnects, payload and permission
  checks before snapshot updates. Sensor data can be stale in a cached snapshot;
  querying it never refreshes its acquisition timestamp.
- P3-05: bounded receive loop, SIGINT/SIGTERM/run-duration shutdown, disconnect
  cleanup, and unblock handling that checks the current pending-message flags.
  QNX 8 `rcvid_t` and `sival_long` are used without narrowing receive IDs to int.
- P3-06: TELEMETRY-only registered event helper in `src/common/ipc_native.h`;
  the broker verifies a registered handle, acknowledges registration, and uses
  `MsgDeliverEvent` after safety notification or a test trigger. The target test
  explicitly checks delivery after ACK and a later query; this passed on QNX.
- P3-07: a real shared audit mutex, priority-10 owner and protocol readback;
  native diagnostic evidence verifies the high-priority server/client chain and
  NONE versus INHERIT. See [contention method and integration notes](p3_contention.md).
- P3-08: SEND+REPLY `TimerTimeout` immediately before RPC, verified reply shape,
  sequence/nonce/type matching, and positive errno results. Timeout zero is
  accepted only for baseline/pi_only SAFETY_STOP_REQUEST. Concurrent use of one
  client returns EBUSY instead of waiting indefinitely for serialization.

Supported operations: PING, SENSOR_REPORT, PUMP_REPORT, SAFETY_STOP_REQUEST,
GET_SNAPSHOT, REGISTER_EVENT, TEST_TRIGGER_EVENT, TEST_ARM_CONTENTION, TEST_STATUS.
A safety request is an ACK and
notification only; the broker never commands or changes the virtual pump.

TEST_START_STRESS and TEST_INJECT_SENSOR_FAULT return signed ENOTSUP in test modes.
All test operations are denied in normal mode. The broker now reproduces PI in
an isolated authenticated native diagnostic. The full stale-to-pump-OFF
experiment still needs P1/P2 integration; prompt ACKs are not safety evidence.
Telemetry, UDP/dashboard and local GenAI (P3-09..11) are implemented and tested
separately; see [the telemetry guide](p3_telemetry.md). Full team integration
and the individual literature/report responsibilities remain separate.

## Protocol and lifecycle details

The wire layout and public C API are unchanged. Native `MsgReply` status is the
frame byte length, while application errno is authenticated in header offset 36.
`ipc_request` validates the received frame before exposing bytes and returns the
signed application status as specified. Native `MsgError` is reserved for
transport/unauthenticated framing failures. Other clients must use the same native
length convention. The QNX API allows an application-defined native reply status.

The receiver owns all broker state, so ordinary operations need no contended
mutex. It does not defer requests to workers. There is one live authenticated
connection per client role, matching v1's single logical sender assumption.
After `name_open` discovers the named server, the client uses `ConnectServerInfo`
and `ConnectAttach` with `_NTO_COF_NOSHARE|_NTO_COF_CLOEXEC` for a separate side
channel per role, verifies the flag, and closes the discovery connection. This
prevents QNX's kernel connection sharing from conflating TELEMETRY/TEST clients
in the same process. `ipc_close` detaches this private connection. Native tests
exposed the original sharing bug; the failed and corrected runs are both saved.
Disconnect clears the connection and event but not that role's replay watermark.
Clients choose sequence IDs from monotonic nanoseconds and increment on ties;
opening a fresh client later in the same boot continues increasing IDs. Restarting
the broker requires a new run nonce. One client must be stopped/joined before
`ipc_close`; do not share one role across independent clients.

Each client has a preallocated event logger and a priority-8 log writer. Its
unique `events-ipc-ROLE-TIME.csv` avoids overwriting logs on reconnect. The broker
has its own priority-8 writer and priority-26 receiver; normal QNX message-driven
inheritance is retained. These additional writer threads belong in the final task
inventory. Logging I/O is outside the RPC receiver and client request path.

`TimerTimeout` is a kernel blocking-state timeout, not a proof of total CPU/wall
time. Server cooperation and scheduling affect observed return time. The local
P2 watchdog must still switch OFF independently in resolution. A cancellation can
race with a short, already committed report: no automatic retry or pump side
effect is performed. T15 now exercises controlled native SEND/REPLY stalls and
signal cancellation; see the test method and recorded results below.

This is a named IPC server, not a full pathname-based resource manager. HMAC gives
role-key possession and message integrity; it is not encryption or an OS-wide
security policy. The initial lab processes share a Unix owner. That owner can
read all their keys; this is not process isolation against a same-UID attacker.
No credentials are stored in source. Native key loading requires a regular file
owned by the effective UID, no group/other permissions, exactly 32 bytes, and
rejects symlinks where O_NOFOLLOW is available.

## Build on this Windows PC

Run PowerShell from the repository directory:

```powershell
$env:QNX_HOST = 'C:/Users/yushan/qnx800/host/win64/x86_64'
$env:QNX_TARGET = 'C:/Users/yushan/qnx800/target/qnx'
$env:PATH = "$env:QNX_HOST/usr/bin;$env:PATH"
New-Item -ItemType Directory -Force build/host,build/qnx | Out-Null
mingw32-make all
mingw32-make build/host/test_config.exe build/host/test_ipc_protocol.exe
./build/host/test_config.exe
./build/host/test_ipc_protocol.exe
```

The QNX SDK and host MinGW must provide OpenSSL headers and libcrypto. A successful
link only proves the SDK library is present; the target HMAC-vector probe must
still run. Precreating the build directories avoids this environment's failing
MSYS `mkdir`; invoking the host executables avoids its Unix shell test loop.

## Isolated native P3 test run

### Verified one-command workflow on this PC

The existing `vm1` runs QNX 8.0 at `192.168.56.101` on the VirtualBox host-only
network. Its qconn development service is reachable at port 8000. SSH is reachable
but rejected the supplied key for `qnxuser`; SSH access was not changed. The
working route is the official QNX GDB/qconn workflow, not SSH.

From Windows PowerShell in the repository:

```powershell
python host/run_p3_tests.py --target 192.168.56.101
```

This builds, makes fresh private role keys under ignored `build/`, uploads the
broker, test suite, timeout peer, contention harness and SDK `libcrypto.so.3` into a fresh `/tmp/irrigation-p3-*`
directory, then runs the broker/tests as `qnxuser` (UID/GID 1000). It does not
change SSH settings or install a system library. It stops the broker, flushes
logs, collects an archive without keys, and writes actual evidence under
`evidence/summary/p3-native-<timestamp>/`. The SDK defaults to
`C:/Users/yushan/qnx800`; override with `--sdp` when needed. The target must have
the existing `qnxuser` account and development qconn service enabled.
Archives use `/dev/shmem` because this VM's disk-backed `/tmp` partition is only
63 MB. After successful validation the runner removes its exact temporary target
deployment; use `--keep-target` to retain it for debugging. Failed runs are kept.
`--contention` adds four CPU-0 diagnostic modes under development root for `/proc`
thread-state queries; the original application suite still runs as qnxuser.

The VM currently has two vCPUs: these are functional P3 probes, not the final
single-core priority-inversion/deadline experiment. The current suite has eight
passing cases and exits 0. This does not close the remaining security, reconnect
and full-system acceptance rows in the test matrix.

### T15 native timeout and cancellation method

`tests/qnx/p3_timeout_tests.c` starts a separate native `p3_timeout_peer` child per
case. A private test-only discovery function uses a unique fixture name in an
explicit experiment mode; public `ipc_open` still uses the agreed broker name.
Requests use the production `ipc_request`, protected role key and signed codec.
The fixture and live broker share `ipc_cancel_unblock` from `ipc_cancel.c`.
No shared header or wire format changes are required.

- SEND: after discovery the peer gates `MsgReceive` until the client's 30 ms
  timeout returns. The expired PING must never arrive; the authenticated follow-up
  is the only received application request.
- REPLY: the peer receives the first PING and withholds its reply while continuing
  to service pulses. The actual `_PULSE_CODE_UNBLOCK` is handled using
  `MsgInfo`/`_NTO_MI_UNBLOCK_REQ` and `MsgError(rcvid, -1)`.
- EINTR: the peer signals the requesting thread with SIGUSR1 after receiving its
  PING. The same production unblock handler must preserve EINTR, rather than
  replacing every cancellation reason with ETIMEDOUT. The test masks the signal
  before starting the client's writer thread and unmasks only the requesting
  thread for this call.

For REPLY and EINTR, duplicate cancellation must fail, and a deliberate late
`MsgReply` must fail with ESRCH before the parent sends a follow-up request. This
ordering prevents rcvid reuse from making the late-reply check ambiguous. Every
case checks an unchanged reply buffer, zero reply length on cancellation, a
successful authenticated follow-up on the same connection, normal child exit,
and disappearance of the peer's registered name.

Timeout observations are checked against half the configured timeout through
timeout plus 100 ms; this declared VM-test tolerance is not a hard real-time
guarantee. Fixture control reads and parent record reads are bounded at 2 seconds,
the peer has a 3-second receive deadline and 4-second alarm, and parent reaping
has a 1-second bound. A forced child kill fails the case. These tests do not cover
`pthread_cancel`, P3-07 mutex contention or P2's safety deadline under load.

The latest real target run is
`evidence/summary/p3-native-1796395306404708000/`: SEND returned ETIMEDOUT in
30.337 ms, REPLY returned ETIMEDOUT in 30.527 ms, and signal cancellation returned
EINTR in 3.698 ms. Duplicate cancellation and late reply returned ESRCH; all three
follow-ups and normal child exits passed. See `results/t15-cases.csv` for raw
nanoseconds, return codes and 64-bit rcvids, and `manifest.json` for tested hashes.

### Alternative SSH workflow (requires a working authorized SSH login)

1. Boot the existing QNX VM. Obtain the target IP/SSH port and authorized username
   from the actual VM/Momentics setup; do not assume P2's target address.
2. Build as above. On the host, generate private role keys:

   ```powershell
   python host/generate_role_keys.py keys
   ```

3. Copy `build/qnx/ipc_security_broker`, `build/qnx/qnx_tests`,
   `build/qnx/p3_timeout_peer`, config and keys to a
   user-owned test directory on QNX, e.g. `$HOME/irrigation-p3`. Use a COPY of
   `experiment.conf`: set `role_key_dir` to the absolute private target directory,
   and `run_duration_ms=60000` for this isolated test. Do not modify the shared
   experiment config without team review. On QNX:

   ```sh
   cd "$HOME/irrigation-p3"
   chmod 700 keys
   chmod 600 keys/edge.key keys/telemetry.key keys/test.key
   chmod 700 bin/ipc_security_broker bin/qnx_tests bin/p3_timeout_peer
   mkdir -p results
   export IRR_P3_CONFIG="$PWD/p3.conf"
   export IRR_P3_RUN_ID="$(date +%s)-p3-native"
   export IRR_P3_MODE=resolution
   export IRR_P3_TIMEOUT_PEER="$PWD/bin/p3_timeout_peer"
   ./bin/ipc_security_broker --config "$IRR_P3_CONFIG" \
       --run-id "$IRR_P3_RUN_ID" --mode "$IRR_P3_MODE" &
   broker_pid=$!
   ./bin/qnx_tests p3 --out p3-results.csv
   test_rc=$?
   kill -TERM "$broker_pid"
   wait "$broker_pid"
   echo "p3 suite exit=$test_rc"
   ```

4. Keep the real CSV, logs, target `uname`/`pidin`, config and binary/source hashes.
   A missing environment/config/broker/key is reported, not manufactured as PASS.
   Do not run a live edge or telemetry client concurrently with this suite; it
   intentionally sends synthetic reports as explicitly labeled test inputs.
   Review G0 crypto and event evidence only after a real target run succeeds.

## Verification recorded in this coding session

- Host: configuration tests 34 PASS; protocol/security tests 187 PASS, zero
  failures. Key generator checks PASS for distinct 32-byte keys and overwrite
  refusal; temporary generated keys were deleted after verification.
- QNX SDP 8.0 x86_64: all six binaries cross-built with Wall/Wextra/Werror,
  including the timeout peer and contention harness.
  A/B placeholders still compile; this is not integration proof. Telemetry is now
  implemented and additionally exercised in its own native component run.
- Earlier native QNX execution on 2026-12-04: five cases PASS, zero FAIL, one BLOCKED
  after the connection-isolation fix. T10 reports a verified 72-byte snapshot;
  T11-HMAC passes the RFC vector; T11-T12 passes the implemented rejection cases;
  T13 delivers a registered event after ACK and a subsequent query; T14 completes
  three disconnect/reconnect cycles. T15 was BLOCKED in that historical run.
  Full acceptance includes further negative/integration tests; individual
  passing probes do not close the entire P3/G0 gates.
- Evidence: `evidence/summary/p3-native-20261204/attempt-01` preserves the two
  initial failures; `attempt-02` preserves the corrected run and source patch.
  `evidence/summary/p3-native-1796390725757264100/` is the separately verified
  reusable-runner result, with source/binary hashes, config, target UID and logs.
- T15 native run: `evidence/summary/p3-native-1796395306404708000/` records
  eight PASS, zero FAIL, zero BLOCKED, including T15-SEND/REPLY/EINTR. Suite exit
  code is 0. Runs used QNX 8.0, UID 1000 and two vCPUs. No `.kev` was collected.
- Untraced P3-07 run: `evidence/summary/p3-native-1796398871065890900/` records
  the same eight application cases PASS plus sixteen native diagnostic cases
  PASS (four per mode), with analysis PASS. Real traces from the separate traced
  run are indexed in `p3_contention.md`; that run includes a recorded CPU overrun.
- Gated capture: `evidence/summary/p3-native-1796399244203901400/` records
  8 application + 16 diagnostic PASS, analysis PASS and four real trace checks
  PASS. Capture starts after loading keys; key-fragment scan PASS. Earlier raw
  traces containing ephemeral test-key fragments were removed with the exclusion
  documented; their non-secret observations remain separate.
- Integration with P2: NOT RUN. P2's cached branch was inspected for report
  compatibility (including boot pump seq=0); it was not merged or modified.

## Official API references used

- [name_attach](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_attach.html)
- [TimerTimeout](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timertimeout.html)
- [MsgError cancellation reason](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgerror.html)
- [MsgReply late-reply error](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreply.html)
- [MsgRegisterEvent](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgregisterevent.html)
- [MsgDeliverEvent](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgdeliverevent.html)
- [Official GDB/qconn deployment](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.prog/topic/devel_Debug_session.html)
- [ConnectAttach connection sharing](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/connectattach.html)

Actual installed SDP headers were also checked for receive-ID width, event and
message signatures. AI assistance (Codex) was used for this implementation and
tests; the member still needs to review/understand it and record genuine Git and
assignment contributions.
