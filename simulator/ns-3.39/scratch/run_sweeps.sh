#!/usr/bin/env bash
# run_sweeps.sh
# Runs all simulation experiments and optionally generates NetAnim traces.
#
# Usage:
#   bash run_sweeps.sh [ns3_root]
#
# Results go to:
#   results/sweep_results.csv   -- sender/deadline sweep data
#   results/ecn_sweep.csv       -- ECN threshold sweep data
#   results/anim/               -- NetAnim XML files (one per protocol)
#
# After this finishes:
#   python3 plot_results.py          -- generate all figures
#   NetAnim results/anim/dctcp.xml   -- open animation in NetAnim GUI

set -e

NS3_ROOT="${1:-}"

if [ -z "$NS3_ROOT" ]; then
    for candidate in \
        "$HOME/ns-3-dev" \
        "$HOME/ns3" \
        "$HOME/ns-allinone-3.40/ns-3.40" \
        "$HOME/ns-allinone-3.39/ns-3.39" \
        "$HOME/ns-allinone-3.41/ns-3.41"; do
        if [ -d "$candidate" ]; then
            NS3_ROOT="$candidate"
            break
        fi
    done
fi

if [ -z "$NS3_ROOT" ] || [ ! -d "$NS3_ROOT" ]; then
    echo "ERROR: Could not find ns-3 root. Pass it as: bash run_sweeps.sh ~/ns-3-dev"
    exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
RESULTS_DIR="$SCRIPT_DIR/results"
ANIM_DIR="$RESULTS_DIR/anim"
CSV="$RESULTS_DIR/sweep_results.csv"
ECN_CSV="$RESULTS_DIR/ecn_sweep.csv"
SIM_NAME="unified-incast-sim"

mkdir -p "$RESULTS_DIR" "$ANIM_DIR"
rm -f "$CSV" "$ECN_CSV"

echo "ns-3 root   : $NS3_ROOT"
echo "Results     : $RESULTS_DIR"
echo "NetAnim XML : $ANIM_DIR"
echo ""

cp "$SCRIPT_DIR/$SIM_NAME.cc" "$NS3_ROOT/scratch/$SIM_NAME.cc"

echo "Building..."
cd "$NS3_ROOT"
./ns3 build scratch/$SIM_NAME 2>&1 | tail -5
echo "Build done."
echo ""

PROTOCOLS="dctcp d2tcp sdnd2tcp sdnd2tcpmod"

# ============================================================
# Experiment 1: vary sender count (deadline = 200ms)
# ============================================================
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

# ============================================================
# Experiment 2: vary deadline (nSenders = 20)
# ============================================================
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

# ============================================================
# Experiment 3: vary ECN threshold K (nSenders=20, deadline=200ms)
# ============================================================
ECN_THRESHOLDS="5 10 20 30 50"

echo "=== Experiment 3: Varying ECN threshold K ==="
for K in $ECN_THRESHOLDS; do
    for PROTO in $PROTOCOLS; do
        echo "  proto=$PROTO  K=$K"
        ./ns3 run "scratch/$SIM_NAME \
            --mode=$PROTO \
            --nSenders=$FIXED_SENDERS \
            --deadline=$FIXED_DEADLINE \
            --ecnThreshold=$K \
            --simTime=2.0 \
            --csvOut=$ECN_CSV" \
            2>/dev/null
    done
done
echo ""

# ============================================================
# NetAnim traces (8 senders, 2s, one XML per protocol)
# ============================================================
echo "=== Generating NetAnim traces ==="
for PROTO in $PROTOCOLS; do
    ANIMFILE="$ANIM_DIR/${PROTO}.xml"
    echo "  Writing $ANIMFILE"
    ./ns3 run "scratch/$SIM_NAME \
        --mode=$PROTO \
        --nSenders=20 \
        --animSenders=8 \
        --deadline=200 \
        --simTime=2.0 \
        --enableAnim=true \
        --animFile=$ANIMFILE" \
        2>/dev/null
done
echo ""

echo "All done."
echo ""
echo "  Next steps:"
echo "    python3 plot_results.py          -- generate comparison figures"
echo "    NetAnim $ANIM_DIR/dctcp.xml      -- visualise DCTCP"
echo "    NetAnim $ANIM_DIR/sdnd2tcp.xml   -- visualise SDN-D2TCP"
echo ""
echo "  In NetAnim:"
echo "    - Orange nodes = priority flows (SDN modes)"
echo "    - Red nodes    = standard flows"
echo "    - Blue node    = SDN-enabled switch (SDN modes) / grey = plain router"
echo "    - Green node   = receiver"
echo "    - Animated packets show the incast traffic pattern in real time"
