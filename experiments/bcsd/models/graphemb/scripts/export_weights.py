#!/usr/bin/env python3
"""export_weights.py — export the trained Structure2Vec weights to a small npz.

The TensorFlow checkpoint stores the 527,683 x 100 instruction-embedding
matrix as well (~211 MB).  This script extracts only the trained Structure2Vec
parameters (W0, W1, CONV_PARAMS_0/1, W2) into model/weights.npz so that
inference needs only numpy (the fixed instruction embeddings are loaded from
data/i2v/embedding_matrix.npy).

Usage:
  python3 scripts/export_weights.py --ckpt model/model --out model/weights.npz
"""

import argparse
import json
import os

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

import numpy as np  # noqa: E402
import tensorflow as tf  # noqa: E402

VARS = {
    "W0": "LSTMExtraction1/lstm1/W0",
    "W1": "parameters_MeanField/W1",
    "CONV_PARAMS_0": "parameters_MeanField/CONV_PARAMS_0",
    "CONV_PARAMS_1": "parameters_MeanField/CONV_PARAMS_1",
    "W2": "parameters_MeanField/W2",
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ckpt", default=os.path.join(ROOT, "model", "model"))
    ap.add_argument("--out", default=os.path.join(ROOT, "model", "weights.npz"))
    args = ap.parse_args()

    reader = tf.train.load_checkpoint(args.ckpt)
    arrs = {}
    for key, name in VARS.items():
        arrs[key] = reader.get_tensor(name).astype(np.float32)
        print(f"[{key}] {name} {arrs[key].shape}")
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    np.savez(args.out, **arrs)
    print(f"wrote {args.out} ({os.path.getsize(args.out)} bytes)")


if __name__ == "__main__":
    main()
