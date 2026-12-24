#!/usr/bin/env python3
"""train_protst.py — train a ProTST-style model on this machine.

Stage 1 (optional): masked-language-model pre-training of the byte-token
RoBERTa encoder on unlabeled .text bytes (data/mlm_chunks.npy).
Stage 2: function-similarity fine-tuning with CosineEmbeddingLoss on
function pairs across O0/O2/O3 builds (data/funcsim_items.pkl), following
src/finetune_linear_evaluation/funcsim/linear_evaluation.py.

The transformer body is initialised from roberta-base (HF mirror); the word
embedding matrix is re-initialised for the 261-token byte vocabulary.

Usage:
  python3 scripts/train_protst.py --mlm-steps 600 --epochs 12 --batch-size 16
"""

import argparse
import json
import os
import pickle
import random
import time

import numpy as np
import torch
import torch.nn as nn
from torch.utils.data import DataLoader, Dataset

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
import sys
sys.path.insert(0, ROOT)

from protst_model import (  # noqa: E402
    ProTSTEmbedder, make_config, encode_bytes, load_roberta_base_into,
    MAX_BYTES, MAX_LEN, CLS, SEP, MASK, BYTE_OFFSET, VOCAB_SIZE,
)

DATA = os.path.join(ROOT, "data")
MODEL_DIR = os.path.join(ROOT, "model")


def set_seed(seed):
    random.seed(seed)
    np.random.seed(seed)
    torch.manual_seed(seed)
    torch.cuda.manual_seed_all(seed)


# --------------------------------------------------------------------------
# Stage 1: MLM pre-training
# --------------------------------------------------------------------------
def mlm_pretrain(args, device):
    chunks = np.load(os.path.join(DATA, "mlm_chunks.npy"))
    print(f"[mlm] chunks {chunks.shape}", flush=True)
    n = len(chunks)
    n_val = max(200, n // 20)
    val = chunks[-n_val:]
    tr = chunks[:-n_val]

    from transformers import RobertaForMaskedLM
    cfg = make_config()
    model = RobertaForMaskedLM(cfg).to(device)
    copied, skipped = load_roberta_base_into(model.roberta)
    print(f"[mlm] initialized from roberta-base: {copied} tensors, skipped {skipped}",
          flush=True)

    opt = torch.optim.AdamW(model.parameters(), lr=args.mlm_lr, weight_decay=0.01)
    scaler = torch.amp.GradScaler("cuda", enabled=device.type == "cuda")
    loss_fn = nn.CrossEntropyLoss(ignore_index=-100)

    def make_batch(arr, bs, rng):
        idx = rng.integers(0, len(arr), size=bs)
        b = arr[idx]
        ids = torch.zeros((bs, MAX_LEN), dtype=torch.long)
        ids[:, 0] = CLS
        ids[:, 1:1 + MAX_BYTES] = torch.from_numpy(b.astype(np.int64)) + BYTE_OFFSET
        ids[:, 1 + MAX_BYTES] = SEP
        labels = torch.full((bs, MAX_LEN), -100, dtype=torch.long)
        mask = torch.zeros((bs, MAX_LEN), dtype=torch.long)
        # mask 15% of the byte positions (1..MAX_BYTES)
        probs = torch.rand(bs, MAX_BYTES)
        sel = probs < 0.15
        rand = torch.rand(bs, MAX_BYTES)
        vals = ids[:, 1:1 + MAX_BYTES].clone()
        labels[:, 1:1 + MAX_BYTES] = torch.where(sel, vals, torch.tensor(-100))
        vals = torch.where(sel & (rand < 0.8), torch.tensor(MASK), vals)
        vals = torch.where(sel & (rand >= 0.8) & (rand < 0.9),
                           torch.randint(BYTE_OFFSET, VOCAB_SIZE, vals.shape), vals)
        ids[:, 1:1 + MAX_BYTES] = vals
        attention = torch.ones((bs, MAX_LEN), dtype=torch.long)
        return ids, attention, labels

    rng = np.random.default_rng(args.seed)
    t0 = time.time()
    model.train()
    for step in range(1, args.mlm_steps + 1):
        ids, att, labels = make_batch(tr, args.mlm_batch, rng)
        ids, att, labels = ids.to(device), att.to(device), labels.to(device)
        opt.zero_grad(set_to_none=True)
        with torch.amp.autocast("cuda", enabled=device.type == "cuda"):
            logits = model(input_ids=ids, attention_mask=att).logits
            loss = loss_fn(logits.reshape(-1, VOCAB_SIZE), labels.reshape(-1))
        scaler.scale(loss).backward()
        scaler.step(opt)
        scaler.update()
        if step % 50 == 0 or step == 1:
            print(f"[mlm] step {step}/{args.mlm_steps} loss {loss.item():.4f} "
                  f"({time.time()-t0:.0f}s)", flush=True)
        if step % 200 == 0:
            model.eval()
            vl = []
            with torch.no_grad():
                for _ in range(10):
                    vi, va, vlab = make_batch(val, args.mlm_batch, rng)
                    vi, va, vlab = vi.to(device), va.to(device), vlab.to(device)
                    lg = model(input_ids=vi, attention_mask=va).logits
                    vl.append(loss_fn(lg.reshape(-1, VOCAB_SIZE), vlab.reshape(-1)).item())
            print(f"[mlm] step {step} val_loss {np.mean(vl):.4f}", flush=True)
            model.train()
    return model


# --------------------------------------------------------------------------
# Stage 2: function-similarity fine-tuning
# --------------------------------------------------------------------------
class PairDataset(Dataset):
    def __init__(self, pairs):
        self.pairs = pairs

    def __len__(self):
        return len(self.pairs)

    def __getitem__(self, i):
        a, b = self.pairs[i]
        ia, ma = encode_bytes(a)
        ib, mb = encode_bytes(b)
        return ia, ma, ib, mb


def make_pairs(items):
    pairs = []
    for it in items:
        bts = list(it["variants"].values())
        for i in range(len(bts)):
            for j in range(i + 1, len(bts)):
                pairs.append((bts[i], bts[j]))
    return pairs


def split_items(items, seed=42):
    rng = random.Random(seed)
    keys = sorted({(it["project"], it["file"], it["name"]) for it in items})
    rng.shuffle(keys)
    n = len(keys)
    n_train = int(n * 0.8)
    n_val = int(n * 0.1)
    tr = set(keys[:n_train])
    va = set(keys[n_train:n_train + n_val])
    te = set(keys[n_train + n_val:])
    out = {"train": [], "val": [], "test": []}
    for it in items:
        k = (it["project"], it["file"], it["name"])
        s = "train" if k in tr else ("val" if k in va else "test")
        out[s].append(it)
    return out


@torch.no_grad()
def embed_items(model, items, device):
    """Return {(item_idx, opt): embedding tensor}."""
    model.eval()
    bs = 64
    flat = []
    for i, it in enumerate(items):
        for opt, b in it["variants"].items():
            flat.append((i, opt, b))
    embs = {}
    for s in range(0, len(flat), bs):
        chunk = flat[s:s + bs]
        ids = torch.zeros((len(chunk), MAX_LEN), dtype=torch.long)
        mask = torch.zeros((len(chunk), MAX_LEN), dtype=torch.long)
        for j, (_, _, b) in enumerate(chunk):
            ids[j], mask[j] = encode_bytes(b)
        with torch.amp.autocast("cuda", enabled=device.type == "cuda"):
            z = model(ids.to(device), mask.to(device))
        z = z.float().cpu()
        for j, (i, opt, _) in enumerate(chunk):
            embs[(i, opt)] = z[j]
    return embs


def eval_items(model, items, device):
    embs = embed_items(model, items, device)
    opt_pairs = [("O0", "O2"), ("O0", "O3"), ("O2", "O3")]
    mrr_all, r1_all, cos_all = [], [], []
    for o1, o2 in opt_pairs:
        idx = [i for i, it in enumerate(items)
               if o1 in it["variants"] and o2 in it["variants"]]
        if len(idx) < 4:
            continue
        E1 = torch.stack([embs[(i, o1)] for i in idx])
        E2 = torch.stack([embs[(i, o2)] for i in idx])
        cos = (E1 * E2).sum(dim=1)
        cos_all.append(cos.mean().item())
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
    ap.add_argument("--mlm-steps", type=int, default=600)
    ap.add_argument("--mlm-batch", type=int, default=32)
    ap.add_argument("--mlm-lr", type=float, default=1e-4)
    ap.add_argument("--epochs", type=int, default=12)
    ap.add_argument("--batch-size", type=int, default=16)
    ap.add_argument("--lr", type=float, default=2e-5)
    ap.add_argument("--seed", type=int, default=42)
    ap.add_argument("--no-mlm", action="store_true")
    args = ap.parse_args()

    set_seed(args.seed)
    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    print(f"[device] {device}", flush=True)

    mlm_model = None
    if not args.no_mlm and args.mlm_steps > 0 and os.path.exists(os.path.join(DATA, "mlm_chunks.npy")):
        mlm_model = mlm_pretrain(args, device)
        mlm_model.eval()
        torch.save({"roberta": {k: v.cpu() for k, v in mlm_model.roberta.state_dict().items()}},
                   os.path.join(MODEL_DIR, "mlm_backbone.pt"))

    with open(os.path.join(DATA, "funcsim_items.pkl"), "rb") as f:
        items = pickle.load(f)
    splits = split_items(items, args.seed)
    print(f"[data] items {len(items)} train {len(splits['train'])} "
          f"val {len(splits['val'])} test {len(splits['test'])}", flush=True)
    for s in ("train", "val", "test"):
        print(f"[data] {s} pairs {len(make_pairs(splits[s]))}")

    model = ProTSTEmbedder().to(device)
    if mlm_model is not None:
        model.roberta.load_state_dict(mlm_model.roberta.state_dict())
        print("[init] encoder from MLM-pretrained model", flush=True)
    elif args.no_mlm or not os.path.exists(os.path.join(MODEL_DIR, "mlm_backbone.pt")):
        copied, skipped = load_roberta_base_into(model.roberta)
        print(f"[init] encoder from roberta-base ({copied} tensors)", flush=True)

    train_loader = DataLoader(PairDataset(make_pairs(splits["train"])),
                              batch_size=args.batch_size, shuffle=True, drop_last=False)
    opt = torch.optim.Adam(model.parameters(), lr=args.lr, weight_decay=1e-6)
    margin_loss = nn.CosineEmbeddingLoss(margin=0.5)

    best = -1.0
    for epoch in range(1, args.epochs + 1):
        model.train()
        tot = 0.0
        nbatch = 0
        for ia, ma, ib, mb in train_loader:
            ia, ma, ib, mb = ia.to(device), ma.to(device), ib.to(device), mb.to(device)
            opt.zero_grad(set_to_none=True)
            with torch.amp.autocast("cuda", enabled=device.type == "cuda"):
                anchor = model(ia, ma)
                pos = model(ib, mb)
                neg = torch.roll(pos, shifts=-1, dims=0)
                ypos = torch.ones(anchor.shape[0], device=device)
                yneg = -ypos
                loss = margin_loss(anchor, pos, ypos) + margin_loss(anchor, neg, yneg)
            loss.backward()
            opt.step()
            tot += loss.item()
            nbatch += 1
        val_metrics = eval_items(model, splits["val"], device)
        print(f"[epoch {epoch}/{args.epochs}] loss {tot/max(1,nbatch):.4f} "
              f"val {val_metrics}", flush=True)
        score = val_metrics["mrr32"] + val_metrics["cos"]
        if score > best:
            best = score
            os.makedirs(MODEL_DIR, exist_ok=True)
            torch.save({"model": {k: v.cpu() for k, v in model.state_dict().items()},
                        "epoch": epoch, "val": val_metrics},
                       os.path.join(MODEL_DIR, "pytorch_model.bin"))
            print(f"[save] new best -> {MODEL_DIR}/pytorch_model.bin", flush=True)

    # final test evaluation with the best checkpoint
    ck = torch.load(os.path.join(MODEL_DIR, "pytorch_model.bin"), map_location="cpu")
    model.load_state_dict(ck["model"])
    test_metrics = eval_items(model, splits["test"], device)
    print(f"[test] {test_metrics}", flush=True)
    cfg = {"architecture": "ProTST (RoBERTa byte encoder + MLP decoder)",
           "vocab_size": VOCAB_SIZE, "max_length": MAX_LEN,
           "max_bytes": MAX_BYTES, "hidden_size": 768, "layers": 12,
           "embedding_dim": 768, "pooling": "mean over non-pad tokens",
           "init": "roberta-base body + random byte embeddings",
           "mlm_steps": args.mlm_steps, "epochs": args.epochs,
           "pair_lr": args.lr, "batch_size": args.batch_size,
           "best_epoch": ck.get("epoch"), "val": ck.get("val"),
           "test": test_metrics}
    with open(os.path.join(MODEL_DIR, "config.json"), "w") as f:
        json.dump(cfg, f, indent=2)
    print("[done]", flush=True)


if __name__ == "__main__":
    main()
