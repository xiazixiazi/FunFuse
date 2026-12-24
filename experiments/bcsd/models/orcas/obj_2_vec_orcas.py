#!/usr/bin/env python3
"""obj_2_vec_orcas.py — ORCAS function embeddings (Wang et al., CIKM 2025).

ORCAS: Obfuscation-Resilient Binary Code Similarity Analysis using Dominance
Enhanced Semantic Graph (DESG). Each function is represented as a graph with
virtual basic-block nodes, opcode nodes and operand (varnode) nodes, connected
by data, effect, contain, dominate and post-dominate edges. A GGNN (GRU
message passing) followed by multi-head softmax attention pooling produces the
function embedding.

Wrapper usage (same style as the other BCSD models):

    from obj_2_vec_orcas import orcas_get_embed
    emb = orcas_get_embed("/path/to/binary_or_object.o")
    # -> {function_name: [128 floats]}

DESG extraction uses the bundled radare2 (4.5.1) disassembly; see
orcas_model.build_desg for the varnode normalization and edge construction.
"""

import json
import os
import sys

import torch

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from orcas_model import (  # noqa: E402
    OrcasEmbedder, batch_graphs, extract_elf_functions,
)

MODEL_DIR = os.path.join(HERE, "model")
_MODEL = None


def _get_model():
    global _MODEL
    if _MODEL is None:
        ckpt = os.path.join(MODEL_DIR, "pytorch_model.bin")
        if not os.path.exists(ckpt):
            raise FileNotFoundError(f"ORCAS checkpoint not found: {ckpt}")
        ck = torch.load(ckpt, map_location="cpu")
        model = OrcasEmbedder(d=ck.get("dim", 128), layers=ck.get("layers", 4),
                              heads=ck.get("heads", 4))
        model.load_state_dict(ck["model"])
        device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
        model.to(device).eval()
        _MODEL = (model, device)
    return _MODEL


@torch.no_grad()
def orcas_get_embed(obj_file):
    """Return {function_name: [128-d embedding]} for all functions in obj_file."""
    funcs = extract_elf_functions(obj_file)
    if not funcs:
        return {}
    model, device = _get_model()
    names = list(funcs)
    out = {}
    chunk = 16
    for s in range(0, len(names), chunk):
        part = names[s:s + chunk]
        x = batch_graphs([funcs[n] for n in part], device)
        z = model(*x).float().cpu().numpy()
        for j, n in enumerate(part):
            out[n] = z[j].tolist()
    return out


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument("input", help="binary or object file")
    ap.add_argument("--out", default="", help="output JSON path")
    args = ap.parse_args()
    emb = orcas_get_embed(args.input)
    print(f"embedded {len(emb)} functions")
    if args.out:
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        with open(args.out, "w") as f:
            json.dump(emb, f)
        print("saved", args.out)


if __name__ == "__main__":
    main()
