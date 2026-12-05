"""Compare actual QNX G0 timer behavior with and without CPU-0 affinity.

Uses the existing qconn development service on the local vm1. Raw results and
the exact binary/source hashes are retained; no application result is inferred
from a host timer or a synthetic trace.
"""

import csv
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import time


ROOT = Path(__file__).resolve().parents[1]
STAMP = str(time.time_ns())
assert STAMP.isdecimal()
STAGE = ROOT / "build" / ("prevideo-g0-" + STAMP)
OUT = ROOT / "evidence" / "summary" / ("prevideo-g0-" + STAMP)
REMOTE = "/tmp/irrigation-g0-" + STAMP
ARCHIVE = "/dev/shmem/irrigation-g0-" + STAMP + ".tar"
SDK = Path.home() / "qnx800"
TOOLS = SDK / "host/win64/x86_64/usr/bin"
GDB = TOOLS / "ntox86_64-gdb.exe"
MAKE = shutil.which("mingw32-make") or shutil.which("make")


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def gdb_path(path):
    return '"' + path.as_posix() + '"'


def run_gdb(commands, name, timeout):
    script = STAGE / (name + ".gdb")
    script.write_text("\n".join(commands) + "\n", newline="\n")
    result = subprocess.run(
        [str(GDB), "-q", "-nx", "-batch", "-x", str(script)],
        cwd=ROOT, env=ENV, capture_output=True, text=True, timeout=timeout,
    )
    (OUT / (name + "-console.txt")).write_text(result.stdout + result.stderr)
    if result.returncode:
        raise RuntimeError(f"{name} GDB failed: {result.returncode}")


if not GDB.is_file() or not MAKE:
    raise SystemExit("QNX SDP 8.0 debugger and MinGW make are required")
STAGE.mkdir(parents=True)
OUT.mkdir(parents=True)
ENV = dict(os.environ)
ENV["QNX_HOST"] = (SDK / "host/win64/x86_64").as_posix()
ENV["QNX_TARGET"] = (SDK / "target/qnx").as_posix()
ENV["PATH"] = str(TOOLS) + os.pathsep + ENV.get("PATH", "")

build = subprocess.run(
    [MAKE, "test-qnx", "QNX_CFLAGS=-Vgcc_ntox86_64 -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -O2 -g -Iinclude -D_QNX_SOURCE"],
    cwd=ROOT, env=ENV, capture_output=True, text=True,
)
(OUT / "build-console.txt").write_text(build.stdout + build.stderr)
if build.returncode:
    raise RuntimeError("Strict QNX test build failed")

(STAGE / "prepare.sh").write_text(
    f"""#!/bin/sh
set -eu
if pidin ar | grep -E '/(ipc_security_broker|irrigation_edge|telemetry_genai_client|m4_load)( |$)'; then
    echo 'Irrigation application already running; refusing probe.'
    exit 9
fi
mkdir -p {REMOTE}/bin {REMOTE}/lib
""", newline="\n",
)
(STAGE / "run.sh").write_text(
    f"""#!/bin/sh
set -u
cd {REMOTE} || exit 2
export LD_LIBRARY_PATH="$PWD/lib:/proc/boot:/lib:/usr/lib:/system/lib"
mkdir -p results
uname -a > results/target-info.txt
id >> results/target-info.txt
pidin info >> results/target-info.txt
./bin/qnx_tests g0 --out results/default.csv > results/default-console.txt 2>&1
printf '%s\\n' "$?" > results/default-exit.txt
IRR_P3_REQUIRE_CPU0=1 on -C0 ./bin/qnx_tests g0 --out results/cpu0.csv > results/cpu0-console.txt 2>&1
printf '%s\\n' "$?" > results/cpu0-exit.txt
on -C1 ./bin/qnx_tests g0 --out results/cpu1.csv > results/cpu1-console.txt 2>&1
printf '%s\\n' "$?" > results/cpu1-exit.txt
tar -cf {ARCHIVE} results || exit 3
exit 0
""", newline="\n",
)
(STAGE / "bootstrap.sh").write_text(
    f"""#!/bin/sh
set -eu
cd {REMOTE}
chmod 700 bin/*
chown -R 1000:1000 {REMOTE}
su qnxuser -c '/proc/boot/ksh {REMOTE}/run.sh'
""", newline="\n",
)
(STAGE / "cleanup.sh").write_text(
    f"""#!/bin/sh
set -eu
rm -rf {REMOTE}
rm -f {ARCHIVE} {REMOTE}-prepare.sh {REMOTE}-cleanup.sh
""", newline="\n",
)

base = [
    "set pagination off", "set confirm off", "set nto-timeout 10",
    "target qnx 192.168.56.101:8000", "set upload-sets-exec off",
]
execbase = [
    "set nto-inherit-env 1", "set nto-executable /proc/boot/ksh",
    "handle SIGCHLD nostop noprint pass",
]
uploads = [
    (ROOT / "build/qnx/qnx_tests", REMOTE + "/bin/qnx_tests"),
    (SDK / "target/qnx/x86_64/usr/lib/libcrypto.so.3", REMOTE + "/lib/libcrypto.so.3"),
    (SDK / "target/qnx/x86_64/lib/libsocket.so.4", REMOTE + "/lib/libsocket.so.4"),
    (STAGE / "run.sh", REMOTE + "/run.sh"),
    (STAGE / "bootstrap.sh", REMOTE + "/bootstrap.sh"),
]
commands = base + [f"upload {gdb_path(STAGE / 'prepare.sh')} {REMOTE}-prepare.sh"]
commands += execbase + [f"run {REMOTE}-prepare.sh"]
commands += [f"upload {gdb_path(src)} {dest}" for src, dest in uploads]
commands += [
    f"run {REMOTE}/bootstrap.sh",
    f"download {ARCHIVE} {gdb_path(STAGE / 'results.tar')}", "disconnect",
]
run_gdb(commands, "probe", 90)
with tarfile.open(STAGE / "results.tar") as archive:
    archive.extractall(OUT, filter="data")

summary = {}
for mode in ("default", "cpu0", "cpu1"):
    rows = list(csv.DictReader((OUT / "results" / (mode + ".csv")).open(newline="")))
    timer = next(row for row in rows if row["id"] == "G0-04")
    summary[mode] = {
        "suite_exit": (OUT / "results" / (mode + "-exit.txt")).read_text().strip(),
        "timer_verdict": timer["verdict"],
        "timer_observed": timer["observed"],
        "all_probes": {row["id"]: row["verdict"] for row in rows},
    }
summary["source_head"] = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
summary["binary_sha256"] = sha256(ROOT / "build/qnx/qnx_tests")
summary["vm"] = "vm1 QNX 8.0 x86_64, application user qnxuser; default vs on -C0 vs on -C1"
(OUT / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")

cleanup = base + [f"upload {gdb_path(STAGE / 'cleanup.sh')} {REMOTE}-cleanup.sh"]
cleanup += execbase + [f"run {REMOTE}-cleanup.sh", "disconnect"]
run_gdb(cleanup, "cleanup", 30)
print("Evidence:", OUT)
print(json.dumps(summary, indent=2))
