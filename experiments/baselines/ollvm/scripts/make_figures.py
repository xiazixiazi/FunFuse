#!/usr/bin/env python3
"""v4 figure: boxplot of object-level .text ratio per variant.

Reads the v3 per-object CSVs (data/text_ratio_v3/<pkg>.O2.<variant>.csv),
pools all canonical (de-duplicated) objects of the 11 packages per variant.
Also marks the v4 aggregate R_B (mean over packages) for each variant.

Usage: python3 scripts/make_figures.py
"""
import csv
import glob
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from plot_style import PALETTE, INK, INK2, style_ax, save
import matplotlib.pyplot as plt
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, ".."))
V3 = os.path.join(ROOT, "data")
OUT = os.path.join(ROOT, "figures")

VARIANTS = ["sub", "bcf", "fla", "ollvm"]
LABELS = {"sub": "sub", "bcf": "bcf (30% BB)", "fla": "fla", "ollvm": "ollvm"}
# v4 aggregate R_B (mean over packages), from data/v4_aggregates.csv
RB = {}
p = os.path.join(ROOT, "data", "v4_aggregates.csv")
if os.path.exists(p):
    for r in csv.DictReader(open(p)):
        RB[r["variant"]] = float(r["text_ratio_o_mean"])


def load(variant):
    ratios = []
    for path in glob.glob(os.path.join(V3, "text_ratio_v3",
                                       f"*.O2.{variant}.csv")):
        with open(path) as f:
            for r in csv.DictReader(f):
                if r.get("canonical") == "1" and r.get("ratio"):
                    ratios.append(float(r["ratio"]))
    return ratios


data = [np.array(load(v)) for v in VARIANTS]
fig, ax = plt.subplots(figsize=(4.6, 2.9))
bp = ax.boxplot(data, tick_labels=[LABELS[v] for v in VARIANTS],
                widths=0.5, showfliers=False, patch_artist=True,
                medianprops=dict(color=INK, linewidth=1.1))
for patch, v in zip(bp["boxes"], VARIANTS):
    patch.set_facecolor(PALETTE[VARIANTS.index(v)])
    patch.set_edgecolor(INK2)
    patch.set_linewidth(0.6)
for v, d in zip(VARIANTS, data):
    i = VARIANTS.index(v)
    if len(d):
        # annotate the SAME value as the v4 table: byte-weighted R_B
        # (sum obf .text / sum base .text over canonical objects)
        if v in RB:
            ax.annotate(f"R_B {RB[v]:.2f}x", (i + 1, RB[v]),
                        ha="center", va="bottom", fontsize=7, color=INK)
            ax.scatter(i + 1, RB[v], marker="D", s=26, facecolor="white",
                       edgecolor=INK, linewidth=0.9, zorder=5,
                       label="R_B (byte-weighted, as in v4 table)"
                       if i == 0 else None)
        # per-object median as a secondary annotation (box center)
        ax.annotate(f"obj median {np.median(d):.2f}x", (i + 1, np.median(d)),
                    ha="center", va="top", fontsize=6, color=INK2)
ax.axhline(1.0, color=INK2, linewidth=0.7, linestyle="--")
ax.set_yscale("log")
ax.set_ylabel("object-level .text ratio (obf / base)")
ax.set_title("v4 .text ratio distribution per variant (11 packages, "
             "per-object; diamond+label = table R_B)")
if RB:
    ax.legend(frameon=False, fontsize=6.5, loc="upper left")
style_ax(ax)
os.makedirs(OUT, exist_ok=True)
save(fig, os.path.join(OUT, "v4_text_ratio_boxplot"))
print(f"objects per variant: " +
      ", ".join(f"{v}={len(d)}" for v, d in zip(VARIANTS, data)))
