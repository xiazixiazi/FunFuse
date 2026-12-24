#!/bin/bash
# Run size-only measurements (+ one-shot output identity checks) for all dataset packages
cd "$(dirname "$0")/.."
M="python3 scripts/ds_measure.py --size-only"

# ---- test data for workloads ----
cp tcpdump-4.99.5/tests/02-sunrise-sunset-esp.pcap /tmp/tcp_test.pcap 2>/dev/null
yes "tigress obfuscation size benchmark line" | head -c 1048576 > /tmp/ds_bench.txt
cp libpng-1.6.39/contrib/pngsuite/basn0g01.png /tmp/test.png 2>/dev/null
cat > /tmp/test.xml <<'EOF'
<?xml version="1.0"?>
<root><item id="1">alpha</item><item id="2">beta</item><item id="3">gamma</item></root>
EOF

# libpcap bench binaries (dynamic, rpath to each tree's .so)
for t in libpcap-1.10.5 libpcap-1.10.5_obf_flatten libpcap-1.10.5_obf_opaque libpcap-1.10.5_obf_flatten_opaque; do
  if [ -f $t/libpcap.so.1.10.5 ]; then
    ln -sf libpcap.so.1.10.5 $t/libpcap.so.1 2>/dev/null
    gcc -O2 -I$t scripts/bench_pcap.c $t/libpcap.so.1.10.5 -Wl,-rpath,$(pwd)/$t -o $t/bench_pcap.out
  fi
done

$M --pkg zlib-1.3 --artifacts "libz.so.1.3,minigzip" --cmd "./minigzip -c /tmp/ds_bench.txt"
$M --pkg lua-5.4.0 --artifacts "src/lua,src/liblua.a" --cmd "./src/lua -e 'for i=1,200000 do end'"
$M --pkg sqlite-src-3530400 --artifacts "sqlite3" --cmd "./sqlite3 :memory: \"WITH RECURSIVE x(a) AS (SELECT 1 UNION ALL SELECT a+1 FROM x WHERE a<5000) SELECT sum(a) FROM x;\""
$M --pkg tcpdump-4.99.5 --artifacts "tcpdump" --cmd "./tcpdump -r /tmp/tcp_test.pcap -c 2"
$M --pkg libpng-1.6.39 --artifacts ".libs/pngtest" --cmd "./pngtest /tmp/test.png"
$M --pkg libpcap-1.10.5 --artifacts "libpcap.so.1.10.5,bench_pcap.out" --cmd "./bench_pcap.out"
$M --pkg libxml2-2.9.12 --artifacts "xmllint" --cmd "./xmllint --noout /tmp/test.xml"
$M --pkg curl-8.15.0 --artifacts "src/.libs/curl" --cmd "./src/curl -s file:///etc/hostname -o /dev/null"
$M --pkg openssl-1.1.1 --artifacts "apps/openssl,libcrypto.so.1.1" --cmd "./apps/openssl dgst -sha256 /tmp/test.xml"
$M --pkg binutils-2.30 --artifacts "binutils/objdump,binutils/nm-new" --cmd "./binutils/objdump -d /bin/true"
$M --pkg coreutils-8.30 --artifacts "src/ls,src/md5sum" --cmd "./src/ls -l /etc/hostname"

echo MEASURE_ALL_DONE
