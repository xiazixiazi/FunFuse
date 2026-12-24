#!/usr/bin/env python3
"""Rebuild runtime summaries from the raw runs CSVs.

The per-variant-set summaries written by measure_runtime.py overwrite each
other (same {pkg}.{level} file); the runs CSVs are the source of truth.
This rebuilds the canonical {pkg}.{level}.summary.json with per-variant
entries (mean, median, ratio_mean vs base, pct_overhead) for every
(pkg, level) present in results/runtime/*.runs.csv.

Usage: recover_runtime_summary.py [--dry-run]
"""
import csv
import json
import os
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
# normpath is REQUIRED: when invoked through a symlinked scripts/ dir, the
# kernel resolves the symlink before applying "..", which would silently
# redirect writes to the wrong tree.
RUNT = os.path.normpath(os.path.join(HERE, "..", "results", "runtime"))


def main():
    dry = "--dry-run" in sys.argv
    sets = {}
    for fn in sorted(os.listdir(RUNT)):
        if not fn.endswith(".runs.csv"):
            continue
        # <pkg>.<level>.<variant>.runs.csv
        stem = fn[:-len(".runs.csv")]
        pkg, level, variant = stem.rsplit(".", 2)
        sets.setdefault((pkg, level), {})[variant] = fn

    for (pkg, level), variants in sorted(sets.items()):
        data = {}  # program -> {variant: [times]}
        for variant, fn in variants.items():
            with open(os.path.join(RUNT, fn)) as f:
                for row in csv.DictReader(f):
                    data.setdefault(row["program"], {}).setdefault(
                        variant, []).append(float(row["t_sec"]))
        overall = []
        for program in sorted(data):
            entry = {"pkg": pkg, "level": level, "program": program}
            base = data[program].get("base", [])
            for variant in sorted(data[program]):
                ts = data[program][variant]
                s = {"mean": statistics.mean(ts), "median": statistics.median(ts)}
                if base:
                    s["ratio_mean"] = s["mean"] / statistics.mean(base)
                    s["ratio_median"] = s["median"] / statistics.median(base)
                    s["pct_overhead"] = (s["ratio_mean"] - 1.0) * 100.0
                entry[variant] = s
            overall.append(entry)
        ratios = [p["mean"]["ratio_mean"] for p in overall
                  if "mean" in p and p["mean"].get("ratio_mean") is not None]
        if ratios:
            overall.append({"avg_ratio_mean_of_means": statistics.mean(ratios)})
        out = os.path.join(RUNT, f"{pkg}.{level}.summary.json")
        if dry:
            print(f"[dry] {pkg}.{level}: {len(overall)-1} programs, variants={sorted(variants)}")
        else:
            with open(out, "w") as f:
                json.dump(overall, f, indent=2)
            print(f"wrote {out} ({len(overall)-1} programs)")


if __name__ == "__main__":
    main()
