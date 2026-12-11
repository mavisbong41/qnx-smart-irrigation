import csv
from pathlib import Path
import shutil
import tempfile
import unittest

from src.edge.sensor.check_evidence import audit


RECORDED_RUN = Path(__file__).resolve().parents[2] / "evidence/summary/p1-qnx8-20261205"


class P1EvidenceTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.run_path = Path(temp.name) / "capture"
        shutil.copytree(RECORDED_RUN, self.run_path)
        self.results_csv = self.run_path / "p1-results.csv"
        self.fault_csv = self.run_path / "p1-fault-AkEWiN/events-edge-sensor.csv"

    def change_csv(self, path, change):
        with path.open(newline="", encoding="utf-8") as stream:
            reader = csv.DictReader(stream)
            rows = list(reader)
            columns = reader.fieldnames
        change(rows)
        with path.open("w", newline="", encoding="utf-8") as stream:
            writer = csv.DictWriter(stream, fieldnames=columns)
            writer.writeheader()
            writer.writerows(rows)

    def test_reproduces_recorded_metrics(self):
        self.assertEqual(audit(self.results_csv), {
            "T02": {"samples": 8, "max_interval_error_ns": 4367330},
            "T05": [
                {"fault_seq": 4, "fault_to_ack_ns": 614080, "fault_to_restore_ns": 781593401},
                {"fault_seq": 19, "fault_to_ack_ns": 769395, "fault_to_restore_ns": 799653120},
            ],
        })

    def test_rejects_a_timer_result_that_disagrees_with_the_log(self):
        def change(rows):
            timer = next(row for row in rows if row["id"] == "T02")
            timer["observed"] = timer["observed"].replace("4367330", "4367331")

        self.change_csv(self.results_csv, change)
        with self.assertRaisesRegex(ValueError, "T02 maximum interval error"):
            audit(self.results_csv)

    def test_rejects_missing_fault_acknowledgment(self):
        def change(rows):
            ack = next(row for row in rows if row["event"] == "FAULT_ACK")
            rows.remove(ack)

        self.change_csv(self.fault_csv, change)
        with self.assertRaisesRegex(ValueError, "T05 expected one fault"):
            audit(self.results_csv)

    def test_rejects_acknowledgment_from_wrong_trial(self):
        def change(rows):
            ack = next(row for row in rows if row["event"] == "FAULT_ACK")
            ack["detail"] = ack["detail"].replace("trial=7", "trial=8")

        self.change_csv(self.fault_csv, change)
        with self.assertRaisesRegex(ValueError, "T05 inconsistent acknowledgment"):
            audit(self.results_csv)
