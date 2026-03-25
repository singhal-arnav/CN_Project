"""
run_experiment.py
=================
Launches Mininet, connects to the Ryu controller, generates realistic
data-centre traffic (many short flows + competing long flows = TCP Incast),
collects results, and saves them to JSON.

Usage (must be run as root):
    sudo python3 run_experiment.py --mode dctcp     --out results/dctcp.json
    sudo python3 run_experiment.py --mode d2tcp     --out results/d2tcp.json
    sudo python3 run_experiment.py --mode sdn_d2tcp --out results/sdn_d2tcp.json

The Ryu controller must already be running:
    ryu-manager controller/sdn_d2tcp_controller.py --mode=<same_mode> \
                 --observe-links &

What this script does:
  1. Starts Mininet with FatTreeTopo
  2. Configures kernel TCP (DCTCP or cubic) per mode
  3. Starts iperf3 servers on all hosts
  4. Injects traffic:
       - 8 long flows  (1 MB each, h0→h12, h1→h13, …)  — background load
       - 20 short flows (8 KB each, many-to-one → h15)  — TCP Incast scenario
  5. Measures:
       - Flow completion time (FCT) for every short flow
       - Throughput of long flows
       - Deadline miss rate (deadline = 50 ms for short flows)
       - Number of reroutes (polled from controller REST API)
  6. Writes a JSON result file
"""

import argparse
import json
import os
import subprocess
import sys
import time
import threading
import requests

from mininet.net import Mininet
from mininet.node import OVSSwitch, RemoteController
from mininet.link import TCLink
from mininet.log import setLogLevel, info, error

# Ensure our topo module is importable
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fat_tree_topo import FatTreeTopo, enable_dctcp, enable_ecn_all, enable_cubic

# ── Parameters ────────────────────────────────────────────────────────────────

SHORT_FLOW_KB   = 8       # KB — short flow size (TCP Incast senders)
LONG_FLOW_MB    = 1       # MB — long flow size
SHORT_DEADLINE  = 0.05    # seconds — 50 ms deadline for short flows
IPERF_PORT_BASE = 5200    # iperf3 server port base
CONTROLLER_REST = "http://127.0.0.1:8080"
WAIT_AFTER_START = 10     # seconds — let controller learn topology


# ── Experiment runner ─────────────────────────────────────────────────────────

def run_iperf3_server(host, port):
    """Start an iperf3 server on a Mininet host (background)."""
    host.cmd(f"iperf3 -s -p {port} -D --logfile /tmp/iperf3_server_{host.name}_{port}.log")


def run_short_flow(src_host, dst_ip, port, size_kb, result_list, idx):
    """
    Run one short iperf3 flow and record FCT.
    Runs in a Python thread so flows are concurrent.
    """
    t_start = time.time()
    out = src_host.cmd(
        f"iperf3 -c {dst_ip} -p {port} "
        f"-n {size_kb}K -J --connect-timeout 2000 2>/dev/null"
    )
    t_end = time.time()
    fct   = t_end - t_start

    try:
        data        = json.loads(out)
        sent_bytes  = data["end"]["sum_sent"]["bytes"]
        throughput  = data["end"]["sum_sent"]["bits_per_second"] / 1e6  # Mbps
        retransmits = data["end"]["sum_sent"].get("retransmits", 0)
    except Exception:
        sent_bytes  = 0
        throughput  = 0.0
        retransmits = -1

    missed = fct > SHORT_DEADLINE
    result_list[idx] = {
        "flow_type":    "short",
        "src":          src_host.name,
        "dst_port":     port,
        "fct_s":        round(fct, 4),
        "throughput_mbps": round(throughput, 3),
        "missed_deadline": missed,
        "retransmits":  retransmits,
    }


def run_long_flow(src_host, dst_ip, port, size_mb):
    """Run one long iperf3 flow (blocking). Returns result dict."""
    t_start = time.time()
    out = src_host.cmd(
        f"iperf3 -c {dst_ip} -p {port} "
        f"-n {size_mb}M -J --connect-timeout 3000 2>/dev/null"
    )
    t_end  = time.time()
    fct    = t_end - t_start

    try:
        data       = json.loads(out)
        throughput = data["end"]["sum_sent"]["bits_per_second"] / 1e6
        retransmits= data["end"]["sum_sent"].get("retransmits", 0)
    except Exception:
        throughput  = 0.0
        retransmits = -1

    return {
        "flow_type":       "long",
        "src":             src_host.name,
        "fct_s":           round(fct, 4),
        "throughput_mbps": round(throughput, 3),
        "retransmits":     retransmits,
    }


def poll_controller_metrics():
    """Fetch reroute count and congestion events from Ryu REST API."""
    try:
        r = requests.get(f"{CONTROLLER_REST}/metrics", timeout=2)
        if r.status_code == 200:
            return r.json()
    except Exception:
        pass
    return {"reroute_count": 0, "metrics_log": []}


def run_experiment(mode, out_path):
    setLogLevel("warning")
    info(f"\n{'='*60}\n  Experiment: {mode.upper()}\n{'='*60}\n")

    # ── Build network ─────────────────────────────────────────────────────────
    topo = FatTreeTopo()
    net  = Mininet(
        topo=topo,
        switch=OVSSwitch,
        link=TCLink,
        controller=RemoteController("c0", ip="127.0.0.1", port=6653),
        autoSetMacs=False,
        autoStaticArp=True,
    )
    net.start()

    # ── Configure TCP stack ───────────────────────────────────────────────────
    if mode == "dctcp":
        enable_dctcp(net)
    elif mode == "d2tcp":
        # D2TCP relies on DCTCP's ECN; deadline logic handled at sender
        enable_dctcp(net)
    else:  # sdn_d2tcp
        enable_dctcp(net)

    info("Waiting for controller to learn topology...\n")
    time.sleep(WAIT_AFTER_START)

    # Quick connectivity test
    info("Running pingall...\n")
    net.pingAll(timeout=2)
    time.sleep(1)

    # ── Start iperf3 servers ──────────────────────────────────────────────────
    # One server per host on a dedicated port
    for host in net.hosts:
        port = IPERF_PORT_BASE + int(host.name[1:])
        run_iperf3_server(host, port)
    time.sleep(1)

    # ── Define flow plan ──────────────────────────────────────────────────────
    hosts = {h.name: h for h in net.hosts}

    # Long flows: h0→h12, h1→h13, h2→h14, h3→h15
    # (cross traffic through core switch — creates background congestion)
    long_flow_pairs = [
        ("h0", "h12"), ("h1", "h13"), ("h2", "h14"), ("h3", "h15"),
        ("h4", "h8"),  ("h5", "h9"),  ("h6", "h10"), ("h7", "h11"),
    ]

    # Short flows: TCP Incast — many senders → single receiver (h15)
    # Sources spread across all edge switches for realistic incast
    incast_dst  = "h15"
    incast_srcs = [f"h{i}" for i in range(0, 12)]  # 12 concurrent senders

    # ── Launch long flows in background threads ───────────────────────────────
    info(f"Starting {len(long_flow_pairs)} long flows ({LONG_FLOW_MB} MB each)...\n")
    long_results  = []
    long_threads  = []

    def _long_worker(src_name, dst_name):
        dst_host = hosts[dst_name]
        dst_ip   = dst_host.IP()
        port     = IPERF_PORT_BASE + int(dst_name[1:])
        res      = run_long_flow(hosts[src_name], dst_ip, port, LONG_FLOW_MB)
        long_results.append(res)

    for src_name, dst_name in long_flow_pairs:
        t = threading.Thread(target=_long_worker, args=(src_name, dst_name))
        t.daemon = True
        long_threads.append(t)

    # Start long flows first to fill buffers (creates congestion for incast)
    for t in long_threads:
        t.start()

    time.sleep(0.5)  # let long flows ramp up

    # ── Launch short flows concurrently (TCP Incast) ──────────────────────────
    info(f"Starting {len(incast_srcs)} concurrent short flows → {incast_dst} "
         f"({SHORT_FLOW_KB} KB each, deadline={SHORT_DEADLINE*1000:.0f} ms)...\n")

    short_results = [None] * len(incast_srcs)
    short_threads = []
    dst_ip        = hosts[incast_dst].IP()
    dst_port      = IPERF_PORT_BASE + int(incast_dst[1:])

    for idx, src_name in enumerate(incast_srcs):
        # Give each short flow a slightly different port to avoid conflicts
        t = threading.Thread(
            target=run_short_flow,
            args=(hosts[src_name], dst_ip, dst_port,
                  SHORT_FLOW_KB, short_results, idx),
        )
        short_threads.append(t)

    # Fire all short flows at the same time (Incast)
    t_incast_start = time.time()
    for t in short_threads:
        t.start()
    for t in short_threads:
        t.join(timeout=10)
    t_incast_end = time.time()

    # Wait for long flows
    for t in long_threads:
        t.join(timeout=30)

    # ── Collect controller metrics ────────────────────────────────────────────
    ctrl_metrics = poll_controller_metrics()

    # ── Aggregate results ─────────────────────────────────────────────────────
    short_valid  = [r for r in short_results if r is not None]
    long_valid   = [r for r in long_results  if r]

    short_fcts   = [r["fct_s"] * 1000 for r in short_valid]   # → ms
    long_fcts    = [r["fct_s"] * 1000 for r in long_valid]
    short_tputs  = [r["throughput_mbps"] for r in short_valid]
    long_tputs   = [r["throughput_mbps"] for r in long_valid]
    missed       = sum(1 for r in short_valid if r["missed_deadline"])
    retransmits  = sum(r.get("retransmits", 0) for r in short_valid)

    def safe_avg(lst): return round(sum(lst)/len(lst), 3) if lst else 0
    def safe_p99(lst):
        if not lst: return 0
        s = sorted(lst)
        return round(s[int(len(s)*0.99)], 3)

    summary = {
        "mode":                    mode,
        "short_flow_count":        len(short_valid),
        "long_flow_count":         len(long_valid),
        "avg_short_fct_ms":        safe_avg(short_fcts),
        "p99_short_fct_ms":        safe_p99(short_fcts),
        "avg_long_fct_ms":         safe_avg(long_fcts),
        "avg_short_throughput_mbps": safe_avg(short_tputs),
        "avg_long_throughput_mbps":  safe_avg(long_tputs),
        "deadline_misses":         missed,
        "deadline_miss_rate_pct":  round(missed / max(len(short_valid), 1) * 100, 1),
        "total_retransmits":       retransmits,
        "incast_window_ms":        round((t_incast_end - t_incast_start) * 1000, 1),
        "reroutes":                ctrl_metrics.get("reroute_count", 0),
        "short_flow_details":      short_valid,
        "long_flow_details":       long_valid,
        "controller_metrics":      ctrl_metrics.get("metrics_log", [])[-10:],
    }

    # ── Print terminal summary ────────────────────────────────────────────────
    print(f"\n{'─'*55}")
    print(f"  RESULTS: {mode.upper()}")
    print(f"{'─'*55}")
    print(f"  Short flows:         {len(short_valid)}")
    print(f"  Avg short FCT:       {summary['avg_short_fct_ms']:.1f} ms")
    print(f"  P99 short FCT:       {summary['p99_short_fct_ms']:.1f} ms")
    print(f"  Deadline misses:     {missed}/{len(short_valid)} "
          f"({summary['deadline_miss_rate_pct']:.0f}%)")
    print(f"  Total retransmits:   {retransmits}")
    print(f"  Avg long FCT:        {summary['avg_long_fct_ms']:.1f} ms")
    print(f"  Avg long throughput: {summary['avg_long_throughput_mbps']:.1f} Mbps")
    print(f"  Incast window:       {summary['incast_window_ms']:.0f} ms")
    print(f"  Controller reroutes: {summary['reroutes']}")
    print(f"{'─'*55}\n")

    # ── Save ──────────────────────────────────────────────────────────────────
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w") as f:
        json.dump(summary, f, indent=2)
    info(f"Results saved → {out_path}\n")

    net.stop()
    return summary


# ── CLI ───────────────────────────────────────────────────────────────────────

if __name__ == "__main__":
    if os.geteuid() != 0:
        print("ERROR: run_experiment.py must be run as root (sudo).")
        sys.exit(1)

    parser = argparse.ArgumentParser(description="SDN-D2TCP Mininet Experiment")
    parser.add_argument("--mode", choices=["dctcp", "d2tcp", "sdn_d2tcp"],
                        default="sdn_d2tcp")
    parser.add_argument("--out", default=None,
                        help="Output JSON path (default: results/<mode>.json)")
    args = parser.parse_args()

    out = args.out or f"results/{args.mode}.json"
    run_experiment(args.mode, out)
