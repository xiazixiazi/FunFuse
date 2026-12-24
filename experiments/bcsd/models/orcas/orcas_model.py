#!/usr/bin/env python3
"""orcas_model.py — ORCAS Dominance Enhanced Semantic Graph model.

Based on: Wang et al., "ORCAS: Obfuscation-Resilient Binary Code Similarity
Analysis using Dominance Enhanced Semantic Graph", CIKM 2025.

DESG (3 node types, 5 edge types):
  nodes: virtual basic block (attribute = block index), opcode (mnemonic),
         operand (normalized varnode token)
  edges: data (def-use / opcode-operand), effect (call/memory ordering),
         contain (basic block -> opcode), dominate, post-dominate
         (between virtual basic block nodes).

The paper extracts instructions from Ghidra P-Code. This implementation uses
radare2 (4.5.1, bundled) disassembly instead and derives operand varnodes /
def-use relations from the decoded instruction operands. Varnode normalization
follows the paper's rules: registers -> x86_<reg>, constants -> c_<hex>,
memory -> stack/ram, symbols -> s_<name>.
"""

import hashlib
import os
import re
import sys

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F

HERE = os.path.dirname(os.path.abspath(__file__))
R2 = os.environ.get("RADARE2_HOME", os.path.join(HERE, "tools", "radare2"))
if os.path.isdir(os.path.join(R2, "bin")):
    os.environ["PATH"] = os.path.join(R2, "bin") + os.pathsep + os.environ.get("PATH", "")
if os.path.isdir(os.path.join(R2, "lib")):
    os.environ["LD_LIBRARY_PATH"] = os.path.join(R2, "lib") + os.pathsep + os.environ.get("LD_LIBRARY_PATH", "")

# node types
N_BB, N_OP, N_OPD = 0, 1, 2
NUM_NODE_TYPES = 3
# edge types
E_DATA, E_EFFECT, E_CONTAIN, E_DOM, E_POSTDOM = 0, 1, 2, 3, 4
NUM_EDGE_TYPES = 5

BB_VOCAB = 1024
OP_BUCKETS = 1024
OPD_BUCKETS = 4096


def hash_token(tok, mod):
    return int.from_bytes(hashlib.md5(tok.encode("utf-8", "ignore")).digest()[:4], "little") % mod


# ---------------------------------------------------------------------------
# operand parsing / varnode normalization
# ---------------------------------------------------------------------------
_SIZE_WORDS = {"byte", "word", "dword", "qword", "tbyte", "oword",
               "xmmword", "ymmword", "zmmword", "ptr", "near", "far", "short"}

_REG_FAMILIES = {
    "rax": ["rax", "eax", "ax", "al", "ah"],
    "rbx": ["rbx", "ebx", "bx", "bl", "bh"],
    "rcx": ["rcx", "ecx", "cx", "cl", "ch"],
    "rdx": ["rdx", "edx", "dx", "dl", "dh"],
    "rsi": ["rsi", "esi", "si", "sil"],
    "rdi": ["rdi", "edi", "di", "dil"],
    "rbp": ["rbp", "ebp", "bp", "bpl"],
    "rsp": ["rsp", "esp", "sp", "spl"],
    "rip": ["rip", "eip", "ip"],
}
_REG_ALIAS = {}
for _canon, _names in _REG_FAMILIES.items():
    for _n in _names:
        _REG_ALIAS[_n] = _canon
for _i in range(8, 16):
    for _suf in ("", "d", "w", "b"):
        _REG_ALIAS[f"r{_i}{_suf}"] = f"r{_i}"
for _i in range(32):
    _REG_ALIAS[f"xmm{_i}"] = f"xmm{_i}"
    _REG_ALIAS[f"ymm{_i}"] = f"xmm{_i}"
    _REG_ALIAS[f"zmm{_i}"] = f"xmm{_i}"
for _r in ("cs", "ds", "es", "fs", "gs", "ss", "eflags", "rflags"):
    _REG_ALIAS[_r] = _r

_REG_RE = re.compile(
    r"(?<![A-Za-z0-9_])(r1[0-5][dwb]?|r[0-9][dwb]?|"
    r"[re]?[abcd]x|[abcd][lh]|[re]?[sd]i|[re]?[bs]p|(?:si|di|bp|sp)l|"
    r"e?ip|[xyz]mm\d+|eflags|rflags|cs|ds|es|fs|gs|ss)(?![A-Za-z0-9_])",
    re.IGNORECASE,
)

_IMM_RE = re.compile(r"^-?(0x[0-9a-fA-F]+|\d+)$")


def _canon_reg(r):
    rl = r.lower()
    return _REG_ALIAS.get(rl, rl)


def _find_regs(text):
    out = []
    for m in _REG_RE.finditer(text):
        r = _canon_reg(m.group(1))
        if r not in out:
            out.append(r)
    return out


def _imm_token(text):
    text = text.strip()
    if _IMM_RE.match(text):
        v = int(text, 16) if text.lower().startswith(("0x", "-0x")) else int(text, 10)
        return "c_" + hex(v)
    # symbol / relocation / label
    return "s_" + re.sub(r"[^A-Za-z0-9_.]", "_", text)[:48]


def _split_operands(rest):
    ops = []
    depth = 0
    cur = []
    for ch in rest:
        if ch == "[":
            depth += 1
        elif ch == "]":
            depth -= 1
        if ch == "," and depth == 0:
            ops.append("".join(cur).strip())
            cur = []
        else:
            cur.append(ch)
    if cur:
        ops.append("".join(cur).strip())
    return [o for o in ops if o]


def _kind_of_operand(op):
    """Return ('mem', inner) | ('reg', canon) | ('imm', token)."""
    s = op.strip()
    while True:
        parts = s.split(None, 1)
        if len(parts) == 2 and parts[0].lower() in _SIZE_WORDS:
            s = parts[1].strip()
        else:
            break
    if "[" in s and "]" in s:
        inner = s[s.index("[") + 1:s.rindex("]")]
        return "mem", inner
    m = _REG_RE.fullmatch(s)
    if m:
        return "reg", _canon_reg(m.group(1))
    if s:
        return "imm", _imm_token(s)
    return None, None


def _varnodes_of_operand(opstr, read, write):
    """Return list of dicts {token, key, read, write} for an operand.

    key: def-use key (reg:<reg> / mem:stack / mem:ram) or None for constants.
    """
    kind, val = _kind_of_operand(opstr)
    out = []
    if kind is None:
        return out
    if kind == "mem":
        inner = val
        regs = _find_regs(inner)
        is_stack = any(r in ("rsp", "rbp") for r in regs)
        mkey = "mem:stack" if is_stack else "mem:ram"
        for r in regs:
            out.append({"token": f"x86_{r}", "key": f"reg:{r}", "read": True, "write": False})
        out.append({"token": mkey, "key": mkey, "read": bool(read), "write": bool(write)})
        # constants / symbols inside the address expression
        inner_noreg = _REG_RE.sub(" ", inner)
        for tok in re.findall(r"[A-Za-z_.][A-Za-z0-9_.]*|[+\-]?\s*(?:0x[0-9a-fA-F]+|\d+)", inner_noreg):
            tok = tok.replace(" ", "")
            if not tok or tok in "+-*":
                continue
            if tok.lower() in ("rip", "rel", "reloc", "obj"):
                continue
            out.append({"token": _imm_token(tok), "key": None, "read": True, "write": False})
        return out
    if kind == "reg":
        out.append({"token": f"x86_{val}", "key": f"reg:{val}",
                    "read": bool(read), "write": bool(write)})
        return out
    out.append({"token": val, "key": None, "read": bool(read), "write": False})
    return out


# ---------------------------------------------------------------------------
# instruction-level read/write heuristics
# ---------------------------------------------------------------------------
_READ_ONLY_ALL = {"cmp", "test", "bt", "ucomiss", "ucomisd", "comiss", "comisd",
                  "push", "pushf", "pushfd", "pushfq", "pusha", "pushad"}
_CALLS = {"call", "lcall", "syscall", "int", "int3", "callq"}
_RETS = {"ret", "retn", "retq", "retf", "iret", "iretd", "iretq"}
_LEA = {"lea"}
_MOV_LIKE = {"mov", "movabs", "movzx", "movsx", "movsxd", "movss", "movsd",
             "movaps", "movups", "movapd", "movupd", "movdqa", "movdqu",
             "movq", "movd", "movbe", "movnti", "movntq", "movntdq"}
_XCHG = {"xchg"}
_MUL_DIV = {"mul", "div", "idiv"}


def _is_jump(mnem):
    return mnem.startswith("j") or mnem in ("loop", "loope", "loopne")


def _operand_rw(mnem, n_ops):
    """Return list of (read, write) per operand index."""
    rw = []
    if n_ops == 0:
        return rw
    if mnem in _READ_ONLY_ALL or _is_jump(mnem) or mnem in _CALLS or mnem in _RETS:
        return [(True, False)] * n_ops
    if mnem in _LEA:
        return [(False, True)] + [(True, False)] * (n_ops - 1)
    if mnem in _XCHG:
        return [(True, True)] * n_ops
    if mnem in _MOV_LIKE:
        return [(False, True)] + [(True, False)] * (n_ops - 1)
    if mnem.startswith("cmov"):
        return [(True, True)] + [(True, False)] * (n_ops - 1)
    if mnem in _MUL_DIV:
        return [(True, False)] * n_ops
    # default arithmetic/logic: destination read+write, sources read
    return [(True, True)] + [(True, False)] * (n_ops - 1)


# ---------------------------------------------------------------------------
# DESG construction from disassembly blocks
# ---------------------------------------------------------------------------
class _DesgBuilder:
    def __init__(self):
        self.ntype = []
        self.nattr = []
        self.esrc = []
        self.edst = []
        self.etype = []

    def add_node(self, ntype, attr):
        self.ntype.append(ntype)
        self.nattr.append(attr)
        return len(self.ntype) - 1

    def add_edge(self, src, dst, etype):
        if src == dst:
            return
        self.esrc.append(src)
        self.edst.append(dst)
        self.etype.append(etype)

    def arrays(self):
        return {
            "ntype": np.asarray(self.ntype, dtype=np.uint8),
            "nattr": np.asarray(self.nattr, dtype=np.int32),
            "esrc": np.asarray(self.esrc, dtype=np.int32),
            "edst": np.asarray(self.edst, dtype=np.int32),
            "etype": np.asarray(self.etype, dtype=np.uint8),
        }


def _dominators(n_nodes, succs, entry):
    """Return list of immediate dominators (dom tree parent), -1 for entry."""
    all_nodes = set(range(n_nodes))
    preds = [[] for _ in range(n_nodes)]
    for u in range(n_nodes):
        for v in succs[u]:
            preds[v].append(u)
    dom = [set(all_nodes) for _ in range(n_nodes)]
    dom[entry] = {entry}
    changed = True
    while changed:
        changed = False
        for b in range(n_nodes):
            if b == entry:
                continue
            new = set(all_nodes)
            for p in preds[b]:
                new &= dom[p]
            new.add(b)
            if new != dom[b]:
                dom[b] = new
                changed = True
    idom = [-1] * n_nodes
    for b in range(n_nodes):
        if b == entry or not dom[b]:
            continue
        strict = dom[b] - {b}
        if not strict:
            continue
        # closest strict dominator = the one with the largest dominator set
        idom[b] = max(strict, key=lambda d: len(dom[d]))
    return idom


def build_desg(blocks):
    """Build a DESG from radare2 agfj blocks (list of block dicts)."""
    B = _DesgBuilder()
    # basic block nodes
    bb_nodes = []
    for i in range(len(blocks)):
        bb_nodes.append(B.add_node(N_BB, min(i, BB_VOCAB - 1)))

    addr2idx = {}
    for i, blk in enumerate(blocks):
        addr2idx[blk.get("offset", blk.get("addr"))] = i

    succs = [[] for _ in blocks]
    for i, blk in enumerate(blocks):
        for key in ("jump", "fail"):
            tgt = blk.get(key)
            if tgt in addr2idx and addr2idx[tgt] not in succs[i]:
                succs[i].append(addr2idx[tgt])

    for bi, blk in enumerate(blocks):
        last_def = {}   # key -> (opcode_node, accesses_mem, is_call)
        last_call = None
        for op in blk.get("ops", []):
            opstr = op.get("opcode") or op.get("disasm") or ""
            opstr = opstr.strip()
            if not opstr:
                continue
            parts = opstr.split(None, 1)
            mnem = parts[0].lower()
            ops = _split_operands(parts[1]) if len(parts) > 1 else []
            rw = _operand_rw(mnem, len(ops))
            is_call = mnem in _CALLS
            accesses_mem = is_call or mnem in ("push", "pop", "pushf", "pushfd", "pushfq", "popf", "popfd", "popfq")

            opc = B.add_node(N_OP, hash_token(mnem, OP_BUCKETS))
            B.add_edge(bb_nodes[bi], opc, E_CONTAIN)

            read_keys, write_keys = [], []
            varnodes = []
            for oi, ostr in enumerate(ops):
                rd, wr = rw[oi]
                if wr and any(c in ostr for c in "[]"):
                    accesses_mem = True
                if rd and any(c in ostr for c in "[]"):
                    accesses_mem = True
                vns = _varnodes_of_operand(ostr, rd, wr)
                for vn in vns:
                    if vn["key"] and vn["key"].startswith("mem:"):
                        accesses_mem = True
                    varnodes.append(vn)

            # operand nodes + intra-instruction data edges
            for vn in varnodes:
                nd = B.add_node(N_OPD, hash_token(vn["token"], OPD_BUCKETS))
                if vn["write"]:
                    B.add_edge(nd, opc, E_DATA)      # target operand -> opcode
                if vn["read"]:
                    B.add_edge(opc, nd, E_DATA)      # opcode -> source operand
                if vn["key"]:
                    if vn["read"]:
                        read_keys.append(vn["key"])
                    if vn["write"]:
                        write_keys.append(vn["key"])

            if mnem in _MUL_DIV or is_call:
                # implicit register defs/uses
                for reg in ("rax", "rdx"):
                    read_keys.append(f"reg:{reg}")
                    write_keys.append(f"reg:{reg}")

            # def-use (data) and effect edges
            for rk in dict.fromkeys(read_keys):
                if rk in last_def:
                    def_node, def_mem, def_call = last_def[rk]
                    B.add_edge(opc, def_node, E_DATA)
                    if def_mem or def_call:
                        B.add_edge(opc, def_node, E_EFFECT)
            if last_call is not None and accesses_mem and not is_call:
                B.add_edge(opc, last_call, E_EFFECT)
            for wk in dict.fromkeys(write_keys):
                last_def[wk] = (opc, accesses_mem, is_call)
            if is_call:
                last_call = opc
                accesses_mem = True

    # dominator / post-dominator trees over basic blocks
    if blocks:
        idom = _dominators(len(blocks), succs, 0)
        for b in range(len(blocks)):
            if idom[b] >= 0:
                B.add_edge(bb_nodes[idom[b]], bb_nodes[b], E_DOM)
        # post-dominators: reverse CFG + virtual exit node
        exit_idx = len(blocks)
        succs_r = [[] for _ in range(len(blocks) + 1)]
        for u in range(len(blocks)):
            found = False
            for v in succs[u]:
                succs_r[v].append(u)
                found = True
            if not found:
                succs_r[exit_idx].append(u)
        idom_pd = _dominators(len(blocks) + 1, succs_r, exit_idx)
        for b in range(len(blocks)):
            p = idom_pd[b]
            if 0 <= p < len(blocks):
                B.add_edge(bb_nodes[p], bb_nodes[b], E_POSTDOM)

    return B.arrays()


# ---------------------------------------------------------------------------
# extraction via radare2
# ---------------------------------------------------------------------------
def extract_desg_functions(path, use_symbol=True):
    """Return {func_name: desg} extracted from an ELF file with radare2."""
    import r2pipe
    out = {}
    try:
        r = r2pipe.open(path, flags=["-2"])
    except Exception:  # noqa: BLE001
        return out
    try:
        r.cmd("aa")
        try:
            import json
            syms = json.loads(r.cmd("isj"))
        except Exception:  # noqa: BLE001
            syms = []
        funcs = []
        for s in syms:
            if s.get("type") == "FUNC" and not s.get("is_imported", False):
                funcs.append((s.get("name"), s.get("vaddr", s.get("paddr"))))
        if not funcs:
            try:
                import json
                afl = json.loads(r.cmd("aflj"))
                funcs = [(f.get("name"), f.get("offset")) for f in afl]
            except Exception:  # noqa: BLE001
                funcs = []
        for name, addr in funcs:
            if addr is None or not name:
                continue
            try:
                r.cmd(f"s {addr}")
                import json
                cfg = json.loads(r.cmd(f"agfj {addr}"))
                if not cfg:
                    continue
                blocks = cfg[0].get("blocks", [])
                if not blocks:
                    continue
                out[name] = build_desg(blocks)
            except Exception:  # noqa: BLE001
                continue
    except Exception:  # noqa: BLE001
        pass
    finally:
        try:
            r.quit()
        except Exception:  # noqa: BLE001
            pass
    return out


# ---------------------------------------------------------------------------
# GGNN model
# ---------------------------------------------------------------------------
class OrcasEmbedder(nn.Module):
    def __init__(self, d=128, layers=4, heads=4,
                 bb_vocab=BB_VOCAB, op_buckets=OP_BUCKETS, opd_buckets=OPD_BUCKETS):
        super().__init__()
        self.d = d
        self.layers = layers
        self.heads = heads
        self.bb_emb = nn.Embedding(bb_vocab, d)
        self.op_emb = nn.Embedding(op_buckets, d)
        self.opd_emb = nn.Embedding(opd_buckets, d)
        self.type_emb = nn.Embedding(NUM_NODE_TYPES, d)
        # message-passing linear maps: per layer, per edge type, in & out
        self.in_lin = nn.ModuleList(
            [nn.ModuleList([nn.Linear(d, d, bias=False) for _ in range(NUM_EDGE_TYPES)])
             for _ in range(layers)])
        self.out_lin = nn.ModuleList(
            [nn.ModuleList([nn.Linear(d, d, bias=False) for _ in range(NUM_EDGE_TYPES)])
             for _ in range(layers)])
        # also message from self (h_u) per layer
        self.self_lin = nn.ModuleList([nn.Linear(d, d) for _ in range(layers)])
        self.gru = nn.ModuleList([nn.GRUCell(d, d) for _ in range(layers)])
        # multi-head softmax attention pooling
        self.head_lin = nn.ModuleList([nn.Linear(d, d) for _ in range(heads)])
        self.head_norm = nn.ModuleList([nn.LayerNorm(d) for _ in range(heads)])
        self.head_beta = nn.Parameter(torch.zeros(heads))
        self.out_lin_pool = nn.Linear(heads * d, d)

    def forward(self, ntype, nattr, esrc, edst, etype, graph_ids, n_graphs):
        h = (self.bb_emb(nattr.clamp(0, self.bb_emb.num_embeddings - 1))
             * (ntype == N_BB).unsqueeze(-1)
             + self.op_emb(nattr.clamp(0, self.op_emb.num_embeddings - 1))
             * (ntype == N_OP).unsqueeze(-1)
             + self.opd_emb(nattr.clamp(0, self.opd_emb.num_embeddings - 1))
             * (ntype == N_OPD).unsqueeze(-1))
        h = h + self.type_emb(ntype)

        for l in range(self.layers):
            m = self.self_lin[l](h)
            for t in range(NUM_EDGE_TYPES):
                mask = etype == t
                if mask.any():
                    s = esrc[mask]
                    d = edst[mask]
                    m.index_add_(0, d, self.in_lin[l][t](h[s]))
                    m.index_add_(0, s, self.out_lin[l][t](h[d]))
            h = self.gru[l](m, h)

        # multi-head softmax pooling per graph
        outs = []
        for k in range(self.heads):
            x = self.head_norm[k](F.relu(self.head_lin[k](h)))
            logit = (self.head_beta[k] * x).sum(dim=-1)
            # per-graph masked softmax
            seg_max = torch.full((n_graphs,), -1e30, device=h.device)
            seg_max.scatter_reduce_(0, graph_ids, logit, reduce="amax", include_self=True)
            w = torch.exp(logit - seg_max[graph_ids])
            seg_sum = torch.zeros((n_graphs,), device=h.device)
            seg_sum.index_add_(0, graph_ids, w)
            w = w / seg_sum[graph_ids].clamp(min=1e-9)
            g = torch.zeros((n_graphs, self.d), device=h.device)
            g.index_add_(0, graph_ids, w.unsqueeze(-1) * h)
            outs.append(g)
        e = self.out_lin_pool(torch.cat(outs, dim=-1))
        return F.normalize(e, p=2, dim=-1)


def batch_graphs(graphs, device):
    """Concatenate graph dicts into one disjoint batch; returns model inputs."""
    nt, na, es, ed, et, gids = [], [], [], [], [], []
    off = 0
    for gi, g in enumerate(graphs):
        n = len(g["ntype"])
        nt.append(torch.from_numpy(g["ntype"].astype(np.int64)))
        na.append(torch.from_numpy(g["nattr"].astype(np.int64)))
        es.append(torch.from_numpy(g["esrc"].astype(np.int64)) + off)
        ed.append(torch.from_numpy(g["edst"].astype(np.int64)) + off)
        et.append(torch.from_numpy(g["etype"].astype(np.int64)))
        gids.append(torch.full((n,), gi, dtype=torch.long))
        off += n
    return (torch.cat(nt).to(device), torch.cat(na).to(device),
            torch.cat(es).to(device), torch.cat(ed).to(device),
            torch.cat(et).to(device), torch.cat(gids).to(device), len(graphs))


def extract_elf_functions(path):
    """Wrapper helper: return {func_name: desg} for an ELF binary/object."""
    funcs = extract_desg_functions(path, use_symbol=True)
    if not funcs:
        funcs = extract_desg_functions(path, use_symbol=False)
    return funcs
