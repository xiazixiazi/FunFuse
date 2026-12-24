#!/usr/bin/env bash
# run_bcsd_all.sh [level ...] — end-to-end BCSD evaluation driver.
#
# For each optimization level: extract embeddings for all (or selected)
# models on base + fused binaries, then compute MRR / Recall@1 for pools
# 32 and 1000.
#
# Environment:
#   MODELS   models to run (default: all 8)
#   JOBS     parallel extraction workers (default 1; model wrappers use GPU)
#   PYTHON   python interpreter (default: python3)
#   plus the model/tool variables described in README.md
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
LEVELS="${*:-O0 O1 O2 O3}"
PY="${PYTHON:-python3}"
MODELS="${MODELS:-all}"

for level in $LEVELS; do
  echo "================ BCSD level $level ================"
  "$PY" "$HERE/extract_embeddings.py" --model "$MODELS" --levels "$level" \
        --jobs "${JOBS:-1}" || exit 1
  "$PY" "$HERE/evaluate_retrieval.py" --model "$MODELS" --levels "$level" \
        || exit 1
done
