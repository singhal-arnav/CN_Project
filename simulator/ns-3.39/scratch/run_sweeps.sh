#!/usr/bin/env bash
# run_sweeps.sh
# Runs the unified ns-3 simulation across varying sender counts and deadlines,
# collecting all results into a single CSV for the plotter to consume.
#
# Usage:
#   bash run_sweeps.sh [ns3_root]
#
# If ns3_root is not given, the script looks for it at ~/ns-3-dev and ~/ns3.
#
# The CSV is written to results/sweep_results.csv.
# Run plot_results.py afterwards to generate the figures.

set -e

NS3_ROOT="${1:-}"

if [ -z "$NS3_ROOT" ]; then
    for candidate in "$HOME/ns-3-dev" "$HOME/ns3" "$HOME/ns-allinone-3.40/ns-3.40" "$HOME/ns-allinone-3.39/ns-3.39"; do
        if [ -d "$candidate" ]; then
            NS3_ROOT="$candidate"
            break
        fi
    done
fi

if [ -z "$NS3_ROOT" ] || [ ! -d "$NS3_ROOT" ]; then
    echo "ERROR: Could not find ns-3 root. Pass it as an argument: bash run_sweeps.sh ~/ns-3-dev"
    exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
RESULTS_DIR="$SCRIPT_DIR/results"
CSV="$RESULTS_DIR/sweep_results.csv"
SIM_NAME="unified-incast-sim"
SIM_SRC="$SCRIPT_DIR/$SIM_NAME.cc"

mkdir -p "$RESULTS_DIR"
rm -f "$CSV"

echo "ns-3 root   : $NS3_ROOT"
echo "Results CSV : $CSV"
echo ""

cp "$SIM_SRC" "$NS3_ROOT/scratch/$SIM_NAME.cc"

echo "Building..."
cd "$NS3_ROOT"
./ns3 build scratch/$SIM_NAME 2>&1 | tail -5
echo "Build done."
echo ""

PROTOCOLS="dctcp d2tcp sdnd2tcp sdnd2tcpmod"

# Experiment 1: vary number of senders (fixed deadline = 200ms)
SENDER_COUNTS="2 4 6 8 10 14 18 24 30"
FIXED_DEADLINE=200.0

echo "=== Experiment 1: Varying sender count (deadline=${FIXED_DEADLINE}ms) ==="
for N in $SENDER_COUNTS; do
    for PROTO in $PROTOCOLS; do
        echo "  proto=$PROTO  nSenders=$N"
        ./ns3 run "scratch/$SIM_NAME \
            --mode=$PROTO \
            --nSenders=$N \
            --deadline=$FIXED_DEADLINE \
            --simTime=2.0 \
            --csvOut=$CSV" \
            2>/dev/null
    done
done
echo ""

# Experiment 2: vary deadline (fixed senders = 20)
DEADLINES="50 100 150 200 300 500"
FIXED_SENDERS=20

echo "=== Experiment 2: Varying deadline (nSenders=${FIXED_SENDERS}) ==="
for D in $DEADLINES; do
    for PROTO in $PROTOCOLS; do
        echo "  proto=$PROTO  deadline=${D}ms"
        ./ns3 run "scratch/$SIM_NAME \
            --mode=$PROTO \
            --nSenders=$FIXED_SENDERS \
            --deadline=$D \
            --simTime=2.0 \
            --csvOut=$CSV" \
            2>/dev/null
    done
done
echo ""

# Experiment 3: vary ECN threshold K (fixed senders = 20, deadline = 200ms)
ECN_THRESHOLDS="5 10 20 30 50"

echo "=== Experiment 3: Varying ECN threshold K (nSenders=${FIXED_SENDERS}, deadline=${FIXED_DEADLINE}ms) ==="
for K in $ECN_THRESHOLDS; do
    for PROTO in $PROTOCOLS; do
        echo "  proto=$PROTO  K=$K"
        ./ns3 run "scratch/$SIM_NAME \
            --mode=$PROTO \
            --nSenders=$FIXED_SENDERS \
            --deadline=$FIXED_DEADLINE \
            --ecnThreshold=$K \
            --simTime=2.0 \
            --csvOut=${RESULTS_DIR}/ecn_sweep.csv" \
            2>/dev/null
    done
done
echo ""

echo "All sweeps done. Results in $RESULTS_DIR/"
echo "Run:  python3 plot_results.py  to generate figures."
