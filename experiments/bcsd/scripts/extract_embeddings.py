#!/usr/bin/env python3
"""extract_embeddings.py — extract per-function embeddings for BCSD.

For every selected model, package and optimization level this script finds the
original (base) and fused ELF artifacts in the build trees and runs the
model's embedding wrapper (through model_worker.py, one subprocess per
artifact) on both. Results are cached as JSON:

  <outdir>/<model>/<level>/<pkg>.base.json
  <outdir>/<model>/<level>/<pkg>.fused.json        {func_name: [floats]}

Build trees are expected at:
  <work>/<pkg>-<level>-base/        and   <work>/<pkg>-<level>-fused/
(see experiments/coverage/build_pkg.sh and make_bcsd_builds.sh).

Usage:
  python3 extract_embeddings.py --model clap --level O0 --packages curl lua
  python3 extract_embeddings.py --model all --levels O0 O1 O2 O3
"""

import argparse
import json
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
REPO = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
sys.path.insert(0, HERE)

from models_adapter import MODELS  # noqa: E402

PKGS = ["sqlite", "lua", "coreutils", "binutils", "curl",
        "libxml2", "libpng", "tcpdump", "openssl", "leveldb"]


def find_exe(workdir, rel):
    if not workdir or not os.path.isdir(workdir):
        return None
    p = os.path.join(workdir, rel)
    if os.path.isfile(p):
        return p
    base = os.path.basename(rel)
    for dp, _dn, fns in os.walk(workdir):
        if base in fns:
            cand = os.path.join(dp, base)
            if os.access(cand, os.X_OK) and not os.path.isdir(cand):
                return cand
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--model", default="all",
                    help="one of %s or 'all'" % MODELS)
    ap.add_argument("--levels", nargs="*", default=["O0", "O1", "O2", "O3"])
    ap.add_argument("--level", default="", help="shorthand for a single level")
    ap.add_argument("--packages", nargs="*", default=PKGS)
    ap.add_argument("--work", default=os.environ.get(
        "FUNFUSE_WORK", os.path.join(REPO, "work")))
    ap.add_argument("--outdir", default=os.path.join(
        REPO, "results", "bcsd", "embeddings"))
    ap.add_argument("--artifacts", default=os.path.join(
        HERE, "..", "data", "bcsd_artifacts.json"))
    ap.add_argument("--base-template", default="{pkg}-{level}-base")
    ap.add_argument("--fused-template", default="{pkg}-{level}-fused")
    ap.add_argument("--jobs", type=int, default=1)
    ap.add_argument("--force", action="store_true")
    args = ap.parse_args()

    levels = [args.level] if args.level else args.levels
    models = MODELS if args.model == "all" else [m.lower() for m in args.model.split(",")]
    with open(args.artifacts) as f:
        artifacts = json.load(f)

    tasks = []  # (model, level, pkg, variant, binary, out_json)
    for model in models:
        for level in levels:
            for pkg in args.packages:
                rel = artifacts.get(pkg)
                if not rel:
                    print(f"[skip] no artifact entry for {pkg}")
                    continue
                for variant, tmpl in (("base", args.base_template),
                                      ("fused", args.fused_template)):
                    wd = os.path.join(args.work, tmpl.format(pkg=pkg, level=level))
                    exe = find_exe(wd, rel)
                    out = os.path.join(args.outdir, model, level, f"{pkg}.{variant}.json")
                    if exe is None:
                        print(f"[missing] {model}/{level}/{pkg}/{variant}: no {rel} under {wd}")
                        continue
                    if os.path.exists(out) and not args.force:
                        continue
                    tasks.append((model, level, pkg, variant, exe, out))

    print(f"[plan] {len(tasks)} embedding jobs ({len(models)} models x {len(levels)} levels)")
    if not tasks:
        return

    worker = os.path.join(HERE, "model_worker.py")

    def run(t):
        model, level, pkg, variant, exe, out = t
        cmd = [sys.executable, worker, "--model", model, "--input", exe, "--out", out]
        r = subprocess.run(cmd, capture_output=True, text=True)
        ok = r.returncode == 0 and os.path.exists(out)
        return t, ok, (r.stdout + r.stderr)[-400:]

    with ThreadPoolExecutor(max_workers=max(1, args.jobs)) as ex:
        for (model, level, pkg, variant, exe, out), ok, msg in ex.map(run, tasks):
            status = "ok" if ok else "FAIL"
            print(f"[{status}] {model} {level} {pkg}/{variant} -> {out}")
            if not ok:
                print(msg)


if __name__ == "__main__":
    main()
