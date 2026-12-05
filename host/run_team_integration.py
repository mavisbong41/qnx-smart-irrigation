"""Run native P3 regression, real P1/P2/telemetry CP2 smoke cases and opt-in CP1.

python host/run_team_integration.py [--cp1-only]
One trial per case; no claim of final repeated performance acceptance.
"""
import argparse, csv, hashlib, json, os, pathlib, shutil, socket, subprocess, sys, tarfile, time
from collections import Counter

ROOT=pathlib.Path(__file__).resolve().parents[1]
ORIGINAL=ROOT
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--cp1-only',action='store_true')
parser.add_argument('--paired',action='store_true',
                    help='run required 10 baseline/resolution and 5 auxiliary trials per CP')
parser.add_argument('--cpu',type=int,choices=(0,1),default=1,
                    help='single QNX VM CPU for the whole test process tree (default: 1)')
args=parser.parse_args()
cp1_only=args.cp1_only
paired=args.paired
cpu=args.cpu
sys.path.insert(0,str(ROOT/'host'))
from telemetry_dashboard import Dashboard
sys.path.insert(0,str(ROOT/"scripts"))

stamp=str(time.time_ns())
stage=ROOT/'build'/('integration-review-'+stamp)
out=ORIGINAL/'evidence/summary'/('p3-integration-fix-'+stamp)
stage.mkdir(parents=True);out.mkdir(parents=True)
remote='/tmp/irrigation-review-'+stamp
archive='/dev/shmem/irrigation-review-'+stamp+'.tar'
sdk=pathlib.Path.home()/'qnx800'; tools=sdk/'host/win64/x86_64/usr/bin'
env=dict(os.environ,QNX_HOST=(sdk/'host/win64/x86_64').as_posix(),QNX_TARGET=(sdk/'target/qnx').as_posix())
env['PATH']=str(tools)+os.pathsep+env.get('PATH','')
make=shutil.which('mingw32-make') or shutil.which('make')
built=subprocess.run([make,'all','test-qnx','QNX_CFLAGS=-Vgcc_ntox86_64 -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -O2 -g -Iinclude -D_QNX_SOURCE'],cwd=ROOT,env=env,capture_output=True,text=True)
(out/'build-console.txt').write_text(built.stdout+built.stderr)
if built.returncode:raise RuntimeError('Strict QNX build failed; see build-console.txt')
def run_gdb(commands,name,timeout):
    p=stage/(name+'.gdb');p.write_text('\n'.join(commands)+'\n',newline='\n')
    r=subprocess.run([str(tools/'ntox86_64-gdb.exe'),'-q','-nx','-batch','-x',str(p)],cwd=ROOT,env=env,capture_output=True,text=True,timeout=timeout)
    (out/(name+'-console.txt')).write_text(r.stdout+r.stderr)
    if r.returncode:raise RuntimeError(name+' debugger failed')
    return r
def local(p):return '"'+p.relative_to(ROOT).as_posix()+'"'
base=['set pagination off','set confirm off','set nto-timeout 10','target qnx 192.168.56.101:8000','set upload-sets-exec off']
execbase=['set nto-inherit-env 1','set nto-executable /proc/boot/ksh','handle SIGCHLD nostop noprint pass']

subprocess.run([sys.executable,str(ROOT/'host/generate_role_keys.py'),str(stage/'keys')],check=True)
config=(ROOT/'config/experiment.conf').read_text()
replace={'role_key_dir':remote+'/keys','host_addr':'192.168.56.1','host_port':'43144'}
config='\n'.join(k+'='+replace[k] if (k:=s.split('=',1)[0]) in replace else s for s in config.splitlines())+'\n'
(stage/'experiment.conf').write_text(config,newline='\n')
# Deploy the actual committed-layout runner sources without rewriting them.
original_script=(ROOT/'tests/integration/run_integrated.sh').read_text()
script=original_script
(stage/'run_integrated.sh').write_text(script,newline='\n')
bootstrap=f'''#!/bin/sh
set -u
cd {remote} || exit 2
chmod 700 bin/* keys
chmod 600 keys/*.key
chown -R 1000:1000 {remote}
su qnxuser -c 'on -C{cpu} /proc/boot/ksh {remote}/run.sh'
'''
(stage/'bootstrap.sh').write_text(bootstrap,newline='\n')
cp2_run = ('''sh run_integrated.sh 10 I-baseline-stall I-resolution-stall > results/run-main-console.txt 2>&1
main_rc=$?
sh run_integrated.sh 5 I-pi_only-stall I-ipc_only > results/run-aux-console.txt 2>&1
aux_rc=$?
sh run_integrated.sh 1 I-normal > results/run-normal-console.txt 2>&1
normal_rc=$?
test "$main_rc" = 0 && test "$aux_rc" = 0 && test "$normal_rc" = 0
''' if paired else 'sh run_integrated.sh 1 > results/run-console.txt 2>&1\n')
cp1_run = 'sh run_cp1.sh 10 5' if paired else 'sh run_cp1.sh'
(stage/'run.sh').write_text(f'''#!/bin/sh
set -u
cd {remote} || exit 2
unset IRR_TELEMETRY_SOURCE
mkdir -p results
export LD_LIBRARY_PATH="$PWD/lib:/proc/boot:/lib:/usr/lib:/system/lib"
uname -a > results/target-info.txt
id >> results/target-info.txt
pidin info >> results/target-info.txt
pidin ar > results/processes-before.txt
export IRR_P3_REQUIRE_CPU={cpu}
sed 's/^run_duration_ms=.*/run_duration_ms=60000/' experiment.conf > native.conf
native_run="$(date +%s)$$-p3-native"
export IRR_P3_CONFIG="$PWD/native.conf" IRR_P3_RUN_ID="$native_run" IRR_P3_MODE=resolution IRR_P3_TIMEOUT_PEER="$PWD/bin/p3_timeout_peer"
./bin/ipc_security_broker --config native.conf --run-id "$native_run" --mode resolution > results/native-broker.txt 2>&1 &
npid=$!
sleep 1
./bin/qnx_tests p3 --out results/p3-results.csv > results/p3-console.txt 2>&1
printf '%s\n' "$?" > results/p3-exit.txt
kill -TERM "$npid" 2>/dev/null
wait "$npid"
cp2_rc=0
if [ "{int(cp1_only)}" = 0 ]; then
{cp2_run}cp2_rc=$?
fi
{cp1_run} > results/cp1-console.txt 2>&1
cp1_rc=$?
rc=0
test "$cp2_rc" = 0 && test "$cp1_rc" = 0 || rc=1
printf '%s\\n' "$rc" > results/script-exit.txt
pidin ar > results/processes-after.txt
tar -cf {archive} results evidence experiment.conf native.conf cp1.conf cp1-broker.conf cp1-telemetry.conf run_integrated.sh run_cp1.sh || exit 3
exit "$rc"
''',newline='\n')
(stage/'prepare.sh').write_text(f'''#!/bin/sh
pidin ar > /dev/shmem/irrigation-review-preflight-{stamp}.txt
if grep -E '/(ipc_security_broker|irrigation_edge|telemetry_genai_client|m4_load)( |$)' /dev/shmem/irrigation-review-preflight-{stamp}.txt; then
    echo 'Existing irrigation processes; refusing concurrent review.'
    exit 9
fi
mkdir -p {remote}/bin {remote}/keys {remote}/lib
''',newline='\n')
binaries=['ipc_security_broker','irrigation_edge','telemetry_genai_client','m4_load','qnx_tests','p3_timeout_peer']
(stage/'run_cp1.sh').write_text((ROOT/'tests/integration/run_cp1.sh').read_text(), newline='\n')
commands=base+[f'upload {local(stage/"prepare.sh")} {remote}-prepare.sh']+execbase+[f'run {remote}-prepare.sh']
uploads=[(ROOT/'build/qnx'/n,'bin/'+n) for n in binaries]
uploads += [(stage/n,n) for n in ['run_integrated.sh','run_cp1.sh','run.sh','bootstrap.sh','experiment.conf']]
uploads += [(stage/'keys'/n,'keys/'+n) for n in ['edge.key','telemetry.key','test.key']]
for src,dest in uploads:commands.append(f'upload {local(src)} {remote}/{dest}')
for p in [sdk/'target/qnx/x86_64/usr/lib/libcrypto.so.3',sdk/'target/qnx/x86_64/lib/libsocket.so.4']:
    commands.append(f'upload "{p.as_posix()}" {remote}/lib/{p.name}')
commands += [f'run {remote}/bootstrap.sh',f'download {archive} {local(stage/"evidence.tar")}', 'disconnect']
app=Dashboard(out/'host','192.168.56.1',43144,0,allowed_source='192.168.56.101').start()
print('Evidence:',out,flush=True)
p=stage/'deploy.gdb';p.write_text('\n'.join(commands)+'\n',newline='\n')
console=(out/'deploy-console.txt').open('w')
proc=subprocess.Popen([str(tools/'ntox86_64-gdb.exe'),'-q','-nx','-batch','-x',str(p)],cwd=ROOT,env=env,stdout=console,stderr=subprocess.STDOUT)
first=None;paused=None;resumed=False;actions=[];began=time.monotonic()
try:
    while proc.poll() is None:
        now=time.monotonic()
        if app.store.received and first is None:first=now
        if first and paused is None and now-first>=1.5:
            app.pause_udp();paused=now;actions.append({'action':'pause','host_mono_ns':time.monotonic_ns()})
        if paused and not resumed and now-paused>=1.2:
            app.resume_udp();resumed=True;actions.append({'action':'resume','host_mono_ns':time.monotonic_ns()})
        if now-began>(1100 if paired else 240):raise TimeoutError('Integration run exceeded bounded wall time; native scripts have finite per-process cutoffs')
        time.sleep(.1)
    console.close()
    if proc.returncode or not (stage/'evidence.tar').is_file():raise RuntimeError('Deployment/collection failed')
    with tarfile.open(stage/'evidence.tar') as package:
        for m in package.getmembers():
            if not (out/m.name).resolve().is_relative_to(out.resolve()):raise ValueError('Unsafe archive path')
        package.extractall(out,filter='data')
    state=app.store.state()
    (out/'host/state.json').write_text(json.dumps(state,indent=2)+'\n')
    (out/'host/actions.json').write_text(json.dumps(actions,indent=2)+'\n')
    checked=subprocess.run([sys.executable,str(ROOT/'scripts/integrated_check.py'),str(out/'evidence'),'--csv',str(out/'integrated-trials.csv')],cwd=ROOT,capture_output=True,text=True) if not cp1_only else subprocess.CompletedProcess([],0,'CP2 not requested\n','')
    (out/'integrated-check.txt').write_text(checked.stdout+checked.stderr)
    print(checked.stdout+checked.stderr,flush=True)
    runs=[json.loads(s)['packet'] for s in (out/'host/capture.jsonl').read_text().splitlines()]
    summary={'scope':('paired functional matrix with required trial counts; separate .kev trace review still required' if paired else 'compatibility smoke test, one trial per case; full paired counts and CP1 trace acceptance not claimed'),
             'integrated_check_rc':checked.returncode,'packets_received':len(runs),'receiver':state['receiver'],
             'telemetry_exit_codes':{p.parent.name:p.read_text().strip() for p in (out/'evidence').glob('*/telemetry-exit.txt')},
             'application_sources':sorted({r['event']['source'] for r in runs}),
             'event_packets':sum(r['event']['kind']=='EVENT' for r in runs),'receiver_outage':actions}
    (out/'summary.json').write_text(json.dumps(summary,indent=2)+'\n')
    sources=[p for d in ['include','src','tests/integration','host','scripts'] for p in (ROOT/d).rglob('*') if p.is_file() and p.suffix in {'.c','.h','.py','.sh','.html','.css','.js'}]
    manifest={'p3_head':subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip(),
              'team_main':subprocess.check_output(['git','rev-parse','origin/main'],cwd=ROOT,text=True).strip(),
              'checkout':str(ROOT),'working_tree_changes':subprocess.check_output(['git','status','--short'],cwd=ROOT,text=True).splitlines(), 'cp1_only':cp1_only,'paired':paired,'target':'192.168.56.101','application_uid':1000,'cpu_affinity':cpu,
              'source_sha256':{p.relative_to(ROOT).as_posix():hashlib.sha256(p.read_bytes()).hexdigest() for p in [ROOT/'Makefile',*sources]},
              'binary_sha256':{n:hashlib.sha256((ROOT/'build/qnx'/n).read_bytes()).hexdigest() for n in binaries},
              'deployment_script_sha256':hashlib.sha256(script.encode()).hexdigest(),'public_signatures_or_wire_payloads_changed':False}
    (out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
    for n in ['integration-fix-build.txt']:
        if (ROOT/'build'/n).exists():shutil.copy2(ROOT/'build'/n,out/n)
    (out/'merged-Makefile.txt').write_bytes((ROOT/'Makefile').read_bytes())
    print(json.dumps(summary,indent=2),flush=True)
    # Only retire the exact invocation's target deployment, after local collection.
    assert remote.startswith('/tmp/irrigation-review-') and stamp.isdigit()
    (stage/'cleanup.sh').write_text(f'rm -rf {remote}\nrm -f {remote}-prepare.sh {archive} /dev/shmem/irrigation-review-preflight-{stamp}.txt\n',newline='\n')
    cr='/dev/shmem/irrigation-review-cleanup-'+stamp+'.sh'
    run_gdb(base+[f'upload {local(stage/"cleanup.sh")} {cr}']+execbase+[f'run {cr}','disconnect'],'cleanup',30)
    from check_telemetry_state import check
    aligned=check(out/'evidence',out/'host/capture.jsonl')
    (out/'pump-state-crosscheck.json').write_text(json.dumps(aligned,indent=2)+'\n')
    cp1=[]
    for d in sorted((out/'evidence').glob('*-CP1-*')):
        with (d/'events-telemetry.csv').open() as f: events=list(csv.DictReader(f))
        with (d/'p3-audit.csv').open() as f: audit=list(csv.DictReader(f))
        result=next((e['detail'] for e in events if e['event']=='CP1_RESULT'),'missing')
        ended=next((e['detail'] for e in events if e['event']=='STRESS_END'),'missing')
        mode=next(m for m in ['baseline','pi_only','ipc_only','resolution'] if '-CP1-'+m+'-' in d.name)
        protocol=1 if mode in ['pi_only','resolution'] else 0
        starts=[int(e['mono_ns']) for e in events if e['event']=='STRESS_START']
        ends=[int(e['mono_ns']) for e in events if e['event']=='STRESS_END']
        ok=(d/'telemetry-exit.txt').read_text().strip()=='0' and result=='rc=0 valid=1' and len(audit)==1 and audit[0]['rc']=='0' and 15_000_000<=int(audit[0]['cpu_ns'])<=20_000_000 and 'completed=1' in ended
        if ok:
            a=audit[0]
            demand=dict(x.split('=',1) for x in ended.split() if '=' in x)
            ok=int(a['protocol'])==protocol and int(a['generation'])==1 and int(a['max_priority'])==(40 if protocol else 10) and 180_000_000<=int(demand['cpu_ns'])<=185_000_000
            ok=ok and bool(starts and ends) and (int(a['released_ns'])<=starts[0] if protocol else ends[0]<=int(a['work_start_ns']))
        cp1.append(dict(run_id=d.name,mode=mode,result=result,audit=audit,stress_end=ended,verdict='PASS' if ok else 'FAIL'))
    summary.update(pump_alignment=aligned['verdict'],cp1=cp1,native_p3_exit=(out/'results/p3-exit.txt').read_text().strip())
    cp1_counts=dict(Counter(x['mode'] for x in cp1))
    expected_cp1_counts={'baseline':10,'pi_only':5,'ipc_only':5,'resolution':10} if paired else dict.fromkeys(['baseline','pi_only','ipc_only','resolution'],1)
    cp2_rows=list(csv.DictReader((out/'integrated-trials.csv').open(newline=''))) if not cp1_only else []
    cp2_counts=dict(Counter(x['case'] for x in cp2_rows))
    expected_cp2_counts=({} if cp1_only else
                         ({'I-baseline-stall':10,'I-resolution-stall':10,'I-pi_only-stall':5,'I-ipc_only':5,'I-normal':1}
                          if paired else dict.fromkeys(['I-normal','I-resolution','I-ipc_only','I-baseline','I-pi_only','I-resolution-stall','I-baseline-stall','I-pi_only-stall','I-resolution-kill'],1)))
    summary.update(cp1_counts=cp1_counts,cp2_counts=cp2_counts)
    receiver_ok=state['receiver']['invalid']==0 and state['receiver']['unexpected_source']==0 and state['receiver']['storage_drops']==0 and state['receiver']['storage_error'] is None
    exits=summary['telemetry_exit_codes']
    expected_cp1=(30 if paired else 4)
    expected_cp2=(0 if cp1_only else (31 if paired else 9))
    exits_ok=len(exits)==expected_cp1+expected_cp2 and all(v=='0' for v in exits.values())
    summary['cp2_requested']=not cp1_only
    summary['verdict']='PASS' if checked.returncode==0 and aligned['verdict']=='PASS' and len(cp1)==expected_cp1 and cp1_counts==expected_cp1_counts and cp2_counts==expected_cp2_counts and all(x['verdict']=='PASS' for x in cp1) and summary['native_p3_exit']=='0' and receiver_ok and exits_ok and summary['application_sources']==['APPLICATION'] else 'FAIL'
    (out/'summary.json').write_text(json.dumps(summary,indent=2)+'\n')
    print('Final:',summary['verdict'],'pump alignment:',aligned['verdict'],'CP1:',[x['verdict'] for x in cp1],flush=True)
    if summary['verdict']!='PASS':raise SystemExit(1)
finally:
    if proc.poll() is None:proc.kill();proc.wait(timeout=5)
    if not console.closed:console.close()
    app.close()
