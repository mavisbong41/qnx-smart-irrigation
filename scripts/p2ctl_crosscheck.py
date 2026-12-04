#!/usr/bin/env python3
"""Re-derive the P2 component stale->OFF latencies from raw QNX event logs.

    python3 scripts/p2ctl_crosscheck.py EVIDENCE_DIR

EVIDENCE_DIR is the --evidence-dir of one p2_control_tests run. For every
t07-* case directory this pairs each watchdog STALE_DETECTED (stale_onset) with
the PUMP_OFF reason=STALE logged by the same watchdog job, computes
OFF - stale_onset, checks that an M4 STRESS_START..STRESS_END window covers the
onset, and compares the result with stale-trials.csv written by the test
binary. Nothing is defaulted: a missing pair is reported as a mismatch.
Exit 0 only if every trial matches and is within shutdown_deadline_ms.
"""
import csv
import glob
import os
import sys

NS_PER_MS = 1_000_000
DEADLINE_MS = 100  # shutdown_deadline_ms in config/experiment.conf


def kv(detail):
    out = {}
    for tok in (detail or "").split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


def nearest_rank(sorted_vals, pct):
    k = max(1, -(-pct * len(sorted_vals) // 100))
    return sorted_vals[k - 1]


def analyse_case(case_dir):
    rows = list(csv.DictReader(open(os.path.join(case_dir, "events-p2ctl.csv"), newline="")))
    mode = rows[0]["mode"] if rows else "?"
    stale = {}
    off = {}
    bursts = []
    start = None
    for r in rows:
        t = int(r["mono_ns"])
        d = kv(r["detail"])
        if r["task"] == "watchdog" and r["event"] == "STALE_DETECTED":
            stale[t] = int(d["stale_onset"])
        elif r["task"] == "watchdog" and r["event"] == "PUMP_OFF" and d.get("reason") == "STALE":
            off[t] = d.get("edge")
        elif r["task"] == "stress" and r["event"] == "STRESS_START":
            start = t
        elif r["task"] == "stress" and r["event"] == "STRESS_END" and start is not None:
            bursts.append((start, t))
            start = None
    trials = []
    for t_det, onset in sorted(stale.items()):
        if t_det not in off:
            trials.append((onset, None, False))
            continue
        covered = any(s <= onset <= e for s, e in bursts)
        trials.append((onset, t_det - onset, covered))
    return mode, trials


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    root = sys.argv[1]
    ref = {}
    with open(os.path.join(root, "stale-trials.csv"), newline="") as f:
        for r in csv.DictReader(f):
            if r["onset_to_off_ns"]:
                ref[(r["mode"], int(r["stale_onset_ns"]))] = int(r["onset_to_off_ns"])
    bad = 0
    for case_dir in sorted(glob.glob(os.path.join(root, "t07-*"))):
        mode, trials = analyse_case(case_dir)
        lat = []
        for onset, l, covered in trials:
            if l is None:
                print(f"{mode}: onset={onset} no PUMP_OFF reason=STALE in the same watchdog job")
                bad += 1
                continue
            lat.append(l)
            if ref.get((mode, onset)) != l:
                print(f"{mode}: onset={onset} log={l} trials.csv={ref.get((mode, onset))} MISMATCH")
                bad += 1
            if not covered:
                print(f"{mode}: onset={onset} not inside an M4 burn window")
                bad += 1
            if l > DEADLINE_MS * NS_PER_MS:
                bad += 1
        lat.sort()
        if lat:
            print(f"{mode}: n={len(lat)} onset_to_OFF_us min={lat[0] // 1000} "
                  f"median={nearest_rank(lat, 50) // 1000} p95={nearest_rank(lat, 95) // 1000} "
                  f"max={lat[-1] // 1000} all_under_onset_burn="
                  f"{all(c for _, l, c in trials if l is not None)}")
    print("crosscheck:", "PASS" if bad == 0 else f"FAIL ({bad})")
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
