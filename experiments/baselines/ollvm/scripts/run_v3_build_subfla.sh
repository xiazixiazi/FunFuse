#!/usr/bin/env bash
# Build sub + fla variants in the v3 tree (passes unchanged by the BCF fix,
# but binaries are built locally so all v3 measurements are self-contained).
# Runtime packages only (libpcap has no runtime program; sqlite skipped).
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# tcpdump FIRST so it links the base libpcap from work/install
PKGS="tcpdump zlib lua libpng libxml2 curl openssl leveldb coreutils binutils"
for p in $PKGS; do
  for v in sub fla; do
    echo "[start] $p $v $(date +%H:%M:%S)"
    "$ROOT/scripts/build_pkg.sh" "$p" O2 "$v" || { echo "[FAIL] $p $v"; exit 1; }
    echo "[ok] $p $v $(date +%H:%M:%S)"
  done
done
echo "[ALL SUBFLA DONE] $(date)"
