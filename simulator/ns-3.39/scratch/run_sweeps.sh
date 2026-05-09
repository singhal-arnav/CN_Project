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
#   EXP 7: High-load oscillation        (sdnd2tcp vs sdnd2tcpmod head-to-head)
#
# CALIBRATION NOTES (vs. previous run_sweeps_1.sh):
#   * flowSizeKB=25 is pinned for every uniform experiment.  With nSenders=20,
#     nBackground=8 long flows offering loadFraction*bottleneck (rate-capped
#     access -- see incast-sim.cc::BuildTopology), the natural FCT for the
#     incast burst lands near 200 ms, which is the differentiation knee where
#     deadline-aware protocols actually deviate from DCTCP.
#   * nBackground=8 (was 4) gives finer-grained loadFraction control.  With
#     bottleneck=100Mbps, each BG access link is rate-capped at
#     loadFraction*100/8 Mbps so total BG offered load == loadFraction*bottleneck.
#   * SDN controller: continuous per-flow r per the paper's eq. (5),
#       r = V_E / V_A
#     where V_E = remaining bytes / time-left-to-deadline and
#           V_A = bytes already sent / elapsed time
#     clamped into [0, sdnRMax=2.0] for numerical stability during the
#     bootstrap phase.  Period sdnPeriodMs=5.  No priority/non-priority
#     split -- r is per-flow continuous.  For DCTCP/D2TCP the controller
#     is disabled (no-op), so those baselines are unaffected.
#   * ecnThreshold=2 packets: BDP-calibrated for 100 Mbps / 50 us RTT.
#   * deadlineSpread=0.5 -- per-flow deadline drawn from
#       Uniform(deadline*0.5, deadline*1.5).
#     With every incast flow having the SAME deadline, start time and
#     flow size, D2TCP's d, SDN-D2TCP's r and SDN-D2TCP-Mod's proactive
#     alpha all collapse to a single value across flows by symmetry,
#     making the three deadline-aware protocols indistinguishable.
#     Heterogeneity is what gives them something to differentiate.
#
#   * nIncastRounds=4, incastIntervalMs=200 -- 4 incast bursts at
#     0.20, 0.40, 0.60, 0.80 s instead of a single one-shot at 0.20 s.
#     SDN-D2TCP-Mod replaces alpha with max(alpha, EWMA_0.25(alpha)),
#     so it only diverges from plain SDN-D2TCP when alpha dips and
#     the EWMA lags above it.  With a single burst, alpha just rises
#     and the flow ends -- the EWMA never evolves and Mod = SDN-D2TCP
#     mathematically.  Multiple rounds give the EWMA the inter-burst
#     history the algorithm was designed to exploit.
#
# Output files:
#   results/exp1_senders.csv
#   results/exp2_deadline.csv
#   results/exp3_load.csv
#   results/exp4_ecn.csv
#   results/exp5_mixed.csv
#   results/exp6_baseline.csv
#   results/exp7_highload.csv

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
# Common knobs (pinned across all experiments unless overridden)
# ============================================================
COMMON="--flowSizeKB=25 --nBackground=8 --sdnRMax=2.0 --sdnPeriodMs=5 --deadlineSpread=0.5"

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
        $COMMON \
        $EXTRA" \
        2>/dev/null
}

# ============================================================
# EXP 1: Sender-count sweep
#   Fixed:   deadline=200ms, load=0.8, K=2
#   Varying: N in {2,4,6,8,10,14,18,22,26,30}
#   The SDN controller (continuous per-flow r) handles urgency on its own,
#   so the priority/non-priority binary knob is gone for good.
# ============================================================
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

# ============================================================
# EXP 2: Deadline sweep
#   Fixed:   N=20, load=0.8, K=2
#   Varying: deadline in {50,100,150,200,250,300,400,500}
# ============================================================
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

# ============================================================
# EXP 3: Network load sweep
#   Fixed:   N=20, deadline=200ms, K=2
#   Varying: load in {0.3, 0.5, 0.6, 0.7, 0.8, 0.9, 0.95}
#
#   Rate-capped BG access ensures these load levels actually translate
#   into different aggregate BG offered loads -- NOT just different BG
#   flow counts (which the previous version misused).
# ============================================================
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

# ============================================================
# EXP 4: ECN threshold K sweep
#   Fixed:   N=20, deadline=200ms, load=0.8
#   Varying: K in {1,2,3,4,5,7,10,15,20}
# ============================================================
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

# ============================================================
# EXP 5: Mixed workload
#   50% short flows (10 KB) + 50% long flows (1 MB) -- paper §III-B
#   Fixed:   deadline=200ms, load=0.8, K=2
#   Varying: N in {10, 20, 30}
#
#   In mixedWorkload mode, --flowSizeKB is ignored; --shortKB / --longKB
#   are used instead.
# ============================================================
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

# ============================================================
# EXP 6: Baseline fixed point (for summary bar chart)
#   N=20, DL=200ms, load=80%, K=2
# ============================================================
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

# ============================================================
# EXP 7: High-load oscillation -- head-to-head SDN-D2TCP vs Mod
#
#   Rationale:
#     SDN-D2TCP-Mod replaces alpha with proactiveAlpha = max(alpha,
#     EWMA_0.25(alpha)).  The max() only differs from alpha when alpha
#     is FALLING faster than the EWMA decays -- i.e., during a queue
#     drain phase that immediately precedes another build-up.  At
#     moderate load the queue spends most of its time monotonically
#     filling or already drained, so Mod ~= SDN-D2TCP.  At loads above
#     ~0.85 the bottleneck queue oscillates around its high-water mark
#     on every RTT, which is exactly the regime where the predictive
#     floor materially bounds backoff.  We tighten the deadline to
#     100 ms so that even a 5 ms reduction in tail FCT translates to
#     a measurable miss-rate improvement.
#
#   Fixed:    N=20, deadline=100ms, K=2, flowSize=25KB
#   Varying:  load in {0.80, 0.85, 0.88, 0.90, 0.92, 0.95, 0.97, 0.98}
#   Protocols: sdnd2tcp, sdnd2tcpmod ONLY  (DCTCP/D2TCP excluded so the
#              chart legend is uncluttered for the head-to-head)
# ============================================================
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

# ============================================================
# Summary
# ============================================================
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

