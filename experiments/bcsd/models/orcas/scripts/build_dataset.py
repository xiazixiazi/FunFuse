#!/usr/bin/env python3
"""build_dataset.py — build the ORCAS DESG dataset for zlib + libpcap.

Extracts every function's DESG (radare2 disassembly-based, see
orcas_model.build_desg) from the .o files of the zlib and libpcap builds at
O0/O2/O3 and groups the variants of each function:
  data/orcas_items.pkl : [{project, file, name, variants: {opt: desg}}, ...]
"""

import collections
import os
import pickle
import signal
import sys
import time
from concurrent.futures import ProcessPoolExecutor, as_completed

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)
DATA = os.path.join(ROOT, "data")

# Training trees are discovered from $FUNFUSE_WORK (default <repo>/work):
#   <work>/<pkg>-<level>-base/  for the packages/levels below.
# Override with ORCAS_FUNCSIM_PACKAGES / ORCAS_LEVELS.
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", "..", ".."))
WORK = os.environ.get("FUNFUSE_WORK", os.path.join(REPO, "work"))
FUNCSIM_PACKAGES = os.environ.get("ORCAS_FUNCSIM_PACKAGES", "zlib libpcap").split()
FUNCSIM_LEVELS = os.environ.get("ORCAS_LEVELS", "O0 O2 O3").split()

def discover_trees():
    trees = {}
    for p in FUNCSIM_PACKAGES:
        trees[p] = {}
        for lvl in FUNCSIM_LEVELS:
            d = os.path.join(WORK, f"{p}-{lvl}-base")
            if os.path.isdir(d):
                trees[p][lvl] = d
            else:
                print(f"[skip] missing build tree: {d}")
    return trees


FUNCSIM_TREES = {}

ANALYZE_TIMEOUT = 120
MAX_NODES = 12000  # skip extremely large functions


def analyze_one(task):
    import signal
    proj, opt, path = task
    fname = os.path.basename(path)
    from orcas_model import extract_desg_functions

    def _alarm(signum, frame):
        raise TimeoutError("timeout")

    old = signal.signal(signal.SIGALRM, _alarm)
    signal.alarm(ANALYZE_TIMEOUT)
    try:
        funcs = extract_desg_functions(path)
    except Exception as e:  # noqa: BLE001
        return proj, opt, fname, [], str(e)
    finally:
        signal.alarm(0)
        signal.signal(signal.SIGALRM, old)
    rows = []
    for name, g in funcs.items():
        if len(g["ntype"]) == 0 or len(g["ntype"]) > MAX_NODES:
            continue
        rows.append((name, g))
    return proj, opt, fname, rows, None


def main():
    global FUNCSIM_TREES
    FUNCSIM_TREES = discover_trees()
    tasks = []
    for proj, opts in FUNCSIM_TREES.items():
        for opt, tree in opts.items():
            for dp, _dn, fns in os.walk(tree):
                for fn in fns:
                    if fn.endswith(".o") and not os.path.islink(os.path.join(dp, fn)):
                        tasks.append((proj, opt, os.path.join(dp, fn)))

    items = collections.defaultdict(dict)
    t0 = time.time()
    nfiles = 0
    with ProcessPoolExecutor(max_workers=12) as ex:
        futs = {ex.submit(analyze_one, t): t for t in tasks}
        for fut in as_completed(futs):
            proj, opt, fname, rows, err = fut.result()
            nfiles += 1
            if err:
                print(f"[fail] {proj}/{opt}/{fname}: {err}", flush=True)
                continue
            for name, g in rows:
                items[(proj, fname, name)][opt] = g
            if nfiles % 20 == 0:
                print(f"[{nfiles}/{len(tasks)}] {time.time()-t0:.0f}s "
                      f"keys={len(items)}", flush=True)

    out = []
    for (proj, fname, name), variants in sorted(items.items()):
        if len(variants) >= 2:
            out.append({"project": proj, "file": fname, "name": name,
                        "variants": variants})
    path = os.path.join(DATA, "orcas_items.pkl")
    with open(path, "wb") as f:
        pickle.dump(out, f)
    nvar = sum(len(x["variants"]) for x in out)
    nodes = sum(len(g["ntype"]) for x in out for g in x["variants"].values())
    edges = sum(len(g["esrc"]) for x in out for g in x["variants"].values())
    print(f"[done] {len(out)} functions (>=2 variants), {nvar} variant graphs, "
          f"{nodes} nodes, {edges} edges -> {path}")


if __name__ == "__main__":
    os.makedirs(DATA, exist_ok=True)
    main()
