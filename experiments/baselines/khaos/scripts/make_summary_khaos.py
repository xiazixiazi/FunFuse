#!/usr/bin/env python3
"""Aggregate the Khaos baseline (fis+fus) per-package results into one table.

Metrics: .text ratio (exe + all .o), stripped ELF file size ratio, fusion
count, opt fallback count. Reads results_khaos/segments/*.khaos.csv,
work_khaos/ objects, results_khaos/logs/*.khaos.log.

Usage: make_summary_khaos.py PKG... LEVEL
"""
import csv
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PKGS = sys.argv[1:-1]
LEVEL = sys.argv[-1]


def seg(pkg):
    p = f"{ROOT}/results_khaos/segments/{pkg}.{LEVEL}.khaos.csv"
    if not os.path.exists(p):
        return None, None
    rows = list(csv.DictReader(open(p)))
    exe = next((r for r in rows if r["scope"] == "exe"), None)
    obj = next((r for r in rows if r["scope"] == "objsum"), None)
    return exe, obj


def fusion_count(pkg):
    d = f"{ROOT}/work_khaos/{pkg}-{LEVEL}-khaos"
    if not os.path.isdir(d):
        return None
    try:
        out = subprocess.run(
            f"find {d} -name '*.o' -exec nm {{}} \\; 2>/dev/null | grep -c 'Fusion'",
            shell=True, capture_output=True, text=True, timeout=300)
        return int(out.stdout.strip() or 0)
    except Exception:
        return None


def fallbacks(pkg):
    p = f"{ROOT}/results_khaos/logs/{pkg}.{LEVEL}.khaos.log"
    if not os.path.exists(p):
        return None
    txt = open(p, errors="ignore").read()
    return (txt.count("OPT-FALLBACK"), txt.count("OPT-TIMEOUT"))


def f(x, nd=4):
    return f"{float(x):.{nd}f}" if x not in (None, "") else "—"


print(f"# Khaos baseline（fis + fus）多包汇总 — {LEVEL} 级（half，不含 sqlite）")
print("")
print("| 包 | .text 比 (exe) | .text 比 (.o 合计) | strip 后文件大小比 | 融合对数 | 回退/超时 |")
print("|---|---|---|---|---|---|")
for pkg in PKGS:
    exe, obj = seg(pkg)
    if exe is None:
        print(f"| {pkg} | — | — | — | — | — |")
        continue
    nf = fusion_count(pkg)
    fb = fallbacks(pkg)
    fb_s = f"{fb[0]}/{fb[1]}" if fb else "—"
    print(f"| {pkg} | **{f(exe.get('ratio_text'))}** | {f(obj['ratio_text']) if obj else '—'} "
          f"| **{f(exe.get('ratio_file_stripped'))}** | {'—' if nf is None else nf} | {fb_s} |")
print("")
print("## 说明")
print("")
print(f"- 流水线：clang 14 `-{LEVEL} -emit-llvm` → `khaos-fis`（KH_FIS_INLINE=0）→ `khaos-fus`（KH_FUS_SEP=1）→ `-O0` 代码生成；base 仅差 pass。")
print("- .text 比 = khaos 变体 .text / base .text（readelf -SW，AX 且名以 .text 开头的节；.o 合计用 size -A）。")
print("- strip 后文件大小比 = 对两份可执行文件用 llvm-strip 后的大小之比。")
print("- 回退/超时 = khaos 构建中 pass 崩溃/超时、按未混淆代码交付的 TU 数（results_khaos/logs/）。")
