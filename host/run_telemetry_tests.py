"""Deploy real P3 telemetry, capture UDP, exercise outages, replay and local GenAI."""
import argparse
import csv
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tarfile
import time
import urllib.request
from telemetry_dashboard import Dashboard
from telemetry_store import TelemetryStore
from genai_analysis import analyze, build_facts

ROOT = Path(__file__).resolve().parent.parent


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target",default="192.168.56.101")
    parser.add_argument("--host")
    parser.add_argument("--udp-port",type=int,default=43143)
    parser.add_argument("--with-genai",action="store_true")
    parser.add_argument("--sdp",type=Path,default=Path.home()/"qnx800")
    args=parser.parse_args()
    target=str(ipaddress.IPv4Address(args.target))
    if args.host:
        host=str(ipaddress.IPv4Address(args.host))
    else:
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as route:
            route.connect((target,8000));host=route.getsockname()[0]
    if not 1<=args.udp_port<=65535:parser.error("invalid UDP port")
    stamp=str(time.time_ns());stage=ROOT/"build"/("p3-telemetry-"+stamp)
    evidence=ROOT/"evidence/summary"/("p3-telemetry-"+stamp)
    remote="/tmp/irrigation-udp-"+stamp;archive="/dev/shmem/irrigation-udp-"+stamp+".tar"
    stage.mkdir(parents=True);evidence.mkdir(parents=True)
    sdk=args.sdp.resolve();qnx_host=sdk/"host/win64/x86_64";tools=qnx_host/"usr/bin"
    env=dict(os.environ,QNX_HOST=qnx_host.as_posix(),QNX_TARGET=(sdk/"target/qnx").as_posix())
    env["PATH"]=str(tools)+os.pathsep+env.get("PATH","")
    make=shutil.which("mingw32-make") or shutil.which("make")
    result=subprocess.run([make,"all","QNX_CFLAGS=-Vgcc_ntox86_64 -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -O2 -g -Iinclude -D_QNX_SOURCE"],cwd=ROOT,env=env,capture_output=True,text=True)
    (evidence/"build-console.txt").write_text(result.stdout+result.stderr)
    if result.returncode:raise RuntimeError("QNX build failed")
    subprocess.run([sys.executable,str(ROOT/"host/generate_role_keys.py"),str(stage/"keys")],check=True)
    config=(ROOT/"config/experiment.conf").read_text()
    replacements={"host_addr":host,"host_port":str(args.udp_port),"role_key_dir":remote+"/keys","run_duration_ms":"12000"}
    config="\n".join(key+"="+replacements[key] if (key:=line.split("=",1)[0]) in replacements else line for line in config.splitlines())+"\n"
    (stage/"telemetry.conf").write_text(config,newline="\n")
    nonce=time.time_ns();run_a=f"{nonce}-udp-a";run_b=f"{nonce+1}-udp-b"
    script=r'''#!/bin/sh
set -u
cd "$(dirname "$0")" || exit 2
umask 077
export LD_LIBRARY_PATH="$PWD/lib:/proc/boot:/lib:/usr/lib:/system/lib"
export IRR_TELEMETRY_SOURCE=COMPONENT_TEST
mkdir -p results
uname -a > results/target-info.txt
id >> results/target-info.txt
pidin info >> results/target-info.txt
phase() {
    label="$1"
    run_id="$2"
    ./bin/telemetry_genai_client --config "$PWD/telemetry.conf" --run-id "$run_id" --mode resolution > "results/telemetry-${label}.txt" 2>&1 &
    telemetry_pid=$!
    sleep 1
    ./bin/ipc_security_broker --config "$PWD/telemetry.conf" --run-id "$run_id" --mode resolution > "results/broker-${label}.txt" 2>&1 &
    broker_pid=$!
    ./bin/p3_telemetry_fixture --config "$PWD/telemetry.conf" --run-id "$run_id" --mode resolution > "results/fixture-${label}.txt" 2>&1 &
    fixture_pid=$!
    trap 'kill -TERM "$telemetry_pid" "$fixture_pid" "$broker_pid" 2>/dev/null; wait' EXIT HUP INT TERM
    sleep 4
    pidin ar > "results/processes-${label}.txt"
    pidin -p "$telemetry_pid" threads > "results/threads-${label}.txt"
    if [ "$label" = a ]; then
        sleep 3
        kill -TERM "$broker_pid"
        wait "$broker_pid"
        printf '%s\n' "$?" > "results/broker-${label}-exit.txt"
        wait "$telemetry_pid"
        printf '%s\n' "$?" > "results/telemetry-${label}-exit.txt"
        kill -TERM "$fixture_pid" 2>/dev/null
        wait "$fixture_pid"
        printf '%s\n' "$?" > "results/fixture-${label}-exit.txt"
    else
        sleep 2
        kill -TERM "$telemetry_pid" "$fixture_pid"
        wait "$telemetry_pid"
        printf '%s\n' "$?" > "results/telemetry-${label}-exit.txt"
        wait "$fixture_pid"
        printf '%s\n' "$?" > "results/fixture-${label}-exit.txt"
        kill -TERM "$broker_pid"
        wait "$broker_pid"
        printf '%s\n' "$?" > "results/broker-${label}-exit.txt"
    fi
    trap - EXIT HUP INT TERM
}
phase a @RUN_A@
phase b @RUN_B@
pidin ar > results/processes-after.txt
tar -cf @ARCHIVE@ results evidence telemetry.conf || exit 3
'''.replace("@RUN_A@",run_a).replace("@RUN_B@",run_b).replace("@ARCHIVE@",archive)
    (stage/"run.sh").write_text(script,newline="\n")
    (stage/"prepare.sh").write_text(f"mkdir -p {remote}/bin {remote}/keys {remote}/lib\n",newline="\n")
    bootstrap=f'''#!/bin/sh
set -e
cd {remote}
chmod 700 bin/* keys
chmod 600 keys/*.key
chown -R 1000:1000 {remote}
su qnxuser -c '/proc/boot/ksh {remote}/run.sh'
'''
    (stage/"bootstrap.sh").write_text(bootstrap,newline="\n")
    def local(p):return '"'+Path(p).relative_to(ROOT).as_posix()+'"'
    commands=["set pagination off","set confirm off","set nto-timeout 10",f"target qnx {target}:8000","set upload-sets-exec off",
        f"upload {local(stage/'prepare.sh')} {remote}-prepare.sh","set nto-inherit-env 1","set nto-executable /proc/boot/ksh",
        "handle SIGCHLD nostop noprint pass",f"run {remote}-prepare.sh"]
    binaries=["ipc_security_broker","telemetry_genai_client","p3_telemetry_fixture"]
    uploads=[(ROOT/"build/qnx"/name,"bin/"+name) for name in binaries]
    uploads += [(stage/name,name) for name in ["run.sh","bootstrap.sh","telemetry.conf"]]
    uploads += [(stage/"keys"/name,"keys/"+name) for name in ["edge.key","telemetry.key","test.key"]]
    for src,dest in uploads:commands.append(f"upload {local(src)} {remote}/{dest}")
    for src in [sdk/"target/qnx/x86_64/usr/lib/libcrypto.so.3",sdk/"target/qnx/x86_64/lib/libsocket.so.4"]:
        commands.append(f'upload "{src.as_posix()}" {remote}/lib/{src.name}')
    commands += [f"run {remote}/bootstrap.sh",f"download {archive} {local(stage/'evidence.tar')}","disconnect"]
    (stage/"deploy.gdb").write_text("\n".join(commands)+"\n",newline="\n")
    comparison=ROOT/"evidence/summary/p3-native-1796399244203901400/contention-summary.json"
    app=Dashboard(evidence/"host",host,args.udp_port,0,allowed_source=target,comparison=comparison).start()
    checks=[];actions=[];first=None;paused=None;resumed=False;started=time.monotonic()
    console=(evidence/"gdb-console.txt").open("w",encoding="utf-8")
    process=subprocess.Popen([str(tools/"ntox86_64-gdb.exe"),"-q","-nx","-batch","-x",str(stage/"deploy.gdb")],
        cwd=ROOT,env=env,stdout=console,stderr=subprocess.STDOUT)
    print("Capturing real QNX UDP at",host,args.udp_port,"dashboard",app.url,flush=True)
    try:
        while process.poll() is None:
            now=time.monotonic()
            if app.store.received and first is None:first=now
            if first and paused is None and now-first>=2.2:
                app.pause_udp();paused=now
                actions.append(dict(action="receiver_paused",host_mono_ns=time.monotonic_ns()))
            if paused and not resumed and now-paused>=1.3:
                app.resume_udp();resumed=True
                actions.append(dict(action="receiver_resumed",host_mono_ns=time.monotonic_ns()))
            if now-started>90:
                process.kill();raise TimeoutError("QNX telemetry deployment exceeded 90 seconds")
            time.sleep(.05)
        console.close()
        if process.returncode or not (stage/"evidence.tar").is_file():raise RuntimeError("QNX deploy/collection failed; see gdb-console.txt")
        with tarfile.open(stage/"evidence.tar") as package:
            for item in package.getmembers():
                if not (evidence/item.name).resolve().is_relative_to(evidence.resolve()):raise ValueError("unsafe target archive member")
            package.extractall(evidence,filter="data")
        state=app.store.state()
        with urllib.request.urlopen(app.url+"/api/state",timeout=3) as response:api=json.load(response)
        (evidence/"host/state.json").write_text(json.dumps(state,indent=2)+"\n")
        (evidence/"host/actions.json").write_text(json.dumps(actions,indent=2)+"\n")
        records=[json.loads(line) for line in (evidence/"host/capture.jsonl").read_text().splitlines()]
        a=[r["packet"] for r in records if r["packet"]["run_id"]==run_a]
        b=[r["packet"] for r in records if r["packet"]["run_id"]==run_b]
        def check(id,expected,observed,passed):checks.append(dict(id=id,expected=expected,observed=observed,verdict="PASS" if passed else "FAIL"))
        exits={p.name:p.read_text().strip() for p in (evidence/"results").glob("*-exit.txt")}
        check("P3-09-NATIVE","six clean native process exits",exits,len(exits)==6 and all(v=="0" for v in exits.values()))
        check("P3-09-UDP","actual QNX UDP packets from both run nonces",dict(phase_a=len(a),phase_b=len(b)),len(a)>=8 and len(b)>=6)
        check("P3-09-SOURCE","all scripted test inputs explicitly labeled",len(records),bool(records) and all(r["packet"]["event"]["source"]=="COMPONENT_TEST" for r in records))
        check("P3-09-EVENT","registered pulse triggers authenticated query",sum(p["event"]["kind"]=="EVENT" for p in a+b),any(p["event"]["kind"]=="EVENT" for p in a+b))
        aview=next((r for r in state["runs"] if r["run_id"]==run_a),{})
        gaps=aview.get("sequence_gaps",0)
        check("T20-HOST-OUTAGE","receiver rebinds and reports actual sequence gaps",dict(actions=len(actions),gaps=gaps),resumed and gaps>0)
        successful=[i for i,p in enumerate(a) if p["event"]["snapshot_rc"]==0 and p["sensor"] is not None]
        unavailable=[p for p in a[(successful[0]+1 if successful else len(a)):] if p["event"]["snapshot_rc"] and p["sensor"] is None and p["pump"] is None]
        check("P3-09-BROKER-OUTAGE","after valid snapshots, broker death yields unknown data without hanging",len(unavailable),bool(successful) and len(unavailable)>=2)
        check("P3-09-STALE","stale/latch reports and fresh values are forwarded",sorted({p["pump"]["state"] for p in a+b if p["pump"] is not None}),
              any(p["event"]["sensor_stale"] and p["pump"] and p["pump"]["state"]==2 for p in a+b) and any(p["sensor"] and not p["event"]["sensor_stale"] for p in a+b))
        check("P3-10-API","dashboard serves captured run IDs",[r["run_id"] for r in api["runs"]],{r["run_id"] for r in api["runs"]}=={run_a,run_b})
        replay=TelemetryStore(feed_mode="REPLAY");replay.replay(evidence/"host/capture.jsonl")
        rv=replay.state()
        check("P3-10-REPLAY","replay preserves packets and labels REPLAY",dict(feed_mode=rv["feed_mode"],received=rv["receiver"]["received"]),
              rv["feed_mode"]=="REPLAY" and rv["receiver"]["received"]==len(records) and all(r["connection"]=="REPLAY" for r in rv["runs"]))
        if args.with_genai and b:
            facts=build_facts(state,run_b,app.comparison)
            result=analyze(facts,evidence/"genai")
            result["run_id"]=run_b
            (evidence/"genai/analysis.json").write_text(json.dumps(result,indent=2)+"\n")
            model_manifest=ROOT/"build/local-model/manifest.json"
            if model_manifest.is_file():(evidence/"genai/local-model.json").write_bytes(model_manifest.read_bytes())
            check("T22-GENAI","real configured model response retained with claim-review status",dict(status=result["status"],review_status=result["review_status"],issues=result["issues"]),result["status"]=="COMPLETED")
        source_files=[str(p.relative_to(ROOT)).replace('\\','/') for base in ["src/telemetry","host","tests/p3"] for p in (ROOT/base).rglob('*') if p.is_file() and p.suffix in {'.c','.h','.py','.html','.css','.js'}]
        manifest=dict(base_commit=subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip(),target=target,host=host,
            udp_port=args.udp_port,application_uid=1000,run_ids=[run_a,run_b],source_label="COMPONENT_TEST",
            source_sha256={p:hashlib.sha256((ROOT/p).read_bytes()).hexdigest() for p in ["Makefile",*source_files]},
            binary_sha256={name:hashlib.sha256((ROOT/'build/qnx'/name).read_bytes()).hexdigest() for name in binaries})
        (evidence/"manifest.json").write_text(json.dumps(manifest,indent=2)+"\n")
        summary=dict(scope="P3 telemetry/host component test; scripted EDGE inputs, not P1/P2 safety acceptance",checks=checks,
            verdict="FAIL" if any(c["verdict"]=="FAIL" for c in checks) else "PASS")
        (evidence/"summary.json").write_text(json.dumps(summary,indent=2)+"\n")
        print(json.dumps(summary,indent=2),flush=True)
        print("Evidence:",evidence,flush=True)
        if summary["verdict"]!="PASS":raise RuntimeError("Native telemetry/host checks failed; actual evidence retained")
        # Exact per-invocation temporary deployment only; evidence is already local.
        assert remote.startswith('/tmp/irrigation-udp-') and remote.rsplit('-',1)[1].isdigit()
        cleanup=stage/'cleanup.sh';cleanup.write_text(f'rm -rf {remote}\nrm -f {remote}-prepare.sh {archive}\n',newline='\n')
        cleanup_remote='/dev/shmem/irrigation-udp-cleanup-'+stamp+'.sh'
        clean=['set pagination off','set confirm off',f'target qnx {target}:8000','set upload-sets-exec off',f'upload {local(cleanup)} {cleanup_remote}',
            'set nto-inherit-env 1','set nto-executable /proc/boot/ksh','handle SIGCHLD nostop noprint pass',f'run {cleanup_remote}','disconnect']
        (stage/'cleanup.gdb').write_text('\n'.join(clean)+'\n',newline='\n')
        cleaned=subprocess.run([str(tools/'ntox86_64-gdb.exe'),'-q','-nx','-batch','-x',str(stage/'cleanup.gdb')],cwd=ROOT,env=env,capture_output=True,text=True,timeout=30)
        (evidence/'cleanup-console.txt').write_text(cleaned.stdout+cleaned.stderr)
        if cleaned.returncode:raise RuntimeError('Target cleanup failed')
    finally:
        if process.poll() is None:process.kill();process.wait(timeout=5)
        if not console.closed:console.close()
        app.close()


if __name__=="__main__":main()
