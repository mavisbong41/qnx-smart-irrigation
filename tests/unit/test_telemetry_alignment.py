"""Synthetic checker fixtures; actual QNX before/after evidence is separate."""
import csv
import json
from pathlib import Path
import sys
import tempfile
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"scripts"))
from check_telemetry_state import check


class AlignmentTests(unittest.TestCase):
    def run_case(self, states):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);trial=root/"evidence/123-test";trial.mkdir(parents=True)
            with (trial/"events-edge.csv").open("w",newline="") as f:
                w=csv.DictWriter(f,fieldnames=["mono_ns","event","detail"]);w.writeheader()
                w.writerows([dict(mono_ns=1_000_000_000,event="PUMP_OFF",detail="latched=1 reason=STALE"),
                             dict(mono_ns=2_000_000_000,event="RECOVERY",detail=""),
                             dict(mono_ns=3_000_000_000,event="PUMP_OFF",detail="reason=SHUTDOWN latched=0")])
            capture=root/"capture.jsonl"
            capture.write_text("\n".join(json.dumps({"packet":dict(run_id="123-test",packet_seq=i+1,qnx_mono_ns=t,
                pump=None if s is None else dict(state=s,changed_ns=3_000_000_000 if t>=3_000_000_000 else 1_000_000_000),
                event=dict(snapshot_rc=2 if s is None else 0))}) for i,(t,s) in enumerate(states)))
            return check(root/"evidence",capture)

    def test_old_on_persists_after_local_off_is_rejected(self):
        result=self.run_case([(1_000_200_000,1),(1_300_000_000,1)])
        self.assertEqual(result["verdict"],"FAIL")
        self.assertEqual(len(result["runs"][0]["mismatches"]),1)

    def test_reported_latch_then_recovery_pass(self):
        self.assertEqual(self.run_case([(1_000_200_000,2),(1_300_000_000,2),(2_100_000_000,1)])["verdict"],"PASS")

    def test_transport_propagation_is_not_a_fake_safety_deadline(self):
        self.assertEqual(self.run_case([(1_000_200_000,1),(1_030_000_000,2)])["verdict"],"PASS")

    def test_unknown_is_counted_without_claiming_observed_off(self):
        result=self.run_case([(1_300_000_000,None)])
        self.assertEqual(result["runs"][0]["unknown_during_latch"],1)
        self.assertEqual(result["runs"][0]["latches_observed"],0)

    def test_shutdown_cannot_leave_cached_on(self):
        self.assertEqual(self.run_case([(1_100_000_000,2),(3_200_000_000,1)])["verdict"],"FAIL")
        self.assertEqual(self.run_case([(1_100_000_000,2),(3_200_000_000,0)])["verdict"],"PASS")


if __name__ == "__main__":unittest.main()
