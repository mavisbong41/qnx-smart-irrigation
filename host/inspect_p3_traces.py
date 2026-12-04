"""Decode genuine QNX traces and retain small, unmodified thread-event excerpts."""
import argparse
from collections import Counter
import csv
import hashlib
import json
from pathlib import Path
import re
import subprocess


def inspect(evidence, raw, printer):
    checks = []
    for mode in ("baseline", "pi_only", "ipc_only", "resolution"):
        run, = (evidence / "evidence").glob("*-" + mode)
        with (run / "p3-broker-meta.csv").open(newline="") as f:
            meta, = csv.DictReader(f)
        with (run / "p3-thread-states.csv").open(newline="") as f:
            states = list(csv.DictReader(f))
        client = next(s for s in states if s["who"] == "client")
        stress = next(s for s in states if s["who"] == "stress")
        actors = {(meta["pid"], meta["receiver_tid"]): "server",
                  (meta["pid"], meta["audit_tid"]): "audit",
                  (client["pid"], client["tid"]): "client",
                  (stress["pid"], stress["tid"]): "stress"}
        trace = raw / "traces" / f"trace-{mode}.kev"
        decoded = raw / f"trace-{mode}.txt"
        with decoded.open("wb") as out:
            result = subprocess.run([str(printer), "-f", str(trace)], stdout=out, stderr=subprocess.PIPE, timeout=30)
        counts, selected, cpus = Counter(), [], set()
        pattern = re.compile(r"CPU:(\d+) THREAD\s*:(\w+)\s+pid:(\d+) tid:(\d+) priority:(\d+)")
        for line in decoded.read_text(errors="replace").splitlines():
            match = pattern.search(line)
            if not match:
                continue
            cpu, state, pid, tid, priority = match.groups()
            actor = actors.get((pid, tid))
            if actor is None:
                continue
            # Wake/create events can be emitted by a different CPU. Affinity is
            # checked using the CPU of actual THRUNNING transitions only.
            if state == "THRUNNING":
                cpus.add(int(cpu))
            key = f"{actor}:{state}:priority={priority}"
            counts[key] += 1
            interesting = ((actor == "server" and state == "THMUTEX") or
                           (actor == "client" and state == "THREPLY") or
                           (actor in ("audit", "stress") and state in ("THRUNNING", "THREADY")))
            if interesting and counts[key] <= 2:
                selected.append(line)
        audit_priority = "40" if mode in ("pi_only", "resolution") else "10"
        required = ["server:THMUTEX:priority=40", "client:THREPLY:priority=40",
                    f"audit:THRUNNING:priority={audit_priority}", "stress:THRUNNING:priority=20"]
        valid = not result.returncode and cpus == {0} and all(counts[k] for k in required)
        (evidence / f"trace-{mode}-excerpt.txt").write_text("\n".join(selected) + "\n")
        checks.append(dict(mode=mode, trace_sha256=hashlib.sha256(trace.read_bytes()).hexdigest(),
            traceprinter_exit=result.returncode, stderr=result.stderr.decode(errors="replace"),
            actor_running_cpus=sorted(cpus), event_counts=dict(counts), verdict="PASS" if valid else "FAIL"))
    output = {"scope": "Real trace parsing and state/priority presence; not System Profiler visual review or safety acceptance",
              "checks": checks, "verdict": "PASS" if all(c["verdict"] == "PASS" for c in checks) else "FAIL"}
    (evidence / "trace-verification.json").write_text(json.dumps(output, indent=2) + "\n")
    return output


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("evidence", type=Path)
    parser.add_argument("raw", type=Path)
    parser.add_argument("--traceprinter", type=Path, default=Path.home()/"qnx800/host/win64/x86_64/usr/bin/traceprinter.exe")
    args = parser.parse_args()
    result = inspect(args.evidence, args.raw, args.traceprinter)
    print("Native trace verification:", result["verdict"])
    for check in result["checks"]:
        print(check["mode"], check["verdict"], "running CPUs", check["actor_running_cpus"])
    raise SystemExit(result["verdict"] != "PASS")
