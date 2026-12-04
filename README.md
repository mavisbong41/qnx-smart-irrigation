# QNX Smart Irrigation (SCSE3143 Ubiquitous Computing)

QNX-Based Real-Time Smart Irrigation: Secure IPC, Concurrency Resolution and Safety
Control in Software-in-the-Loop. SDG 2, Target 2.4.

The authoritative specification is in [`docs/spec/`](docs/spec/README.md). Read it in
order before changing code. Coding agents must follow [`AGENTS.md`](AGENTS.md).

## Status

The Member C branch implements the initial native IPC broker/client and security
codec; see [`docs/design/p3_ipc.md`](docs/design/p3_ipc.md) for its scope, tests and
target commands. Sensor/control/telemetry entry points in this branch remain
bootstrap placeholders pending their owners' integration. Cross-building is not
QNX runtime evidence: target acceptance still requires actual execution (see
[`docs/G0_CHECKLIST.md`](docs/G0_CHECKLIST.md)).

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
