#!/usr/bin/env python3
"""plot_bindiff.py — BinDiff similarity / confidence figure from summary CSV.

Reads the summary CSV written by run_bindiff_exp.py (columns pkg,
similarity_pct, confidence_pct) and writes a grouped horizontal bar chart
sorted by similarity descending with a mean-similarity reference line.

Usage:
  python3 plot_bindiff.py --csv ../../results/bcsd/bindiff/summary_O0.csv
  python3 plot_bindiff.py --csv data/results_bindiff_v4.csv --out results/bcsd/bindiff/fig_bindiff_O0
"""

import argparse
import csv
import os

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

INK = "#2b2b2b"
GRID = "#e3e3e3"
MEAN_LINE = "#7a7a7a"
DARK_BLUE = "#2E75B6"   # similarity
LIGHT_BLUE = "#5BA6E3"  # confidence


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--csv", required=True)
    ap.add_argument("--out", default="", help="output prefix (default: alongside csv)")
    args = ap.parse_args()

    rows = []
    with open(args.csv) as f:
        for r in csv.DictReader(f):
            try:
                rows.append((r["pkg"], float(r["similarity_pct"]),
                             float(r["confidence_pct"])))
            except (KeyError, ValueError):
                continue
    if not rows:
        raise SystemExit(f"[FAIL] no rows in {args.csv}")
    rows.sort(key=lambda x: x[1], reverse=True)
    pkgs = [r[0] for r in rows]
    sim = [r[1] for r in rows]
    conf = [r[2] for r in rows]

    fig, ax = plt.subplots(figsize=(7.6, 5.0), dpi=300)
    y = range(len(pkgs))
    h = 0.36
    ax.barh([i + h / 2 for i in y], sim, height=h, color=DARK_BLUE,
            label="Similarity")
    ax.barh([i - h / 2 for i in y], conf, height=h, color=LIGHT_BLUE,
            label="Confidence")
    for i, (s, c) in enumerate(zip(sim, conf)):
        ax.text(s + 0.8, i + h / 2, f"{s:.1f}", va="center", fontsize=7.2, color=INK)
        ax.text(c + 0.8, i - h / 2, f"{c:.1f}", va="center", fontsize=7.2, color=INK)
    mean_sim = sum(sim) / len(sim)
    ax.axvline(mean_sim, color=MEAN_LINE, lw=1.3, ls=(0, (4, 3)), zorder=3)
    ax.set_yticks(list(y))
    ax.set_yticklabels(pkgs)
    ax.invert_yaxis()
    ax.set_xlim(0, 102)
    ax.set_xlabel("Similarity / Confidence (%)")
    ax.xaxis.grid(True, color=GRID, lw=0.7)
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    ax.legend(frameon=False, loc="lower right", fontsize=8.5)
    fig.tight_layout(pad=0.6)

    prefix = args.out or os.path.splitext(args.csv)[0] + "_fig"
    os.makedirs(os.path.dirname(os.path.abspath(prefix)), exist_ok=True)
    fig.savefig(prefix + ".png", dpi=300)
    fig.savefig(prefix + ".svg")
    print(f"saved: {prefix}.png, {prefix}.svg")


if __name__ == "__main__":
    main()
