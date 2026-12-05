"""Host unit/integration fixtures only; never substituted for native QNX proof."""
import copy
import json
from pathlib import Path
import sys
import tempfile
import time
import unittest
import urllib.error
import urllib.request

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"host"))
from telemetry_protocol import decode_packet
from telemetry_store import TelemetryStore
from telemetry_dashboard import Dashboard
from genai_analysis import review_output, build_facts, analyze


def fixture(seq=1):
    return dict(schema_version=1, run_id="123-host-unit", mode="resolution", packet_seq=seq,
        qnx_mono_ns=1_000_000_000+seq*100_000_000,
        sensor=dict(seq=seq, moisture_bp=1900, temp_centi=-150, humidity_bp=4500,
                    last_valid_moisture_ns=1_000_000_000, quality_flags=1),
        pump=dict(state=2, reason=3, changed_ns=1_000_000_000),
        metrics=dict(deadline_misses=None, ipc_timeouts=0),
        event=dict(source="COMPONENT_TEST", kind="POLL", snapshot_rc=0, broker_connected=True, stale_ms=350, sensor_stale=False))


def encoded(p):
    return json.dumps(p).encode()


class ProtocolTests(unittest.TestCase):
    def test_roundtrip_null_and_negative_temperature(self):
        p=decode_packet(encoded(fixture()))
        self.assertIsNone(p["metrics"]["deadline_misses"])
        self.assertEqual(p["sensor"]["temp_centi"], -150)
        p["sensor"]=p["pump"]=None
        p["event"].update(snapshot_rc=260, broker_connected=False)
        self.assertIsNone(decode_packet(encoded(p))["pump"])

    def test_rejects_malformed_schema_values_and_clock(self):
        changes=[("schema_version",True),("mode","fake"),("run_id","../escape"),("packet_seq",0),
                 ("sensor",{"moisture_bp":1900}),("metrics",{"deadline_misses":0})]
        for key,value in changes:
            p=fixture();p[key]=value
            with self.subTest(key=key),self.assertRaises(ValueError):decode_packet(encoded(p))
        for field,value in [("moisture_bp",10001),("last_valid_moisture_ns",2_000_000_000),("quality_flags",64)]:
            p=fixture();p["sensor"][field]=value
            with self.subTest(field=field),self.assertRaises(ValueError):decode_packet(encoded(p))
        p=fixture();p["event"].update(snapshot_rc=260,broker_connected=False)
        with self.assertRaises(ValueError):decode_packet(encoded(p))

    def test_rejects_duplicate_nonfinite_oversize_wrong_run(self):
        for data in [b'{"schema_version":1,"schema_version":1}',b'{"schema_version":NaN}',b'x'*1401,b'\xff']:
            with self.subTest(data=data[:20]),self.assertRaises((ValueError,UnicodeError)):decode_packet(data)
        with self.assertRaises(ValueError):decode_packet(encoded(fixture()),"124-other")

    def test_preserves_64_bit_sequences(self):
        p=fixture();p["packet_seq"]=2**63+1
        self.assertEqual(decode_packet(encoded(p))["packet_seq"],2**63+1)


class StoreTests(unittest.TestCase):
    def test_gaps_order_duplicates_cannot_roll_back_latest(self):
        s=TelemetryStore()
        for seq in [1,3,2,3]:self.assertTrue(s.ingest(encoded(fixture(seq))))
        r=s.state()["runs"][0]
        self.assertEqual((r["sequence_gaps"],r["out_of_order"],r["duplicates"]),(1,1,1))
        self.assertEqual(r["packet"]["packet_seq"],3)

    def test_host_disconnect_and_qnx_staleness_are_separate(self):
        s=TelemetryStore(disconnect_after=2)
        s.ingest(encoded(fixture()),received_host_mono_ns=10_000_000_000)
        fresh=s.state(11_000_000_000)["runs"][0]
        self.assertEqual(fresh["connection"],"LIVE");self.assertFalse(fresh["sensor_stale"])
        self.assertEqual(fresh["sensor_age_ms"],100)
        self.assertEqual(s.state(13_000_000_000)["runs"][0]["connection"],"DISCONNECTED")
        s.ingest(encoded(fixture(5)),received_host_mono_ns=14_000_000_000)
        self.assertTrue(s.state(14_000_000_000)["runs"][0]["sensor_stale"])

    def test_clock_regression_and_run_filter_rejected(self):
        s=TelemetryStore(expected_run="123-host-unit")
        s.ingest(encoded(fixture(3)))
        p=fixture(4);p["qnx_mono_ns"]=1_100_000_000
        self.assertFalse(s.ingest(encoded(p)))
        p=fixture();p["run_id"]="124-wrong"
        self.assertFalse(s.ingest(encoded(p)));self.assertEqual(s.invalid,2)

    def test_state_is_bounded_and_explicit_replay(self):
        s=TelemetryStore()
        for seq in range(1,601):s.ingest(encoded(fixture(seq)))
        self.assertEqual(len(s.state()["runs"][0]["recent"]),120)
        self.assertEqual(len(s.runs["123-host-unit"]["seen"]),512)
        with tempfile.TemporaryDirectory() as td:
            path=Path(td)/"capture.jsonl"
            live=TelemetryStore(path);live.ingest(encoded(fixture()));live.close()
            replay=TelemetryStore(feed_mode="REPLAY");replay.replay(path)
            self.assertEqual(replay.state()["runs"][0]["connection"],"REPLAY")
            self.assertEqual(replay.state()["runs"][0]["packet"],fixture())
            with self.assertRaises(ValueError):s.replay(path)


class ModelReviewTests(unittest.TestCase):
    def test_unsupported_claims_flagged(self):
        facts=[{"id":"packets_received","value":12,"meaning":"count"}]
        good=dict(summary="Recorded packets",claims=[dict(fact_id="packets_received",value=12)],limitations=["Component test"])
        self.assertEqual(review_output(good,facts),[])
        bad=copy.deepcopy(good);bad["claims"][0]["value"]=99
        self.assertTrue(review_output(bad,facts))
        bad=copy.deepcopy(good);bad["claims"][0]["fact_id"]="invented"
        self.assertTrue(review_output(bad,facts))
        self.assertTrue(review_output({"summary":"fake"},facts))

    def test_unknown_deadline_count_stays_unknown_in_prompt(self):
        s=TelemetryStore();s.ingest(encoded(fixture()))
        facts=build_facts(s.state(),"123-host-unit")
        self.assertIsNone(next(f["value"] for f in facts if f["id"]=="system_deadline_misses"))
        self.assertEqual(next(f["value"] for f in facts if f["id"]=="last_pump_state"),"OFF-latched")

    def test_pump_wording_and_unknown_deadline_assertions_flagged(self):
        facts=[{"id":"last_pump_state","value":"ON"},{"id":"system_deadline_misses","value":None}]
        output=dict(summary="The last pump state was OFF. There were zero deadline misses.",
            claims=[dict(fact_id="last_pump_state",value="ON",interpretation="Last reported state")],limitations=["Component test"])
        issues=review_output(output,facts)
        self.assertTrue(any("Pump-state" in issue for issue in issues))
        self.assertTrue(any("unknown" in issue for issue in issues))

    def test_unavailable_model_never_substitutes_fake_analysis(self):
        with tempfile.TemporaryDirectory() as td:
            result=analyze([{"id":"unit_count","value":1}],td,"http://127.0.0.1:0/v1","UNIT_TEST")
            self.assertEqual(result["status"],"UNAVAILABLE")
            self.assertNotIn("interpretation",result)
            self.assertTrue((Path(td)/"analysis.json").is_file())


class DashboardTests(unittest.TestCase):
    def test_replay_does_not_append_to_source_capture(self):
        with tempfile.TemporaryDirectory() as td:
            path=Path(td)/"capture.jsonl"
            live=TelemetryStore(path);live.ingest(encoded(fixture()));live.close()
            original=path.read_bytes()
            app=Dashboard(td,http_port=0,replay=path).start()
            try:
                app.receiver_thread.join(timeout=1)
                self.assertEqual(path.read_bytes(),original)
                with urllib.request.urlopen(app.url+"/api/capture") as r:self.assertEqual(r.read(),original)
                self.assertEqual(app.store.state()["feed_mode"],"REPLAY")
            finally:app.close()

    def test_local_api_capture_security_and_no_control(self):
        with tempfile.TemporaryDirectory() as td:
            app=Dashboard(td,udp_port=0,http_port=0).start()
            try:
                app.store.ingest(encoded(fixture()),"UNIT_TEST")
                with urllib.request.urlopen(app.url+"/api/state") as r:
                    self.assertEqual(json.load(r)["runs"][0]["source_label"],"COMPONENT_TEST")
                with urllib.request.urlopen(app.url+"/api/capture") as r:
                    self.assertEqual(json.loads(r.readline())["packet"],fixture())
                with urllib.request.urlopen(app.url) as r:self.assertIn(b"Irrigation observatory",r.read())
                for path in ["/api/pump/on","/../../secret"]:
                    with self.assertRaises(urllib.error.HTTPError):urllib.request.urlopen(app.url+path)
                req=urllib.request.Request(app.url+"/api/state",headers={"Host":"attacker.invalid"})
                with self.assertRaises(urllib.error.HTTPError):urllib.request.urlopen(req)
                req=urllib.request.Request(app.url+"/api/analyze",data=b'{"run_id":"123-host-unit"}',
                    headers={"Content-Type":"application/json","Origin":"http://attacker.invalid"})
                with self.assertRaises(urllib.error.HTTPError):urllib.request.urlopen(req)
            finally:app.close()


if __name__=="__main__":unittest.main(verbosity=2)
