#!/bin/sh
# Run the P2 B-* control component cases against P3's real broker. ON the QNX
# target, from a directory holding bin/{ipc_security_broker,p2_control_tests},
# lib/libcrypto.so.3 (from the SDP) and experiment.conf:
#
#   sh run_broker_cases.sh [TRIALS] [CASE...]
#
# With CASE arguments only those B-* cases run (e.g. under tracelogger).
#
# For every case a fresh broker is started in the case's mode with a new run
# id, so no replay watermark or report history leaks between cases. Private
# role keys are made here from /dev/urandom (mode 600, removed at the end) and
# are never copied off the target. The config copy only changes role_key_dir
# (the shared /data/irrigation/keys is not writable by qnxuser) and
# run_duration_ms (the broker must outlive the case); every timing parameter
# is the shared experiment.conf. Outputs: evidence/<run-id>/..., broker
# stdout/stderr, b-results.csv and b-console.txt.
set -u
TRIALS=${1:-20}
[ $# -gt 0 ] && shift
ONLY=" $* "
HERE=$(pwd)
export LD_LIBRARY_PATH="$HERE/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

KEYS="$HERE/keys"
rm -rf "$KEYS"
mkdir -m 700 "$KEYS" || exit 3
for k in edge telemetry test; do
    dd if=/dev/urandom of="$KEYS/$k.key" bs=32 count=1 2>/dev/null || exit 3
    chmod 600 "$KEYS/$k.key"
done
trap 'rm -rf "$KEYS"' EXIT INT TERM

sed -e "s#^role_key_dir=.*#role_key_dir=$KEYS#" \
    -e "s#^run_duration_ms=.*#run_duration_ms=600000#" experiment.conf > b.conf || exit 3

echo "suite,id,name,verdict,observed" > b-results.csv
: > b-console.txt
fail=0
for spec in B-resolution:resolution B-baseline:baseline B-pi_only:pi_only \
            B-resolution-stall:resolution B-ipc_only-stall:ipc_only \
            B-baseline-stall:baseline B-pi_only-stall:pi_only \
            B-resolution-kill:resolution; do
    case_id=${spec%%:*}
    mode=${spec#*:}
    if [ "$ONLY" != "  " ]; then
        case "$ONLY" in *" $case_id "*) ;; *) continue ;; esac
    fi
    run_id="$(date +%s)$$-p2b"
    dir="$HERE/evidence/$run_id"
    mkdir -p "$dir"
    ./bin/ipc_security_broker --config b.conf --run-id "$run_id" --mode "$mode" \
        --evidence-dir "$dir" > "$dir/broker.stdout" 2>&1 &
    bpid=$!
    sleep 1
    if ! kill -0 "$bpid" 2>/dev/null; then
        echo "RESULT,p2ctl,$case_id,FAIL,broker did not start (see $dir/broker.stdout)" | tee -a b-console.txt
        fail=1
        continue
    fi
    ./bin/p2_control_tests --config b.conf --run-id "$run_id" --mode "$mode" \
        --evidence-dir "$dir" --out "$dir/result.csv" --trials "$TRIALS" \
        --only "$case_id" --broker-pid "$bpid" >> b-console.txt 2>&1 &
    tpid=$!
    # external cutoff: a case that hangs is resumed/killed and recorded as FAIL
    ( sleep 300; if kill -0 "$tpid" 2>/dev/null; then
          echo "CUTOFF $case_id after 300 s" >> b-console.txt
          kill -CONT "$bpid" 2>/dev/null; sleep 2; kill -9 "$tpid" 2>/dev/null; fi ) &
    gpid=$!
    wait "$tpid"
    rc=$?
    kill "$gpid" 2>/dev/null
    tail -n +2 "$dir/result.csv" >> b-results.csv 2>/dev/null
    kill -CONT "$bpid" 2>/dev/null
    kill -TERM "$bpid" 2>/dev/null
    wait "$bpid"
    echo "# $case_id mode=$mode run_id=$run_id tests_rc=$rc broker_exit=$?" >> b-console.txt
    [ "$rc" -eq 0 ] || fail=1
done
cat b-console.txt
exit $fail
