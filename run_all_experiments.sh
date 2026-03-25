#!/usr/bin/env bash
# run_all_experiments.sh
# ======================
# Runs all three congestion-control experiments (DCTCP, D2TCP, SDN-D2TCP)
# sequentially, then generates the comparison plots.
#
# Prerequisites (see README.md for full install guide):
#   - Mininet installed
#   - Ryu installed  (pip install ryu)
#   - iperf3 installed
#   - Open vSwitch running
#   - Python packages: matplotlib, numpy, requests
#
# Usage:
#   sudo bash run_all_experiments.sh

set -e
cd "$(dirname "$0")"

# ── Colour helpers ────────────────────────────────────────────────────────────
GREEN='\033[0;32m'; YELLOW='\033[1;33m'; RED='\033[0;31m'; NC='\033[0m'
info()    { echo -e "${GREEN}[INFO]${NC}  $*"; }
warn()    { echo -e "${YELLOW}[WARN]${NC}  $*"; }
die()     { echo -e "${RED}[ERROR]${NC} $*"; exit 1; }

# ── Root check ────────────────────────────────────────────────────────────────
[[ $EUID -ne 0 ]] && die "Must run as root: sudo bash run_all_experiments.sh"

# ── Dependency checks ─────────────────────────────────────────────────────────
info "Checking dependencies..."
for cmd in mn ryu-manager iperf3 ovs-vsctl python3; do
    command -v "$cmd" &>/dev/null || die "'$cmd' not found. See README.md."
done
python3 -c "import matplotlib, numpy, requests" 2>/dev/null \
    || die "Missing Python packages. Run: pip install matplotlib numpy requests"
info "All dependencies found."

# ── OVS sanity check ──────────────────────────────────────────────────────────
if ! ovs-vsctl show &>/dev/null; then
    warn "OVS not running — attempting to start..."
    service openvswitch-switch start || die "Could not start OVS."
fi

mkdir -p results
# Ensure project root is importable as a Python package
touch __init__.py

SCHEMES=("dctcp" "d2tcp" "sdn_d2tcp")

for SCHEME in "${SCHEMES[@]}"; do
    echo ""
    echo "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"
    info "Starting experiment: ${SCHEME^^}"
    echo "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"

    # ── 1. Clean up any leftover Mininet state ────────────────────────────────
    info "Cleaning up Mininet..."
    mn -c &>/dev/null || true
    for br in $(ovs-vsctl list-br 2>/dev/null); do
        ovs-vsctl del-br "$br" 2>/dev/null || true
    done
    service openvswitch-switch restart &>/dev/null
    sleep 2

    # ── 2. Start Ryu controller in background ─────────────────────────────────
    info "Starting Ryu controller (mode=${SCHEME})..."
    SDN_MODE="${SCHEME}" PYTHONPATH="$PWD" ryu-manager sdn_d2tcp_controller \
        --observe-links \
        --wsapi-port 8080 \
        --log-file "results/ryu_${SCHEME}.log" \
        > "results/ryu_${SCHEME}_stdout.log" 2>&1 &
    RYU_PID=$!
    echo "  Ryu PID: $RYU_PID"

    # Wait for Ryu to be ready (poll its REST endpoint)
    info "Waiting for Ryu REST API (up to 40s)..."
    RYU_READY=0
    for i in $(seq 1 40); do
        sleep 1
        if curl -sf http://127.0.0.1:8080/status &>/dev/null; then
            info "Ryu ready after ${i}s."
            RYU_READY=1
            break
        fi
    done
    if [[ $RYU_READY -eq 0 ]]; then
        warn "Ryu REST API did not respond after 40s."
        warn "Check results/ryu_${SCHEME}_stdout.log for errors."
        kill "$RYU_PID" 2>/dev/null || true
        exit 1
    fi

    # ── 3. Run Mininet experiment ─────────────────────────────────────────────
    info "Running Mininet experiment..."
    python3 run_experiment.py \
        --mode "${SCHEME}" \
        --out  "results/${SCHEME}.json"
    STATUS=$?

    # ── 4. Stop Ryu ───────────────────────────────────────────────────────────
    info "Stopping Ryu (PID $RYU_PID)..."
    kill "$RYU_PID" 2>/dev/null || true
    wait  "$RYU_PID" 2>/dev/null || true

    if [[ $STATUS -ne 0 ]]; then
        die "Experiment ${SCHEME} failed (exit code $STATUS). Check results/ryu_${SCHEME}.log"
    fi

    info "Experiment ${SCHEME^^} complete. Results in results/${SCHEME}.json"
    sleep 2
done

# ── Generate plots ────────────────────────────────────────────────────────────
echo ""
echo "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"
info "Generating comparison plots..."
python3 plot_results.py

echo ""
echo "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"
info "All experiments complete! Outputs:"
echo "  results/dctcp.json"
echo "  results/d2tcp.json"
echo "  results/sdn_d2tcp.json"
echo "  results/sdn_d2tcp_mininet_results.png"
echo "  results/ryu_*.log"
echo "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"
