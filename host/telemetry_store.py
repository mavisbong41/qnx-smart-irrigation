"""Bounded live/replay state and packet evidence; host and QNX clocks stay separate."""
from collections import OrderedDict, deque
import json
from pathlib import Path
import threading
import time
from telemetry_protocol import decode_packet


class TelemetryStore:
    def __init__(self, capture=None, expected_run=None, feed_mode="LIVE", disconnect_after=2.5):
        self.lock = threading.RLock()
        self.runs = OrderedDict()
        self.expected_run = expected_run
        self.feed_mode = feed_mode
        self.disconnect_after = disconnect_after
        self.received = self.invalid = self.unexpected_source = self.storage_drops = 0
        self.storage_error = None
        self.capture_path = Path(capture) if capture else None
        if self.capture_path:
            self.capture_path.parent.mkdir(parents=True, exist_ok=True)
        self.capture = self.capture_path.open("a", encoding="utf-8") if capture else None
        self.bytes_written = self.capture_path.stat().st_size if capture else 0

    def ingest(self, data, source="unknown", received_host_ns=None, received_host_mono_ns=None):
        try:
            packet = decode_packet(data, self.expected_run)
        except (ValueError, UnicodeError, RecursionError, TypeError):
            with self.lock:
                self.invalid += 1
            return False
        wall = received_host_ns if received_host_ns is not None else time.time_ns()
        mono = received_host_mono_ns if received_host_mono_ns is not None else time.monotonic_ns()
        record = {"received_host_ns": wall, "received_host_mono_ns": mono, "source_ip": source, "packet": packet}
        with self.lock:
            run_id = packet["run_id"]
            run = self.runs.get(run_id)
            if run is None:
                if len(self.runs) >= 8:
                    self.runs.popitem(last=False)
                run = dict(latest=None, highwater=0, received=0, gaps=0, initial_missing=0,
                           duplicates=0, out_of_order=0, seen=set(), seen_order=deque(),
                           recent=deque(maxlen=120), last_receipt=mono, last_wall=wall)
                self.runs[run_id] = run
            seq = packet["packet_seq"]
            if run["latest"] and seq > run["highwater"] and packet["qnx_mono_ns"] < run["latest"]["qnx_mono_ns"]:
                self.invalid += 1
                return False
            self.received += 1
            run["received"] += 1
            if seq in run["seen"]:
                run["duplicates"] += 1
            elif seq < run["highwater"]:
                run["out_of_order"] += 1
            else:
                if not run["highwater"]:
                    run["initial_missing"] = seq - 1
                elif seq > run["highwater"] + 1:
                    run["gaps"] += seq - run["highwater"] - 1
                run["latest"] = packet
                run["highwater"] = seq
                run["last_receipt"] = mono
                run["last_wall"] = wall
            if seq not in run["seen"]:
                run["seen"].add(seq)
                run["seen_order"].append(seq)
                if len(run["seen_order"]) > 512:
                    run["seen"].discard(run["seen_order"].popleft())
            run["recent"].append(record)
            if self.capture:
                text = json.dumps(record, separators=(",", ":"), allow_nan=False) + "\n"
                if self.bytes_written + len(text.encode()) > 10_000_000:
                    self.storage_drops += 1
                else:
                    try:
                        self.capture.write(text)
                        self.capture.flush()
                        self.bytes_written += len(text.encode())
                    except OSError as error:
                        self.storage_error = type(error).__name__
                        self.storage_drops += 1
            return True

    def state(self, now=None):
        now = time.monotonic_ns() if now is None else now
        with self.lock:
            views = []
            for run_id, run in self.runs.items():
                packet = run["latest"]
                age = max(0, now - run["last_receipt"]) / 1e9
                event = packet.get("event", {})
                s = packet["sensor"]
                sensor_age = None if s is None or not s["last_valid_moisture_ns"] else max(0, packet["qnx_mono_ns"] - s["last_valid_moisture_ns"]) / 1e6
                stale = s is None or not s["quality_flags"] & 1 or bool(s["quality_flags"] & 24) or sensor_age is None or sensor_age >= event.get("stale_ms", 350)
                connection = "REPLAY" if self.feed_mode == "REPLAY" else ("DISCONNECTED" if age > self.disconnect_after else ("BROKER_UNAVAILABLE" if event.get("snapshot_rc", 0) else "LIVE"))
                views.append(dict(run_id=run_id, packet=packet, connection=connection, host_receipt_age_s=round(age, 3),
                    sensor_age_ms=sensor_age, sensor_stale=stale, source_label=event.get("source", "UNSPECIFIED"),
                    received=run["received"], sequence_gaps=run["gaps"], initial_missing=run["initial_missing"],
                    duplicates=run["duplicates"], out_of_order=run["out_of_order"], last_received_host_ns=str(run["last_wall"]),
                    packet_seq_text=str(packet["packet_seq"]), qnx_mono_ns_text=str(packet["qnx_mono_ns"]),
                    recent=list(run["recent"])))
            return dict(feed_mode=self.feed_mode, runs=views, receiver=dict(received=self.received,
                invalid=self.invalid, unexpected_source=self.unexpected_source, storage_drops=self.storage_drops,
                storage_error=self.storage_error), transport="Read-only UDP lab feed; authentication is at upstream QNX IPC, not UDP")

    def close(self):
        with self.lock:
            if self.capture:
                self.capture.close()
                self.capture = None

    def replay(self, path, speed=0, stop=None):
        if self.feed_mode != "REPLAY":
            raise ValueError("replay requires explicit REPLAY mode")
        previous = None
        with Path(path).open(encoding="utf-8") as source:
            for line in source:
                if stop and stop.is_set():
                    break
                if len(line) > 5000:
                    with self.lock:
                        self.invalid += 1
                    continue
                try:
                    record = json.loads(line)
                    original = record["received_host_mono_ns"]
                    if previous is not None and speed > 0:
                        delay = max(0, original - previous) / 1e9 / speed
                        if stop:
                            if stop.wait(min(delay, 10)):
                                break
                        else:
                            time.sleep(min(delay, 10))
                    previous = original
                    self.ingest(json.dumps(record["packet"]).encode(), "REPLAY", record["received_host_ns"])
                except (ValueError, KeyError, TypeError):
                    with self.lock:
                        self.invalid += 1
