#!/usr/bin/env python3
"""Per-function Code Expansion Ratio (CER) measurement for function-level
obfuscation passes (bcf / flattening / sub / ollvm).

CER(f) = Size_obf(f) / Size_base(f)

Function sizes come from `nm -S` on relocatable .o files, matched by
object-file relative path AND symbol name (static functions duplicate
names across TUs, so final-binary symbol tables would be ambiguous).
Unlike func-split, these passes keep function boundaries intact, so the
obfuscated build contains the same symbol names.

Usage:
  measure_cer.py --baseline DIR --obf DIR --pkg P --level L --variant V \
                 --out results/cer/P.L.V.csv
"""
import argparse
import csv
import json
import os
import re
import statistics
import subprocess

TYPES = set("tTwW")


def is_elf(path):
    with open(path, "rb") as f:
        return f.read(4) == b"\x7fELF"


def find_objects(root):
    objs = []
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in (".git", ".libs-tmp")]
        for fn in filenames:
            if fn.endswith(".o"):
                p = os.path.join(dirpath, fn)
                if is_elf(p):
                    objs.append(p)
    return objs


NM_RE = re.compile(
    r"^\s*([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s+([A-Za-z?])\s+(.+)$")


def nm_sizes(obj):
    """Return {symbol_name: size} for text symbols in a relocatable .o."""
    out = subprocess.run(["nm", "-S", obj], capture_output=True, text=True)
    sizes = {}
    for line in out.stdout.splitlines():
        m = NM_RE.match(line)
        if not m:
            continue
        addr, size, typ, name = m.groups()
        if typ not in TYPES:
            continue
        sizes[name] = int(size, 16)
    return sizes


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--baseline", required=True)
    ap.add_argument("--obf", required=True)
    ap.add_argument("--pkg", required=True)
    ap.add_argument("--level", required=True)
    ap.add_argument("--variant", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    base_objs = {os.path.relpath(p, args.baseline): p for p in find_objects(args.baseline)}
    obf_objs = {os.path.relpath(p, args.obf): p for p in find_objects(args.obf)}

    rows = []
    n_obf = 0          # matched functions with valid CER
    n_skipped = 0      # function only in one side or zero-size base
    n_no_orig = 0      # no matching base .o for the obf .o

    for relpath, obf_path in sorted(obf_objs.items()):
        base_path = base_objs.get(relpath)
        obf_syms = nm_sizes(obf_path)
        base_syms = nm_sizes(base_path) if base_path else {}
        if not base_syms:
            n_no_orig += len(obf_syms)
            continue
        for name, size_a in sorted(obf_syms.items()):
            size_o = base_syms.get(name)
            if size_o is None:
                # obfuscation-added helper symbol (e.g. flattening dispatch
                # is inside the function, but some passes emit new syms)
                rows.append([args.pkg, args.level, args.variant, relpath, name,
                             "", size_a, "", "", "no_orig"])
                n_no_orig += 1
                continue
            if size_o == 0:
                rows.append([args.pkg, args.level, args.variant, relpath, name,
                             0, size_a, "", "", "skipped"])
                n_skipped += 1
                continue
            cer = size_a / size_o
            rows.append([args.pkg, args.level, args.variant, relpath, name,
                         size_o, size_a, "", f"{cer:.6f}", "obf"])
            n_obf += 1

    header = ["pkg", "opt", "variant", "obj_relpath", "func",
              "size_o", "size_a", "size_b", "cer", "status"]
    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    with open(args.out, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(header)
        w.writerows(rows)

    cers = [float(r[8]) for r in rows if r[9] == "obf"]
    summary = {
        "pkg": args.pkg, "opt": args.level, "variant": args.variant,
        "n_obf": n_obf,
        "n_skipped": n_skipped,
        "n_no_orig": n_no_orig,
        "n_obj_matched": len(set(base_objs) & set(obf_objs)),
        "mean_cer": statistics.mean(cers) if cers else None,
        "median_cer": statistics.median(cers) if cers else None,
    }
    if cers:
        q = statistics.quantiles(cers, n=4)
        summary.update(q1=q[0], q3=q[2], min_cer=min(cers), max_cer=max(cers),
                       frac_gt_10=sum(1 for c in cers if c > 10) / len(cers))
    with open(args.out + ".summary.json", "w") as f:
        json.dump(summary, f, indent=2)
    print(f"[{args.pkg}/{args.level}/{args.variant}] obf={n_obf} "
          f"skipped={n_skipped} no_orig={n_no_orig} "
          f"mean={summary['mean_cer']} median={summary['median_cer']}")


if __name__ == "__main__":
    main()
