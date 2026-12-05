# First native telemetry attempt — retained observations

Actual QNX 8.0 vm1 execution, applications as qnxuser UID 1000. The component
checks passed: 48 received UDP packets, real event queries, four observed gaps
after receiver outage, broker-unavailable data, restart with a new nonce,
dashboard/API and replay. The local SmolLM2 model actually responded, but its
requested structure failed review; raw output is retained under `genai/`.
The separate schema-constrained retry is under `genai-schema-attempt-02/`.

The script then exited 1 due to a cleanup variable shadowing the local-path
helper. Therefore summary.json's component PASS is not a clean runner-completion
claim. Native process exits had already been collected. The name was fixed and
the whole workflow rerun in `p3-telemetry-1796458476239583700`.
The exact first target deployment was later retired; its cleanup console is kept.
No original observation/model response was replaced or fabricated.
