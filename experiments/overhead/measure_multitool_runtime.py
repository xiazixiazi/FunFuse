#!/usr/bin/env python3
"""measure_multitool_runtime.py — multi-tool runtime ratio for tool-set packages
(coreutils and binutils).

Each package builds many tools (coreutils: ~100 utils; binutils: ~20). For
these, we measure K representative tools with fixed workloads and report the
per-tool CPU ratio; the package value is the arithmetic mean of the per-tool
ratios. Methodology identical to measure_elf_runtime.py: correctness gate
(stdout hash + exit code) first, 5 warmups, then n interleaved timed runs
per variant; CPU time = child user+sys; ratio = median(obf)/median(base).

n: 30 per tool for regular programs, 100 for short programs (<~10 ms).
Writes results/overhead/runtime/multitool/<pkg>/ by default.
"""
import csv
import hashlib
import json
import os
import resource
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
INPUTS = os.environ.get("FUNFUSE_INPUTS", os.path.join(ROOT, "bench_inputs"))
WORK = os.environ.get("FUNFUSE_WORK", os.path.join(ROOT, "work"))
SRC_REL = {"coreutils": "coreutils-8.32", "binutils": "binutils-2.30/b/binutils"}


def coreutils_tools():
    """15 tools + workloads from scripts/runtime_programs.json."""
    cfg = json.load(open(os.path.join(HERE, "runtime_programs.json")))
    tools = []
    for p in cfg["coreutils"]["programs"]:
        tools.append({
            "name": p["name"],
            "rel": f"coreutils-8.32/{p['exe_rel']}",
            "args": p.get("args", []),
            "stdin": p.get("stdin"),
            "scratch": p.get("scratch", False),
        })
    return tools


BINUTILS_TOOLS = [
    {"name": "objdump", "rel": "binutils-2.30/b/binutils/objdump",
     "args": ["-d", "/bin/true"]},
    {"name": "nm", "rel": "binutils-2.30/b/binutils/nm-new",
     "args": ["/bin/true"]},
    {"name": "size", "rel": "binutils-2.30/b/binutils/size",
     "args": ["/bin/true"]},
    {"name": "readelf", "rel": "binutils-2.30/b/binutils/readelf",
     "args": ["-S", "/bin/true"]},
    {"name": "c++filt", "rel": "binutils-2.30/b/binutils/cxxfilt",
     "args": ["_Z3foov"]},
    {"name": "strings", "rel": "binutils-2.30/b/binutils/strings",
     "args": ["/bin/true"]},
]


def run_once(exe, tool, capture=False):
    args = [exe] + [a.replace("{inputs}", INPUTS) for a in tool.get("args", [])]
    stdin_bytes = None
    if tool.get("stdin"):
        with open(tool["stdin"].replace("{inputs}", INPUTS), "rb") as f:
            stdin_bytes = f.read()
    cwd = tempfile.mkdtemp(prefix="mt_") if tool.get("scratch") else ROOT
    out = subprocess.PIPE if capture else subprocess.DEVNULL
    t0 = time.perf_counter()
    before = resource.getrusage(resource.RUSAGE_CHILDREN)
    try:
        r = subprocess.run(args, input=stdin_bytes, stdout=out,
                           stderr=subprocess.DEVNULL, timeout=300, cwd=cwd)
    finally:
        after = resource.getrusage(resource.RUSAGE_CHILDREN)
        wall = time.perf_counter() - t0
        if tool.get("scratch"):
            import shutil
            shutil.rmtree(cwd, ignore_errors=True)
    cpu = (after.ru_utime - before.ru_utime) + (after.ru_stime - before.ru_stime)
    return r.returncode, r.stdout if capture else b"", cpu, wall


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument("--pkg", default="coreutils",
                    choices=["coreutils", "binutils"])
    ap.add_argument("--level", default="O2")
    ap.add_argument("--outdir", default="")
    args = ap.parse_args()
    pkg, level = args.pkg, args.level
    n = 100 if pkg == "binutils" else 30
    tools = BINUTILS_TOOLS if pkg == "binutils" else coreutils_tools()
    outdir = args.outdir or os.path.join(ROOT, "results", "overhead",
                                         "runtime", "multitool", pkg)
    os.makedirs(outdir, exist_ok=True)

    rows = []
    for tool in tools:
        b = os.path.join(WORK, f"{pkg}-{level}-base", tool["rel"])
        o = os.path.join(WORK, f"{pkg}-{level}-fused", tool["rel"])
        if not (os.path.exists(b) and os.path.exists(o)):
            print(f"[skip] {tool['name']}: missing exe")
            continue
        rb, ob, _, _ = run_once(b, tool, capture=True)
        ro, oo, _, _ = run_once(o, tool, capture=True)
        if rb != ro or hashlib.sha256(ob).hexdigest() != hashlib.sha256(oo).hexdigest():
            print(f"[FAIL] {tool['name']}: rc {rb}/{ro}")
            continue
        for _ in range(5):
            run_once(b, tool)
            run_once(o, tool)
        bc, oc = [], []
        order = ["base", "obf"]
        for i in range(n):
            if i % 2 == 1:
                order = list(reversed(order))
            for v in order:
                rc, _, cpu, wall = run_once(b if v == "base" else o, tool)
                (bc if v == "base" else oc).append(cpu)
        with open(os.path.join(outdir, f"{tool['name']}.runs.csv"), "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["run_id", "base_cpu_sec", "obf_cpu_sec"])
            for i, (cb, co) in enumerate(zip(bc, oc)):
                w.writerow([i, f"{cb:.9f}", f"{co:.9f}"])
        ratio = statistics.median(oc) / statistics.median(bc)
        rows.append({"tool": tool["name"], "n": n,
                     "base_cpu_med_ms": statistics.median(bc) * 1000,
                     "obf_cpu_med_ms": statistics.median(oc) * 1000,
                     "cpu_ratio": ratio})
        print(f"[ok] {pkg}/{tool['name']}: base {rows[-1]['base_cpu_med_ms']:.2f} ms "
              f"-> obf {rows[-1]['obf_cpu_med_ms']:.2f} ms, ratio {ratio:.4f}")

    mean_ratio = statistics.mean(r["cpu_ratio"] for r in rows) if rows else float("nan")
    with open(os.path.join(outdir, "summary.csv"), "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=["tool", "n", "base_cpu_med_ms",
                                          "obf_cpu_med_ms", "cpu_ratio"])
        w.writeheader()
        w.writerows(rows)
        w.writerow({"tool": "MEAN", "n": n, "base_cpu_med_ms": "",
                    "obf_cpu_med_ms": "", "cpu_ratio": mean_ratio})
    print(f"[{pkg}] mean ratio over {len(rows)} tools: {mean_ratio:.4f}")


if __name__ == "__main__":
    main()
