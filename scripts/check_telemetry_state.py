"""Crosscheck actual UDP pump snapshots against local edge latch intervals.

Monitoring propagation grace (100 ms) is separate from the pump safety deadline.
Unknown snapshots are counted separately; they are never interpreted as OFF.
"""
import argparse
import csv
import json
from pathlib import Path


def check(trials, capture, grace_ms=100):
    packets = {}
    for line in Path(capture).read_text(encoding="utf-8").splitlines():
        p = json.loads(line)["packet"]
        packets.setdefault(p["run_id"], []).append(p)
    results = []
    for file in sorted(Path(trials).glob("*/events-edge.csv")):
        rid = file.parent.name
        with file.open(newline="", encoding="utf-8") as stream:
            events = sorted(csv.DictReader(stream), key=lambda e: int(e["mono_ns"]))
        start = None
        windows = []
        for event in events:
            if event["event"] == "PUMP_OFF" and "latched=1" in event["detail"]:
                if start is None:
                    start = int(event["mono_ns"])
            elif start is not None and event["event"] in {"RECOVERY", "RUN_END"}:
                windows.append((start, int(event["mono_ns"])))
                start = None
        received = packets.get(rid, [])
        mismatches, unknown, observed, missing = [], 0, 0, 0
        for a, b in windows:
            inside = [p for p in received if a <= p["qnx_mono_ns"] < b]
            known = [p for p in inside if p["event"]["snapshot_rc"] == 0 and p["pump"] is not None]
            unknown += len(inside)-len(known)
            seen = any(p["pump"]["state"] == 2 and p["pump"]["changed_ns"] >= a for p in known)
            observed += int(seen)
            # During permanent broker loss, no successful snapshot can prove OFF.
            # Report that separately; do not manufacture an observed transition.
            if known and not seen:
                missing += 1
            for p in known:
                if p["qnx_mono_ns"] >= a + grace_ms*1_000_000 and p["pump"]["state"] != 2:
                    mismatches.append({"packet_seq": p["packet_seq"], "qnx_mono_ns": p["qnx_mono_ns"],
                                       "observed_state": p["pump"]["state"], "expected_state": 2})
        shutdown = next((int(e["mono_ns"]) for e in events
                         if e["event"] == "PUMP_OFF" and "reason=SHUTDOWN" in e["detail"]), None)
        final = [p for p in received if shutdown is not None and p["qnx_mono_ns"] >= shutdown
                 and p["event"]["snapshot_rc"] == 0 and p["pump"] is not None]
        shutdown_seen = any(p["pump"]["state"] == 0 and p["pump"]["changed_ns"] >= shutdown for p in final)
        missing_shutdown = int(bool(final) and not shutdown_seen)
        for p in final:
            if p["qnx_mono_ns"] >= shutdown + grace_ms*1_000_000 and p["pump"]["state"] != 0:
                mismatches.append({"packet_seq": p["packet_seq"], "qnx_mono_ns": p["qnx_mono_ns"],
                                   "observed_state": p["pump"]["state"], "expected_state": 0})
        results.append({"run_id": rid, "received": len(received), "latch_intervals": len(windows),
                        "latches_observed": observed, "unknown_during_latch": unknown,
                        "missing_observable_latches": missing, "shutdown_observed": shutdown_seen,
                        "missing_observable_shutdown": missing_shutdown, "mismatches": mismatches,
                        "verdict": "FAIL" if mismatches or missing or missing_shutdown or not received else "PASS"})
    return {"scope": "pump monitoring consistency; not proof of safety deadlines or all task timing",
            "monitoring_grace_ms": grace_ms, "runs": results,
            "verdict": "PASS" if results and all(x["verdict"] == "PASS" for x in results) else "FAIL"}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("trials", type=Path)
    p.add_argument("capture", type=Path)
    p.add_argument("--output", type=Path, required=True)
    args = p.parse_args()
    result = check(args.trials, args.capture)
    args.output.write_text(json.dumps(result, indent=2)+"\n", encoding="utf-8")
    print("Telemetry pump-state crosscheck:", result["verdict"],
          "mismatch packets:", sum(len(r["mismatches"]) for r in result["runs"]),
          "missing observable latches:", sum(r["missing_observable_latches"] for r in result["runs"]))
    return result["verdict"] != "PASS"


if __name__ == "__main__":
    raise SystemExit(main())
