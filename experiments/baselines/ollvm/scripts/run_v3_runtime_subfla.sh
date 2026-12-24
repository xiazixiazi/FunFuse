#!/usr/bin/env bash
# v3 runtime for sub and fla (fresh runs in the v3 tree, same harness).
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PY="${PYTHON:-python3}"
PKGS="zlib lua libpng libxml2 tcpdump curl openssl leveldb coreutils binutils"
CORE11="csplit,factor,md5sum,nl,od,seq,sha256sum,sum,tac,tr,wc"
for p in $PKGS; do
  echo "[runtime] $p $(date +%H:%M:%S)"
  if [ "$p" = coreutils ]; then
    "$PY" "$ROOT/scripts/measure_runtime.py" --pkg "$p" --level O2 \
      --variants base,sub,fla --n 100 --warmup 10 --programs "$CORE11" \
      >> "$ROOT/results/v3_runtime_subfla.log" 2>&1 || echo "[FAIL] $p"
  else
    "$PY" "$ROOT/scripts/measure_runtime.py" --pkg "$p" --level O2 \
      --variants base,sub,fla --n 100 --warmup 10 \
      >> "$ROOT/results/v3_runtime_subfla.log" 2>&1 || echo "[FAIL] $p"
  fi
done
"$PY" "$ROOT/scripts/make_runtime_v3.py" >> "$ROOT/results/v3_runtime_subfla.log" 2>&1
echo "[RUNTIME SUBFLA DONE] $(date)" >> "$ROOT/results/v3_runtime_subfla.log"
