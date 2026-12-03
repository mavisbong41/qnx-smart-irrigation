#!/bin/sh
# Target-side experiment runner (P2-09). Run ON the QNX target.
#
#   sh run_experiment.sh MODE NAME [--trace] [--bin DIR] [--config FILE] [--out DIR]
#
# MODE: normal | baseline | pi_only | ipc_only | resolution
# Starts broker -> edge -> telemetry/harness with identical config and run id,
# enforces a finite external cutoff (a hung baseline is killed and recorded,
# never silently dropped), snapshots pidin, and optionally captures a kernel
# trace with tracelogger (requires the instrumented kernel; verify options at G0).
# Nothing here fabricates results: every output file comes from the processes
# or from QNX tools.
set -u

if [ $# -lt 2 ]; then
    echo "usage: $0 MODE NAME [--trace] [--bin DIR] [--config FILE] [--out DIR]" >&2
    exit 2
fi
MODE=$1; NAME=$2; shift 2
BIN=./bin; CONF=./experiment.conf; OUT=./evidence; TRACE=0
while [ $# -gt 0 ]; do
    case "$1" in
        --trace) TRACE=1 ;;
        --bin) BIN=$2; shift ;;
        --config) CONF=$2; shift ;;
        --out) OUT=$2; shift ;;
        *) echo "unknown option $1" >&2; exit 2 ;;
    esac
    shift
done
case "$MODE" in normal|baseline|pi_only|ipc_only|resolution) ;; *) echo "bad mode $MODE" >&2; exit 2 ;; esac

NONCE="$(date +%s)$$"
RUN_ID="${NONCE}-${MODE}-${NAME}"
DIR="$OUT/$RUN_ID"
mkdir -p "$DIR" || exit 3
cp "$CONF" "$DIR/config.conf" || exit 3
DUR_MS=$(sed -n 's/^run_duration_ms=//p' "$DIR/config.conf")
[ -n "$DUR_MS" ] || { echo "run_duration_ms missing" >&2; exit 3; }
DUR_S=$(( (DUR_MS + 999) / 1000 ))
CUTOFF_S=$(( DUR_S + 5 ))

{
    echo "# target-info for $RUN_ID"
    echo "## uname -a"; uname -a
    echo "## pidin info"; pidin info
    echo "## binaries"; ls -l "$BIN"
} > "$DIR/target-info.txt" 2>&1

ARGS="--config $DIR/config.conf --run-id $RUN_ID --mode $MODE --evidence-dir $DIR"
START_UTC=$(date -u +%Y-%m-%dT%H:%M:%SZ)

TRACE_PID=""
if [ "$TRACE" -eq 1 ]; then
    tracelogger -s $(( DUR_S + 3 )) -f "$DIR/trace.kev" > "$DIR/tracelogger.log" 2>&1 &
    TRACE_PID=$!
    sleep 1
fi

"$BIN/ipc_security_broker" $ARGS > "$DIR/broker.stdout" 2>&1 &
BPID=$!
sleep 1
"$BIN/irrigation_edge" $ARGS > "$DIR/edge.stdout" 2>&1 &
EPID=$!
sleep 1
"$BIN/telemetry_genai_client" $ARGS > "$DIR/telemetry.stdout" 2>&1 &
TPID=$!
echo "pids broker=$BPID edge=$EPID telemetry=$TPID" > "$DIR/pids.txt"

sleep 2
pidin > "$DIR/pidin-mid.txt" 2>&1

alive() { kill -0 "$1" 2>/dev/null; }
ELAPSED=4
while [ $ELAPSED -lt $CUTOFF_S ]; do
    if ! alive $EPID && ! alive $TPID && ! alive $BPID; then break; fi
    sleep 1
    ELAPSED=$(( ELAPSED + 1 ))
done

CUTOFF=""
for P in $TPID $EPID $BPID; do
    if alive $P; then
        CUTOFF="$CUTOFF $P"
        echo "HARNESS_CUTOFF pid=$P after ${CUTOFF_S}s (SIGTERM)" >> "$DIR/cutoff.txt"
        kill -TERM $P 2>/dev/null
    fi
done
if [ -n "$CUTOFF" ]; then
    sleep 2
    for P in $CUTOFF; do
        if alive $P; then
            echo "HARNESS_CUTOFF pid=$P still alive (SIGKILL)" >> "$DIR/cutoff.txt"
            kill -KILL $P 2>/dev/null
        fi
    done
fi
wait $BPID; BRC=$?
wait $EPID; ERC=$?
wait $TPID; TRC=$?
if [ -n "$TRACE_PID" ]; then wait $TRACE_PID; fi
END_UTC=$(date -u +%Y-%m-%dT%H:%M:%SZ)
CKSUM=$(cksum "$DIR/config.conf" | awk '{print $1}')
HAS_TRACE=false; [ -s "$DIR/trace.kev" ] && HAS_TRACE=true
HAD_CUTOFF=false; [ -n "$CUTOFF" ] && HAD_CUTOFF=true

cat > "$DIR/manifest-target.json" <<JSON
{
  "run_id": "$RUN_ID",
  "mode": "$MODE",
  "name": "$NAME",
  "nonce": "$NONCE",
  "start_utc": "$START_UTC",
  "end_utc": "$END_UTC",
  "config_cksum": "$CKSUM",
  "exit_codes": {"broker": $BRC, "edge": $ERC, "telemetry": $TRC},
  "harness_cutoff": $HAD_CUTOFF,
  "trace_captured": $HAS_TRACE
}
JSON
echo "$RUN_ID"
