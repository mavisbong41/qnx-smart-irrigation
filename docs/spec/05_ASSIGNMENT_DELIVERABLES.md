# Assignment rubric and deliverables — completion checklist

Source: lecturer `Detail_Instruction_UBIC_Assignment_2026.pdf` (6 pp.), Week05 QNX Neutrino lecture, QNX Installation learning guide, team proposal Section 3.1 (latest uploaded MD). This is a traceability checklist, not a claim that any item has already been implemented. Ignore original dates; use lecturer's updated schedule separately.

## 1. Requirements traceability
| Lecturer source | Required coverage | Evidence/owner |
|---|---|---|
| p1 brief/outcomes | existing published UbiComp SDG application adapted to SIL, no hardware; multi-process/thread C/C++ and four modules | Base paper mapping, architecture, G2; all |
| p2 outcomes | compare RTOS architectures; generate and solve interacting concurrency conflicts, verify timing | comparative matrix, real experiments G3; all |
| p2 role examples | M1 sensor/context, POSIX timers, ring, mutex, pulses | P1 + T02–05 |
| p2 role examples | M2 FIFO actuator/watchdog, condvar, PI, WCET logging | P2 + T06–09, T16–19 |
| p2 role examples | M3 native synchronous IPC, security, async event, disconnect | P3 + T10–15 |
| p2 role examples | M4 low priority worker, name_open/MsgSend, JSON/UDP, host dashboard/GenAI, stress harness | shared + T16–24 |
| p3 §3.1(i) | cite peer-reviewed base application, SDG; IoT edge and security (integrity, auth, access), FR/NFR and Ti/Ci/Di/Pi | Report §§1–2; master/contract; all |
| p3 §3.1(ii) | 3–4 CP papers, 1 per member; synthesize and compare CPs and synchronization; map 2 interacting CPs | three individual notes + synthesis, architecture causal chain; all |
| p3–4 §3.2(i–ii) | min 3 articles about different RTOSs, one QNX; compare multitasking, scheduling, memory protection, determinism, kernel, IPC, fault tolerance, application suitability; explain solving both CPs in each | Report §3 and citations; all |
| p4 §3.3(i) | Git, real QNX 8.0/7.1 virtual target, integrated multi-process/thread C/C++, periodic simulation | G0–G2, build instructions, logs and actual source |
| p4 §3.3(ii–iii) | baseline, QNX resolution, verification using profiler or high-resolution timestamps | G3, events/jobs, `.kev`, analysis |
| p4 §4 | suggested report structure including discussion, reference/AI declaration/contribution matrix | report |
| p5 §5 | 10% report, 3% video, 3% source ZIP, 2% group reflection, 2% individual forum | G4 checklist below |
| p5 §6 | real documented application, academic writing, citations, clear visuals, individual participation, academic honesty | final audit; all |

The lecturer's examples are retained as project scope, not represented as the only permissible architecture. The three-member/shared-M4 decision is the group's arrangement, not independently verified lecturer approval. Confirm the lecturer accepts this where the PDF later uses four-member wording. 
No guarantee of marks is possible. Remaining uncertainty: literature suitability as UbiComp case studies, actual VM/API/trace support, empirical timing, updated submission details.

## 2. Literature plan
Phase 1 base:
- Boukri et al. (2026), Applied Water Science, https://doi.org/10.1007/s13201-025-02727-4 . Source includes ESP32, soil moisture, DHT11, pump and remote monitoring. Compare original vs adaptation and explain SDG mechanism, not a measured SDG impact claim.

Phase 1 individual CP papers (retain proposal):
- P1 Kim et al. (2021), PASAN, USENIX Security, https://www.usenix.org/conference/usenixsecurity21/presentation/kim .
- P2 Al Arafat et al. (2024), IEEE TCAD, https://ieeexplore.ieee.org/abstract/document/10745856 ; full text link in P2 file.
- P3 Becker, Dasari & Casini (2023), IEEE RTAS, https://www.iris.sssup.it/handle/11382/559313 ; full text in P3 file.
These publications were located, but each member must read the full text, confirm actual case/page, publication metadata and evidence of UbiComp relevance. PASAN is bare-metal embedded, ROS 2 is robotics/middleware, Becker is RTOS IPC predictability; do not claim irrigation case studies. If lecturer interprets UbiComp case studies narrowly, confirm acceptance or replace with an appropriate peer-reviewed application case study and revise synthesis before finalizing. Each member records problem, system, triggering condition, actual consequence, proposed mechanism, evaluation and applicability. Synthesis compares race conditions, inversion, starvation, deadlock and blocking where supported; discuss absent cases as not addressed, not invented. Map exactly chosen CP1 and CP2 into our architecture and causal chain. Sensor failure is not CP3.

Phase 2 three RTOSs (separate literature section; prefer at least three distinct additional articles even if Becker can also support QNX):
- QNX source: Dasari, Becker, Casini & Blaß (2022), *End-to-End Analysis of Event Chains under the QNX Adaptive Partitioning Scheduler*, IEEE RTAS, https://doi.org/10.1109/RTAS54340.2022.00025 ; author-hosted full text https://retis.santannapisa.it/~d.casini/papers/2022/RTAS2022/RTAS2022.pdf . Also use Becker et al. (2023) for IPC. Do not imply APS is enabled in our FIFO experiment.
- FreeRTOS source: *Performance study of real-time operating systems for internet of things devices*, https://doi.org/10.1049/iet-sen.2017.0048 .
- µC/OS-II source: *Timing Comparison of the Real-Time Operating Systems for Small Microcontrollers*, https://doi.org/10.3390/sym12040592 .
The two comparative articles cover FreeRTOS and µC/OS-II; use Dasari (QNX) + these two as three distinct Phase 2 articles; Becker supports IPC additionally. Verify authors/year/versions, read full text; supplement official manuals (not substitute for required articles). P1 owns FreeRTOS, P2 QNX, P3 µC/OS-II; all jointly review.
Matrix columns: QNX Neutrino (actual SDP version), FreeRTOS (specified version/port), µC/OS-II (specified version/port); rows kernel architecture, task/thread model, preemption and policies, mutex/PI semantics, queues/semaphores/message passing, native IPC blocking, memory protection/isolation, fault tolerance, timing determinism, resources, suitability, CP1 solution, CP2 solution and trade-offs. Avoid saying all FreeRTOS ports lack MPU or that mutex inheritance is identical to QNX. µC/OS-II mutex mechanism differs from QNX; use version-specific source. Other RTOSs are literature comparison, not implementation requirement. Do not transplant measured timing between different platforms.

QNX references verified public entry points:
- Quickstart target: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.qnxsdp.quickstart/topic/create_target_system.html
- VM IDE: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.ide.userguide/topic/creating_qnx_vm.html
- Native IPC: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/ipc_Message_API.html
- Named server/pulse/system messages: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_attach.html
- Mutex protocol: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/pthread_mutexattr_setprotocol.html
- Timeout: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timertimeout.html
- Unblock semantics: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/channelcreate.html
- Event registration: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgregisterevent.html
- Event delivery: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgdeliverevent.html
- Trace: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/t/tracelogger.html
Week05 slides p26 (inversion), p27 (mutex), p30 (inheritance), p35–38 (security), p39–40 (investigation); p16 IPC. Raspberry Pi installation PDF is reference only, not mandatory hardware. Course e-book internal content not fully accessible; user provided chapter links are context rather than binding requirements.

## 3. Technical report (10%, suggested 15–20 pages excluding appendices)
Use original UTM cover from supplied DOCX, with confirmed group details. Suggested exact sections:
1. Introduction & Selected UbiComp SDG Application — background, base paper, adaptation, SDG.
2. Multi-Tasking Architecture & Concurrency Problem Review — diagrams, FR/NFR, timing table, security threat/permissions, individual papers and cross-paper synthesis, interacting CP chain.
3. Literature Review & Comparative Evaluation of RTOS — three+ articles, matrix, CP solutions and justification for QNX.
4. QNX SIL Implementation & Timing Verification — environment, actual modules/API and collaboration, baseline/fixed mechanisms, test method, real traces/logs and measured results, RTA assumptions.
5. Discussion — critical reflection, tradeoffs, limitations, VM timing, observed vs proven WCET, security and generalizability.
6. Conclusion — answer core question based on evidence, limitations, no invented claims.
7. References, AI Usage Declaration & Author Contribution Matrix — accurate citations, real AI use including Codex/GenAI, validation and each member's real work.
Appendices — detailed requirements/tests/raw evidence excerpts, build/run instructions, trace index; full trace in code package.
Do not submit this development pack as final report. Write report once real evidence exists.

## 4. Presentation & SIL demo video (3%)
Lecturer p5: suggested 6–8 minutes, all members narrate and faces visible; live QNX Virtual Target demo of baseline vs resolution with timing verification. Three members under team's arrangement; all three appear. Separate recordings may be edited together (not expressly mandated/forbidden) but show same integrated main release and consistent evidence. No isolated mock demos.
Proposed 7m30s storyboard:
- 0:00–0:45 P1: real paper, SDG, adaptation.
- 0:45–1:25 P3: architecture, four modules/three processes, actual target startup/pidin.
- 1:25–2:15 P1: sensor context and fault injection, actual timestamps.
- 2:15–3:00 P2: normal pump/priority/watchdog/threshold and deadline definition.
- 3:00–3:45 P3: real IPC and rejected unauthorized message, telemetry, event.
- 3:45–4:55 P2/P3: baseline live QNX run, actual contention and miss; show trace evidence.
- 4:55–6:05 P2/P3: same workload resolution, actual OFF and bounded IPC; show PI trace.
- 6:05–7:05 P2: measured comparison and timing verification, limitations.
- 7:05–7:30 all: concise RTOS tradeoff and conclusion.
Prioritize real baseline/resolution/timing over lengthy slide intro. Show actual terminal/target, profiler and live dashboard. If result fails, fix and rerun or disclose failure; no fake success. PPT file is not separately required by this PDF. 
Readiness: G2/G3 done, actual recorded evidence verified, all three understand own work, final release commit referenced. 

## 5. Source code ZIP (3%)
Integrated C/C++ prototype, source, Makefile, actual System Profiler trace files, text/logs/results, scripts, README and Git contribution evidence. Clean clone/rebuild check; no secrets/license/VM image. Include host dependencies and startup instructions. Do not confuse this spec-only ZIP with final implementation submission.

## 6. Group reflection (2%)
500–1000 words, Gibbs model: description, feelings, evaluation, analysis, conclusion, action plan. All three real individual technical/collaborative reflections plus group synthesis. Write only from real experiences, not invented issues.

## 7. Individual forum (2%)
Each member posts at least one meaningful question on another group's work and one thoughtful response. Track actual links/screenshots or e-learning evidence as permitted. No one member posts for another.

## 8. Final sign-off
Every rubric row has artifact path and responsible reviewer; no NOT RUN/blocked item silently marked passed. Record actual remaining gaps, contribution, QNX target info, AI usage and lecturer clarification. All three review before submission.

## 9. Lecturer reference audit
Use `06_LECTURER_REFERENCE_MAPPING.md` for exact course reference links, access status, the lecturer-linked Table 1 timing paper, and source-to-artifact mapping. Include relevant verified references in report and distinguish the additional methodological sources from the required literature categories.
