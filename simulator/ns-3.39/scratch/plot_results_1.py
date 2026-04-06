#!/usr/bin/env python3
"""
plot_results.py
---------------
Reads the CSV files produced by run_sweeps.sh and generates
publication-quality comparison figures for the SDN-D2TCP evaluation.

Usage:
    python3 plot_results.py [--results-dir results/] [--out-dir results/figures/]

Figures produced
----------------
EXP 1 — Sender-count sweep (incast severity):
    fig1_throughput_vs_senders.png
    fig2_delay_vs_senders.png          (mean + P95 + P99)
    fig3_jitter_vs_senders.png
    fig4_deadline_miss_vs_senders.png
    fig5_fct_vs_senders.png            (mean + P95 + P99)
    fig6_pdr_vs_senders.png
    fig7_ecn_queue_vs_senders.png      (ECN mark fraction + mean queue)

EXP 2 — Deadline sweep:
    fig8_miss_rate_vs_deadline.png
    fig9_fct_vs_deadline.png

EXP 3 — Load sweep:
    fig10_throughput_vs_load.png
    fig11_delay_vs_load.png
    fig12_miss_rate_vs_load.png

EXP 4 — ECN threshold K sweep:
    fig13_throughput_vs_ecn.png
    fig14_delay_vs_ecn.png

EXP 5 — Mixed workload:
    fig15_mixed_fct_vs_senders.png
    fig16_mixed_miss_vs_senders.png

EXP 6 — Baseline bar chart summary:
    fig17_baseline_summary.png

Additionally:
    fig18_utilisation_vs_load.png      (link utilisation efficiency across loads)
"""

import argparse
import os
import sys

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import matplotlib.ticker as mticker
import matplotlib.patches as mpatches
import numpy as np
import pandas as pd

# ---------------------------------------------------------------------------
# Style constants
# ---------------------------------------------------------------------------
PROTOCOLS  = ["dctcp", "d2tcp", "sdnd2tcp", "sdnd2tcpmod"]
LABELS     = {
    "dctcp":       "DCTCP",
    "d2tcp":       "D2TCP",
    "sdnd2tcp":    "SDN-D2TCP",
    "sdnd2tcpmod": "SDN-D2TCP-Mod",
}
COLORS = {
    "dctcp":       "#4878d0",
    "d2tcp":       "#ee854a",
    "sdnd2tcp":    "#6acc65",
    "sdnd2tcpmod": "#d65f5f",
}
MARKERS = {
    "dctcp":       "o",
    "d2tcp":       "s",
    "sdnd2tcp":    "^",
    "sdnd2tcpmod": "D",
}
LINESTYLES = {
    "dctcp":       "-",
    "d2tcp":       "--",
    "sdnd2tcp":    "-.",
    "sdnd2tcpmod": ":",
}

plt.rcParams.update({
    "font.family":        "DejaVu Sans",
    "font.size":          11,
    "axes.spines.top":    False,
    "axes.spines.right":  False,
    "axes.grid":          True,
    "grid.alpha":         0.3,
    "grid.linestyle":     "--",
    "legend.framealpha":  0.8,
    "legend.fontsize":    9,
    "figure.dpi":         150,
    "lines.linewidth":    2.0,
    "lines.markersize":   6,
})


# ---------------------------------------------------------------------------
# I/O helpers
# ---------------------------------------------------------------------------
def load(path):
    if not os.path.exists(path):
        print(f"  [warn] {path} not found — skipping related figures.")
        return pd.DataFrame()
    df = pd.read_csv(path)
    df.columns = df.columns.str.strip()
    # Normalise protocol names to lowercase
    if "protocol" in df.columns:
        df["protocol"] = df["protocol"].str.lower().str.strip()
    return df


def save(fig, path):
    fig.tight_layout()
    fig.savefig(path, bbox_inches="tight")
    plt.close(fig)
    print(f"  Saved  {path}")


# ---------------------------------------------------------------------------
# Line plot: one series per protocol
# ---------------------------------------------------------------------------
def line_plot(ax, df, x_col, y_col, xlabel, ylabel, title,
              protos=None, pct_formatter=False):
    protos = protos or PROTOCOLS
    for proto in protos:
        sub = df[df["protocol"] == proto].sort_values(x_col)
        if sub.empty:
            continue
        ax.plot(sub[x_col], sub[y_col],
                color=COLORS[proto],
                marker=MARKERS[proto],
                linestyle=LINESTYLES[proto],
                label=LABELS[proto])
    ax.set_xlabel(xlabel)
    ax.set_ylabel(ylabel)
    ax.set_title(title, fontsize=12, pad=8)
    ax.legend()
    if pct_formatter:
        ax.yaxis.set_major_formatter(mticker.PercentFormatter(xmax=1.0))


# ---------------------------------------------------------------------------
# Line plot with shaded band between mean and P99
# ---------------------------------------------------------------------------
def line_plot_with_band(ax, df, x_col, mean_col, p95_col, p99_col,
                        xlabel, ylabel, title, protos=None):
    protos = protos or PROTOCOLS
    for proto in protos:
        sub = df[df["protocol"] == proto].sort_values(x_col)
        if sub.empty or mean_col not in sub.columns:
            continue
        x    = sub[x_col].values
        mean = sub[mean_col].values
        p99  = sub[p99_col].values if p99_col in sub.columns else mean
        ax.plot(x, mean,
                color=COLORS[proto],
                marker=MARKERS[proto],
                linestyle=LINESTYLES[proto],
                label=f"{LABELS[proto]} (mean)")
        ax.fill_between(x, mean, p99,
                         color=COLORS[proto], alpha=0.12,
                         label=f"{LABELS[proto]} (P99 band)")
    ax.set_xlabel(xlabel)
    ax.set_ylabel(ylabel)
    ax.set_title(title, fontsize=12, pad=8)
    # Custom legend: only one entry per protocol
    handles = []
    for proto in protos:
        patch = mpatches.Patch(color=COLORS[proto], label=LABELS[proto])
        handles.append(patch)
    ax.legend(handles=handles)


# ---------------------------------------------------------------------------
# Grouped bar chart (baseline summary)
# ---------------------------------------------------------------------------
def grouped_bar(ax, df, y_col, ylabel, title, pct_scale=False):
    protos = [p for p in PROTOCOLS if not df[df["protocol"] == p].empty]
    values = []
    for proto in protos:
        sub = df[df["protocol"] == proto]
        val = sub[y_col].mean() if not sub.empty else 0.0
        values.append(val * (100.0 if pct_scale else 1.0))

    x     = np.arange(len(protos))
    width = 0.55
    bars  = ax.bar(x, values,
                   width=width,
                   color=[COLORS[p] for p in protos],
                   edgecolor="white",
                   linewidth=0.8)

    for bar, val in zip(bars, values):
        h = bar.get_height()
        ax.text(bar.get_x() + bar.get_width() / 2.0,
                h * 1.015,
                f"{val:.2f}",
                ha="center", va="bottom", fontsize=8.5)

    ax.set_xticks(x)
    ax.set_xticklabels([LABELS[p] for p in protos],
                       rotation=12, ha="right", fontsize=9)
    ax.set_ylabel(ylabel)
    ax.set_title(title, fontsize=11, pad=6)


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--results-dir", default="results")
    ap.add_argument("--out-dir",     default="results/figures")
    args = ap.parse_args()

    rdir = args.results_dir
    odir = args.out_dir
    os.makedirs(odir, exist_ok=True)

    # Load all experiment CSVs
    df1 = load(os.path.join(rdir, "exp1_senders.csv"))
    df2 = load(os.path.join(rdir, "exp2_deadline.csv"))
    df3 = load(os.path.join(rdir, "exp3_load.csv"))
    df4 = load(os.path.join(rdir, "exp4_ecn.csv"))
    df5 = load(os.path.join(rdir, "exp5_mixed.csv"))
    df6 = load(os.path.join(rdir, "exp6_baseline.csv"))

    any_data = not all(d.empty for d in [df1, df2, df3, df4, df5, df6])
    if not any_data:
        print("No CSV data found. Run run_sweeps.sh first.")
        sys.exit(1)

    # ------------------------------------------------------------------ #
    # EXP 1: Sender-count sweep                                           #
    # ------------------------------------------------------------------ #
    if not df1.empty:
        x_col  = "nSenders"
        xlabel = "Number of Senders (N)"

        # Fig 1 — Throughput
        fig, ax = plt.subplots(figsize=(7, 4.2))
        line_plot(ax, df1, x_col, "throughputMbps",
                  xlabel, "Throughput (Mbps)",
                  "Throughput vs Incast Severity")
        save(fig, os.path.join(odir, "fig1_throughput_vs_senders.png"))

        # Fig 2 — Delay with P99 shading
        fig, ax = plt.subplots(figsize=(7, 4.2))
        line_plot_with_band(ax, df1, x_col,
                            "meanDelayMs", "p95DelayMs", "p99DelayMs",
                            xlabel, "End-to-End Delay (ms)",
                            "Mean & P99 Delay vs Incast Severity")
        save(fig, os.path.join(odir, "fig2_delay_vs_senders.png"))

        # Fig 3 — Jitter
        fig, ax = plt.subplots(figsize=(7, 4.2))
        line_plot(ax, df1, x_col, "meanJitterMs",
                  xlabel, "Mean Jitter (ms)",
                  "Jitter vs Incast Severity")
        save(fig, os.path.join(odir, "fig3_jitter_vs_senders.png"))

        # Fig 4 — Deadline miss rate
        fig, ax = plt.subplots(figsize=(7, 4.2))
        line_plot(ax, df1, x_col, "deadlineMissRate",
                  xlabel, "Deadline Miss Rate",
                  "Deadline Miss Rate vs Incast Severity",
                  pct_formatter=True)
        ax.set_ylim(bottom=0)
        save(fig, os.path.join(odir, "fig4_deadline_miss_vs_senders.png"))

        # Fig 5 — FCT with P99 shading
        if "meanFctMs" in df1.columns:
            fig, ax = plt.subplots(figsize=(7, 4.2))
            line_plot_with_band(ax, df1, x_col,
                                "meanFctMs", "p95FctMs", "p99FctMs",
                                xlabel, "Flow Completion Time (ms)",
                                "Mean & P99 FCT vs Incast Severity")
            save(fig, os.path.join(odir, "fig5_fct_vs_senders.png"))

        # Fig 6 — PDR
        fig, ax = plt.subplots(figsize=(7, 4.2))
        line_plot(ax, df1, x_col, "pdr",
                  xlabel, "Packet Delivery Ratio (%)",
                  "PDR vs Incast Severity")
        save(fig, os.path.join(odir, "fig6_pdr_vs_senders.png"))

        # Fig 7 — ECN mark fraction + queue occupancy (twin-axis)
        if "ecnMarkedFraction" in df1.columns:
            fig, ax1 = plt.subplots(figsize=(7, 4.2))
            ax2 = ax1.twinx()
            for proto in PROTOCOLS:
                sub = df1[df1["protocol"] == proto].sort_values(x_col)
                if sub.empty: continue
                ax1.plot(sub[x_col], sub["ecnMarkedFraction"] * 100,
                         color=COLORS[proto], marker=MARKERS[proto],
                         linestyle=LINESTYLES[proto],
                         label=LABELS[proto])
                if "meanQueuePkts" in sub.columns:
                    ax2.plot(sub[x_col], sub["meanQueuePkts"],
                             color=COLORS[proto], linestyle=":", alpha=0.55)
            ax1.set_xlabel(xlabel)
            ax1.set_ylabel("ECN Mark Fraction (%)", color="#333333")
            ax2.set_ylabel("Mean Queue Length (pkts)", color="#777777")
            ax1.set_title("ECN Mark Fraction & Queue Occupancy vs Incast Severity",
                          fontsize=12, pad=8)
            ax1.legend(loc="upper left")
            ax1.spines["top"].set_visible(False)
            ax2.spines["top"].set_visible(False)
            save(fig, os.path.join(odir, "fig7_ecn_queue_vs_senders.png"))

    # ------------------------------------------------------------------ #
    # EXP 2: Deadline sweep                                               #
    # ------------------------------------------------------------------ #
    if not df2.empty:
        x_col  = "deadlineMs"
        xlabel = "Deadline (ms)"

        # Fig 8 — Deadline miss rate
        fig, ax = plt.subplots(figsize=(7, 4.2))
        line_plot(ax, df2, x_col, "deadlineMissRate",
                  xlabel, "Deadline Miss Rate",
                  "Deadline Miss Rate vs Deadline Value",
                  pct_formatter=True)
        ax.invert_xaxis()   # tighter deadlines on the left = harder
        ax.set_xlabel("Deadline (ms)  [ tight → relaxed ]")
        save(fig, os.path.join(odir, "fig8_miss_rate_vs_deadline.png"))

        # Fig 9 — FCT P99 vs deadline
        if "p99FctMs" in df2.columns:
            fig, ax = plt.subplots(figsize=(7, 4.2))
            line_plot(ax, df2, x_col, "p99FctMs",
                      "Deadline (ms)  [ tight → relaxed ]",
                      "P99 Flow Completion Time (ms)",
                      "Tail FCT vs Deadline Value")
            ax.invert_xaxis()
            save(fig, os.path.join(odir, "fig9_fct_vs_deadline.png"))

    # ------------------------------------------------------------------ #
    # EXP 3: Load sweep                                                   #
    # ------------------------------------------------------------------ #
    if not df3.empty:
        x_col  = "loadFraction"
        xlabel = "Offered Load (fraction of bottleneck capacity)"

        # Fig 10 — Throughput vs load
        fig, ax = plt.subplots(figsize=(7, 4.2))
        line_plot(ax, df3, x_col, "throughputMbps",
                  xlabel, "Throughput (Mbps)",
                  "Throughput vs Network Load")
        # Add ideal-throughput reference line
        bw_ref = 100.0  # Mbps
        loads  = sorted(df3[x_col].unique())
        ax.plot([l for l in loads], [l * bw_ref for l in loads],
                "k--", linewidth=1.2, alpha=0.4, label="Ideal (no loss)")
        ax.legend()
        save(fig, os.path.join(odir, "fig10_throughput_vs_load.png"))

        # Fig 11 — Delay vs load
        fig, ax = plt.subplots(figsize=(7, 4.2))
        line_plot_with_band(ax, df3, x_col,
                            "meanDelayMs", "p95DelayMs", "p99DelayMs",
                            xlabel, "End-to-End Delay (ms)",
                            "Mean & P99 Delay vs Network Load")
        save(fig, os.path.join(odir, "fig11_delay_vs_load.png"))

        # Fig 12 — Deadline miss vs load
        fig, ax = plt.subplots(figsize=(7, 4.2))
        line_plot(ax, df3, x_col, "deadlineMissRate",
                  xlabel, "Deadline Miss Rate",
                  "Deadline Miss Rate vs Network Load",
                  pct_formatter=True)
        # Shade the "high congestion" region
        ax.axvspan(0.75, 1.0, color="salmon", alpha=0.10,
                   label="High-congestion zone (>75%)")
        ax.legend()
        save(fig, os.path.join(odir, "fig12_miss_rate_vs_load.png"))

        # Fig 18 — Link utilisation efficiency vs load
        if "linkUtilisation" in df3.columns:
            fig, ax = plt.subplots(figsize=(7, 4.2))
            line_plot(ax, df3, x_col, "linkUtilisation",
                      xlabel, "Link Utilisation (%)",
                      "Link Utilisation vs Network Load")
            ax.plot([l for l in loads], [l * 100 for l in loads],
                    "k--", linewidth=1.2, alpha=0.4, label="Ideal (100% efficiency)")
            ax.legend()
            save(fig, os.path.join(odir, "fig18_utilisation_vs_load.png"))

    # ------------------------------------------------------------------ #
    # EXP 4: ECN threshold K sweep                                        #
    # ------------------------------------------------------------------ #
    if not df4.empty:
        x_col  = "ecnThreshold"
        xlabel = "ECN Threshold K (packets)"

        # Fig 13 — Throughput vs K
        fig, ax = plt.subplots(figsize=(7, 4.2))
        line_plot(ax, df4, x_col, "throughputMbps",
                  xlabel, "Throughput (Mbps)",
                  "Throughput vs ECN Threshold K")
        save(fig, os.path.join(odir, "fig13_throughput_vs_ecn.png"))

        # Fig 14 — Delay vs K
        fig, ax = plt.subplots(figsize=(7, 4.2))
        line_plot(ax, df4, x_col, "meanDelayMs",
                  xlabel, "Mean Delay (ms)",
                  "Mean Delay vs ECN Threshold K")
        save(fig, os.path.join(odir, "fig14_delay_vs_ecn.png"))

    # ------------------------------------------------------------------ #
    # EXP 5: Mixed workload                                               #
    # ------------------------------------------------------------------ #
    if not df5.empty:
        x_col  = "nSenders"
        xlabel = "Number of Senders (N)"

        # Fig 15 — FCT in mixed workload
        if "meanFctMs" in df5.columns:
            fig, ax = plt.subplots(figsize=(7, 4.2))
            line_plot_with_band(ax, df5, x_col,
                                "meanFctMs", "p95FctMs", "p99FctMs",
                                xlabel, "Flow Completion Time (ms)",
                                "Mixed Workload: FCT vs Senders\n"
                                "(50% short 10 KB + 50% long 1 MB)")
            save(fig, os.path.join(odir, "fig15_mixed_fct_vs_senders.png"))

        # Fig 16 — Deadline miss rate in mixed workload
        fig, ax = plt.subplots(figsize=(7, 4.2))
        line_plot(ax, df5, x_col, "deadlineMissRate",
                  xlabel, "Deadline Miss Rate",
                  "Mixed Workload: Deadline Miss Rate vs Senders\n"
                  "(50% short 10 KB + 50% long 1 MB)",
                  pct_formatter=True)
        save(fig, os.path.join(odir, "fig16_mixed_miss_vs_senders.png"))

    # ------------------------------------------------------------------ #
    # EXP 6: Baseline bar-chart summary                                   #
    # ------------------------------------------------------------------ #
    if not df6.empty:
        metric_specs = [
            ("throughputMbps",   "Throughput (Mbps)",         False),
            ("deadlineCompliantThroughputMbps", "Compliant Throughput (Mbps)", False),
            ("meanDelayMs",      "Mean Delay (ms)",           False),
            ("p99DelayMs",       "P99 Delay (ms)",            False),
            ("meanJitterMs",     "Mean Jitter (ms)",          False),
            ("meanFctMs",        "Mean FCT (ms)",             False),
            ("p99FctMs",         "P99 FCT (ms)",              False),
            ("deadlineMissRate", "Deadline Miss Rate",        True),
            ("pdr",              "PDR (%)",                   False),
            ("lostPackets",      "Lost Packets",              False),
        ]
        # Filter to columns that actually exist
        metric_specs = [(c, l, s) for c, l, s in metric_specs
                        if c in df6.columns]

        ncols = 3
        nrows = (len(metric_specs) + ncols - 1) // ncols
        fig, axes = plt.subplots(nrows, ncols,
                                 figsize=(14, 4.5 * nrows))
        fig.suptitle(
            "Protocol Comparison — Baseline: N=20, Deadline=200 ms, Load=80%, K=20",
            fontsize=13, y=1.01)

        for ax, (col, label, pct_scale) in zip(axes.flat, metric_specs):
            grouped_bar(ax, df6, col, label,
                        label.replace(" (ms)", "").replace(" (%)", ""),
                        pct_scale=pct_scale)

        # Hide any unused subplots
        for ax in axes.flat[len(metric_specs):]:
            ax.set_visible(False)

        save(fig, os.path.join(odir, "fig17_baseline_summary.png"))

    # ------------------------------------------------------------------ #
    # Print summary table to stdout
    # ------------------------------------------------------------------ #
    if not df6.empty:
        print("\n  Baseline Summary (N=20, DL=200ms, load=80%, K=20)")
        print("  " + "-" * 72)
        cols = ["protocol", "throughputMbps", "deadlineCompliantThroughputMbps", "meanDelayMs",
                "p99DelayMs", "deadlineMissRate", "pdr"]
        cols = [c for c in cols if c in df6.columns]
        summary = df6[cols].copy()
        if "deadlineMissRate" in summary.columns:
            summary["deadlineMissRate"] = summary["deadlineMissRate"].map(
                lambda x: f"{x*100:.1f}%")
        summary["protocol"] = summary["protocol"].map(
            lambda p: LABELS.get(p, p))
        print(summary.to_string(index=False))
        print()

    print(f"\n  All figures written to:  {odir}\n")


if __name__ == "__main__":
    main()
