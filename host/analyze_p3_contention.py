"""Validate and summarize actual native P3-07 CSVs; never generate observations."""
import argparse
import csv
import json
from pathlib import Path
import statistics


def read_csv(path):
    with path.open(newline="") as stream:
        return list(csv.DictReader(stream))


def analyze(evidence):
    summaries, errors = [], []
    for mode in ("baseline", "pi_only", "ipc_only", "resolution"):
        matches = list((evidence / "evidence").glob("*-" + mode))
        if len(matches) != 1:
            errors.append(f"{mode}: expected exactly one native run directory")
            continue
        run = matches[0]
        rows = read_csv(run / "p3-contention.csv")
        audits = read_csv(run / "p3-audit.csv")
        states = read_csv(run / "p3-thread-states.csv")
        protocol = int(mode in ("pi_only", "resolution"))
        budget = dict(line.split("=", 1) for line in (evidence / "contention.conf").read_text().splitlines()
                      if line and not line.startswith("#"))
        durations, cancel_ns = [], None
        if len(rows) != 4 or len(audits) != 4:
            errors.append(f"{mode}: incomplete 3 contention + 1 cancellation trials")
        for row in rows:
            trial = int(row["trial"])
            prefix = f"{mode} trial {trial}"
            reasons = []
            a = [a for a in audits if int(a["trial"]) == trial]
            ss = [s for s in states if int(s["trial"]) == trial]
            if row["result"] != "PASS":
                reasons.append("native harness failed")
            if len(a) != 1:
                reasons.append("missing/duplicate audit record")
            else:
                a = a[0]
                if int(a["rc"]) or int(a["protocol"]) != protocol or int(row["protocol"]) != protocol:
                    reasons.append("audit/protocol error")
                if int(a["generation"]) != trial:
                    reasons.append("audit transaction generation mismatch")
                for observed, configured, name in ((int(a["cpu_ns"]), int(budget["lock_cpu_us"])*1000, "audit"),
                        (int(row["stress_cpu_ns"]), int(budget["stress_cpu_us"])*1000, "stress")):
                    if not configured <= observed <= configured + 5_000_000:
                        reasons.append(f"{name} CPU budget not executed within declared 5 ms tolerance")
                if int(row["stress_rc"]):
                    reasons.append("stress worker failed")
                if row["scenario"] == "contention":
                    durations.append(int(row["ipc_ns"]))
                    if int(row["rpc_rc"]) or int(row["reply_len"]) != 72:
                        reasons.append("authenticated snapshot failed")
                    if int(a["max_priority"]) != (40 if protocol else 10):
                        reasons.append("effective audit priority mismatch")
                    if protocol:
                        if int(a["released_ns"]) > int(row["stress_start_ns"]):
                            reasons.append("PI audit did not finish before medium CPU work")
                    elif int(a["work_start_ns"]) < int(row["stress_end_ns"]):
                        reasons.append("NONE did not reproduce medium-before-low execution")
                elif row["scenario"] == "cancel" and trial == 4:
                    cancel_ns = int(row["ipc_ns"])
                    if int(row["rpc_rc"]) != 260 or int(row["reply_len"]) or not 15_000_000 <= cancel_ns <= 100_000_000:
                        reasons.append("real broker cancellation missing/outside declared bound")
                else:
                    reasons.append("unexpected scenario")
            gated = {s["who"]: s for s in ss if s["phase"] == "gated"}
            for who, state, priority in (("server", 13, 40), ("client", 6, 40), ("audit", 17, 40 if protocol else 10)):
                s = gated.get(who)
                if s is None or int(s["state"]) != state or int(s["effective_priority"]) != priority or int(s["last_cpu"]) != 0:
                    reasons.append(f"{who} gated state/priority/CPU mismatch")
            load = {s["who"]: s for s in ss if s["phase"] == "load"}
            for who in ("audit", "stress"):
                s = load.get(who)
                if s is None or int(s["last_cpu"]) != 0 or int(s["state"]) != 2:
                    reasons.append(f"{who} not READY on CPU 0 during coordinator sample")
            if mode in ("ipc_only", "resolution") and (int(row["safety_rc"]) or not 0 < int(row["safety_ack_ns"]) <= 100_000_000):
                reasons.append("fixed-mode safety ACK blocked on audit gate")
            errors.extend(prefix + ": " + reason for reason in reasons)
        if len(durations) != 3 or cancel_ns is None:
            errors.append(f"{mode}: missing diagnostic measurements")
        if durations:
            summaries.append(dict(mode=mode, protocol="INHERIT" if protocol else "NONE", trials=len(durations),
                min_ipc_ms=min(durations)/1e6, median_ipc_ms=statistics.median(durations)/1e6,
                max_ipc_ms=max(durations)/1e6, cancellation_ms=cancel_ns/1e6 if cancel_ns else None,
                verdict="FAIL" if any(e.startswith(mode + ":") or e.startswith(mode + " trial") for e in errors) else "PASS"))
    result = {"scope": "P3-07 standalone native broker diagnostic, not pump safety acceptance",
              "diagnostic_uid": 0, "cpu_affinity": "CPU 0; explicit thread readback required by harness",
              "summary": summaries, "errors": errors, "verdict": "FAIL" if errors else "PASS"}
    (evidence / "contention-summary.json").write_text(json.dumps(result, indent=2) + "\n")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("evidence", type=Path)
    result = analyze(parser.parse_args().evidence)
    print(json.dumps(result, indent=2))
    raise SystemExit(bool(result["errors"]))
