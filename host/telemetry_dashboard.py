"""Local read-only QNX telemetry dashboard, packet recorder and explicit replay."""
import argparse
import json
import os
from pathlib import Path
import socket
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit
from telemetry_protocol import MAX_PACKET
from telemetry_store import TelemetryStore
from genai_analysis import analyze, build_facts

ASSETS = Path(__file__).resolve().parent / "dashboard"


class Dashboard:
    def __init__(self, output, udp_bind="127.0.0.1", udp_port=43143, http_port=8013,
                 expected_run=None, allowed_source=None, replay=None, comparison=None,
                 model_url=None, model_name=None, analysis_path=None):
        self.output = Path(output)
        self.output.mkdir(parents=True, exist_ok=True)
        # Never append replay output to its input capture, even if directories match.
        self.store = TelemetryStore(None if replay else self.output/"capture.jsonl", expected_run, "REPLAY" if replay else "LIVE")
        self.allowed_source = allowed_source
        self.udp_bind, self.udp_port, self.udp = udp_bind, udp_port, None
        self.stop = threading.Event()
        self.udp_lock = threading.Lock()
        self.paused = False
        self.replay_path = replay
        self.comparison = json.loads(Path(comparison).read_text()) if comparison else None
        self.model_url, self.model_name = model_url, model_name
        self.analysis_lock = threading.Lock()
        self.analysis = {"status": "NOT_REQUESTED", "label": "GenAI interpretation; no control path"}
        if analysis_path:
            if Path(analysis_path).stat().st_size>1_000_000:
                raise ValueError("analysis record exceeds bound")
            self.analysis=json.loads(Path(analysis_path).read_text(encoding="utf-8"))
            if not isinstance(self.analysis,dict) or "status" not in self.analysis:
                raise ValueError("invalid analysis record")
        self.worker = None
        app = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def safe_host(self):
                host = self.headers.get("Host", "")
                try:
                    parsed = urlsplit("//" + host)
                    return parsed.hostname in {"127.0.0.1", "localhost"} and not parsed.username
                except ValueError:
                    return False

            def send(self, status, data, content_type="application/json", attachment=False):
                if not isinstance(data, bytes):
                    data = json.dumps(data, allow_nan=False).encode()
                self.send_response(status)
                self.send_header("Content-Type", content_type)
                self.send_header("Content-Length", str(len(data)))
                self.send_header("Cache-Control", "no-store")
                self.send_header("X-Content-Type-Options", "nosniff")
                self.send_header("Content-Security-Policy", "default-src 'self'; object-src 'none'; frame-ancestors 'none'; base-uri 'none'")
                if attachment:
                    self.send_header("Content-Disposition", 'attachment; filename="qnx-capture.jsonl"')
                self.end_headers()
                try:
                    self.wfile.write(data)
                except (BrokenPipeError, ConnectionResetError):
                    pass

            def do_GET(self):
                if not self.safe_host():
                    return self.send(403, {"error": "local Host header required"})
                path = urlsplit(self.path).path
                assets = {"/": ("index.html", "text/html; charset=utf-8"),
                          "/dashboard.css": ("dashboard.css", "text/css; charset=utf-8"),
                          "/dashboard.js": ("dashboard.js", "text/javascript; charset=utf-8")}
                if path in assets:
                    name, kind = assets[path]
                    return self.send(200, (ASSETS/name).read_bytes(), kind)
                if path == "/api/health":
                    return self.send(200, {"status": "running", "feed_mode": app.store.feed_mode})
                if path == "/api/state":
                    state = app.store.state()
                    state["comparison"] = app.comparison
                    with app.analysis_lock:
                        state["analysis"] = app.analysis
                    return self.send(200, state)
                if path == "/api/capture":
                    capture = Path(app.replay_path) if app.replay_path else app.store.capture_path
                    with capture.open("rb") as source:
                        data = source.read(10_000_001)
                    if len(data) > 10_000_000:
                        return self.send(413, {"error": "capture exceeds download bound; use the local evidence file"})
                    return self.send(200, data, "application/x-ndjson", True)
                if path == "/api/comparison":
                    return self.send(200, app.comparison)
                return self.send(404, {"error": "not found"})

            def do_POST(self):
                if not self.safe_host() or urlsplit(self.path).path != "/api/analyze":
                    return self.send(403, {"error": "only local interpretation requests are supported"})
                origin = self.headers.get("Origin")
                if origin:
                    try:
                        parsed = urlsplit(origin)
                        valid_origin = parsed.scheme == "http" and parsed.hostname in {"127.0.0.1", "localhost"} and parsed.port == app.http.server_port
                    except ValueError:
                        valid_origin = False
                    if not valid_origin:
                        return self.send(403, {"error": "cross-origin requests denied"})
                try:
                    length = int(self.headers.get("Content-Length", "0"))
                    if not 0 < length <= 512 or self.headers.get("Content-Type") != "application/json":
                        raise ValueError("request shape")
                    request = json.loads(self.rfile.read(length))
                    if set(request) != {"run_id"}:
                        raise ValueError("request fields")
                    if not app.start_analysis(request["run_id"]):
                        return self.send(409, {"error": "analysis already running"})
                except (ValueError, TypeError, KeyError):
                    return self.send(400, {"error": "select an observed run ID"})
                return self.send(202, {"status": "RUNNING"})

        self.http = ThreadingHTTPServer(("127.0.0.1", http_port), Handler)
        self.http.daemon_threads = True
        self.http_thread = threading.Thread(target=self.http.serve_forever, kwargs={"poll_interval": .1}, name="dashboard-http")
        self.receiver_thread = threading.Thread(target=self.receive_loop, name="telemetry-udp") if not replay else threading.Thread(
            target=self.store.replay, args=(replay, 1, self.stop), name="telemetry-replay")

    @property
    def url(self):
        return f"http://127.0.0.1:{self.http.server_port}"

    def resume_udp(self):
        if self.replay_path:
            raise ValueError("UDP input is disabled in REPLAY mode")
        with self.udp_lock:
            if self.udp is None:
                sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                try:
                    sock.bind((self.udp_bind, self.udp_port))
                    sock.settimeout(.2)
                except OSError:
                    sock.close()
                    raise
                self.udp = sock
                self.udp_port = sock.getsockname()[1]
            self.paused = False

    def pause_udp(self):
        # Test-only local method; there is no HTTP control endpoint.
        with self.udp_lock:
            self.paused = True
            if self.udp:
                self.udp.close()
                self.udp = None

    def receive_loop(self):
        while not self.stop.is_set():
            with self.udp_lock:
                sock = self.udp
            if sock is None:
                self.stop.wait(.05)
                continue
            try:
                data, (source, _) = sock.recvfrom(MAX_PACKET + 1)
            except (socket.timeout, OSError):
                continue
            if self.allowed_source and source != self.allowed_source:
                with self.store.lock:
                    self.store.unexpected_source += 1
                continue
            self.store.ingest(data, source)

    def start(self):
        if not self.replay_path:
            self.resume_udp()
        self.http_thread.start()
        self.receiver_thread.start()
        return self

    def start_analysis(self, run_id):
        facts = build_facts(self.store.state(), run_id, self.comparison)
        with self.analysis_lock:
            if self.analysis.get("status") == "RUNNING":
                return False
            self.analysis = {"status": "RUNNING", "label": "GenAI interpretation; human review required", "run_id": run_id}
        destination = self.output / ("analysis-" + str(time.time_ns()))

        def work():
            try:
                result = analyze(facts, destination, self.model_url, self.model_name)
            except Exception as error:
                result = {"status": "UNAVAILABLE", "error": type(error).__name__, "label": "No model output substituted"}
            result["run_id"] = run_id
            result["evidence_feed_mode"] = self.store.feed_mode
            (self.output/"latest-analysis.json").write_text(json.dumps(result,indent=2)+"\n")
            with self.analysis_lock:
                self.analysis = result
        self.worker = threading.Thread(target=work, name="host-genai", daemon=True)
        self.worker.start()
        return True

    def close(self):
        self.stop.set()
        self.pause_udp()
        self.http.shutdown()
        self.http.server_close()
        self.http_thread.join(timeout=2)
        self.receiver_thread.join(timeout=2)
        self.store.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--udp-bind", default="127.0.0.1")
    parser.add_argument("--udp-port", type=int, default=43143)
    parser.add_argument("--http-port", type=int, default=8013)
    parser.add_argument("--run-id")
    parser.add_argument("--allow-source")
    parser.add_argument("--output", type=Path, default=Path("build/telemetry-dashboard"))
    parser.add_argument("--replay", type=Path)
    parser.add_argument("--comparison", type=Path)
    parser.add_argument("--model-url", default=os.environ.get("IRR_MODEL_BASE_URL"))
    parser.add_argument("--model", default=os.environ.get("IRR_MODEL_NAME"))
    parser.add_argument("--analysis",type=Path,help="display a previously recorded model response with its run ID")
    parser.add_argument("--duration", type=float, default=0)
    args = parser.parse_args()
    app = Dashboard(args.output, args.udp_bind, args.udp_port, args.http_port, args.run_id,
                    args.allow_source, args.replay, args.comparison, args.model_url, args.model,args.analysis).start()
    print(json.dumps({"url": app.url, "feed_mode": app.store.feed_mode,
                      "udp": None if args.replay else f"{args.udp_bind}:{app.udp_port}"}), flush=True)
    try:
        if args.duration:
            app.stop.wait(args.duration)
        else:
            while not app.stop.wait(.5):
                pass
    except KeyboardInterrupt:
        pass
    finally:
        app.close()


if __name__ == "__main__":
    main()
