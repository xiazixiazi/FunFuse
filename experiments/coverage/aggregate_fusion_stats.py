#!/usr/bin/env python3
"""aggregate_fusion_stats.py — aggregate FunFuse coverage & reduction stats.

Parses the per-TU pass logs produced with FUSION_COVERAGE_DETAIL=1 (and
optionally FUSION_COVERAGE_STATS=1):

  [func-fusion-cov]  per-function status/reason/indirect_users
  [func-fusion-pair] per-pair args/locals/shared/trampoline metrics
  [func-fusion-stats] per-TU instruction totals (optional)

Input: a directory of per-TU .log files (or a single log file) produced by
experiments/coverage/build_pkg.sh (variant=fused).

Outputs (under --outdir):
  coverage/coverage_per_tu.csv
  coverage/coverage_totals.csv
  coverage/coverage_summary.md
  reduction/arg_local_per_pair.csv
  reduction/reduction_summary.md
  return/return_unification.csv
  return/return_unification_summary.md

Coverage accounting:
  defined functions = non-declaration cov lines + 2 * ok pairs + 2 * failed pairs
  (eligible functions appear either in a pair line or in an "unused" cov line).
"""

import argparse
import collections
import csv
import os
import re
import sys

COV_RE = re.compile(
    r"\[func-fusion-cov\] module=(\S+) fn=(\S+) instr=(\d+) "
    r"status=(\S+) reason=(\S+) indirect_users=(\d+)")
PAIR_RE = re.compile(
    r"\[func-fusion-pair\] module=(\S+) ok=(\d+) "
    r"a=(\S+) a_args=(\d+) a_locals=(\d+) a_indirect=(\d+) "
    r"a_vararg=(\d+) a_tramp=(\d+) "
    r"b=(\S+) b_args=(\d+) b_locals=(\d+) b_indirect=(\d+) "
    r"b_vararg=(\d+) b_tramp=(\d+) "
    r"fused_args=(\d+) fused_locals=(\d+) shared=(\d+)"
    r"(?: ret=(\S+))? ctrl=1")
STATS_RE = re.compile(
    r"\[func-fusion-stats\] module=(\S+) total=(\d+) .*?"
    r"instr_total=(\d+) instr_excluded=(\d+) instr_fused=(\d+)")

COV_STATUSES = ["decl", "vararg_excl", "oversized", "excluded_name",
                "excluded_tu", "already_fused", "unused"]
VARARG_REASONS = ["vararg_nonlocal", "vararg_escaped", "vararg_disabled"]


def empty_bucket():
    return {
        "cov": collections.Counter(),
        "vararg_reason": collections.Counter(),
        "pairs_ok": 0, "pairs_failed": 0,
        "fused": 0, "fused_tramp": 0,
        "indirect_funcs": 0, "indirect_fused": 0, "indirect_unfused": 0,
        "instr_total": 0, "instr_fused": 0,
        "pairs": [],
        "ret": collections.Counter(),
        "defined": 0,
    }


def parse_file(log_path, buckets):
    with open(log_path, errors="replace") as f:
        for line in f:
            m = PAIR_RE.search(line)
            if m:
                g = m.groups()
                mod = g[0]
                ok = int(g[1])
                b = buckets[mod]
                rec = {
                    "module": mod, "ok": ok,
                    "a": g[2], "a_args": int(g[3]), "a_locals": int(g[4]),
                    "a_indirect": int(g[5]), "a_vararg": int(g[6]),
                    "a_tramp": int(g[7]),
                    "b": g[8], "b_args": int(g[9]), "b_locals": int(g[10]),
                    "b_indirect": int(g[11]), "b_vararg": int(g[12]),
                    "b_tramp": int(g[13]),
                    "fused_args": int(g[14]), "fused_locals": int(g[15]),
                    "shared": int(g[16]),
                    "ret": (g[17] if len(g) > 17 and g[17] else "unknown"),
                }
                b["pairs"].append(rec)
                if ok:
                    b["pairs_ok"] += 1
                    b["fused"] += 2
                    b["fused_tramp"] += rec["a_tramp"] + rec["b_tramp"]
                    b["ret"][rec["ret"]] += 1
                else:
                    b["pairs_failed"] += 1
                continue
            m = STATS_RE.search(line)
            if m:
                mod = m.group(1)
                b = buckets[mod]
                b["instr_total"] = int(m.group(3))
                b["instr_fused"] = int(m.group(5))
                continue
            m = COV_RE.search(line)
            if m:
                mod, fn, instr, status, reason, ind = m.groups()
                b = buckets[mod]
                b["cov"][status] += 1
                if status == "vararg_excl":
                    b["vararg_reason"][reason] += 1
                if status != "decl":
                    if int(ind) > 0:
                        b["indirect_funcs"] += 1
                        if status == "unused":
                            b["indirect_unfused"] += 1
                if status == "decl":
                    pass
                continue
    return buckets


def parse(log_path):
    buckets = collections.defaultdict(empty_bucket)
    if os.path.isdir(log_path):
        for name in sorted(os.listdir(log_path)):
            if name.endswith(".log"):
                parse_file(os.path.join(log_path, name), buckets)
    else:
        parse_file(log_path, buckets)
    return buckets


def finalize(b):
    # defined = non-declare cov lines + fused + failed-pair functions
    nondecl = sum(v for k, v in b["cov"].items() if k != "decl")
    b["defined"] = nondecl + b["fused"] + 2 * b["pairs_failed"]
    # indirect functions that were fused (from pair lines)
    for p in b["pairs"]:
        if p["ok"] and p["a_indirect"] > 0:
            b["indirect_fused"] += 1
        if p["ok"] and p["b_indirect"] > 0:
            b["indirect_fused"] += 1
    # indirect_funcs currently counts only non-fused (cov-line) functions
    b["indirect_funcs"] += b["indirect_fused"]
    return b


def pct(a, b):
    return f"{100.0 * a / b:.2f}%" if b else "n/a"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--log", required=True)
    ap.add_argument("--outdir", required=True)
    args = ap.parse_args()

    buckets = parse(args.log)
    if not buckets:
        print("[FAIL] no [func-fusion-cov]/[func-fusion-pair] lines found in",
              args.log)
        sys.exit(1)
    for b in buckets.values():
        finalize(b)

    cov_dir = os.path.join(args.outdir, "coverage")
    red_dir = os.path.join(args.outdir, "reduction")
    os.makedirs(cov_dir, exist_ok=True)
    os.makedirs(red_dir, exist_ok=True)

    cols = (["module", "defined", "fused", "fused_tramp", "fused_no_tramp",
             "pairs_ok", "pairs_failed", "unused",
             "vararg_nonlocal", "vararg_escaped", "vararg_disabled",
             "oversized", "excluded_name", "excluded_tu", "already_fused",
             "decl", "indirect_funcs", "indirect_fused", "indirect_unfused",
             "instr_total", "instr_fused", "func_cov_pct", "instr_cov_pct"])
    per_tu = []
    totals = empty_bucket()
    for mod, b in sorted(buckets.items()):
        row = {
            "module": mod, "defined": b["defined"],
            "fused": b["fused"], "fused_tramp": b["fused_tramp"],
            "fused_no_tramp": b["fused"] - b["fused_tramp"],
            "pairs_ok": b["pairs_ok"], "pairs_failed": b["pairs_failed"],
            "unused": b["cov"]["unused"],
            "vararg_nonlocal": b["vararg_reason"].get("vararg_nonlocal", 0),
            "vararg_escaped": b["vararg_reason"].get("vararg_escaped", 0),
            "vararg_disabled": b["vararg_reason"].get("vararg_disabled", 0),
            "oversized": b["cov"]["oversized"],
            "excluded_name": b["cov"]["excluded_name"],
            "excluded_tu": b["cov"]["excluded_tu"],
            "already_fused": b["cov"]["already_fused"],
            "decl": b["cov"]["decl"],
            "indirect_funcs": b["indirect_funcs"],
            "indirect_fused": b["indirect_fused"],
            "indirect_unfused": b["indirect_unfused"],
            "instr_total": b["instr_total"], "instr_fused": b["instr_fused"],
        }
        row["func_cov_pct"] = round(100.0 * b["fused"] / b["defined"], 4) if b["defined"] else 0
        row["instr_cov_pct"] = round(100.0 * b["instr_fused"] / b["instr_total"], 4) if b["instr_total"] else 0
        per_tu.append(row)
        # accumulate totals
        for k in ("defined", "fused", "fused_tramp", "pairs_ok",
                  "pairs_failed", "indirect_funcs", "indirect_fused",
                  "indirect_unfused", "instr_total", "instr_fused"):
            totals[k] += b[k]
        totals["cov"].update(b["cov"])
        totals["vararg_reason"].update(b["vararg_reason"])
        totals["ret"].update(b["ret"])
        totals["pairs"].extend(b["pairs"])
    totals["fused_no_tramp"] = totals["fused"] - totals["fused_tramp"]

    with open(os.path.join(cov_dir, "coverage_per_tu.csv"), "w",
              newline="") as f:
        w = csv.DictWriter(f, fieldnames=cols)
        w.writeheader()
        for row in per_tu:
            w.writerow(row)
    total_row = {k: totals[k] for k in cols if k in totals}
    total_row["module"] = "TOTAL"
    total_row["unused"] = totals["cov"]["unused"]
    total_row["vararg_nonlocal"] = totals["vararg_reason"].get("vararg_nonlocal", 0)
    total_row["vararg_escaped"] = totals["vararg_reason"].get("vararg_escaped", 0)
    total_row["vararg_disabled"] = totals["vararg_reason"].get("vararg_disabled", 0)
    total_row["oversized"] = totals["cov"]["oversized"]
    total_row["excluded_name"] = totals["cov"]["excluded_name"]
    total_row["excluded_tu"] = totals["cov"]["excluded_tu"]
    total_row["already_fused"] = totals["cov"]["already_fused"]
    total_row["decl"] = totals["cov"]["decl"]
    total_row["fused_no_tramp"] = totals["fused"] - totals["fused_tramp"]
    total_row["func_cov_pct"] = round(100.0 * totals["fused"] / totals["defined"], 4) if totals["defined"] else 0
    total_row["instr_cov_pct"] = round(100.0 * totals["instr_fused"] / totals["instr_total"], 4) if totals["instr_total"] else 0
    with open(os.path.join(cov_dir, "coverage_totals.csv"), "w",
              newline="") as f:
        w = csv.DictWriter(f, fieldnames=cols)
        w.writeheader()
        w.writerow(total_row)

    # ---------------- coverage summary ----------------
    not_fused = (totals["defined"] - totals["fused"])
    lines = []
    pkgname = os.path.basename(os.path.abspath(args.outdir))
    lines.append(f"# FuncFuse coverage summary ({pkgname})\n")
    lines.append(f"- TUs: {len(buckets)}")
    lines.append(f"- defined functions: {totals['defined']}")
    lines.append(f"- fused functions: {totals['fused']} "
                 f"({pct(totals['fused'], totals['defined'])} of defined)")
    lines.append(f"  - of which kept a trampoline (external/escaped): "
                 f"{totals['fused_tramp']}")
    lines.append(f"- not fused: {not_fused}\n")
    lines.append("## Not-fused functions by reason\n")
    lines.append("| reason | count |")
    lines.append("|---|---|")
    reason_rows = [
        ("declaration / intrinsic (not a defined function)", totals["cov"]["decl"]),
        ("variadic, non-local (needs trampoline)", totals["vararg_reason"].get("vararg_nonlocal", 0)),
        ("variadic, address-taken/escaped", totals["vararg_reason"].get("vararg_escaped", 0)),
        ("variadic, disabled by FUSION_ALLOW_VARARG=0", totals["vararg_reason"].get("vararg_disabled", 0)),
        ("oversized (> fusion-max-func-instructions)", totals["cov"]["oversized"]),
        ("excluded by name", totals["cov"]["excluded_name"]),
        ("excluded TU", totals["cov"]["excluded_tu"]),
        ("already fused (refused)", totals["cov"]["already_fused"]),
        ("odd one out of random pairing (unused)", totals["cov"]["unused"]),
        ("fusion failed", 2 * totals["pairs_failed"]),
    ]
    for name, n in reason_rows:
        lines.append(f"| {name} | {n} |")
    lines.append("")
    lines.append("## Indirect references / function pointers\n")
    lines.append(f"- defined functions with indirect (non-direct-call) users: "
                 f"{totals['indirect_funcs']}")
    lines.append(f"  - fused (kept as trampoline): {totals['indirect_fused']}")
    lines.append(f"  - not fused: {totals['indirect_funcs'] - totals['indirect_fused']}")
    lines.append("")
    lines.append("## Instruction-weighted coverage\n")
    lines.append(f"- instructions total: {totals['instr_total']}")
    lines.append(f"- instructions in fused pairs: {totals['instr_fused']} "
                 f"({pct(totals['instr_fused'], totals['instr_total'])})")
    with open(os.path.join(cov_dir, "coverage_summary.md"), "w") as f:
        f.write("\n".join(lines) + "\n")

    # ---------------- return-type unification ----------------
    ret_dir = os.path.join(args.outdir, "return")
    os.makedirs(ret_dir, exist_ok=True)
    ret_keys = ["same", "void_one", "int", "ptr", "fp", "struct", "unknown"]
    with open(os.path.join(ret_dir, "return_unification.csv"), "w",
              newline="") as f:
        cols3 = ["pkg", "pairs_ok", "needs_unification"] + ret_keys +                 ["unification_pct"]
        w = csv.DictWriter(f, fieldnames=cols3)
        w.writeheader()
        total_pairs = max(1, totals["pairs_ok"])
        row = {"pkg": pkgname, "pairs_ok": totals["pairs_ok"],
               "needs_unification": totals["pairs_ok"] - totals["ret"]["same"]}
        for k in ret_keys:
            row[k] = totals["ret"].get(k, 0)
        row["unification_pct"] = round(100.0 * row["needs_unification"] / total_pairs, 4)
        w.writerow(row)
    rl2 = []
    rl2.append(f"# FuncFuse return-type unification summary ({pkgname})\n")
    rl2.append(f"- fused pairs: {totals['pairs_ok']}")
    rl2.append(f"- pairs requiring return-type unification: "
               f"{totals['pairs_ok'] - totals['ret']['same']} "
               f"({pct(totals['pairs_ok'] - totals['ret']['same'], totals['pairs_ok'])})")
    rl2.append("")
    rl2.append("| category | count | meaning |")
    rl2.append("|---|---|---|")
    meanings = {
        "same": "返回类型完全相同", "void_one": "一方 void、一方非 void",
        "int": "整数位宽不同（统一到较宽）", "ptr": "指针类型不同（取第一个）",
        "fp": "浮点位宽不同（统一到 double/float）",
        "struct": "其它类型，包装为 {T1,T2} 结构体（needsExtraction）",
        "unknown": "旧日志（无 ret 字段）",
    }
    for k in ret_keys:
        rl2.append(f"| {k} | {totals['ret'].get(k, 0)} | {meanings[k]} |")
    with open(os.path.join(ret_dir, "return_unification_summary.md"), "w") as f:
        f.write("\n".join(rl2) + "\n")

    # ---------------- reduction ----------------
    pairs = [p for p in totals["pairs"] if p["ok"]]
    with open(os.path.join(red_dir, "arg_local_per_pair.csv"), "w",
              newline="") as f:
        cols2 = ["module", "a", "b", "a_args", "b_args", "fused_args",
                 "args_saved", "a_locals", "b_locals", "fused_locals",
                 "locals_saved", "shared", "vararg", "a_tramp", "b_tramp"]
        w = csv.DictWriter(f, fieldnames=cols2)
        w.writeheader()
        for p in pairs:
            args_before = p["a_args"] + p["b_args"]
            locals_before = p["a_locals"] + p["b_locals"]
            w.writerow({
                "module": p["module"], "a": p["a"], "b": p["b"],
                "a_args": p["a_args"], "b_args": p["b_args"],
                "fused_args": p["fused_args"],
                "args_saved": args_before - p["fused_args"],
                "a_locals": p["a_locals"], "b_locals": p["b_locals"],
                "fused_locals": p["fused_locals"],
                "locals_saved": locals_before - p["fused_locals"],
                "shared": p["shared"],
                "vararg": max(p["a_vararg"], p["b_vararg"]),
                "a_tramp": p["a_tramp"], "b_tramp": p["b_tramp"],
            })

    args_before = sum(p["a_args"] + p["b_args"] for p in pairs)
    args_after = sum(p["fused_args"] for p in pairs)
    locals_before = sum(p["a_locals"] + p["b_locals"] for p in pairs)
    locals_after = sum(p["fused_locals"] for p in pairs)
    shared = sum(p["shared"] for p in pairs)
    vararg_pairs = sum(1 for p in pairs if p["a_vararg"] or p["b_vararg"])
    rl = []
    rl.append(f"# FuncFuse argument / local-variable reduction ({pkgname})\n")
    rl.append(f"- fused pairs: {len(pairs)}")
    rl.append(f"- variadic pairs: {vararg_pairs}\n")
    rl.append("## Arguments (excluding the added ctrl_state parameter)\n")
    rl.append(f"- original parameters (sum over pairs): {args_before}")
    rl.append(f"- merged parameters in fused functions: {args_after}")
    rl.append(f"- saved: {args_before - args_after} "
              f"({pct(args_before - args_after, args_before)})")
    rl.append(f"- ctrl_state overhead: +1 per fused function = {len(pairs)} "
              f"parameters total\n")
    rl.append("## Local variables (static-sized allocas, excl. reg2mem/shared)\n")
    rl.append(f"- original locals (sum over pairs): {locals_before}")
    rl.append(f"- locals in fused functions: {locals_after}")
    rl.append(f"- saved: {locals_before - locals_after} "
              f"({pct(locals_before - locals_after, locals_before)})")
    rl.append(f"- shared stack-slot pairs (ShareCompatibleLocals): {shared}")
    with open(os.path.join(red_dir, "reduction_summary.md"), "w") as f:
        f.write("\n".join(rl) + "\n")

    print(f"[done] {len(buckets)} TUs, defined={totals['defined']}, "
          f"fused={totals['fused']} ({pct(totals['fused'], totals['defined'])}), "
          f"not_fused={not_fused}; args {args_before}->{args_after}, "
          f"locals {locals_before}->{locals_after}")


if __name__ == "__main__":
    main()
