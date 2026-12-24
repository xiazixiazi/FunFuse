#!/usr/bin/env python3
"""obj_2_vec_graphemb.py — GraphEmb function embeddings (Massarelli et al., BAR 2019).

"Investigating Graph Embedding Neural Networks with Unsupervised Features
Extraction for Binary Analysis" (GraphEmb): a Structure2Vec GNN over the
function CFG, where each basic-block node is represented by the weighted mean
of its (unsupervised i2v) instruction embeddings.

The function name follows the other BCSD model wrappers:

    from obj_2_vec_graphemb import graphemb_get_embed
    emb = graphemb_get_embed("/path/to/binary_or_object.o")
    # -> {function_name: [64 floats]}

Pipeline:
  1. radare2 headless extraction: per-function CFG + per-basic-block
     instruction strings (official dataset_creation/FunctionAnalyzerRadare.py)
  2. instruction string -> id (data/i2v/word2id.json), pad/truncate to 150
  3. Structure2Vec network (Attention_Mean configuration, same weights as the
     trained TensorFlow checkpoint in model/) -> 64-d L2-normalised embedding
"""

import json
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
R2 = os.environ.get("RADARE2_HOME", os.path.join(HERE, "tools", "radare2"))

# make radare2 (4.5.1, the version matching the opex-based extractor) visible
if os.path.isdir(os.path.join(R2, "bin")):
    os.environ["PATH"] = os.path.join(R2, "bin") + os.pathsep + os.environ.get("PATH", "")
if os.path.isdir(os.path.join(R2, "lib")):
    os.environ["LD_LIBRARY_PATH"] = os.path.join(R2, "lib") + os.pathsep + os.environ.get("LD_LIBRARY_PATH", "")

sys.path.insert(0, HERE)

MODEL_DIR = os.path.join(HERE, "model")
W2I_PATH = os.path.join(HERE, "data", "i2v", "word2id.json")
EMB_PATH = os.path.join(HERE, "data", "i2v", "embedding_matrix.npy")
CONFIG_PATH = os.path.join(MODEL_DIR, "config.json")
WEIGHTS_PATH = os.path.join(MODEL_DIR, "weights.npz")
MAX_INSTRUCTIONS = 150
MAX_NODES = 1000  # safety cap for huge functions

_MODEL = None


def _l2_normalize(x, eps=1e-12):
    return x / np.sqrt(np.maximum(np.sum(x * x, axis=-1, keepdims=True), eps))


class _GraphEmbModel:

    def __init__(self):
        from asm_embedding.InstructionsConverter import InstructionsConverter
        from asm_embedding.FunctionNormalizer import FunctionNormalizer

        cfg = {"embedding_size": 64, "max_lv": 2, "T_iterations": 2}
        if os.path.exists(CONFIG_PATH):
            cfg.update(json.load(open(CONFIG_PATH)))
        self.max_lv = int(cfg.get("max_lv", 2))
        self.T = int(cfg.get("T_iterations", 2))

        if not os.path.exists(WEIGHTS_PATH):
            raise FileNotFoundError(
                f"GraphEmb weights not found: {WEIGHTS_PATH} "
                "(run scripts/export_weights.py after training)")
        w = np.load(WEIGHTS_PATH)
        self.W0 = w["W0"].astype(np.float32)       # [1, 150]
        self.W1 = w["W1"].astype(np.float32)       # [100, 64]
        self.CONV = [w["CONV_PARAMS_0"].astype(np.float32),
                     w["CONV_PARAMS_1"].astype(np.float32)]  # 2 x [64, 64]
        self.W2 = w["W2"].astype(np.float32)       # [64, 64]

        self.E = np.load(EMB_PATH).astype(np.float32)  # [527683, 100]
        self.converter = InstructionsConverter(W2I_PATH)
        self.normalizer = FunctionNormalizer(MAX_INSTRUCTIONS)

    def encode_graph(self, ids, adj):
        """ids: [V, 150] int32 instruction ids; adj: [V, V] float32 adjacency."""
        V = ids.shape[0]
        # node features: weighted mean of instruction embeddings, l2-normalised
        emb = self.E[ids]  # [V, 150, 100]
        h = np.einsum("j,vjd->vd", self.W0[0], emb).astype(np.float32)
        x = _l2_normalize(_l2_normalize(h))
        # Structure2Vec mean field (same math as s2v_network_attention_mean.py)
        w1xv = x @ self.W1               # [V, 64]
        l = adj @ w1xv                   # [V, 64]
        out = w1xv
        for _ in range(self.T - 1):
            ol = l
            for lv in range(self.max_lv - 1, -1, -1):
                node_linear = ol @ self.CONV[lv]
                ol = np.maximum(node_linear, 0) if lv > 0 else node_linear
            out = np.tanh(w1xv + ol)
            l = adj @ out
        fi = out.sum(axis=0)             # [64]
        ge = fi @ self.W2                # [64]
        return _l2_normalize(ge).tolist()

    def embed_lstm_cfg(self, g):
        import networkx as nx
        nodes = list(g.nodes())
        if len(nodes) == 0:
            return None
        if len(nodes) > MAX_NODES:
            nodes = nodes[:MAX_NODES]
            g = g.subgraph(nodes)
            nodes = list(g.nodes())
        node_ids = np.zeros((len(nodes), MAX_INSTRUCTIONS), dtype=np.int32)
        for i, n in enumerate(nodes):
            feats = g.nodes[n].get("features", [])
            ids = self.converter.convert_to_ids(feats)
            ids, _ = self.normalizer.normalize(ids)
            node_ids[i] = np.asarray(ids, dtype=np.int32)
        adj = nx.adjacency_matrix(g, nodelist=nodes).toarray().astype(np.float32)
        return self.encode_graph(node_ids, adj)


def _get_model():
    global _MODEL
    if _MODEL is None:
        _MODEL = _GraphEmbModel()
    return _MODEL


def graphemb_get_embed(obj_file):
    """Return {function_name: [64-d embedding]} for all functions in obj_file."""
    from dataset_creation.FunctionAnalyzerRadare import RadareFunctionAnalyzer

    model = _get_model()
    analyzer = RadareFunctionAnalyzer(obj_file, use_symbol=True)
    funcs = analyzer.analyze()
    analyzer.close()
    if not funcs:
        # stripped / symbol-less binary: fall back to analysis-based discovery
        analyzer = RadareFunctionAnalyzer(obj_file, use_symbol=False)
        funcs = analyzer.analyze()
        analyzer.close()

    out = {}
    for name, v in funcs.items():
        g = v.get("lstm_cfg")
        if g is None:
            continue
        try:
            emb = model.embed_lstm_cfg(g)
        except Exception:  # noqa: BLE001
            continue
        if emb is not None:
            out[name] = emb
    return out


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument("input", help="binary or object file")
    ap.add_argument("--out", default="", help="output JSON path")
    args = ap.parse_args()
    emb = graphemb_get_embed(args.input)
    print(f"embedded {len(emb)} functions")
    if args.out:
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        with open(args.out, "w") as f:
            json.dump(emb, f)
        print("saved", args.out)


if __name__ == "__main__":
    main()
