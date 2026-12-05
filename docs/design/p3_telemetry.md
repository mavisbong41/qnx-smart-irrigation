# Member C telemetry, dashboard and GenAI

P3-09/10/11 code is implemented on `feature/p3-ipc-security`. Public headers,
shared IPC framing/config schema and P1/P2 source are unchanged. Makefile/private
P3 build additions need the normal team review. The full system still requires
P1/P2 sensor/control/stress integration; this document does not close its safety
acceptance gates or claim the student's individual literature work is complete.

## QNX telemetry process

`src/telemetry/telemetry_main.c` replaces the placeholder with a real independent
QNX process. The main thread runs FIFO 15, telemetry worker FIFO 12 and log
writers FIFO 8. Scheduling setup/readback failures are explicit. The worker owns
one TELEMETRY-role client, uses the existing authenticated 72-byte GET_SNAPSHOT
response, registers secure pulse events and queries authenticated state after
notifications. Event-triggered queries coalesce and have a 20 ms minimum spacing;
ordinary polls use `telemetry_period_ms` (500 ms in the agreed config).

Socket sends are nonblocking IPv4 UDP with `-lsocket`. Native SEND/REPLY requests
use the configured 30 ms timeout. Broker discovery/registration failures and
broker death produce `sensor:null,pump:null` plus the actual positive errno;
failed replies never become a fabricated OFF state or fresh reading. The next
release tries reconnecting. Startup with the broker initially absent and later
available is tested. Restarting a broker experiment requires a new numeric run
nonce and matching restarted clients; do not reuse a nonce or reset packet
sequence within a run. The host tracks distinct run IDs.

The receive channel uses fixed priority for telemetry pulses. Poll waits have a
50 ms shutdown check. Stop/join/detach/unregister/close/log-flush paths were
exercised with SIGTERM and natural completion on the real VM. IPC wall timing is
logged by the existing client. Telemetry jobs separately record CPU time and the
open/register/query wall interval in `blocking_ns`; that interval includes IPC
CPU work and must not be added to `cpu_ns` as if it were independent CPU demand.
Telemetry job misses and CPU-budget overruns are logged explicitly.

## JSON, unknown values and trust

`telemetry_json_core.c` formats bounded packets (maximum buffer 1400 bytes) with
the shared schema_version/run_id/mode/packet_seq/qnx_mono_ns, sensor, pump,
metrics and optional event object. Fields preserve integer basis points and
signed centi-degrees. Missing snapshots remain null. The process cannot observe
whole-system deadline counts, so `metrics.deadline_misses` is null; its own
deadline counter is explicitly scoped in `event.telemetry_deadline_misses`.
Local UDP send failures are counted, but successful sendto is not delivery proof.

The event contains source APPLICATION or COMPONENT_TEST, actual snapshot errno,
broker status, QNX-derived moisture staleness, configured stale threshold and
local counters. `IRR_TELEMETRY_SOURCE=COMPONENT_TEST` is an explicit experiment
label and is refused in normal mode. APPLICATION refers to actual broker reports
from the integrated application, not physical hardware.

Upstream QNX IPC uses HMAC and role permissions. UDP is a read-only lab feed and
does not authenticate its own sender. The receiver can bind only the verified
host-only interface and filter the expected VM source IP. This is not a claim
of protected Internet telemetry. No host or model endpoint can issue pump commands.

## Host receiver and dashboard

`host/telemetry_protocol.py` rejects oversized/invalid UTF-8 JSON, duplicate fields,
NaN/Infinity, wrong schemas/run IDs, invalid types (including booleans masquerading
as integers), future acquisition/change times and inconsistent failure packets.
`telemetry_store.py` bounds retained runs, sequence history and packet rings.
Capture logging has a 10 MB bound with explicit storage-drop/error reporting.

Sequence gaps, initial missing sequence positions, duplicates and out-of-order
arrivals are tracked separately. Old/duplicate packets cannot replace the latest
snapshot. A higher sequence with a regressed QNX clock is rejected. Gaps are not
automatically called proven network loss. Host receipt/disconnect timing uses
only the host monotonic clock; sensor age is calculated only within the QNX
packet clock domain. No host-minus-QNX clock subtraction is used.

The HTTP server binds 127.0.0.1. It displays live/replay identity, source labels,
run/mode, last reported measurements, OFF-latched distinctly, stale/unavailable
data, host disconnection, received-sample history, native diagnostic comparisons,
recorded GenAI responses and raw capture download. Unknown system misses are
displayed as Unknown. HTML uses textContent for received/model text, local assets,
bounded HTTP requests and a CSP. Host/origin checks guard interpretation requests.
There is no pump-control endpoint. The only POST starts host-side interpretation.

Replay is explicitly REPLAY and never writes/appends to its source capture.
Recorded packets are preserved. Replay receipt timing is a presentation clock;
the original source capture remains downloadable. The browser was actually
checked: run selection switches between valid phase-B values and phase-A unknown
data after broker loss, comparison values match source JSON, and Analyze invokes
the real local model and returns an associated run ID.

## Run it on this PC

vm1: 192.168.56.101, qconn 8000; verified host route: 192.168.56.1. The native
test runner writes a per-run config with that address, port 43143, private role
keys and 12-second duration. It does not silently modify shared experiment.conf.
All tested QNX applications run as qnxuser UID/GID 1000. qconn development-root
staging only sets up the isolated application directory; no SSH/system install
or firewall change was needed. SDK libcrypto/libsocket stay application-local.

```powershell
python host/setup_local_model.py --model qwen3
python host/start_local_model.py --background
python host/run_telemetry_tests.py --target 192.168.56.101 --with-genai
python -m unittest discover -s tests/host -v
```

For normal team data, first start the actual broker and edge with the same config
and run nonce, then start telemetry on QNX. Use a reviewed copy of config with the
verified host address/private key directory. Start the host before telemetry:

```powershell
python host/telemetry_dashboard.py --udp-bind 192.168.56.1 --udp-port 43143 --allow-source 192.168.56.101 --output build/live-dashboard --comparison evidence/summary/p3-native-1796399244203901400/contention-summary.json
```

View http://127.0.0.1:8013. If using a remote-compatible model API instead, set
IRR_MODEL_BASE_URL, IRR_MODEL_NAME and, when required, IRR_MODEL_API_KEY locally.
Do not put credentials in commands, Git or chat. The endpoint must support
schema-constrained JSON; remote endpoints require HTTPS. Model URL credentials
and query strings are rejected. Requests save sanitized facts/body, not auth
headers. Errors never substitute canned text as a successful model response.

## Actual QNX component test and limitations

The explicitly named `p3_telemetry_fixture` publishes scripted test reports over
real authenticated EDGE IPC and sends TEST event triggers. It is never described
as P1 sensing or P2 pump-control logic. It generates a fresh/stale/latch/recovery
report sequence solely to verify forwarding and presentation.

Phase A starts telemetry before the broker, proving initial unavailable/reconnect
behavior. The host receiver is paused/rebound for 1.3 seconds while the native
processes continue. The broker is later terminated while telemetry remains alive,
which must publish unknown snapshots and exit cleanly. Phase B starts the native
processes with a different numeric nonce and fresh state. All original target
stdout, configs, PIDs/threads, events/jobs, exit codes and host packets are retained.

Accepted run `evidence/summary/p3-telemetry-1796458476239583700/`:

- Native telemetry emitted 31 and 21 packets in phases A/B; host received 27 and
  21 (48 total), with four observed phase-A sequence gaps during the receiver outage.
- Twelve received packets were event-triggered queries. Seven unknown packets
  occurred after previously valid phase-A snapshots when the broker was stopped.
- Reported ON and OFF-latched values and fresh/stale flags were forwarded. This
  validates the component reports, not P2's safe-OFF deadline or sensor recovery.
- All six native process exits were zero. Dashboard/API, capture replay and actual
  model-call checks passed; the runner collected evidence and cleaned its target
  deployment. The ten checks in summary.json are component checks, not ten new
  full-system acceptance gates.
- Host Python suite: 14 tests PASS. C host configuration 34, IPC protocol 187 and
  telemetry formatter 20 checks PASS (241 checks). Host results do not replace QNX.

The first attempt `p3-telemetry-1796458205288277700` preserves the original actual
model response flagged NEEDS_REVIEW, all native observations, and the final
cleanup variable-name error. It is not labeled a clean runner completion. The
target deployment was later retired after collection. Its schema-constrained
model retry is separate and original outputs were not replaced.

The accepted run first exercised SmolLM2-360M and retained its actual response.
A stronger official Qwen3-0.6B Q8 local model is also configured, with separate
response/provenance artifacts under `genai-qwen3-attempt-02/`. Both runtimes and model files
are kept out of Git and verified against published SHA-256 metadata. Numeric
claims are constrained to supplied facts and checked again; qualitative language
still needs human review. Small-model repetition/weak recommendations are not
presented as independent experiment verification. P3-07 diagnostic medians are
explicitly separate from sensor-to-pump safety timings.

The first Qwen response wrongly said OFF while its supplied pump-state enum was
ON. Its original response remains unchanged in `genai-qwen3/`; `review-v2.json`
flags that contradiction. The final adapter decodes the actual enum to a label
before prompting and checks known pump-state prose as well as explicit claim
values. The follow-up model response correctly says ON and passes these scoped
checks. Qualitative limitations/recommendations can still be weak or misleading;
FACT_REFERENCES_MATCH is not general natural-language verification. Browser
analysis requests and the preserved earlier SmolLM2 attempts remain separate.

The expanded native broker regression suite also passed 10/10 on 2026-12-05:
`evidence/summary/p3-native-1796459770042326700/results/p3-results.csv`. This closes
the previous native wrong-key/no-mutation/version/oversize/future-time and
stale-subscription test gaps. The extended matrix reports 15 actual checks;
event lifecycle checks cover three fresh/old channel cycles and replacement.

## Integration handoff and contribution

P1/P2's actual implementations from team main are included. The
integration review found that P2's local-OFF notification omitted its captured
PUMP_REPORT. The background worker now publishes that actual state before the
safety notification and retries the latest unsent state after bounded failures.
The broker emits an advisory event after an accepted changed pump report;
telemetry still authenticates the subsequent snapshot. No pump state is inferred
from the safety acknowledgement. Public payloads/API signatures are unchanged.

`host/run_team_integration.py` tests the real three product processes, the P2
CP2 driver, host receiver outage, and the separate opt-in CP1 adapter described
in `p3_contention.md`. `scripts/check_telemetry_state.py` independently compares
packets with actual edge latch intervals. Its 100 ms monitoring propagation
grace is separate from the local safety deadline; unknown broker-loss packets
are counted without claiming an observed OFF. The original bad capture remains
unchanged and fails this regression check.

Full repeated CP1/CP2 paired experiments, System Profiler review, clean-main
release acceptance and individual literature/report contributions remain open.
Member B should review the targeted notification-worker/harness adaptations for
the coursework handoff. T22 actual model-call evidence is available already.

Codex implemented/tested the P3 software and prepared these notes at Member C's
request. Member C supplied the environment and delegated model selection; their
independent authorship, review, presentation or paper reading is not invented.
At Member C's request, source, tests, evidence and documentation were committed
in separate logical steps. That commit session did not include a push. Capture
manifests retain their original base commit and source hashes; later commits do
not imply the captures were collected from a clean committed checkout.

Official sources: [QNX receive pulses](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceivepulse.html),
[QNX timeouts](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timertimeout.html),
[llama.cpp server/schema API](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md),
[official CPU runtime releases](https://github.com/ggml-org/llama.cpp/releases),
[Qwen3 model](https://huggingface.co/Qwen/Qwen3-0.6B-GGUF),
[SmolLM2 model](https://huggingface.co/HuggingFaceTB/SmolLM2-360M-Instruct-GGUF).
