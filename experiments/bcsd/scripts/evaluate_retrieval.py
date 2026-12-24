#!/usr/bin/env python3
"""evaluate_retrieval.py — BCSD retrieval metrics (MRR / Recall@1).

Protocol (Section 5.3, Tables 9-10):
  * For each package and optimization level, the original (base) binary and
    the fused binary are embedded function-by-function by a BCSD model.
  * A fused function is named <a>_vs_<b>_fusion; the two original functions a
    and b are the queries whose ground-truth target is that fused function.
  * The queries of all packages at a given optimization level are shuffled
    (fixed seed) and split into target pools of size k (32 or 1000; a
    trailing partial pool is skipped, as in the reference implementation).
  * For every query, all k pool targets are ranked by cosine similarity; MRR
    and Recall@1 are averaged over queries and pools.

Outputs:
  <outdir>/results_bcsd_measured.csv  (model,opt_level,pool_size,mrr,recall_at_1,
                                       n_queries,n_pools)
  <outdir>/report_bcsd_measured.md

Usage:
  python3 evaluate_retrieval.py --model all --levels O0 O1 O2 O3
"""

import argparse
import csv
import json
import os
import random
import re
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
sys.path.insert(0, HERE)

from models_adapter import MODELS  # noqa: E402

PKGS = ["sqlite", "lua", "coreutils", "binutils", "curl",
        "libxml2", "libpng", "tcpdump", "openssl", "leveldb"]
FUSED_RE = re.compile(r"^(?P<a>.+)_vs_(?P<b>.+)_fusion$")


def norm_name(n):
    for pre in ("sym.", "fcn."):
        if n.startswith(pre):
            return n[len(pre):]
    return n


def load_emb(path):
    if not os.path.exists(path):
        return None
    with open(path) as f:
        raw = json.load(f)
    return {norm_name(k): np.asarray(v, dtype=np.float32) for k, v in raw.items()}


def collect_queries(emb_dir, model, level, packages):
    """Return sorted list of (pkg, orig_name, query_vec, target_vec)."""
    q = []
    for pkg in packages:
        base = load_emb(os.path.join(emb_dir, model, level, f"{pkg}.base.json"))
        fused = load_emb(os.path.join(emb_dir, model, level, f"{pkg}.fused.json"))
        if not base or not fused:
            continue
        fmap = {}
        for fname in fused:
            m = FUSED_RE.match(fname)
            if m:
                fmap[m.group("a")] = fname
                fmap[m.group("b")] = fname
        for a, target in fmap.items():
            if a in base and target in fused:
                q.append((pkg, a, base[a], fused[target]))
    q.sort(key=lambda x: (x[0], x[1]))
    return q


def _normalize_rows(X):
    n = np.linalg.norm(X, axis=1, keepdims=True)
    return X / np.maximum(n, 1e-12)


def evaluate_pool(qlist, pool_size, seed):
    """Return (mrr, recall_at_1, n_queries, n_pools)."""
    if not qlist:
        return None
    n = len(qlist)
    rng = random.Random(seed)
    order = list(range(n))
    rng.shuffle(order)
    if n >= pool_size:
        starts = range(0, n - pool_size + 1, pool_size)
        chunks = [order[s:s + pool_size] for s in starts]
    else:
        chunks = [order]
    mrr_vals, r1_vals = [], []
    for ch in chunks:
        Q = _normalize_rows(np.stack([qlist[i][2] for i in ch]))
        T = _normalize_rows(np.stack([qlist[i][3] for i in ch]))
        sim = Q @ T.T
        sorted_idx = np.argsort(-sim, axis=1, kind="stable")
        k = len(ch)
        ranks = np.empty(k, dtype=np.int64)
        for i in range(k):
            ranks[i] = int(np.where(sorted_idx[i] == i)[0][0]) + 1
        mrr_vals.append(float(np.mean(1.0 / ranks)))
        r1_vals.append(float(np.mean(ranks <= 1)))
    if not mrr_vals:
        return None
    return (float(np.mean(mrr_vals)), float(np.mean(r1_vals)), n, len(chunks))


def load_paper(pool_size, data_dir):
    path = os.path.join(data_dir, f"results_pool{pool_size}.csv")
    out = {}
    if os.path.exists(path):
        with open(path) as f:
            for r in csv.DictReader(f):
                out[(r["model"].lower(), r["opt_level"])] = (
                    float(r["mrr"]), float(r["recall_at_1"]))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--model", default="all")
    ap.add_argument("--levels", nargs="*", default=["O0", "O1", "O2", "O3"])
    ap.add_argument("--pool-sizes", nargs="*", type=int, default=[32, 1000])
    ap.add_argument("--packages", nargs="*", default=PKGS)
    ap.add_argument("--emb-dir", default=os.path.join(REPO, "results", "bcsd", "embeddings"))
    ap.add_argument("--outdir", default=os.path.join(REPO, "results", "bcsd"))
    ap.add_argument("--data-dir", default=os.path.join(HERE, "..", "data"))
    ap.add_argument("--seed", type=int, default=12345)
    args = ap.parse_args()

    models = MODELS if args.model == "all" else [m.lower() for m in args.model.split(",")]
    os.makedirs(args.outdir, exist_ok=True)

    rows = []
    for model in models:
        for level in args.levels:
            qlist = collect_queries(args.emb_dir, model, level, args.packages)
            if not qlist:
                print(f"[skip] {model} {level}: no embeddings under "
                      f"{os.path.join(args.emb_dir, model, level)}")
                continue
            for k in args.pool_sizes:
                res = evaluate_pool(qlist, k, args.seed)
                if res is None:
                    continue
                mrr, r1, nq, npl = res
                rows.append({"model": model, "opt_level": level, "pool_size": k,
                             "mrr": round(mrr, 4), "recall_at_1": round(r1, 4),
                             "n_queries": nq, "n_pools": npl})
                print(f"[eval] {model:8s} {level} pool={k:4d}: MRR {mrr:.3f} "
                      f"Recall@1 {r1:.3f} (queries={nq}, pools={npl})")

    out_csv = os.path.join(args.outdir, "results_bcsd_measured.csv")
    with open(out_csv, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=["model", "opt_level", "pool_size",
                                          "mrr", "recall_at_1", "n_queries", "n_pools"])
        w.writeheader()
        w.writerows(rows)

    md = ["# BCSD retrieval results (measured)", "",
          "| model | level | pool | MRR | Recall@1 | queries | pools |",
          "|---|---|---:|---:|---:|---:|---:|"]
    for r in rows:
        md.append(f"| {r['model']} | {r['opt_level']} | {r['pool_size']} | "
                  f"{r['mrr']:.3f} | {r['recall_at_1']:.3f} | {r['n_queries']} | {r['n_pools']} |")
    md.append("")
    if rows:
        md.append("Reference values from the paper: `data/results_pool32.csv`, "
                  "`data/results_pool1000.csv`.")
    with open(os.path.join(args.outdir, "report_bcsd_measured.md"), "w") as f:
        f.write("\n".join(md) + "\n")
    print(f"[done] {len(rows)} rows -> {out_csv}")


if __name__ == "__main__":
    main()
