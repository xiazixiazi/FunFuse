#!/usr/bin/env bash
# v3 runtime: interleaved base/bcf/ollvm, N=100, same workloads as v1/v2.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PY="${PYTHON:-python3}"
PKGS="zlib lua libpng libxml2 tcpdump curl openssl leveldb coreutils binutils"
CORE11="csplit,factor,md5sum,nl,od,seq,sha256sum,sum,tac,tr,wc"
for p in $PKGS; do
  echo "[runtime] $p $(date +%H:%M:%S)"
  if [ "$p" = coreutils ]; then
    "$PY" "$ROOT/scripts/measure_runtime.py" --pkg "$p" --level O2 \
      --variants base,bcf,ollvm --n 100 --warmup 10 --programs "$CORE11" \
      >> "$ROOT/results/v3_runtime.log" 2>&1 || echo "[FAIL] $p"
  else
    "$PY" "$ROOT/scripts/measure_runtime.py" --pkg "$p" --level O2 \
      --variants base,bcf,ollvm --n 100 --warmup 10 \
      >> "$ROOT/results/v3_runtime.log" 2>&1 || echo "[FAIL] $p"
  fi
done
"$PY" "$ROOT/scripts/recover_runtime_summary.py" >> "$ROOT/results/v3_runtime.log" 2>&1
echo "[RUNTIME DONE] $(date)" >> "$ROOT/results/v3_runtime.log"
