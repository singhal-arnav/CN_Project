#!/usr/bin/env python3
"""
plot_results.py
---------------
Visualise the SDN-D2TCP evaluation suite.  Metrics are organised into four
categories used throughout the pipeline:

  1. Flow Completion Performance  (FCT, deadline success, compliant tput)
  2. Delay & Latency               (queue occupancy, end-to-end delay)
  3. Throughput & Utilisation      (incast goodput, BG goodput, link util)
  4. Reliability & Stability       (loss rate, queue oscillation, ECN)

For each experiment we emit:
  * <exp>_cat<k>_<category>.png    one figure per category, one subplot per
                                   metric in that category, four protocol
                                   curves overlaid
  * <exp>_summary.png              big grid of every metric (all categories)
  * <exp>_metrics.csv              wide format (metric x protocol) for
                                   easy spreadsheet inspection

Plus two cross-experiment artefacts:
  * divergence_overview.csv        every (experiment, metric) ranked by how
                                   strongly the four protocols disagree
                                   (max coefficient-of-variation across
                                   sweep points).  Useful to spot which
                                   metrics actually expose differences.
  * divergence_overview.png        bar chart of the same.

Usage:
    python3 plot_results.py --results-dir results/ --out-dir results/figures/

Inputs (produced by run_sweeps.sh):
    results/exp1_senders.csv     sweep var: nSenders
    results/exp2_deadline.csv    sweep var: deadlineMs
    results/exp3_load.csv        sweep var: loadFraction
    results/exp4_ecn.csv         sweep var: ecnThreshold
    results/exp5_mixed.csv       sweep var: nSenders (mixed workload)
    results/exp6_baseline.csv    single point per protocol
    results/exp7_highload.csv    sweep var: loadFraction (Mod vs SDN-D2TCP)
"""

import argparse
import os
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd


# ---------------------------------------------------------------------------
# Protocol palette
# ---------------------------------------------------------------------------
PROTOCOLS = ["dctcp", "d2tcp", "sdnd2tcp", "sdnd2tcpmod"]
PROTOCOL_LABEL = {
    "dctcp":       "DCTCP",
    "d2tcp":       "D2TCP",
    "sdnd2tcp":    "SDN-D2TCP",
    "sdnd2tcpmod": "SDN-D2TCP-Mod",
}
PROTOCOL_COLOR = {
    "dctcp":       "#1f77b4",
    "d2tcp":       "#2ca02c",
    "sdnd2tcp":    "#d62728",
    "sdnd2tcpmod": "#9467bd",
}
PROTOCOL_MARKER = {
    "dctcp":       "o",
    "d2tcp":       "s",
    "sdnd2tcp":    "^",
    "sdnd2tcpmod": "D",
}


# ---------------------------------------------------------------------------
# Metric metadata
#
# Each entry holds:
#   pretty_name  - title-case display name
#   unit         - axis label suffix
#   direction    - "lower" or "higher" (better)
#   category     - 1..4 per the four-category taxonomy
# ---------------------------------------------------------------------------
METRICS = {
    # 1. Flow Completion Performance
    "meanFctMs":                       ("Mean FCT",                  "ms",       "lower",  1),
    "p95FctMs":                        ("P95 FCT",                   "ms",       "lower",  1),
    "p99FctMs":                        ("P99 FCT",                   "ms",       "lower",  1),
    "deadlineMissRate":                ("Deadline Miss Rate",        "fraction", "lower",  1),
    "timeLimitSuccessRate":            ("Time-Limit Success Rate",   "fraction", "higher", 1),
    "deadlineCompliantThroughputMbps": ("Deadline-Compliant Tput",   "Mbps",     "higher", 1),

    # 2. Delay & Latency
    "meanQueuePkts":                   ("Mean Queue Occupancy",      "pkts",     "lower",  2),
    "p99QueuePkts":                    ("P99 Queue Occupancy",       "pkts",     "lower",  2),
    "meanDelayMs":                     ("Mean E2E Delay",            "ms",       "lower",  2),
    "p95DelayMs":                      ("P95 E2E Delay",             "ms",       "lower",  2),
    "p99DelayMs":                      ("P99 E2E Delay",             "ms",       "lower",  2),
    "meanJitterMs":                    ("Mean Jitter",               "ms",       "lower",  2),

    # 3. Throughput & Utilisation
    "throughputMbps":                  ("Incast Goodput",            "Mbps",     "higher", 3),
    "bgThroughputMbps":                ("Background Goodput",        "Mbps",     "higher", 3),
    "linkUtilisation":                 ("Bottleneck Link Util.",     "%",        "higher", 3),

    # 4. Reliability & Stability
    "pdr":                             ("Packet Delivery Ratio",     "%",        "higher", 4),
    "packetLossRate":                  ("Packet Loss Rate",          "fraction", "lower",  4),
    "lostPackets":                     ("Lost Packets",              "count",    "lower",  4),
    "queueStdDevPkts":                 ("Queue Oscillation (stddev)","pkts",     "lower",  4),
    "ecnMarkedFraction":               ("ECN Mark Fraction",         "fraction", "neutral",4),
}

CATEGORY_NAMES = {
    1: "Flow Completion Performance",
    2: "Delay & Latency",
    3: "Throughput & Utilisation",
    4: "Reliability & Stability",
}

# Sweep-axis information per experiment.
EXPERIMENTS = {
    "exp1_senders":  ("nSenders",     "Number of Concurrent Senders",            False),
    "exp2_deadline": ("deadlineMs",   "Per-Flow Deadline (ms)",                  False),
    "exp3_load":     ("loadFraction", "Background Offered Load (fraction)",      False),
    "exp4_ecn":      ("ecnThreshold", "ECN Marking Threshold K (packets)",       False),
    "exp5_mixed":    ("nSenders",     "Number of Concurrent Senders (mixed wl)", False),
    "exp6_baseline": (None,           "Baseline @ N=20, DL=200ms, K=2",          True),
    "exp7_highload": ("loadFraction", "Background Offered Load (high-load regime)", False),
}


# ---------------------------------------------------------------------------
# CSV loading
# ---------------------------------------------------------------------------
def load_csv(path):
    if not os.path.exists(path):
        return None
    df = pd.read_csv(path)
    if "protocol" not in df.columns:
        return None
    return df


def metric_columns(df):
    """All measurable columns (skip identity ones)."""
    skip = {"protocol", "nSenders", "deadlineMs", "loadFraction",
            "ecnThreshold", "mixedWorkload"}
    return [c for c in df.columns if c not in skip and c in METRICS]


# ---------------------------------------------------------------------------
# Per-experiment figures
# ---------------------------------------------------------------------------
def plot_category(df, sweep_col, sweep_label, category_id, out_path,
                  exp_label):
    """One figure for one category: small grid of subplots, one per metric
    in that category, every subplot has all four protocol curves."""
    cat_metrics = [m for m in metric_columns(df)
                   if METRICS[m][3] == category_id]
    if not cat_metrics:
        return

    n = len(cat_metrics)
    cols = min(3, n)
    rows = (n + cols - 1) // cols
    fig, axes = plt.subplots(rows, cols, figsize=(5.5 * cols, 4.0 * rows),
                             squeeze=False)

    for idx, metric in enumerate(cat_metrics):
        ax = axes[idx // cols][idx % cols]
        pretty, unit, direction, _ = METRICS[metric]
        for proto in PROTOCOLS:
            sub = df[df["protocol"] == proto].sort_values(sweep_col)
            if sub.empty:
                continue
            ax.plot(sub[sweep_col], sub[metric],
                    marker=PROTOCOL_MARKER[proto],
                    color=PROTOCOL_COLOR[proto],
                    linewidth=1.8, markersize=6,
                    label=PROTOCOL_LABEL[proto])
        ax.set_title(pretty, fontsize=11)
        ax.set_xlabel(sweep_label, fontsize=9)
        ax.set_ylabel(unit, fontsize=9)
        ax.grid(True, linestyle=":", alpha=0.6)
        if direction != "neutral":
            ax.text(0.02, 0.98, f"({direction} is better)",
                    transform=ax.transAxes, fontsize=8, va="top",
                    color="#555555")

    # Hide unused panels.
    for idx in range(n, rows * cols):
        axes[idx // cols][idx % cols].set_visible(False)

    # Single legend for the figure.
    handles, labels = axes[0][0].get_legend_handles_labels()
    fig.legend(handles, labels, loc="lower center", ncol=4, frameon=False,
               bbox_to_anchor=(0.5, -0.02))
    fig.suptitle(f"{exp_label} -- Category {category_id}: "
                 f"{CATEGORY_NAMES[category_id]}",
                 fontsize=13, y=1.02)
    fig.tight_layout()
    fig.savefig(out_path, dpi=140, bbox_inches="tight")
    plt.close(fig)


def plot_summary_grid(df, sweep_col, sweep_label, out_path, exp_label):
    """Single big grid: every measurable metric as a subplot, ordered by
    category then by name within category."""
    cols_to_plot = sorted(metric_columns(df),
                          key=lambda m: (METRICS[m][3], METRICS[m][0]))
    if not cols_to_plot:
        return
    n = len(cols_to_plot)
    cols = 4
    rows = (n + cols - 1) // cols
    fig, axes = plt.subplots(rows, cols, figsize=(5.0 * cols, 3.5 * rows),
                             squeeze=False)
    last_cat = None
    for idx, metric in enumerate(cols_to_plot):
        ax = axes[idx // cols][idx % cols]
        pretty, unit, direction, cat_id = METRICS[metric]
        for proto in PROTOCOLS:
            sub = df[df["protocol"] == proto].sort_values(sweep_col)
            if sub.empty:
                continue
            ax.plot(sub[sweep_col], sub[metric],
                    marker=PROTOCOL_MARKER[proto],
                    color=PROTOCOL_COLOR[proto],
                    linewidth=1.5, markersize=5,
                    label=PROTOCOL_LABEL[proto])
        title = f"[{cat_id}] {pretty}" if cat_id != last_cat else pretty
        last_cat = cat_id
        ax.set_title(title, fontsize=10)
        ax.set_xlabel(sweep_label, fontsize=8)
        ax.set_ylabel(unit, fontsize=8)
        ax.grid(True, linestyle=":", alpha=0.6)
        ax.tick_params(labelsize=8)
    for idx in range(n, rows * cols):
        axes[idx // cols][idx % cols].set_visible(False)

    handles, labels = axes[0][0].get_legend_handles_labels()
    fig.legend(handles, labels, loc="lower center", ncol=4, frameon=False,
               bbox_to_anchor=(0.5, -0.01))
    fig.suptitle(f"{exp_label} -- All Metrics by Category", fontsize=14,
                 y=1.01)
    fig.tight_layout()
    fig.savefig(out_path, dpi=130, bbox_inches="tight")
    plt.close(fig)


def plot_baseline_bars(df, out_dir):
    """Exp 6 is a single-point comparison: bar-chart per category."""
    for cat_id, cat_name in CATEGORY_NAMES.items():
        cat_metrics = [m for m in metric_columns(df)
                       if METRICS[m][3] == cat_id]
        if not cat_metrics:
            continue
        n = len(cat_metrics)
        cols = min(3, n)
        rows = (n + cols - 1) // cols
        fig, axes = plt.subplots(rows, cols, figsize=(5.0 * cols, 3.8 * rows),
                                 squeeze=False)
        for idx, metric in enumerate(cat_metrics):
            ax = axes[idx // cols][idx % cols]
            pretty, unit, direction, _ = METRICS[metric]
            xs, ys, colors = [], [], []
            for proto in PROTOCOLS:
                sub = df[df["protocol"] == proto]
                if sub.empty:
                    continue
                xs.append(PROTOCOL_LABEL[proto])
                ys.append(float(sub[metric].iloc[0]))
                colors.append(PROTOCOL_COLOR[proto])
            ax.bar(xs, ys, color=colors, edgecolor="#222")
            ax.set_title(pretty, fontsize=10)
            ax.set_ylabel(unit, fontsize=9)
            ax.tick_params(axis="x", labelrotation=20, labelsize=8)
            ax.grid(True, axis="y", linestyle=":", alpha=0.6)
            for tick_x, tick_y in zip(xs, ys):
                ax.text(tick_x, tick_y, f" {tick_y:.3g}",
                        ha="center", va="bottom", fontsize=8,
                        rotation=0)
            if direction != "neutral":
                ax.text(0.02, 0.98, f"({direction} is better)",
                        transform=ax.transAxes, fontsize=8, va="top",
                        color="#555555")
        for idx in range(n, rows * cols):
            axes[idx // cols][idx % cols].set_visible(False)
        fig.suptitle(f"Baseline -- Category {cat_id}: {cat_name}",
                     fontsize=13, y=1.02)
        fig.tight_layout()
        fig.savefig(os.path.join(out_dir,
                                 f"exp6_baseline_cat{cat_id}_"
                                 f"{cat_name.lower().replace(' & ','_').replace(' ','_')}.png"),
                    dpi=140, bbox_inches="tight")
        plt.close(fig)


# ---------------------------------------------------------------------------
# Wide-format CSV per experiment (metric x protocol).
# ---------------------------------------------------------------------------
def write_wide_csv(df, sweep_col, out_path):
    cols = metric_columns(df)
    if sweep_col is None:
        # Single-row baseline.
        wide = df.pivot_table(index=lambda _: "value",
                              columns="protocol",
                              values=cols,
                              aggfunc="first")
        wide.columns = [f"{m}__{p}" for m, p in wide.columns]
        wide.to_csv(out_path)
        return
    wide = df.pivot_table(index=sweep_col,
                          columns="protocol",
                          values=cols,
                          aggfunc="first")
    wide.columns = [f"{m}__{p}" for m, p in wide.columns]
    wide = wide.sort_index()
    wide.to_csv(out_path)


# ---------------------------------------------------------------------------
# Cross-experiment divergence ranking.
# ---------------------------------------------------------------------------
def divergence_table(experiments_data):
    """For each (experiment, metric), measure how much the four protocols
    differ.  We use the maximum coefficient of variation across sweep
    points (cv = stdev / max(|mean|, eps))."""
    rows = []
    eps = 1e-9
    for exp_key, df in experiments_data.items():
        if df is None or df.empty:
            continue
        sweep_col, _, is_baseline = EXPERIMENTS[exp_key]
        cols = metric_columns(df)
        if is_baseline:
            for m in cols:
                vals = df.set_index("protocol")[m].reindex(PROTOCOLS).dropna()
                if len(vals) < 2:
                    continue
                cv = vals.std(ddof=0) / max(abs(vals.mean()), eps)
                rows.append((exp_key, METRICS[m][3], m,
                             METRICS[m][0], float(cv)))
        else:
            sweep_vals = sorted(df[sweep_col].unique())
            for m in cols:
                cvs = []
                for sv in sweep_vals:
                    grp = df[df[sweep_col] == sv].set_index("protocol")[m]
                    grp = grp.reindex(PROTOCOLS).dropna()
                    if len(grp) < 2:
                        continue
                    cv = grp.std(ddof=0) / max(abs(grp.mean()), eps)
                    cvs.append(cv)
                if not cvs:
                    continue
                rows.append((exp_key, METRICS[m][3], m,
                             METRICS[m][0], float(max(cvs))))
    out = pd.DataFrame(rows, columns=["experiment", "category",
                                      "metric_id", "metric", "max_cv"])
    out = out.sort_values(["max_cv", "experiment", "metric_id"],
                          ascending=[False, True, True])
    return out


def plot_divergence_overview(div_df, out_path, top_n=25):
    if div_df.empty:
        return
    top = div_df.head(top_n).iloc[::-1]    # reverse so largest is at top
    labels = [f"[{cat}] {exp.replace('exp','E')} :: {pretty}"
              for exp, cat, pretty in zip(top["experiment"],
                                          top["category"],
                                          top["metric"])]
    cat_color = {1: "#1f77b4", 2: "#ff7f0e", 3: "#2ca02c", 4: "#d62728"}
    colors = [cat_color[c] for c in top["category"]]
    fig, ax = plt.subplots(figsize=(11, max(4, 0.32 * len(top))))
    ax.barh(labels, top["max_cv"], color=colors, edgecolor="#222")
    ax.set_xlabel("Max coefficient of variation across protocols "
                  "(higher = stronger divergence)")
    ax.set_title(f"Top {top_n} divergent (experiment, metric) pairs",
                 fontsize=12)
    ax.grid(True, axis="x", linestyle=":", alpha=0.6)

    # Category legend.
    handles = [plt.Rectangle((0, 0), 1, 1, color=cat_color[c])
               for c in sorted(cat_color)]
    cat_labels = [f"[{c}] {CATEGORY_NAMES[c]}" for c in sorted(cat_color)]
    ax.legend(handles, cat_labels, loc="lower right", fontsize=9)

    fig.tight_layout()
    fig.savefig(out_path, dpi=140, bbox_inches="tight")
    plt.close(fig)


# ---------------------------------------------------------------------------
# Pretty experiment titles for figures.
# ---------------------------------------------------------------------------
EXP_TITLE = {
    "exp1_senders":  "Exp 1: Sender-count sweep",
    "exp2_deadline": "Exp 2: Deadline-tightness sweep",
    "exp3_load":     "Exp 3: Background load sweep",
    "exp4_ecn":      "Exp 4: ECN-threshold sweep",
    "exp5_mixed":    "Exp 5: Mixed workload (short+long) sender sweep",
    "exp6_baseline": "Exp 6: Baseline single-point comparison",
    "exp7_highload": "Exp 7: High-load oscillation -- SDN-D2TCP vs SDN-D2TCP-Mod",
}


# ---------------------------------------------------------------------------
# Driver
# ---------------------------------------------------------------------------
def main():
    p = argparse.ArgumentParser()
    p.add_argument("--results-dir", default="results")
    p.add_argument("--out-dir",     default="results/figures")
    args = p.parse_args()

    os.makedirs(args.out_dir, exist_ok=True)

    experiments_data = {}
    for exp_key in EXPERIMENTS:
        path = os.path.join(args.results_dir, f"{exp_key}.csv")
        df = load_csv(path)
        experiments_data[exp_key] = df
        if df is None:
            print(f"[skip] {path} not found", file=sys.stderr)

    # Per-experiment figures + wide CSVs.
    for exp_key, df in experiments_data.items():
        if df is None or df.empty:
            continue
        sweep_col, sweep_label, is_baseline = EXPERIMENTS[exp_key]
        title = EXP_TITLE[exp_key]

        # Wide-format metric x protocol CSV.
        write_wide_csv(df, sweep_col,
                       os.path.join(args.out_dir, f"{exp_key}_metrics.csv"))

        if is_baseline:
            plot_baseline_bars(df, args.out_dir)
            continue

        # Per-category figures.
        for cat_id, cat_name in CATEGORY_NAMES.items():
            slug = cat_name.lower().replace(" & ", "_").replace(" ", "_")
            out_path = os.path.join(args.out_dir,
                                    f"{exp_key}_cat{cat_id}_{slug}.png")
            plot_category(df, sweep_col, sweep_label, cat_id,
                          out_path, title)

        # All-metrics summary.
        plot_summary_grid(df, sweep_col, sweep_label,
                          os.path.join(args.out_dir,
                                       f"{exp_key}_summary.png"),
                          title)

    # Divergence overview.
    div_df = divergence_table(experiments_data)
    div_csv = os.path.join(args.out_dir, "divergence_overview.csv")
    div_df.to_csv(div_csv, index=False)
    plot_divergence_overview(div_df,
                             os.path.join(args.out_dir,
                                          "divergence_overview.png"))

    print(f"\nWrote figures + tables to {args.out_dir}/")
    if not div_df.empty:
        print("\nTop 10 most-divergent (experiment, metric) pairs:")
        print(div_df.head(10).to_string(index=False))


if __name__ == "__main__":
    main()

