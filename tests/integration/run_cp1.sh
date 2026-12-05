#!/bin/sh
# Real P1 dropout + P2 stress inside P3 telemetry; separate from m4_load/CP2.
# Run from the same isolated layout as run_integrated.sh, after that suite has
# stopped. The host receiver must already be listening. Never use in normal mode.
# sh run_cp1.sh [baseline/resolution trials] [pi_only/ipc_only trials] [MODE...]
set -u
MAIN_TRIALS=${1:-1}
AUX_TRIALS=${2:-1}
if [ "$#" -ge 2 ]; then
    shift 2
else
    set --
fi
if [ "$#" -gt 0 ]; then
    SELECTED=" $* "
else
    SELECTED="  "
fi
case "$MAIN_TRIALS:$AUX_TRIALS" in
    *[!0-9:]*|0:*|*:0|*:|:*) echo 'trial counts must be positive integers' >&2; exit 2 ;;
esac
HERE=$(pwd)
export LD_LIBRARY_PATH="$HERE/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
unset IRR_TELEMETRY_SOURCE
mkdir -p keys
chmod 700 keys
trap 'rm -f "$HERE/keys/edge.key" "$HERE/keys/telemetry.key" "$HERE/keys/test.key"' EXIT
sed "s#^role_key_dir=.*#role_key_dir=$HERE/keys#" experiment.conf > cp1.conf
sed 's/^run_duration_ms=.*/run_duration_ms=600000/' cp1.conf > cp1-broker.conf
sed 's/^run_duration_ms=.*/run_duration_ms=8000/' cp1.conf > cp1-telemetry.conf
overall=0
for mode in baseline pi_only ipc_only resolution; do
    if [ "$SELECTED" != "  " ]; then
        case "$SELECTED" in *" $mode "*) ;; *) continue ;; esac
    fi
    case "$mode" in baseline|resolution) trials=$MAIN_TRIALS ;; *) trials=$AUX_TRIALS ;; esac
    trial=1
    while [ "$trial" -le "$trials" ]; do
    for k in edge telemetry test; do
        dd if=/dev/urandom of="keys/$k.key" bs=32 count=1 2>/dev/null || exit 3
        chmod 600 "keys/$k.key"
    done
    # P1 derives FAULT_ACK's trial value from the -tNN suffix. Each fresh
    # broker has one ARM here, so both sides must identify trial 1.
    run="$(date +%s)$$-r$(printf %02d "$trial")-CP1-$mode-t01"
    dir="$HERE/evidence/$run"
    mkdir -p "$dir"
    args="--run-id $run --mode $mode --evidence-dir $dir"
    ./bin/ipc_security_broker --config cp1-broker.conf $args > "$dir/broker.stdout" 2>&1 &
    bpid=$!
    sleep 1
    IRR_CP1_HARNESS=1 ./bin/telemetry_genai_client --config cp1-telemetry.conf $args > "$dir/telemetry.stdout" 2>&1 &
    tpid=$!
    sleep 1
    ./bin/irrigation_edge --config cp1.conf $args > "$dir/edge.stdout" 2>&1 &
    epid=$!
    trap 'kill -TERM "$epid" "$tpid" "$bpid" 2>/dev/null; wait; exit 4' HUP INT TERM
    sleep 3
    pidin -p "$tpid" threads > "$dir/pidin-telemetry.txt" 2>&1
    echo "broker=$bpid edge=$epid telemetry=$tpid" > "$dir/pids.txt"
    n=0
    while kill -0 "$epid" 2>/dev/null && [ $n -lt 12 ]; do sleep 1; n=$((n+1)); done
    if kill -0 "$epid" 2>/dev/null; then kill -TERM "$epid"; sleep 2; kill -KILL "$epid" 2>/dev/null; fi
    wait "$epid"; erc=$?
    n=0
    while kill -0 "$tpid" 2>/dev/null && [ $n -lt 8 ]; do sleep 1; n=$((n+1)); done
    if kill -0 "$tpid" 2>/dev/null; then kill -TERM "$tpid"; sleep 2; kill -KILL "$tpid" 2>/dev/null; fi
    wait "$tpid"; trc=$?
    kill -TERM "$bpid" 2>/dev/null
    n=0
    while kill -0 "$bpid" 2>/dev/null && [ $n -lt 5 ]; do sleep 1; n=$((n+1)); done
    kill -KILL "$bpid" 2>/dev/null
    wait "$bpid"; brc=$?
    printf '%s\n' "$trc" > "$dir/telemetry-exit.txt"
    printf '%s\n' "$erc" > "$dir/edge-exit.txt"
    printf '%s\n' "$brc" > "$dir/broker-exit.txt"
    echo "CP1 $mode trial=$trial edge=$erc telemetry=$trc broker=$brc"
    [ "$erc" = 0 ] && [ "$trc" = 0 ] && [ "$brc" = 0 ] || overall=1
    trap - HUP INT TERM
    trial=$((trial+1))
    done
done
exit "$overall"
