#!/usr/bin/env python3
"""
plot_results.py
Reads sweep_results.csv (and ecn_sweep.csv) produced by run_sweeps.sh
and generates publication-quality comparison figures.

Usage:
    python3 plot_results.py [--results-dir results/] [--out-dir results/]

Figures produced:
    fig1_throughput_vs_senders.png
    fig2_delay_vs_senders.png
    fig3_jitter_vs_senders.png
    fig4_pdr_vs_senders.png
    fig5_loss_vs_senders.png
    fig6_throughput_vs_deadline.png
    fig7_delay_vs_deadline.png
    fig8_throughput_vs_ecn.png
    fig9_all_metrics_fixed.png   (bar chart at nSenders=20, deadline=200ms)
"""

import argparse
import os
import sys

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import matplotlib.ticker as mticker
import numpy as np
import pandas as pd

PROTOCOLS   = ["DCTCP", "D2TCP", "SDN-D2TCP", "SDN-D2TCP-MOD"]
COLORS      = {"DCTCP": "#4878d0", "D2TCP": "#ee854a",
               "SDN-D2TCP": "#6acc65", "SDN-D2TCP-MOD": "#d65f5f"}
MARKERS     = {"DCTCP": "o", "D2TCP": "s", "SDN-D2TCP": "^", "SDN-D2TCP-MOD": "D"}
LINESTYLES  = {"DCTCP": "-", "D2TCP": "--", "SDN-D2TCP": "-.", "SDN-D2TCP-MOD": ":"}

plt.rcParams.update({
    "font.family":       "DejaVu Sans",
    "font.size":         11,
    "axes.spines.top":   False,
    "axes.spines.right": False,
    "axes.grid":         True,
    "grid.alpha":        0.35,
    "grid.linestyle":    "--",
    "legend.framealpha": 0.7,
    "figure.dpi":        150,
})


def load(path):
    if not os.path.exists(path):
        print(f"  [warn] {path} not found, skipping.")
        return pd.DataFrame()
    df = pd.read_csv(path)
    df.columns = df.columns.str.strip()
    return df


def line_plot(ax, df, x_col, y_col, ylabel, title, protos=None):
    protos = protos or PROTOCOLS
    for proto in protos:
        sub = df[df["protocol"] == proto].sort_values(x_col)
        if sub.empty:
            continue
        ax.plot(sub[x_col], sub[y_col],
                color=COLORS[proto],
                marker=MARKERS[proto],
                linestyle=LINESTYLES[proto],
                linewidth=1.8,
                markersize=5,
                label=proto)
    ax.set_ylabel(ylabel)
    ax.set_title(title, fontsize=12, pad=8)
    ax.legend(fontsize=9)


def bar_chart(ax, values_dict, ylabel, title):
    x      = np.arange(len(PROTOCOLS))
    width  = 0.55
    bars   = ax.bar(x, [values_dict.get(p, 0) for p in PROTOCOLS],
                    width=width,
                    color=[COLORS[p] for p in PROTOCOLS],
                    edgecolor="white",
                    linewidth=0.8)
    for bar, proto in zip(bars, PROTOCOLS):
        h = bar.get_height()
        ax.text(bar.get_x() + bar.get_width() / 2.0, h * 1.01,
                f"{h:.2f}", ha="center", va="bottom", fontsize=9)
    ax.set_xticks(x)
    ax.set_xticklabels(PROTOCOLS, rotation=15, ha="right", fontsize=9)
    ax.set_ylabel(ylabel)
    ax.set_title(title, fontsize=12, pad=8)


def save(fig, path):
    fig.tight_layout()
    fig.savefig(path, bbox_inches="tight")
    plt.close(fig)
    print(f"  Saved  {path}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--results-dir", default="results")
    ap.add_argument("--out-dir",     default="results")
    args = ap.parse_args()

    rdir = args.results_dir
    odir = args.out_dir
    os.makedirs(odir, exist_ok=True)

    sweep = load(os.path.join(rdir, "sweep_results.csv"))
    ecn   = load(os.path.join(rdir, "ecn_sweep.csv"))

    if sweep.empty and ecn.empty:
        print("No data found. Run run_sweeps.sh first, then re-run this script.")
        sys.exit(1)

    if not sweep.empty:
        sender_df   = sweep[sweep["deadlineMs"] == 200.0]
        deadline_df = sweep[sweep["nSenders"]   == 20]

        # ------------------------------------------------------------------ #
        # Fig 1 – Throughput vs sender count
        # ------------------------------------------------------------------ #
        fig, ax = plt.subplots(figsize=(7, 4))
        line_plot(ax, sender_df, "nSenders", "throughputMbps",
                  "Throughput (Mbps)", "Throughput vs Number of Senders")
        ax.set_xlabel("Number of Senders")
        save(fig, os.path.join(odir, "fig1_throughput_vs_senders.png"))

        # ------------------------------------------------------------------ #
        # Fig 2 – Mean end-to-end delay vs sender count
        # ------------------------------------------------------------------ #
        fig, ax = plt.subplots(figsize=(7, 4))
        line_plot(ax, sender_df, "nSenders", "meanDelayMs",
                  "Mean Delay (ms)", "Mean Delay vs Number of Senders")
        ax.set_xlabel("Number of Senders")
        save(fig, os.path.join(odir, "fig2_delay_vs_senders.png"))

        # ------------------------------------------------------------------ #
        # Fig 3 – Jitter vs sender count
        # ------------------------------------------------------------------ #
        fig, ax = plt.subplots(figsize=(7, 4))
        line_plot(ax, sender_df, "nSenders", "meanJitterMs",
                  "Mean Jitter (ms)", "Jitter vs Number of Senders")
        ax.set_xlabel("Number of Senders")
        save(fig, os.path.join(odir, "fig3_jitter_vs_senders.png"))

        # ------------------------------------------------------------------ #
        # Fig 4 – PDR vs sender count
        # ------------------------------------------------------------------ #
        fig, ax = plt.subplots(figsize=(7, 4))
        line_plot(ax, sender_df, "nSenders", "pdr",
                  "Packet Delivery Ratio (%)", "PDR vs Number of Senders")
        ax.set_xlabel("Number of Senders")
        ax.yaxis.set_major_formatter(mticker.PercentFormatter(xmax=100))
        save(fig, os.path.join(odir, "fig4_pdr_vs_senders.png"))

        # ------------------------------------------------------------------ #
        # Fig 5 – Packet loss vs sender count
        # ------------------------------------------------------------------ #
        fig, ax = plt.subplots(figsize=(7, 4))
        line_plot(ax, sender_df, "nSenders", "lostPackets",
                  "Lost Packets", "Packet Loss vs Number of Senders")
        ax.set_xlabel("Number of Senders")
        save(fig, os.path.join(odir, "fig5_loss_vs_senders.png"))

        # ------------------------------------------------------------------ #
        # Fig 6 – Throughput vs deadline
        # ------------------------------------------------------------------ #
        fig, ax = plt.subplots(figsize=(7, 4))
        line_plot(ax, deadline_df, "deadlineMs", "throughputMbps",
                  "Throughput (Mbps)", "Throughput vs Deadline")
        ax.set_xlabel("Deadline (ms)")
        save(fig, os.path.join(odir, "fig6_throughput_vs_deadline.png"))

        # ------------------------------------------------------------------ #
        # Fig 7 – Delay vs deadline
        # ------------------------------------------------------------------ #
        fig, ax = plt.subplots(figsize=(7, 4))
        line_plot(ax, deadline_df, "deadlineMs", "meanDelayMs",
                  "Mean Delay (ms)", "Mean Delay vs Deadline")
        ax.set_xlabel("Deadline (ms)")
        save(fig, os.path.join(odir, "fig7_delay_vs_deadline.png"))

        # ------------------------------------------------------------------ #
        # Fig 9 – Bar chart of all metrics at baseline (nSenders=20, DL=200ms)
        # ------------------------------------------------------------------ #
        fixed = sweep[(sweep["nSenders"] == 20) & (sweep["deadlineMs"] == 200.0)]
        if not fixed.empty:
            fig, axes = plt.subplots(2, 3, figsize=(14, 8))
            fig.suptitle("Protocol Comparison  —  20 Senders, 200 ms Deadline",
                         fontsize=13, y=1.01)

            metrics = [
                ("throughputMbps", "Throughput (Mbps)"),
                ("meanDelayMs",    "Mean Delay (ms)"),
                ("meanJitterMs",   "Mean Jitter (ms)"),
                ("pdr",            "PDR (%)"),
                ("lostPackets",    "Lost Packets"),
                ("rxPackets",      "Received Packets"),
            ]
            for ax, (col, label) in zip(axes.flat, metrics):
                vals = {row["protocol"]: row[col]
                        for _, row in fixed.iterrows()
                        if row["protocol"] in PROTOCOLS}
                bar_chart(ax, vals, label, label)
            save(fig, os.path.join(odir, "fig9_all_metrics_fixed.png"))

    # ---------------------------------------------------------------------- #
    # Fig 8 – Throughput vs ECN threshold K
    # ---------------------------------------------------------------------- #
    if not ecn.empty:
        fig, ax = plt.subplots(figsize=(7, 4))
        line_plot(ax, ecn, "ecnThreshold" if "ecnThreshold" in ecn.columns
                  else "nSenders",
                  "throughputMbps",
                  "Throughput (Mbps)", "Throughput vs ECN Threshold K")
        ax.set_xlabel("ECN Threshold K (packets)")
        save(fig, os.path.join(odir, "fig8_throughput_vs_ecn.png"))

    print("\nAll figures written to", odir)


if __name__ == "__main__":
    main()
