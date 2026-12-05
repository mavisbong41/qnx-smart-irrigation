"""Strict validation for the shared v1 read-only UDP JSON feed."""
import json
import re

MAX_PACKET = 1400
U64_MAX = (1 << 64) - 1
MODES = {"normal", "baseline", "pi_only", "ipc_only", "resolution"}


def integer(value, low=0, high=U64_MAX):
    if type(value) is not int or not low <= value <= high:
        raise ValueError("integer range/type")
    return value


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("duplicate JSON field")
        result[key] = value
    return result


def decode_packet(data, expected_run=None):
    if not data or len(data) > MAX_PACKET:
        raise ValueError("packet size")
    packet = json.loads(data.decode("utf-8"), object_pairs_hook=unique_object,
                        parse_constant=lambda _: (_ for _ in ()).throw(ValueError("non-finite number")))
    if type(packet) is not dict or set(packet) - {"schema_version", "run_id", "mode", "packet_seq", "qnx_mono_ns", "sensor", "pump", "metrics", "event"}:
        raise ValueError("packet fields")
    if integer(packet.get("schema_version"), 1, 1) != 1:
        raise ValueError("schema version")
    run = packet.get("run_id")
    if not isinstance(run, str) or not re.fullmatch(r"[0-9]+(?:-[A-Za-z0-9_.-]+)?", run) or len(run) > 95:
        raise ValueError("run ID")
    integer(int(run.split("-", 1)[0]), 1)
    if expected_run and run != expected_run:
        raise ValueError("unexpected run ID")
    if packet.get("mode") not in MODES:
        raise ValueError("mode")
    integer(packet.get("packet_seq"), 1)
    now = integer(packet.get("qnx_mono_ns"), 1)
    if "sensor" not in packet or "pump" not in packet:
        raise ValueError("missing snapshot fields")
    s, p = packet["sensor"], packet["pump"]
    if s is not None:
        if type(s) is not dict or set(s) != {"seq", "moisture_bp", "temp_centi", "humidity_bp", "last_valid_moisture_ns", "quality_flags"}:
            raise ValueError("sensor shape")
        integer(s["seq"]); integer(s["moisture_bp"], 0, 10000); integer(s["humidity_bp"], 0, 10000)
        integer(s["temp_centi"], -5000, 10000); integer(s["quality_flags"], 0, 31)
        integer(s["last_valid_moisture_ns"], 0, now)
    if p is not None:
        if type(p) is not dict or set(p) != {"state", "reason", "changed_ns"}:
            raise ValueError("pump shape")
        integer(p["state"], 0, 2); integer(p["reason"], 0, 6); integer(p["changed_ns"], 1, now)
    metrics = packet.get("metrics")
    if type(metrics) is not dict or set(metrics) != {"deadline_misses", "ipc_timeouts"}:
        raise ValueError("metrics shape")
    for value in metrics.values():
        if value is not None:
            integer(value)
    event = packet.get("event", {})
    if type(event) is not dict or len(event) > 16:
        raise ValueError("event shape")
    for key, value in event.items():
        if len(key) > 48 or (isinstance(value, str) and len(value) > 96) or type(value) not in (str, int, bool, type(None)):
            raise ValueError("event value")
    if "source" in event and event["source"] not in {"APPLICATION", "COMPONENT_TEST"}:
        raise ValueError("source label")
    for key in ("broker_connected", "sensor_stale"):
        if key in event and type(event[key]) is not bool:
            raise ValueError("event boolean")
    if "snapshot_rc" in event:
        integer(event["snapshot_rc"], 0, 0x7fffffff)
        if event["snapshot_rc"] and (s is not None or p is not None or event.get("broker_connected") is not False):
            raise ValueError("failed snapshot must expose unavailable data")
    if "stale_ms" in event:
        integer(event["stale_ms"], 1, 60000)
    for key in ("udp_send_errors", "telemetry_deadline_misses"):
        if key in event:
            integer(event[key])
    return packet
