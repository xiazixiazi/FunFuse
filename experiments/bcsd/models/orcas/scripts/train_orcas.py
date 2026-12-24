#!/usr/bin/env python3
"""train_orcas.py — train the ORCAS GGNN on DESG function pairs.

Loss (paper Eq. 5): margin-based pairwise loss with distance-weighted
negative sampling:
    positive(p,q) = max(1 - cos(p,q) - m, 0)
    negative(p)   = max(cos(p, sampled(p)) - m, 0)
Training pairs: same function across O0/O2/O3 builds of zlib + libpcap
(external to the 10-package BCSD evaluation set).

Usage:
  python3 scripts/train_orcas.py --epochs 15 --batch-size 32
"""

import argparse
import json
import os
import pickle
import random
import sys
import time

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)

from orcas_model import OrcasEmbedder, batch_graphs  # noqa: E402

DATA = os.path.join(ROOT, "data")
MODEL_DIR = os.path.join(ROOT, "model")


def set_seed(seed):
    random.seed(seed)
    np.random.seed(seed)
    torch.manual_seed(seed)
    torch.cuda.manual_seed_all(seed)


def split_items(items, seed=42):
    rng = random.Random(seed)
    keys = sorted({(it["project"], it["file"], it["name"]) for it in items})
    rng.shuffle(keys)
    n = len(keys)
    n_train = int(n * 0.8)
    n_val = int(n * 0.1)
    tr = set(keys[:n_train])
    va = set(keys[n_train:n_train + n_val])
    out = {"train": [], "val": [], "test": []}
    for it in items:
        k = (it["project"], it["file"], it["name"])
        out["train" if k in tr else ("val" if k in va else "test")].append(it)
    return out


def make_pairs(items):
    pairs = []
    for it in items:
        vs = list(it["variants"].values())
        for i in range(len(vs)):
            for j in range(i + 1, len(vs)):
                pairs.append((vs[i], vs[j]))
    return pairs


@torch.no_grad()
def embed_graphs(model, graphs, device, chunk=32):
    out = []
    model.eval()
    for s in range(0, len(graphs), chunk):
        gs = graphs[s:s + chunk]
        x = batch_graphs(gs, device)
        z = model(*x)
        out.append(z.float().cpu())
    return torch.cat(out) if out else torch.zeros((0, 1))


def eval_items(model, items, device):
    flat = []
    idx_map = {}
    for i, it in enumerate(items):
        for opt, g in it["variants"].items():
            idx_map[(i, opt)] = len(flat)
            flat.append(g)
    if not flat:
        return {"cos": 0.0, "mrr32": 0.0, "r1_32": 0.0}
    Z = embed_graphs(model, flat, device)
    opt_pairs = [("O0", "O2"), ("O0", "O3"), ("O2", "O3")]
    mrr_all, r1_all, cos_all = [], [], []
    for o1, o2 in opt_pairs:
        idx = [i for i in range(len(items))
               if o1 in items[i]["variants"] and o2 in items[i]["variants"]]
        if len(idx) < 4:
            continue
        E1 = torch.stack([Z[idx_map[(i, o1)]] for i in idx])
        E2 = torch.stack([Z[idx_map[(i, o2)]] for i in idx])
        cos_all.append((E1 * E2).sum(dim=1).mean().item())
        for s in range(0, len(idx), 32):
            c1, c2 = E1[s:s + 32], E2[s:s + 32]
            if len(c1) < 2:
                continue
            sim = c1 @ c2.T
            ranks = (sim > sim.diag().unsqueeze(1)).sum(dim=1) + 1
            mrr_all.append((1.0 / ranks.float()).mean().item())
            r1_all.append((ranks == 1).float().mean().item())
    return {"cos": float(np.mean(cos_all)) if cos_all else 0.0,
            "mrr32": float(np.mean(mrr_all)) if mrr_all else 0.0,
            "r1_32": float(np.mean(r1_all)) if r1_all else 0.0}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--epochs", type=int, default=15)
    ap.add_argument("--batch-size", type=int, default=32)
    ap.add_argument("--lr", type=float, default=1e-3)
    ap.add_argument("--margin", type=float, default=0.5)
    ap.add_argument("--dim", type=int, default=128)
    ap.add_argument("--layers", type=int, default=4)
    ap.add_argument("--heads", type=int, default=4)
    ap.add_argument("--seed", type=int, default=42)
    args = ap.parse_args()

    set_seed(args.seed)
    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    print(f"[device] {device}", flush=True)

    with open(os.path.join(DATA, "orcas_items.pkl"), "rb") as f:
        items = pickle.load(f)
    splits = split_items(items, args.seed)
    tr_pairs = make_pairs(splits["train"])
    print(f"[data] items {len(items)} train_pairs {len(tr_pairs)} "
          f"val_items {len(splits['val'])} test_items {len(splits['test'])}",
          flush=True)

    model = OrcasEmbedder(d=args.dim, layers=args.layers, heads=args.heads).to(device)
    opt = torch.optim.Adam(model.parameters(), lr=args.lr, weight_decay=1e-6)
    rng = random.Random(args.seed)
    m = args.margin

    best = -1.0
    for epoch in range(1, args.epochs + 1):
        model.train()
        rng.shuffle(tr_pairs)
        tot = 0.0
        nb = 0
        t0 = time.time()
        for s in range(0, len(tr_pairs), args.batch_size):
            batch = tr_pairs[s:s + args.batch_size]
            if len(batch) < 2:
                break
            anchors = [p[0] for p in batch]
            poss = [p[1] for p in batch]
            xa = batch_graphs(anchors, device)
            xp = batch_graphs(poss, device)
            za = model(*xa)
            zp = model(*xp)
            cos_pos = (za * zp).sum(dim=1)
            loss_pos = F.relu(1.0 - cos_pos - m).mean()
            # distance-weighted negative sampling from the in-batch positives
            with torch.no_grad():
                sim = za @ zp.T
                sim = sim.masked_fill(torch.eye(len(batch), device=device).bool(), -1e9)
                probs = torch.softmax(sim / 0.2, dim=1)
                neg_idx = torch.multinomial(probs, 1).squeeze(1)
            zneg = zp[neg_idx]
            cos_neg = (za * zneg).sum(dim=1)
            loss_neg = F.relu(cos_neg - m).mean()
            loss = loss_pos + loss_neg
            opt.zero_grad(set_to_none=True)
            loss.backward()
            opt.step()
            tot += loss.item()
            nb += 1
        val_metrics = eval_items(model, splits["val"], device)
        print(f"[epoch {epoch}/{args.epochs}] loss {tot/max(1,nb):.4f} "
              f"val {val_metrics} ({time.time()-t0:.0f}s)", flush=True)
        score = val_metrics["mrr32"] + val_metrics["cos"]
        if score > best:
            best = score
            os.makedirs(MODEL_DIR, exist_ok=True)
            torch.save({"model": {k: v.cpu() for k, v in model.state_dict().items()},
                        "epoch": epoch, "val": val_metrics,
                        "dim": args.dim, "layers": args.layers, "heads": args.heads},
                       os.path.join(MODEL_DIR, "pytorch_model.bin"))
            print(f"[save] new best -> {MODEL_DIR}/pytorch_model.bin", flush=True)

    ck = torch.load(os.path.join(MODEL_DIR, "pytorch_model.bin"), map_location="cpu")
    model.load_state_dict(ck["model"])
    test_metrics = eval_items(model, splits["test"], device)
    print(f"[test] {test_metrics}", flush=True)
    cfg = {"architecture": "ORCAS DESG GGNN + multi-head softmax pooling",
           "embedding_dim": ck.get("dim"), "layers": ck.get("layers"),
           "heads": ck.get("heads"), "margin": m,
           "best_epoch": ck.get("epoch"), "val": ck.get("val"),
           "test": test_metrics,
           "edge_types": ["data", "effect", "contain", "dominate", "post-dominate"]}
    with open(os.path.join(MODEL_DIR, "config.json"), "w") as f:
        json.dump(cfg, f, indent=2)
    print("[done]", flush=True)


if __name__ == "__main__":
    main()
