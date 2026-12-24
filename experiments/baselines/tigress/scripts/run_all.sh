#!/bin/bash
# Tigress per-run runtime campaign (fills 运行中位数/几何均值 for the paper table).
# 8 packages: OLD campaign trees (same binaries as the .text/BinDiff columns of
# section_comparison_v2.md) + the workloads from that campaign's ds_measure_all.sh.
# coreutils: CURRENT campaign trees (tigress_test_10_package) x 62 reconstructed
# per-tool workloads (old harness lost; see coreutils_perrun_runner.py).
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="$HERE/../data/runs"
OLD="${TIGRESS_OLD:?set TIGRESS_OLD to the obfuscated build-tree directory}"
RUNS=100
PY=python3

run_pkg() { # pkg cmd
  local pkg="$1"; shift
  local cmd="$*"
  "$PY" "$HERE/ds_runtime_runs.py" \
      --pkg "$pkg" \
      --trees "$OLD/$pkg;$OLD/${pkg}_obf_flatten;$OLD/${pkg}_obf_opaque;$OLD/${pkg}_obf_flatten_opaque" \
      --cmd "$cmd" --runs "$RUNS" --out "$OUT" || echo "FAIL $pkg"
}

run_pkg zlib-1.3 "./minigzip -c /tmp/ds_bench.txt"
run_pkg lua-5.4.0 "./src/lua -e 'for i=1,200000 do end'"
run_pkg tcpdump-4.99.5 "./tcpdump -r /tmp/tcp_test.pcap -c 2"
run_pkg libpng-1.6.39 "./pngtest /tmp/test.png"
run_pkg libxml2-2.9.12 "./xmllint --noout /tmp/test.xml"
run_pkg curl-8.15.0 "./src/curl -s file:///etc/hostname -o /dev/null"
run_pkg openssl-1.1.1 "./apps/openssl dgst -sha256 /tmp/test.xml"
run_pkg binutils-2.30 "./binutils/objdump -d /bin/true"

"$PY" "$HERE/coreutils_perrun_runner.py" --runs "$RUNS" --out "$OUT/coreutils" \
    || echo "FAIL coreutils"
echo CAMPAIGN_DONE
