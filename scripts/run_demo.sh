#!/usr/bin/env bash
# run_demo.sh - the whole pipeline on Linux/macOS: build -> tests -> benchmark -> EVT -> figures.
#
# Usage:
#   scripts/run_demo.sh                                  # about 8 minutes
#   LONG_SECONDS=60 scripts/run_demo.sh                  # quick version
#   PYTHON=.venv/bin/python scripts/run_demo.sh          # an interpreter with numpy, scipy, matplotlib
#   scripts/run_demo.sh 2>&1 | tee results/run_log.txt   # keep the console output next to the results
#
# Three open-loop runs against the same server:
#   dense  : a short run, every request kept (10k consecutive samples that hold only a few stalls)
#   sparse : the SAME rate for longer, 1 request in K kept (10k samples spread over many stalls).
#            The load equals the ground truth's; a lower rate would change the distribution,
#            because the backlog after each pause grows with the rate.
#   long   : the same rate for much longer, every request kept (the ground truth)
set -euo pipefail
cd "$(dirname "$0")/.."

RATE=${RATE:-2000}
DENSE_SECONDS=${DENSE_SECONDS:-5}          # 5 s * 2000 rps   = 10k samples
SPARSE_SECONDS=${SPARSE_SECONDS:-100}      # 100 s * 2000 rps = 200k requests, 1 in 20 kept = 10k samples
SPARSE_EVERY=${SPARSE_EVERY:-20}
LONG_SECONDS=${LONG_SECONDS:-300}          # 300 s * 2000 rps = 600k samples
CLOSED_REQUESTS=${CLOSED_REQUESTS:-30000}
STALL_MODE=${STALL_MODE:-global}           # "request" = each request stalls with probability 1%
STALL_MIN_MS=${STALL_MIN_MS:-100}
STALL_MAX_MS=${STALL_MAX_MS:-500}
GC_INTERVAL_MS=${GC_INTERVAL_MS:-2000}
PORT=${PORT:-8080}
OUTDIR=${OUTDIR:-results}
PYTHON=${PYTHON:-python3}

step() { printf '\n=== %s ===\n' "$1"; }

step "build + unit tests"
make all test PYTHON="$PYTHON"
mkdir -p "$OUTDIR"

./build/dummy_server --port "$PORT" --stall-mode "$STALL_MODE" --stall-min-ms "$STALL_MIN_MS" \
    --stall-max-ms "$STALL_MAX_MS" --gc-interval-ms "$GC_INTERVAL_MS" &
SERVER_PID=$!
trap 'kill "$SERVER_PID" 2>/dev/null || true' EXIT
sleep 0.5

step "closed-loop ($CLOSED_REQUESTS requests)"
./build/closed_loop --port "$PORT" --requests "$CLOSED_REQUESTS" --out "$OUTDIR/closed"

step "open-loop DENSE sample ($RATE rps x $DENSE_SECONDS s)"
./build/open_loop --port "$PORT" --rate "$RATE" --duration-s "$DENSE_SECONDS" --warmup-s 1 \
    --out "$OUTDIR/open_dense" --raw-out "$OUTDIR/open_dense_raw.csv"

step "open-loop SPARSE sample ($RATE rps x $SPARSE_SECONDS s, 1 in $SPARSE_EVERY kept)"
./build/open_loop --port "$PORT" --rate "$RATE" --duration-s "$SPARSE_SECONDS" --warmup-s 1 \
    --out "$OUTDIR/open_sparse" --raw-out "$OUTDIR/open_sparse_raw.csv" --raw-every "$SPARSE_EVERY"

step "open-loop LONG run / ground truth ($RATE rps x $LONG_SECONDS s)"
./build/open_loop --port "$PORT" --rate "$RATE" --duration-s "$LONG_SECONDS" --warmup-s 1 \
    --out "$OUTDIR/open_long" --raw-out "$OUTDIR/open_long_raw.csv" --raw-max $((RATE * LONG_SECONDS + 10000))

kill "$SERVER_PID" 2>/dev/null || true

step "EVT on the sparse sample"
"$PYTHON" analysis/evt_gpd.py "$OUTDIR/open_sparse_raw.csv" --sample-size 10000

step "validation figures"
THEORY=()
if [ "$STALL_MODE" = "global" ]; then THEORY=(--theory "$STALL_MIN_MS,$STALL_MAX_MS,$GC_INTERVAL_MS"); fi
"$PYTHON" analysis/plot_validation.py --closed "$OUTDIR/closed_buckets.csv" --open "$OUTDIR/open_long_buckets.csv" \
    --dense-raw "$OUTDIR/open_dense_raw.csv" --sparse-raw "$OUTDIR/open_sparse_raw.csv" \
    --long-raw "$OUTDIR/open_long_raw.csv" --outdir "$OUTDIR" ${THEORY[@]+"${THEORY[@]}"}
