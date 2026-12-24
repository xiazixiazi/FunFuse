#!/usr/bin/env python3
"""compare_baselines.py — baseline comparison table (FunFuse vs OLLVM/Tigress).

Reads the paper-comparison table (data/comparison_table.csv), verifies the
two cost-effectiveness metrics against the reported ratios:

    C_B = (R_B - 1) / (1 - S)          (code-size cost per unit similarity drop)
    C_T = (R_T - 1) / (1 - S)          (runtime cost per unit similarity drop)

where R_B is the .text CER, R_T the runtime ratio, and S the BinDiff
similarity (0-1). Lower C_B / C_T mean lower resource cost for the same
reduction in structural similarity.

Writes:
  <outdir>/comparison_table.csv
  <outdir>/comparison_table.md

Usage:
  python3 compare_baselines.py
  python3 compare_baselines.py --data data/comparison_table.csv --outdir ../../results/baselines
"""

import argparse
import csv
import os

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", default=os.path.join(HERE, "data", "comparison_table.csv"))
    ap.add_argument("--outdir", default=os.path.join(ROOT, "results", "baselines"))
    args = ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)

    with open(args.data, newline="") as f:
        rows = list(csv.DictReader(f))

    out_rows = []
    warn = 0
    for r in rows:
        rb = float(r["text_cer"])
        rt = float(r["runtime_ratio"])
        s = float(r["bindiff_pct"]) / 100.0
        den = 1.0 - s
        cb_calc = (rb - 1.0) / den if den > 0 else float("nan")
        ct_calc = (rt - 1.0) / den if den > 0 else float("nan")
        cb_tab = float(r["c_b"])
        ct_tab = float(r["c_t"])
        if abs(cb_calc - cb_tab) > 0.05 or abs(ct_calc - ct_tab) > 0.05:
            print(f"[warn] {r['method']} {r['configuration']}: "
                  f"C_B {cb_tab} vs calc {cb_calc:.4f}, "
                  f"C_T {ct_tab} vs calc {ct_calc:.4f}")
            warn += 1
        out_rows.append({
            "method": r["method"],
            "configuration": r["configuration"],
            "text_cer": r["text_cer"],
            "runtime_ratio": r["runtime_ratio"],
            "bindiff_pct": r["bindiff_pct"],
            "c_b": r["c_b"],
            "c_t": r["c_t"],
            "c_b_check": f"{cb_calc:.4f}",
            "c_t_check": f"{ct_calc:.4f}",
        })

    cols = ["method", "configuration", "text_cer", "runtime_ratio",
            "bindiff_pct", "c_b", "c_t", "c_b_check", "c_t_check"]
    out_csv = os.path.join(args.outdir, "comparison_table.csv")
    with open(out_csv, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=cols)
        w.writeheader()
        w.writerows(out_rows)

    md = [
        "# Comparison with OLLVM and Tigress",
        "",
        "C_B = (R_B - 1) / (1 - S), C_T = (R_T - 1) / (1 - S), "
        "with S the BinDiff similarity (0-1).",
        "",
        "| Method | Configuration | .text CER | Runtime ratio | BinDiff similarity (%) | C_B | C_T |",
        "|---|---|---:|---:|---:|---:|---:|",
    ]
    for r in out_rows:
        md.append(f"| {r['method']} | {r['configuration']} | {r['text_cer']} | "
                  f"{r['runtime_ratio']} | {r['bindiff_pct']} | {r['c_b']} | {r['c_t']} |")
    md.append("")
    out_md = os.path.join(args.outdir, "comparison_table.md")
    with open(out_md, "w") as f:
        f.write("\n".join(md))

    print(f"[done] {len(out_rows)} rows -> {out_csv}, {out_md}"
          + (f" ({warn} check warning(s))" if warn else ""))


if __name__ == "__main__":
    main()
