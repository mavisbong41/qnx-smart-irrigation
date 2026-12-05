#!/usr/bin/env python3
"""Derive summary.json for one run from its raw QNX logs (P2-09, P2-10).

    python3 scripts/analyze_run.py evidence/<run-id> [--stdout]

Inputs (all produced on the target): events-*.csv, jobs-*.csv, config.conf,
manifest-target.json, manifest-host.json, cutoff.txt. Every number in the
output is computed from those files; nothing is defaulted to a "good" value.
Missing inputs produce null fields and explicit notes.

Definitions (docs/spec/04_INTEGRATION_AND_TESTING.md):
  stale_onset       = last_valid + stale_ms
  shutdown_latency  = first ON->OFF (reason STALE or IPC_FAIL) - stale_onset
  miss              = no such OFF, or OFF later than stale_onset + shutdown_deadline_ms
  censored          = no OFF observed: latency reported as run_end - onset, miss = true
  job R             = finish - release; C = thread CPU delta; release latency = start - release
  percentiles       = nearest-rank
"""
import csv
import glob
import hashlib
import json
import math
import os
import sys

NS_PER_MS = 1_000_000


def nearest_rank(values, pct):
    if not values:
        return None
    s = sorted(values)
    rank = max(1, math.ceil(pct / 100.0 * len(s)))
    return s[rank - 1]


def stats(values):
    if not values:
        return {"count": 0, "min": None, "median": None, "p95": None, "max": None}
    return {
        "count": len(values),
        "min": min(values),
        "median": nearest_rank(values, 50),
        "p95": nearest_rank(values, 95),
        "max": max(values),
    }


def parse_detail(detail):
    out = {}
    for tok in (detail or "").split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


def to_int(v):
    try:
        return int(v)
    except (TypeError, ValueError):
        return None


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def load_config(run_dir):
    cfg = {}
    path = os.path.join(run_dir, "config.conf")
    if not os.path.exists(path):
        return cfg
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            k, v = line.split("=", 1)
            cfg[k.strip()] = v.strip()
    return cfg


def load_json(path):
    if not os.path.exists(path):
        return None
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def load_events(run_dir):
    events = []
    files = sorted(glob.glob(os.path.join(run_dir, "events-*.csv")))
    for path in files:
        proc = os.path.basename(path)[len("events-"):-len(".csv")]
        with open(path, newline="", encoding="utf-8") as f:
            for row in csv.DictReader(f):
                row["proc"] = proc
                row["mono_ns"] = int(row["mono_ns"])
                row["d"] = parse_detail(row.get("detail", ""))
                events.append(row)
    events.sort(key=lambda r: r["mono_ns"])
    return events, files


def load_jobs(run_dir):
    jobs = []
    files = sorted(glob.glob(os.path.join(run_dir, "jobs-*.csv")))
    for path in files:
        with open(path, newline="", encoding="utf-8") as f:
            for row in csv.DictReader(f):
                for k in ("job_id", "release_ns", "start_ns", "finish_ns", "cpu_ns",
                          "deadline_ns", "blocking_ns"):
                    row[k] = int(row[k])
                jobs.append(row)
    return jobs, files


def first(events, pred):
    for e in events:
        if pred(e):
            return e
    return None


def fault_metrics(events, cfg, notes):
    stale_ms = to_int(cfg.get("stale_ms"))
    deadline_ms = to_int(cfg.get("shutdown_deadline_ms"))
    if stale_ms is None or deadline_ms is None:
        notes.append("config.conf missing stale_ms/shutdown_deadline_ms")
        return None
    det = first(events, lambda e: e["event"] == "STALE_DETECTED")
    if det is None:
        return {"fault_observed": False}
    last_valid = to_int(det["d"].get("last_valid"))
    if last_valid is None:
        notes.append("STALE_DETECTED without last_valid detail")
        return {"fault_observed": True, "valid": False, "invalid_reason": "no_last_valid"}
    onset = last_valid + stale_ms * NS_PER_MS
    abs_deadline = onset + deadline_ms * NS_PER_MS

    # pump state at onset from the ordered PUMP_ON / PUMP_OFF(ON_TO_OFF) edges
    state_on = False
    for e in events:
        if e["mono_ns"] > onset:
            break
        if e["event"] == "PUMP_ON":
            state_on = True
        elif e["event"] == "PUMP_OFF" and e["d"].get("edge") == "ON_TO_OFF":
            state_on = False

    off = first(events, lambda e: e["event"] == "PUMP_OFF"
                and e["d"].get("edge") == "ON_TO_OFF"
                and e["d"].get("reason") in ("STALE", "IPC_FAIL")
                and e["mono_ns"] >= last_valid)
    injection = first(events, lambda e: e["event"] == "SENSOR_FAULT")
    run_end = events[-1]["mono_ns"] if events else None

    m = {
        "fault_observed": True,
        "last_valid_ns": last_valid,
        "stale_onset_ns": onset,
        "deadline_ns": abs_deadline,
        "detected_ns": det["mono_ns"],
        "detect_after_onset_ns": det["mono_ns"] - onset,
        "detect_action": det["d"].get("action"),
        "pump_on_at_onset": state_on,
        "injection_ns": injection["mono_ns"] if injection else None,
    }
    if off is not None:
        m.update({
            "pump_off_ns": off["mono_ns"],
            "off_path": off["d"].get("path"),
            "off_reason": off["d"].get("reason"),
            "shutdown_latency_ns": off["mono_ns"] - onset,
            "detection_to_off_ns": off["mono_ns"] - det["mono_ns"],
            "injection_to_off_ns": (off["mono_ns"] - injection["mono_ns"]) if injection else None,
            "censored": False,
            "miss": off["mono_ns"] > abs_deadline,
        })
    else:
        m.update({
            "pump_off_ns": None,
            "shutdown_latency_ns": (run_end - onset) if run_end else None,
            "detection_to_off_ns": None,
            "injection_to_off_ns": None,
            "censored": True,
            "miss": True,
        })
    valid, reason = True, None
    if not state_on:
        valid, reason = False, "pump_not_on_at_onset"
    trial = first(events, lambda e: e["event"] == "TRIAL_RESULT")
    if trial is not None:
        m["harness_trial_valid"] = trial["d"].get("valid") == "1"
        m["harness_reason"] = trial["d"].get("reason")
        if valid and trial["d"].get("valid") != "1":
            valid, reason = False, "harness:" + str(trial["d"].get("reason"))
    m["valid"] = valid
    m["invalid_reason"] = reason
    return m


def job_metrics(jobs):
    out = {}
    tasks = sorted({j["task"] for j in jobs})
    for t in tasks:
        js = [j for j in jobs if j["task"] == t]
        done = [j for j in js if j["finish_ns"] and j["release_ns"]]
        out[t] = {
            "jobs": len(js),
            "misses": sum(1 for j in js if j["outcome"] == "MISS"),
            "aborted": sum(1 for j in js if j["outcome"] == "ABORTED"),
            "response_ns": stats([j["finish_ns"] - j["release_ns"] for j in done]),
            "cpu_ns": stats([j["cpu_ns"] for j in done if j["cpu_ns"] > 0]),
            "release_latency_ns": stats([j["start_ns"] - j["release_ns"] for j in done
                                         if j["start_ns"] >= j["release_ns"]]),
            "blocking_ns": stats([j["blocking_ns"] for j in done if j["blocking_ns"] > 0]),
        }
    return out


def ipc_metrics(events):
    per_type = {}
    for e in events:
        if e["event"] not in ("IPC_RETURN", "IPC_TIMEOUT"):
            continue
        t = e["d"].get("type", "unknown")
        rec = per_type.setdefault(t, {"waits": [], "timeouts": 0, "errors": 0, "ok": 0})
        w = to_int(e["d"].get("wait_ns"))
        if w is not None:
            rec["waits"].append(w)
        rc = to_int(e["d"].get("rc"))
        if e["event"] == "IPC_TIMEOUT":
            rec["timeouts"] += 1
        elif rc == 0:
            rec["ok"] += 1
        else:
            rec["errors"] += 1
    return {t: {"wall_wait_ns": stats(r["waits"]), "ok": r["ok"], "timeouts": r["timeouts"],
                "errors": r["errors"]} for t, r in per_type.items()}


def mutex_metrics(events):
    """LOCK_WAIT (attempt) -> LOCK_ACQUIRE per (proc, tid, job_id); emitted by P3/broker."""
    pending, waits = {}, []
    for e in events:
        key = (e["proc"], e["tid"], e["job_id"])
        if e["event"] == "LOCK_WAIT":
            pending[key] = e["mono_ns"]
        elif e["event"] == "LOCK_ACQUIRE" and key in pending:
            waits.append(e["mono_ns"] - pending.pop(key))
    if not waits and not pending:
        return None
    return {"wait_ns": stats(waits), "unmatched_waits": len(pending)}


def count(events, name):
    return sum(1 for e in events if e["event"] == name)


def integrity_metrics(events):
    skipped = 0
    for e in events:
        if e["event"] == "DEADLINE_MISS":
            skipped += to_int(e["d"].get("skipped_jobs")) or 0
    drops = sum(to_int(e["d"].get("dropped")) or 0 for e in events if e["event"] == "LOG_DROP")
    crit = sum(to_int(e["d"].get("critical_dropped")) or 0 for e in events if e["event"] == "LOG_DROP")
    return {
        "security_rejects": count(events, "SECURITY_REJECT"),
        "samples_invalid": count(events, "SAMPLE_INVALID"),
        "deadline_miss_events": count(events, "DEADLINE_MISS"),
        "watchdog_skipped_jobs": skipped,
        "log_dropped": drops,
        "log_critical_dropped": crit,
        "prio_mismatch_events": count(events, "PRIO_MISMATCH"),
        "join_timeouts": count(events, "JOIN_TIMEOUT"),
    }


def analyze(run_dir):
    notes = []
    cfg = load_config(run_dir)
    events, ev_files = load_events(run_dir)
    jobs, job_files = load_jobs(run_dir)
    mt = load_json(os.path.join(run_dir, "manifest-target.json"))
    mh = load_json(os.path.join(run_dir, "manifest-host.json"))
    if not events:
        notes.append("no events-*.csv found")
    modes = sorted({e["mode"] for e in events})
    run_ids = sorted({e["run_id"] for e in events})
    if len(run_ids) > 1:
        notes.append("multiple run_ids in logs: " + ",".join(run_ids))
    cutoff = os.path.exists(os.path.join(run_dir, "cutoff.txt"))
    inputs = {os.path.basename(p): sha256(p) for p in ev_files + job_files}
    for extra in ("config.conf", "trace.kev", "manifest-target.json"):
        p = os.path.join(run_dir, extra)
        if os.path.exists(p):
            inputs[extra] = sha256(p)
    if "trace.kev" not in inputs:
        notes.append("trace.kev absent for this run")
    return {
        "schema_version": 1,
        "run_id": run_ids[0] if len(run_ids) == 1 else (mt or {}).get("run_id"),
        "mode": modes[0] if len(modes) == 1 else modes,
        "commit": (mh or {}).get("commit"),
        "harness_cutoff": cutoff,
        "exit_codes": (mt or {}).get("exit_codes"),
        "fault": fault_metrics(events, cfg, notes),
        "jobs": job_metrics(jobs),
        "ipc": ipc_metrics(events),
        "mutex": mutex_metrics(events),
        "integrity": integrity_metrics(events),
        "inputs_sha256": inputs,
        "notes": notes,
        "derived_by": "scripts/analyze_run.py from raw QNX logs",
    }


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    run_dir = argv[1]
    summary = analyze(run_dir)
    text = json.dumps(summary, indent=2, sort_keys=True)
    if "--stdout" in argv:
        print(text)
    else:
        with open(os.path.join(run_dir, "summary.json"), "w", encoding="utf-8") as f:
            f.write(text + "\n")
        print("wrote", os.path.join(run_dir, "summary.json"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
