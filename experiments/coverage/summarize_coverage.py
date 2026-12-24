#!/usr/bin/env python3
"""summarize_coverage.py — cross-package coverage / data-sharing table.

Reads the per-package outputs of aggregate_fusion_stats.py under --root:

  <root>/<pkg>/coverage/coverage_totals.csv
  <root>/<pkg>/reduction/arg_local_per_pair.csv
  <root>/<pkg>/return/return_unification.csv

and writes:

  <out>  (default: <root>/summary_coverage.csv)
  <md>   (default: <root>/report_coverage.md)

Usage:
  python3 summarize_coverage.py --root results/coverage
  python3 summarize_coverage.py --root results/coverage --packages curl lua
"""

import argparse
import csv
import os

PKGS = ["sqlite", "lua", "coreutils", "binutils", "curl",
        "libxml2", "libpng", "tcpdump", "openssl", "leveldb"]
RET_KEYS = ["same", "void_one", "int", "ptr", "fp", "struct", "unknown"]


def read_csv(path):
    with open(path) as f:
        return list(csv.DictReader(f))


def pkg_row(root, pkg):
    base = os.path.join(root, pkg)
    cov_path = os.path.join(base, "coverage", "coverage_totals.csv")
    if not os.path.exists(cov_path):
        return None
    c = read_csv(cov_path)[0]
    d = {
        "pkg": pkg,
        "defined": int(c["defined"]),
        "fused": int(c["fused"]),
        "func_cov_pct": float(c["func_cov_pct"]),
        "instr_cov_pct": float(c["instr_cov_pct"]),
    }

    rp = os.path.join(base, "reduction", "arg_local_per_pair.csv")
    ab = aa = lb = la = vp = 0
    if os.path.exists(rp):
        for p in read_csv(rp):
            ab += int(p["a_args"]) + int(p["b_args"])
            aa += int(p["fused_args"])
            lb += int(p["a_locals"]) + int(p["b_locals"])
            la += int(p["fused_locals"])
            vp += 1 if int(p["vararg"]) else 0
    d.update({
        "pairs_ok": int(c["pairs_ok"]),
        "vararg_pairs": vp,
        "args_before": ab, "args_after": aa,
        "args_saved_pct": round(100.0 * (ab - aa) / ab, 2) if ab else 0.0,
        "locals_before": lb, "locals_after": la,
        "locals_saved_pct": round(100.0 * (lb - la) / lb, 2) if lb else 0.0,
    })

    rr = os.path.join(base, "return", "return_unification.csv")
    for k in RET_KEYS:
        d[k] = ""
    d.update({"needs_unification": "", "unification_pct": ""})
    if os.path.exists(rr):
        r = read_csv(rr)[0]
        for k in RET_KEYS:
            d[k] = int(r.get(k) or 0)
        d["needs_unification"] = int(r["needs_unification"])
        d["unification_pct"] = round(float(r["unification_pct"]), 2)
    return d


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=os.path.join(
        os.path.dirname(os.path.dirname(here)), "results", "coverage"))
    ap.add_argument("--packages", nargs="*", default=None)
    ap.add_argument("--out", default=None)
    ap.add_argument("--md", default=None)
    args = ap.parse_args()

    root = os.path.abspath(args.root)
    pkgs = args.packages if args.packages else PKGS
    rows = [r for r in (pkg_row(root, p) for p in pkgs) if r]
    if not rows:
        raise SystemExit(f"[FAIL] no coverage data under {root}")

    cols = ["pkg", "defined", "fused", "func_cov_pct", "pairs_ok",
            "vararg_pairs", "args_before", "args_after", "args_saved_pct",
            "locals_before", "locals_after", "locals_saved_pct",
            "needs_unification", "unification_pct"] + RET_KEYS
    out = args.out or os.path.join(root, "summary_coverage.csv")
    with open(out, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=cols)
        w.writeheader()
        for r in rows:
            w.writerow({k: r.get(k, "") for k in cols})

    # totals row (coverage is additive; reduction percentages are aggregated)
    tot = {"pkg": "TOTAL"}
    for k in ("defined", "fused", "pairs_ok", "vararg_pairs",
              "args_before", "args_after", "locals_before", "locals_after",
              "needs_unification"):
        tot[k] = sum(r[k] for r in rows)
    tot["func_cov_pct"] = round(100.0 * tot["fused"] / tot["defined"], 2) if tot["defined"] else 0.0
    tot["args_saved_pct"] = round(100.0 * (tot["args_before"] - tot["args_after"]) / tot["args_before"], 2) if tot["args_before"] else 0.0
    tot["locals_saved_pct"] = round(100.0 * (tot["locals_before"] - tot["locals_after"]) / tot["locals_before"], 2) if tot["locals_before"] else 0.0
    tot["unification_pct"] = round(100.0 * tot["needs_unification"] / tot["pairs_ok"], 2) if tot["pairs_ok"] else 0.0
    for k in RET_KEYS:
        tot[k] = sum(r[k] for r in rows if isinstance(r[k], int))
    with open(out, "a", newline="") as f:
        w = csv.DictWriter(f, fieldnames=cols)
        w.writerow({k: tot.get(k, "") for k in cols})

    md = ["# FunFuse coverage and data-sharing summary", "",
          "| package | defined | fused | fusion rate | pairs | vararg pairs | "
          "args reduced | locals reduced | return-unified pairs |",
          "|---|---|---|---|---|---|---|---|---|"]
    for r in rows + [tot]:
        md.append(
            f"| {r['pkg']} | {r['defined']} | {r['fused']} | {r['func_cov_pct']:.2f}% | "
            f"{r['pairs_ok']} | {r['vararg_pairs']} | "
            f"{r['args_before']}->{r['args_after']} ({r['args_saved_pct']:.2f}%) | "
            f"{r['locals_before']}->{r['locals_after']} ({r['locals_saved_pct']:.2f}%) | "
            f"{r['needs_unification']}/{r['pairs_ok']} ({r['unification_pct']:.2f}%) |")
    md.append("")
    mdp = args.md or os.path.join(root, "report_coverage.md")
    with open(mdp, "w") as f:
        f.write("\n".join(md) + "\n")

    print(f"[done] {len(rows)} packages -> {out}, {mdp}")


if __name__ == "__main__":
    main()
