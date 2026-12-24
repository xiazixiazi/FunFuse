#!/usr/bin/env python3
"""Runtime overhead measurement: execution-time ratio obfuscated / baseline.

Methodology (matches char3.tex): each program runs N times per variant;
baseline and obfuscated runs are INTERLEAVED (order alternates each iteration)
to cancel machine drift. Warm-up runs are discarded.

Usage:
  measure_runtime.py --pkg coreutils --level O0 \
                     --variants base,mean,domtree \
                     --n 1000 --warmup 10
"""
import argparse
import csv
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, ".."))
RESULTS = os.environ.get("FUNFUSE_RESULTS", os.path.join(ROOT, "results"))
INPUTS = os.environ.get("FUNFUSE_INPUTS", os.path.join(ROOT, "bench_inputs"))
WORK = os.environ.get("FUNFUSE_WORK", os.path.join(ROOT, "work"))
OUTDIR = os.path.join(RESULTS, "runtime")


def load_program_config(pkg):
    with open(os.path.join(HERE, "runtime_programs.json")) as f:
        cfg = json.load(f)
    return cfg[pkg]["programs"]


def resolve(exe_dir, program, variant, pkg):
    """Resolve {exe}/{inputs} placeholders into a concrete argv."""
    exe = os.path.join(exe_dir, program["exe_rel"])
    if not os.path.isfile(exe):
        # the extracted source dir nests one level below the work dir; the
        # glob must prefer FILES (a directory with the same basename exists
        # in e.g. openssl's include/ tree) and prefer paths matching the
        # exe_rel's own directory.
        import glob as _glob
        cands = [c for c in _glob.glob(
            os.path.join(exe_dir, "**", os.path.basename(program["exe_rel"])),
            recursive=True) if os.path.isfile(c)]
        # prefer candidates whose parent dir matches exe_rel's dir
        want_dir = os.path.dirname(program["exe_rel"])
        best = [c for c in cands if os.path.basename(os.path.dirname(c)) ==
                os.path.basename(want_dir) or c.endswith(program["exe_rel"])]
        exe = (best or cands)[0] if (best or cands) else exe
    argv = []
    for a in program.get("args", []):
        a = a.replace("{inputs}", INPUTS)
        a = a.replace("{exe}", exe)
        argv.append(a)
    stdin = program.get("stdin", "")
    if stdin:
        stdin = stdin.replace("{inputs}", INPUTS)
    return exe, argv, stdin, program.get("scratch", False)


class ProgramTimeout(Exception):
    pass


def run_once(exe, argv, stdin_file, scratch, timeout=30):
    cwd = None
    if scratch:
        cwd = tempfile.mkdtemp(prefix="fs_scratch_")
    try:
        sin = open(stdin_file, "rb") if stdin_file else subprocess.DEVNULL
        t0 = time.perf_counter()
        try:
            subprocess.run([exe] + argv, cwd=cwd, stdin=sin,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                           timeout=timeout)
        except subprocess.TimeoutExpired:
            raise ProgramTimeout(exe)
        return time.perf_counter() - t0
    finally:
        if stdin_file:
            sin.close()
        if cwd:
            shutil.rmtree(cwd, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pkg", required=True)
    ap.add_argument("--level", required=True)
    ap.add_argument("--variants", default="base,mean")
    ap.add_argument("--n", type=int, default=1000)
    ap.add_argument("--warmup", type=int, default=10)
    ap.add_argument("--programs", default="")  # comma list to restrict
    args = ap.parse_args()

    variants = [v.strip() for v in args.variants.split(",") if v.strip()]
    programs = load_program_config(args.pkg)
    if args.programs:
        wanted = set(args.programs.split(","))
        programs = [p for p in programs if p["name"] in wanted]

    for v in variants:
        if not os.path.exists(os.path.join(WORK, f"{args.pkg}-{args.level}-{v}")):
            print(f"WARNING: work dir missing for variant {v}", file=sys.stderr)

    overall = []
    for program in programs:
        run_dirs = {v: os.path.join(WORK, f"{args.pkg}-{args.level}-{v}") for v in variants}
        execs = {v: resolve(d, program, v, args.pkg) for v, d in run_dirs.items()}
        # verify all executables exist
        missing = [v for v, (exe, _, _, _) in execs.items() if not os.path.exists(exe)]
        if missing:
            print(f"SKIP {program['name']}: missing exe for {missing}", file=sys.stderr)
            continue

        # warmup (discarded)
        try:
            for _ in range(args.warmup):
                for v in variants:
                    exe, argv, stdin, scratch = execs[v]
                    run_once(exe, argv, stdin, scratch)
        except ProgramTimeout as e:
            print(f"TIMEOUT {program['name']}: {e} (skipping program)")
            continue

        # interleaved timed runs
        series = {v: [] for v in variants}
        order = list(variants)
        try:
            for i in range(args.n):
                if i % 2 == 1:
                    order = list(reversed(order))
                for v in order:
                    exe, argv, stdin, scratch = execs[v]
                    series[v].append(run_once(exe, argv, stdin, scratch))
        except ProgramTimeout as e:
            print(f"TIMEOUT {program['name']}: {e} (skipping program)")
            continue

        summary = {"pkg": args.pkg, "level": args.level, "program": program["name"]}
        base = series.get("base", [])
        for v in variants:
            ts = series[v]
            out_csv = os.path.join(OUTDIR, f"{args.pkg}.{args.level}.{v}.runs.csv")
            os.makedirs(OUTDIR, exist_ok=True)
            write_header = not os.path.exists(out_csv)
            with open(out_csv, "a", newline="") as f:
                w = csv.writer(f)
                if write_header:
                    w.writerow(["program", "run_id", "variant", "t_sec"])
                for i, t in enumerate(ts):
                    w.writerow([program["name"], i, v, f"{t:.9f}"])
            s = {
                "mean": statistics.mean(ts) if ts else None,
                "median": statistics.median(ts) if ts else None,
            }
            if base:
                s["ratio_mean"] = s["mean"] / statistics.mean(base)
                s["ratio_median"] = s["median"] / statistics.median(base)
                s["pct_overhead"] = (s["ratio_mean"] - 1.0) * 100.0
            summary[v] = s
        overall.append(summary)
        mean_r = summary.get("base", {}).get("ratio_mean")
        for _v in variants:
            if _v != "base" and summary.get(_v, {}).get("ratio_mean") is not None:
                mean_r = summary[_v]["ratio_mean"]
        print(f"[{args.pkg}/{args.level}] {program['name']:14s} "
              f"ratio_mean={mean_r:.4f}" if mean_r is not None else
              f"[{args.pkg}/{args.level}] {program['name']:14s} no base series")

    out_json = os.path.join(OUTDIR, f"{args.pkg}.{args.level}.rawsummary.json")
    with open(out_json, "w") as f:
        json.dump(overall, f, indent=2)
    # package-level mean of ratios
    if overall:
        ratios = [p["mean"]["ratio_mean"] for p in overall
                  if "mean" in p and p["mean"].get("ratio_mean") is not None]
        if ratios:
            avg = statistics.mean(ratios)
            print(f"[{args.pkg}/{args.level}] AVG runtime ratio (mean of means): {avg:.4f}")
            with open(out_json, "r+") as f:
                data = json.load(f)
            data.append({"avg_ratio_mean_of_means": avg})
            with open(out_json, "w") as f:
                json.dump(data, f, indent=2)


if __name__ == "__main__":
    main()
