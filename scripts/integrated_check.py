#!/usr/bin/env python3
"""Verdicts for the integrated P1+P2+P3 run, from raw QNX event logs only.

    python3 scripts/integrated_check.py EVIDENCE_DIR [--csv OUT.csv]

EVIDENCE_DIR holds one directory per trial written by
tests/integration/run_integrated.sh (case.txt, events-edge.csv,
events-edge-sensor.csv, events-m4load.csv, ...). All timestamps are the
target's CLOCK_MONOTONIC in ns, shared by the three processes.

Per trial:
  * edge RUN_END exit_code=0, no log drops, control thread health 0;
  * I-normal: PUMP_ON reason=DRY, later PUMP_OFF reason=WET, no stale;
  * fault cases (P1 sensor dropout):
      - one final valid time agrees across processes: P1 sensor FAULT_ACK,
        the m4_load value read from the P3 broker, and P2 watchdog STALE_DETECTED;
      - the pump is ON at the stale onset (onset = last_valid + stale_ms);
      - an M4 STRESS_START..STRESS_END window covers the onset;
      - m4_load TRIAL_RESULT valid=1, and an injected broker fault was proven
        (pidin state) before the burn;
      - latency = first watchdog PUMP_OFF (STALE/IPC_FAIL) - onset, with no
        PUMP_ON in between. Must be <= shutdown_deadline_ms, except baseline/
        pi_only with a stalled broker, where it must exceed it and the OFF
        must come after BROKER_RESUMED (the reproduced CP2 miss).
Nothing is defaulted: a missing event fails the trial with its reason.
"""
import csv
import glob
import os
import sys

NS_MS = 1_000_000
STALE_MS = 350      # config/experiment.conf
DEADLINE_MS = 100   # shutdown_deadline_ms


def kv(s):
    return dict(t.split("=", 1) for t in (s or "").split() if "=" in t)


def events(path):
    if not os.path.exists(path):
        return []
    out = []
    with open(path, newline="") as f:
        for r in csv.DictReader(f):
            out.append((int(r["mono_ns"]), r["task"], r["event"], kv(r["detail"])))
    return out


def first(ev, task, name, pred=lambda d: True):
    return next(((t, d) for t, k, n, d in ev if k == task and n == name and pred(d)), (None, None))


def check(d):
    case = kv(open(os.path.join(d, "case.txt")).read())
    cid, mode, inj = case["case"], case["mode"], case["inject"]
    edge = sorted(events(os.path.join(d, "events-edge.csv")))
    sens = events(os.path.join(d, "events-edge-sensor.csv"))
    load = events(os.path.join(d, "events-m4load.csv"))
    res = {"case": cid, "trial": case["trial"], "run": os.path.basename(d), "latency_us": "",
           "detect_us": "", "wd_miss": "", "verdict": "FAIL", "why": ""}
    bad = []

    _, end = first(edge, "edge_main", "RUN_END")
    _, stats = first(edge, "edge_main", "CONTROL_STATS")
    _, shut = first(edge, "edge_main", "SHUTDOWN_BEGIN")
    if not end or end.get("exit_code") != "0":
        bad.append("edge exit %s" % (end or {}).get("exit_code"))
    if end and (end.get("log_dropped") != "0" or end.get("log_critical_dropped") != "0"):
        bad.append("log drops")
    if not shut or shut.get("health") != "0":
        bad.append("health")
    if stats:
        res["wd_miss"] = stats.get("wd_miss")

    if cid == "I-normal":
        t_on, _ = first(edge, "actuator", "PUMP_ON", lambda x: x.get("reason") == "DRY")
        t_off, _ = first(edge, "actuator", "PUMP_OFF", lambda x: x.get("reason") == "WET")
        if t_on is None or t_off is None or t_off < t_on:
            bad.append("no DRY ON then WET OFF")
        if first(edge, "watchdog", "STALE_DETECTED")[0] is not None:
            bad.append("unexpected stale")
    else:
        t_st, st = first(edge, "watchdog", "STALE_DETECTED")
        _, ack = first(sens, "sensor_ack", "FAULT_ACK")
        _, ok = first(load, "m4load", "ONSET_KNOWN")
        _, tr = first(load, "m4load", "TRIAL_RESULT")
        if st is None or ack is None or ok is None:
            bad.append("missing STALE_DETECTED/FAULT_ACK/ONSET_KNOWN")
        else:
            lv = {st["last_valid"], ack["last_valid"], ok["last_valid"]}
            if len(lv) != 1:
                bad.append("last_valid differs %s" % sorted(lv))
            onset = int(st["stale_onset"])
            if onset != int(st["last_valid"]) + STALE_MS * NS_MS or str(onset) != ok["stale_onset"]:
                bad.append("onset mismatch")
            res["detect_us"] = (t_st - onset) // 1000
            pumps = [(t, n, x) for t, k, n, x in edge if n in ("PUMP_ON", "PUMP_OFF")]
            before = [p for p in pumps if p[0] < onset]
            if not before or before[-1][1] != "PUMP_ON":
                bad.append("pump not ON at onset")
            t_off = next((t for t, n, x in pumps if t >= onset and n == "PUMP_OFF"
                          and x.get("reason") in ("STALE", "IPC_FAIL")), None)
            if t_off is None:
                bad.append("no OFF after onset")
            else:
                if any(n == "PUMP_ON" and onset <= t < t_off for t, n, x in pumps):
                    bad.append("ON between onset and OFF")
                lat = t_off - onset
                res["latency_us"] = lat // 1000
                s0 = next((t for t, k, n, x in load if n == "STRESS_START"), None)
                s1 = next((t for t, k, n, x in load if n == "STRESS_END"), None)
                if s0 is None or s1 is None or not s0 <= onset <= s1:
                    bad.append("burn does not cover onset")
                expect_miss = mode in ("baseline", "pi_only") and inj == "stop"
                if expect_miss:
                    t_res, _ = first(load, "m4load", "BROKER_RESUMED")
                    if lat <= DEADLINE_MS * NS_MS or t_res is None or t_off < t_res:
                        bad.append("expected miss not reproduced")
                elif lat > DEADLINE_MS * NS_MS:
                    bad.append("deadline exceeded")
        if not tr or tr.get("valid") != "1":
            bad.append("m4load invalid: %s" % (tr or {}).get("reason"))
        if inj in ("stop", "kill"):
            _, bf = first(load, "m4load", "BROKER_FAULT")
            if not bf or bf.get("rc") != "0" or bf.get("state") != ("1" if inj == "stop" else "2"):
                bad.append("broker fault not proven")
    res["why"] = "; ".join(bad)
    res["verdict"] = "PASS" if not bad else "FAIL"
    return res


def rank(v, p):
    return v[max(1, -(-p * len(v) // 100)) - 1]


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    dirs = sorted(x for x in glob.glob(os.path.join(sys.argv[1], "*")) if os.path.exists(os.path.join(x, "case.txt")))
    rows = [check(x) for x in dirs]
    if "--csv" in sys.argv:
        with open(sys.argv[sys.argv.index("--csv") + 1], "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
            w.writeheader()
            w.writerows(rows)
    for r in rows:
        if r["verdict"] != "PASS":
            print("FAIL %s t%s %s: %s" % (r["case"], r["trial"], r["run"], r["why"]))
    cases = []
    for r in rows:
        if r["case"] not in cases:
            cases.append(r["case"])
    print("%-20s %6s %6s  %s" % ("case", "trials", "pass", "onset->OFF us min/median/p95/max   wd_miss total"))
    for c in cases:
        rs = [r for r in rows if r["case"] == c]
        lat = sorted(int(r["latency_us"]) for r in rs if r["latency_us"] != "")
        s = "%d / %d / %d / %d" % (lat[0], rank(lat, 50), rank(lat, 95), lat[-1]) if lat else "-"
        wm = sum(int(r["wd_miss"] or 0) for r in rs)
        print("%-20s %6d %6d  %-38s %d" % (c, len(rs), sum(r["verdict"] == "PASS" for r in rs), s, wm))
    allok = rows and all(r["verdict"] == "PASS" for r in rows)
    print("integrated_check:", "PASS" if allok else "FAIL")
    return 0 if allok else 1


if __name__ == "__main__":
    sys.exit(main())
