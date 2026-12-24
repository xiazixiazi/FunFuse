#!/usr/bin/env python3
"""
Export the Tigress per-run runtime campaign as two portable CSVs for use on
another machine (runtime-ratio computation + comparison with OLLVM):

  data/tigress_runtime_runs_all.csv   raw per-run times, same columns as the
                                      OLLVM runs files:
                                      program,run_id,variant,t_sec
                                      program = package (8 single-workload
                                      pkgs) or coreutils-<tool>;
                                      variant = orig|flatten|opaque|
                                      flatten_opaque

  data/tigress_perrun_ratios.csv      pre-paired per-run ratios, one row per
                                      (program, run_id, variant):
                                      program,run_id,variant,ratio
                                      ratio = t_variant[i] / t_orig[i]
                                      (positional pairing of the interleaved
                                      runs, same protocol as the FunSp/OLLVM
                                      rows of the paper table)

On the other machine: read tigress_perrun_ratios.csv, group by variant,
per package: mean/median/gmean of ratio; across the 9 packages:
mean of means / median of medians / mean of gmeans (see README.md).

Usage: python3 export_runs_csv.py
"""
import csv
import os

HERE = os.path.dirname(os.path.abspath(__file__))
EXP = os.path.abspath(os.path.join(HERE, ".."))
DATA = os.path.join(EXP, "data")
RUNS = os.path.join(DATA, "runs")
VARIANTS = ["orig", "flatten", "opaque", "flatten_opaque"]
PKGS = ["zlib-1.3", "lua-5.4.0", "libpng-1.6.39", "libxml2-2.9.12",
        "tcpdump-4.99.5", "curl-8.15.0", "openssl-1.1.1", "binutils-2.30"]


def read_times(path):
    with open(path, newline="") as f:
        return [float(r["t_sec"]) for r in csv.DictReader(f)]


def main():
    runs_rows = []
    ratio_rows = []

    def add(program, prefix, src):
        orig = read_times(os.path.join(src, f"{prefix}.orig.runs.csv"))
        for v in VARIANTS:
            ts = read_times(os.path.join(src, f"{prefix}.{v}.runs.csv"))
            for i, t in enumerate(ts):
                runs_rows.append([program, i, v, f"{t:.9f}"])
        for v in VARIANTS[1:]:
            ts = read_times(os.path.join(src, f"{prefix}.{v}.runs.csv"))
            for i in range(min(len(orig), len(ts))):
                ratio_rows.append([program, i, v, f"{ts[i] / orig[i]:.9f}"])

    for p in PKGS:
        add(p, p, RUNS)
    cu_dir = os.path.join(RUNS, "coreutils")
    for f in sorted(os.listdir(cu_dir)):
        if f.endswith(".orig.runs.csv"):
            tool = f[: -len(".orig.runs.csv")]
            add(f"coreutils-{tool}", tool, cu_dir)

    with open(os.path.join(DATA, "tigress_runtime_runs_all.csv"), "w",
              newline="") as f:
        w = csv.writer(f)
        w.writerow(["program", "run_id", "variant", "t_sec"])
        w.writerows(sorted(runs_rows))
    with open(os.path.join(DATA, "tigress_perrun_ratios.csv"), "w",
              newline="") as f:
        w = csv.writer(f)
        w.writerow(["program", "run_id", "variant", "ratio"])
        w.writerows(sorted(ratio_rows))
    print(f"runs rows:    {len(runs_rows)}")
    print(f"ratio rows:   {len(ratio_rows)}")
    print(f"programs:     {len(set(r[0] for r in runs_rows))}")
    print(f"-> {DATA}/tigress_runtime_runs_all.csv")
    print(f"-> {DATA}/tigress_perrun_ratios.csv")


if __name__ == "__main__":
    main()
