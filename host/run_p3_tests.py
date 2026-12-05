"""Build, deploy and record isolated P3 tests through the official QNX GDB/qconn service.

Run from Windows: python host/run_p3_tests.py --target 192.168.56.101
Requires a running local QNX development VM, SDK 8.0, Python 3.12+, and MinGW make.
No SSH keys or system/SSH configuration changes are used. Role keys stay in build/.
"""
import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", default="192.168.56.101", help="local VM IPv4 address")
    parser.add_argument("--port", type=int, default=8000)
    parser.add_argument("--sdp", type=Path, default=Path.home() / "qnx800")
    parser.add_argument("--contention", action="store_true", help="also run P3-07 native diagnostics in all four experiment modes on CPU 0")
    parser.add_argument("--trace", action="store_true", help="capture real diagnostic .kev files to ignored evidence/p3-raw-* (requires --contention)")
    parser.add_argument("--keep-target", action="store_true", help="retain this run's temporary target deployment after successful collection")
    args = parser.parse_args()
    if args.trace and not args.contention:
        parser.error("--trace requires --contention")
    # Limit the debugger address to an IP literal; never interpolate shell text.
    import ipaddress
    target = str(ipaddress.IPv4Address(args.target))
    if not 1 <= args.port <= 65535:
        parser.error("port must be between 1 and 65535")
    root = Path(__file__).resolve().parent.parent
    sdk = args.sdp.resolve()
    tools = sdk / "host/win64/x86_64/usr/bin"
    gdb = tools / "ntox86_64-gdb.exe"
    crypto = sdk / "target/qnx/x86_64/usr/lib/libcrypto.so.3"
    make = shutil.which("mingw32-make") or shutil.which("make")
    if not gdb.is_file() or not crypto.is_file() or not make:
        parser.error("QNX SDK debugger/libcrypto and MinGW make must be installed")
    stamp = str(time.time_ns())
    stage = root / "build" / ("p3-native-" + stamp)
    evidence = root / "evidence/summary" / ("p3-native-" + stamp)
    remote = "/tmp/irrigation-p3-" + stamp
    remote_archive = "/dev/shmem/irrigation-p3-" + stamp + ".tar"
    raw = root / "evidence" / ("p3-raw-" + stamp)
    stage.mkdir(parents=True)
    evidence.mkdir(parents=True)
    for name in ("build/host", "build/qnx"):
        (root / name).mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, QNX_HOST=(sdk / "host/win64/x86_64").as_posix(),
               QNX_TARGET=(sdk / "target/qnx").as_posix())
    env["PATH"] = str(tools) + os.pathsep + env.get("PATH", "")
    build = subprocess.run([make, "all", "QNX_CFLAGS=-Vgcc_ntox86_64 -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -O2 -g -Iinclude -D_QNX_SOURCE"], cwd=root, env=env, capture_output=True, text=True)
    (evidence / "build-console.txt").write_text(build.stdout + build.stderr, encoding="utf-8")
    if build.returncode:
        raise RuntimeError("QNX build failed; see " + str(evidence / "build-console.txt"))
    subprocess.run([sys.executable, str(root / "host/generate_role_keys.py"),
                    str(stage / "keys")], check=True, cwd=root)
    config = (root / "config/experiment.conf").read_text()
    config = config.replace("run_duration_ms=6000", "run_duration_ms=60000")
    config = "\n".join("role_key_dir=" + remote + "/keys" if line.startswith("role_key_dir=")
                       else line for line in config.splitlines()) + "\n"
    (stage / "p3.conf").write_text(config, encoding="utf-8", newline="\n")
    script = r'''#!/bin/sh
set -u
cd "$(dirname "$0")" || exit 2
umask 077
export LD_LIBRARY_PATH="$PWD/lib:/proc/boot:/lib:/usr/lib:/system/lib"
export IRR_P3_CONFIG="$PWD/p3.conf"
export IRR_P3_RUN_ID="$(date +%s)-p3-native"
export IRR_P3_MODE=resolution
export IRR_P3_TIMEOUT_PEER="$PWD/bin/p3_timeout_peer"
mkdir -p results
uname -a > results/target-info.txt
id >> results/target-info.txt
pidin info >> results/target-info.txt
cksum bin/ipc_security_broker bin/qnx_tests bin/p3_timeout_peer > results/binary-cksum.txt
./bin/ipc_security_broker --config "$IRR_P3_CONFIG" --run-id "$IRR_P3_RUN_ID" --mode "$IRR_P3_MODE" > results/broker-console.txt 2>&1 &
broker_pid=$!
trap 'kill -TERM "$broker_pid" 2>/dev/null; wait "$broker_pid" 2>/dev/null' EXIT HUP INT TERM
sleep 1
if kill -0 "$broker_pid" 2>/dev/null; then
    ./bin/qnx_tests p3 --out results/p3-results.csv > results/p3-console.txt 2>&1
    test_rc=$?
else
    test_rc=2
    printf '%s\n' 'Broker startup failed; no P3 tests were run' > results/p3-console.txt
fi
printf '%s\n' "$test_rc" > results/suite-exit-code.txt
kill -TERM "$broker_pid" 2>/dev/null
wait "$broker_pid"
trap - EXIT HUP INT TERM
cat results/p3-console.txt
cat results/broker-console.txt
tar -cf @ARCHIVE@ results evidence p3.conf || exit 3
exit "$test_rc"
'''
    script = script.replace("@ARCHIVE@", remote_archive)
    diagnostic = ""
    if args.contention:
        diagnostic = r'''
export LD_LIBRARY_PATH="$PWD/lib:/proc/boot:/lib:/usr/lib:/system/lib"
export IRR_P3_CONFIG="$PWD/contention.conf"
export IRR_P3_REQUIRE_CPU0=1
base_run_id="$(date +%s)-p3-diag"
uname -a > results/diagnostic-target-info.txt
id >> results/diagnostic-target-info.txt
on -C0 pidin info >> results/diagnostic-target-info.txt
for mode in baseline pi_only ipc_only resolution; do
    run_id="${base_run_id}-${mode}"
    on -C0 ./bin/ipc_security_broker --config "$IRR_P3_CONFIG" --run-id "$run_id" --mode "$mode" > "results/broker-${mode}.txt" 2>&1 &
    broker_pid=$!
    trap 'kill -TERM "$broker_pid" 2>/dev/null; wait "$broker_pid" 2>/dev/null' EXIT HUP INT TERM
    sleep 1
    # TRACE_START
    if kill -0 "$broker_pid" 2>/dev/null; then
        on -C0 ./bin/p3_contention_tests --config "$IRR_P3_CONFIG" --run-id "$run_id" --mode "$mode" > "results/contention-${mode}.txt" 2>&1
        diag_rc=$?
    else
        diag_rc=2
    fi
    printf '%s\n' "$diag_rc" > "results/contention-${mode}-exit.txt"
    cat "results/contention-${mode}.txt" 2>/dev/null
    cat "results/broker-${mode}.txt"
    if [ "$diag_rc" -ne 0 ]; then test_rc=1; fi
    kill -TERM "$broker_pid" 2>/dev/null
    wait "$broker_pid"
    # TRACE_END
    trap - EXIT HUP INT TERM
done
printf '%s\n' "$test_rc" > results/combined-exit-code.txt
'''
        if args.trace:
            diagnostic = diagnostic.replace("    # TRACE_START", r'''
    mkdir -p traces
    export IRR_P3_TRACE=1
    tracelogger -d1 -E -n0 -s3 -S8M -w -f "traces/trace-${mode}.kev" > "results/tracelogger-${mode}.txt" 2>&1 &
    trace_pid=$!
    sleep 0.1
''').replace("    # TRACE_END", r'''
    wait "$trace_pid"
    printf '%s\n' "$?" > "results/trace-${mode}-exit.txt"
''')
    (stage / "run.sh").write_text(script, encoding="utf-8", newline="\n")
    prepare = f"#!/bin/sh\nmkdir -p {remote}/bin {remote}/keys {remote}/lib\n"
    (stage / "prepare.sh").write_text(prepare, encoding="utf-8", newline="\n")
    bootstrap = f'''#!/bin/sh
set -e
cd {remote}
chmod 700 bin/ipc_security_broker bin/qnx_tests bin/p3_timeout_peer bin/p3_contention_tests keys
chmod 600 keys/edge.key keys/telemetry.key keys/test.key
chown -R 1000:1000 {remote}
su qnxuser -c '/proc/boot/ksh {remote}/run.sh'
'''
    if args.contention:
        # /proc queries are denied to this VM's non-root account. Keep the
        # application regression suite as UID 1000; run isolated diagnostics
        # under development root with separately owner-protected key copies.
        bootstrap = bootstrap.replace("set -e\n", "set -u\n")
        bootstrap += f'''test_rc=$?
umask 077
mkdir diagkeys
cp keys/edge.key keys/telemetry.key keys/test.key diagkeys/
chmod 600 diagkeys/*.key
sed 's@{remote}/keys@{remote}/diagkeys@' p3.conf > contention.conf
'''
        members = "results evidence p3.conf contention.conf" + (" traces" if args.trace else "")
        bootstrap += diagnostic + f'\ntar -cf {remote_archive} {members} || exit 3\nexit "$test_rc"\n'
    (stage / "bootstrap.sh").write_text(bootstrap, encoding="utf-8", newline="\n")
    def local(path):
        return '"' + Path(path).relative_to(root).as_posix() + '"'
    commands = ["set pagination off", "set confirm off", "set nto-timeout 10",
                f"target qnx {target}:{args.port}", "set upload-sets-exec off",
                f"upload {local(stage / 'prepare.sh')} {remote}-prepare.sh",
                "set nto-inherit-env 1", "set nto-executable /proc/boot/ksh",
                "handle SIGCHLD nostop noprint pass", f"run {remote}-prepare.sh"]
    uploads = [(root / "build/qnx" / name, "bin/" + name)
               for name in ("ipc_security_broker", "qnx_tests", "p3_timeout_peer", "p3_contention_tests")]
    uploads += [(stage / name, name) for name in ("p3.conf", "run.sh", "bootstrap.sh")]
    uploads += [(stage / "keys" / name, "keys/" + name)
                for name in ("edge.key", "telemetry.key", "test.key")]
    for src, dest in uploads:
        commands.append(f"upload {local(src)} {remote}/{dest}")
    commands += [f'upload "{crypto.as_posix()}" {remote}/lib/libcrypto.so.3',
                 f"run {remote}/bootstrap.sh",
                 f"download {remote_archive} {local(stage / 'evidence.tar')}", "disconnect"]
    (stage / "deploy.gdb").write_text("\n".join(commands) + "\n", encoding="utf-8")
    result = subprocess.run([str(gdb), "-q", "-nx", "-batch", "-x", str(stage / "deploy.gdb")],
                            cwd=root, env=env, capture_output=True, text=True, timeout=120)
    (evidence / "gdb-console.txt").write_text(result.stdout + result.stderr, encoding="utf-8")
    print(result.stdout)
    if result.returncode or not (stage / "evidence.tar").is_file():
        raise RuntimeError("Target deploy/run failed; see " + str(evidence / "gdb-console.txt"))
    with tarfile.open(stage / "evidence.tar") as archive:
        for member in archive.getmembers():
            if not (evidence / member.name).resolve().is_relative_to(evidence.resolve()):
                raise ValueError("unsafe archive member")
        archive.extractall(evidence, members=[m for m in archive.getmembers() if not m.name.startswith("traces/")], filter="data")
        traces = [m for m in archive.getmembers() if m.name.startswith("traces/")]
        if traces:
            raw.mkdir(parents=True)
            archive.extractall(raw, members=traces, filter="data")
    source_files = ["Makefile", "src/common/ipc_client.c", "src/common/ipc_protocol_core.c",
                    "src/common/ipc_cancel.c", "src/common/ipc_native.h",
                    "src/broker/broker_main.c", "tests/qnx/p3_tests.c",
                    "tests/qnx/p3_security_tests.c",
                    "tests/qnx/p3_timeout_tests.c", "tests/p3/timeout_fixture.h",
                    "tests/p3/timeout_peer_main.c", "src/broker/contention.c", "src/broker/contention.h",
                    "tests/p3/contention_main.c", "host/run_p3_tests.py"]
    source_files.append("host/analyze_p3_contention.py")
    manifest = {"base_commit": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=root, text=True).strip(),
                "target": target, "qconn_port": args.port, "remote_directory": remote,
                "source_sha256": {p: hashlib.sha256((root / p).read_bytes()).hexdigest() for p in source_files},
                "binary_sha256": {name: hashlib.sha256((root / "build/qnx" / name).read_bytes()).hexdigest()
                                  for name in ("ipc_security_broker", "qnx_tests", "p3_timeout_peer", "p3_contention_tests")},
                "contention_diagnostics": args.contention,
                "diagnostic_uid": 0 if args.contention else None,
                "application_suite_uid": 1000,
                "trace_requested": args.trace,
                "raw_trace_directory": str(raw) if args.trace else None,
                "crypto_runtime_sha256": hashlib.sha256(crypto.read_bytes()).hexdigest()}
    (evidence / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    with (evidence / "results/p3-results.csv").open() as stream:
        rows = list(csv.DictReader(stream))
    counts = {v: sum(row["verdict"] == v for row in rows) for v in ("PASS", "FAIL", "BLOCKED")}
    print("Native P3 verdicts:", counts)
    print("Evidence:", evidence)
    if args.contention:
        failures = [p.name for p in (evidence / "results").glob("contention-*-exit.txt") if p.read_text().strip() != "0"]
        if failures or len(list((evidence / "results").glob("contention-*-exit.txt"))) != 4:
            raise RuntimeError("Contention diagnostics incomplete or failed: " + str(failures))
        from analyze_p3_contention import analyze
        analysis = analyze(evidence)
        print("P3-07 analysis:", analysis["verdict"])
    if args.trace:
        trace_files = list((raw / "traces").glob("*.kev"))
        manifest["trace_sha256"] = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in trace_files}
        # Do not print any matching bytes. Partial file-read payloads can expose
        # key material even if the full 32-byte key is absent from a wide trace.
        keys = [p.read_bytes() for p in (stage / "keys").glob("*.key")]
        secret_hits = [p.name for p in trace_files if any(k[i:i+8] in p.read_bytes()
                       for k in keys for i in range(len(k)-7))]
        manifest["trace_key_fragment_scan"] = "FAIL" if secret_hits else "PASS"
        (evidence / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        print("Raw traces (ignored by Git):", raw)
        if len(trace_files) != 4 or any(p.stat().st_size == 0 for p in trace_files):
            raise RuntimeError("Trace collection incomplete; check tracelogger output")
        if secret_hits:
            raise RuntimeError("Trace contains ephemeral test-key fragments; keep it private and fix the capture window: " + str(secret_hits))
        trace_exits = list((evidence / "results").glob("trace-*-exit.txt"))
        if len(trace_exits) != 4 or any(p.read_text().strip() != "0" for p in trace_exits):
            raise RuntimeError("Tracelogger failed; see saved output")
    if args.contention and analysis["errors"]:
        raise RuntimeError("Contention evidence validation failed: " + str(analysis["errors"]))
    if counts["FAIL"]:
        raise RuntimeError("Native tests contain FAIL results")
    if counts["BLOCKED"]:
        print("Suite is INCOMPLETE: BLOCKED tests are not passes; see the saved CSV and exit code.")
    if not args.keep_target and not counts["BLOCKED"]:
        # Only remove the exact temporary directory created by this invocation,
        # after archive extraction and native evidence validation have succeeded.
        assert remote.startswith("/tmp/irrigation-p3-") and remote.rsplit("-", 1)[1].isdigit()
        cleanup = stage / "cleanup.sh"
        cleanup.write_text(f"#!/bin/sh\nrm -rf {remote}\nrm -f {remote}-prepare.sh {remote_archive}\n", newline="\n")
        cleanup_remote = "/dev/shmem/irrigation-p3-cleanup-" + stamp + ".sh"
        cleanup_commands = ["set pagination off", "set confirm off", f"target qnx {target}:{args.port}",
                            "set upload-sets-exec off", f"upload {local(cleanup)} {cleanup_remote}",
                            "set nto-inherit-env 1", "set nto-executable /proc/boot/ksh",
                            "handle SIGCHLD nostop noprint pass", f"run {cleanup_remote}", "disconnect"]
        cleanup_gdb = stage / "cleanup.gdb"
        cleanup_gdb.write_text("\n".join(cleanup_commands) + "\n", newline="\n")
        cleaned = subprocess.run([str(gdb), "-q", "-nx", "-batch", "-x", str(cleanup_gdb)],
                                 cwd=root, env=env, capture_output=True, text=True, timeout=30)
        (evidence / "cleanup-console.txt").write_text(cleaned.stdout + cleaned.stderr, encoding="utf-8")
        if cleaned.returncode:
            raise RuntimeError("Tests passed, but target cleanup failed; see cleanup-console.txt")


if __name__ == "__main__":
    main()
