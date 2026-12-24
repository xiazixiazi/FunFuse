#!/usr/bin/env bash
# make_bcsd_builds.sh [level ...] — build the base + fused binaries used by
# the BCSD evaluation at each optimization level (default O0 O1 O2 O3).
#
# Uses the per-TU build wrapper of the coverage experiment:
#   experiments/coverage/build_pkg.sh <pkg> <level> base|fused
# producing work/<pkg>-<level>-base and work/<pkg>-<level>-fused.
#
# Environment: same as experiments/coverage/build_pkg.sh (LLVM_BIN, OPT_BIN,
# FUSE_PLUGIN, DATASET_SRC, FUNFUSE_WORK, FUNFUSE_RESULTS, JOBS).
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
COV="$ROOT/experiments/coverage"
LEVELS="${*:-O0 O1 O2 O3}"
PKGS="${PKGS:-sqlite lua coreutils binutils curl libxml2 libpng tcpdump openssl leveldb}"

for level in $LEVELS; do
  echo "########## level $level ##########"
  for p in $PKGS; do
    bash "$COV/build_pkg.sh" "$p" "$level" base  || { echo "[FAIL] base $p $level"; exit 1; }
    bash "$COV/build_pkg.sh" "$p" "$level" fused || { echo "[FAIL] fused $p $level"; exit 1; }
  done
done
echo "[done] BCSD build trees under ${FUNFUSE_WORK:-$ROOT/work}"
