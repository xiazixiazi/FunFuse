#!/usr/bin/env python3
"""Exp1: CFG recovery attack evaluation.

For every pair x fake-edge density p x seed, parse the fused function, run
attacker A1 (seeded min-cut), A2 (spectral k=2), A3a (symbolic prune+split),
A3b (oracle prune+split), and compute CSA / ARI / F1 / SR / cross-edge stats.

Outputs:
  results/exp1_per_pair.csv   - one row per (pair, p, seed)
  results/exp1_summary.json   - aggregated per p with paired statistics
"""
import csv
import json
import os
import sys
from collections import defaultdict
from multiprocessing import Pool

# single-threaded BLAS: 24 workers x 48 OpenBLAS threads would thrash the CPU
os.environ["OPENBLAS_NUM_THREADS"] = "1"
os.environ["OMP_NUM_THREADS"] = "1"
os.environ["MKL_NUM_THREADS"] = "1"

HERE = os.path.dirname(os.path.abspath(__file__))
COMMON = HERE
# Inputs:
#   FUNFUSE_DATA  directory with pairs_v3.json (included: ./data/pairs_v3.json)
#   FUNFUSE_WORK  directory with fused/<pair>_<config>.ll (regenerate from dataset)
WORK = os.environ.get("FUNFUSE_WORK", os.path.join(HERE, "work"))
DATA = os.environ.get("FUNFUSE_DATA", os.path.join(HERE, "data"))
RES = os.environ.get("FUNFUSE_RESULTS", os.path.join(HERE, "results"))
os.makedirs(RES, exist_ok=True)

sys.path.insert(0, COMMON)
from configs import EXP1_CONFIGS, SEEDS
import evalutils
import stats


def work_one(args):
    import signal
    signal.alarm(300)
    try:
        i, pair, cfg = args
        path = os.path.join(WORK, "fused", f"{i:04d}_{cfg['id']}.ll")
        if not os.path.exists(path):
            return None
        try:
            r = evalutils.eval_fused_cfg(path)
        except Exception as e:
            return {"pair": i, "pkg": pair["pkg"], "a": pair["a"], "b": pair["b"],
                    "p": cfg["id"].split("_")[1], "seed": cfg["id"].split("_s")[-1],
                    "error": str(e)}
        if r is None:
            return {"pair": i, "pkg": pair["pkg"], "a": pair["a"], "b": pair["b"],
                    "p": cfg["id"].split("_")[1], "seed": cfg["id"].split("_s")[-1],
                    "error": "no fused function"}
    finally:
        signal.alarm(0)
    row = {
        "pair": i, "pkg": pair["pkg"], "file": pair["file"],
        "a": pair["a"], "b": pair["b"],
        "bucket": pair["bucket"],
        "blocks_a": pair["blocks_a"], "blocks_b": pair["blocks_b"],
        "p": cfg["id"].split("_")[1].replace("p", ""),
        "seed": cfg["id"].split("_s")[-1],
        "nodes": r["nodes"], "nA": r["nA"], "nB": r["nB"],
        "fake_total": r["fake_total"], "fake_cross": r["fake_cross"],
        "d_fake": r["d_fake"],
        "cross_edges": r["cross_edges"], "cer": r["cer"],
    }
    for att in ("A1", "A2", "A3a", "A3b"):
        v = r.get(att)
        if v is None:
            continue
        if att == "A3a":
            row["A3a_pruned"] = v.get("pruned")
            row["A3a_total"] = v.get("total")
        for m in ("CSA", "ARI", "F1"):
            if m in v and v[m] is not None:
                row[f"{att}_{m}"] = v[m]
    if "error" in r:
        row["error"] = r["error"]
    return row


def main():
    pairs = json.load(open(os.path.join(DATA, "pairs_v3.json")))
    tasks = [(i, p, c) for i, p in enumerate(pairs) for c in EXP1_CONFIGS]

    rows = []
    with Pool(int(os.environ.get("FUNFUSE_WORKERS", "8"))) as pool:
        for r in pool.imap_unordered(work_one, tasks, chunksize=16):
            if r is not None:
                rows.append(r)

    n_err = sum(1 for r in rows if "error" in r)
    print(f"{len(rows)} rows, {n_err} with errors", file=sys.stderr)

    with open(os.path.join(RES, "exp1_per_pair.csv"), "w", newline="") as f:
        cols = ["pair", "pkg", "file", "a", "b", "bucket", "blocks_a",
                "blocks_b", "p", "seed", "nodes", "nA", "nB", "fake_total",
                "fake_cross", "d_fake", "cross_edges", "cer",
                "A1_CSA", "A1_ARI", "A1_F1",
                "A2_CSA", "A2_ARI", "A2_F1",
                "A3a_pruned", "A3a_total", "A3a_CSA", "A3a_ARI", "A3a_F1",
                "A3b_CSA", "A3b_ARI", "A3b_F1", "error"]
        w = csv.DictWriter(f, fieldnames=cols, extrasaction="ignore")
        w.writeheader()
        for r in rows:
            w.writerow(r)

    # ---- aggregation: per (p) over pairs, mean of seeds first ----
    by_pair_p = defaultdict(lambda: defaultdict(list))
    for r in rows:
        if "error" in r:
            continue
        by_pair_p[(r["pair"], r["p"])]["seed_rows"].append(r)

    # per-pair-per-p: average over seeds
    pair_p_avg = {}
    for (pid, p), d in by_pair_p.items():
        rs = d["seed_rows"]
        avg = {}
        for k in ("A1_CSA", "A2_CSA", "A3a_CSA", "A3b_CSA",
                  "A1_ARI", "A2_ARI", "A1_F1", "A2_F1",
                  "d_fake", "cross_edges", "cer", "fake_total"):
            vals = [r.get(k) for r in rs if r.get(k) is not None]
            if vals:
                avg[k] = sum(vals) / len(vals)
        pair_p_avg[(pid, p)] = avg

    summary = {}
    ps = ["000", "025", "050", "075", "100"]
    for p in ps:
        items = {k: v for k, v in pair_p_avg.items() if k[1] == p}
        s = {"n_pairs": len(items)}
        for k in ("A1_CSA", "A2_CSA", "A3a_CSA", "A3b_CSA",
                  "A1_ARI", "A2_ARI", "A1_F1", "A2_F1",
                  "d_fake", "cross_edges", "cer", "fake_total"):
            vals = [v[k] for v in items.values() if v.get(k) is not None]
            if vals:
                s[f"mean_{k}"] = sum(vals) / len(vals)
                s[f"median_{k}"] = sorted(vals)[len(vals) // 2]
        # SR@tau
        for tau in (1.0, 0.95, 0.9):
            for att in ("A1", "A2", "A3a", "A3b"):
                vals = [v[f"{att}_CSA"] for v in items.values()
                        if v.get(f"{att}_CSA") is not None]
                if vals:
                    s[f"SR@{tau}_{att}"] = sum(1 for x in vals if x >= tau) / len(vals)
        summary[p] = s

    # paired statistics p=000 vs p=100 (per pair, seed-averaged)
    pair_ids = sorted({k[0] for k in pair_p_avg})
    paired = {}
    for att in ("A1", "A2", "A3a", "A3b"):
        x = [pair_p_avg[(pid, "000")].get(f"{att}_CSA") for pid in pair_ids
             if (pid, "000") in pair_p_avg and (pid, "100") in pair_p_avg
             and pair_p_avg[(pid, "000")].get(f"{att}_CSA") is not None
             and pair_p_avg[(pid, "100")].get(f"{att}_CSA") is not None]
        y = [pair_p_avg[(pid, "100")].get(f"{att}_CSA") for pid in pair_ids
             if (pid, "000") in pair_p_avg and (pid, "100") in pair_p_avg
             and pair_p_avg[(pid, "000")].get(f"{att}_CSA") is not None
             and pair_p_avg[(pid, "100")].get(f"{att}_CSA") is not None]
        if x:
            paired[f"p000_vs_p100_{att}"] = stats.summarize_paired(
                x, y, "CSA_p000", "CSA_p100")

    out = {"summary": summary, "paired": paired,
           "n_pairs": len(pair_ids)}
    with open(os.path.join(RES, "exp1_summary.json"), "w") as f:
        json.dump(out, f, indent=1)
    print(json.dumps({"n_pairs": out["n_pairs"],
                      "p100_A1_median": summary["100"].get("median_A1_CSA"),
                      "p000_A1_median": summary["000"].get("median_A1_CSA")},
                     indent=1))


if __name__ == "__main__":
    main()
