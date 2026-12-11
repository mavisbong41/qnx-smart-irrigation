# QNX Smart Irrigation

SCSE3143 Ubiquitous Computing project on QNX Neutrino 8.0. This software-in-the-loop
prototype adapts a published soil-moisture irrigation system to study how a virtual
pump behaves when sensor data stops arriving under CPU and IPC contention. It
models soil moisture, air temperature, and humidity for an application related
to SDG 2, target 2.4.

The last accepted moisture sample becomes stale after **350 ms**. From that
point, the experiment measures whether the virtual pump switches OFF within
**100 ms**. The sensor, controller, and broker run on a QNX virtual target.

[Application and literature background](docs/literature/P1.md)

## Start here

| If you want to… | Go to… |
|---|---|
| Follow the demo | [Watch the demo on YouTube](https://youtu.be/3uvsqer0qKY) and use the [recording walkthrough](docs/submission/DEMO_GUIDE.md). Around 2:00, look for the sensor fault and acknowledgment. Around 6:30, compare the baseline and resolution results. |
| Review the results | [Recorded QNX results](#recorded-qnx-results) and the [evidence index](#evidence-index). |
| Inspect the dashboard capture | [Dashboard replay](#replay-a-recorded-component-run). |
| Build or reproduce a trial | [Build instructions](#build) and [one-vCPU run instructions](#one-vcpu-target-over-ssh-p2-vm). |
| Review individual contributions | [P1 contribution record](docs/submission/P1_CONTRIBUTIONS.md), [P2 contribution record](docs/submission/P2_CONTRIBUTIONS.md), and [P3 contribution record](docs/submission/P3_CONTRIBUTIONS.md). |

## How it works

```mermaid
flowchart LR
    subgraph QNX["QNX Neutrino virtual target"]
        subgraph EDGE["irrigation_edge"]
            SENSOR["P1 sensor and filter"] -->|Local snapshot| CONTROL["P2 watchdog and virtual actuator"]
        end
        BROKER["P3 ipc_security_broker"]
        TELEMETRY["Module 4 telemetry_genai_client"]
        CONTROL -->|Sensor and pump reports| BROKER
        TELEMETRY -->|Authenticated snapshot requests| BROKER
        BROKER -->|Snapshot replies and event notifications| TELEMETRY
    end
    TELEMETRY -->|JSON over UDP| HOST["Read-only host dashboard"]
    HOST --> ANALYSIS["Host-side GenAI analysis"]
```

| Component | What to inspect |
|---|---|
| Sensor and filter | Monotonic timer pulses, a 64-entry drop-oldest ring, median filtering, and reproducible moisture dropout. [P1 module](src/edge/sensor/README.md) |
| Watchdog and virtual actuator | Local freshness checks, an OFF latch, and controlled recovery. [P2 controller](docs/design/p2_control.md) |
| Broker | Native QNX IPC with HMAC authentication, role permissions, and registered event notifications. [P3 IPC](docs/design/p3_ipc.md) |
| Telemetry | The QNX client queries the authenticated broker, then sends a read-only JSON/UDP feed. The dashboard filters by the configured VM address. [Telemetry design and trust boundaries](docs/design/p3_telemetry.md) |

The watchdog and actuator own the pump state locally. The host dashboard and
GenAI read telemetry outside the pump-control path.

## Experiment configuration

All three target processes use `--config PATH --run-id ID --mode MODE`. The
run ID has the form `<u64 nonce>-<name>`, such as `1733000001-baseline-t01`.
Use the same run ID and mode for the broker, edge, and telemetry in a trial.
The numeric prefix is the wire nonce and the full ID names the evidence directory.

| Default setting | Value |
|---|---:|
| Sensor acquisition period | 100 ms |
| Watchdog period | 20 ms |
| Stale threshold and shutdown deadline | 350 ms, then 100 ms |
| Dry ON and wet OFF thresholds | 20% and 80% |
| Recovery samples | Three consecutive fresh readings |
| Planned fault offset | 2,000 ms |

The moisture dropout is the shared trigger. **CP1** reproduces priority inversion
at the broker audit mutex under CPU load. **CP2** reproduces a watchdog waiting on
synchronous IPC when the broker stalls. Keep the workload and seed consistent
across compared modes. [Shared configuration](config/experiment.conf) ·
[Experiment protocol](docs/spec/04_INTEGRATION_AND_TESTING.md)

| Mode | Intervention |
|---|---|
| `normal` | Dry-to-wet demonstration with local pump control and periodic sampling. |
| `baseline` | No priority inheritance at the audit mutex. The stale watchdog waits for the broker before switching OFF in the controlled trial. |
| `pi_only` | Enables priority inheritance at the audit mutex while retaining the baseline watchdog wait. |
| `ipc_only` | Switches OFF locally and uses bounded IPC for notification while the audit mutex uses its baseline protocol. |
| `resolution` | Combines audit mutex priority inheritance with local pump shutoff and bounded notification. |

Target startup order is broker, edge, then telemetry. The integration drivers
handle deployment and setup for their respective VMs. [Mode policies](docs/design/p2_control.md#3-behaviour-per-mode-run_mode_policy)

## Recorded QNX results

The **61-trial one-vCPU QNX 8.0 matrix** used binaries built from `602861d`.
All tests met their mode-specific criteria. Baseline and stalled-broker PI-only
trials passed by reproducing a deadline miss. Fixed trials passed by switching
OFF within 100 ms of stale onset. The normal trial switched ON when dry and OFF
when wet. [Run manifest and results](evidence/summary/onecpu-20261206/README.md)

| Scenario | Mode | Trials | Stale onset to pump OFF |
|---|---|---:|---:|
| CP1 mutex contention | Baseline | 10 | 219.8–229.0 ms |
| CP1 mutex contention | PI-only | 5 | 25.0–28.2 ms |
| CP1 mutex contention | IPC-only | 5 | 7.6–10.0 ms |
| CP1 mutex contention | Resolution | 10 | 7.0–9.9 ms |
| CP2 broker stall | Baseline | 10 | 500.9–502.8 ms |
| CP2 broker stall | PI-only | 5 | 501.9–502.9 ms |
| CP2 auxiliary case without a broker stall | IPC-only | 5 | 7.9–9.4 ms |
| CP2 broker stall | Resolution | 10 | 5.2–9.6 ms |

Measure stale onset as the timestamp of the last accepted moisture sample plus
the configured stale threshold. Then subtract stale onset from the first
relevant `PUMP_OFF` event using the QNX monotonic clock. Track periodic job
deadlines separately from this pump deadline. The latency ranges describe the
tested VM and workload. The linked integrated kernel traces belong to an earlier
two-vCPU run. [Timing analysis](docs/design/timing_analysis.md) ·
[Trace and job results](docs/POST_MERGE_ACCEPTANCE.md)

## Ownership

| Work package | Primary paths | Team branch |
|---|---|---|
| P1 sensor and context | [Sensor source](src/edge/sensor), [portable sensor tests](tests/unit/test_sensor_core.c), [target sensor tests](tests/qnx/p1_sensor_tests.c), [literature](docs/literature/P1.md) | `feature/p1-sensor` |
| P2 actuator, safety and timing | [Edge control](src/edge/control), [stress harness](src/stress), [timing scripts](scripts), [literature](docs/literature/P2.md) | `feature/p2-control` |
| P3 broker and telemetry | [Broker](src/broker), [shared IPC implementation](src/common), [telemetry process](src/telemetry), [host tools](host), [literature](docs/literature/P3.md) | `feature/p3-ipc-security` |
| Joint integration and contract | [Public headers](include/irrigation), [shared configuration](config/experiment.conf), [Makefile](Makefile), [integrated tests](tests/integration) | Pull request to `main` |

Open a pull request to `main` and have another team member review it. Get all
three owners to review changes to the public headers or the shared experiment
configuration. [Contribution guide](docs/CONTRIBUTING.md)

## Layout

| Path | What it contains |
|---|---|
| [docs/spec](docs/spec/README.md) | Requirements, shared contract, component ownership and acceptance criteria. |
| [docs/design](docs/design) | Implementation details, known timing limits, and integration decisions. |
| [docs/submission](docs/submission) | Demo guide and contribution evidence for the report. |
| [tests/unit](tests/unit) · [tests/qnx](tests/qnx) · [tests/integration](tests/integration) | Portable tests, native component tests, and paired scenario drivers. |
| [evidence](evidence/README.md) | Committed QNX summaries and conventions for local raw artifacts. |

Read the relevant [specification](docs/spec/README.md) and [agent instructions](AGENTS.md)
before editing shared code.

## Build

Use QNX SDP 8.0 with the x86-64 toolchain and a QNX Neutrino 8.0 VM for native
testing. On Windows, a short checkout path and `core.longpaths=true` help when
checking out deep evidence paths.

Load the SDP environment, confirm `qcc` is on your path, and run from the repo
root. In Git Bash, source `qnxsdp-env.sh` from your SDP installation first.

```sh
command -v qcc
make all test-qnx
```

`make all` builds the three application processes under `build/qnx/`.
`make test-qnx` also builds the native test runner and helper binaries, including
`m4_load` for the integrated fault runs. Its name refers to a build target. Run
the resulting binaries on the QNX guest to collect target results.

### Host checks

The portable C suites require GCC, pthreads, OpenSSL development libraries,
and a shell with `sh`. The analysis suite uses Python 3.

```sh
make test-host
make test-scripts
```

On Windows with MinGW and Python installed, the corresponding commands are
`mingw32-make test-host` and `mingw32-make test-scripts PYTHON=python`.
For the native P1 component suite, see the [sensor validation guide](src/edge/sensor/README.md#reproduce-p1-validation).
For target environment probes, see the [G0 checklist](docs/G0_CHECKLIST.md).

## Dashboard

### Replay a recorded component run

Run this command from the repository root. It uses a captured QNX feed and a
saved model analysis. The dashboard identifies it as REPLAY and shows its
COMPONENT_TEST source label.

```powershell
python host/telemetry_dashboard.py --http-port 8013 --replay evidence/summary/p3-telemetry-1796458476239583700/host/capture.jsonl --comparison evidence/summary/p3-native-1796399244203901400/contention-summary.json --analysis evidence/summary/p3-telemetry-1796458476239583700/genai-qwen3-attempt-02/display-analysis.json
```

Open the [local dashboard](http://127.0.0.1:8013). Examine the run ID, source
label, measured values, pump state, and sample history. The replay preserves
the original capture.

### Receive live telemetry

Use the host interface reachable from the guest and the VM's source address.
Start the receiver before telemetry. Match the receiver port and interface
address to a reviewed per-run configuration.

```powershell
$vmIp = '192.168.56.101'
$hostIp = '192.168.56.1'
python host/telemetry_dashboard.py --udp-bind $hostIp --udp-port 43143 --allow-source $vmIp --output build/live-dashboard
```

The dashboard displays stale or unavailable values, disconnects, and sequence
gaps. Use the QNX event logs to verify pump timing. For Qwen setup and the
native telemetry suite, see the [dashboard and GenAI guide](docs/design/p3_telemetry.md#run-it-on-this-pc).

## Run on a QNX target

### One-vCPU target over SSH (P2 VM)

Use a one-vCPU x86-64 QNX 8.0 VM with working SSH key access as `qnxuser`, a
writable `/data/home/qnxuser`, and about 30 MB free. Stop any previous irrigation
run before starting. The VM must reach the host address provided to the driver
for UDP telemetry.

1. Build from a clean tree with the SDP environment loaded. The recorded run used
   strict compiler warnings.

   ```sh
   make all test-qnx QNX_CFLAGS="-Vgcc_ntox86_64 -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -O2 -g -Iinclude -D_QNX_SOURCE"
   ```

2. Run the paired matrix from the repository root with Python 3, `ssh` and `scp`.
   Replace the sample VM address, host interface address, key path, and SDP path.

   ```powershell
   $vmIp = '192.168.63.128'
   $hostIp = '192.168.63.1'
   $sshKey = Join-Path $HOME '.ssh/qnx_vm'
   $sdpPath = 'C:/qnx800'
   $outputPath = Join-Path 'build' ('onecpu-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
   python scripts/run_onecpu_paired.py --target $vmIp --host-ip $hostIp --key $sshKey --sdp $sdpPath --out $outputPath
   ```

The driver stages the binaries, libraries, and test scripts. It writes a
per-run config, prepares temporary role keys, starts the host receiver and
uses CPU0 on the one-vCPU guest. It runs native P3 regression, the normal case
and the four experimental modes for CP1 and CP2. It copies results to
`--out`, where you can inspect the checkers' outputs and the target archive.
The driver uses a 40-minute wall-time limit for the remote run.
[Driver source](scripts/run_onecpu_paired.py)

### Existing qconn setup

The team also ran on a two-vCPU VM using qconn, with the application threads
pinned to CPU1. The qconn script targets the team's existing VM address and SDK
layout. Its default run is a shorter integration check. `--paired` runs the
repeated matrix. [qconn runner](host/run_team_integration.py) ·
[VM timer probe](evidence/summary/pvg0-20261205/summary.json)

```powershell
python host/run_team_integration.py --paired --cpu 1
```

On that setup, `python host/run_integration_traces.py` collects three separate
representative traces. The committed acceptance notes explain what those
traces show. [Trace runner](host/run_integration_traces.py) ·
[Trace review](docs/POST_MERGE_ACCEPTANCE.md#representative-kernel-traces)

## Evidence index

| Question | Where to look |
|---|---|
| Did the sensor timer, filtering, concurrent readers and fault recovery work on QNX? | [P1 target verdicts, event logs and job logs](evidence/summary/p1-qnx8-20261205/README.md) |
| How long did the pump take to switch OFF in each trial? | [CP1 safety output](evidence/summary/onecpu-20261206/cp1-safety.json) and [CP2 trial CSV](evidence/summary/onecpu-20261206/integrated-trials.csv) |
| Did the safety latch clear after three valid readings? | [Recovery checks](evidence/summary/onecpu-20261206/integrated-recovery.json) and [recovery checker](scripts/check_integrated_recovery.py) |
| Did the host receive a consistent pump state? | [UDP integrity report](evidence/summary/onecpu-20261206/integrity-comparison.json) and [pump-state cross-check](evidence/summary/onecpu-20261206/pump-state-crosscheck.json) |
| Which binaries and target produced the one-vCPU results? | [Build manifest](evidence/summary/onecpu-20261206/build-manifest.txt) and [target information](evidence/summary/onecpu-20261206/results/target-info.txt) |
| Where are kernel-level scheduling and IPC observations? | [Trace results and analysis](docs/POST_MERGE_ACCEPTANCE.md#representative-kernel-traces) |
| How does each test map to a requirement? | [Test matrix](docs/TEST_MATRIX.md) |

Use the committed summaries for review. Keep new raw runs and large `.kev` files
in the designated local evidence paths. Include the required traces and
results in the submission ZIP, along with the tested source and Makefile.
[Evidence layout](evidence/README.md) ·
[Submission checklist](docs/spec/05_ASSIGNMENT_DELIVERABLES.md)
