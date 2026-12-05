#!/usr/bin/env python3
"""Paired P1+P2+P3 matrix on a one-vCPU QNX VM over SSH (P2-09/P2-10).

    python scripts/run_onecpu_paired.py --target 192.168.63.128 --host-ip 192.168.63.1 \
        --key ~/.ssh/qnx_vm [--out evidence/summary/onecpu-YYYYMMDD]

It runs the same committed target scripts and trial counts as the team's
two-vCPU acceptance (host/run_team_integration.py --paired), but on the
master-spec one-vCPU target, over SSH as qnxuser instead of gdb/qconn:
  * native P3 regression: qnx_tests p3 (as recorded by P3);
  * CP2: run_integrated.sh 10 I-baseline-stall I-resolution-stall,
         5 I-pi_only-stall I-ipc_only, 1 I-normal;
  * CP1: run_cp1.sh 10 5 (P3 telemetry hosts the P2 harness + stress).
Every process is started under `on -C0` with IRR_P3_REQUIRE_CPU=0, so each
real-time thread verifies its runmask is CPU0 (the only CPU) at start.
Build first with the strict flags (make all test-qnx ... -Werror); this script
does not build. The host receiver is P3's telemetry Dashboard, bound to
--host-ip, with the same 1.2 s receiver pause after the first packet.
Role keys are generated on the target by the scripts (/dev/urandom, mode 600)
and deleted there. The raw target archive is written next to the summary and
must be reviewed before it is committed. Verdicts come from the committed
checkers only.
"""
import argparse
import json
import pathlib
import subprocess
import sys
import tarfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[1]
BINS = ['ipc_security_broker', 'irrigation_edge', 'telemetry_genai_client', 'm4_load',
        'qnx_tests', 'p3_timeout_peer']
LIBS = ['target/qnx/x86_64/usr/lib/libcrypto.so.3', 'target/qnx/x86_64/lib/libsocket.so.4']

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument('--target', required=True)
ap.add_argument('--host-ip', required=True)
ap.add_argument('--key', required=True)
ap.add_argument('--port', type=int, default=43144)
ap.add_argument('--sdp', default='C:/qnx800')
ap.add_argument('--remote', default='/data/home/qnxuser/onecpu')
ap.add_argument('--out', default=None)
a = ap.parse_args()

stamp = str(time.time_ns())
out = pathlib.Path(a.out) if a.out else ROOT / 'evidence/summary' / ('onecpu-' + stamp)
out.mkdir(parents=True, exist_ok=True)
stage = ROOT / 'build' / ('onecpu-stage-' + stamp)
stage.mkdir(parents=True)
ssh = ['ssh', '-i', a.key, '-o', 'BatchMode=yes', 'qnxuser@' + a.target]
scp = ['scp', '-q', '-i', a.key]
R = a.remote


def sh(cmd, **kw):
    return subprocess.run(ssh + [cmd], text=True, capture_output=True, **kw)


pre = sh("pidin ar | grep -E '/(ipc_security_broker|irrigation_edge|telemetry_genai_client|m4_load)( |$)'")
if pre.stdout.strip():
    sys.exit('irrigation processes already running on the target; refusing')
conf = (ROOT / 'config/experiment.conf').read_text()
rep = {'host_addr': a.host_ip, 'host_port': str(a.port), 'role_key_dir': R + '/keys'}
conf = '\n'.join(k + '=' + rep[k] if (k := s.split('=', 1)[0]) in rep else s for s in conf.splitlines()) + '\n'
(stage / 'experiment.conf').write_text(conf, newline='\n')
for n in ['run_integrated.sh', 'run_cp1.sh']:
    (stage / n).write_text((ROOT / 'tests/integration' / n).read_text(), newline='\n')
(stage / 'run.sh').write_text(f'''#!/bin/sh
set -u
cd {R} || exit 2
unset IRR_TELEMETRY_SOURCE
mkdir -p results
export LD_LIBRARY_PATH="$PWD/lib:/proc/boot:/lib:/usr/lib:/system/lib"
export IRR_P3_REQUIRE_CPU=0
{{ uname -a; id; pidin info; date -u; }} > results/target-info.txt 2>&1
pidin ar > results/processes-before.txt
sed 's/^run_duration_ms=.*/run_duration_ms=60000/' experiment.conf > native.conf
native_run="$(date +%s)$$-p3-native"
export IRR_P3_CONFIG="$PWD/native.conf" IRR_P3_RUN_ID="$native_run" IRR_P3_MODE=resolution IRR_P3_TIMEOUT_PEER="$PWD/bin/p3_timeout_peer"
mkdir -p keys; chmod 700 keys
for k in edge telemetry test; do dd if=/dev/urandom of=keys/$k.key bs=32 count=1 2>/dev/null; chmod 600 keys/$k.key; done
./bin/ipc_security_broker --config native.conf --run-id "$native_run" --mode resolution > results/native-broker.txt 2>&1 &
npid=$!
sleep 1
./bin/qnx_tests p3 --out results/p3-results.csv > results/p3-console.txt 2>&1
printf '%s\\n' "$?" > results/p3-exit.txt
kill -TERM "$npid" 2>/dev/null
wait "$npid"
rm -f keys/*.key
sh run_integrated.sh 10 I-baseline-stall I-resolution-stall > results/run-main-console.txt 2>&1; m=$?
sh run_integrated.sh 5 I-pi_only-stall I-ipc_only > results/run-aux-console.txt 2>&1; x=$?
sh run_integrated.sh 1 I-normal > results/run-normal-console.txt 2>&1; n=$?
sh run_cp1.sh 10 5 > results/cp1-console.txt 2>&1; c=$?
rc=0; test "$m$x$n$c" = 0000 || rc=1
printf '%s\\n' "$rc" > results/script-exit.txt
pidin ar > results/processes-after.txt
tar -cf /dev/shmem/onecpu-results.tar results evidence experiment.conf native.conf cp1.conf cp1-broker.conf cp1-telemetry.conf i.conf run_integrated.sh run_cp1.sh
exit "$rc"
''', newline='\n')

prep = sh(f'rm -rf {R} && mkdir -p {R}/bin {R}/lib && df -k /data | tail -1')
(out / 'prepare-console.txt').write_text(prep.stdout + prep.stderr)
if prep.returncode:
    sys.exit('prepare failed: ' + prep.stderr)
up = [(ROOT / 'build/qnx' / n, 'bin/') for n in BINS] + [(pathlib.Path(a.sdp) / p, 'lib/') for p in LIBS]
up += [(stage / n, '') for n in ['experiment.conf', 'run_integrated.sh', 'run_cp1.sh', 'run.sh']]
for src, dst in up:
    subprocess.run(scp + [str(src), f'qnxuser@{a.target}:{R}/{dst}'], check=True)
subprocess.run(ssh + [f'chmod 755 {R}/bin/*'], check=True)

sys.path.insert(0, str(ROOT / 'host'))
from telemetry_dashboard import Dashboard  # noqa: E402  (P3 receiver)
app = Dashboard(out / 'host', a.host_ip, a.port, 0, allowed_source=a.target).start()
log = (out / 'run-console.txt').open('w')
proc = subprocess.Popen(ssh + [f'on -C0 /proc/boot/ksh {R}/run.sh'], stdout=log, stderr=subprocess.STDOUT)
first = paused = None
resumed = False
actions = []
began = time.monotonic()
while proc.poll() is None:
    now = time.monotonic()
    if app.store.received and first is None:
        first = now
    if first and paused is None and now - first >= 1.5:
        app.pause_udp(); paused = now
        actions.append({'action': 'pause', 'host_mono_ns': time.monotonic_ns()})
    if paused and not resumed and now - paused >= 1.2:
        app.resume_udp(); resumed = True
        actions.append({'action': 'resume', 'host_mono_ns': time.monotonic_ns()})
    if now - began > 2400:
        proc.kill()
        sys.exit('bounded wall time exceeded')
    time.sleep(0.1)
log.close()
(out / 'host/actions.json').write_text(json.dumps(actions, indent=2) + '\n')
(out / 'host/state.json').write_text(json.dumps(app.store.state(), indent=2) + '\n')
app.close()  # its UDP/HTTP threads would otherwise keep this process alive
subprocess.run(scp + [f'qnxuser@{a.target}:/dev/shmem/onecpu-results.tar', str(out / 'raw-results.tar')], check=True)
sh('rm -f /dev/shmem/onecpu-results.tar')
with tarfile.open(out / 'raw-results.tar') as t:
    for m in t.getmembers():
        if not (out / m.name).resolve().is_relative_to(out.resolve()):
            sys.exit('unsafe archive path')
    t.extractall(out, filter='data')
print('target script rc', proc.returncode, 'evidence', out)
sys.exit(proc.returncode)
