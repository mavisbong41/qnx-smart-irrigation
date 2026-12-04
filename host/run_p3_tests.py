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
    args = parser.parse_args()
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
    stage.mkdir(parents=True)
    evidence.mkdir(parents=True)
    for name in ("build/host", "build/qnx"):
        (root / name).mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, QNX_HOST=(sdk / "host/win64/x86_64").as_posix(),
               QNX_TARGET=(sdk / "target/qnx").as_posix())
    env["PATH"] = str(tools) + os.pathsep + env.get("PATH", "")
    build = subprocess.run([make, "all"], cwd=root, env=env, capture_output=True, text=True)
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
tar -cf evidence.tar results evidence p3.conf
exit "$test_rc"
'''
    (stage / "run.sh").write_text(script, encoding="utf-8", newline="\n")
    prepare = f"#!/bin/sh\nmkdir -p {remote}/bin {remote}/keys {remote}/lib\n"
    (stage / "prepare.sh").write_text(prepare, encoding="utf-8", newline="\n")
    bootstrap = f'''#!/bin/sh
set -e
cd {remote}
chmod 700 bin/ipc_security_broker bin/qnx_tests bin/p3_timeout_peer keys
chmod 600 keys/edge.key keys/telemetry.key keys/test.key
chown -R 1000:1000 {remote}
su qnxuser -c '/proc/boot/ksh {remote}/run.sh'
'''
    (stage / "bootstrap.sh").write_text(bootstrap, encoding="utf-8", newline="\n")
    def local(path):
        return '"' + Path(path).relative_to(root).as_posix() + '"'
    commands = ["set pagination off", "set confirm off", "set nto-timeout 10",
                f"target qnx {target}:{args.port}", "set upload-sets-exec off",
                f"upload {local(stage / 'prepare.sh')} {remote}-prepare.sh",
                "set nto-inherit-env 1", "set nto-executable /proc/boot/ksh",
                "handle SIGCHLD nostop noprint pass", f"run {remote}-prepare.sh"]
    uploads = [(root / "build/qnx" / name, "bin/" + name)
               for name in ("ipc_security_broker", "qnx_tests", "p3_timeout_peer")]
    uploads += [(stage / name, name) for name in ("p3.conf", "run.sh", "bootstrap.sh")]
    uploads += [(stage / "keys" / name, "keys/" + name)
                for name in ("edge.key", "telemetry.key", "test.key")]
    for src, dest in uploads:
        commands.append(f"upload {local(src)} {remote}/{dest}")
    commands += [f'upload "{crypto.as_posix()}" {remote}/lib/libcrypto.so.3',
                 f"run {remote}/bootstrap.sh",
                 f"download {remote}/evidence.tar {local(stage / 'evidence.tar')}", "disconnect"]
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
        archive.extractall(evidence, filter="data")
    source_files = ["Makefile", "src/common/ipc_client.c", "src/common/ipc_protocol_core.c",
                    "src/common/ipc_cancel.c", "src/common/ipc_native.h",
                    "src/broker/broker_main.c", "tests/qnx/p3_tests.c",
                    "tests/qnx/p3_timeout_tests.c", "tests/p3/timeout_fixture.h",
                    "tests/p3/timeout_peer_main.c", "host/run_p3_tests.py"]
    manifest = {"base_commit": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=root, text=True).strip(),
                "target": target, "qconn_port": args.port, "remote_directory": remote,
                "source_sha256": {p: hashlib.sha256((root / p).read_bytes()).hexdigest() for p in source_files},
                "binary_sha256": {name: hashlib.sha256((root / "build/qnx" / name).read_bytes()).hexdigest()
                                  for name in ("ipc_security_broker", "qnx_tests", "p3_timeout_peer")},
                "crypto_runtime_sha256": hashlib.sha256(crypto.read_bytes()).hexdigest()}
    (evidence / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    with (evidence / "results/p3-results.csv").open() as stream:
        rows = list(csv.DictReader(stream))
    counts = {v: sum(row["verdict"] == v for row in rows) for v in ("PASS", "FAIL", "BLOCKED")}
    print("Native P3 verdicts:", counts)
    print("Evidence:", evidence)
    if counts["FAIL"]:
        raise RuntimeError("Native tests contain FAIL results")
    if counts["BLOCKED"]:
        print("Suite is INCOMPLETE: BLOCKED tests are not passes; see the saved CSV and exit code.")


if __name__ == "__main__":
    main()
