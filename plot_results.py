"""
plot_results.py
===============
Reads results/dctcp.json, results/d2tcp.json, results/sdn_d2tcp.json
and produces a multi-panel comparison figure + terminal summary table.

Run AFTER all three experiments have completed:
    python3 plot_results.py
"""

import json
import os
import sys
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import matplotlib.patches as mpatches
from matplotlib.gridspec import GridSpec

RESULT_FILES = {
    "dctcp":     "results/dctcp.json",
    "d2tcp":     "results/d2tcp.json",
    "sdn_d2tcp": "results/sdn_d2tcp.json",
}

LABELS = {
    "dctcp":     "DCTCP",
    "d2tcp":     "D2TCP",
    "sdn_d2tcp": "SDN-D2TCP\n(Proposed)",
}
COLORS = {
    "dctcp":     "#d64045",
    "d2tcp":     "#e58c1a",
    "sdn_d2tcp": "#1e6bcc",
}

# ── Load data ─────────────────────────────────────────────────────────────────

def load_results():
    data = {}
    for key, path in RESULT_FILES.items():
        if not os.path.exists(path):
            print(f"WARNING: {path} not found — skipping {key}")
            continue
        with open(path) as f:
            data[key] = json.load(f)
    if not data:
        print("No result files found. Run run_all_experiments.sh first.")
        sys.exit(1)
    return data


# ── Plot helpers ──────────────────────────────────────────────────────────────

def bar_group(ax, schemes, values, ylabel, title,
              lower_better=True, fmt=".1f", unit=""):
    x    = np.arange(len(schemes))
    bars = ax.bar(
        x, values,
        color=[COLORS[s] for s in schemes],
        width=0.5, edgecolor="white", linewidth=1.5,
        zorder=3,
    )
    ax.set_xticks(x)
    ax.set_xticklabels([LABELS[s] for s in schemes], fontsize=9)
    ax.set_ylabel(ylabel, fontsize=9)
    ax.set_title(title, fontsize=10, fontweight="bold", pad=6)
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)
    ax.yaxis.grid(True, linestyle="--", alpha=0.45, zorder=0)
    ax.set_axisbelow(True)

    best_val = min(values) if lower_better else max(values)
    for bar, val in zip(bars, values):
        is_best = abs(val - best_val) < 1e-9
        fc = bar.get_facecolor()
        ax.text(
            bar.get_x() + bar.get_width() / 2,
            bar.get_height() + max(values) * 0.025,
            f"{val:{fmt}}{unit}",
            ha="center", va="bottom", fontsize=9,
            fontweight="bold" if is_best else "normal",
        )
        if is_best:
            bar.set_edgecolor("#00c896")
            bar.set_linewidth(2.8)


def cdf_plot(ax, data, key_fcts, xlabel, title):
    for scheme, result in data.items():
        fcts = [r[key_fcts] * 1000 for r in result.get("short_flow_details", [])
                if r is not None]
        if not fcts:
            continue
        fcts_sorted = sorted(fcts)
        cdf = np.arange(1, len(fcts_sorted) + 1) / len(fcts_sorted)
        ax.plot(fcts_sorted, cdf, label=LABELS[scheme],
                color=COLORS[scheme], linewidth=2)

    ax.axvline(50, color="#888", linestyle="--", linewidth=1.2, label="50 ms deadline")
    ax.set_xlabel(xlabel, fontsize=9)
    ax.set_ylabel("CDF", fontsize=9)
    ax.set_title(title, fontsize=10, fontweight="bold", pad=6)
    ax.legend(fontsize=8, framealpha=0.7)
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)
    ax.yaxis.grid(True, linestyle="--", alpha=0.4)
    ax.set_ylim(0, 1.05)
    ax.set_xlim(left=0)


# ── Main ──────────────────────────────────────────────────────────────────────

def main():
    data    = load_results()
    schemes = [s for s in ["dctcp", "d2tcp", "sdn_d2tcp"] if s in data]

    # ── Terminal summary ──────────────────────────────────────────────────────
    print(f"\n{'='*80}")
    print(f"  SDN-D2TCP Mininet Experiment Results")
    print(f"{'='*80}")
    hdr = f"{'Metric':<30} " + " ".join(f"{LABELS[s].replace(chr(10),' '):<18}" for s in schemes)
    print(hdr)
    print("─" * 80)

    metrics_to_print = [
        ("avg_short_fct_ms",          "Avg Short FCT (ms)"),
        ("p99_short_fct_ms",          "P99 Short FCT (ms)"),
        ("avg_long_fct_ms",           "Avg Long FCT (ms)"),
        ("avg_short_throughput_mbps", "Short Flow Tput (Mbps)"),
        ("avg_long_throughput_mbps",  "Long Flow Tput (Mbps)"),
        ("deadline_miss_rate_pct",    "Deadline Miss Rate (%)"),
        ("total_retransmits",         "Total Retransmits"),
        ("reroutes",                  "Controller Reroutes"),
    ]
    for key, label in metrics_to_print:
        row = f"{label:<30} "
        vals = [data[s].get(key, 0) for s in schemes]
        for v in vals:
            row += f"{v:<18.1f}"
        print(row)
    print(f"{'='*80}\n")

    # ── Figure ────────────────────────────────────────────────────────────────
    fig = plt.figure(figsize=(15, 10))
    fig.patch.set_facecolor("#fafafa")
    gs  = GridSpec(2, 3, figure=fig, hspace=0.45, wspace=0.38)

    ax1 = fig.add_subplot(gs[0, 0])
    ax2 = fig.add_subplot(gs[0, 1])
    ax3 = fig.add_subplot(gs[0, 2])
    ax4 = fig.add_subplot(gs[1, 0])
    ax5 = fig.add_subplot(gs[1, 1])
    ax6 = fig.add_subplot(gs[1, 2])

    # 1. Avg short FCT
    bar_group(ax1, schemes,
              [data[s].get("avg_short_fct_ms", 0) for s in schemes],
              "Delay (ms)", "Avg Short Flow Completion Time ↓",
              lower_better=True, unit=" ms")

    # 2. Deadline miss rate
    bar_group(ax2, schemes,
              [data[s].get("deadline_miss_rate_pct", 0) for s in schemes],
              "Miss Rate (%)", "Deadline Miss Rate ↓  (deadline=50ms)",
              lower_better=True, unit="%")

    # 3. Avg long flow throughput
    bar_group(ax3, schemes,
              [data[s].get("avg_long_throughput_mbps", 0) for s in schemes],
              "Throughput (Mbps)", "Long Flow Throughput ↑",
              lower_better=False, unit=" Mbps")

    # 4. CDF of short FCTs
    cdf_plot(ax4, data, "fct_s",
             "Flow Completion Time (ms)",
             "CDF of Short Flow FCT")

    # 5. Total retransmits
    bar_group(ax5, schemes,
              [data[s].get("total_retransmits", 0) for s in schemes],
              "Retransmits", "Total TCP Retransmits ↓",
              lower_better=True, fmt=".0f")

    # 6. Summary table
    ax6.axis("off")
    col_labels = ["Metric"] + [LABELS[s].replace("\n", " ") for s in schemes]
    rows = []
    for key, label in metrics_to_print:
        row = [label] + [f"{data[s].get(key, 0):.1f}" for s in schemes]
        rows.append(row)

    tbl = ax6.table(
        cellText=rows,
        colLabels=col_labels,
        cellLoc="center",
        loc="center",
        bbox=[0, 0, 1, 1],
    )
    tbl.auto_set_font_size(False)
    tbl.set_fontsize(8)
    for (r, c), cell in tbl.get_celld().items():
        if r == 0:
            cell.set_facecolor("#1a2035")
            cell.set_text_props(color="white", fontweight="bold")
        elif c == len(schemes) and "sdn_d2tcp" in schemes:
            cell.set_facecolor("#dceeff")  # highlight SDN-D2TCP column
        elif r % 2 == 0:
            cell.set_facecolor("#f0f0f0")
        cell.set_edgecolor("#cccccc")
    ax6.set_title("Full Results Table\n(blue = SDN-D2TCP, green border = best)",
                  fontsize=9, fontweight="bold", pad=6)

    # Legend patches
    patches = [mpatches.Patch(color=COLORS[s], label=LABELS[s].replace("\n", " "))
               for s in schemes]

    fig.suptitle(
        "SDN-D2TCP vs D2TCP vs DCTCP — Mininet Emulation Results\n"
        "Paper: 'Research on Congestion Control Link Algorithm of Computer Network Based on SDN'  "
        "(ACEDPI 2023)",
        fontsize=11, fontweight="bold", y=1.01,
    )
    fig.legend(handles=patches, loc="lower center", ncol=3,
               fontsize=9, framealpha=0.8, bbox_to_anchor=(0.5, -0.02))

    out = "results/sdn_d2tcp_mininet_results.png"
    os.makedirs("results", exist_ok=True)
    plt.savefig(out, dpi=150, bbox_inches="tight", facecolor=fig.get_facecolor())
    print(f"Plot saved → {out}")
    return out


if __name__ == "__main__":
    main()
