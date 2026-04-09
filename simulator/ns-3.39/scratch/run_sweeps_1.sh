#!/usr/bin/env bash
# run_sweeps.sh
#
# Runs all evaluation experiments for the SDN-D2TCP research study.
# Results are appended to CSV files in results/.
# After completion, run:  python3 plot_results.py
#
# Usage:
#   bash run_sweeps.sh [ns3_root]       # auto-detect if omitted
#
# Experiment schedule:
#   EXP 1: Sender-count sweep           (incast severity)
#   EXP 2: Deadline sweep               (deadline sensitivity)
#   EXP 3: Network load sweep           (low / medium / high load)
#   EXP 4: ECN threshold K sweep        (ECN tuning sensitivity)
#   EXP 5: Mixed workload               (short + long flows)
#   EXP 6: Baseline point (fixed)       (bar-chart data at N=20, D=200ms, 80% load)
#
# Output files:
#   results/exp1_senders.csv
#   results/exp2_deadline.csv
#   results/exp3_load.csv
#   results/exp4_ecn.csv
#   results/exp5_mixed.csv
#   results/exp6_baseline.csv

set -euo pipefail

# ============================================================
# Locate ns-3 root
# ============================================================
NS3_ROOT="${1:-}"

if [ -z "$NS3_ROOT" ]; then
    for candidate in \
        "$HOME/ns-3-dev" \
        "$HOME/ns3" \
        "$HOME/ns-allinone-3.42/ns-3.42" \
        "$HOME/ns-allinone-3.41/ns-3.41" \
        "$HOME/ns-allinone-3.40/ns-3.40" \
        "$HOME/ns-allinone-3.39/ns-3.39"; do
        if [ -d "$candidate" ]; then
            NS3_ROOT="$candidate"
            break
        fi
    done
fi

if [ -z "$NS3_ROOT" ] || [ ! -d "$NS3_ROOT" ]; then
    echo "ERROR: ns-3 root not found."
    echo "Pass it explicitly:  bash run_sweeps.sh ~/ns-3-dev"
    exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
RESULTS_DIR="$SCRIPT_DIR/results"
SIM_NAME="incast-sim"

mkdir -p "$RESULTS_DIR"

# Clear old results so headers are re-written cleanly
rm -f "$RESULTS_DIR"/exp*.csv

echo "================================================"
echo "  SDN-D2TCP Evaluation Suite"
echo "================================================"
echo "  ns-3 root   : $NS3_ROOT"
echo "  Results dir : $RESULTS_DIR"
echo ""

# ============================================================
# Build
# ============================================================

echo "Building $SIM_NAME..."
cd "$NS3_ROOT"
./ns3 build "scratch/$SIM_NAME" 2>&1 | tail -3
echo "Build complete."
echo ""

# ============================================================
# Protocol list
# ============================================================
PROTOCOLS="dctcp d2tcp sdnd2tcp sdnd2tcpmod"

# ============================================================
# Helper: run one simulation point
#   run_one <proto> <extra_args> <csv_file>
# ============================================================
run_one () {
    local PROTO="$1"
    local EXTRA="$2"
    local CSV="$3"
    ./ns3 run "scratch/$SIM_NAME \
        --mode=$PROTO \
        --simTime=3.0 \
        --csvOut=$CSV \
        $EXTRA" \
        2>/dev/null
}

# ============================================================
# EXP 1: Sender-count sweep
#   Fixed:   deadline=200ms, load=0.8, K=20
#   Varying: N in {2,4,6,8,10,14,18,22,26,30}
# ============================================================
EXP1="$RESULTS_DIR/exp1_senders.csv"
SENDERS="2 4 6 8 10 14 18 22 26 30"

echo "=== EXP 1: Sender-count sweep (DL=200ms, load=80%, K=20) ==="
for N in $SENDERS; do
    for PROTO in $PROTOCOLS; do
        echo -n "  N=$N  proto=$PROTO ... "
        run_one "$PROTO" \
            "--nSenders=$N --deadline=200 --loadFraction=1.0 --ecnThreshold=20" \
            "$EXP1"
        echo "done"
    done
done
echo ""

# ============================================================
# EXP 2: Deadline sweep
#   Fixed:   N=20, load=0.8, K=20
#   Varying: deadline in {50,100,150,200,250,300,400,500}
# ============================================================
EXP2="$RESULTS_DIR/exp2_deadline.csv"
DEADLINES="50 100 150 200 250 300 400 500"

echo "=== EXP 2: Deadline sweep (N=20, load=80%, K=20) ==="
for D in $DEADLINES; do
    for PROTO in $PROTOCOLS; do
        echo -n "  D=${D}ms  proto=$PROTO ... "
        run_one "$PROTO" \
            "--nSenders=20 --deadline=$D --loadFraction=0.8 --ecnThreshold=20" \
            "$EXP2"
        echo "done"
    done
done
echo ""

# ============================================================
# EXP 3: Network load sweep
#   Fixed:   N=20, deadline=200ms, K=20
#   Varying: load in {0.3, 0.5, 0.6, 0.7, 0.8, 0.9, 0.95}
#
#   Tests the key research argument:
#     - Should not hurt performance at low load
#     - Should shine under high congestion
# ============================================================
EXP3="$RESULTS_DIR/exp3_load.csv"
LOADS="0.30 0.50 0.60 0.70 0.80 0.90 0.95"

echo "=== EXP 3: Network load sweep (N=20, DL=200ms, K=20) ==="
for L in $LOADS; do
    for PROTO in $PROTOCOLS; do
        echo -n "  load=${L}  proto=$PROTO ... "
        run_one "$PROTO" \
            "--nSenders=20 --deadline=200 --loadFraction=$L --ecnThreshold=20 --flowSizeKB=0" \
            "$EXP3"
        echo "done"
    done
done
echo ""

# ============================================================
# EXP 4: ECN threshold K sweep
#   Fixed:   N=20, deadline=200ms, load=0.8
#   Varying: K in {5,10,15,20,25,30,40,50}
# ============================================================
EXP4="$RESULTS_DIR/exp4_ecn.csv"
ECN_THRESHOLDS="5 10 15 20 25 30 40 50"

echo "=== EXP 4: ECN threshold K sweep (N=20, DL=200ms, load=80%) ==="
for K in $ECN_THRESHOLDS; do
    for PROTO in $PROTOCOLS; do
        echo -n "  K=$K  proto=$PROTO ... "
        run_one "$PROTO" \
            "--nSenders=20 --deadline=200 --loadFraction=0.8 --ecnThreshold=$K" \
            "$EXP4"
        echo "done"
    done
done
echo ""

# ============================================================
# EXP 5: Mixed workload
#   50% short flows (10 KB) + 50% long flows (1 MB)
#   Fixed:   deadline=200ms, load=0.8, K=20
#   Varying: N in {10, 20, 30}
#
#   Tests: short-flow FCT and deadline miss in presence of long flows
# ============================================================
EXP5="$RESULTS_DIR/exp5_mixed.csv"
SENDERS_MIXED="10 20 30"

echo "=== EXP 5: Mixed workload (50% short / 50% long flows, DL=200ms) ==="
for N in $SENDERS_MIXED; do
    for PROTO in $PROTOCOLS; do
        echo -n "  N=$N  proto=$PROTO ... "
        run_one "$PROTO" \
            "--nSenders=$N --deadline=200 --loadFraction=0.8 --ecnThreshold=20 \
             --mixedWorkload=true --shortFlowRatio=50" \
            "$EXP5"
        echo "done"
    done
done
echo ""

# ============================================================
# EXP 6: Baseline fixed point (for summary bar chart)
#   N=20, DL=200ms, load=80%, K=20, uniform 100KB flows
# ============================================================
EXP6="$RESULTS_DIR/exp6_baseline.csv"

echo "=== EXP 6: Baseline summary (N=20, DL=200ms, load=80%, K=20) ==="
for PROTO in $PROTOCOLS; do
    echo -n "  proto=$PROTO ... "
    run_one "$PROTO" \
        "--nSenders=20 --deadline=200 --loadFraction=0.8 --ecnThreshold=20" \
        "$EXP6"
    echo "done"
done
echo ""

# ============================================================
# Summary
# ============================================================
echo "================================================"
echo "  All experiments complete."
echo ""
echo "  CSV results:"
for f in "$RESULTS_DIR"/exp*.csv; do
    ROWS=$(( $(wc -l < "$f") - 1 ))
    echo "    $f  ($ROWS data rows)"
done
echo ""
echo "  Next step:"
echo "    python3 plot_results.py --results-dir $RESULTS_DIR --out-dir $RESULTS_DIR/figures"
echo "================================================"
