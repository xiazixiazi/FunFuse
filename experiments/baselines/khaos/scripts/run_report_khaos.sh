#!/usr/bin/env bash
# run_report_khaos.sh [pkg] [level] — Khaos BASELINE report: base vs khaos
#
#   .text size ratio  = .text(khaos) / .text(base)
#   runtime ratio     = t(khaos) / t(base)   (interleaved, median)
#
# Writes into results_khaos/ (the v1.0 results/ tree is untouched).
# Usage: N=20 scripts/run_report_khaos.sh zlib O2
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PKG="${1:-zlib}"
LEVEL="${2:-O2}"
N="${N:-20}"
WARMUP="${WARMUP:-5}"
PY=python3

BASE="$ROOT/work_khaos/$PKG-$LEVEL-base"
KHAOS="$ROOT/work_khaos/$PKG-$LEVEL-khaos"
[ -d "$BASE" ]  || { echo "[FAIL] base build missing: $BASE (scripts/build_pkg_khaos.sh $PKG $LEVEL base)"; exit 1; }
[ -d "$KHAOS" ] || { echo "[FAIL] khaos build missing: $KHAOS (scripts/build_pkg_khaos.sh $PKG $LEVEL khaos)"; exit 1; }

case "$PKG" in
  zlib)      EXE_REL="minigzip" ;;
  lua)       EXE_REL="src/lua" ;;
  coreutils) EXE_REL="src/ls" ;;
  binutils)  EXE_REL="binutils/objdump" ;;
  curl)      EXE_REL="src/curl" ;;
  libxml2)   EXE_REL="xmllint" ;;
  libpng)    EXE_REL="pngtest" ;;
  libpcap)   EXE_REL="libpcap.a" ;;
  tcpdump)   EXE_REL="tcpdump" ;;
  sqlite)    EXE_REL="sqlite3" ;;
  openssl)   EXE_REL="apps/openssl" ;;
  leveldb)   EXE_REL="libleveldb.a" ;;
  *)         EXE_REL="" ;;
esac

B_EXE=""; K_EXE=""
if [ -n "$EXE_REL" ]; then
  B_EXE=$(find "$BASE"  -type f -name "$(basename "$EXE_REL")" | head -1)
  K_EXE=$(find "$KHAOS" -type f -name "$(basename "$EXE_REL")" | head -1)
fi

echo "== .text / segment size measurement (base vs khaos)"
SEG_ARGS=(--pkg "$PKG" --level "$LEVEL" --variant khaos --out "$ROOT/results_khaos/segments/$PKG.$LEVEL.khaos.csv")
[ -n "$B_EXE" ] && [ -n "$K_EXE" ] && SEG_ARGS+=(--base-exe "$B_EXE" --obf-exe "$K_EXE")
SEG_ARGS+=(--objsum-base "$BASE" --objsum-obf "$KHAOS")
"$PY" "$ROOT/scripts/measure_segments.py" "${SEG_ARGS[@]}"

echo "== runtime measurement (N=$N, warmup=$WARMUP)"
mkdir -p "$ROOT/results_khaos/runtime"
RT_WORK="$ROOT/work_khaos" RT_OUTDIR="$ROOT/results_khaos/runtime" \
  "$PY" "$ROOT/scripts/measure_runtime.py" --pkg "$PKG" --level "$LEVEL" \
     --variants base,khaos --n "$N" --warmup "$WARMUP" | tail -3

echo "== fusion counts"
NFUS=$(find "$KHAOS" -name "*.o" -exec nm {} \; 2>/dev/null | grep -c "Fusion" || true)
NFIS=$(find "$KHAOS" -name "*.o" -exec nm {} \; 2>/dev/null | grep -cE " _[a-zA-Z0-9]+_" || true)
echo "  Fusion functions in khaos objects: $NFUS"

echo "== generating report"
PKG="$PKG" LEVEL="$LEVEL" N="$N" B_EXE="$B_EXE" K_EXE="$K_EXE" NFUS="$NFUS" \
  "$PY" - "$ROOT" <<'EOF'
import csv, json, os, sys, statistics
root = sys.argv[1]
pkg, level = os.environ['PKG'], os.environ['LEVEL']
n = os.environ['N']
nfus = os.environ.get('NFUS', '?')

seg = list(csv.DictReader(open(f"{root}/results_khaos/segments/{pkg}.{level}.khaos.csv")))
exe_row = next((r for r in seg if r['scope']=='exe'), None)
obj_row = next((r for r in seg if r['scope']=='objsum'), None)

rt_path = f"{root}/results_khaos/runtime/{pkg}.{level}.rawsummary.json"
rt = json.load(open(rt_path)) if os.path.exists(rt_path) else []

def fmt(x, nd=2): return f"{x:.{nd}f}" if isinstance(x,(int,float)) else str(x)

lines = []
lines.append(f"# Khaos baseline (fis + fus) effect report — {pkg} @ {level}")
lines.append("")
lines.append("## Code size (.text ratio, khaos / base)")
lines.append("")
lines.append("| scope | base | khaos | ratio |")
lines.append("|---|---|---|---|")
if exe_row:
    lines.append(f"| .text of `{os.path.basename(exe_row['name'])}` (B) | {exe_row['base_text']} | {exe_row['obf_text']} | **{fmt(float(exe_row['ratio_text']),4)}** |")
    lines.append(f"| .text+.data (B) | {int(exe_row['base_text'])+int(exe_row['base_data'])} | {int(exe_row['obf_text'])+int(exe_row['obf_data'])} | {fmt(float(exe_row['ratio_textdata']),4)} |")
    lines.append(f"| file size, unstripped (B) | {exe_row['base_file']} | {exe_row['obf_file']} | {fmt(float(exe_row['ratio_file']),4)} |")
    if exe_row.get('ratio_file_stripped'):
        lines.append(f"| **file size, stripped (B)** | {exe_row['base_file_stripped']} | {exe_row['obf_file_stripped']} | **{fmt(float(exe_row['ratio_file_stripped']),4)}** |")
if obj_row:
    lines.append(f"| .text of all .o files (B) | {obj_row['base_text']} | {obj_row['obf_text']} | **{fmt(float(obj_row['ratio_text']),4)}** |")
lines.append(f"| Fusion functions in objects | 0 | {nfus} | — |")
lines.append("")
lines.append("## Runtime (khaos / base)")
lines.append("")
lines.append("| program | base median (ms) | khaos median (ms) | ratio median | ratio mean |")
lines.append("|---|---|---|---|---|")
ratios = []
for p in rt:
    if not isinstance(p, dict) or 'program' not in p: continue
    if 'khaos' not in p or 'base' not in p: continue
    bm = p['base']['median']; km = p['khaos']['median']
    rm = p['khaos'].get('ratio_median'); ra = p['khaos'].get('ratio_mean')
    lines.append(f"| {p['program']} | {fmt(bm*1000)} | {fmt(km*1000)} | {fmt(rm,4)} | {fmt(ra,4)} |")
    if ra: ratios.append(ra)
if ratios:
    avg = statistics.mean(ratios)
    lines.append(f"| **average** | | | | **{fmt(avg,4)}** |")
lines.append("")
lines.append("## Methodology")
lines.append("")
lines.append(f"- Khaos BASELINE pipeline: clang 14 `-O2 -emit-llvm` → `opt -passes=khaos-fis` (KH_FIS_INLINE=0, pieces kept) → `opt -passes=khaos-fus` (KH_FUS_SEP=1, fuse only the fissioned pieces) → `-O0` codegen; base differs only by the passes.")
lines.append(f"- Size: `.text` = AX sections whose name starts with .text (readelf -SW); object sums via `size -A`.")
lines.append(f"- Stripped file size: llvm-strip on a temp copy of the executable, then file size.")
lines.append(f"- Runtime: {n} interleaved base/khaos runs per program after {os.environ.get('WARMUP','5')} warmup runs; median of wall time.")
lines.append("")

out = f"{root}/results_khaos/report_{pkg}_{level}_khaos.md"
os.makedirs(os.path.dirname(out), exist_ok=True)
open(out,'w').write("\n".join(lines))
print(f"report -> {out}")
EOF
