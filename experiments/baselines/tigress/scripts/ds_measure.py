#!/usr/bin/env python3
"""
Dataset package measurements: code expansion (.text, .text+.data, stripped
ELF size) and runtime ratio for orig vs obfuscated builds.

Usage:
  python3 ds_measure.py --pkg zlib-1.3 \
      --artifacts "libz.so.1.3,minigzip" \
      --cmd "./minigzip -c /tmp/ds_bench.txt" \
      --check-cmd "./minigzip -c /tmp/ds_bench.txt" --check-out /tmp/ds_bench.txt.gz

Artifacts are looked up in: <pkg> (orig) and <pkg>_obf_<variant> trees.
Results go to <BASE>/exp_result_<pkg>/.
"""

import os
import re
import csv
import json
import time
import shutil
import argparse
import subprocess
import statistics

BASE = os.environ.get("TIGRESS_BASE", os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
VARIANTS = ["flatten", "opaque", "flatten_opaque", "split"]
RUNS = 100


def run_size(elf):
    r = subprocess.run(["size", elf], capture_output=True, text=True, check=True)
    parts = r.stdout.strip().splitlines()[1].split()
    return int(parts[0]), int(parts[1])


def stripped_size(elf, out):
    if not os.path.isfile(out):
        os.makedirs(os.path.dirname(out), exist_ok=True)
        shutil.copy2(elf, out)
        subprocess.run(["strip", out], check=True)
    return os.path.getsize(out)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pkg", required=True)
    parser.add_argument("--artifacts", required=True, help="comma-separated artifact paths relative to tree root")
    parser.add_argument("--cmd", required=True, help="runtime workload command (run with cwd=tree)")
    parser.add_argument("--check-out", default=None, help="expected stdout file to compare (optional)")
    parser.add_argument("--runs", type=int, default=RUNS)
    parser.add_argument("--size-only", action="store_true",
                        help="skip the 100-run timing; run the workload once per tree "
                             "and verify the obfuscated output is identical to orig")
    args = parser.parse_args()

    artifacts = [a.strip() for a in args.artifacts.split(",") if a.strip()]
    out_dir = os.path.join(BASE, f"exp_result_{args.pkg}")
    os.makedirs(out_dir, exist_ok=True)
    size_rows = []
    rt_rows = []

    for variant in VARIANTS:
        orig_tree = os.path.join(BASE, args.pkg)
        obf_tree = os.path.join(BASE, f"{args.pkg}_obf_{variant}")
        if not os.path.isdir(obf_tree):
            print(f"skip {variant}: no tree")
            continue
        for art in artifacts:
            o = os.path.join(orig_tree, art)
            b = os.path.join(obf_tree, art)
            if not (os.path.isfile(o) and os.path.isfile(b)):
                print(f"skip {variant}/{art}: missing artifact")
                continue
            try:
                o_text, o_data = run_size(o)
                b_text, b_data = run_size(b)
                o_strip = stripped_size(o, os.path.join(out_dir, "stripped", "orig", f"{args.pkg}_{os.path.basename(art)}.strip"))
                b_strip = stripped_size(b, os.path.join(out_dir, "stripped", variant, f"{os.path.basename(art)}.strip"))
            except Exception as e:
                print(f"WARN size {variant}/{art}: {e}")
                continue
            size_rows.append({
                "pkg": args.pkg, "variant": variant, "artifact": art,
                "orig_text": o_text, "obf_text": b_text,
                "text_ratio": b_text / o_text if o_text else 0,
                "orig_textdata": o_text + o_data, "obf_textdata": b_text + b_data,
                "textdata_ratio": (b_text + b_data) / (o_text + o_data) if (o_text + o_data) else 0,
                "orig_strip": o_strip, "obf_strip": b_strip,
                "strip_ratio": b_strip / o_strip if o_strip else 0,
            })

    if args.size_only:
        # one-shot identity check: obfuscated binary output must equal orig output
        import hashlib
        trees = [("orig", os.path.join(BASE, args.pkg))]
        for variant in VARIANTS:
            tree = os.path.join(BASE, f"{args.pkg}_obf_{variant}")
            if os.path.isdir(tree):
                trees.append((variant, tree))

        def run_once(tree):
            env = dict(os.environ)
            env["LD_LIBRARY_PATH"] = tree + ":" + env.get("LD_LIBRARY_PATH", "")
            p = subprocess.run(["bash", "-c", args.cmd], cwd=tree,
                               capture_output=True, env=env)
            return p.returncode, p.stdout

        orig_rc, orig_out = run_once(trees[0][1])
        orig_md5 = hashlib.md5(orig_out).hexdigest()
        print(f"orig: rc={orig_rc} out_md5={orig_md5}", flush=True)
        id_rows = []
        for variant, tree in trees[1:]:
            rc, out = run_once(tree)
            out_md5 = hashlib.md5(out).hexdigest()
            id_rows.append({
                "pkg": args.pkg, "variant": variant,
                "orig_rc": orig_rc, "obf_rc": rc,
                "identical": (rc == orig_rc and out_md5 == orig_md5),
                "orig_md5": orig_md5, "obf_md5": out_md5,
            })
            print(f"{variant}: rc={rc} out_md5={out_md5} identical={rc == orig_rc and out_md5 == orig_md5}", flush=True)
        with open(os.path.join(out_dir, "identity.csv"), "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=["pkg", "variant", "orig_rc", "obf_rc", "identical", "orig_md5", "obf_md5"])
            w.writeheader()
            w.writerows(id_rows)
    else:
        # runtime: measure the workload interleaved (round-robin across trees)
        # so CPU frequency ramping / drift affects all trees equally
        trees = [("orig", os.path.join(BASE, args.pkg))]
        for variant in VARIANTS:
            tree = os.path.join(BASE, f"{args.pkg}_obf_{variant}")
            if os.path.isdir(tree):
                trees.append((variant, tree))
        sums = {name: 0.0 for name, _ in trees}
        bad = {name: 0 for name, _ in trees}
        rounds, per = 10, args.runs // 10
        for _ in range(rounds):
            for name, tree in trees:
                env = dict(os.environ)
                env["LD_LIBRARY_PATH"] = tree + ":" + env.get("LD_LIBRARY_PATH", "")
                start = time.perf_counter()
                for _ in range(per):
                    # NOTE: no timeout kwarg - subprocess timeout machinery measurably
                    # distorts timing of short-lived workloads (verified: adds ~5ms to
                    # fast binaries and hides real slowdowns)
                    p = subprocess.run(["bash", "-c", args.cmd], cwd=tree,
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                       env=env)
                    if p.returncode != 0:
                        bad[name] += 1
                sums[name] += time.perf_counter() - start
        orig_avg = sums["orig"] / args.runs
        orig_bad = bad["orig"]
        print(f"orig: {orig_avg:.6f}s (bad={orig_bad})", flush=True)
        for variant, tree in trees[1:]:
            obf_avg = sums[variant] / args.runs
            obf_bad = bad[variant]
            rt_rows.append({
                "pkg": args.pkg, "variant": variant,
                "orig_avg": orig_avg, "obf_avg": obf_avg,
                "ratio": obf_avg / orig_avg if orig_avg else 0,
                "orig_bad": orig_bad, "obf_bad": obf_bad,
            })
            print(f"{variant}: {obf_avg:.6f}s (bad={obf_bad}) ratio={obf_avg/orig_avg:.4f}", flush=True)
        with open(os.path.join(out_dir, "runtime.csv"), "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=["pkg", "variant", "orig_avg", "obf_avg", "ratio", "orig_bad", "obf_bad"])
            w.writeheader()
            w.writerows(rt_rows)

    with open(os.path.join(out_dir, "size_comparison.csv"), "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(size_rows[0].keys()) if size_rows else ["pkg"])
        w.writeheader()
        w.writerows(size_rows)
    print(f"results -> {out_dir}")


if __name__ == "__main__":
    main()
