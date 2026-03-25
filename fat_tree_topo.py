"""
fat_tree_topo.py
================
Defines the Mininet topology used for all three experiments.

Layout:
                        [core0]
                       /       \
                  [agg0]       [agg1]
                 /     \       /    \
           [edge0] [edge1] [edge2] [edge3]
            h0-h3  h4-h7  h8-h11 h12-h15

Link capacities:
  core  ↔ agg  : 100 Mbps  (bottleneck — intentionally limited to cause congestion)
  agg   ↔ edge : 100 Mbps
  edge  ↔ host :  100 Mbps

ECN is enabled on all interfaces via kernel sysctl.
TCP DCTCP is enabled where required by each experiment script.
"""

from mininet.topo import Topo
from mininet.net import Mininet
from mininet.node import OVSSwitch, RemoteController
from mininet.link import TCLink
from mininet.log import setLogLevel
from mininet.cli import CLI
import subprocess
import time


class FatTreeTopo(Topo):
    """
    Single-core fat-tree topology.
    All links use TCLink so we can set bandwidth, delay, and queue limits.
    """

    CORE_BW   = 110   # Mbps  — bottleneck between core and aggregation
    AGG_BW    = 100   # Mbps
    EDGE_BW   = 100   # Mbps
    LINK_DELAY = "1ms"
    # Max queue size in packets — small queue forces early ECN/drop
    # Paper uses ECN threshold K; we set max_queue_size so ECN kicks in early
    QUEUE_SIZE = 100  # packets
    # r2q controls HTB quantum size. Default (10) causes "quantum too big"
    # warnings at 100 Mbps. Setting r2q=1500 keeps quantum at 1 MTU (1500 B).
    R2Q = 1500

    def build(self):
        # ── Switches ──────────────────────────────────────────────────────────
        core0 = self.addSwitch("s_core0", dpid="0000000000000010")

        agg0  = self.addSwitch("s_agg0",  dpid="0000000000000020")
        agg1  = self.addSwitch("s_agg1",  dpid="0000000000000021")

        edge0 = self.addSwitch("s_edge0", dpid="0000000000000030")
        edge1 = self.addSwitch("s_edge1", dpid="0000000000000031")
        edge2 = self.addSwitch("s_edge2", dpid="0000000000000032")
        edge3 = self.addSwitch("s_edge3", dpid="0000000000000033")

        # ── Core ↔ Aggregation links (bottleneck) ─────────────────────────────
        core_params = dict(bw=self.CORE_BW, delay=self.LINK_DELAY,
                           max_queue_size=self.QUEUE_SIZE,
                           use_htb=True, r2q=self.R2Q)
        self.addLink(core0, agg0,  **core_params)
        self.addLink(core0, agg1,  **core_params)

        # ── Aggregation ↔ Edge links ───────────────────────────────────────────
        agg_params = dict(bw=self.AGG_BW, delay=self.LINK_DELAY,
                          max_queue_size=self.QUEUE_SIZE,
                          use_htb=True, r2q=self.R2Q)
        self.addLink(agg0, edge0, **agg_params)
        self.addLink(agg0, edge1, **agg_params)
        self.addLink(agg1, edge2, **agg_params)
        self.addLink(agg1, edge3, **agg_params)

        # ── Edge ↔ Host links ─────────────────────────────────────────────────
        host_params = dict(bw=self.EDGE_BW, delay=self.LINK_DELAY,
                           max_queue_size=self.QUEUE_SIZE,
                           use_htb=True, r2q=self.R2Q)
        self.hostmap = {}
        for edge_idx, edge_sw in enumerate([edge0, edge1, edge2, edge3]):
            for h in range(4):
                host_num = edge_idx * 4 + h
                host = self.addHost(
                    f"h{host_num}",
                    ip=f"10.0.0.{host_num + 1}/24",
                    mac=f"00:00:00:00:00:{host_num+1:02x}",
                )
                self.addLink(edge_sw, host, **host_params)


# ── ECN / DCTCP kernel configuration helpers ─────────────────────────────────

def enable_ecn_all(net):
    """Enable ECN on every host (required for DCTCP marking to work)."""
    for host in net.hosts:
        host.cmd("sysctl -w net.ipv4.tcp_ecn=1 > /dev/null")
        host.cmd("sysctl -w net.ipv4.tcp_ecn_fallback=0 > /dev/null")


def enable_dctcp(net):
    """Switch all hosts to the DCTCP congestion-control algorithm."""
    enable_ecn_all(net)
    for host in net.hosts:
        host.cmd("sysctl -w net.ipv4.tcp_congestion_control=dctcp > /dev/null")
        # Reduce min RTO for faster response in emulation
        host.cmd("sysctl -w net.ipv4.tcp_rto_min=5 > /dev/null 2>&1 || true")


def enable_cubic(net):
    """Default TCP (used as baseline reference)."""
    for host in net.hosts:
        host.cmd("sysctl -w net.ipv4.tcp_congestion_control=cubic > /dev/null")


def set_ecn_marking_threshold(net, threshold_pct=50):
    """
    Configure ECN marking threshold on OVS queues via tc.
    threshold_pct: % of max_queue_size at which ECN marks begin
    (approximates paper's 'threshold K' for ECN).
    """
    for sw in net.switches:
        for intf in sw.intfList():
            if intf.name == "lo":
                continue
            # Use RED qdisc for ECN marking, matching paper's ECN threshold K
            max_q  = FatTreeTopo.QUEUE_SIZE
            thresh = int(max_q * threshold_pct / 100)
            cmd = (
                f"tc qdisc change dev {intf.name} parent 1:1 handle 10: "
                f"red limit {max_q * 1500} min {thresh * 1500} "
                f"max {max_q * 1500} avpkt 1500 burst {thresh} "
                f"probability 1.0 ecn 2>/dev/null || true"
            )
            subprocess.run(cmd, shell=True)


# ── Standalone test ───────────────────────────────────────────────────────────

if __name__ == "__main__":
    setLogLevel("info")
    topo = FatTreeTopo()
    net  = Mininet(topo=topo, switch=OVSSwitch, link=TCLink,
                   controller=RemoteController("c0", ip="127.0.0.1", port=6653),
                   autoSetMacs=False, autoStaticArp=True)
    net.start()
    enable_ecn_all(net)
    print("Topology started. Type 'pingall' to test, 'exit' to quit.")
    CLI(net)
    net.stop()
