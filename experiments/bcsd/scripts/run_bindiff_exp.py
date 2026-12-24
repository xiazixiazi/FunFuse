#!/usr/bin/env python3
"""run_bindiff_exp.py — BinDiff structural-similarity experiment.

For every benchmark package this script compares the representative original
(base) ELF with the fused ELF (symbols stripped with llvm-strip/strip), using
IDA Pro + BinExport to produce BinExport files and BinDiff to compute the
whole-ELF similarity; a base-vs-base control run validates the pipeline.

Build trees:
  <work>/<pkg>-<level>-base/        and   <work>/<pkg>-<level>-fused/
(see make_bcsd_builds.sh / experiments/coverage/build_pkg.sh). The
representative ELF per package is read from data/bcsd_artifacts.json.

Outputs (default <outdir> = <repo>/results/bcsd/bindiff):
  summary_<level>.csv
  report_bindiff_<level>.md
  <pkg>/{base,obf}/{...}.BinExport  <pkg>/out/*.log  <pkg>/out_control/*.log

Requirements: IDA Pro (headless idat64) and BinDiff 7 (proprietary, not
redistributed); paths via IDA_PATH / BINDIFF (or found on PATH).

Usage:
  python3 run_bindiff_exp.py --level O0
  python3 run_bindiff_exp.py --level O2 --packages curl lua
"""

import argparse
import csv
import json
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
DATA = os.path.join(HERE, "..", "data")

IDA = os.environ.get("IDA_PATH") or shutil.which("idat64") or "/home/wr/my_lib/idapro-8.2/idat64"
BINDIFF = os.environ.get("BINDIFF") or shutil.which("bindiff") or "/usr/bin/bindiff"
STRIP = (os.environ.get("STRIP_BIN") or shutil.which("llvm-strip")
         or shutil.which("strip") or "/usr/local/bin/llvm-strip")


def find_exe(workdir, rel):
    if not os.path.isdir(workdir):
        return None
    p = os.path.join(workdir, rel)
    if os.path.exists(p):
        return p
    base = os.path.basename(rel)
    for dp, _, files in os.walk(workdir):
        if base in files:
            cand = os.path.join(dp, base)
            if os.access(cand, os.X_OK) and not os.path.isdir(cand):
                return cand
    return None


def strip_copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)
    subprocess.run([STRIP, "--strip-all", dst], check=True)
    return dst


def binexport(binary, out_dir, tag, timeout=1800):
    os.makedirs(out_dir, exist_ok=True)
    out = os.path.join(out_dir, f"{tag}.BinExport")
    if os.path.exists(out):
        return out, 0.0
    cmd = [IDA, "-OBinExportAutoAction:BinExportBinary",
           f"-OBinExportModule:{out}", "-A", binary]
    t0 = time.time()
    r = subprocess.run(cmd, cwd=out_dir, capture_output=True, text=True,
                       timeout=timeout)
    if r.returncode != 0 or not os.path.exists(out):
        raise RuntimeError(f"IDA export failed rc={r.returncode}: "
                           f"{(r.stderr or r.stdout)[-300:]}")
    return out, time.time() - t0


def bindiff(primary, secondary, out_dir, tag, timeout=900):
    os.makedirs(out_dir, exist_ok=True)
    cmd = [BINDIFF, "--primary", primary, "--secondary", secondary,
           "--output_dir", out_dir]
    t0 = time.time()
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    txt = (r.stdout or "") + (r.stderr or "")
    sim = conf = None
    m = re.search(r"Similarity:\s*([\d.]+)%\s*\(Confidence:\s*([\d.]+)%\)", txt)
    if m:
        sim, conf = float(m.group(1)), float(m.group(2))
    counts = {}
    m = re.search(r"primary:\s*\S+:\s*(\d+) functions,\s*(\d+) calls", txt)
    if m:
        counts["base_funcs"], counts["base_calls"] = int(m.group(1)), int(m.group(2))
    m = re.search(r"secondary:\s*\S+:\s*(\d+) functions,\s*(\d+) calls", txt)
    if m:
        counts["obf_funcs"], counts["obf_calls"] = int(m.group(1)), int(m.group(2))
    m = re.search(r"matched:\s*(\d+) of (\d+)/(\d+)\s*"
                  r"\(primary/secondary,\s*(\d+)/(\d+) non-library\)", txt)
    if m:
        counts.update({"matched": int(m.group(1)),
                       "matched_primary": int(m.group(2)),
                       "matched_secondary": int(m.group(3)),
                       "matched_nonlib_primary": int(m.group(4)),
                       "matched_nonlib_secondary": int(m.group(5))})
    with open(os.path.join(out_dir, f"{tag}.log"), "w") as f:
        f.write(txt)
    return sim, conf, counts, time.time() - t0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--level", default="O2", choices=["O0", "O1", "O2", "O3"])
    ap.add_argument("--packages", nargs="*", default=None)
    ap.add_argument("--work", default=os.environ.get("FUNFUSE_WORK", os.path.join(REPO, "work")))
    ap.add_argument("--outdir", default=os.path.join(REPO, "results", "bcsd", "bindiff"))
    ap.add_argument("--artifacts", default=os.path.join(DATA, "bcsd_artifacts.json"))
    ap.add_argument("--fused-variant", default="fused", help="fused build suffix (default fused)")
    ap.add_argument("--base-variant", default="base")
    ap.add_argument("--force", action="store_true")
    args = ap.parse_args()

    artifacts = json.load(open(args.artifacts))
    pkgs = args.packages if args.packages else list(artifacts)
    if not os.path.exists(IDA):
        raise SystemExit(f"IDA idat64 not found: {IDA} (set IDA_PATH)")
    if not shutil.which(BINDIFF) and not os.path.exists(BINDIFF):
        raise SystemExit(f"BinDiff not found: {BINDIFF} (set BINDIFF)")

    rows = []
    for pkg in pkgs:
        rel = artifacts.get(pkg)
        if not rel:
            print(f"[skip] no artifact entry for {pkg}")
            continue
        name = os.path.basename(rel)
        b = find_exe(os.path.join(args.work, f"{pkg}-{args.level}-{args.base_variant}"), rel)
        o = find_exe(os.path.join(args.work, f"{pkg}-{args.level}-{args.fused_variant}"), rel)
        if not b or not o:
            print(f"[skip] {pkg}: base={b} obf={o}")
            continue
        d = os.path.join(args.outdir, pkg)
        if args.force and os.path.isdir(d):
            shutil.rmtree(d)
        bdir, odir = os.path.join(d, "base"), os.path.join(d, "obf")
        outdir, cdir = os.path.join(d, "out"), os.path.join(d, "out_control")
        bb = strip_copy(b, os.path.join(bdir, f"{name}.base"))
        oo = strip_copy(o, os.path.join(odir, f"{name}.{args.fused_variant}"))
        try:
            be_b, t_ida_b = binexport(bb, bdir, f"{name}.base")
            be_o, t_ida_o = binexport(oo, odir, f"{name}.{args.fused_variant}")
        except Exception as e:  # noqa: BLE001
            print(f"[FAIL] {pkg}: IDA export: {e}")
            continue
        try:
            sim, conf, c, t_bd = bindiff(be_b, be_o, outdir, f"{pkg}_vs_{args.fused_variant}")
            csim, cconf, cc, t_ctrl = bindiff(be_b, be_b, cdir, f"{pkg}_control")
        except Exception as e:  # noqa: BLE001
            print(f"[FAIL] {pkg}: bindiff: {e}")
            continue
        row = {"level": args.level, "pkg": pkg,
               "base_elf": os.path.relpath(b, args.work),
               "obf_elf": os.path.relpath(o, args.work),
               "base_funcs": c.get("base_funcs", ""),
               "obf_funcs": c.get("obf_funcs", ""),
               "matched": c.get("matched", ""),
               "similarity_pct": sim, "confidence_pct": conf,
               "control_similarity_pct": csim,
               "control_confidence_pct": cconf,
               "ida_sec": round(t_ida_b + t_ida_o, 1),
               "bindiff_sec": round(t_bd + t_ctrl, 1)}
        rows.append(row)
        print(f"[ok] {pkg}: sim={sim}% conf={conf}% matched={c.get('matched')} "
              f"control={csim}% (IDA {row['ida_sec']}s)")
    if not rows:
        raise SystemExit("[FAIL] no results")
    os.makedirs(args.outdir, exist_ok=True)
    csv_path = os.path.join(args.outdir, f"summary_{args.level}.csv")
    with open(csv_path, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)
    md = [f"# BinDiff — {args.level} (base vs fused, symbols stripped)\n",
          "| package | base funcs | obf funcs | matched | similarity | confidence | control (base vs base) |",
          "|---|---|---|---|---|---|---|"]
    for r in rows:
        md.append(f"| {r['pkg']} | {r['base_funcs']} | {r['obf_funcs']} | "
                  f"{r['matched']} | {r['similarity_pct']}% | "
                  f"{r['confidence_pct']}% | {r['control_similarity_pct']}% |")
    with open(os.path.join(args.outdir, f"report_bindiff_{args.level}.md"), "w") as f:
        f.write("\n".join(md) + "\n")
    print("[done]", csv_path)


if __name__ == "__main__":
    main()
