#!/usr/bin/env python3
"""
Aggregate dataset experiment results into figures and a summary report.
Reads exp_result_<pkg>/{size_comparison.csv,runtime.csv,bindiff.csv} for all
packages and writes figures/ + README.md into
dataset_10_package_tigress_codesize_runtime_test/.
"""

import os
import glob
import json
import pandas as pd
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import seaborn as sns

BASE = os.environ.get("TIGRESS_BASE", os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FIG_DIR = os.path.join(BASE, "figures")
os.makedirs(FIG_DIR, exist_ok=True)
sns.set_style("whitegrid")
plt.rcParams["axes.unicode_minus"] = False
plt.rcParams["font.sans-serif"] = ["DejaVu Sans"]

VARIANTS = ["flatten", "opaque", "flatten_opaque"]
VLAB = {"flatten": "Flatten", "opaque": "Opaque", "flatten_opaque": "Flatten+Opaque"}

pkgs = sorted(os.path.basename(d)[len("exp_result_"):]
              for d in glob.glob(os.path.join(BASE, "exp_result_*"))
              if os.path.isdir(d))

size_rows, rt_rows, bd_rows = [], [], []
for p in pkgs:
    d = os.path.join(BASE, f"exp_result_{p}")
    sc = os.path.join(d, "size_comparison.csv")
    rc = os.path.join(d, "runtime.csv")
    bc = os.path.join(d, "bindiff.csv")
    if os.path.isfile(sc):
        df = pd.read_csv(sc)
        size_rows.append(df)
    if os.path.isfile(rc):
        df = pd.read_csv(rc)
        rt_rows.append(df)
    if os.path.isfile(bc):
        df = pd.read_csv(bc)
        bd_rows.append(df)

df_size = pd.concat(size_rows, ignore_index=True) if size_rows else None
df_rt = pd.concat(rt_rows, ignore_index=True) if rt_rows else None
df_bd = pd.concat(bd_rows, ignore_index=True) if bd_rows else None

summary = []
summary.append("# Tigress dataset experiment summary (12 packages, 2026-10-02)\n")
summary.append("Packages: binutils-2.30, coreutils-8.30, curl-8.15.0, leveldb (C++, skipped), "
              "libpcap-1.10.5, libpng-1.6.39, libxml2-2.9.12, lua-5.4.0, openssl-1.1.1, "
              "sqlite (shell tool), tcpdump-4.99.5, zlib-1.3\n")
summary.append("Config: Tigress 4.0.10, Seed=2025, whole-TU obfuscation "
              "(InitEntropy+Flatten / +InitOpaque(main anchor)+AddOpaque(junk)), "
              "per-TU empty-main+constructor for library TUs, gcc -O2/-O3 per package.\n")
summary.append("## Code expansion (obf / orig)\n")

if df_size is not None:
    df_size["Variant"] = df_size["variant"].map(VLAB)
    metrics = [("text_ratio", ".text"), ("textdata_ratio", ".text+.data"), ("strip_ratio", "stripped ELF size")]
    for col, name in metrics:
        fig, ax = plt.subplots(figsize=(9, 4.5))
        sns.boxplot(data=df_size, x="Variant", y=col, ax=ax, palette="Set2")
        ax.axhline(1, color="r", linestyle="--", lw=1)
        ax.set_title(f"{name} ratio (obf/orig) across packages")
        fig.tight_layout()
        fig.savefig(os.path.join(FIG_DIR, f"size_{col}.pdf"), dpi=300)
        fig.savefig(os.path.join(FIG_DIR, f"size_{col}.png"), dpi=300)
        plt.close(fig)
        g = df_size.groupby("Variant")[col]
        summary.append(f"**{name}**: " + ", ".join(
            f"{v} = {g.get_group(v).mean():.3f} +- {g.get_group(v).std():.3f} (n={len(g.get_group(v))})"
            for v in g.groups))
    summary.append("")

if df_rt is not None:
    df_rt["Variant"] = df_rt["variant"].map(VLAB)
    fig, ax = plt.subplots(figsize=(9, 4.5))
    sns.boxplot(data=df_rt, x="Variant", y="ratio", ax=ax, palette="Set2")
    ax.axhline(1, color="r", linestyle="--", lw=1)
    ax.set_title("Runtime ratio (obf/orig) across packages")
    fig.tight_layout()
    fig.savefig(os.path.join(FIG_DIR, "runtime_boxplot.pdf"), dpi=300)
    fig.savefig(os.path.join(FIG_DIR, "runtime_boxplot.png"), dpi=300)
    plt.close(fig)
    summary.append("## Runtime ratio (obf / orig)\n")
    g = df_rt.groupby("Variant")["ratio"]
    summary.append(", ".join(
        f"{v} = {g.get_group(v).mean():.4f} +- {g.get_group(v).std():.4f} (n={len(g.get_group(v))})"
        for v in g.groups))
    summary.append("")

if df_bd is not None:
    df_bd["Variant"] = df_bd["variant"].map(VLAB)
    fig, axes = plt.subplots(1, 2, figsize=(13, 4.5))
    sns.boxplot(data=df_bd, x="Variant", y="similarity", ax=axes[0], palette="Set2")
    axes[0].set_title("BinDiff similarity (whole stripped ELF)")
    sub = df_bd[df_bd["own_similarity"].notna()]
    sns.boxplot(data=sub, x="Variant", y="own_similarity", ax=axes[1], palette="Set3")
    axes[1].set_title("BinDiff similarity (obfuscated functions only)")
    fig.tight_layout()
    fig.savefig(os.path.join(FIG_DIR, "bindiff_boxplot.pdf"), dpi=300)
    fig.savefig(os.path.join(FIG_DIR, "bindiff_boxplot.png"), dpi=300)
    plt.close(fig)
    summary.append("## BinDiff similarity (stripped ELFs)\n")
    g = df_bd.groupby("Variant")["similarity"]
    summary.append("Whole ELF: " + ", ".join(
        f"{v} = {g.get_group(v).mean():.3f} (n={len(g.get_group(v))})" for v in g.groups))
    sub = df_bd[df_bd["own_similarity"].notna()]
    if len(sub):
        g2 = sub.groupby("Variant")["own_similarity"]
        summary.append("Own functions: " + ", ".join(
            f"{v} = {g2.get_group(v).mean():.3f}" for v in g2.groups))
        g3 = sub.groupby("Variant")["match_rate"]
        summary.append("Match rate: " + ", ".join(
            f"{v} = {g3.get_group(v).mean():.3f}" for v in g3.groups))
    summary.append("")

summary.append("## Per-package details\n")
if df_size is not None:
    for p in pkgs:
        sub = df_size[df_size["pkg"] == p]
        if len(sub):
            summary.append(f"- **{p}**: " + ", ".join(
                f"{row['artifact']}: text={row['text_ratio']:.2f}x, strip={row['strip_ratio']:.2f}x"
                for _, row in sub.iterrows()))
summary.append("\n## Notes\n")
summary.append("- leveldb-main is C++ (Tigress 4.0.10 is C-only) - skipped.")
summary.append("- sqlite: only shell.c obfuscated (9.5MB amalgamation too large for Tigress).")
summary.append("- coreutils-8.30: full fresh pipeline run (gnulib lib/*.c + src/*.c).")
summary.append("- Per-TU exclusions (tigress flatten bugs, Windows-only files, etc.) logged in pkg_pipeline.log.")
summary.append("- Runtime ratio not measured in this run; identity.csv records output-identity checks per variant.")

with open(os.path.join(BASE, "SUMMARY.md"), "w") as f:
    f.write("\n".join(summary))
print("\n".join(summary))
print(f"\nfigures -> {FIG_DIR}")
