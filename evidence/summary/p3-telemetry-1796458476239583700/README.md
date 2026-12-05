# Native telemetry, host dashboard and GenAI — 2026-12-05

Executed against actual vm1/QNX 8.0 at 192.168.56.101, with a real host receiver
bound to verified 192.168.56.1:43143. Three native processes (broker, telemetry,
explicit P3 report fixture) exchange authenticated data; applications run as
qnxuser UID/GID 1000. Source/binary hashes and per-run config are retained.

```powershell
python host/run_telemetry_tests.py --target 192.168.56.101 --with-genai
```

The ten component checks in summary.json PASS and the runner exits 0 after
successful target cleanup. This is not full P1/P2 pump-safety acceptance.

| Observation | Actual result |
|---|---|
| Native packets emitted | Phase A 31; phase B 21 |
| Host packets received | Phase A 27; phase B 21; total 48 |
| Receiver outage / rebind | 1.3 s outage; four sequence gaps observed |
| Event-triggered received queries | 12 |
| Unknown packets after prior valid phase-A data and broker death | 7 |
| Process exits | All six zero |
| Replay | 48 packets preserved; explicit REPLAY |
| Initial model call | Actual SmolLM2 response retained; fact-reference check matches |

Captured packets explicitly say COMPONENT_TEST. Scripted reports exercise
fresh/stale, ON/OFF-latched and recovery presentation; they do not implement P1
sensor filtering or P2 pump-control behavior. The host was paused/rebound while
QNX continued, and phase B used a different numeric run nonce. A successful UDP
send does not prove delivery; the observed receiver gaps are recorded separately.
Whole-system deadline-miss counts stay unknown/null.

`results/` and `evidence/` contain actual target process/thread listings,
stdout/exit codes, events/jobs. `host/capture.jsonl` is the received packet record;
`host/actions.json` records host-only outage timing. `host/state.json` and the
real dashboard expose these data without subtracting host and QNX clocks.
`host-checks/python-tests.txt` records 14 passing host tests. Separately observed
C host checks: config 34, protocol 187, formatter 20 (241 total); host tests are
not QNX proof.

GenAI attempts are retained rather than rewritten:

- `genai/`: actual initial SmolLM2 call from the native runner.
- `browser-analysis/`: actual Analyze-button request on explicitly replayed data.
- `genai-qwen3/`: stronger local model's first response. Its OFF wording contradicted
  the supplied ON enum. `review-v2.json` flags it; the raw response is unchanged.
- `genai-qwen3-attempt-02/`: prompt facts now use decoded state labels and the
  adapter checks known state wording. Actual Qwen3 response says ON; scoped
  reference/value/number/state checks match. `response.json` is the raw provider
  result, `facts.json`/`request.json` are its inputs, and local-model/model-info/
  tool-provenance record the actual runtime/model identities. Display metadata
  adds attribution without editing the original response.
- `browser-analysis/analysis-1796460120621139500/`: final actual dashboard API
  request using Qwen3 against explicitly replayed phase-B packets. It completed
  with no issues from the scoped v2 checks. The adjacent final-dashboard-api
  records preserve the returned analysis/state; final-source-hashes.json records
  the host adapter version used for this later request.

The capture manifest records sources as they existed during native collection.
The subsequent model adapter improvements were tested against that unchanged
capture; their later hashes are separate and do not rewrite collection provenance.

All output is labeled interpretation requiring human review. Matching explicit
facts does not prove every qualitative sentence, limitation or recommendation.
The model can neither send a pump command nor change received state.
Runtime/model weights remain in ignored build/; no API key was used.

The actual browser was checked at http://127.0.0.1:8013: run selection, unknown
data after broker loss, recorded comparison values, and a real Analyze-button
roundtrip were observed. The retained localhost page uses REPLAY of this capture.
See `docs/design/p3_telemetry.md` for reproduction and integration instructions.

Still pending: full A/B integration and safety independence/deadlines, paired
experiment counts, System Profiler review and individual report/literature work.
Codex implemented and ran this software at Member C's request; independent
student authorship/review is not claimed. At collection time this implementation
was uncommitted. At Member C's subsequent request, source, tests, evidence and
documentation were committed in separate logical steps; no push was requested
for that commit session. The capture-time base commit remains in the manifest.
