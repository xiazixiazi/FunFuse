#!/usr/bin/env bash
# run_coverage.sh [pkg...] — reproduce the fusion-coverage / data-sharing data.
#
# For every benchmark package:
#   1. build the base (unfused) variant at -O2 bitcode -> -O0 codegen
#   2. build the fused variant the same way, with the fusion pass run as the
#      last IR-level  transformation and FUSION_COVERAGE_STATS=1 /
#      FUSION_COVERAGE_DETAIL=1 so the pass prints per-TU statistics
#   3. aggregate the per-TU logs into coverage/, reduction/, return/ CSVs
# Finally write a cross-package summary CSV/Markdown.
#
# Usage:
#   bash experiments/coverage/run_coverage.sh                 # all 10 packages
#   bash experiments/coverage/run_coverage.sh curl lua        # subset
#
# Environment: see README.md / build_pkg.sh (LLVM_BIN, OPT_BIN, FUSE_PLUGIN,
# DATASET_SRC, FUNFUSE_WORK, FUNFUSE_RESULTS, JOBS, FUNFUSE_WORKERS).

set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
PKGS="${*:-sqlite lua coreutils binutils curl libxml2 libpng tcpdump openssl leveldb}"
LEVEL="${LEVEL:-O2}"
OUT="${FUNFUSE_RESULTS:-$ROOT/results/coverage}"
FORCE="${FORCE:-}"

export FUNFUSE_RESULTS="$OUT"

# tcpdump links against the static libpcap built into $WORK/install
if [[ " $PKGS " == *" tcpdump "* ]]; then
  if [ ! -f "$OUT/.done/libpcap.$LEVEL.base.done" ] || [ -n "$FORCE" ]; then
    bash "$HERE/build_pkg.sh" libpcap "$LEVEL" base $FORCE || exit 1
  fi
fi

for p in $PKGS; do
  echo "================ $p ================"
  PKG_OUT="$OUT/$p"
  mkdir -p "$PKG_OUT"

  # 1. base reference
  bash "$HERE/build_pkg.sh" "$p" "$LEVEL" base $FORCE || { echo "[FAIL] base $p"; exit 1; }

  # 2. fused variant with per-TU coverage statistics
  FUSION_COVERAGE_STATS=1 FUSION_COVERAGE_DETAIL=1 \
    bash "$HERE/build_pkg.sh" "$p" "$LEVEL" fused $FORCE || { echo "[FAIL] fused $p"; exit 1; }

  # 3. aggregate per-TU logs
  LOGSRC="$OUT/logs/tu.$p.$LEVEL.fused"
  if [ ! -d "$LOGSRC" ]; then
    echo "[FAIL] no per-TU logs at $LOGSRC"
    exit 1
  fi
  python3 "$HERE/aggregate_fusion_stats.py" --log "$LOGSRC" --outdir "$PKG_OUT" \
    || { echo "[FAIL] aggregate $p"; exit 1; }
done

python3 "$HERE/summarize_coverage.py" --root "$OUT" --packages $PKGS
