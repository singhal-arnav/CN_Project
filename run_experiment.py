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

The Ryu controller must already be running before this script is called.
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
from mininet.log import setLogLevel, info

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fat_tree_topo import FatTreeTopo, enable_dctcp, enable_ecn_all, enable_cubic

# ── Parameters ────────────────────────────────────────────────────────────────

SHORT_FLOW_KB    = 10    # KB  — short flow size
LONG_FLOW_MB     = 100     # MB  — long flow size
SHORT_DEADLINE   = 0.5    # s   — 500 ms deadline
IPERF_PORT_BASE  = 5200   # base port for long-flow servers
INCAST_PORT_BASE = 5400   # ports 5400-5407 for incast flows
CONTROLLER_REST  = "http://127.0.0.1:8080"
WAIT_AFTER_START = 12     # s   — let controller learn topology


# ── Helpers ───────────────────────────────────────────────────────────────────

def run_iperf3_server(host, port):
    host.cmd(
        f"iperf3 -s -p {port} -D "
        f"--logfile /tmp/iperf3_server_{host.name}_{port}.log"
    )


def wait_for_port(host, port, retries=30, interval=0.3):
    for _ in range(retries):
        out = host.cmd(f"ss -tlnp 2>/dev/null | grep :{port}")
        if str(port) in out:
            return True
        time.sleep(interval)
    print(f"[WARN] Port {port} on {host.name} never became ready")
    return False


def fix_dctcp(net):
    """Apply DCTCP inside each host's network namespace via host.cmd()."""
    for host in net.hosts:
        host.cmd("sysctl -w net.ipv4.tcp_ecn=1")
        host.cmd("sysctl -w net.ipv4.tcp_ecn_fallback=0")
        host.cmd("sysctl -w net.ipv4.tcp_congestion_control=dctcp")
        host.cmd("sysctl -w net.ipv4.tcp_rto_min=5 2>/dev/null || true")
    cc = net.hosts[0].cmd("sysctl -n net.ipv4.tcp_congestion_control").strip()
    print(f"[INFO] TCP congestion control on h0: {cc}")


def run_short_flow(src_host, dst_ip, port, size_kb, result_list, idx):
    # Keep the cmd execution as it is
    out = src_host.cmd(
        f"iperf3 -c {dst_ip} -p {port} "
        f"-n {size_kb}K -J --connect-timeout 3000 2>/dev/null"
    )

    try:
        data        = json.loads(out)
        throughput  = data["end"]["sum_sent"]["bits_per_second"] / 1e6
        retransmits = data["end"]["sum_sent"].get("retransmits", 0)
        
        # --- CHANGE 3: Use iperf3's internal clock instead of time.time() ---
        # This gets the actual network duration in seconds
        fct = data["end"]["sum_sent"]["seconds"] 
        # --------------------------------------------------------------------

    except Exception as e:
        # If iperf3 fails, we fall back to a "failed" state
        fct = 999.0 
        throughput  = 0.0
        retransmits = 0

    result_list[idx] = {
        "flow_type":       "short",
        "src":             src_host.name,
        "dst_port":        port,
        "fct_s":           round(fct, 4),
        "throughput_mbps": round(throughput, 3),
        "missed_deadline": fct > SHORT_DEADLINE,
        "retransmits":     retransmits,
    }


def run_long_flow(src_host, dst_ip, port, size_mb):
    t_start = time.time()
    out = src_host.cmd(
        f"timeout 20 iperf3 -c {dst_ip} -p {port} " # Add 'timeout 20'
        f"-n {size_mb}M -J --connect-timeout 3000 2>/dev/null"
    )
    t_end = time.time()
    fct   = t_end - t_start

    try:
        data        = json.loads(out)
        throughput  = data["end"]["sum_sent"]["bits_per_second"] / 1e6
        retransmits = data["end"]["sum_sent"].get("retransmits", 0)
    except Exception as e:
        print(f"[DEBUG] long flow parse error {src_host.name}: {e}")
        print(f"[DEBUG] raw: {repr(out[:400])}")
        throughput  = 0.0
        retransmits = 0

    return {
        "flow_type":       "long",
        "src":             src_host.name,
        "fct_s":           round(fct, 4),
        "throughput_mbps": round(throughput, 3),
        "retransmits":     retransmits,
    }


def poll_controller_metrics():
    try:
        r = requests.get(f"{CONTROLLER_REST}/metrics", timeout=2)
        if r.status_code == 200:
            return r.json()
    except Exception:
        pass
    return {"reroute_count": 0, "metrics_log": []}


# ── Main experiment ───────────────────────────────────────────────────────────

def run_experiment(mode, out_path):
    setLogLevel("warning")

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

    # Fix HTB quantum warnings
    for sw in net.switches:
        for intf in sw.intfList():
            if intf.name == "lo":
                continue
            subprocess.run(
                f"tc qdisc replace dev {intf.name} root handle 1: htb r2q 1",
                shell=True, stderr=subprocess.DEVNULL
            )

    # Apply DCTCP inside each host namespace
    fix_dctcp(net)

    print(f"[INFO] Waiting {WAIT_AFTER_START}s for controller topology learning...")
    time.sleep(WAIT_AFTER_START)

    # Full pingall to populate all ARP tables and controller flow entries
    print("[INFO] Running pingall...")
    net.pingAll(timeout=3)
    time.sleep(3)  # extra settle time after pingall

    hosts = {h.name: h for h in net.hosts}

    # ── Traffic plan ──────────────────────────────────────────────────────────
    # Strict host separation — no host used in more than one concurrent role:
    #
    #   Long flow sources : h8, h9, h10, h11      (edge2)
    #   Long flow dests   : h12, h13, h14, h15    (edge3) — receive only
    #   Short flow sources: h4, h5, h6, h7        (edge1)
    #   Short flow dest   : h0                    (edge0) — dedicated, receive only
    #
    # h0 is on a completely separate edge switch from all long-flow traffic,
    # ensuring the controller has a clean path to it with no interference.

    long_flow_pairs = [
        ("h8",  "h12"),
        ("h9",  "h13"),
        ("h10", "h14"),
        ("h11", "h15"),
    ]
    incast_dst  = "h0"
    incast_srcs = ["h4", "h5", "h6", "h7"]   # 4 senders on edge1

    dst_host = hosts[incast_dst]
    dst_ip   = dst_host.IP()

    # Pre-warm flow tables: ping each incast sender → receiver so the
    # controller installs forwarding rules BEFORE iperf3 clients fire.
    # Without this, the first TCP SYN from each sender triggers a slow
    # PacketIn round-trip to the controller, causing connect timeouts.
    print("[INFO] Pre-warming flow tables for incast paths...")
    for src_name in incast_srcs:
        result = hosts[src_name].cmd(f"ping -c3 -W2 {dst_ip}")
        loss_line = [l for l in result.splitlines() if "packet loss" in l]
        print(f"[INFO]   {src_name} → {incast_dst}: {loss_line[0] if loss_line else 'no output'}")
    time.sleep(1)

    # ── Start iperf3 servers ──────────────────────────────────────────────────
    print("[INFO] Starting iperf3 servers...")

    for _, dst_name in long_flow_pairs:
        port = IPERF_PORT_BASE + int(dst_name[1:])
        run_iperf3_server(hosts[dst_name], port)

    for i in range(len(incast_srcs)):
        port = INCAST_PORT_BASE + i
        dst_host.cmd(
            f"iperf3 -s -p {port} -D "
            f"--logfile /tmp/iperf3_incast_{port}.log"
        )

    print("[INFO] Waiting for servers to be ready...")
    for i in range(len(incast_srcs)):
        wait_for_port(dst_host, INCAST_PORT_BASE + i)
    for _, dst_name in long_flow_pairs:
        wait_for_port(hosts[dst_name], IPERF_PORT_BASE + int(dst_name[1:]))
    print("[INFO] All servers ready.")

    # ── Long flows ────────────────────────────────────────────────────────────
    print(f"[INFO] Starting {len(long_flow_pairs)} long flows ({LONG_FLOW_MB} MB)...")
    long_results = []
    long_lock    = threading.Lock()
    long_threads = []

    def _long_worker(src_name, dst_name):
        d_ip   = hosts[dst_name].IP()
        d_port = IPERF_PORT_BASE + int(dst_name[1:])
        res    = run_long_flow(hosts[src_name], d_ip, d_port, LONG_FLOW_MB)
        with long_lock:
            long_results.append(res)

    for src_name, dst_name in long_flow_pairs:
        t = threading.Thread(target=_long_worker, args=(src_name, dst_name))
        t.daemon = True
        long_threads.append(t)

    for t in long_threads:
        t.start()

    time.sleep(5)   # let long flows ramp up

    # ── Short flows / TCP Incast ──────────────────────────────────────────────
    print(
        f"[INFO] Firing {len(incast_srcs)} incast flows → {incast_dst} "
        f"({SHORT_FLOW_KB} KB, deadline={SHORT_DEADLINE*1000:.0f} ms)..."
    )

    short_results = [None] * len(incast_srcs)
    short_threads = []

    for idx, src_name in enumerate(incast_srcs):
        port = INCAST_PORT_BASE + idx
        t = threading.Thread(
            target=run_short_flow,
            args=(hosts[src_name], dst_ip, port,
                  SHORT_FLOW_KB, short_results, idx),
        )
        short_threads.append(t)

    t_incast_start = time.time()
    for t in short_threads:
        t.start()
    for t in short_threads:
        t.join(timeout=30)
    t_incast_end = time.time()

    for t in long_threads:
        t.join(timeout=60)

    ctrl_metrics = poll_controller_metrics()

    # ── Aggregate ─────────────────────────────────────────────────────────────
    short_valid = [r for r in short_results if r is not None]
    long_valid  = [r for r in long_results  if r]

    short_fcts  = [r["fct_s"] * 1000 for r in short_valid]
    long_fcts   = [r["fct_s"] * 1000 for r in long_valid]
    short_tputs = [r["throughput_mbps"] for r in short_valid]
    long_tputs  = [r["throughput_mbps"] for r in long_valid]
    missed      = sum(1 for r in short_valid if r["missed_deadline"])
    retransmits = sum(r.get("retransmits", 0) for r in short_valid)

    def safe_avg(lst): return round(sum(lst) / len(lst), 3) if lst else 0
    def safe_p99(lst):
        if not lst:
            return 0
        s = sorted(lst)
        return round(s[int(len(s) * 0.99)], 3)

    summary = {
        "mode":                      mode,
        "short_flow_count":          len(short_valid),
        "long_flow_count":           len(long_valid),
        "avg_short_fct_ms":          safe_avg(short_fcts),
        "p99_short_fct_ms":          safe_p99(short_fcts),
        "avg_long_fct_ms":           safe_avg(long_fcts),
        "avg_short_throughput_mbps": safe_avg(short_tputs),
        "avg_long_throughput_mbps":  safe_avg(long_tputs),
        "deadline_misses":           missed,
        "deadline_miss_rate_pct":    round(missed / max(len(short_valid), 1) * 100, 1),
        "total_retransmits":         retransmits,
        "incast_window_ms":          round((t_incast_end - t_incast_start) * 1000, 1),
        "reroutes":                  ctrl_metrics.get("reroute_count", 0),
        "short_flow_details":        short_valid,
        "long_flow_details":         long_valid,
        "controller_metrics":        ctrl_metrics.get("metrics_log", [])[-10:],
    }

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

    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w") as f:
        json.dump(summary, f, indent=2)
    print(f"[INFO] Results saved → {out_path}")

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
