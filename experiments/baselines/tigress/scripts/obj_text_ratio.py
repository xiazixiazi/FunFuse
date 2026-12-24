#!/usr/bin/env python3
"""
v2.0: per-.o .text size ratios for the Tigress campaign.

The linked ELF (.out/.so) mixes obfuscated TUs with un-obfuscated library
code, diluting the code-size ratio. This script measures the .text of each
.o that Tigress actually obfuscated (orig tree vs obf tree, same path), so
the ratio reflects the transformed translation unit itself, with no linker
dilution. Non-obfuscated .o files are measured too as a control group
(their ratio must be 1.0 - validates that the two trees build identically).

Output (tigress_obj_text_v2.0/data/):
  obj_text_ratio.csv    one row per .o: pkg, variant, object, orig_text,
                        obf_text, ratio, obfuscated(1/0)
  obj_text_summary.csv  per pkg x variant: n, sum/mean/median over obfuscated
                        .o, control-group mean (must be 1.0)

Usage: python3 obj_text_ratio.py [--pkgs p1,p2] [--variants v1,v2]
"""
import os
import csv
import sys
import glob
import argparse
import subprocess

BASE = os.environ.get("TIGRESS_BASE", os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DEFAULT_OUT = os.path.join(BASE, "tigress_obj_text_v2.0", "data")
VARIANTS = ["flatten", "opaque", "flatten_opaque", "split"]


def pkgs():
    return sorted(os.path.basename(d)[: -len("_obf_flatten")]
                  for d in glob.glob(os.path.join(BASE, "*_obf_flatten"))
                  if os.path.isdir(d))


def find_c_files(tree, marker):
    """Relative paths of .c files in tree (marker: with/without Tigress markers).
    Empty pattern "" lists every .c (grep never falls back to reading stdin)."""
    args = ["grep", "-rl", "--include=*.c", "--exclude=*.pro.c*"]
    args.append("BEGIN FUNCTION-DEF" if marker else "")
    args.append(tree)
    p = subprocess.run(args, capture_output=True, text=True)
    return [os.path.relpath(l, tree) for l in p.stdout.splitlines() if l.strip()]


def matching_o(tree, rel_c):
    """Rel paths of the .o files built from rel_c, under every naming scheme:
    plain <name>.o, libtool .libs/<name>.o, curl's <lib>_la-<name>.o and
    <prog>-<name>.o variants. Returns rel paths relative to tree."""
    d = os.path.dirname(rel_c)
    name = os.path.splitext(os.path.basename(rel_c))[0]
    pats = [os.path.join(d, name + ".o"), os.path.join(d, ".libs", name + ".o"),
            os.path.join(d, "*-" + name + ".o"),
            os.path.join(d, ".libs", "*-" + name + ".o")]
    out = []
    for pat in pats:
        for hit in glob.glob(os.path.join(tree, pat)):
            out.append(os.path.relpath(hit, tree))
    return sorted(set(out))


def size_text(path):
    r = subprocess.run(["size", path], capture_output=True, text=True,
                       check=True)
    return int(r.stdout.strip().splitlines()[1].split()[0])


def main():
    global OUT, BASE
    ap = argparse.ArgumentParser()
    ap.add_argument("--pkgs", default=None)
    ap.add_argument("--variants", default=None)
    ap.add_argument("--out", default=DEFAULT_OUT)
    ap.add_argument("--base", default=BASE)
    args = ap.parse_args()
    OUT = os.path.abspath(args.out)
    BASE = os.path.abspath(args.base)
    os.makedirs(OUT, exist_ok=True)
    sel_pkgs = args.pkgs.split(",") if args.pkgs else pkgs()
    sel_var = args.variants.split(",") if args.variants else VARIANTS

    rows = []
    for pkg in sel_pkgs:
        orig_tree = os.path.join(BASE, pkg)
        for variant in sel_var:
            tree = os.path.join(BASE, f"{pkg}_obf_{variant}")
            if not os.path.isdir(tree):
                continue
            obf_c = set(find_c_files(tree, marker=True))
            all_c = set(find_c_files(tree, marker=False))
            ctrl_c = sorted(all_c - obf_c)
            def measure(rel, flag):
                n = 0
                for o in matching_o(tree, rel):
                    o_obf = os.path.join(tree, o)
                    o_orig = os.path.join(orig_tree, o)
                    if not os.path.isfile(o_orig):
                        continue
                    try:
                        ot = size_text(o_orig)
                        bt = size_text(o_obf)
                    except Exception as e:
                        print(f"WARN {pkg}/{variant}/{o}: {e}")
                        continue
                    rows.append({"pkg": pkg, "variant": variant, "object": o,
                                 "orig_text": ot, "obf_text": bt,
                                 "ratio": round(bt / ot, 6) if ot else "",
                                 "obfuscated": flag})
                    n += 1
                return n

            n_obf = sum(measure(rel, 1) for rel in sorted(obf_c))
            n_ctrl = sum(measure(rel, 0) for rel in ctrl_c)
            print(f"{pkg}/{variant}: obf .o={n_obf}, ctrl .o={n_ctrl}", flush=True)

    with open(os.path.join(OUT, "obj_text_ratio.csv"), "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=["pkg", "variant", "object",
                                          "orig_text", "obf_text", "ratio",
                                          "obfuscated"])
        w.writeheader()
        w.writerows(sorted(rows, key=lambda r: (r["pkg"], r["variant"],
                                                r["object"])))

    # summary per pkg x variant
    def med(v):
        v = sorted(v)
        return v[len(v) // 2] if len(v) % 2 else \
            (v[len(v) // 2 - 1] + v[len(v) // 2]) / 2

    sums = {}
    for r in rows:
        k = (r["pkg"], r["variant"])
        sums.setdefault(k, {"obf": [], "ctrl": []})
        if r["obfuscated"]:
            sums[k]["obf"].append((r["orig_text"], r["obf_text"], r["ratio"]))
        else:
            sums[k]["ctrl"].append(r["ratio"])
    with open(os.path.join(OUT, "obj_text_summary.csv"), "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["pkg", "variant", "n_obf_o", "n_ctrl_o",
                    "obf_sum_ratio", "obf_mean", "obf_median", "ctrl_mean"])
        for (pkg, variant), d in sorted(sums.items()):
            obf = d["obf"]
            if not obf:
                w.writerow([pkg, variant, 0, len(d["ctrl"]), "", "", "", ""])
                continue
            so = sum(x[0] for x in obf)
            sb = sum(x[1] for x in obf)
            rs = [x[2] for x in obf]
            w.writerow([pkg, variant, len(obf), len(d["ctrl"]),
                        round(sb / so, 6), round(sum(rs) / len(rs), 6),
                        round(med(rs), 6),
                        round(sum(d["ctrl"]) / len(d["ctrl"]), 6)
                        if d["ctrl"] else ""])
    print(f"rows: {len(rows)} -> {OUT}")


if __name__ == "__main__":
    main()
