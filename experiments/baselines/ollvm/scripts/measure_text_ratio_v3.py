#!/usr/bin/env python3
"""Measure the object-level (.o) .text expansion ratio — "text ratio v2".

Motivation: the v1 metric measures the .text of the FINAL executable. That
number is diluted by statically linked libraries (e.g. tcpdump links the base
libpcap) and by linker-added sections/alignment. This script instead sums the
.text sections of the object files produced for the package itself, so the
ratio reflects only the code the obfuscator actually transformed.

Definition (per package x variant):
    text_bytes(obj) = sum of sizes of all sections whose name starts ".text"
                      (i.e. .text, .text.unlikely, .text.<mangled>, ...)
                      measured with `size -A` on each relocatable .o
    base_text_bytes = sum over unique baseline objects
    obf_text_bytes  = sum over the SAME object paths in the variant build
    ratio_text_v2   = obf_text_bytes / base_text_bytes

Object matching: baseline and variant build trees are walked independently;
objects are paired by their path relative to the build root. Every package in
this experiment has a 1:1 path match between the base and obfuscated trees.

De-duplication: some build systems compile the same source into two object
paths (curl's libcurl/libcurlu pairs, coreutils' ginstall variants). Identical
baseline objects are counted once (canonical = lexicographically first path).
The all-objects ratio is also written as a diagnostic column.

Usage:
    python3 scripts/measure_text_ratio_v2.py
    python3 scripts/measure_text_ratio_v2.py --work-root ../../work --out-dir data/text_ratio_v2
"""
import argparse
import csv
import hashlib
import os
import statistics
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FOLDER = os.path.abspath(os.path.join(HERE, ".."))
DEFAULT_WORK = os.path.join(FOLDER, "work")
DEFAULT_OUT = os.path.join(FOLDER, "data", "text_ratio_v3")

PKGS = ["zlib", "lua", "libpng", "libxml2", "libpcap", "tcpdump", "curl",
        "sqlite", "openssl", "leveldb", "coreutils", "binutils"]
VARIANTS = ["bcf", "fla", "sub", "ollvm"]
LEVEL = "O2"
TEXT_PREFIX = ".text"
BATCH = 300  # files per `size -A` invocation


def object_paths(root):
    """Map relpath -> absolute path for every .o file under root."""
    out = {}
    for dirpath, _dirnames, filenames in os.walk(root):
        for fn in filenames:
            if fn.endswith(".o"):
                p = os.path.join(dirpath, fn)
                out[os.path.relpath(p, root)] = p
    return out


def md5(path):
    h = hashlib.md5()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def text_sizes(paths):
    """Return {path: sum_of_.text*_section_bytes} for relocatable objects.

    Uses GNU `size -A`, which prints one header line per file
    ("<path>  :") followed by "section size addr" lines.
    """
    sizes = {}
    for i in range(0, len(paths), BATCH):
        chunk = paths[i:i + BATCH]
        proc = subprocess.run(["size", "-A"] + chunk,
                              capture_output=True, text=True)
        if proc.returncode != 0:
            raise RuntimeError(f"size failed: {proc.stderr[:500]}")
        cur = None
        for line in proc.stdout.splitlines():
            parts = line.split()
            if len(parts) == 2 and parts[1] == ":":
                cur = parts[0]
                sizes[cur] = 0
                continue
            if cur and len(parts) >= 2 and parts[0].startswith(TEXT_PREFIX):
                try:
                    sizes[cur] += int(parts[1])
                except ValueError:
                    pass
        # any files with no parsed sections get 0
        for p in chunk:
            sizes.setdefault(p, 0)
        sizes = {k: sizes[k] for k in sizes}
    return sizes


def measure_pair(pkg, variant, work_root, level):
    base_root = os.path.join(work_root, f"{pkg}-{level}-base")
    obf_root = os.path.join(work_root, f"{pkg}-{level}-{variant}")
    if not os.path.isdir(base_root):
        raise SystemExit(f"missing baseline build: {base_root}")
    if not os.path.isdir(obf_root):
        raise SystemExit(f"missing variant build: {obf_root}")

    base_objs = object_paths(base_root)
    obf_objs = object_paths(obf_root)
    matched = sorted(base_objs.keys() & obf_objs.keys())
    if not matched:
        raise SystemExit(f"no matching .o files for {pkg}/{variant}")

    # de-duplicate identical baseline objects (same bytes, different paths)
    by_hash = {}
    for rel in matched:
        by_hash.setdefault(md5(base_objs[rel]), []).append(rel)
    canonical = {rels[0] for rels in by_hash.values()}

    base_sizes = text_sizes([base_objs[r] for r in matched])
    obf_sizes = text_sizes([obf_objs[r] for r in matched])

    rows = []
    for rel in matched:
        b = base_sizes[base_objs[rel]]
        o = obf_sizes[obf_objs[rel]]
        rows.append({
            "pkg": pkg,
            "variant": variant,
            "obj_relpath": rel,
            "base_text": b,
            "obf_text": o,
            "ratio": round(o / b, 6) if b else "",
            "canonical": 1 if rel in canonical else 0,
            "identical_base_obf": 1 if md5(obf_objs[rel]) == md5(base_objs[rel]) else 0,
        })

    def agg(selected):
        b = sum(r["base_text"] for r in selected)
        o = sum(r["obf_text"] for r in selected)
        return b, o

    b_all, o_all = agg(rows)
    b_uniq, o_uniq = agg([r for r in rows if r["canonical"]])
    ratios = [r["ratio"] for r in rows
              if r["canonical"] and isinstance(r["ratio"], float)]
    identical = [r for r in rows if r["identical_base_obf"]]

    return rows, {
        "pkg": pkg,
        "variant": variant,
        "n_objects_matched": len(rows),
        "n_objects_unique": len(canonical),
        "base_text_bytes": b_uniq,
        "obf_text_bytes": o_uniq,
        "ratio_text_v2": round(o_uniq / b_uniq, 6) if b_uniq else "",
        "ratio_text_v2_all_objects": round(o_all / b_all, 6) if b_all else "",
        "ratio_per_obj_mean": round(statistics.mean(ratios), 6) if ratios else "",
        "ratio_per_obj_median": round(statistics.median(ratios), 6) if ratios else "",
        "n_identical_objects": len(identical),
        "identical_base_text_bytes": sum(r["base_text"] for r in identical),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--work-root", default=DEFAULT_WORK)
    ap.add_argument("--out-dir", default=DEFAULT_OUT)
    ap.add_argument("--pkgs", nargs="*", default=PKGS)
    ap.add_argument("--variants", nargs="*", default=VARIANTS)
    ap.add_argument("--level", default=LEVEL)
    args = ap.parse_args()

    os.makedirs(args.out_dir, exist_ok=True)

    summary = []
    per_object_all = []
    for pkg in args.pkgs:
        for variant in args.variants:
            rows, s = measure_pair(pkg, variant, args.work_root, args.level)
            summary.append(s)
            per_object_all.extend(rows)
            out_csv = os.path.join(args.out_dir, f"{pkg}.{args.level}.{variant}.csv")
            with open(out_csv, "w", newline="") as f:
                w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
                w.writeheader()
                w.writerows(rows)
            print(f"[{pkg}/{variant}] objects={s['n_objects_matched']} "
                  f"unique={s['n_objects_unique']} "
                  f"base={s['base_text_bytes']} obf={s['obf_text_bytes']} "
                  f"ratio={s['ratio_text_v2']:.3f}")

    detail_csv = os.path.join(FOLDER, "data", "text_ratio_v3_full.csv")
    with open(detail_csv, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(summary[0].keys()))
        w.writeheader()
        w.writerows(summary)

    # v1-style wide table (one row per package), 3 decimals
    wide = os.path.join(FOLDER, "data", "text_ratio_v3.csv")
    by_pkg = {}
    for s in summary:
        by_pkg.setdefault(s["pkg"], {})[s["variant"]] = s
    with open(wide, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["pkg", "n_objects", "base_text_bytes"] +
                   [v for v in args.variants])
        for pkg in args.pkgs:
            d = by_pkg[pkg]
            ns = {d[v]["n_objects_unique"] for v in args.variants if v in d}
            bases = {d[v]["base_text_bytes"] for v in args.variants if v in d}
            row = [pkg, max(ns) if ns else "", max(bases) if bases else ""]
            for v in args.variants:
                x = d.get(v, {}).get("ratio_text_v2")
                row.append(f"{x:.3f}" if isinstance(x, float) else "")
            w.writerow(row)

    print(f"\nwrote {wide}")
    print(f"wrote {detail_csv}")
    print(f"per-object CSVs in {args.out_dir}")


if __name__ == "__main__":
    main()
