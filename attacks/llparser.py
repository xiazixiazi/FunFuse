"""Minimal LLVM IR text parser for the function-fusion experiment.

Parses fused .ll output produced by fusion_pass_exp.so and extracted pair
modules. Extracts per function:
  - basic blocks and CFG edges (br / condbr / switch / indirectbr)
  - instruction stream per block (opcode + operands, names preserved)
  - data objects: arguments, allocas, globals
  - data accesses per block (loads/stores through resolved pointers,
    direct operand uses of args/globals)
  - ground-truth block origin labels (A/B/NEW) from _func1/_func2 suffixes
  - opaque-predicate fake edges (fusion.cross pattern) and the GF(2)
    linear form of each predicate (for the prune attacker)
"""

import re
from collections import defaultdict

FUNC_RE = re.compile(r"^define\s+.*?@([\w.\-$]+)\s*\(")
LABEL_RE = re.compile(r"^([\w.\-$]+):\s*(?:;.*)?$")
TERM_BR = re.compile(r"^br\s+label\s+%([\w.\-$]+)")
TERM_CONDBR = re.compile(r"^br\s+i1\s+([^,]+),\s*label\s+%([\w.\-$]+),\s*label\s+%([\w.\-$]+)")
TERM_SWITCH = re.compile(r"^switch\s+[^,]+,\s*label\s+%([\w.\-$]+)\s*\[")
SWITCH_CASE = re.compile(r",\s*label\s+%([\w.\-$]+)")
TERM_RET = re.compile(r"^ret\b")
TERM_UNREACH = re.compile(r"^unreachable\b")
TERM_INDIRECT = re.compile(r"^indirectbr\b.*\[")
INSTR_RE = re.compile(r"^(?:%\S+\s*=\s*)?(\w+)\b")

ALLOCA_RE = re.compile(r"^%\S+\s*=\s*alloca\s+([^,]+)")
NAME_RE = re.compile(r"%([\w.\-$]+)")
GLOBAL_RE = re.compile(r"@([\w.\-$]+)")

def bitcast_src(line):
    pre = line.split(" to ")[0]
    names = NAME_RE.findall(pre)
    return names[-1] if names else None


def gep_src(line):
    parts = line.split(",", 1)
    if len(parts) < 2:
        return None
    m = NAME_RE.search(parts[1])
    return m.group(1) if m else None

PRED_MASK_RE = re.compile(r"^%(\S+)\s*=\s*and\s+i2\s+(-?\d+),\s*%(\S+)\s*$")
PRED_POP_RE = re.compile(r"^%(\S+)\s*=\s*call\s+i2\s+@llvm\.ctpop\.i2\(i2\s+%(\S+)\)")
PRED_PARITY_RE = re.compile(r"^%(\S+)\s*=\s*and\s+i2\s+%(\S+),\s+1")
PRED_CMP_RE = re.compile(r"^%(\S+)\s*=\s*icmp\s+ne\s+i2\s+%(\S+),\s+(-?\d+)")
PRED_BR_RE = re.compile(r"^br\s+i1\s+%(\S+),\s*label\s+%([\w.\-$]+),\s*label\s+%([\w.\-$]+)")


def mem_ptr_operand(line, op):
    """Extract the pointer operand name of a load/store line.
    line: stripped instruction text (no trailing metadata assumed removed).
    """
    core = re.sub(r",\s*(align\s+\d+|!.*)$", "", line.rstrip())
    if op == "store":
        parts = core.rsplit(",", 1)
        if len(parts) < 2:
            return None
        ptr_part = parts[1]
    else:  # load: %x = load <ty>, <ty>* %ptr
        parts = core.rsplit(",", 1)
        if len(parts) < 2:
            return None
        ptr_part = parts[1]
    m = NAME_RE.search(ptr_part)
    return m.group(1) if m else None


def strip_line_comments(line):
    """Remove ; comments but keep string constants intact (approximation:
    only strip ; at start of line or preceded by whitespace)."""
    if ";" in line:
        # find ; outside of "..." strings
        out = []
        in_str = False
        for ch in line:
            if ch == '"':
                in_str = not in_str
            if ch == ";" and not in_str:
                break
            out.append(ch)
        return "".join(out)
    return line


class Block:
    def __init__(self, name):
        self.name = name
        self.lines = []          # stripped instruction lines (full text)
        self.ops = []            # (opcode, full_line)
        self.terminator = None   # (kind, targets)
        self.label = "NEW"       # A / B / NEW

    @property
    def label(self):
        return self._label

    @label.setter
    def label(self, v):
        self._label = v

    def assign_origin(self):
        if "_func1" in self.name:
            self._label = "A"
        elif "_func2" in self.name:
            self._label = "B"
        else:
            self._label = "NEW"


class Function:
    def __init__(self, name):
        self.name = name
        self.blocks = {}
        self.order = []
        self.args = []           # arg names (%)

    def add_block(self, b):
        self.blocks[b.name] = b
        self.order.append(b.name)


def parse_ir(text):
    """Parse IR text into a dict name -> Function."""
    funcs = {}
    cur = None       # current Function
    cur_block = None # current Block
    pending = None   # accumulated multi-line construct
    lines = text.split("\n")

    i = 0
    while i < len(lines):
        raw = lines[i]
        line = strip_line_comments(raw).strip()
        i += 1

        m = FUNC_RE.match(line)
        if m:
            name = m.group(1)
            cur = Function(name)
            funcs[name] = cur
            cur_block = None
            # collect argument names from the define line
            arg_part = line.split("(", 1)
            if len(arg_part) > 1:
                argstr = arg_part[1].split(")", 1)[0]
                for a in NAME_RE.findall(argstr):
                    cur.args.append(a)
            continue

        if cur is None:
            continue

        # skip attributes group / metadata at module level handled by not being in function

        if line.startswith("}"):
            cur = None
            cur_block = None
            continue

        # function attributes on continuation lines (e.g. #0) - skip
        if cur_block is None and (line.startswith("#") or line.startswith("attributes")):
            continue

        m = LABEL_RE.match(line)
        if m:
            bname = m.group(1)
            b = Block(bname)
            b.assign_origin()
            cur.add_block(b)
            cur_block = b
            continue

        if cur_block is None:
            continue

        if not line:
            continue

        # instruction or terminator
        if TERM_RET.match(line) or TERM_UNREACH.match(line):
            cur_block.terminator = ("ret" if TERM_RET.match(line) else "unreachable", [])
            continue

        m = TERM_CONDBR.match(line)
        if m:
            cur_block.terminator = ("condbr", [m.group(2), m.group(3)])
            cur_block.lines.append(line)
            cur_block.ops.append(("br", line))
            continue

        m = TERM_BR.match(line)
        if m:
            cur_block.terminator = ("br", [m.group(1)])
            cur_block.lines.append(line)
            cur_block.ops.append(("br", line))
            continue

        m = TERM_SWITCH.match(line)
        if m:
            targets = [m.group(1)]
            # consume until closing ] (possibly multi-line)
            while "]" not in line:
                if i >= len(lines):
                    break
                line += " " + strip_line_comments(lines[i]).strip()
                i += 1
            targets += SWITCH_CASE.findall(line)
            cur_block.terminator = ("switch", targets)
            cur_block.lines.append(line)
            cur_block.ops.append(("switch", line))
            continue

        m = TERM_INDIRECT.match(line)
        if m:
            targets = []
            while "]" not in line:
                if i >= len(lines):
                    break
                line += " " + strip_line_comments(lines[i]).strip()
                i += 1
            for t in SWITCH_CASE.findall(line):
                targets.append(t)
            cur_block.terminator = ("indirectbr", targets)
            cur_block.lines.append(line)
            cur_block.ops.append(("indirectbr", line))
            continue

        # ordinary instruction; may span lines if it contains unbalanced [ or {
        while line.count("[") > line.count("]") or line.count("{") > line.count("}"):
            if i >= len(lines):
                break
            line += " " + strip_line_comments(lines[i]).strip()
            i += 1
        m = INSTR_RE.match(line)
        op = m.group(1) if m else "?"
        cur_block.lines.append(line)
        cur_block.ops.append((op, line))

    return funcs


def build_cfg(func):
    """Return (nodes, edges) for a function. nodes: list of block names.
    edges: list of (src, dst)."""
    nodes = list(func.order)
    edges = []
    for name in nodes:
        b = func.blocks[name]
        if b.terminator:
            for t in b.terminator[1]:
                edges.append((name, t))
    return nodes, edges


def find_fusion_function(funcs, a=None, b=None):
    """Find the fused function by name pattern <a>_vs_<b>_fusion."""
    for name, f in funcs.items():
        if name.endswith("_fusion"):
            if a is None or (a in name and b in name):
                return f
    # fallback: the function containing _func1 blocks
    for name, f in funcs.items():
        for bname in f.order:
            if "_func1" in bname:
                return f
    return None


class DataObjects:
    """Resolve data objects and per-block accesses in a fused function."""

    def __init__(self, func):
        self.func = func
        self.allocas = {}          # %name -> alloca line (type str)
        self.pointer_allocas = set()  # allocas of pointer type (reg2mem slots)
        self.globals = set()
        self.defs = {}             # %name -> (opcode, line) for named instructions
        self.slot_stores = defaultdict(list)  # slot %name -> list of stored value %names
        self._resolve_cache = {}

        for bname in func.order:
            b = func.blocks[bname]
            for (op, line) in b.ops:
                m = ALLOCA_RE.match(line)
                if m:
                    aname = NAME_RE.search(line).group(1)
                    self.allocas[aname] = line
                    if m.group(1).strip().endswith("*"):
                        self.pointer_allocas.add(aname)
                    continue
                if line.startswith("store "):
                    slot = mem_ptr_operand(line, "store")
                    if slot and slot in self.allocas:
                        core = re.sub(r",\s*(align\s+\d+|!.*)$", "", line.rstrip())
                        pre = core.split(",", 1)[0]
                        # only pointer-typed stores fill a pointer slot
                        ty = pre.split("store", 1)[1].strip().split()
                        ty = " ".join(ty[:-1])
                        vals = NAME_RE.findall(pre)
                        if vals and ty.endswith("*"):
                            self.slot_stores[slot].append(vals[0])
                mdef = re.match(r"^%(\S+)\s*=", line)
                if mdef:
                    self.defs[mdef.group(1)] = (op, line)
                for g in GLOBAL_RE.findall(line):
                    self.globals.add(g)

    def is_reg2mem_slot(self, name):
        return ".reg2mem" in name or ".reload" in name

    def resolve(self, valname, _depth=0):
        """Resolve a %name or @name to a canonical data object id."""
        if valname in self._resolve_cache:
            return self._resolve_cache[valname]
        if _depth > 16:
            return None
        res = self._resolve_uncached(valname, _depth)
        self._resolve_cache[valname] = res
        return res

    def _resolve_uncached(self, valname, depth):
        if valname.startswith("@"):
            return ("global", valname[1:])
        if valname.startswith("%"):
            valname = valname[1:]
        if valname in self.allocas:
            return ("alloca", valname)
        if valname in func_args(self.func):
            return ("arg", valname)
        if valname not in self.defs:
            return None
        op, line = self.defs[valname]
        if op == "bitcast":
            src = bitcast_src(line)
            if src:
                return self.resolve("%" + src, depth + 1)
        elif op == "getelementptr":
            src = gep_src(line)
            if src:
                return self.resolve("%" + src, depth + 1)
        elif op == "load":
            src = mem_ptr_operand(line, "load")
            if src:
                # loading a pointer from a slot: follow the unique stored value
                stores = self.slot_stores.get(src, [])
                if len(stores) == 1:
                    return self.resolve("%" + stores[0], depth + 1)
                # otherwise the pointer operand is itself an SSA pointer value
                if src in self.allocas or src in self.defs:
                    return self.resolve("%" + src, depth + 1)
        elif op in ("ptrtoint", "inttoptr", "zext", "sext", "trunc"):
            # first % operand is the source (excluding the def name)
            srcs = NAME_RE.findall(line)
            if len(srcs) >= 2:
                return self.resolve("%" + srcs[1], depth + 1)
        return None

    def object_id(self, key):
        if key is None:
            return None
        kind, name = key
        if kind == "alloca" and self.is_reg2mem_slot(name):
            return None
        return "%s:%s" % (kind, name)

    def block_accesses(self, block_name, exclude_new=True):
        """Set of object ids accessed by this block."""
        b = self.func.blocks[block_name]
        acc = set()
        for (op, line) in b.ops:
            if op in ("store", "load"):
                ptr = mem_ptr_operand(line, op)
                if ptr:
                    obj = self.resolve("%" + ptr)
                    oid = self.object_id(obj)
                    if oid:
                        acc.add(oid)
                if op == "store":
                    # the stored value may itself be an argument (read access)
                    core = re.sub(r",\s*(align\s+\d+|!.*)$", "", line.rstrip())
                    pre = core.split(",", 1)[0]
                    vals = NAME_RE.findall(pre)
                    if vals:
                        obj = self.resolve("%" + vals[0])
                        oid = self.object_id(obj)
                        if oid:
                            acc.add(oid)
                continue
            if op in ("alloca", "bitcast", "getelementptr", "br", "switch", "ret", "unreachable", "call"):
                if op == "call":
                    # args of calls may reference data objects
                    for a in NAME_RE.findall(line)[1:]:
                        obj = self.resolve("%" + a)
                        oid = self.object_id(obj)
                        if oid:
                            acc.add(oid)
                continue
            # other instructions: direct operand uses of args/globals/allocas
            for a in NAME_RE.findall(line):
                obj = self.resolve("%" + a)
                oid = self.object_id(obj)
                if oid:
                    acc.add(oid)
        return acc


def func_args(func):
    return set(func.args)


def collect_fake_edges(func):
    """Detect fake cross edges via the fusion.cross predicate pattern.

    Returns list of (src_block, fake_target, real_target).
    Also returns the parity linear form info for each predicate.
    """
    # build name -> instruction map
    named = {}
    for bname in func.order:
        b = func.blocks[bname]
        for (op, line) in b.ops:
            m = NAME_RE.search(line)
            if m:
                named[m.group(1)] = line

    # syndrome definition: %fusion.ctrl.syn* = or i2 %prev, %shift  (chain)
    # find final syndrome value used by predicates: pattern and i2 C, %syn
    fake_edges = []
    for bname in func.order:
        b = func.blocks[bname]
        for (op, line) in b.ops:
            if "fusion.cross.take_fake" in line:
                m = PRED_CMP_RE.match(line)
                if not m:
                    continue
                cmpname = m.group(1)
                parityname = m.group(2)
                expected = int(m.group(3))
                # find the condbr using cmpname
                brname = None
                fake_t = real_t = None
                for (op2, line2) in b.ops:
                    if op2 == "br":
                        m2 = PRED_BR_RE.match(line2)
                        if m2 and m2.group(1) == cmpname:
                            fake_t = m2.group(2)
                            real_t = m2.group(3)
                fake_edges.append({
                    "src": bname,
                    "fake_target": fake_t,
                    "real_target": real_t,
                    "expected": expected,
                })
    return fake_edges


def parse_file(path):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        return parse_ir(f.read())
