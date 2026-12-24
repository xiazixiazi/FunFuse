"""Attacker models for recovering the original FunA/FunB partition from a
fused CFG (and optional data-flow graph). All attackers see only the graph
topology (+ known entry blocks for the seeded attacker); ground-truth labels
are used exclusively for scoring.
"""

import re
import numpy as np
import networkx as nx

import llparser


# ---------------------------------------------------------------- graph build

def labeled_graph(func, include_new=False):
    """Return (G_directed, G_undirected, nodes, labels) on the fused CFG.

    By default only blocks originating from FunA/FunB are kept (the
    dispatch/exit blocks are trivial artifacts and are removed, which is
    favorable to the attacker).
    """
    nodes, edges = llparser.build_cfg(func)
    keep = [n for n in nodes
            if func.blocks[n].label in ("A", "B") or include_new]
    labels = {n: func.blocks[n].label for n in keep}
    G = nx.DiGraph()
    G.add_nodes_from(keep)
    for s, t in edges:
        if s in keep and t in keep:
            G.add_edge(s, t)
    Gu = G.to_undirected()
    return G, Gu, keep, labels


def region_entries(func):
    """Entry blocks of the two cloned regions: successors of the dispatch
    stubs func1_body / func2_body. Falls back to first A/B block in order."""
    succs = {}
    for stub in ("func1_body", "func2_body"):
        b = func.blocks.get(stub)
        if b and b.terminator:
            succs[stub] = b.terminator[1]
    ea = succs.get("func1_body", [None])[0] if succs.get("func1_body") else None
    eb = succs.get("func2_body", [None])[0] if succs.get("func2_body") else None
    if ea is None or eb is None:
        aset = [n for n in func.order if func.blocks[n].label == "A"]
        bset = [n for n in func.order if func.blocks[n].label == "B"]
        if ea is None and aset:
            ea = aset[0]
        if eb is None and bset:
            eb = bset[0]
    return ea, eb


# ---------------------------------------------------------------- attackers

def seeded_partition(G, nodes, ea, eb, fallback=None):
    """Seeded balanced min-cut between ea and eb on directed graph G.

    If s and t are disconnected the source side is the reachable component.
    If the min-cut is trivial (one side < 10% of blocks) the attacker rejects
    it and falls back (component merge / spectral).
    """
    try:
        nx.set_edge_attributes(G, 1, "_cap")
        cv, (S, T) = nx.minimum_cut(
            G, ea, eb, flow_func=nx.algorithms.flow.dinitz,
            capacity="_cap")
    except nx.NetworkXError:
        return None
    S, T = set(S), set(T)
    n = len(nodes)
    if cv == 0:
        S = set(nx.descendants(G, ea)) | {ea}
        T = set(nodes) - S
        return {x: (0 if x in S else 1) for x in nodes}
    if min(len(S), len(T)) < 0.1 * n:
        if fallback is not None:
            return fallback(G)
        return None
    return {x: (0 if x in S else 1) for x in nodes}


def attack_seeded_mincut(func):
    """A1: oracle-assisted min-cut. Given the two region entry blocks, find
    the min s-t cut (rejecting degenerate cuts). Returns {block: 0/1}
    partition (0 = entryA side)."""
    G, Gu, nodes, labels = labeled_graph(func)
    ea, eb = region_entries(func)
    if ea is None or eb is None or ea not in G or eb not in G:
        return None

    def fallback(_G):
        return spectral_partition_from_graph(_G, nodes)

    return seeded_partition(G, nodes, ea, eb, fallback=fallback)


def spectral_partition_from_graph(G, nodes, extra_edges=None, extra_weight=1.0):
    """Normalized spectral bisection (Fiedler sign) on graph G with node
    order `nodes`. extra_edges: (a, b) undirected edges appended."""
    if len(nodes) < 2:
        return None
    Gu = G.to_undirected()
    A = nx.to_numpy_array(Gu, nodelist=nodes)
    if extra_edges:
        idx = {n: i for i, n in enumerate(nodes)}
        for a, b in extra_edges:
            if a in idx and b in idx:
                A[idx[a], idx[b]] += extra_weight
                A[idx[b], idx[a]] += extra_weight

    # disconnected case: >=2 components -> merge them into 2 groups
    Gcomb = nx.Graph()
    Gcomb.add_nodes_from(nodes)
    for i, a in enumerate(nodes):
        for j in range(i + 1, len(nodes)):
            if A[i, j] > 0:
                Gcomb.add_edge(a, nodes[j])
    comps = list(nx.connected_components(Gcomb))
    if len(comps) >= 2:
        sizes = sorted(((len(c), c) for c in comps), reverse=True)
        total = len(nodes)
        side0 = set()
        # greedy balanced merge of components
        for sz, c in sizes:
            if len(side0) + sz <= (total + 1) // 2:
                side0 |= c
        return {n: (0 if n in side0 else 1) for n in nodes}

    d = A.sum(axis=1)
    # isolated nodes: connect nowhere, keep them (they get sign 0 -> side 1)
    d_safe = np.where(d > 0, d, 1.0)
    dinv = 1.0 / np.sqrt(d_safe)
    L = np.eye(len(nodes)) - (dinv[:, None] * A * dinv[None, :])
    L = (L + L.T) / 2
    if len(nodes) <= 2500:
        try:
            w, v = np.linalg.eigh(L)
        except np.linalg.LinAlgError:
            return None
        if len(w) < 2:
            return None
        fiedler = v[:, 1]
    else:
        # power iteration for the second eigenvector of P = D^-1/2 A D^-1/2
        # (equivalent to the Fiedler vector of the normalized Laplacian)
        P = dinv[:, None] * A * dinv[None, :]
        rng = np.random.default_rng(0)
        x = rng.standard_normal(len(nodes))
        u = np.sqrt(d_safe)
        u = u / np.linalg.norm(u)
        x = x - (x @ u) * u
        x = x / np.linalg.norm(x)
        for _ in range(300):
            y = P @ x
            y = y - (y @ u) * u
            nrm = np.linalg.norm(y)
            if nrm < 1e-12:
                break
            y = y / nrm
            if np.linalg.norm(y - x) < 1e-12:
                x = y
                break
            x = y
        fiedler = x
    part = {n: (0 if fiedler[i] < 0 else 1) for i, n in enumerate(nodes)}
    return part


def attack_spectral(func, extra_edges=None, extra_weight=1.0):
    """A2: normalized spectral clustering with k=2 (Fiedler vector sign).

    extra_edges: optional list of (a, b) undirected data edges appended to
    the CFG (used by the data-flow-aware attacker).
    Returns {block: 0/1} partition, or None if the graph is degenerate.
    """
    G, Gu, nodes, labels = labeled_graph(func)
    return spectral_partition_from_graph(G, nodes, extra_edges, extra_weight)


def extract_syndrome_masks(func):
    """Parse the GF(2) dispatcher: syndrome bit i = parity(CONST_i & ctrl).
    Returns list of 32-bit masks (one per syndrome bit)."""
    entry = func.blocks.get("entry")
    masks = []
    if not entry:
        return masks
    for (op, line) in entry.ops:
        m = re.match(r"^%\S*\s*=\s*and\s+i32\s+(-?\d+),\s*%ctrl_state\s*$",
                     line.strip())
        if m:
            masks.append(int(m.group(1)) & 0xFFFFFFFF)
    return masks


def predicate_vector(line):
    """Extract the predicate vector constant from a fusion.cross.mask line."""
    m = re.match(r"^%\S*\s*=\s*and\s+i2\s+(-?\d+),\s*%\S+\s*$", line.strip())
    return int(m.group(1)) & 3 if m else None


def attack_prune_symbolic(func):
    """A3a: GF(2)-aware static analysis of the opaque predicates.

    The dispatcher computes syndrome bit i = parity(CONST_i & ctrl_state);
    a cross-edge predicate computes parity = XOR over syndrome bits selected
    by a 2-bit vector VEC.  This is a linear form over the 32 ctrl_state
    bits.  If the form is non-constant, both branches are satisfiable and
    the edge cannot be proven infeasible.  If it is constant and equals the
    expected parity, the fake branch is provably unreachable and the edge is
    pruned.

    Returns (pruned_count, total_count, pruned_edges).
    """
    masks = extract_syndrome_masks(func)
    fake_edges = llparser.collect_fake_edges(func)
    if not masks:
        return 0, len(fake_edges), []

    def linear_form(vec):
        # parity(c) = XOR_{i: vec bit i set} (XOR_{j: masks[i] bit j} c_j)
        coeffs = np.zeros(32, dtype=np.int8)
        for i, mask in enumerate(masks):
            if vec & (1 << i):
                for j in range(32):
                    if mask & (1 << j):
                        coeffs[j] ^= 1
        return coeffs

    pruned_edges = []
    for fe in fake_edges:
        block = func.blocks[fe["src"]]
        vec = None
        for (op, line) in block.ops:
            if "fusion.cross.mask" in line:
                vec = predicate_vector(line)
        if vec is None or vec == 0:
            continue
        coeffs = linear_form(vec)
        if coeffs.any():
            # non-constant -> both branches feasible -> cannot prune
            continue
        # constant parity 0: fake branch feasible iff expected != 0
        if (0 & 1) == fe["expected"]:
            pruned_edges.append(fe)
    return len(pruned_edges), len(fake_edges), pruned_edges


def attack_prune_oracle(func):
    """A3b: oracle upper bound — attacker somehow removes ALL fake edges,
    then runs the seeded min-cut. Gives the best-case recovery."""
    G, Gu, nodes, labels = labeled_graph(func)
    ea, eb = region_entries(func)
    if ea is None or eb is None or ea not in G or eb not in G:
        return None
    fake = llparser.collect_fake_edges(func)
    fake_set = set()
    for fe in fake:
        if fe["src"] in G and fe["fake_target"] in G:
            fake_set.add((fe["src"], fe["fake_target"]))
    G2 = G.copy()
    for s, t in fake_set:
        if G2.has_edge(s, t):
            G2.remove_edge(s, t)

    def fallback(_G):
        return spectral_partition_from_graph(_G, nodes)

    return seeded_partition(G2, nodes, ea, eb, fallback=fallback)


# ---------------------------------------------------------------- scoring

def best_assignment(part, labels):
    """Maximize agreement over the two possible label assignments.
    part: {block: 0/1}; labels: {block: 'A'/'B'}.
    Returns (score, matched_pred_labels) where matched_pred_labels maps
    block -> 'A'/'B' under the best assignment."""
    blocks = [n for n in labels if n in part]
    if not blocks:
        return 0.0, {}
    agree = sum(1 for n in blocks
                if (part[n] == 0) == (labels[n] == "A"))
    disagree = len(blocks) - agree
    if agree >= disagree:
        mapped = {n: ("A" if part[n] == 0 else "B") for n in blocks}
        return agree / len(blocks), mapped
    mapped = {n: ("B" if part[n] == 0 else "A") for n in blocks}
    return disagree / len(blocks), mapped


def csa(part, labels):
    """CFG Split Accuracy: fraction of labeled blocks in the correct side
    under the best label assignment."""
    score, _ = best_assignment(part, labels)
    return score


def ari(part, labels):
    """Adjusted Rand Index between predicted partition and ground truth."""
    blocks = sorted(n for n in labels if n in part)
    if len(blocks) < 2:
        return 1.0
    y_true = np.array([0 if labels[n] == "A" else 1 for n in blocks])
    y_pred = np.array([part[n] for n in blocks])
    # contingency table over the two assignments
    ct = np.zeros((2, 2), dtype=np.int64)
    for t, p in zip(y_true, y_pred):
        ct[t, p] += 1
    n = len(blocks)
    sum_comb = 0.0
    for i in range(2):
        for j in range(2):
            sum_comb += ct[i, j] * (ct[i, j] - 1) / 2
    a = ct.sum(axis=1)
    b = ct.sum(axis=0)
    sum_a = sum(x * (x - 1) / 2 for x in a)
    sum_b = sum(x * (x - 1) / 2 for x in b)
    expected = sum_a * sum_b / (n * (n - 1) / 2)
    max_index = (sum_a + sum_b) / 2
    if max_index == expected:
        return 1.0
    return (sum_comb - expected) / (max_index - expected)


def br_f1(part, labels):
    """Boundary Recovery F1: macro-F1 over classes A/B under the best
    assignment."""
    blocks = [n for n in labels if n in part]
    if not blocks:
        return 0.0
    _, mapped = best_assignment(part, labels)
    f1s = []
    for cls in ("A", "B"):
        tp = sum(1 for n in blocks
                 if mapped[n] == cls and labels[n] == cls)
        fp = sum(1 for n in blocks
                 if mapped[n] == cls and labels[n] != cls)
        fn = sum(1 for n in blocks
                 if mapped[n] != cls and labels[n] == cls)
        prec = tp / (tp + fp) if (tp + fp) else 0.0
        rec = tp / (tp + fn) if (tp + fn) else 0.0
        f1s.append(2 * prec * rec / (prec + rec) if (prec + rec) else 0.0)
    return float(np.mean(f1s))


def cross_edge_stats(func):
    """Ground-truth cross-region edge count and ratio (CER) on labeled CFG."""
    G, Gu, nodes, labels = labeled_graph(func)
    cross = 0
    total = 0
    for s, t in G.edges():
        total += 1
        if labels[s] != labels[t]:
            cross += 1
    return cross, (cross / total if total else 0.0)
