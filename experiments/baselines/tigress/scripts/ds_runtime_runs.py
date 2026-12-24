#!/usr/bin/env python3
"""
Per-run runtime measurement for the Tigress campaign (single workload per
package), recording every run's wall time so per-run paired ratios
(逐轮配对比值) can be computed - the protocol used by the FunSp/OLLVM rows
of section_comparison_v2.md.

Runs the workload N times on each tree, interleaved round-robin
(orig, flatten, opaque, flatten_opaque, orig, ...) so run i of every tree
sees the same machine state; ratio[i] = t_variant[i] / t_orig[i].

Same timing hygiene as the original ds_measure.py: perf_counter around a
plain subprocess.run, NO timeout kwarg (timeout machinery measurably
distorts short workloads), stdout/stderr discarded.

Output per package: <out>/<pkg>.{orig|flatten|opaque|flatten_opaque}.runs.csv
with columns: program,run_id,variant,t_sec

Usage:
  python3 ds_runtime_runs.py --pkg zlib-1.3 \
      --trees "<orig-tree>;<flatten-tree>;<opaque-tree>;<flatten+opaque-tree>" \
      --cmd "./minigzip -c /tmp/ds_bench.txt" --runs 100 \
      --out ../data/runs
"""
import csv
import os
import sys
import time
import argparse
import subprocess

VARIANTS = ["orig", "flatten", "opaque", "flatten_opaque"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pkg", required=True)
    ap.add_argument("--trees", required=True, help="';'-separated paths: orig;flatten;opaque;flatten_opaque")
    ap.add_argument("--cmd", required=True, help="workload command (cwd=tree)")
    ap.add_argument("--runs", type=int, default=100)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    trees = [t.strip() for t in args.trees.split(";")]
    assert len(trees) == 4, "need 4 trees: orig;flatten;opaque;flatten_opaque"
    for t in trees:
        if not os.path.isdir(t):
            print(f"ERROR: tree missing: {t}")
            sys.exit(1)

    os.makedirs(args.out, exist_ok=True)
    times = {v: [] for v in VARIANTS}  # per-run seconds, aligned by run_id
    for i in range(args.runs):
        for v, tree in zip(VARIANTS, trees):
            env = dict(os.environ)
            ld = tree
            for extra in (os.path.join(tree, ".libs"), os.path.join(tree, "lib")):
                if os.path.isdir(extra):
                    ld = extra + ":" + ld
            env["LD_LIBRARY_PATH"] = ld + ":" + env.get("LD_LIBRARY_PATH", "")
            t0 = time.perf_counter()
            p = subprocess.run(["bash", "-c", args.cmd], cwd=tree,
                               stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, env=env)
            dt = time.perf_counter() - t0
            if p.returncode != 0:
                print(f"WARN {args.pkg} run {i} {v}: rc={p.returncode}")
            times[v].append(dt)
        if (i + 1) % 20 == 0:
            print(f"  {args.pkg}: {i + 1}/{args.runs} rounds", flush=True)

    for v in VARIANTS:
        fn = os.path.join(args.out, f"{args.pkg}.{v}.runs.csv")
        with open(fn, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["program", "run_id", "variant", "t_sec"])
            for i, t in enumerate(times[v]):
                w.writerow([args.pkg, i, v, f"{t:.9f}"])
    m_orig = sum(times["orig"]) / len(times["orig"])
    print(f"{args.pkg}: done. orig_avg={m_orig:.6f}s")
    for v in VARIANTS[1:]:
        m = sum(times[v]) / len(times[v])
        print(f"  {v}: avg={m:.6f}s  mean-of-means ratio={m / m_orig:.4f}")


if __name__ == "__main__":
    main()
