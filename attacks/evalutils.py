"""Shared evaluation helpers: load a fused .ll, run attackers, score."""
import os
import json
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import llparser
import attacks


def load_fused(path):
    funcs = llparser.parse_file(path)
    return llparser.find_fusion_function(funcs)


def eval_fused_cfg(path):
    """Run all CFG attacks on a fused file.
    Returns dict with CSA/ARI/F1 per attacker plus mechanism stats."""
    ff = load_fused(path)
    if ff is None:
        return None
    G, Gu, nodes, labels = attacks.labeled_graph(ff)
    ea, eb = attacks.region_entries(ff)
    res = {"nodes": len(nodes),
           "nA": sum(1 for n in nodes if labels[n] == "A"),
           "nB": sum(1 for n in nodes if labels[n] == "B")}

    fake_edges = llparser.collect_fake_edges(ff)
    res["fake_total"] = len(fake_edges)
    res["fake_cross"] = sum(1 for fe in fake_edges
                            if fe["fake_target"] in labels and
                            labels[fe["src"]] != labels[fe["fake_target"]])
    denom = res["nA"] + res["nB"]
    res["d_fake"] = (res["fake_total"] / denom) if denom else 0.0

    cross, cer = attacks.cross_edge_stats(ff)
    res["cross_edges"] = cross
    res["cer"] = cer

    # A1: seeded min-cut
    part = attacks.attack_seeded_mincut(ff)
    if part is not None:
        res["A1"] = {"CSA": attacks.csa(part, labels),
                     "ARI": attacks.ari(part, labels),
                     "F1": attacks.br_f1(part, labels)}
    else:
        res["A1"] = None

    # A2: spectral k=2
    part = attacks.attack_spectral(ff)
    if part is not None:
        res["A2"] = {"CSA": attacks.csa(part, labels),
                     "ARI": attacks.ari(part, labels),
                     "F1": attacks.br_f1(part, labels)}
    else:
        res["A2"] = None

    # A3a: symbolic prune + split (re-run seeded min-cut on pruned graph)
    pruned_n, total_n, pruned_edges = attacks.attack_prune_symbolic(ff)
    res["A3a"] = {"pruned": pruned_n, "total": total_n}
    # pruned graph partition (remove pruned fake edges, then min-cut)
    G2 = G.copy()
    for fe in pruned_edges:
        if G2.has_edge(fe["src"], fe["fake_target"]):
            G2.remove_edge(fe["src"], fe["fake_target"])
    if ea is not None and eb is not None and ea in G2 and eb in G2:
        def fallback(_G):
            return attacks.spectral_partition_from_graph(_G, nodes)
        part3 = attacks.seeded_partition(G2, nodes, ea, eb, fallback=fallback)
        if part3 is not None:
            res["A3a"]["CSA"] = attacks.csa(part3, labels)
            res["A3a"]["ARI"] = attacks.ari(part3, labels)
            res["A3a"]["F1"] = attacks.br_f1(part3, labels)
        else:
            res["A3a"]["CSA"] = None

    # A3b: oracle prune (remove ALL fake edges) + min-cut
    part = attacks.attack_prune_oracle(ff)
    if part is not None:
        res["A3b"] = {"CSA": attacks.csa(part, labels),
                      "ARI": attacks.ari(part, labels),
                      "F1": attacks.br_f1(part, labels)}
    else:
        res["A3b"] = None

    res["entries_ok"] = bool(ea is not None and eb is not None)
    return res


def eval_fused_data(path):
    """Data-flow evaluation on a fused file (for Exp2).
    Returns BR-F1 (CFG-only and CFG+data), DCR, VOE, sharing stats."""
    ff = load_fused(path)
    if ff is None:
        return None
    G, Gu, nodes, labels = attacks.labeled_graph(ff)
    do = llparser.DataObjects(ff)

    # per-block accesses
    block_acc = {}
    for n in nodes:
        block_acc[n] = do.block_accesses(n)

    # data edges: pairs of labeled blocks sharing at least one object
    obj_blocks = {}
    for n in nodes:
        for oid in block_acc[n]:
            obj_blocks.setdefault(oid, []).append(n)
    data_edges = set()
    for oid, blks in obj_blocks.items():
        blks = sorted(blks)
        for i in range(len(blks)):
            for j in range(i + 1, len(blks)):
                data_edges.add((blks[i], blks[j]))
    cross_data = sum(1 for (a, b) in data_edges if labels[a] != labels[b])
    res = {"n_data_edges": len(data_edges),
           "n_cross_data_edges": cross_data,
           "DCR": cross_data / len(data_edges) if data_edges else 0.0}

    # VOE: access-weighted origin entropy per object
    tot_w = 0.0
    tot_h = 0.0
    shared_objs = 0
    n_objs = 0
    for oid, blks in obj_blocks.items():
        n_objs += 1
        accA = accB = 0
        for n in blks:
            if labels[n] == "A":
                accA += 1
            elif labels[n] == "B":
                accB += 1
        if accA == 0 and accB == 0:
            continue
        if accA > 0 and accB > 0:
            shared_objs += 1
        pA = accA / (accA + accB)
        pB = 1 - pA
        h = 0.0
        if pA > 0:
            h -= pA * (np_log2(pA))
        if pB > 0:
            h -= pB * (np_log2(pB))
        w = accA + accB
        tot_w += w
        tot_h += w * h
    res["VOE"] = tot_h / tot_w if tot_w else 0.0
    res["n_objects"] = n_objs
    res["n_shared_objects"] = shared_objs

    # attacker: spectral k=2 on CFG only
    part = attacks.attack_spectral(ff)
    res["BRF1_cfg"] = attacks.br_f1(part, labels) if part else None
    res["CSA_cfg"] = attacks.csa(part, labels) if part else None

    # attacker: spectral k=2 on CFG + data edges
    part = attacks.attack_spectral(ff, extra_edges=list(data_edges))
    res["BRF1_cfgdata"] = attacks.br_f1(part, labels) if part else None
    res["CSA_cfgdata"] = attacks.csa(part, labels) if part else None

    # sharing stats
    nA = sum(1 for n in nodes if labels[n] == "A")
    nB = len(nodes) - nA
    res["nA"] = nA
    res["nB"] = nB
    return res


def np_log2(x):
    import math
    return math.log(x) / math.log(2)
