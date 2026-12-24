#!/usr/bin/env python3
"""build_dataset.py — build ProTST training data (portable version).

Discovers build trees under --work (default: <repo>/work, i.e. the trees
produced by experiments/coverage/build_pkg.sh or make_bcsd_builds.sh):

  <work>/<pkg>-<level>-base/   for func-similarity training (default packages
                               zlib, libpcap; levels O0, O2, O3)
  <work>/*-O{0,2,3}-base/      unlabeled .text chunks for MLM pre-training

Outputs into --out-dir (default: <model>/data):
  funcsim_items.pkl   zlib + libpcap function bytes across O0/O2/O3
  mlm_chunks.npy      uint8 [N, 510] .text chunks for MLM pre-training

Function bytes are read from the ELF symbol table (STT_FUNC) of object files
(pyelftools); only the first 510 bytes per function are kept.
"""

import argparse
import collections
import glob
import os
import pickle

import numpy as np
from elftools.elf.elffile import ELFFile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)          # model root (contains protst_model.py)
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", "..", ".."))
MAX_BYTES = 510


def extract_functions(path):
    out = {}
    try:
        with open(path, "rb") as f:
            elf = ELFFile(f)
            symtab = elf.get_section_by_name(".symtab")
            if symtab is None:
                return out
            etype = elf.header.e_type
            for sym in symtab.iter_symbols():
                if sym["st_info"]["type"] != "STT_FUNC":
                    continue
                size = sym["st_size"]
                shndx = sym["st_shndx"]
                if size <= 0 or not isinstance(shndx, int):
                    continue
                sec = elf.get_section(shndx)
                data = sec.data()
                val = sym["st_value"]
                off = val if etype == "ET_REL" else (val - sec["sh_addr"] if sec["sh_addr"] else val)
                if off < 0 or off + size > len(data):
                    continue
                out.setdefault(sym.name, data[off:off + min(size, MAX_BYTES)])
    except Exception:  # noqa: BLE001
        pass
    return out


def list_objects(tree):
    out = []
    for dp, _dn, fns in os.walk(tree):
        for fn in fns:
            if fn.endswith(".o") and not os.path.islink(os.path.join(dp, fn)):
                out.append(os.path.join(dp, fn))
    return sorted(out)


def build_funcsim(work, packages, levels, out_dir):
    items = collections.defaultdict(dict)
    for pkg in packages:
        for lvl in levels:
            tree = os.path.join(work, f"{pkg}-{lvl}-base")
            if not os.path.isdir(tree):
                print(f"[skip] missing build tree: {tree}")
                continue
            for obj in list_objects(tree):
                fname = os.path.basename(obj)
                for name, b in extract_functions(obj).items():
                    if len(b) >= 16:
                        items[(pkg, fname, name)][lvl] = b
    out = []
    for (pkg, fname, name), variants in sorted(items.items()):
        if len(variants) >= 2:
            out.append({"project": pkg, "file": fname, "name": name,
                        "variants": variants})
    path = os.path.join(out_dir, "funcsim_items.pkl")
    with open(path, "wb") as f:
        pickle.dump(out, f)
    print(f"[funcsim] {len(out)} functions with >=2 variants -> {path}")


def build_mlm_chunks(work, packages, levels, out_dir, chunks_per_tree=2000):
    rng = np.random.default_rng(12345)
    chunks = []
    trees = []
    for p in packages:
        for l in levels:
            cand = os.path.join(work, f"{p}-{l}-base")
            if os.path.isdir(cand):
                trees.append(cand)
    if not trees:
        trees = [d for pat in ("*-O0-base", "*-O2-base", "*-O3-base")
                 for d in sorted(glob.glob(os.path.join(work, pat)))]
    for tree in trees:
        got = 0
        for dp, _dn, fns in os.walk(tree):
            for fn in fns:
                fp = os.path.join(dp, fn)
                try:
                    if os.path.getsize(fp) < 4096:
                        continue
                    with open(fp, "rb") as f:
                        if f.read(4) != b"\x7fELF":
                            continue
                    with open(fp, "rb") as f:
                        elf = ELFFile(f)
                        if elf.header.e_type not in ("ET_EXEC", "ET_DYN"):
                            continue
                        sec = elf.get_section_by_name(".text")
                        if sec is None:
                            continue
                        data = sec.data()
                except Exception:  # noqa: BLE001
                    continue
                n = len(data) // MAX_BYTES
                if n <= 0:
                    continue
                take = min(n, max(10, chunks_per_tree // 30))
                starts = rng.choice(n, size=take, replace=False) if n > take else np.arange(n)
                for s in starts:
                    chunks.append(np.frombuffer(data[s * MAX_BYTES:(s + 1) * MAX_BYTES], dtype=np.uint8))
                    got += 1
                    if got >= chunks_per_tree:
                        break
                if got >= chunks_per_tree:
                    break
            if got >= chunks_per_tree:
                break
        print(f"[mlm] {os.path.basename(os.path.dirname(tree))}/{os.path.basename(tree)}: {got}")
    arr = np.stack(chunks) if chunks else np.zeros((0, MAX_BYTES), dtype=np.uint8)
    path = os.path.join(out_dir, "mlm_chunks.npy")
    np.save(path, arr)
    print(f"[mlm] {arr.shape} chunks -> {path}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--work", default=os.environ.get("FUNFUSE_WORK", os.path.join(REPO, "work")))
    ap.add_argument("--funcsim-packages", nargs="*", default=["zlib", "libpcap"])
    ap.add_argument("--levels", nargs="*", default=["O0", "O2", "O3"])
    ap.add_argument("--mlm-packages", nargs="*", default=[
        "sqlite", "lua", "coreutils", "binutils", "curl",
        "libxml2", "libpng", "tcpdump", "openssl", "leveldb"])
    ap.add_argument("--out-dir", default=os.path.join(ROOT, "data"))
    args = ap.parse_args()
    os.makedirs(args.out_dir, exist_ok=True)
    build_funcsim(args.work, args.funcsim_packages, args.levels, args.out_dir)
    build_mlm_chunks(args.work, args.mlm_packages, args.levels, args.out_dir)


if __name__ == "__main__":
    main()
