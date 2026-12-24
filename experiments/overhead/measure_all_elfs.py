#!/usr/bin/env python3
""".text ratio for ALL ELF executables/shared objects of a package.

Standalone experiment (unrelated to runtime and bindiff tests).
For one package:
  * enumerate every ELF executable / shared object in the base and fused build
    trees (ET_EXEC + ET_DYN; ET_REL .o files and ET_CORE excluded),
  * match files by path relative to each build-tree root,
  * measure the .text section size of each matched pair,
  * emit per-ELF ratios and the package-level mean ratio.

Meaningless artifacts (host tools such as sqlite jimsh/lemon, configure probes
such as curl curlinfo, CMake compiler-ABI probes, build-test stubs) are ELFs
the pass never transformed: their .text is identical in base and fused
(ratio == 1.0).  They are marked `transformed=0` in elfs.csv and excluded
from the package mean by default (--include-untransformed keeps them).

Usage:
  measure_all_elfs.py --pkg P --base-tree DIR --obf-tree DIR --outdir DIR
"""
import argparse
import csv
import os
import shutil
import statistics
import subprocess
import sys
import tempfile

ET_EXEC, ET_DYN, ET_REL, ET_CORE = 2, 3, 1, 4


def stripped_size(path):
    """Copy the ELF, strip it, return the stripped file size.

    Same toolchain as measure_segments.py: $STRIP_BIN, else llvm-strip from
    the shared LLVM 14 install, else the system strip(1).  Returns 0 on
    failure."""
    tmp = tempfile.mktemp(suffix=os.path.basename(path))
    try:
        shutil.copy2(path, tmp)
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


def elf_header(path):
    """Return (e_type, is_elf) parsed from the ELF header, without readelf."""
    try:
        with open(path, "rb") as f:
            hdr = f.read(20)
    except OSError:
        return None, False
    if len(hdr) < 20 or hdr[:4] != b"\x7fELF":
        return None, False
    data_enc = hdr[5]
    endian = "little" if data_enc == 1 else "big" if data_enc == 2 else "little"
    e_type = int.from_bytes(hdr[16:18], endian)
    return e_type, True


def text_size(path):
    """Sum of .text / .text.* section sizes (same metric as measure_segments.py)."""
    out = subprocess.run(["readelf", "-SW", path], capture_output=True, text=True)
    text = 0
    for line in out.stdout.splitlines():
        if not line.strip().startswith("["):
            continue
        try:
            name = line.split("]")[1].split()[0]
        except IndexError:
            continue
        if not name.startswith(".text"):
            continue
        fields = line.split()
        try:
            text += int(fields[5], 16)
        except (ValueError, IndexError):
            pass
    return text


def find_elfs(root):
    """Map relpath -> abspath for all ELF EXEC/DYN files under root."""
    found = {}
    seen_real = set()
    for dirpath, dirnames, filenames in os.walk(root):
        for fn in filenames:
            p = os.path.join(dirpath, fn)
            if os.path.islink(p):
                continue
            et, is_elf = elf_header(p)
            if not is_elf or et not in (ET_EXEC, ET_DYN):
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
    ap.add_argument("--include-untransformed", action="store_true",
                    help="also count ELFs whose .text is unchanged (off by default)")
    args = ap.parse_args()

    base = find_elfs(args.base_tree)
    obf = find_elfs(args.obf_tree)
    common = sorted(set(base) & set(obf))
    only_base = sorted(set(base) - set(obf))
    only_obf = sorted(set(obf) - set(base))

    rows = []
    for rel in common:
        bp, op = base[rel], obf[rel]
        bt = text_size(bp)
        ot = text_size(op)
        bf = os.path.getsize(bp)
        of = os.path.getsize(op)
        bst = stripped_size(bp)
        ost = stripped_size(op)
        rows.append({
            "rel_path": rel,
            "base_text": bt,
            "obf_text": ot,
            "ratio_text": (ot / bt) if bt else None,
            "base_file": bf,
            "obf_file": of,
            "ratio_file": (of / bf) if bf else None,
            "base_file_stripped": bst,
            "obf_file_stripped": ost,
            "ratio_file_stripped": (ost / bst) if (bst and ost) else None,
            "transformed": 1 if (bt and ot != bt) else 0,
        })

    kept = rows if args.include_untransformed else [r for r in rows if r["transformed"]]
    dropped = [r for r in rows if not r["transformed"]]

    ratios = [r["ratio_text"] for r in kept if r["ratio_text"] is not None]
    fratio = [r["ratio_file"] for r in kept if r["ratio_file"] is not None]
    fsratio = [r["ratio_file_stripped"] for r in kept if r["ratio_file_stripped"] is not None]
    all_ratios = [r["ratio_text"] for r in rows if r["ratio_text"] is not None]
    sum_bt = sum(r["base_text"] for r in kept)
    sum_ot = sum(r["obf_text"] for r in kept)
    sum_bf = sum(r["base_file"] for r in kept)
    sum_of = sum(r["obf_file"] for r in kept)
    sum_bst = sum(r["base_file_stripped"] for r in kept if r["base_file_stripped"])
    sum_ost = sum(r["obf_file_stripped"] for r in kept if r["obf_file_stripped"])

    summary = {
        "pkg": args.pkg,
        "n_elf_base": len(base),
        "n_elf_v3": len(obf),
        "n_pairs": len(rows),
        "n_measured": len(kept),
        "n_untransformed_excluded": 0 if args.include_untransformed else len(dropped),
        "n_only_base": len(only_base),
        "n_only_v3": len(only_obf),
        "mean_ratio_text": statistics.mean(ratios) if ratios else None,
        "median_ratio_text": statistics.median(ratios) if ratios else None,
        "min_ratio_text": min(ratios) if ratios else None,
        "max_ratio_text": max(ratios) if ratios else None,
        "weighted_ratio_text": (sum_ot / sum_bt) if sum_bt else None,
        "mean_ratio_file": statistics.mean(fratio) if fratio else None,
        "weighted_ratio_file": (sum_of / sum_bf) if sum_bf else None,
        "mean_ratio_file_stripped": statistics.mean(fsratio) if fsratio else None,
        "weighted_ratio_file_stripped": (sum_ost / sum_bst) if (sum_bst and sum_ost) else None,
        "mean_ratio_text_all_pairs_ref": statistics.mean(all_ratios) if all_ratios else None,
    }

    pkgdir = os.path.join(args.outdir, args.pkg)
    os.makedirs(pkgdir, exist_ok=True)
    with open(os.path.join(pkgdir, "elfs.csv"), "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["rel_path", "base_text", "obf_text", "ratio_text",
                    "base_file", "obf_file", "ratio_file",
                    "base_file_stripped", "obf_file_stripped", "ratio_file_stripped",
                    "transformed"])
        for r in rows:
            w.writerow([
                r["rel_path"], r["base_text"], r["obf_text"],
                f"{r['ratio_text']:.6f}" if r["ratio_text"] is not None else "",
                r["base_file"], r["obf_file"],
                f"{r['ratio_file']:.6f}" if r["ratio_file"] is not None else "",
                r["base_file_stripped"], r["obf_file_stripped"],
                f"{r['ratio_file_stripped']:.6f}" if r["ratio_file_stripped"] is not None else "",
                r["transformed"],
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
    print(f"[{args.pkg}] ELFs base={len(base)} v3={len(obf)} pairs={len(rows)} "
          f"measured={len(kept)} excluded(untransformed)={len(dropped)} "
          f"unmatched(base-only={len(only_base)}, v3-only={len(only_obf)}) "
          f"mean_text={fmt(summary['mean_ratio_text'])} "
          f"median={fmt(summary['median_ratio_text'])} "
          f"weighted={fmt(summary['weighted_ratio_text'])} "
          f"mean_file_stripped={fmt(summary['mean_ratio_file_stripped'])} "
          f"all-pairs-ref={fmt(summary['mean_ratio_text_all_pairs_ref'])}")


if __name__ == "__main__":
    sys.exit(main())
