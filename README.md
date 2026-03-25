# SDN-D2TCP Mininet Implementation
### Based on: *"Research on Congestion Control Link Algorithm of Computer Network Based on SDN"* (ACEDPI 2023)

---

## Project Structure

```
sdn_mininet/
├── controller/
│   └── sdn_d2tcp_controller.py   ← Ryu OpenFlow controller (paper algorithm)
├── topo/
│   └── fat_tree_topo.py          ← Mininet topology + ECN/DCTCP helpers
├── results/                       ← Created at runtime
├── run_experiment.py             ← Runs one experiment (one mode)
├── run_all_experiments.sh        ← Runs all three schemes sequentially
├── plot_results.py               ← Generates comparison plots
└── README.md
```

---

## How It Maps to the Paper

| Paper concept | Implementation |
|---|---|
| SDN centralized controller | `sdn_d2tcp_controller.py` — Ryu OpenFlow 1.3 |
| Port info collection (Step 1) | `_monitor_loop()` polls every 3 s via `OFPPortStatsRequest` |
| Congestion detection (Step 2) | Link utilisation ≥ 75 % → flagged congested |
| Remove congested link (Step 3) | Congested switch flows are flushed |
| Recalculate shortest path (Step 4) | Controller re-learns routes, bypassing congested ports |
| Reroute suitable flows (Step 5) | New `OFPFlowMod` rules installed with higher priority |
| TCP vs UDP distinction | DCTCP enabled on hosts; UDP flows unconstrained |
| Short flow priority (D2TCP) | Short flows get OpenFlow priority 200 vs long flow priority 100 |
| ECN threshold K | OVS queue `max_queue_size=100`; RED qdisc with ECN marking |
| TCP Incast scenario | 12 concurrent iperf3 senders → 1 receiver |
| Fat-tree topology (Fig. 2) | 1 core, 2 agg, 4 edge switches, 16 hosts |

---

## Prerequisites

### 1. Install Mininet
```bash
# Option A — from package manager (Ubuntu/Debian)
sudo apt-get update
sudo apt-get install -y mininet

# Option B — from source (recommended for latest features)
git clone https://github.com/mininet/mininet
cd mininet && sudo ./util/install.sh -a
```

### 2. Install Open vSwitch
```bash
sudo apt-get install -y openvswitch-switch
sudo service openvswitch-switch start
# Verify:
sudo ovs-vsctl show
```

### 3. Set up a Python 3.9 virtual environment (required for Ryu)

Ryu 4.34 is incompatible with Python 3.12 (the default on Ubuntu 24.04 and Linux Mint 22+). You must use Python 3.9 inside a virtual environment.

```bash
# Add the deadsnakes PPA to get Python 3.9
sudo add-apt-repository ppa:deadsnakes/ppa
sudo apt update
sudo apt install python3.9 python3.9-venv python3.9-distutils -y

# Create the venv inside your project folder
cd ~/Desktop/CN_Project
python3.9 -m venv venv
source venv/bin/activate
```

Your prompt should now show `(venv)`. **Always activate the venv before running anything in this project.**

### 4. Install Ryu and dependencies

With the venv active:
```bash
pip install "setuptools<58"
pip install ryu
pip install eventlet==0.30.2   # newer eventlet breaks Ryu's wsgi module
pip install matplotlib numpy requests

# Verify — should print the Ryu version without errors
ryu-manager --version
```

> **Why these specific versions?** Ryu 4.34 has not been updated since 2020.
> Modern setuptools (≥58) removed `easy_install.get_script_args` which Ryu's
> `setup.py` depends on. eventlet ≥0.31 removed `ALREADY_HANDLED` from
> `eventlet.wsgi` which Ryu's web server imports. Pinning both fixes this.

### 5. Install iperf3
```bash
sudo apt-get install -y iperf3
```

> **Do not run iperf3 as a system daemon.** The experiment script starts iperf3
> servers automatically inside each Mininet host. A system-level iperf3 daemon
> would conflict on the same ports.

### 6. Install Python packages
```bash
pip install matplotlib numpy requests
```

### 6. Verify DCTCP kernel support
```bash
# Should print 'dctcp'
modprobe tcp_dctcp && echo "DCTCP available"
```

---

## Before Every Session

Every time you open a new terminal to work on this project:
```bash
cd ~/Desktop/CN_Project
source venv/bin/activate   # prompt should show (venv)
```

Also verify OVS is running before starting any experiment:
```bash
sudo service openvswitch-switch start
sudo ovs-vsctl show   # should show an empty OVS config with no errors
```

And clean up any leftover Mininet state from previous runs:
```bash
sudo mn -c
```

---

## Running the Experiments

### Option A — Run everything at once (recommended)

```bash
cd ~/Desktop/CN_Project
source venv/bin/activate
sudo env PATH="$PWD/venv/bin:$PATH" bash run_all_experiments.sh
```

The `env PATH=...` part is important — it tells `sudo` to use the venv's
Python 3.9 instead of falling back to the system Python 3.12 (which doesn't
have Ryu installed).

This will:
1. Run DCTCP experiment (~2 min)
2. Run D2TCP experiment (~2 min)
3. Run SDN-D2TCP experiment (~2 min)
4. Generate `results/sdn_d2tcp_mininet_results.png`

### Option B — Run each experiment manually

Open **two terminals**, activate the venv in both.

**Terminal 1 — Start the controller:**
```bash
source venv/bin/activate
ryu-manager controller/sdn_d2tcp_controller.py --mode=dctcp --observe-links
```
Replace `--mode=dctcp` with `--mode=d2tcp` or `--mode=sdn_d2tcp` for the
other experiments.

**Terminal 2 — Run Mininet (note the venv-aware sudo):**
```bash
source venv/bin/activate
sudo env PATH="$PWD/venv/bin:$PATH" python3 run_experiment.py --mode dctcp     --out results/dctcp.json
sudo env PATH="$PWD/venv/bin:$PATH" python3 run_experiment.py --mode d2tcp     --out results/d2tcp.json
sudo env PATH="$PWD/venv/bin:$PATH" python3 run_experiment.py --mode sdn_d2tcp --out results/sdn_d2tcp.json
```

**Then generate plots (no sudo needed):**
```bash
python3 plot_results.py
```

---

## What the Experiments Measure

### Traffic Pattern (TCP Incast Scenario)
- **Long flows** (background): 8 flows × 1 MB, crossing the core switch
  - Creates sustained congestion at the bottleneck links
- **Short flows** (Incast): 12 concurrent flows × 8 KB, all targeting a single host
  - Simulates the many-to-one communication pattern described in the paper
  - Deadline: **50 ms**

### Metrics Collected
| Metric | Description |
|---|---|
| Avg Short FCT | Average flow completion time for 8 KB flows |
| P99 Short FCT | 99th percentile short FCT (tail latency) |
| Deadline Miss Rate | % of short flows that exceeded 50 ms |
| TCP Retransmits | Total retransmissions (indicates congestion severity) |
| Long Flow Throughput | Background flow goodput in Mbps |
| Controller Reroutes | Number of times SDN controller rerouted flows |

### Expected Results (why schemes differ)
- **DCTCP**: All flows treated equally. Short flows queue behind large long-flow buffers → high FCT, many deadline misses.
- **D2TCP**: Short flows get higher OpenFlow priority → faster service, fewer misses, but no path-level relief.
- **SDN-D2TCP** *(paper proposal)*: Priority queuing **+** active rerouting of long flows away from congested links → best short-flow FCT, fewest deadline misses, controller reroutes visible in logs.

---

## Troubleshooting

**"mn: command not found"**
```bash
sudo apt-get install mininet
```

**"RTNETLINK answers: File exists" during startup**
```bash
sudo mn -c   # clean up leftover Mininet state
```

**Ryu fails with "Address already in use"**
```bash
sudo fuser -k 6653/tcp 8080/tcp
```

**"tcp_dctcp: No such file"**
```bash
sudo modprobe tcp_dctcp
# If that fails, your kernel doesn't have DCTCP; install a full kernel:
sudo apt-get install linux-generic
```

**iperf3 returns no JSON / empty results**
- Ensure `iperf3 -v` shows version ≥ 3.1
- Check `/tmp/iperf3_server_*.log` for server errors

---

## Viewing Controller Logs
```bash
# Live port statistics and rerouting events:
tail -f results/ryu_sdn_d2tcp.log

# Controller REST API (while experiment is running):
curl http://127.0.0.1:8080/status | python3 -m json.tool
curl http://127.0.0.1:8080/metrics | python3 -m json.tool
```
