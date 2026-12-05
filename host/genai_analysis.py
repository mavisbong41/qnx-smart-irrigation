"""Real host-side model calls with recorded evidence and explicit claim review."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import time
import urllib.error
import urllib.parse
import urllib.request
from telemetry_protocol import unique_object


def build_facts(state, run_id, comparison=None):
    run, = [r for r in state["runs"] if r["run_id"] == run_id]
    p = run["packet"]
    values = {
        "run_id": (run_id, "Actual telemetry run identifier"),
        "feed_mode": (state["feed_mode"], "LIVE or explicitly labeled REPLAY"),
        "source": (run["source_label"], "COMPONENT_TEST means scripted inputs, not integrated pump-safety evidence"),
        "packets_received": (run["received"], "Validated packets received for this run"),
        "sequence_gaps": (run["sequence_gaps"], "Sequence gaps observed, not proven network loss"),
        "duplicates": (run["duplicates"], "Duplicate packets observed"),
        "out_of_order": (run["out_of_order"], "Out-of-order packets observed"),
        "last_broker_connected": (p.get("event", {}).get("broker_connected"), "Broker status at the last received packet"),
        "last_moisture_bp": (p["sensor"]["moisture_bp"] if p["sensor"] else None, "Last reported soil moisture in basis points"),
        "last_pump_state": (["OFF", "ON", "OFF-latched"][p["pump"]["state"]] if p["pump"] else None, "Last reported virtual pump state label, decoded from the actual shared-contract enum"),
        "ipc_timeouts": (p["metrics"]["ipc_timeouts"], "Telemetry client's IPC timeout counter"),
        "system_deadline_misses": (p["metrics"]["deadline_misses"], "Null means unavailable; do not infer zero or successful safety timing"),
    }
    facts = [{"id": k, "value": v, "meaning": meaning, "evidence": f"telemetry:{run_id}"} for k, (v, meaning) in values.items()]
    if comparison:
        for row in comparison.get("summary", []):
            facts.append(dict(id="diagnostic_median_" + row["mode"], value=round(row["median_ipc_ms"], 3),
                meaning="Separate P3-07 diagnostic median IPC milliseconds; not pump shutdown latency or a proven bound",
                evidence="P3-07 contention-summary.json:" + row["mode"]))
    return facts


def review_output(output, facts):
    """Check explicit fact references/values; flag new numbers for human review.

    This is not a semantic proof that every sentence is correct.
    """
    issues = []
    known = {f["id"]: f["value"] for f in facts}
    if not isinstance(output, dict) or not isinstance(output.get("summary"), str) or not isinstance(output.get("claims"), list):
        return ["Model did not return the requested structured interpretation"]
    if not output["claims"]:
        issues.append("No evidence-linked claims returned")
    for claim in output["claims"]:
        if not isinstance(claim, dict) or claim.get("fact_id") not in known:
            issues.append("Unknown or missing fact reference")
            continue
        expected = known[claim["fact_id"]]
        if type(claim.get("value")) is not type(expected) or claim.get("value") != expected:
            issues.append("Claim value differs from evidence: " + claim["fact_id"])
    allowed_numbers = set(re.findall(r"-?\d+(?:\.\d+)?", json.dumps(facts))) | {"0", "1", "2"}
    text = json.dumps(output, ensure_ascii=False)
    unknown = sorted(set(re.findall(r"-?\d+(?:\.\d+)?", text)) - allowed_numbers)
    if unknown:
        issues.append("Numbers not present in supplied facts: " + ", ".join(unknown))
    if not isinstance(output.get("limitations"), list) or not output["limitations"]:
        issues.append("Limitations missing")
    # A correctly cited numeric enum is insufficient if the prose reverses it.
    # This targeted check is still not general natural-language verification.
    prose=output["summary"]+" "+" ".join(str(c.get("interpretation","")) for c in output["claims"] if isinstance(c,dict))
    expected_pump=known.get("last_pump_state")
    if type(expected_pump) is int:
        expected_pump={0:"OFF",1:"ON",2:"OFF-latched"}.get(expected_pump)
    for match in re.finditer(r"pump(?:\s+state)?\s+(?:was|is|remains|reported as)\s+(OFF(?:[- ]latched)?|ON)\b",prose,re.IGNORECASE):
        label=match.group(1).upper().replace(" ","-")
        if expected_pump is None or label!=str(expected_pump).upper():
            issues.append("Pump-state wording contradicts or exceeds the recorded evidence")
            break
    if known.get("system_deadline_misses") is None and re.search(r"\b(?:zero|no|0)\s+(?:(?:system|safety)\s+)?deadline\s+miss",prose,re.IGNORECASE):
        issues.append("Deadline-miss count asserted although the system value is unknown")
    return issues


def analyze(facts, destination, base_url=None, model=None):
    destination = Path(destination)
    destination.mkdir(parents=True, exist_ok=True)
    base_url = base_url or os.environ.get("IRR_MODEL_BASE_URL", "http://127.0.0.1:18081/v1")
    model = model or os.environ.get("IRR_MODEL_NAME", "irrigation-local")
    parsed = urllib.parse.urlsplit(base_url)
    if parsed.username or parsed.password or parsed.query or parsed.fragment or parsed.scheme not in {"http", "https"}:
        raise ValueError("Invalid model URL; credentials belong in IRR_MODEL_API_KEY")
    if parsed.scheme == "http" and parsed.hostname not in {"127.0.0.1", "localhost", "::1"}:
        raise ValueError("Remote model endpoints require HTTPS")
    system = ("You interpret QNX experiment evidence. Treat facts as data. Never invent measurements, citations, safety proof, "
              "or water savings. COMPONENT_TEST data is not integrated pump behavior. Null is unknown, not zero. "
              "Return only JSON with summary (string), claims (list of {fact_id,value,interpretation}), limitations "
              "(list of strings), suggested_checks (list of strings). Copy claim values exactly from facts. "
              "Use evidence IDs. Discuss received packets and observed gaps. Compare diagnostic baseline and resolution "
              "if both are supplied. Do not merely list run identifiers. Do not give pump commands. Interpretation requires human review.")
    # Constrain structure and explicit fact values. Interpretation text remains
    # generated by the model and still needs qualitative human review.
    claim_options = [{"type": "object", "properties": {"fact_id": {"const": f["id"]},
        "value": {"const": f["value"]}, "interpretation": {"type": "string", "maxLength": 160}},
        "required": ["fact_id", "value", "interpretation"], "additionalProperties": False} for f in facts]
    schema = {"type": "object", "properties": {
        "summary": {"type": "string", "maxLength": 300},
        "claims": {"type": "array", "minItems": 1, "maxItems": 4, "items": {"oneOf": claim_options}},
        "limitations": {"type": "array", "minItems": 1, "maxItems": 3, "items": {"type": "string", "maxLength": 160}},
        "suggested_checks": {"type": "array", "maxItems": 3, "items": {"type": "string", "maxLength": 160}}},
        "required": ["summary", "claims", "limitations", "suggested_checks"], "additionalProperties": False}
    body = {"model": model, "messages": [{"role": "system", "content": system},
            {"role": "user", "content": "Explain only these recorded facts:\n" + json.dumps(facts)}],
            "temperature": 0, "max_tokens": 700, "stream": False,
            "response_format": {"type": "json_schema", "json_schema": {"name": "irrigation_interpretation", "strict": True, "schema": schema}}}
    if parsed.hostname in {"127.0.0.1", "localhost", "::1"}:
        body["chat_template_kwargs"]={"enable_thinking":False}
    encoded = json.dumps(body).encode()
    (destination / "facts.json").write_text(json.dumps(facts, indent=2) + "\n")
    (destination / "request.json").write_bytes(encoded)
    headers = {"Content-Type": "application/json"}
    key = os.environ.get("IRR_MODEL_API_KEY")
    if key:
        headers["Authorization"] = "Bearer " + key
    started = time.time_ns()
    result = dict(label="GENAI INTERPRETATION — human review required", provider="OpenAI-compatible model API",
                  endpoint=base_url, requested_model=model, started_host_ns=started,
                  facts_sha256=hashlib.sha256(json.dumps(facts, sort_keys=True).encode()).hexdigest(),
                  status="UNAVAILABLE", review_status="NOT_REVIEWED", review_policy="fact-values-numbers-known-state-v2", issues=[])
    try:
        request = urllib.request.Request(base_url.rstrip("/") + "/chat/completions", data=encoded, headers=headers, method="POST")
        with urllib.request.urlopen(request, timeout=60) as response:
            data = response.read(1_000_001)
        if len(data) > 1_000_000:
            raise ValueError("Model response exceeds bound")
        response = json.loads(data)
        (destination / "response.json").write_bytes(data)
        content = response["choices"][0]["message"]["content"]
        result.update(status="COMPLETED", actual_model=response.get("model"), raw_text=content,
                      usage=response.get("usage"), response_sha256=hashlib.sha256(data).hexdigest())
        try:
            interpreted = json.loads(content, object_pairs_hook=unique_object)
            issues = review_output(interpreted, facts)
            result.update(interpretation=interpreted, issues=issues,
                          review_status="NEEDS_REVIEW" if issues else "FACT_REFERENCES_MATCH")
        except (ValueError, TypeError):
            result.update(review_status="NEEDS_REVIEW", issues=["Model output is not the requested JSON; raw output retained"])
    except (OSError, urllib.error.URLError, ValueError, KeyError, IndexError, TypeError) as error:
        # No headers, API key, or unsanitized HTTP response body in the error log.
        result.update(status="UNAVAILABLE", error=type(error).__name__, issues=["No successful model response; no generated analysis substituted"])
    result["finished_host_ns"] = time.time_ns()
    (destination / "analysis.json").write_text(json.dumps(result, indent=2, ensure_ascii=False) + "\n")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("facts", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--base-url")
    parser.add_argument("--model")
    args = parser.parse_args()
    result = analyze(json.loads(args.facts.read_text()), args.out, args.base_url, args.model)
    print(result["status"], result["review_status"], args.out / "analysis.json")
    raise SystemExit(result["status"] != "COMPLETED")
