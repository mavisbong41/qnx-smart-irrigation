#!/bin/sh
# Integrated P1+P2+P3 run on the QNX target (P2-09). Run ON the target from a
# directory holding bin/{ipc_security_broker,irrigation_edge,m4_load,
# telemetry_genai_client}, lib/{libcrypto.so.3,libsocket.so.4} and experiment.conf:
#
#   sh run_integrated.sh [TRIALS] [CASE...]
#
# Every trial is a fresh set of real processes with its own run id:
#   ipc_security_broker (P3, prio 26)  <- started first
#   irrigation_edge     (P1 sensor + P2 control + P3 EDGE client)
#   m4_load             (P2 test driver: FAULT_ACK, M4 burn, broker SIGSTOP/KILL)
# The moisture dropout comes from P1's own sensor schedule (fault_after_ms);
# no test double is linked anywhere. The independent telemetry process publishes
# authenticated snapshots over UDP; start the host receiver before this script.
# This CP2 suite uses m4_load, so CP1's exclusive test-channel owner is disabled.
#
# Config: experiment.conf unchanged except role_key_dir (per-run private keys,
# made here from /dev/urandom, mode 600, deleted at exit, never copied off) and,
# for the broker only, run_duration_ms (it must outlive the edge; it is stopped
# with SIGTERM after the trial). Each process has an external cutoff.
# Outputs: evidence/<run-id>/ per trial, i-console.txt. The verdict is computed
# on the host by scripts/integrated_check.py from the raw logs.
set -u
TRIALS=${1:-10}
[ $# -gt 0 ] && shift
ONLY=" ${*:-} "
HERE=$(pwd)
export LD_LIBRARY_PATH="$HERE/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
unset IRR_CP1_HARNESS IRR_TELEMETRY_SOURCE

KEYS="$HERE/keys"
rm -rf "$KEYS"
mkdir -m 700 "$KEYS" || exit 3
trap 'rm -rf "$KEYS"' EXIT INT TERM

sed -e "s#^role_key_dir=.*#role_key_dir=$KEYS#" experiment.conf > i.conf || exit 3
sed -e "s#^run_duration_ms=.*#run_duration_ms=600000#" i.conf > i-broker.conf || exit 3
DUR_MS=$(sed -n 's/^run_duration_ms=//p' i.conf)
CUT_S=$(( (DUR_MS + 999) / 1000 + 8 ))

alive() { kill -0 "$1" 2>/dev/null; }
# wait for pid $1 at most $2 s, then SIGTERM, then SIGKILL; exit code in $RC
reap() {
    n=0
    while alive "$1" && [ $n -lt "$2" ]; do sleep 1; n=$((n + 1)); done
    if alive "$1"; then
        echo "CUTOFF pid=$1 after $2 s" >> "$3/cutoff.txt"
        kill -TERM "$1" 2>/dev/null; sleep 2
        alive "$1" && kill -KILL "$1" 2>/dev/null
    fi
    wait "$1"
    RC=$?
}

: > i-console.txt
# case:mode:inject:hold_ms
for spec in I-normal:normal:-:0 \
            I-resolution:resolution:none:0 I-ipc_only:ipc_only:none:0 \
            I-baseline:baseline:none:0 I-pi_only:pi_only:none:0 \
            I-resolution-stall:resolution:stop:500 I-baseline-stall:baseline:stop:500 \
            I-pi_only-stall:pi_only:stop:500 I-resolution-kill:resolution:kill:0; do
    case_id=${spec%%:*}; rest=${spec#*:}
    mode=${rest%%:*}; rest=${rest#*:}
    inj=${rest%%:*}; hold=${rest#*:}
    if [ "$ONLY" != "  " ]; then
        case "$ONLY" in *" $case_id "*) ;; *) continue ;; esac
    fi
    t=1
    while [ $t -le "$TRIALS" ]; do
        for k in edge telemetry test; do
            dd if=/dev/urandom of="$KEYS/$k.key" bs=32 count=1 2>/dev/null || exit 3
            chmod 600 "$KEYS/$k.key"
        done
        tt=$(printf %02d $t)
        run_id="$(date +%s)$$-${case_id}-t${tt}"
        dir="$HERE/evidence/$run_id"
        mkdir -p "$dir"
        echo "case=$case_id mode=$mode inject=$inj hold_ms=$hold trial=$tt" > "$dir/case.txt"
        A="--run-id $run_id --mode $mode --evidence-dir $dir"
        ./bin/ipc_security_broker --config i-broker.conf $A > "$dir/broker.stdout" 2>&1 &
        bpid=$!
        sleep 1
        if ! alive $bpid; then
            echo "$case_id t$tt broker did not start" | tee -a i-console.txt
            t=$((t + 1)); continue
        fi
        lpid=""
        if [ "$inj" != "-" ]; then
            ./bin/m4_load --config i.conf $A --inject "$inj" --broker-pid $bpid \
                --hold-ms "$hold" > "$dir/m4load.stdout" 2>&1 &
            lpid=$!
            sleep 1
        fi
        ./bin/irrigation_edge --config i.conf $A > "$dir/edge.stdout" 2>&1 &
        epid=$!
        ./bin/telemetry_genai_client --config i.conf $A > "$dir/telemetry.stdout" 2>&1 &
        tpid=$!
        echo "broker=$bpid edge=$epid telemetry=$tpid m4load=${lpid:--}" > "$dir/pids.txt"
        sleep 3
        pidin -p $epid > "$dir/pidin-edge.txt" 2>&1
        pidin -p $tpid threads > "$dir/pidin-telemetry.txt" 2>&1
        reap $epid $CUT_S "$dir"; erc=$RC
        reap $tpid 5 "$dir"; trc=$RC
        printf '%s\n' "$trc" > "$dir/telemetry-exit.txt"
        lrc=-
        if [ -n "$lpid" ]; then reap $lpid 5 "$dir"; lrc=$RC; fi
        kill -CONT $bpid 2>/dev/null
        kill -TERM $bpid 2>/dev/null
        reap $bpid 5 "$dir"; brc=$RC
        echo "$case_id t$tt run_id=$run_id edge_rc=$erc m4load_rc=$lrc broker_rc=$brc" | tee -a i-console.txt
        t=$((t + 1))
    done
done
