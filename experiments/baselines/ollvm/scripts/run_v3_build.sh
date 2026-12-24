#!/usr/bin/env bash
# Build v3 variants (bcf with 0.3 probability, ollvm) for all 12 packages.
# tcpdump is built before libpcap so it links the base (unobfuscated) libpcap.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PKGS="zlib lua libpng libxml2 tcpdump curl sqlite openssl leveldb coreutils binutils libpcap"
for p in $PKGS; do
  for v in bcf ollvm; do
    echo "[start] $p $v $(date +%H:%M:%S)"
    "$ROOT/scripts/build_pkg.sh" "$p" O2 "$v" || { echo "[FAIL] $p $v"; exit 1; }
    echo "[ok] $p $v $(date +%H:%M:%S)"
  done
done
echo "[ALL DONE] $(date)"
