#!/usr/bin/env python3
"""Aggregate per-run summary.json files into the trial index and the mode
comparison (P2-09). Every attempted run is listed, including invalid ones.

    python3 scripts/summarize_trials.py [evidence_dir]

Writes evidence/summary/trials.csv, comparison.csv and comparison.md.
"""
import csv
import glob
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from analyze_run import stats  # noqa: E402

MODES = ["baseline", "pi_only", "ipc_only", "resolution", "normal"]


def main(argv):
    root = argv[1] if len(argv) > 1 else "evidence"
    out_dir = os.path.join(root, "summary")
    os.makedirs(out_dir, exist_ok=True)
    rows = []
    for path in sorted(glob.glob(os.path.join(root, "*", "summary.json"))):
        with open(path, encoding="utf-8") as f:
            s = json.load(f)
        fault = s.get("fault") or {}
        wd = (s.get("jobs") or {}).get("watchdog", {})
        rows.append({
            "run_id": s.get("run_id"),
            "mode": s.get("mode"),
            "commit": s.get("commit"),
            "fault_observed": fault.get("fault_observed"),
            "valid": fault.get("valid"),
            "invalid_reason": fault.get("invalid_reason"),
            "shutdown_latency_ns": fault.get("shutdown_latency_ns"),
            "censored": fault.get("censored"),
            "miss": fault.get("miss"),
            "watchdog_job_misses": wd.get("misses"),
            "harness_cutoff": s.get("harness_cutoff"),
            "summary_path": os.path.relpath(path, root),
        })
    with open(os.path.join(out_dir, "trials.csv"), "w", newline="", encoding="utf-8") as f:
        fields = list(rows[0].keys()) if rows else ["run_id"]
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        w.writerows(rows)

    comp = []
    for mode in MODES:
        mr = [r for r in rows if r["mode"] == mode and r["fault_observed"]]
        valid = [r for r in mr if r["valid"]]
        lat = [r["shutdown_latency_ns"] for r in valid if r["shutdown_latency_ns"] is not None]
        st = stats(lat)
        comp.append({
            "mode": mode,
            "attempted": len(mr),
            "valid": len(valid),
            "excluded": len(mr) - len(valid),
            "shutdown_misses": sum(1 for r in valid if r["miss"]),
            "censored": sum(1 for r in valid if r["censored"]),
            "latency_ms_median": None if st["median"] is None else st["median"] / 1e6,
            "latency_ms_p95": None if st["p95"] is None else st["p95"] / 1e6,
            "latency_ms_max": None if st["max"] is None else st["max"] / 1e6,
        })
    with open(os.path.join(out_dir, "comparison.csv"), "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=list(comp[0].keys()))
        w.writeheader()
        w.writerows(comp)
    with open(os.path.join(out_dir, "comparison.md"), "w", encoding="utf-8") as f:
        f.write("# Shutdown latency by mode (derived from evidence/*/summary.json)\n\n")
        f.write("Latency = pump OFF - stale onset. Censored trials (no OFF) count as misses. "
                "Percentiles: nearest-rank. Observed values, not proven bounds.\n\n")
        f.write("| mode | attempted | valid | excluded | misses | censored | median ms | p95 ms | max ms |\n")
        f.write("|---|---:|---:|---:|---:|---:|---:|---:|---:|\n")
        for c in comp:
            fmt = lambda v: "-" if v is None else f"{v:.3f}"  # noqa: E731
            f.write(f"| {c['mode']} | {c['attempted']} | {c['valid']} | {c['excluded']} | "
                    f"{c['shutdown_misses']} | {c['censored']} | {fmt(c['latency_ms_median'])} | "
                    f"{fmt(c['latency_ms_p95'])} | {fmt(c['latency_ms_max'])} |\n")
    print(f"{len(rows)} runs -> {out_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
