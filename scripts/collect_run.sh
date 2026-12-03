#!/usr/bin/env bash
# Host-side: copy one run's evidence from the target, record the exact commit,
# then derive summary.json from the raw logs.
#   scripts/collect_run.sh USER@TARGET RUN_ID [REMOTE_EVIDENCE_DIR]
set -euo pipefail
TARGET=$1; RUN_ID=$2; REMOTE=${3:-/data/irrigation/evidence}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$ROOT/evidence"
scp -r "$TARGET:$REMOTE/$RUN_ID" "$ROOT/evidence/"
DIR="$ROOT/evidence/$RUN_ID"
COMMIT=$(git -C "$ROOT" rev-parse HEAD)
DIRTY=$(git -C "$ROOT" status --porcelain | grep -c . || true)
cat > "$DIR/manifest-host.json" <<JSON
{"commit": "$COMMIT", "worktree_dirty_files": $DIRTY, "collected_utc": "$(date -u +%Y-%m-%dT%H:%M:%SZ)"}
JSON
PY=${PYTHON:-python3}
"$PY" "$ROOT/scripts/analyze_run.py" "$DIR"
