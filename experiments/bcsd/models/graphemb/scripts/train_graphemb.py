#!/usr/bin/env python3
"""train_graphemb.py — train the GraphEmb Structure2Vec network.

Runs the official S2VTrainer (binary_similarity/s2v_trainer.py) on a function
database created by build_train_db.py, using the i2v instruction embeddings
and the Attention_Mean network used in the paper's repository.

Usage:
  python3 scripts/train_graphemb.py --db train_data/graphemb_train.db \
      --out train_runs --epochs 8 --batch-size 32
"""

import argparse
import glob
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)  # graphemb root
sys.path.insert(0, ROOT)

import numpy as np  # noqa: E402

from binary_similarity.s2v_trainer import S2VTrainer  # noqa: E402
from binary_similarity.parameters import Flags  # noqa: E402

EMB_PATH = os.path.join(ROOT, "data", "i2v", "embedding_matrix.npy")
W2I_PATH = os.path.join(ROOT, "data", "i2v", "word2id.json")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--db", default=os.path.join(ROOT, "train_data", "graphemb_train.db"))
    ap.add_argument("--out", default=os.path.join(ROOT, "train_runs"))
    ap.add_argument("--epochs", type=int, default=8)
    ap.add_argument("--batch-size", type=int, default=32)
    ap.add_argument("--embedding-size", type=int, default=64)
    ap.add_argument("--max-lv", type=int, default=2)
    ap.add_argument("--t-iterations", type=int, default=2)
    ap.add_argument("--lr", type=float, default=0.001)
    ap.add_argument("--network-type", default="Attention_Mean")
    ap.add_argument("--save-dir", default=os.path.join(ROOT, "model"))
    args = ap.parse_args()

    sys.argv = [sys.argv[0], "-o", args.out, "-n", args.db,
                "-nn", args.network_type, "-e", EMB_PATH, "-j", W2I_PATH]
    flags = Flags()
    flags.batch_size = args.batch_size
    flags.num_epochs = args.epochs
    flags.embedding_size = args.embedding_size
    flags.max_lv = args.max_lv
    flags.T_iterations = args.t_iterations
    flags.learning_rate = args.lr
    flags.max_instructions = 150
    flags.MAX_NUM_VERTICES = 150
    flags.trainable_embeddings = False
    flags.random_embedding = False
    flags.cross_val = False

    print(f"[flags] logdir={flags.logdir} network={flags.network_type} "
          f"batch={flags.batch_size} epochs={flags.num_epochs}", flush=True)

    embedding_matrix = np.float32(np.load(EMB_PATH))
    print(f"[emb] {embedding_matrix.shape} {embedding_matrix.dtype}", flush=True)

    trainer = S2VTrainer(flags, embedding_matrix)
    trainer.train()
    flags.close_log()

    ckpt_dir = os.path.join(flags.logdir, "checkpoints")
    files = sorted(glob.glob(os.path.join(ckpt_dir, "model*")))
    if not files:
        print("[FAIL] no checkpoint written (val AUC never improved?)")
        sys.exit(1)
    os.makedirs(args.save_dir, exist_ok=True)
    for f in files:
        dst = os.path.join(args.save_dir, os.path.basename(f))
        if os.path.abspath(f) != os.path.abspath(dst):
            shutil.copy2(f, dst)
    import json
    cfg = {"network_type": args.network_type,
           "embedding_size": args.embedding_size, "max_lv": args.max_lv,
           "T_iterations": args.t_iterations, "max_instructions": 150,
           "max_nodes": 150, "learning_rate": args.lr,
           "l2_reg_lambda": 0.0, "seed": 2,
           "batch_size": args.batch_size, "epochs": args.epochs}
    with open(os.path.join(args.save_dir, "config.json"), "w") as f:
        json.dump(cfg, f, indent=2)
    print(f"[done] checkpoint -> {args.save_dir}: "
          f"{[os.path.basename(f) for f in files]}")


if __name__ == "__main__":
    main()
