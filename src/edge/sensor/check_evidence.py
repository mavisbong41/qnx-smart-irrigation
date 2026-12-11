"""Cross-check saved QNX P1 timer and dropout evidence."""

import argparse
import csv
import json
from pathlib import Path


def detail_fields(text):
    return dict(part.split("=", 1) for part in text.split() if "=" in part)


def event_rows(results_path, observed, names):
    directory = observed["logs"]
    if Path(directory).name != directory or directory in ("", ".", ".."):
        raise ValueError(f"invalid log directory: {directory!r}")
    path = results_path.parent / directory / "events-edge-sensor.csv"
    with path.open(newline="", encoding="utf-8") as stream:
        return [row for row in csv.DictReader(stream) if row["event"] in names]


def check_periodic(results_path, observed):
    rows = event_rows(results_path, observed, {"SENSOR_RELEASE"})
    releases = sorted((int(row["sample_seq"]), int(row["mono_ns"])) for row in rows)
    if len(releases) != int(observed["samples"]) or len(releases) < 2:
        raise ValueError("T02 release count disagrees with the result CSV")
    period_ns = int(observed["nominal_ms"]) * 1_000_000
    if period_ns <= 0:
        raise ValueError("T02 nominal period must be positive")
    errors = []
    for (prev_seq, prev_ns), (seq, timestamp_ns) in zip(releases, releases[1:]):
        if seq <= prev_seq or timestamp_ns <= prev_ns:
            raise ValueError("T02 releases must have increasing sequences and timestamps")
        errors.append(abs(timestamp_ns - prev_ns - (seq - prev_seq) * period_ns))
    max_error_ns = max(errors)
    if max_error_ns != int(observed["max_interval_error_ns"]):
        raise ValueError("T02 maximum interval error disagrees with the result CSV")
    return {"samples": len(releases), "max_interval_error_ns": max_error_ns}


def check_dropout(results_path, observed):
    rows = event_rows(results_path, observed, {"SENSOR_FAULT", "FAULT_ACK", "SENSOR_RESTORED"})
    faults = sorted((row for row in rows if row["event"] == "SENSOR_FAULT"),
                    key=lambda row: int(row["mono_ns"]))
    restores = sorted((row for row in rows if row["event"] == "SENSOR_RESTORED"),
                      key=lambda row: int(row["mono_ns"]))
    acks = {row["sample_seq"]: row for row in rows if row["event"] == "FAULT_ACK"}
    runs = int(observed["runs"])
    if (runs <= 0 or len(faults) != runs or len(restores) != runs or len(acks) != runs
            or len(rows) != 3 * runs):
        raise ValueError("T05 expected one fault, acknowledgment, and restoration per run")

    cycles = []
    previous_restore_ns = -1
    for fault, restored in zip(faults, restores):
        seq = fault["sample_seq"]
        fault_ns = int(fault["mono_ns"])
        restored_ns = int(restored["mono_ns"])
        if seq not in acks:
            raise ValueError(f"T05 no acknowledgment for fault sample {seq}")
        ack = acks.pop(seq)
        ack_ns = int(ack["mono_ns"])
        ack_detail = detail_fields(ack["detail"])
        last_valid_ns = int(detail_fields(fault["detail"])["last_valid"])
        if not (previous_restore_ns < fault_ns <= ack_ns <= restored_ns
                and int(restored["sample_seq"]) > int(seq)
                and 0 < last_valid_ns < fault_ns):
            raise ValueError(f"T05 inconsistent event order for fault sample {seq}")
        if (ack_detail["rc"] != "0" or ack_detail["trial"] != observed["trial"]
                or int(ack_detail["fault_ns"]) != fault_ns
                or int(ack_detail["last_valid"]) != last_valid_ns):
            raise ValueError(f"T05 inconsistent acknowledgment for fault sample {seq}")
        cycles.append({"fault_seq": int(seq), "fault_to_ack_ns": ack_ns - fault_ns,
                       "fault_to_restore_ns": restored_ns - fault_ns})
        previous_restore_ns = restored_ns

    if (fault_ns, restored_ns, last_valid_ns) != (
            int(observed["fault_ns"]), int(observed["restored_ns"]), int(observed["last_valid_ns"])):
        raise ValueError("T05 final cycle timestamps disagree with the result CSV")
    return cycles


def audit(results_path):
    with results_path.open(newline="", encoding="utf-8") as stream:
        rows = [row for row in csv.DictReader(stream) if row["suite"] == "p1"]
    checks = {}
    for test_id, check in (("T02", check_periodic), ("T05", check_dropout)):
        cases = [row for row in rows if row["id"] == test_id]
        if len(cases) != 1 or cases[0]["verdict"] != "PASS":
            raise ValueError(f"expected exactly one PASS result for {test_id}")
        checks[test_id] = check(results_path, detail_fields(cases[0]["observed"]))
    return checks


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results_csv", type=Path, help="P1 results CSV beside its log directories")
    args = parser.parse_args()
    try:
        report = audit(args.results_csv)
    except (OSError, ValueError, KeyError, csv.Error) as exc:
        parser.exit(1, f"Sensor evidence check failed: {exc}\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
