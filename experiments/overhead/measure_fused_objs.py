#!/usr/bin/env python3
""".text ratio for the FUSED .o files only (metric 1).

The pass consumes .bc and produces .o, so the .text growth of the object
files that the pass actually transformed is the direct code-size metric.

For one package:
  * enumerate every ELF object file (.o, ET_REL) in the base and fused build
    trees, matched by path relative to each build-tree root,
  * measure the .text section size of each matched pair,
  * a pair is "fused" if .text(fused) != .text(base); unchanged pairs are
    host-tool / probe objects the pass never transformed and are excluded
    from the mean (kept in objs.csv with fused=0),
  * package metric: arithmetic mean of .text(fused)/.text(base) over fused .o.

Usage:
  measure_fused_objs.py --pkg P --base-tree DIR --obf-tree DIR --outdir DIR
"""
import argparse
import csv
import os
import statistics
import subprocess
import sys

ET_REL = 1


def elf_header(path):
    try:
        with open(path, "rb") as f:
            hdr = f.read(20)
    except OSError:
        return None, False
    if len(hdr) < 20 or hdr[:4] != b"\x7fELF":
        return None, False
    data_enc = hdr[5]
    endian = "little" if data_enc == 1 else "big" if data_enc == 2 else "little"
    return int.from_bytes(hdr[16:18], endian), True


def text_size(path):
    """Sum of .text / .text.* section sizes via `size -A` (decimal sizes).

    Same tool as measure_segments.py's objsum metric, so per-.o values are
    consistent with the v3.0 all-.o .text sums.  readelf -SW is NOT used
    here: for ET_REL it pads the section number as "[ 2]", which shifts the
    whitespace fields (size would be misread as the section offset)."""
    out = subprocess.run(["size", "-A", path], capture_output=True, text=True)
    text = 0
    for line in out.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[0].startswith(".text"):
            try:
                text += int(parts[1])
            except ValueError:
                pass
    return text


def find_objs(root):
    """Map relpath -> abspath for all ELF .o files under root."""
    found = {}
    seen_real = set()
    for dirpath, dirnames, filenames in os.walk(root):
        for fn in filenames:
            if not fn.endswith(".o"):
                continue
            p = os.path.join(dirpath, fn)
            if os.path.islink(p):
                continue
            et, is_elf = elf_header(p)
            if not is_elf or et != ET_REL:
                continue
            real = os.path.realpath(p)
            if real in seen_real:
                continue
            seen_real.add(real)
            found[os.path.relpath(p, root)] = p
    return found


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pkg", required=True)
    ap.add_argument("--base-tree", required=True)
    ap.add_argument("--obf-tree", required=True)
    ap.add_argument("--outdir", required=True)
    args = ap.parse_args()

    base = find_objs(args.base_tree)
    obf = find_objs(args.obf_tree)
    common = sorted(set(base) & set(obf))
    only_base = sorted(set(base) - set(obf))
    only_obf = sorted(set(obf) - set(base))

    rows = []
    for rel in common:
        bt = text_size(base[rel])
        ot = text_size(obf[rel])
        rows.append({
            "rel_path": rel,
            "base_text": bt,
            "obf_text": ot,
            "ratio_text": (ot / bt) if bt else None,
            "fused": 1 if (bt and ot != bt) else 0,
        })

    fused = [r for r in rows if r["fused"]]
    unchanged = [r for r in rows if not r["fused"]]
    ratios = [r["ratio_text"] for r in fused if r["ratio_text"] is not None]
    sum_bt = sum(r["base_text"] for r in fused)
    sum_ot = sum(r["obf_text"] for r in fused)

    summary = {
        "pkg": args.pkg,
        "n_obj_base": len(base),
        "n_obj_v3": len(obf),
        "n_pairs": len(rows),
        "n_fused": len(fused),
        "n_unchanged_excluded": len(unchanged),
        "n_only_base": len(only_base),
        "n_only_v3": len(only_obf),
        "mean_ratio_text_fused": statistics.mean(ratios) if ratios else None,
        "median_ratio_text_fused": statistics.median(ratios) if ratios else None,
        "min_ratio_text_fused": min(ratios) if ratios else None,
        "max_ratio_text_fused": max(ratios) if ratios else None,
        "weighted_ratio_text_fused": (sum_ot / sum_bt) if sum_bt else None,
    }

    pkgdir = os.path.join(args.outdir, args.pkg)
    os.makedirs(pkgdir, exist_ok=True)
    with open(os.path.join(pkgdir, "objs.csv"), "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["rel_path", "base_text", "obf_text", "ratio_text", "fused"])
        for r in rows:
            w.writerow([
                r["rel_path"], r["base_text"], r["obf_text"],
                f"{r['ratio_text']:.6f}" if r["ratio_text"] is not None else "",
                r["fused"],
            ])
    with open(os.path.join(pkgdir, "unmatched.txt"), "w") as f:
        f.write("# present only in base\n")
        f.writelines(x + "\n" for x in only_base)
        f.write("# present only in v3\n")
        f.writelines(x + "\n" for x in only_obf)
    with open(os.path.join(pkgdir, "summary.csv"), "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(summary.keys()))
        w.writeheader()
        w.writerow(summary)

    fmt = lambda v: f"{v:.6f}" if v is not None else "-"
    print(f"[{args.pkg}] .o base={len(base)} v3={len(obf)} pairs={len(rows)} "
          f"fused={len(fused)} unchanged={len(unchanged)} "
          f"unmatched(base-only={len(only_base)}, v3-only={len(only_obf)}) "
          f"mean_text_fused={fmt(summary['mean_ratio_text_fused'])} "
          f"weighted={fmt(summary['weighted_ratio_text_fused'])}")


if __name__ == "__main__":
    sys.exit(main())
