# P1 — Edge Sensor & Context Awareness (original A)
Read master and shared contract first. Own `src/edge/sensor/`, sensor tests and `docs/literature/P1.md`; implement all tasks. P2 owns edge executable; P3 owns IPC. No new separate process for sensor.

| ID | Implementation task | Acceptance |
|---|---|---|
| P1-01 | Periodic sensor thread: `timer_create(CLOCK_MONOTONIC,...)`, `timer_settime`, QNX pulse notification; absolute release accounting | Real QNX timer and pulse; actual release times, overrun detection, no drifting sleep-loop |
| P1-02 | Deterministic simulation of soil moisture, air temperature, air humidity, valid ranges and repeatable noise/outliers using seeded data | Same seed/scenario generates same intended inputs; unit tests boundaries; no random outcomes for main fault demo |
| P1-03 | Fixed 64-entry producer/consumer ring, mutex, condition variable, overflow counters | Multi-threaded actual execution; no torn snapshot; defined drop-oldest policy with counter and valid ordering |
| P1-04 | Filter thread: median of last 3 valid moisture readings, reject out-of-range; optional bounded rate-of-change rule specified/tested; context from temperature/humidity flagged as high evaporation (>=30 C and <=50% RH) without overriding safety/thresholds | Deterministic expected filtered output; invalid sample never refreshes freshness; context demonstrated separately |
| P1-05 | Publish coherent snapshot using contract, monotonic sampled/published/last_valid times, sequence and quality flags | P2 reads directly via API; timestamp never refreshed by ambient-only data, stale sample, replay or read operation |
| P1-06 | `MsgSendPulse` anomaly notification for fault/invalid input; control side pulse receiver agreed with P2 | Native delivery shown; failure recorded, not needed for safety detection |
| P1-07 | M4 fault injection: normal, moisture dropout at configured time, invalid/noisy data, restoration; fault means no genuine new moisture sample while ambient updates may continue | Capture actual last valid sample and fault ack; pump already ON before dropout; deterministic input across modes |
| P1-08 | Thread lifecycle, stop/wake/join, sensor API, bounded lock hold, logging | Real QNX integration with P2; no busy spin outside designed stress; clean shutdown |
| P1-09 | Tests for ranges, thresholds input, median, ordering, overflow, stale timestamp, timer/pulse, repeated fault/recovery and concurrency | Actual unit + QNX result files; failures visible |
| P1-10 | Section 3.1(i) base paper IoT edge mapping and individual CP review; Phase 2 FreeRTOS literature and comparison contribution | Cite paper details; distinguish original implementation from adaptation; explain how CP1/CP2 would be addressed |

Implementation: start with dry valid moisture <=20% and realistic stable ambient input; in ordinary demonstration include dry/mid/wet transitions. Main CP scenario maintains dry valid input until dropout, ensuring pump ON. After fault, avoid recycling cached dry value as a new sample; filter clears/reset window on recovery, counts only genuine fresh samples. P2 owns recovery latch count using new sequence IDs. Report periodic release and filter job records.

Shared M4 responsibility: publish fault time and last accepted sample, help runner coordinate stale onset, support replayed input fixture; jointly verify three processes and stress scenarios. P1 does not bypass broker authentication or write pump state. P1 can run host logic tests before target is ready, but no native task accepted without real QNX run.

Individual paper: Kim et al. (2021), PASAN, https://www.usenix.org/conference/usenixsecurity21/presentation/kim . Explain actual peripheral transaction concurrency bugs and mitigation, relate to shared state/ring locking. This is an embedded case study, not irrigation-specific. Read full paper; do not invent examples. Provide evidence of individual reading, comparison with P2/P3 and relevance to two chosen CPs. Demo: describe base adaptation, sensors/filter/pulses, inject fault and show timestamp/quality. Commit your own work.
