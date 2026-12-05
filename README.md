# QNX Smart Irrigation (SCSE3143 Ubiquitous Computing)

QNX-Based Real-Time Smart Irrigation: Secure IPC, Concurrency Resolution and Safety
Control in Software-in-the-Loop. SDG 2, Target 2.4.

The authoritative specification is in [`docs/spec/`](docs/spec/README.md). Read it in
order before changing code. Coding agents must follow [`AGENTS.md`](AGENTS.md).

## Status

The integrated tree implements the native IPC broker/client, security codec,
contention diagnostic, telemetry process, UDP receiver, live/replay dashboard
and local GenAI adapter. See [IPC tests](docs/design/p3_ipc.md),
[contention evidence](docs/design/p3_contention.md) and the
[telemetry/dashboard guide](docs/design/p3_telemetry.md).
Actual QNX component runs and model responses are retained under `evidence/summary/`.
The integrated tree includes P1's real sensor and P2's controller/stress implementation
from team main. Integration fixes publish actual local OFF states to the broker
and connect the explicit CP1 test harness. The labeled P3 report publisher remains
component-test infrastructure; it is separate from the real integrated edge.
The shared Module 4 integration is merged to `main`. A fresh `main` clone
completed the repeated QNX CP1/CP2 matrix and representative zero-drop trace
review. See [post-merge acceptance](docs/POST_MERGE_ACCEPTANCE.md) for exact
results, including observed watchdog job misses, and
[the earlier branch acceptance](docs/PRE_VIDEO_ACCEPTANCE.md) for comparison.

## Ownership

| Area | Owner | Branch |
|---|---|---|
| `src/edge/sensor/`, sensor tests, `docs/literature/P1.md` | P1 (A) | `feature/p1-sensor` |
| `src/edge/control/` (incl. `edge_main.c`), `src/stress/`, timing scripts, `docs/literature/P2.md` | P2 (B) | `feature/p2-control` |
| `src/broker/`, IPC codec/client/security in `src/common/`, `src/telemetry/`, `host/`, `docs/literature/P3.md` | P3 (C) | `feature/p3-ipc-security` |
| `include/irrigation/` public headers, `config/`, `Makefile`, `tests/integration/` | all (joint review) | PR to `main` |

Rules: work on your own branch, open a PR, at least one other member reviews, then merge
to `main`. Do not edit another owner's directory without their review. Changes to
`include/irrigation/*.h` or `config/experiment.conf` need all three owners to review.

## Layout

```
docs/spec/          specification pack v1.1 (read first)
docs/literature/    P1/P2/P3 reading notes and synthesis
docs/design/        diagrams, FR/NFR, timing and decisions
docs/submission/    report, video outline, reflection, contribution
include/irrigation/ shared contract headers (frozen contract v1)
src/common/         config, monotonic clock, RT thread helpers, event log, IPC codec (P3)
src/edge/sensor/    P1 sensor module (linked into irrigation_edge)
src/edge/control/   P2 control module + edge_main.c
src/broker/         P3 ipc_security_broker
src/telemetry/      P3 telemetry_genai_client (M4)
src/stress/         P2 CPU stress + experiment harness (linked into telemetry)
host/               P3 host receiver, dashboard, GenAI
config/             experiment.conf (shared, frozen before recorded runs)
tests/unit/         portable host tests (logic only, not QNX evidence)
tests/qnx/          target tests (qnx_tests binary)
tests/integration/  joint harness
scripts/            build/deploy/run/collect/analyze
evidence/           real run output (raw runs stay local, see evidence/README.md)
```

## Build

QNX target (requires QNX SDP 8.0 environment sourced, `qcc` on PATH):

```sh
make all          # build/qnx/{irrigation_edge,ipc_security_broker,telemetry_genai_client,qnx_tests}
make test-qnx     # builds build/qnx/qnx_tests (run it on the target)
```

Host logic tests (any machine with gcc; NOT QNX evidence):

```sh
make test-host    # on Windows/MinGW use: mingw32-make test-host
```

All three binaries take `--config PATH --run-id ID --mode MODE` where MODE is one of
`normal`, `baseline`, `pi_only`, `ipc_only`, `resolution`. `ID` is
`<u64 nonce>-<name>` (for example `1733000001-baseline-t01`); the numeric prefix is the
run nonce used in the wire protocol and the whole string is the evidence directory name.

Start order on the target: broker, then edge, then telemetry (see `scripts/`).

## Member C dashboard and native telemetry test

Run from the repository on this Windows PC (vm1 and QNX SDP 8.0 required):

```powershell
python host/setup_local_model.py --model qwen3
python host/start_local_model.py --background
python host/run_telemetry_tests.py --target 192.168.56.101 --with-genai
```

For the actual captured run already in this branch:

```powershell
python host/telemetry_dashboard.py --http-port 8013 --replay evidence/summary/p3-telemetry-1796458476239583700/host/capture.jsonl --comparison evidence/summary/p3-native-1796399244203901400/contention-summary.json --analysis evidence/summary/p3-telemetry-1796458476239583700/genai-qwen3-attempt-02/display-analysis.json
```

Open [the local dashboard](http://127.0.0.1:8013). Replay is visibly labeled
REPLAY; it uses real captured QNX packets containing explicitly scripted
COMPONENT_TEST reports. Model/runtime downloads remain in ignored `build/`.
GenAI is interpretation requiring review and has no pump-control API.

For actual P1 sensor + P2 control + P3 telemetry integration on this PC/vm1:

```powershell
python host/run_team_integration.py --paired --cpu 1
```

This runs native P3 regression, 10 baseline/resolution and 5 auxiliary trials
per CP on vm1, requests CPU1 and verifies critical RT-thread affinity, captures
real APPLICATION packets, pauses/restarts the host receiver, and checks
dashboard pump state against edge OFF-latch logs. The CPU1 choice is based on
[the timer probe](evidence/summary/pvg0-20261205/summary.json); CPU0 was
unsuitable on this two-vCPU VM. For the shorter one-trial compatibility smoke,
omit `--paired`.

Use `python host/run_integration_traces.py` for three separate representative
traced trials. Raw `.kev` files stay in ignored `evidence/raw-traces/`; the
curated trace summary and timing scope are in the acceptance page. On Windows,
clone to a short path with `git -c core.longpaths=true clone ...` because older
evidence filenames exceed the default path length in deep directories.
