#!/usr/bin/env python3
"""Exp2: data-sharing (param/local) effect on reverse-engineering difficulty.

Variants: U (unshared), P (param share), L (local share), PL (both),
PLCF (both + fake CF edges). Fake edges are off for U/P/L/PL to isolate the
data-sharing mechanism.

Metrics: BR-F1 (CFG-only attacker, CFG+data attacker), DCR, VOE,
sharing rate vs BR-F1 Spearman correlation.

Outputs:
  results/exp2_per_pair.csv
  results/exp2_summary.json
"""
import csv
import json
import os
import sys
from collections import defaultdict
from multiprocessing import Pool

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
from configs import EXP2_CONFIGS, SEEDS
import evalutils
import stats

VARIANTS = ["U", "P", "L", "PL", "PLCF"]


def work_one(args):
    i, pair, cfg = args
    path = os.path.join(WORK, "fused", f"{i:04d}_{cfg['id']}.ll")
    if not os.path.exists(path):
        return None
    try:
        r = evalutils.eval_fused_data(path)
    except Exception as e:
        return {"pair": i, "pkg": pair["pkg"], "a": pair["a"], "b": pair["b"],
                "variant": cfg["id"].split("_")[1],
                "seed": cfg["id"].split("_s")[-1], "error": str(e)}
    if r is None:
        return {"pair": i, "pkg": pair["pkg"], "a": pair["a"], "b": pair["b"],
                "variant": cfg["id"].split("_")[1],
                "seed": cfg["id"].split("_s")[-1], "error": "no fused function"}
    variant = cfg["id"].split("_")[1]
    seed = cfg["id"].split("_s")[-1]
    row = {
        "pair": i, "pkg": pair["pkg"], "file": pair["file"],
        "a": pair["a"], "b": pair["b"], "bucket": pair["bucket"],
        "blocks_a": pair["blocks_a"], "blocks_b": pair["blocks_b"],
        "variant": variant, "seed": seed,
        "nA": r["nA"], "nB": r["nB"],
        "n_data_edges": r["n_data_edges"],
        "n_cross_data_edges": r["n_cross_data_edges"],
        "DCR": r["DCR"], "VOE": r["VOE"],
        "n_objects": r["n_objects"],
        "n_shared_objects": r["n_shared_objects"],
        "BRF1_cfg": r["BRF1_cfg"], "CSA_cfg": r["CSA_cfg"],
        "BRF1_cfgdata": r["BRF1_cfgdata"], "CSA_cfgdata": r["CSA_cfgdata"],
    }
    if "error" in r:
        row["error"] = r["error"]
    return row


def main():
    pairs = json.load(open(os.path.join(DATA, "pairs_v3.json")))
    tasks = [(i, p, c) for i, p in enumerate(pairs) for c in EXP2_CONFIGS]

    rows = []
    with Pool(int(os.environ.get("FUNFUSE_WORKERS", "8"))) as pool:
        for r in pool.imap_unordered(work_one, tasks, chunksize=16):
            if r is not None:
                rows.append(r)
    n_err = sum(1 for r in rows if "error" in r)
    print(f"{len(rows)} rows, {n_err} with errors", file=sys.stderr)

    with open(os.path.join(RES, "exp2_per_pair.csv"), "w", newline="") as f:
        cols = ["pair", "pkg", "file", "a", "b", "bucket", "blocks_a",
                "blocks_b", "variant", "seed", "nA", "nB", "n_data_edges",
                "n_cross_data_edges", "DCR", "VOE", "n_objects",
                "n_shared_objects", "BRF1_cfg", "CSA_cfg", "BRF1_cfgdata",
                "CSA_cfgdata", "error"]
        w = csv.DictWriter(f, fieldnames=cols, extrasaction="ignore")
        w.writeheader()
        for r in rows:
            w.writerow(r)

    # per (pair, variant): mean over seeds
    by_pair_var = defaultdict(list)
    for r in rows:
        if "error" in r:
            continue
        by_pair_var[(r["pair"], r["variant"])].append(r)

    pair_var_avg = {}
    for (pid, v), rs in by_pair_var.items():
        avg = {}
        for k in ("DCR", "VOE", "BRF1_cfg", "CSA_cfg", "BRF1_cfgdata",
                  "CSA_cfgdata", "n_data_edges", "n_cross_data_edges",
                  "n_shared_objects"):
            vals = [r.get(k) for r in rs if r.get(k) is not None]
            if vals:
                avg[k] = sum(vals) / len(vals)
        pair_var_avg[(pid, v)] = avg

    summary = {}
    for v in VARIANTS:
        items = {k: x for k, x in pair_var_avg.items() if k[1] == v}
        s = {"n_pairs": len(items)}
        for k in ("DCR", "VOE", "BRF1_cfg", "CSA_cfg", "BRF1_cfgdata",
                  "CSA_cfgdata"):
            vals = [x[k] for x in items.values() if x.get(k) is not None]
            if vals:
                s[f"mean_{k}"] = sum(vals) / len(vals)
                s[f"median_{k}"] = sorted(vals)[len(vals) // 2]
        summary[v] = s

    # paired stats U vs PL (per pair, seed-averaged)
    pair_ids = sorted({k[0] for k in pair_var_avg})
    paired = {}
    for metric in ("BRF1_cfg", "BRF1_cfgdata", "DCR", "VOE"):
        x, y = [], []
        for pid in pair_ids:
            a = pair_var_avg.get((pid, "U"), {}).get(metric)
            b = pair_var_avg.get((pid, "PL"), {}).get(metric)
            if a is not None and b is not None:
                x.append(a)
                y.append(b)
        if x:
            paired[f"U_vs_PL_{metric}"] = stats.summarize_paired(
                x, y, f"U_{metric}", f"PL_{metric}")

    # spearman: sharing rate vs BR-F1.  Sharing rate proxy: per pair, the
    # realized DCR under PL (degree of cross data coupling); also VOE.
    # For the dose-response we use per-pair DCR (PL) as x.
    dcr_vals, brf1_vals = [], []
    for pid in pair_ids:
        a = pair_var_avg.get((pid, "PL"), {}).get("DCR")
        b = pair_var_avg.get((pid, "PL"), {}).get("BRF1_cfgdata")
        if a is not None and b is not None:
            dcr_vals.append(a)
            brf1_vals.append(b)
    if len(dcr_vals) > 2:
        rho, p = stats.spearman(dcr_vals, brf1_vals)
        paired["spearman_DCR_vs_BRF1"] = {"rho": float(rho), "p": float(p),
                                          "n": len(dcr_vals)}

    out = {"summary": summary, "paired": paired, "n_pairs": len(pair_ids)}
    with open(os.path.join(RES, "exp2_summary.json"), "w") as f:
        json.dump(out, f, indent=1)

    print(json.dumps({v: {k: round(x, 3) for k, x in summary[v].items()
                          if k.startswith("median_")}
                      for v in VARIANTS}, indent=1))


if __name__ == "__main__":
    main()
