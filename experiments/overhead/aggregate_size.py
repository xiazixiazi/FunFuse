#!/usr/bin/env python3
"""aggregate_size.py — cross-package code-size overhead table.

Reads the per-package outputs of measure_fused_objs.py and measure_all_elfs.py:

  <root>/obj_ratio/<pkg>/summary.csv   (fused .o .text ratios)
  <root>/elf_ratio/<pkg>/summary.csv   (all ELF .text / file-size ratios)

and writes:

  <root>/summary_size.csv
  <root>/report_size.md

Usage:
  python3 aggregate_size.py --root results/overhead/size
"""

import argparse
import csv
import os

PKGS = ["coreutils", "binutils", "curl", "tcpdump", "lua", "openssl",
        "libxml2", "sqlite", "leveldb", "libpng"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", required=True, help="size result root")
    args = ap.parse_args()

    obj_root = os.path.join(args.root, "obj_ratio")
    elf_root = os.path.join(args.root, "elf_ratio")

    have = [d for d in PKGS
            if os.path.isfile(os.path.join(obj_root, d, "summary.csv"))
            and os.path.isfile(os.path.join(elf_root, d, "summary.csv"))]
    if not have:
        raise SystemExit(f"[FAIL] no size data under {args.root}")
    extra = sorted(set(os.listdir(obj_root)) - set(PKGS))
    for d in extra:
        if os.path.isfile(os.path.join(obj_root, d, "summary.csv")) and \
           os.path.isfile(os.path.join(elf_root, d, "summary.csv")):
            have.append(d)

    rows = []
    for p in have:
        with open(os.path.join(obj_root, p, "summary.csv")) as f:
            o = next(csv.DictReader(f))
        with open(os.path.join(elf_root, p, "summary.csv")) as f:
            e = next(csv.DictReader(f))
        rows.append({
            "pkg": p,
            "n_obj_pairs": o.get("n_pairs", ""),
            "n_obj_fused": o.get("n_fused", ""),
            "weighted_text_ratio_fused_obj": o.get("weighted_ratio_text_fused", ""),
            "median_text_ratio_fused_obj": o.get("median_ratio_text_fused", ""),
            "mean_text_ratio_fused_obj_ref": o.get("mean_ratio_text_fused", ""),
            "n_elf_pairs": e.get("n_pairs", ""),
            "n_elf_measured": e.get("n_measured", ""),
            "n_elf_excluded": e.get("n_untransformed_excluded", ""),
            "mean_elf_text_ratio": e.get("mean_ratio_text", ""),
            "median_elf_text_ratio": e.get("median_ratio_text", ""),
            "mean_elf_stripped_size_ratio": e.get("mean_ratio_file_stripped", ""),
            "mean_elf_file_ratio": e.get("mean_ratio_file", ""),
        })

    fields = list(rows[0].keys())
    out_csv = os.path.join(args.root, "summary_size.csv")
    with open(out_csv, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        w.writerows(rows)

    def num(r, k):
        try:
            return float(r[k])
        except (KeyError, TypeError, ValueError):
            return None

    def f4(v):
        return f"{v:.4f}" if v is not None else "-"

    # unweighted mean across packages for the main ratios
    def mean_col(k):
        xs = [num(r, k) for r in rows if num(r, k) is not None]
        return sum(xs) / len(xs) if xs else None

    totals = {"pkg": "MEAN",
              "weighted_text_ratio_fused_obj": mean_col("weighted_text_ratio_fused_obj"),
              "mean_elf_text_ratio": mean_col("mean_elf_text_ratio"),
              "mean_elf_stripped_size_ratio": mean_col("mean_elf_stripped_size_ratio")}

    md = [
        "# FunFuse code-size overhead (CER)",
        "",
        "CER = size(fused) / size(base); values closer to 1 mean lower overhead.",
        "",
        "- **fused .o .text ratio**: byte-weighted `sum .text(fused .o) / "
        "sum .text(base .o)` over the object files the pass actually transformed "
        "(`weighted_text_ratio_fused_obj`); unchanged host/probe objects excluded.",
        "- **ELF .text ratio**: mean per-ELF `sum .text(fused) / sum .text(base)` "
        "over matched executables/shared libraries (untransformed ELFs excluded).",
        "- **stripped ELF ratio**: mean per-ELF `size(strip(fused)) / size(strip(base))`.",
        "",
        "| package | .o pairs | fused .o | fused .o .text CER | ELF pairs | ELF .text CER | stripped ELF CER |",
        "|---|---|---|---|---|---|---|",
    ]
    for r in rows:
        md.append(
            f"| {r['pkg']} | {r['n_obj_pairs']} | {r['n_obj_fused']} | "
            f"**{f4(num(r, 'weighted_text_ratio_fused_obj'))}** | "
            f"{r['n_elf_pairs']} | {f4(num(r, 'mean_elf_text_ratio'))} | "
            f"**{f4(num(r, 'mean_elf_stripped_size_ratio'))}** |")
    md.append(
        f"| **{totals['pkg']}** | | | "
        f"**{f4(totals['weighted_text_ratio_fused_obj'])}** | | "
        f"**{f4(totals['mean_elf_text_ratio'])}** | "
        f"**{f4(totals['mean_elf_stripped_size_ratio'])}** |")
    md += ["", f"Details: `obj_ratio/<pkg>/objs.csv`, `elf_ratio/<pkg>/elfs.csv`.",
           f"Summary CSV: `{os.path.basename(out_csv)}`.", ""]

    out_md = os.path.join(args.root, "report_size.md")
    with open(out_md, "w") as f:
        f.write("\n".join(md))
    print(f"[done] {len(rows)} packages -> {out_csv}, {out_md}")


if __name__ == "__main__":
    main()
