#!/usr/bin/env python3
"""obj_2_vec_protst.py — ProTST function embeddings (Lu et al., SANER 2025).

"A Progressive Transformer for Unifying Binary Code Embedding and Knowledge
Transfer" (ProTST): a RoBERTa encoder over raw function bytes (256 byte
tokens + 5 special tokens, vocab 261), with mean pooling over non-pad tokens
and a 2-layer MLP decoder producing an L2-normalised function embedding.

The wrapper follows the other BCSD model wrappers:

    from obj_2_vec_protst import protst_get_embed
    emb = protst_get_embed("/path/to/binary_or_object.o")
    # -> {function_name: [768 floats]}

Function bytes are read from the ELF symbol table (pyelftools); the first
510 bytes of each function are used ([CLS] + 510 byte tokens + [SEP]).
"""

import json
import os
import sys

import torch

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from protst_model import (  # noqa: E402
    ProTSTEmbedder, encode_bytes, extract_elf_functions, MAX_LEN, MAX_BYTES,
)

MODEL_DIR = os.path.join(HERE, "model")
_MODEL = None


def _get_model():
    global _MODEL
    if _MODEL is None:
        ckpt = os.path.join(MODEL_DIR, "pytorch_model.bin")
        if not os.path.exists(ckpt):
            raise FileNotFoundError(f"ProTST checkpoint not found: {ckpt}")
        model = ProTSTEmbedder()
        sd = torch.load(ckpt, map_location="cpu")
        if isinstance(sd, dict) and "model" in sd:
            sd = sd["model"]
        model.load_state_dict(sd)
        device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
        model.to(device).eval()
        _MODEL = (model, device)
    return _MODEL


@torch.no_grad()
def protst_get_embed(obj_file):
    """Return {function_name: [768-d embedding]} for all functions in obj_file."""
    funcs = extract_elf_functions(obj_file, max_bytes=MAX_BYTES)
    if not funcs:
        return {}
    model, device = _get_model()
    names = list(funcs)
    out = {}
    bs = 64
    for s in range(0, len(names), bs):
        chunk = names[s:s + bs]
        ids = torch.zeros((len(chunk), MAX_LEN), dtype=torch.long)
        mask = torch.zeros((len(chunk), MAX_LEN), dtype=torch.long)
        for j, n in enumerate(chunk):
            ids[j], mask[j] = encode_bytes(funcs[n])
        with torch.amp.autocast("cuda", enabled=device.type == "cuda"):
            z = model(ids.to(device), mask.to(device))
        z = z.float().cpu().numpy()
        for j, n in enumerate(chunk):
            out[n] = z[j].tolist()
    return out


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument("input", help="binary or object file")
    ap.add_argument("--out", default="", help="output JSON path")
    args = ap.parse_args()
    emb = protst_get_embed(args.input)
    print(f"embedded {len(emb)} functions")
    if args.out:
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        with open(args.out, "w") as f:
            json.dump(emb, f)
        print("saved", args.out)


if __name__ == "__main__":
    main()
