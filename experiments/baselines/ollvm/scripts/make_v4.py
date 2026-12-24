#!/usr/bin/env python3
"""Build the v4 combined dataset from the v3 measurements (read-only).

v4 = { .text ratio (.o) from v3, runtime ratio from v3.1 (geometric mean
       at program->package and package->aggregate levels), BinDiff from v3 }.
No measurement is re-run; no v1/v2/v3 file is modified.

Usage: python3 scripts/make_v4.py
"""
import csv
import math
import os
import statistics as st

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, ".."))
DATA = os.path.join(ROOT, "data")
V3 = DATA

PKGS = ["zlib", "lua", "libpng", "libxml2", "libpcap", "tcpdump", "curl",
        "openssl", "leveldb", "coreutils", "binutils"]
VARIANTS = ["sub", "bcf", "fla", "ollvm"]


def load(path):
    with open(path) as f:
        return list(csv.DictReader(f))


def geomean(xs):
    xs = [x for x in xs if x > 0]
    return math.exp(sum(math.log(x) for x in xs) / len(xs)) if xs else None


def main():
    txt = {r["pkg"]: r for r in load(os.path.join(V3, "text_ratio_v3.csv"))}
    rt = {(r["pkg"], r["variant"]): r
          for r in load(os.path.join(V3, "runtime_v3_1_jihe.csv"))}
    bd = {(r["pkg"], r["variant"]): r
          for r in load(os.path.join(V3, "bindiff_similarity_v3.csv"))}

    rows = []
    for p in PKGS:
        for v in VARIANTS:
            b = bd.get((p, v), {})
            rows.append({
                "pkg": p, "variant": v,
                "text_ratio_o": txt[p][v],
                "runtime_geomean": rt[(p, v)]["v3_1_pkg_geomean_ratio"]
                if (p, v) in rt else "",
                "bindiff_pct": b.get("official_similarity_pct", ""),
                "bindiff_confidence_pct": b.get("official_confidence_pct", ""),
            })

    out = os.path.join(DATA, "v4_results.csv")
    with open(out, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)
    print(f"wrote {out} ({len(rows)} rows)")

    # cross-package aggregates (11 pkgs; runtime over the 10 with data)
    agg = []
    for v in VARIANTS:
        tx = [float(r["text_ratio_o"]) for r in rows if r["variant"] == v]
        rts = [float(r["runtime_geomean"]) for r in rows
               if r["variant"] == v and r["runtime_geomean"]]
        bds = [float(r["bindiff_pct"]) for r in rows
               if r["variant"] == v and r["bindiff_pct"]]
        agg.append({
            "variant": v,
            "text_ratio_o_mean": round(st.mean(tx), 3),
            "runtime_geomean_of_pkgs": round(geomean(rts), 3) if rts else "",
            "runtime_arithmetic_ref": round(st.mean(rts), 3) if rts else "",
            "runtime_pkg_median": round(st.median(rts), 3) if rts else "",
            "bindiff_mean_pct": round(st.mean(bds), 2) if bds else "",
            "bindiff_range": (f"{min(bds):.1f}-{max(bds):.1f}" if bds else ""),
        })
    aout = os.path.join(DATA, "v4_aggregates.csv")
    with open(aout, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(agg[0].keys()))
        w.writeheader()
        w.writerows(agg)
    print(f"wrote {aout}")

    # REPORT_V4.md
    md = ["# OLLVM v4.0 — combined dataset\n",
          "**Metrics:** object-level `.text` ratio (v3) · runtime ratio with "
          "geometric mean at program→package and package→aggregate levels "
          "(v3.1) · BinDiff whole-ELF similarity (v3). 11 packages, sqlite "
          "excluded. No measurement re-run; all source files remain "
          "unchanged.\n",
          "## Per package\n",
          "Each cell: `.text(.o)` / runtime geomean / BinDiff %.\n",
          "| package | sub | bcf (30%) | fla | ollvm |",
          "|---|---|---|---|---|"]
    byp = {}
    for r in rows:
        byp.setdefault(r["pkg"], {})[r["variant"]] = r
    for p in PKGS:
        cells = []
        for v in VARIANTS:
            r = byp[p][v]
            t = f"{float(r['text_ratio_o']):.3f}"
            rt2 = f"{float(r['runtime_geomean']):.2f}" if r["runtime_geomean"] else "—"
            b = f"{float(r['bindiff_pct']):.1f}" if r["bindiff_pct"] else "—"
            cells.append(f"{t} / {rt2}x / {b}%")
        md.append(f"| {p} | " + " | ".join(cells) + " |")
    md.append("\n## Cross-package aggregates (11 packages)\n")
    md.append("| variant | `.text`(.o) mean | runtime geomean (arithmetic ref, "
              "pkg median) | BinDiff mean (range) |")
    md.append("|---|---|---|---|")
    for a in agg:
        md.append(f"| {a['variant']} | {a['text_ratio_o_mean']} | "
                  f"{a['runtime_geomean_of_pkgs']}x "
                  f"({a['runtime_arithmetic_ref']}x, {a['runtime_pkg_median']}x) | "
                  f"{a['bindiff_mean_pct']}% ({a['bindiff_range']}) |")
    md.append("""
## Provenance

| metric | source file (read-only) |
|---|---|
| `.text`(.o) | `../ollvm_v3_bcf_prob03/data/text_ratio_v3.csv` |
| runtime geomean | `../ollvm_v3_bcf_prob03/data/runtime_v3_1_jihe.csv` (`v3_1_pkg_geomean_ratio`) |
| BinDiff | `../ollvm_v3_bcf_prob03/data/bindiff_similarity_v3.csv` |

Definitions: `.text`(.o) = sum of `.text*` sections over de-duplicated
objects, obf/base; runtime ratio per program = mean_obf/mean_base (100
interleaved runs), package = geometric mean over its programs, aggregate =
geometric mean over packages (SPEC CPU convention); BinDiff = BinDiff 7
whole-ELF similarity on stripped binaries. libpcap has no runtime program;
sqlite excluded by user decision.
""")
    rp = os.path.join(ROOT, "REPORT_V4.md")
    open(rp, "w").write("\n".join(md))
    print(f"wrote {rp}")


if __name__ == "__main__":
    main()
