#!/usr/bin/env bash

set -euo pipefail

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

rm -f "$RESULTS_DIR"/exp*.csv

echo "================================================"
echo "  SDN-D2TCP Evaluation Suite"
echo "================================================"
echo "  ns-3 root   : $NS3_ROOT"
echo "  Results dir : $RESULTS_DIR"
echo ""

echo "Building $SIM_NAME..."
cd "$NS3_ROOT"
./ns3 build "scratch/$SIM_NAME" 2>&1 | tail -3
echo "Build complete."
echo ""

PROTOCOLS="dctcp d2tcp sdnd2tcp sdnd2tcpmod"

COMMON="--flowSizeKB=25 --nBackground=8 --sdnRMax=2.0 --sdnPeriodMs=5 --deadlineSpread=0.5"

run_one () {
    local PROTO="$1"
    local EXTRA="$2"
    local CSV="$3"
    ./ns3 run "scratch/$SIM_NAME \
        --mode=$PROTO \
        --simTime=3.0 \
        --csvOut=$CSV \
        $COMMON \
        $EXTRA" \
        2>/dev/null
}

EXP1="$RESULTS_DIR/exp1_senders.csv"
SENDERS="2 4 6 8 10 14 18 22 26 30"

echo "=== EXP 1: Sender-count sweep (DL=200ms, load=80%, K=2) ==="
for N in $SENDERS; do
    for PROTO in $PROTOCOLS; do
        echo -n "  N=$N  proto=$PROTO ... "
        run_one "$PROTO" \
            "--nSenders=$N --deadline=200 --loadFraction=0.8 --ecnThreshold=2" \
            "$EXP1"
        echo "done"
    done
done
echo ""

EXP2="$RESULTS_DIR/exp2_deadline.csv"
DEADLINES="50 100 150 200 250 300 400 500"

echo "=== EXP 2: Deadline sweep (N=20, load=80%, K=2) ==="
for D in $DEADLINES; do
    for PROTO in $PROTOCOLS; do
        echo -n "  D=${D}ms  proto=$PROTO ... "
        run_one "$PROTO" \
            "--nSenders=20 --deadline=$D --loadFraction=0.8 --ecnThreshold=2" \
            "$EXP2"
        echo "done"
    done
done
echo ""

EXP3="$RESULTS_DIR/exp3_load.csv"
LOADS="0.30 0.50 0.60 0.70 0.80 0.90 0.95"

echo "=== EXP 3: Network load sweep (N=20, DL=200ms, K=2) ==="
for L in $LOADS; do
    for PROTO in $PROTOCOLS; do
        echo -n "  load=${L}  proto=$PROTO ... "
        run_one "$PROTO" \
            "--nSenders=20 --deadline=200 --loadFraction=$L --ecnThreshold=2" \
            "$EXP3"
        echo "done"
    done
done
echo ""

EXP4="$RESULTS_DIR/exp4_ecn.csv"
ECN_THRESHOLDS="1 2 3 4 5 7 10 15 20"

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

EXP5="$RESULTS_DIR/exp5_mixed.csv"
SENDERS_MIXED="10 20 30"

echo "=== EXP 5: Mixed workload (50% short / 50% long flows, DL=200ms) ==="
for N in $SENDERS_MIXED; do
    for PROTO in $PROTOCOLS; do
        echo -n "  N=$N  proto=$PROTO ... "
        run_one "$PROTO" \
            "--nSenders=$N --deadline=200 --loadFraction=0.8 --ecnThreshold=2 \
             --mixedWorkload=true --shortFlowRatio=50 \
             --shortKB=10 --longKB=1024" \
            "$EXP5"
        echo "done"
    done
done
echo ""

EXP6="$RESULTS_DIR/exp6_baseline.csv"

echo "=== EXP 6: Baseline summary (N=20, DL=200ms, load=80%, K=2) ==="
for PROTO in $PROTOCOLS; do
    echo -n "  proto=$PROTO ... "
    run_one "$PROTO" \
        "--nSenders=20 --deadline=200 --loadFraction=0.8 --ecnThreshold=2" \
        "$EXP6"
    echo "done"
done
echo ""

EXP7="$RESULTS_DIR/exp7_highload.csv"
HIGH_LOADS="0.80 0.85 0.88 0.90 0.92 0.95 0.97 0.98"

echo "=== EXP 7: High-load oscillation (N=20, DL=100ms, K=2) ==="
for L in $HIGH_LOADS; do
    for PROTO in sdnd2tcp sdnd2tcpmod; do
        echo -n "  load=${L}  proto=$PROTO ... "
        run_one "$PROTO" \
            "--nSenders=20 --deadline=100 --loadFraction=$L --ecnThreshold=2" \
            "$EXP7"
        echo "done"
    done
done
echo ""

echo "================================================"
echo "  All experiments complete."
echo ""
echo "  Baseline: N=20, DL=200ms, load=80%, K=2 (BDP-calibrated),"
echo "            sdnRMax=2.0, sdnPeriodMs=5, flowSize=25KB, nBackground=8,"
echo "            deadlineSpread=0.5 (per-flow DL ~ Uniform[0.5*D, 1.5*D])"
echo "            SDN controller r = V_E / V_A  (paper eq. 5)"
echo "  CSV results:"
for f in "$RESULTS_DIR"/exp*.csv; do
    ROWS=$(( $(wc -l < "$f") - 1 ))
    echo "    $f  ($ROWS data rows)"
done
echo ""
echo "  Next step:"
echo "    python3 plot_results.py --results-dir $RESULTS_DIR --out-dir $RESULTS_DIR/figures"
echo "================================================"

