#!/usr/bin/env python3
"""model_worker.py — run one BCSD model on one binary in a fresh process.

  python3 model_worker.py --model clap --input /path/to/bin --out emb.json

Writes {function_name: [embedding floats]} to --out. A fresh process per
(model, binary) avoids module-name clashes between the model wrappers and
unloads large model weights afterwards.
"""

import argparse
import json
import os
import sys
import traceback

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from models_adapter import get_embed  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--model", required=True)
    ap.add_argument("--input", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    try:
        emb = get_embed(args.model, args.input)
    except Exception:  # noqa: BLE001
        traceback.print_exc()
        sys.exit(1)
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    tmp = args.out + ".tmp"
    with open(tmp, "w") as f:
        json.dump(emb, f)
    os.replace(tmp, args.out)
    print(f"[{args.model}] {args.input}: {len(emb)} functions")


if __name__ == "__main__":
    main()
