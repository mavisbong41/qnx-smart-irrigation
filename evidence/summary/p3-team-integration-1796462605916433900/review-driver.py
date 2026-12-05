"""One-trial-per-case compatibility review; not the full acceptance campaign."""
import csv, hashlib, json, os, pathlib, shutil, socket, subprocess, sys, tarfile, time

ORIGINAL=pathlib.Path(__file__).resolve().parents[1]
ROOT=ORIGINAL.parent/'qnx-integration-check-20261205'
sys.path.insert(0,str(ROOT/'host'))
from telemetry_dashboard import Dashboard

stamp=str(time.time_ns())
stage=ROOT/'build'/('integration-review-'+stamp)
out=ORIGINAL/'evidence/summary'/('p3-team-integration-'+stamp)
stage.mkdir(parents=True);out.mkdir(parents=True)
remote='/tmp/irrigation-review-'+stamp
archive='/dev/shmem/irrigation-review-'+stamp+'.tar'
sdk=pathlib.Path.home()/'qnx800'; tools=sdk/'host/win64/x86_64/usr/bin'
env=dict(os.environ,QNX_HOST=(sdk/'host/win64/x86_64').as_posix(),QNX_TARGET=(sdk/'target/qnx').as_posix())
env['PATH']=str(tools)+os.pathsep+env.get('PATH','')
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
# Patch a deployment copy of the team's script; never alter team-owned source.
original_script=(ROOT/'tests/integration/run_integrated.sh').read_text()
script=original_script.replace('        ./bin/irrigation_edge --config',
    '        ./bin/telemetry_genai_client --config i.conf $A > "$dir/telemetry.stdout" 2>&1 &\n        tpid=$!\n        ./bin/irrigation_edge --config')
script=script.replace('broker=$bpid edge=$epid m4load=${lpid:--}', 'broker=$bpid edge=$epid telemetry=$tpid m4load=${lpid:--}')
script=script.replace('        reap $epid $CUT_S "$dir"; erc=$RC',
    '        pidin -p $tpid threads > "$dir/pidin-telemetry.txt" 2>&1\n        reap $epid $CUT_S "$dir"; erc=$RC\n        reap $tpid 5 "$dir"; trc=$RC\n        printf "%s\\n" "$trc" > "$dir/telemetry-exit.txt"')
script=script.replace('# P3 placeholder and is not started.', '# Enabled by this isolated compatibility review deployment copy.')
(stage/'run_integrated.sh').write_text(script,newline='\n')
bootstrap=f'''#!/bin/sh
set -u
cd {remote} || exit 2
chmod 700 bin/* keys
chmod 600 keys/*.key
chown -R 1000:1000 {remote}
su qnxuser -c '/proc/boot/ksh {remote}/run.sh'
'''
(stage/'bootstrap.sh').write_text(bootstrap,newline='\n')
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
sh run_integrated.sh 1 > results/run-console.txt 2>&1
rc=$?
printf '%s\\n' "$rc" > results/script-exit.txt
pidin ar > results/processes-after.txt
tar -cf {archive} results evidence i.conf i-broker.conf i-console.txt run_integrated.sh || exit 3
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
binaries=['ipc_security_broker','irrigation_edge','telemetry_genai_client','m4_load']
commands=base+[f'upload {local(stage/"prepare.sh")} {remote}-prepare.sh']+execbase+[f'run {remote}-prepare.sh']
uploads=[(ROOT/'build/qnx'/n,'bin/'+n) for n in binaries]
uploads += [(stage/n,n) for n in ['run_integrated.sh','run.sh','bootstrap.sh','experiment.conf']]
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
        if now-began>180:raise TimeoutError('Review exceeded 180 seconds; native scripts have finite per-process cutoffs')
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
    checked=subprocess.run([sys.executable,str(ROOT/'scripts/integrated_check.py'),str(out/'evidence'),'--csv',str(out/'integrated-trials.csv')],cwd=ROOT,capture_output=True,text=True)
    (out/'integrated-check.txt').write_text(checked.stdout+checked.stderr)
    print(checked.stdout+checked.stderr,flush=True)
    runs=[json.loads(s)['packet'] for s in (out/'host/capture.jsonl').read_text().splitlines()]
    summary={'scope':'compatibility smoke test, one trial per case; full paired counts and CP1 trace acceptance not claimed',
             'integrated_check_rc':checked.returncode,'packets_received':len(runs),'receiver':state['receiver'],
             'telemetry_exit_codes':{p.parent.name:p.read_text().strip() for p in (out/'evidence').glob('*/telemetry-exit.txt')},
             'application_sources':sorted({r['event']['source'] for r in runs}),
             'event_packets':sum(r['event']['kind']=='EVENT' for r in runs),'receiver_outage':actions}
    (out/'summary.json').write_text(json.dumps(summary,indent=2)+'\n')
    sources=[p for d in ['include','src','tests/integration','host'] for p in (ROOT/d).rglob('*') if p.is_file() and p.suffix in {'.c','.h','.py','.sh','.html','.css','.js'}]
    manifest={'p3_head':subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip(),
              'team_main':subprocess.check_output(['git','rev-parse','origin/main'],cwd=ROOT,text=True).strip(),
              'isolated_worktree':str(ROOT),'temporary_merge_only':True,'target':'192.168.56.101','application_uid':1000,
              'source_sha256':{p.relative_to(ROOT).as_posix():hashlib.sha256(p.read_bytes()).hexdigest() for p in [ROOT/'Makefile',*sources]},
              'binary_sha256':{n:hashlib.sha256((ROOT/'build/qnx'/n).read_bytes()).hexdigest() for n in binaries},
              'deployment_script_sha256':hashlib.sha256(script.encode()).hexdigest(),'shared_api_files_changed_by_review':[]}
    (out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
    for n in ['integration-build.txt','host-checks.txt','host-build-unrestricted.txt','gcc-verbose.txt','host-results.txt']:
        if (ROOT/'build'/n).exists():shutil.copy2(ROOT/'build'/n,out/n)
    (out/'merged-Makefile.txt').write_bytes((ROOT/'Makefile').read_bytes())
    print(json.dumps(summary,indent=2),flush=True)
    # Only retire the exact invocation's target deployment, after local collection.
    assert remote.startswith('/tmp/irrigation-review-') and stamp.isdigit()
    (stage/'cleanup.sh').write_text(f'rm -rf {remote}\nrm -f {remote}-prepare.sh {archive} /dev/shmem/irrigation-review-preflight-{stamp}.txt\n',newline='\n')
    cr='/dev/shmem/irrigation-review-cleanup-'+stamp+'.sh'
    run_gdb(base+[f'upload {local(stage/"cleanup.sh")} {cr}']+execbase+[f'run {cr}','disconnect'],'cleanup',30)
    if checked.returncode:raise SystemExit(1)
finally:
    if proc.poll() is None:proc.kill();proc.wait(timeout=5)
    if not console.closed:console.close()
    app.close()
