#!/usr/bin/env python3
"""
Aggregate the Tigress per-run runtime campaign into the paper-table metrics
and write a NEW filled copy of the comparison table (old files untouched).

Protocol (same as the FunSp/OLLVM rows of section_comparison_v2.md):
  per package, per variant: ratio[i] = t_variant[i] / t_orig[i]
  (positional pairing of the interleaved runs; coreutils pools per-tool
   pairs across all 62 tools)
  per package: mean / median / gmean of the ratio series
  across the 9 common packages:
    运行均值   = mean  of per-package means
    运行中位数 = median of per-package medians
    运行几何均值 = mean of per-package gmeans

Inputs:  data/runs/<pkg>.{orig|flatten|opaque|flatten_opaque}.runs.csv
         data/runs/coreutils/<tool>.{...}.runs.csv
Outputs: data/tigress_perrun_summary.csv
         data/tigress_table_row.json
         data/section_comparison_v2_tigress_filled.md  (new copy, filled)
"""
import csv
import json
import math
import os
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
EXP = os.path.abspath(os.path.join(HERE, ".."))
DATA = os.path.join(EXP, "data")
RUNS = os.path.join(DATA, "runs")
OLD_TABLE = os.environ.get(
    "TIGRESS_OLD_TABLE", os.path.join(EXP, "section_comparison_v2.md"))

PKGS = ["zlib-1.3", "lua-5.4.0", "libpng-1.6.39", "libxml2-2.9.12",
        "tcpdump-4.99.5", "curl-8.15.0", "openssl-1.1.1", "binutils-2.30"]
METHODS = ["flatten", "opaque", "flatten_opaque"]
VARIANTS = ["orig", "flatten", "opaque", "flatten_opaque"]


def load_runs(path):
    times = []
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            times.append(float(row["t_sec"]))
    return times


def pkg_stats(pkg, src_dir):
    """Per-variant mean/median/gmean of per-run paired ratios."""
    orig = load_runs(os.path.join(src_dir, f"{pkg}.orig.runs.csv"))
    out = {}
    for m in METHODS:
        ts = load_runs(os.path.join(src_dir, f"{pkg}.{m}.runs.csv"))
        n = min(len(orig), len(ts))
        ratios = [ts[i] / orig[i] for i in range(n)]
        if not ratios:
            out[m] = None
            continue
        out[m] = {
            "n": n,
            "mean": statistics.fmean(ratios),
            "median": statistics.median(ratios),
            "gmean": math.exp(statistics.fmean(math.log(x) for x in ratios)),
        }
    return out


def coreutils_stats():
    """Pool per-tool per-run pairs across all 62 tools."""
    src_dir = os.path.join(RUNS, "coreutils")
    tools = sorted({f.split(".orig.runs.csv")[0]
                    for f in os.listdir(src_dir) if f.endswith(".orig.runs.csv")})
    out = {}
    for m in METHODS:
        ratios = []
        for tool in tools:
            orig = load_runs(os.path.join(src_dir, f"{tool}.orig.runs.csv"))
            ts = load_runs(os.path.join(src_dir, f"{tool}.{m}.runs.csv"))
            n = min(len(orig), len(ts))
            ratios += [ts[i] / orig[i] for i in range(n)]
        if not ratios:
            out[m] = None
            continue
        out[m] = {
            "n": len(ratios),
            "mean": statistics.fmean(ratios),
            "median": statistics.median(ratios),
            "gmean": math.exp(statistics.fmean(math.log(x) for x in ratios)),
        }
    return tools, out


def main():
    if not os.path.isfile(os.path.join(RUNS, "zlib-1.3.orig.runs.csv")):
        print("ERROR: runs data missing - run scripts/run_all.sh first")
        sys.exit(1)

    stats = {}  # pkg -> method -> {mean, median, gmean, n}
    for p in PKGS:
        stats[p] = pkg_stats(p, RUNS)
    tools, cu = coreutils_stats()
    stats["coreutils-8.30"] = cu
    print(f"coreutils tools pooled: {len(tools)}")

    # per-package summary CSV
    with open(os.path.join(DATA, "tigress_perrun_summary.csv"), "w",
              newline="") as f:
        w = csv.writer(f)
        w.writerow(["pkg", "variant", "n_pairs", "mean", "median", "gmean"])
        for p in PKGS + ["coreutils-8.30"]:
            for m in METHODS:
                s = stats[p][m]
                if s:
                    w.writerow([p, m, s["n"], f"{s['mean']:.6f}",
                                f"{s['median']:.6f}", f"{s['gmean']:.6f}"])
    print("== per package ==")
    for p in PKGS + ["coreutils-8.30"]:
        line = [f"{p:<20}"]
        for m in METHODS:
            s = stats[p][m]
            line.append(f"{m[:3]}: m={s['mean']:.3f} md={s['median']:.3f} g={s['gmean']:.3f}")
        print("  ".join(line))

    # cross-package aggregates (footnote protocol)
    row = {}
    for m in METHODS:
        means = [stats[p][m]["mean"] for p in PKGS + ["coreutils-8.30"]]
        meds = [stats[p][m]["median"] for p in PKGS + ["coreutils-8.30"]]
        gms = [stats[p][m]["gmean"] for p in PKGS + ["coreutils-8.30"]]
        row[m] = {
            "runtime_mean": statistics.fmean(means),
            "runtime_median": statistics.median(meds),
            "runtime_gmean": statistics.fmean(gms),
        }
    print("\n== cross-package (9 pkgs) ==")
    for m in METHODS:
        r = row[m]
        print(f"{m:<16} 均值={r['runtime_mean']:.3f} "
              f"中位数={r['runtime_median']:.3f} "
              f"几何均值={r['runtime_gmean']:.3f}")

    with open(os.path.join(DATA, "tigress_table_row.json"), "w",
              encoding="utf-8") as f:
        json.dump({"protocol": "per-run paired ratios, per-pkg stats then "
                               "cross-pkg mean/median/mean-of-gmeans",
                   "packages": PKGS + ["coreutils-8.30"],
                   "per_pkg": stats, "cross_pkg": row}, f,
                  indent=1, ensure_ascii=False)
        f.write("\n")

    # ---- filled table (new file; old section_comparison_v2.md untouched) ----
    if not os.path.isfile(OLD_TABLE):
        print("WARN: old table not found; skipping filled-table generation")
        return
    text = open(OLD_TABLE, encoding="utf-8").read()
    for m, label in [("flatten", "Tigress-flatten"),
                     ("opaque", "Tigress-opaque"),
                     ("flatten_opaque", "Tigress-flatten+opaque")]:
        r = row[m]
        pattern = (f"| {label}† | 1.68 | 1.14 | — | — | 60.2 |"
                   if m == "flatten" else
                   f"| {label}† | 1.33 | 1.05 | — | — | 67.0 |"
                   if m == "opaque" else
                   f"| {label}† | 1.76 | 1.15 | — | — | 56.9 |")
        repl = (f"| {label} | 1.68 | {r['runtime_mean']:.2f} | "
                f"{r['runtime_median']:.2f} | {r['runtime_gmean']:.2f} | 60.2 |"
                if m == "flatten" else
                f"| {label} | 1.33 | {r['runtime_mean']:.2f} | "
                f"{r['runtime_median']:.2f} | {r['runtime_gmean']:.2f} | 67.0 |"
                if m == "opaque" else
                f"| {label} | 1.76 | {r['runtime_mean']:.2f} | "
                f"{r['runtime_median']:.2f} | {r['runtime_gmean']:.2f} | 56.9 |")
        if pattern not in text:
            print(f"WARN: row pattern not found for {label}")
            continue
        text = text.replace(pattern, repl)
    text = text.replace("Tigress 无逐轮数据，其运行均值列为战役均值口径、中位数与几何均值列记为 —（表内以 † 标注）",
                        "Tigress 逐轮数据为 2026-10-19 复测（8 包旧战役树 + coreutils 当前战役树 62 程序重建负载），三列均按逐轮配对比值口径计算")
    text = text.replace("† Tigress 无逐轮数据：均值列为其战役均值口径，中位数/几何均值列记为 —。",
                        "Tigress 三列均为逐轮配对比值口径（2026-10-19 复测，见 exp_tigress_perrun_runtime_v1.0/README.md；旧战役均值口径见该文件夹对照表）。")
    text = text.replace("Tigress 无逐轮数据、均值列以战役均值代替、中位数与几何均值列记 —（表内 † 标注）",
                        "Tigress 逐轮数据为 2026-10-19 复测（同逐轮配对比值协议）")
    filled = os.path.join(DATA, "section_comparison_v2_tigress_filled.md")
    with open(filled, "w", encoding="utf-8") as f:
        f.write(text)
    print(f"\nfilled table -> {filled}")


if __name__ == "__main__":
    main()
