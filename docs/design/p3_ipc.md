# Member C: initial native broker and IPC client

Branch: `feature/p3-ipc-security`, based on local `main` commit `3af7406`.
This implements the initial broker/client step requested by C, not the complete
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
  explicitly checks delivery after ACK and a later query; this remains unverified
  until actually run on QNX.
- P3-08: SEND+REPLY `TimerTimeout` immediately before RPC, verified reply shape,
  sequence/nonce/type matching, and positive errno results. Timeout zero is
  accepted only for baseline/pi_only SAFETY_STOP_REQUEST. Concurrent use of one
  client returns EBUSY instead of waiting indefinitely for serialization.

Supported operations: PING, SENSOR_REPORT, PUMP_REPORT, SAFETY_STOP_REQUEST,
GET_SNAPSHOT, REGISTER_EVENT, TEST_TRIGGER_EVENT. A safety request is an ACK and
notification only; the broker never commands or changes the virtual pump.

TEST_ARM_CONTENTION, TEST_STATUS, TEST_START_STRESS and TEST_INJECT_SENSOR_FAULT
return signed ENOTSUP in test modes. All test operations are denied in normal
mode. P3-07 audit worker/mutex/handshake with P2 remains to be implemented in the
next integration step. Therefore this broker cannot reproduce the baseline PI
experiment, and prompt ACKs must not be presented as corrected experimental data.
Telemetry, UDP/dashboard/GenAI (P3-09..11) are also subsequent work.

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
effect is performed. The controlled timeout/stall test (T15) is explicitly BLOCKED,
not replaced by a mock result or successful ordinary roundtrip.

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
two test binaries and SDK `libcrypto.so.3` into a fresh `/tmp/irrigation-p3-*`
directory, then runs the broker/tests as `qnxuser` (UID/GID 1000). It does not
change SSH settings or install a system library. It stops the broker, flushes
logs, collects an archive without keys, and writes actual evidence under
`evidence/summary/p3-native-<timestamp>/`. The SDK defaults to
`C:/Users/yushan/qnx800`; override with `--sdp` when needed. The target must have
the existing `qnxuser` account and development qconn service enabled.

The VM currently has two vCPUs: these are functional P3 probes, not the final
single-core priority-inversion/deadline experiment. T15 is still BLOCKED. The
underlying QNX test suite therefore exits 1 despite zero FAIL results; the runner
prints this incomplete status and preserves the original suite exit code.

### Alternative SSH workflow (requires a working authorized SSH login)

1. Boot the existing QNX VM. Obtain the target IP/SSH port and authorized username
   from the actual VM/Momentics setup; do not assume P2's target address.
2. Build as above. On the host, generate private role keys:

   ```powershell
   python host/generate_role_keys.py keys
   ```

3. Copy `build/qnx/ipc_security_broker`, `build/qnx/qnx_tests`, config and keys to a
   user-owned test directory on QNX, e.g. `$HOME/irrigation-p3`. Use a COPY of
   `experiment.conf`: set `role_key_dir` to the absolute private target directory,
   and `run_duration_ms=60000` for this isolated test. Do not modify the shared
   experiment config without team review. On QNX:

   ```sh
   cd "$HOME/irrigation-p3"
   chmod 700 keys
   chmod 600 keys/edge.key keys/telemetry.key keys/test.key
   chmod 700 bin/ipc_security_broker bin/qnx_tests
   export IRR_P3_CONFIG="$PWD/p3.conf"
   export IRR_P3_RUN_ID="$(date +%s)-p3-native"
   export IRR_P3_MODE=resolution
   ./bin/ipc_security_broker --config "$IRR_P3_CONFIG" \
       --run-id "$IRR_P3_RUN_ID" --mode "$IRR_P3_MODE" &
   broker_pid=$!
   ./bin/qnx_tests p3 --out p3-results.csv
   test_rc=$?
   kill -TERM "$broker_pid"
   wait "$broker_pid"
   echo "p3 suite exit=$test_rc (T15 currently BLOCKED)"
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
- QNX SDP 8.0 x86_64: all four binaries cross-built with Wall/Wextra/Werror.
  This includes compiling A/B/telemetry placeholders; it is not integration proof.
- Native QNX execution on 2026-12-04: five cases PASS, zero FAIL, one BLOCKED
  after the connection-isolation fix. T10 reports a verified 72-byte snapshot;
  T11-HMAC passes the RFC vector; T11-T12 passes the implemented rejection cases;
  T13 delivers a registered event after ACK and a subsequent query; T14 completes
  three disconnect/reconnect cycles. T15 remains BLOCKED. No `.kev` collected.
  Full acceptance includes further negative/timeout/integration tests; individual
  passing probes do not close the entire P3/G0 gates.
- Evidence: `evidence/summary/p3-native-20261204/attempt-01` preserves the two
  initial failures; `attempt-02` preserves the corrected run and source patch.
  `evidence/summary/p3-native-1796390725757264100/` is the separately verified
  reusable-runner result, with source/binary hashes, config, target UID and logs.
- Integration with P2: NOT RUN. P2's cached branch was inspected for report
  compatibility (including boot pump seq=0); it was not merged or modified.

## Official API references used

- [name_attach](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_attach.html)
- [TimerTimeout](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timertimeout.html)
- [MsgRegisterEvent](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgregisterevent.html)
- [MsgDeliverEvent](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgdeliverevent.html)
- [Official GDB/qconn deployment](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.prog/topic/devel_Debug_session.html)
- [ConnectAttach connection sharing](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/connectattach.html)

Actual installed SDP headers were also checked for receive-ID width, event and
message signatures. AI assistance (Codex) was used for this implementation and
tests; the member still needs to review/understand it and record genuine Git and
assignment contributions.
