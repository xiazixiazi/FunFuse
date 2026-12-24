#!/usr/bin/env python3
"""v3.1 — runtime ratio with GEOMETRIC mean at both levels.

Per package:  geometric mean of the per-program mean ratios
              (single-program packages are unchanged).
Cross-package: geometric mean over the 10 package values.
Arithmetic values are kept as reference columns. Old files untouched.

Usage: python3 scripts/make_runtime_v3_1_jihe.py
"""
import csv
import math
import os
import statistics as st

import make_runtime_v3 as m3

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, ".."))
RUNT = m3.RUNT
DATA = m3.DATA
OLD = m3.OLD
VARIANTS = ["sub", "bcf", "fla", "ollvm"]


def geomean(xs):
    xs = [x for x in xs if x > 0]
    return math.exp(sum(math.log(x) for x in xs) / len(xs)) if xs else None


def main():
    old = {}
    if os.path.exists(OLD):
        old = {(r["pkg"], r["variant"]): r.get("runtime_ratio", "")
               for r in csv.DictReader(open(OLD))}
    pkgs = sorted({fn.split(".")[0] for fn in os.listdir(RUNT)
                   if fn.endswith(".runs.csv")})
    rows = []
    for pkg in pkgs:
        data = m3.load_runs(pkg)
        if not data:
            continue
        prog_ratios = {}   # variant -> list of per-program mean ratios
        for prog in sorted(data):
            d = data[prog]
            if "base" not in d:
                continue
            for v in VARIANTS:
                if v not in d:
                    continue
                ts = d[v][-1]
                base = m3.base_session_for(d, v)
                if not base:
                    continue
                prog_ratios.setdefault(v, []).append(
                    st.mean(ts) / st.mean(base))
        for v in VARIANTS:
            if v not in prog_ratios:
                continue
            ratios = prog_ratios[v]
            rows.append({
                "pkg": pkg, "variant": v,
                "n_programs": len(ratios),
                "v3_1_pkg_geomean_ratio": round(geomean(ratios), 4),
                "v3_pkg_mean_ratio_ref": round(st.mean(ratios), 4),
                "v1_mean_ratio_ref": old.get((pkg, v), ""),
            })
        print(f"[{pkg}] " + " ".join(
            f"{v}: geomean={geomean(prog_ratios[v]):.3f} mean={st.mean(prog_ratios[v]):.3f}"
            for v in VARIANTS if v in prog_ratios))
    out = os.path.join(DATA, "runtime_v3_1_jihe.csv")
    with open(out, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)
    print(f"wrote {out} ({len(rows)} rows)")
    # cross-package aggregates
    print()
    print(f"{'variant':8s} {'pkg geomean-mean':>16s} {'arithmetic-mean':>15s} "
          f"{'median-of-pkgs':>15s} {'range':>14s}")
    for v in VARIANTS:
        vals = [r["v3_1_pkg_geomean_ratio"] for r in rows if r["variant"] == v]
        if not vals:
            continue
        print(f"{v:8s} {geomean(vals):16.3f} {st.mean(vals):15.3f} "
              f"{st.median(vals):15.3f} {min(vals):6.2f}-{max(vals):.2f}")


if __name__ == "__main__":
    main()
