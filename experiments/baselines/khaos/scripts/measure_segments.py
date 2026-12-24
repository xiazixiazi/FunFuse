#!/usr/bin/env python3
"""Segment-level and file-level expansion ratios for obfuscated binaries.

Metrics (from char3.tex "混淆成本评测指标"):
  ratio_text     = .text(obf) / .text(base)          (ALLOC|EXECINSTR sections)
  ratio_textdata = (.text+.data)(obf) / (...)(base)  (plus ALLOC|WRITE sections)
  ratio_file     = filesize(obf) / filesize(base)

Usage:
  measure_segments.py --base-exe F1 --obf-exe F2 [--objsum-base D1 --objsum-obf D2] \
                      --pkg P --level L --variant V --out results/segments/P.L.V.csv
"""
import argparse
import csv
import json
import os
import shutil
import subprocess
import sys
import tempfile


def stripped_size(exe):
    """Copy the executable, strip it, return the stripped file size.

    Uses $STRIP_BIN, else llvm-strip from the shared LLVM 14 install, else
    the system strip(1). Returns 0 if stripping fails."""
    tmp = tempfile.mktemp(suffix=os.path.basename(exe))
    try:
        shutil.copy2(exe, tmp)
        strip = (os.environ.get("STRIP_BIN")
                 or shutil.which("llvm-strip")
                 or shutil.which("strip"))
        if strip:
            r = subprocess.run([strip, tmp], capture_output=True)
            if r.returncode == 0:
                return os.path.getsize(tmp)
        return 0
    finally:
        try:
            os.unlink(tmp)
        except OSError:
            pass


def readelf_sections(exe):
    out = subprocess.run(["readelf", "-SW", exe], capture_output=True, text=True)
    text = data = 0
    in_sec = False
    for line in out.stdout.splitlines():
        # section lines look like: "  [ 1] .text  PROGBITS  addr  off  size ... FLAGS"
        if line.strip().startswith("["):
            in_sec = True
            name = line.split("]")[1].split()[0]
            fields = line.split()
            if "AX" in fields or ("X" in fields and "A" in fields):
                # size is the 6th whitespace field in readelf -SW output
                # (tokens: [Nr] name type addr off SIZE es flg ...)
                try:
                    size = int(fields[5], 16)
                except (ValueError, IndexError):
                    size = 0
                # metric is strictly the .text section (incl. .text.hot/-.unlikely
                # if hot/cold splitting produced them) — NOT .init/.plt/.fini
                if name.startswith(".text"):
                    text += size
            elif "WA" in fields or ("W" in fields and "A" in fields):
                try:
                    size = int(fields[5], 16)
                except (ValueError, IndexError):
                    size = 0
                if name not in (".dynamic", ".tdata", ".tbss"):
                    data += size
    return text, data


def size_totals(root):
    """Sum .text across all .o files under root (lib-only packages)."""
    objs = []
    for dirpath, dirnames, filenames in os.walk(root):
        for fn in filenames:
            if fn.endswith(".o"):
                p = os.path.join(dirpath, fn)
                with open(p, "rb") as f:
                    if f.read(4) == b"\x7fELF":
                        objs.append(p)
    if not objs:
        return 0, 0
    out = subprocess.run(["size", "-A"] + objs, capture_output=True, text=True)
    text = data = 0
    for line in out.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 3:
            name = parts[0]
            try:
                sz = int(parts[1])
            except ValueError:
                continue
            if name.startswith(".text"):
                text += sz
            elif name in (".data", ".data.rel", ".data.rel.ro", ".data.rel.local", ".data1"):
                data += sz
    return text, data


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base-exe", default="")
    ap.add_argument("--obf-exe", default="")
    ap.add_argument("--objsum-base", default="")
    ap.add_argument("--objsum-obf", default="")
    ap.add_argument("--pkg", required=True)
    ap.add_argument("--level", required=True)
    ap.add_argument("--variant", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    rows = []
    # 1) executable-level metrics
    if args.base_exe and args.obf_exe:
        bt, bd = readelf_sections(args.base_exe)
        ot, od = readelf_sections(args.obf_exe)
        bf = os.path.getsize(args.base_exe)
        of = os.path.getsize(args.obf_exe)
        bsf = stripped_size(args.base_exe)
        osf = stripped_size(args.obf_exe)
        rows.append(["exe", os.path.basename(args.base_exe),
                     bt, bd, bf, bsf, ot, od, of, osf,
                     f"{ot/bt:.6f}" if bt else "",
                     f"{(ot+od)/(bt+bd):.6f}" if (bt+bd) else "",
                     f"{of/bf:.6f}" if bf else "",
                     f"{osf/bsf:.6f}" if bsf else ""])
    # 2) object-sum metrics (cross-check / lib-only packages)
    if args.objsum_base and args.objsum_obf:
        bt, bd = size_totals(args.objsum_base)
        ot, od = size_totals(args.objsum_obf)
        rows.append(["objsum", "",
                     bt, bd, 0, 0, ot, od, 0, 0,
                     f"{ot/bt:.6f}" if bt else "",
                     f"{(ot+od)/(bt+bd):.6f}" if (bt+bd) else "",
                     "", ""])

    header = ["scope", "name",
              "base_text", "base_data", "base_file", "base_file_stripped",
              "obf_text", "obf_data", "obf_file", "obf_file_stripped",
              "ratio_text", "ratio_textdata", "ratio_file", "ratio_file_stripped"]
    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    with open(args.out, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(header)
        w.writerows(rows)
    print(f"[{args.pkg}/{args.level}/{args.variant}] {len(rows)} row(s) -> {args.out}")


if __name__ == "__main__":
    main()
