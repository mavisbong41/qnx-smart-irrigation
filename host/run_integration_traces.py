"""Capture representative integrated QNX kernel traces on the verified VM CPU.

Run after the untraced paired matrix. Raw .kev files stay under ignored
evidence/raw-traces; only the manifest and selected decoded evidence are curated.
"""
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import time

ROOT = Path(__file__).resolve().parents[1]
STAMP = str(time.time_ns())
STAGE = ROOT / 'build' / ('integration-trace-' + STAMP)
OUT = ROOT / 'evidence' / 'summary' / ('integration-trace-' + STAMP)
RAW = ROOT / 'evidence' / 'raw-traces' / ('integration-trace-' + STAMP)
REMOTE = '/tmp/irrigation-trace-' + STAMP
ARCHIVE = '/dev/shmem/irrigation-trace-' + STAMP + '.tar'
SDK = Path.home() / 'qnx800'
TOOLS = SDK / 'host/win64/x86_64/usr/bin'
ENV = dict(os.environ, QNX_HOST=str(SDK / 'host/win64/x86_64'),
           QNX_TARGET=str(SDK / 'target/qnx'))
ENV['PATH'] = str(TOOLS) + os.pathsep + ENV.get('PATH', '')
for path in (STAGE, OUT, RAW):
    path.mkdir(parents=True, exist_ok=True)


def local(path):
    return '"' + path.relative_to(ROOT).as_posix() + '"'


def gdb(commands, name, timeout):
    script = STAGE / (name + '.gdb')
    script.write_text('\n'.join(commands) + '\n', newline='\n')
    result = subprocess.run([str(TOOLS / 'ntox86_64-gdb.exe'), '-q', '-nx',
                             '-batch', '-x', str(script)], cwd=ROOT, env=ENV,
                            capture_output=True, text=True, timeout=timeout)
    (OUT / (name + '-console.txt')).write_text(result.stdout + result.stderr)
    if result.returncode:
        raise RuntimeError(name + ' failed; see saved console')


make = shutil.which('mingw32-make') or shutil.which('make')
build = subprocess.run([make, 'all',
                        'QNX_CFLAGS=-Vgcc_ntox86_64 -std=gnu11 -Wall -Wextra '
                        '-Werror -Wno-unused-parameter -O2 -g -Iinclude -D_QNX_SOURCE'],
                       cwd=ROOT, env=ENV, capture_output=True, text=True)
(OUT / 'build-console.txt').write_text(build.stdout + build.stderr)
if build.returncode:
    raise RuntimeError('QNX build failed')

subprocess.run([sys.executable, str(ROOT / 'host/generate_role_keys.py'),
                str(STAGE / 'keys')], check=True)
config = (ROOT / 'config/experiment.conf').read_text()
replacement = {'role_key_dir': REMOTE + '/keys', 'host_addr': '192.168.56.1',
               'host_port': '43144'}
config = '\n'.join(k + '=' + replacement[k] if (k := line.split('=', 1)[0]) in replacement
                   else line for line in config.splitlines()) + '\n'
(STAGE / 'experiment.conf').write_text(config, newline='\n')
for filename in ('run_integrated.sh', 'run_cp1.sh'):
    (STAGE / filename).write_text((ROOT / 'tests/integration' / filename).read_text(), newline='\n')
base = ['set pagination off', 'set confirm off', 'set nto-timeout 10',
        'target qnx 192.168.56.101:8000', 'set upload-sets-exec off']
execbase = ['set nto-inherit-env 1', 'set nto-executable /proc/boot/ksh',
            'handle SIGCHLD nostop noprint pass']
(STAGE / 'prepare.sh').write_text(f'''#!/bin/sh
pidin ar > /dev/shmem/irrigation-trace-preflight-{STAMP}.txt
if grep -E '/(ipc_security_broker|irrigation_edge|telemetry_genai_client|m4_load)( |$)' /dev/shmem/irrigation-trace-preflight-{STAMP}.txt; then
    echo 'Existing irrigation process; refusing concurrent trace'
    exit 9
fi
mkdir -p {REMOTE}/bin {REMOTE}/keys {REMOTE}/lib {REMOTE}/results {REMOTE}/evidence {REMOTE}/traces
''', newline='\n')
(STAGE / 'trial.sh').write_text(f'''#!/bin/sh
set -u
cd {REMOTE} || exit 2
export LD_LIBRARY_PATH="$PWD/lib:/proc/boot:/lib:/usr/lib:/system/lib"
export IRR_P3_REQUIRE_CPU=1
case "$1" in
  baseline) sh run_integrated.sh 1 I-baseline-stall > results/baseline-console.txt 2>&1 ;;
  resolution) sh run_integrated.sh 1 I-resolution-stall > results/resolution-console.txt 2>&1 ;;
  pi_only) sh run_cp1.sh 1 1 pi_only > results/pi_only-console.txt 2>&1 ;;
  *) exit 2 ;;
esac
''', newline='\n')
(STAGE / 'bootstrap.sh').write_text(f'''#!/bin/sh
set -u
cd {REMOTE} || exit 2
chmod 700 bin/* keys
chmod 600 keys/*.key
chown -R 1000:1000 {REMOTE}
rc=0
for mode in baseline resolution pi_only; do
    on -p 25 tracelogger -s8 -S16M -w -F1 -F2 -F7 -b128 -k64 -f "traces/$mode.kev" > "results/trace-$mode.txt" 2>&1 &
    trace_pid=$!
    sleep 0.2
    su qnxuser -c 'on -C1 /proc/boot/ksh {REMOTE}/trial.sh '"$mode"
    app_rc=$?
    wait "$trace_pid"
    trace_rc=$?
    echo "$app_rc $trace_rc" > "results/exit-$mode.txt"
    test "$app_rc" = 0 && test "$trace_rc" = 0 || rc=1
done
pidin ar > results/processes-after.txt
tar -cf {ARCHIVE} results evidence traces || exit 3
exit "$rc"
''', newline='\n')

commands = base + [f'upload {local(STAGE / "prepare.sh")} {REMOTE}-prepare.sh'] + execbase + [f'run {REMOTE}-prepare.sh']
uploads = [(ROOT / 'build/qnx' / name, 'bin/' + name) for name in
           ('ipc_security_broker', 'irrigation_edge', 'telemetry_genai_client', 'm4_load')]
uploads += [(STAGE / name, name) for name in
            ('experiment.conf', 'run_integrated.sh', 'run_cp1.sh', 'trial.sh', 'bootstrap.sh')]
uploads += [(STAGE / 'keys' / name, 'keys/' + name)
            for name in ('edge.key', 'telemetry.key', 'test.key')]
for source, destination in uploads:
    commands.append(f'upload {local(source)} {REMOTE}/{destination}')
for lib in (SDK / 'target/qnx/x86_64/usr/lib/libcrypto.so.3',
            SDK / 'target/qnx/x86_64/lib/libsocket.so.4'):
    commands.append(f'upload "{lib.as_posix()}" {REMOTE}/lib/{lib.name}')
commands += [f'run {REMOTE}/bootstrap.sh',
             f'download {ARCHIVE} {local(STAGE / "evidence.tar")}', 'disconnect']

sys.path.insert(0, str(ROOT / 'host'))
from telemetry_dashboard import Dashboard
app = Dashboard(OUT / 'host', '192.168.56.1', 43144, 0,
                allowed_source='192.168.56.101').start()
print('Trace evidence:', OUT, flush=True)
try:
    gdb(commands, 'deploy', 300)
finally:
    app.close()
with tarfile.open(STAGE / 'evidence.tar') as archive:
    for member in archive.getmembers():
        target = (RAW if member.name.startswith('traces/') else OUT) / member.name
        if not target.resolve().is_relative_to((RAW if member.name.startswith('traces/') else OUT).resolve()):
            raise ValueError('Unsafe tar path')
    archive.extractall(OUT, members=[m for m in archive.getmembers()
                                     if not m.name.startswith('traces/')], filter='data')
    archive.extractall(RAW, members=[m for m in archive.getmembers()
                                     if m.name.startswith('traces/')], filter='data')

results = []
keys = [path.read_bytes() for path in (STAGE / 'keys').glob('*.key')]
for mode in ('baseline', 'resolution', 'pi_only'):
    trace = RAW / 'traces' / (mode + '.kev')
    data = trace.read_bytes()
    # The bootstrap keys are replaced by per-trial keys before applications
    # start; this scan is only a limited diagnostic, never publication approval.
    bootstrap_key_fragment = any(key[i:i+8] in data for key in keys for i in range(25))
    decoded = RAW / (mode + '.txt')
    with decoded.open('wb') as stream:
        printer = subprocess.run([str(TOOLS / 'traceprinter.exe'), '-f', str(trace)],
                                 stdout=stream, stderr=subprocess.PIPE, timeout=90)
    text = decoded.read_text(errors='replace')
    dropped = sum(int(value) for value in re.findall(r'dropped_events\s*=\s*(\d+)', text))
    run, = (OUT / 'evidence').glob('*-I-' + ('baseline-stall' if mode == 'baseline' else 'resolution-stall') + '-*') if mode != 'pi_only' else (OUT / 'evidence').glob('*-CP1-pi_only-*')
    pids = {k: int(v) for k, v in (field.split('=', 1) for field in
            (run / 'pids.txt').read_text().split() if '=' in field and field.split('=', 1)[1].isdigit())}
    process_events = {name: len(re.findall(r'pid:' + str(pid) + r'\b', text))
                      for name, pid in pids.items()}
    app_exit, trace_exit = (OUT / 'results' / ('exit-' + mode + '.txt')).read_text().split()
    row = {'mode': mode, 'trace_sha256': hashlib.sha256(data).hexdigest(),
           'trace_bytes': len(data), 'app_exit': app_exit, 'tracelogger_exit': trace_exit,
           'traceprinter_exit': printer.returncode,
           'bootstrap_key_fragment_found': bootstrap_key_fragment,
           'dropped_kernel_events': dropped,
           'process_events': process_events,
           'thread_states': {state: len(re.findall(r'THREAD\s*:' + state, text))
                             for state in ('THRUNNING', 'THMUTEX', 'THREPLY', 'THSEND')},
           'run_id': run.name}
    row['verdict'] = 'PASS' if (data and app_exit == trace_exit == '0'
                                and printer.returncode == 0 and not bootstrap_key_fragment
                                and dropped == 0
                                and process_events.get('broker', 0) > 0
                                and process_events.get('edge', 0) > 0
                                and process_events.get('telemetry', 0) > 0) else 'FAIL'
    results.append(row)

summary = {'scope': 'Representative traced integrated runs; untraced paired matrix is timing evidence',
           'cpu_affinity': 1, 'key_scan_limit': 'Only bootstrap keys were scanned; per-trial keys are ephemeral. Raw traces remain private.',
           'runs': results,
           'verdict': 'PASS' if all(row['verdict'] == 'PASS' for row in results) else 'FAIL'}
(OUT / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n')
(OUT / 'manifest.json').write_text(json.dumps({
    'head': subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip(),
    'target': '192.168.56.101', 'app_uid': 1000, 'trace_uid': 0,
    'raw_trace_directory': str(RAW), 'source_sha256': {
        name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in
        ('host/run_integration_traces.py', 'tests/integration/run_integrated.sh',
         'tests/integration/run_cp1.sh')},
    'trace_sha256': {row['mode']: row['trace_sha256'] for row in results}
}, indent=2) + '\n')
cleanup = STAGE / 'cleanup.sh'
cleanup.write_text(f'rm -rf {REMOTE}\nrm -f {REMOTE}-prepare.sh {ARCHIVE} /dev/shmem/irrigation-trace-preflight-{STAMP}.txt\n', newline='\n')
gdb(base + [f'upload {local(cleanup)} /dev/shmem/irrigation-trace-cleanup-{STAMP}.sh']
    + execbase + [f'run /dev/shmem/irrigation-trace-cleanup-{STAMP}.sh', 'disconnect'],
    'cleanup', 30)
print('Trace verdict:', summary['verdict'], flush=True)
for row in results:
    print(row['mode'], row['verdict'], row['process_events'], row['thread_states'], flush=True)
if summary['verdict'] != 'PASS':
    raise SystemExit(1)
