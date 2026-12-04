"""Unit tests for scripts/analyze_run.py.

The CSV rows below are a hand-written synthetic TEST FIXTURE that exercises the
metric definitions. They are not QNX results and are written only to a
temporary directory."""
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "scripts"))
import analyze_run  # noqa: E402

MS = 1_000_000
HDR = "run_id,mode,mono_ns,pid,tid,task,event,job_id,sample_seq,detail\n"
JHDR = ("run_id,mode,task,job_id,release_ns,start_ns,finish_ns,cpu_ns,deadline_ns,"
        "blocking_ns,outcome\n")
CONF = "stale_ms=350\nshutdown_deadline_ms=100\n"


def ev(t, task, event, detail=""):
    return f"9-x,MODE,{t},1,2,{task},{event},0,,{detail}\n"


def write_run(d, mode, rows, jobs=""):
    with open(os.path.join(d, "events-edge.csv"), "w") as f:
        f.write(HDR + "".join(rows).replace("MODE", mode))
    with open(os.path.join(d, "jobs-edge.csv"), "w") as f:
        f.write(JHDR + jobs.replace("MODE", mode))
    with open(os.path.join(d, "config.conf"), "w") as f:
        f.write(CONF)


class AnalyzeTests(unittest.TestCase):
    def test_nearest_rank(self):
        v = list(range(1, 21))
        self.assertEqual(analyze_run.nearest_rank(v, 95), 19)
        self.assertEqual(analyze_run.nearest_rank(v, 50), 10)
        self.assertEqual(analyze_run.nearest_rank([7], 95), 7)
        self.assertIsNone(analyze_run.nearest_rank([], 95))

    def test_local_off_within_deadline(self):
        lv = 1000 * MS
        rows = [
            ev(500 * MS, "actuator", "PUMP_ON", "reason=DRY"),
            ev(lv + 360 * MS, "watchdog", "STALE_DETECTED",
               f"last_valid={lv} stale_onset={lv + 350 * MS} action=LOCAL_OFF"),
            ev(lv + 360 * MS + 5000, "watchdog", "PUMP_OFF",
               "reason=STALE edge=ON_TO_OFF path=local"),
            ev(lv + 2000 * MS, "edge_main", "RUN_END"),
        ]
        jobs = f"9-x,MODE,watchdog,1,{lv},{lv + 100},{lv + 3 * MS},{2 * MS},{lv + 20 * MS},0,OK\n"
        with tempfile.TemporaryDirectory() as d:
            write_run(d, "resolution", rows, jobs)
            s = analyze_run.analyze(d)
        f = s["fault"]
        self.assertTrue(f["valid"])
        self.assertTrue(f["pump_on_at_onset"])
        self.assertEqual(f["shutdown_latency_ns"], 10 * MS + 5000)
        self.assertFalse(f["miss"])
        self.assertFalse(f["censored"])
        self.assertEqual(s["jobs"]["watchdog"]["response_ns"]["max"], 3 * MS)
        self.assertEqual(s["mode"], "resolution")

    def test_late_off_is_miss(self):
        lv = 1000 * MS
        rows = [
            ev(500 * MS, "actuator", "PUMP_ON", "reason=DRY"),
            ev(lv + 355 * MS, "watchdog", "STALE_DETECTED", f"last_valid={lv} action=WAIT_BROKER"),
            ev(lv + 355 * MS, "watchdog", "IPC_SEND", "type=SAFETY_STOP_REQUEST timeout_ns=0"),
            ev(lv + 600 * MS, "watchdog", "IPC_RETURN", "type=SAFETY_STOP_REQUEST rc=0 wait_ns=245000000"),
            ev(lv + 600 * MS, "watchdog", "PUMP_OFF", "reason=STALE edge=ON_TO_OFF path=after_broker"),
        ]
        with tempfile.TemporaryDirectory() as d:
            write_run(d, "baseline", rows)
            s = analyze_run.analyze(d)
        self.assertTrue(s["fault"]["miss"])
        self.assertEqual(s["fault"]["shutdown_latency_ns"], 250 * MS)
        self.assertEqual(s["ipc"]["SAFETY_STOP_REQUEST"]["wall_wait_ns"]["max"], 245 * MS)

    def test_no_off_is_censored_miss(self):
        lv = 1000 * MS
        rows = [
            ev(500 * MS, "actuator", "PUMP_ON", "reason=DRY"),
            ev(lv + 355 * MS, "watchdog", "STALE_DETECTED", f"last_valid={lv}"),
            ev(lv + 5000 * MS, "edge_main", "SHUTDOWN_BEGIN"),
        ]
        with tempfile.TemporaryDirectory() as d:
            write_run(d, "baseline", rows)
            s = analyze_run.analyze(d)
        self.assertTrue(s["fault"]["censored"])
        self.assertTrue(s["fault"]["miss"])
        self.assertEqual(s["fault"]["shutdown_latency_ns"], 4650 * MS)

    def test_pump_not_on_is_invalid(self):
        lv = 1000 * MS
        rows = [ev(lv + 355 * MS, "watchdog", "STALE_DETECTED", f"last_valid={lv}")]
        with tempfile.TemporaryDirectory() as d:
            write_run(d, "resolution", rows)
            s = analyze_run.analyze(d)
        self.assertFalse(s["fault"]["valid"])
        self.assertEqual(s["fault"]["invalid_reason"], "pump_not_on_at_onset")

    def test_harness_invalid_propagates(self):
        lv = 1000 * MS
        rows = [
            ev(500 * MS, "actuator", "PUMP_ON", "reason=DRY"),
            ev(lv + 355 * MS, "watchdog", "STALE_DETECTED", f"last_valid={lv}"),
            ev(lv + 356 * MS, "watchdog", "PUMP_OFF", "reason=STALE edge=ON_TO_OFF"),
            ev(lv + 900 * MS, "harness_ctl", "TRIAL_RESULT", "valid=0 reason=gate_timeout_no_lock_held"),
        ]
        with tempfile.TemporaryDirectory() as d:
            write_run(d, "resolution", rows)
            s = analyze_run.analyze(d)
        self.assertFalse(s["fault"]["valid"])
        self.assertEqual(s["fault"]["invalid_reason"], "harness:gate_timeout_no_lock_held")
        json.dumps(s)  # serialisable


if __name__ == "__main__":
    unittest.main()
