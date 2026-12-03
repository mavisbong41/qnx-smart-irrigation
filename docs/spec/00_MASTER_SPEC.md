# Master development specification

## 1. Project identity and scope
SCSE3143 Ubiquitous Computing, Semester I 2026/2027, Section 05, UTM.
Proposed title: **QNX-Based Real-Time Smart Irrigation: Secure IPC, Concurrency Resolution and Safety Control in Software-in-the-Loop**.
SDG 2, Target 2.4 (sustainable agriculture).

Base research: Boukri et al., *Analysis and experimental implementation of affordable smart irrigation system using IoT to reduce agricultural costs and minimize water usage*, Applied Water Science (2026), https://doi.org/10.1007/s13201-025-02727-4 . Retain soil moisture, air temperature/humidity, irrigation pump and remote observation. The source uses ESP32, capacitive soil sensing, DHT11 and Blynk, with irrigation thresholds 20%/80%. Adapt to simulated sensors/actuator, QNX timing, secure IPC, fault handling and host monitoring. Do not claim measured water savings from our simulation or that the original authors used QNX.

Core question: while the pump is ON, can the system shut it OFF within its specified deadline after the moisture stream becomes stale, even with competing CPU work and IPC contention? Sensor loss is a test trigger; CP1 = priority inversion, CP2 = synchronous IPC blocking. They interact through an IPC server that waits for a mutex held by a lower-priority worker.

No physical pump, sensors, Raspberry Pi, cloud deployment or mobile APK. Actual QNX native C/C++ execution in a virtual target is mandatory. Host UI and GenAI are non-real-time and never control the pump.

## 2. Authority and classification
Lecturer assignment: `Detail_Instruction_UBIC_Assignment_2026.pdf`, pp. 1–6. Role table on p. 2 is explicitly an example; sections 3.1–3.3 and deliverables specify the assessed work. Keep every named example primitive in this project to reduce omissions, but do not mislabel our own feature choices as lecturer mandates. 
- M = explicit assessed requirement.
- E = lecturer example retained as project acceptance.
- D = team design choice, now required by this specification unless jointly amended.
- V = environment-dependent verification before implementation; not a pass or permission to omit.
Three-person group: P1/P2/P3 each leads one module; jointly lead Module 4 per group's proposal. PDF permits 3 or 4 in learning outcomes but later says four-member team/all four present. Record the lecturer's three-person/shared-module clarification if available; all three must present. Do not invent confirmation.
Phase 3 permits profiler traces OR high-resolution timestamps; code deliverable lists profiler traces. Retain both as acceptance requirements.

## 3. Architecture and ownership

| Module | Owner | QNX process | Threads and key responsibilities |
|---|---|---|---|
| M1 Sensor/context | P1 | irrigation_edge | periodic sensor, context filter, anomaly pulses, bounded ring |
| M2 Actuator/safety | P2 | irrigation_edge | actuator, watchdog, safety notification worker |
| M3 IPC/security | P3 | ipc_security_broker | receive/dispatch, shared broker state, low-priority audit worker, bounded cancellation/event handling |
| M4 Telemetry/GenAI/fault tests | all | telemetry_genai_client + host | telemetry poller/UDP, deterministic fault schedule, CPU stress worker, experiment harness, local dashboard and GenAI |

P1/P2 share memory only inside irrigation_edge. P3 owns broker state and all native synchronous IPC implementation. P1 does not create a separate sensor process; P2 owns the integration executable entry point, P1 provides a module API. M4 has its own QNX process; host is outside QNX. At least three concurrently running QNX processes and multiple real threads, with actual exchanged data. Data/control: sensor -> filtered snapshot -> actuator; actuator/watchdog -> secure broker -> telemetry client -> host. Watchdog reads local freshness and, in resolution, switches virtual pump OFF without needing broker/host. Baseline deliberately uses unsafe synchronous approval on the watchdog path for a controlled demonstration. No unsafe baseline in a physical system.

## 4. Functional acceptance (IDs stable)
| ID | Class | Requirement | Lead |
|---|---|---|---|
| FR01 | M/E | Simulate soil moisture, temperature, humidity, noise, stale/fault and periodic acquisition | P1 |
| FR02 | E | Context-aware filtering, validity checks, ring buffer and anomaly pulse | P1 |
| FR03 | M/D | Automatic pump hysteresis and safe initial OFF state | P2 |
| FR04 | E/D | Highest application priority actuator/safety path, watchdog and bounded safe OFF | P2 |
| FR05 | D | Stale detection, timeout latch and controlled recovery | P2 |
| FR06 | M/E | Native named synchronous request/reply across processes | P3 |
| FR07 | M/E | Integrity, authentication, access protection, malformed/replay rejection | P3 |
| FR08 | E | Registered asynchronous event delivery and disconnect/unblock handling | P3 |
| FR09 | E | Low-priority telemetry client, JSON/UDP host bridge, local dashboard | P3 |
| FR10 | E | Host-side GenAI grounded on observed telemetry; offloaded, noncritical | P3 |
| FR11 | M/E | Real mutex priority inversion interacting with IPC blocking and CPU stress | P2/P3 |
| FR12 | M | Baseline and corrected QNX runs using same workload; record timing/data integrity | all |
| FR13 | M | Multi-process/multi-threaded integration, actual QNX build/run and Git | all |
| FR14 | D | Bounded queues, clean startup/shutdown and explicit errors | all |

## 5. Nonfunctional requirements and timing contract (initial design, not measured)
QNX SDP 8.0 x86_64 virtual target, single vCPU for controlled experiment (or equivalent verified single-core affinity); use same SDP/image, hypervisor, CPU allocation, clocks, seeds and build flags across compared runs. SDP 7.1 permitted by assignment only after joint change and API validation. C11/POSIX and QNX native APIs, qcc cross-compiler; no Linux stubs presented as QNX. Verify actual SCHED_FIFO/priority readback and clock resolution. All numeric values below are engineering choices; use pre-run calibration and freeze the configuration before recorded experiments.

| Task | T or minimum interarrival ms | C design budget ms | D relative ms | nominal P (higher number = higher priority) |
|---|---:|---:|---:|---:|
| Watchdog periodic check + safe action | 20 | 2 | 20 | 40 |
| Actuator evaluation | 50 | 3 | 50 | 38 |
| Sensor acquisition | 100 | 2 | 100 | 30 |
| Context filter | 100 | 3 | 100 | 29 |
| Safety notification client | 50 minimum, coalesce | 2 CPU | 50 | 32 |
| Broker request service | 20 minimum for ordinary aggregate arrivals; reserved urgent request may coincide | 3 CPU | 50 | 26 base, may inherit client priority |
| M4 bounded CPU stress job | 1000 minimum | 180 | 500 | 20 |
| Telemetry polling | 500 | 5 CPU | 500 | 12 |
| Broker audit worker | 1000 minimum | 2 normal / 15 injected CPU | 1000 | 10 |
| Log writer | 100 minimum | 3 | 100 | 8 |

The watchdog has highest safety priority, actuator is next; together they implement the lecturer's highest-priority control/safety subsystem. Stress workload and audit hold are deliberate test demand, not normal design performance. Startup/test orchestration and pulse listeners must have declared priorities, bounded work and be documented in final task inventory; no unexplained runnable high-priority thread. Broker arrival model includes urgent bursts; measure and analyze actual arrivals, not independent periodic assumptions. CPU budget excludes blocked waiting; record both CPU and wall time. Broker service CPU budget excludes separately attributed audit lock-holder work. Any overrun is evidence, not silently clipped. 
- Sensor nominal 100 ms; stale if `now - last_valid_moisture_ns >= 350 ms`. Initial missing data keeps pump OFF.
- Stale onset = last accepted valid moisture timestamp + 350 ms; **end-to-end shutdown deadline = stale onset + 100 ms**. Record injection-to-off separately. Per-watchdog-job D=20 ms is distinct from end-to-end D=100 ms.
- Resolution must have zero shutdown deadline misses in the declared recorded test matrix, and report any task deadline misses even if pump shuts down safely. No claim of proven hard-real-time guarantee on general-purpose hypervisor.
- IPC client timeout target 30 ms in resolution (including SEND and REPLY wait); server must be cancellable/nonblocking enough for effective timeout. Report observed timeout, not claimed exact 30 ms. Safety action must not rely on timeout.
- Fixed ring size 64; bounded broker/log queues; no unbounded allocations on safety path; dropped telemetry counted; no dropped safety events silently.
- Safe shutdown is a simulated pump state transition recorded on QNX, not real hardware response. Authentication keys never in repo/logs. Host disconnect cannot affect safety.
- Test and report observed maximum CPU execution, response, jitter, mutex and IPC waiting, shutdown latency and missed deadlines; do not label observed max as proven WCET.

## 6. Repository (target layout after implementation)
```
QNX-Smart-Irrigation/
  AGENTS.md
  docs/spec/                 # copy this pack
  docs/literature/           # P1/P2/P3 reading notes and synthesis
  docs/design/               # diagrams, FR/NFR, timing and decisions
  docs/submission/           # report, video outline, reflection, contribution
  include/irrigation/        # contract.h, sensor.h, control.h, ipc.h, metrics.h
  src/common/                # monotonic clock, wire codec, config, logging
  src/edge/sensor/           # P1
  src/edge/control/          # P2; edge_main.c
  src/broker/                # P3
  src/telemetry/             # P3 lead; M4
  src/stress/                # P2 lead; linked to telemetry executable
  host/                      # P3 lead; local receiver/dashboard/GenAI
  config/                    # experiment.conf, example role-key paths
  tests/unit/                # owners' tests
  tests/qnx/                 # actual target tests
  tests/integration/         # jointly owned harness
  scripts/                   # build/deploy/run/collect/analyze
  evidence/                  # run manifest, logs, .kev traces, summaries
  Makefile
  README.md
  .gitignore
```
No generated binaries, license files, secrets, VM images or huge raw captures in normal Git history. Final ZIP includes source, Makefile, actual required trace files, results and run instructions; larger evidence may be stored separately during development but must be included in submission. Keep manifest hashes.

## 7. Git and environment gate (G0)
One private Git repository; each member uses own account/commits. Initial joint bootstrap: create directories, agreed headers/codec fixture, config, Makefile target stubs clearly not implemented, CI host tests if useful. Tag contract-v1 after review; all three review changes to public headers. Branches `feature/p1-sensor`, `feature/p2-control`, `feature/p3-ipc-security`; shared M4 changes remain owner-specific directories. PRs reviewed by at least one other member, merge to main, no overwriting others' files. Record substantive individual contributions, report/video/test ownership. Each person can develop on own PC; integration runs on one verified QNX target, and each member should validate their module there or on same-config VM.
G0 requires: QNX account/noncommercial license, QSC/SDP, compatible VM target with qconn/SSH, qcc build/deploy Hello World, uname/pidin actual target proof, timers, priorities, mutex protocols, native IPC ping, crypto library and registered event probe, monotonic clock/condvar support, UDP target-to-host, and trace capture/open `.kev` in System Profiler. Verify the virtual network host address; 10.0.2.2 is QEMU user NAT example, not universal. Use official Quickstart for actual hypervisor. If blocked, record real error; Linux host testing does not close G0.

## 8. Workflow and definition of done
G0 environment and contract -> parallel P1/P2/P3 development -> integrated M4 and normal run -> baseline/fix experiments -> verified main release -> video/report/source/reflection/forum. Each owner implements all tasks in their file, provides tests and real target evidence, reviews cross-module interfaces, writes their literature and RTOS contributions, and joins integrated demo. No MVP vs final split. A task is not done if mocked, untested, silently skipped or only visually rendered. Do not fabricate .kev, PASS, logs, timing, citations or Git contributions. See integration and deliverables files for detailed exit gates.

## 9. Lecturer reference audit supplement
Read `06_LECTURER_REFERENCE_MAPPING.md` before freezing G0. Its explicit paired data-integrity checks, timing documentation and bounded T25 diagnostic supplement existing acceptance. No contract or main scenario changes.
