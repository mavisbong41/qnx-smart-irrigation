# Lecturer reference mapping and pre-development audit — v1.1

This file supplements the nine original specifications. It preserves P1/A, P2/B, P3/C and the shared fourth module. No personal role assignments. The assignment PDF is the grading authority; course examples guide engineering, not additional compulsory application domains. Dates intentionally omitted.

## Source access and hierarchy
- Assignment PDF, 6 pages: inspected; sections 3.1–3.3, 4–6 and 8 govern work. Page 2 explicitly gives an example allocation; preserve its primitives as project design commitments.
- Week05 QNX Neutrino, 42 slides: supplied and inspected.
- QNX installation, 9 pages: supplied and inspected. Pages 3, 6–9: account/licence, QSC/SDP, SSH, Momentics and learning portal. Raspberry Pi-specific image, SD card and hardware steps do not apply to the SIL virtual target.
- Latest team proposal: supplied, preserves base application, papers, roles and interacting CP1/CP2.
- Course e-book: Ubiquitous Computing Case Studies: Industry Applications and Research Projects, https://elearning.utm.my/26271/mod/book/view.php?id=239960 . User supplied chapter titles and links. Internal PETRONAS and IVI slides redirect to login; videos not verified in full. Do not claim to have read/watched inaccessible material. Obtain the slides or transcripts from an authorized team member, review and update this mapping before final report; no credentials in repository.
- Assignment p6 lists Concurrent Programming & RTOS and Real-Time Analysis as main references, and Introduction Ubiquitous Computing, IoT and Embedded Real-Time Systems as related references. These complete lecture sets were not supplied. Team must review actual slides and reconcile terminology, RTA method and report citations; do not claim complete lecture verification yet.

## Reference-to-implementation map
| Source | Applicable engineering lesson | Project artifact / owner |
|---|---|---|
| Week05 slides 5, 8–10 | Logical and temporal correctness; distinguish function-specific hard and soft deadlines | FR04, timing table and separate safety/telemetry classification / P2 |
| Week05 slides 11–16, 17–21 | Microkernel, isolated processes, thread state and communication | Architecture diagram, three native processes, actual IPC and thread-state evidence / all |
| Week05 slides 22–26, 27–30 | Preemption, FIFO, mutex, semaphore distinction, priority inversion and inheritance | T09, T16–19; trace owner/waiter and effective priorities; no fabricated events / P2/P3 |
| Week05 slides 35–38 | Least privilege, process identity and permissions; distinguish app authorization from OS security policy | FR07, T11–12; document actual configured security and limits / P3 |
| Week05 slides 39–41 | Investigate thread state, mutex, service delay and log chronology; IVI race illustration | pidin, slog2info where configured, .kev, correlated event logs, shared-state integrity tests / all |
| QNX installation pp3,6–9 | Development tooling and connectivity | G0 actual virtual target and build/deploy, not Pi hardware / all |
| e-book ch2 PETRONAS DroneCentre | Topic indicates industrial application; use as contextual reference for sensing, monitoring and documented operational needs; detailed claims pending actual content | P1 base-application mapping and P3 telemetry; not a drone feature requirement |
| e-book ch3 Smart Wheelchair | Verified public paper: requirements-derived tests and simulation environment, with fault detection and test prioritization | FR/NFR-to-test-to-evidence matrix, early tests, safety-critical cases first / all |
| e-book ch4 IVI | Provided video titles cover IVI, RTOS, race/priority inheritance, QNX hands-on; detailed video claims pending. Week05 independently supports these concepts | P2/P3 actual baseline/resolution and G0, trace evidence |
| Assignment p6 linked Table 1 | Document timing parameters and perform response-time analysis | P2 timing analysis, Report sections 2 and 4 |

## Lecturer-linked Table 1 (verified)
Jawawi, D. N. A., Mamat, R., & Deris, S. (2007). A Component-Oriented Programming for Embedded Mobile Robot Software. International Journal of Advanced Robotic Systems, 4(3), 371–380. https://doi.org/10.5772/5678
PDF: https://journals.sagepub.com/doi/pdf/10.5772/5678 . Printed p375, Figure 4, Table 1 and Equation 1 show a task composition, periods, experimentally obtained execution times and analytical response times. The paper assumes D=T; our design does not universally do so. Do not copy robot values or priority numbering as irrigation parameters. Use the project's own T, C, D, P, measured CPU time and documented blocking.
For independent single-core fixed-priority tasks under stated assumptions, start R0=C+B and iterate Rnext=C+B+sum(ceil(R/Tj)*Cj) over higher priority tasks. The paper's simpler equation omits explicit B; the extension accounts for bounded blocking only when justified. Compare converged R with D. Account for jitter, sporadic arrivals, IPC/server priority donation and dependent tasks separately; no blanket independent-task guarantee. P2 documents iteration tables, assumptions, analytical bounds where defensible, observed maxima and deadline misses. A design budget is not a measured or proven WCET.

## E-book links for team reading
- PETRONAS slides: https://elearning.utm.my/26271/pluginfile.php/545994/mod_book/chapter/820/Drone%20Petronas.pdf
- PETRONAS videos: https://www.youtube.com/watch?v=zhXiKuthj6E ; https://www.youtube.com/watch?v=HUZNdMc9kcc ; https://www.youtube.com/watch?v=EBR4SrKL2wc ; https://www.youtube.com/watch?v=svTmND9oXL4
- Wheelchair prototype: https://www.youtube.com/watch?v=gwY9vxxLvwI ; conference: https://www.youtube.com/watch?v=CmwjrGawia4
- Jawawi et al. (2021). Requirements-Based Testing for Robotic Wheelchair Tracking Software System. Malaysian Journal of Medicine and Health Sciences, 17(SUPP13), 47–53. https://medic.upm.edu.my/upload/dokumen/2021122817383009_2021_0672.pdf . Public text retrieved. It supports early requirement-based simulation testing and test prioritization; its APFD is not our experiment's result. Supplementary methodology citation, not a substitute for the required base/CP/RTOS literature.
- IVI slides: https://elearning.utm.my/26271/pluginfile.php/545994/mod_book/chapter/826/Important%20of%20RTOS%20in%20IVI.pdf
- IVI videos: https://www.youtube.com/watch?v=zYVdXE6PTzc ; https://www.youtube.com/watch?v=s1XfKAMmZg4 ; https://www.youtube.com/watch?v=cI74mr_394E ; https://www.youtube.com/watch?v=XGJonto6Kl4 ; https://www.youtube.com/watch?v=2uPVGHzx-14

## Additional acceptance clarifications
1. P2/P3 explicitly compare data integrity under identical baseline/resolution workloads, not just timing: count malformed or inconsistent snapshots, invalid accepted messages, sequence gaps/rejections, stale data acceptance and actual integrity outcomes. Distinguish a rejected malicious message from corrupted accepted state; no expectation of corruption solely from PI/IPC blocking.
2. Page 2 M4 example mentions CPU-load/deadlock stress triggers. CPU load is already included in T16–19. Add a bounded lock-cycle diagnostic (T25, P2/P3) in a disposable test-only QNX child process or equivalent isolated test harness: demonstrate a potential cycle using timed acquisition and real wait evidence, enforce external timeout/cleanup, then demonstrate consistent lock ordering. Never stall normal pump safety, and keep CP1/CP2 as the two assessed interacting problems. This is a conservative project addition to cover the example, not a third mandatory CP in section 3.1.
3. P3 document the difference between a named IPC server and a full pathname-based resource manager; explain why the selected server fits the role example. Show actual security privileges, identity and denial tests, not an unsupported claim of an enforced OS-wide policy.
4. Before video, verify all three members narrate and appear, show actual integrated QNX and actual timing comparison. Retain real .kev traces for final code ZIP even though 3.3 permits timestamps as an alternative for timing verification.
5. Maintain an actual requirement-to-test matrix: ID, requirement/source, preconditions, inputs, expected behavior, observed behavior, verdict, evidence path and owner; start NOT RUN. Prioritize safety and integration tests early.
6. Remaining clarifications: lecturer confirmation of shared fourth module in three-member team, individual paper suitability, unavailable lecture/video contents, actual VM and trace capability, true timing results. No guarantee of marks; no fabricated evidence.

## Change record
v1.1 adds source mapping, the lecturer-linked timing reference, explicit data-integrity metrics and a separate guarded lock-cycle diagnostic; no changes to the three primary roles, wire protocol, main timing values, or main experimental modes. These supplemental design decisions require implementation and actual verification; they are not existing test results.
