#!/usr/bin/env python3
"""gen_inputs.py — deterministic benchmark inputs for the runtime overhead
measurements (and the correctness gate).

Everything is seeded so experiments are reproducible. Writes into --outdir
(default: <repo>/bench_inputs).
"""
import argparse
import gzip
import os
import random
import struct
import zlib

WORDS = ("alpha beta gamma delta epsilon zeta eta theta iota kappa "
         "lambda mu nu xi omicron pi rho sigma tau upsilon phi chi psi omega "
         "the quick brown fox jumps over lazy dog binary code size overhead "
         "function split obfuscation control flow data dependency ").split()


def gen_random_bin(path, size, seed):
    rng = random.Random(seed)
    with open(path, "wb") as f:
        remaining = size
        while remaining > 0:
            chunk = bytes(rng.getrandbits(8) for _ in range(min(1 << 20, remaining)))
            f.write(chunk)
            remaining -= len(chunk)


def gen_text(path, target_bytes, seed):
    rng = random.Random(seed)
    with open(path, "w") as f:
        written = 0
        while written < target_bytes:
            line = " ".join(rng.choice(WORDS) for _ in range(rng.randint(4, 14)))
            f.write(line)
            f.write("\n")
            written += len(line) + 1


def gen_lines(path, n_lines, seed):
    rng = random.Random(seed)
    vals = list(range(n_lines))
    rng.shuffle(vals)
    with open(path, "w") as f:
        for v in vals:
            f.write(f"{v:08d}\n")


def gen_primes(path):
    # 12 primes near 2^30 (slow enough for factor to chew on)
    primes = [1073741789, 1073741783, 1073741741, 1073741723,
              1073741719, 1073741717, 1073741689, 1073741671,
              1073741663, 1073741651, 1073741621, 1073741567]
    with open(path, "w") as f:
        f.write("\n".join(str(p) for p in primes))
        f.write("\n")


def gen_xml(path, target_bytes, seed):
    rng = random.Random(seed)
    with open(path, "w") as f:
        f.write('<?xml version="1.0"?>\n<root>\n')
        written = 0
        while written < target_bytes:
            n = rng.randint(0, 1000)
            s = " ".join(rng.choice(WORDS) for _ in range(rng.randint(2, 8)))
            line = f'  <node id="{n}" name="{s}">payload payload payload</node>\n'
            f.write(line)
            written += len(line)
        f.write("</root>\n")


def gen_png(path, size=512):
    """Minimal valid RGBA PNG, 512x512 vertical gradient (pure python)."""
    def chunk(tag, data):
        c = tag + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)

    w = h = size
    raw = b""
    for y in range(h):
        raw += b"\x00"  # filter type 0
        for x in range(w):
            v = (x * 255) // (w - 1)
            raw += bytes((v, 255 - v, (x + y) % 256, 255))
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    idat = zlib.compress(raw, 6)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", ihdr))
        f.write(chunk(b"IDAT", idat))
        f.write(chunk(b"IEND", b""))


def gen_fib_lua(path):
    with open(path, "w") as f:
        f.write("""-- fib(30) repeated: CPU-dominant, integer-only lua benchmark
local function fib(n)
  if n < 2 then return n end
  return fib(n-1) + fib(n-2)
end
local s = 0
for i = 1, 8 do s = s + fib(30) end
print(s)
""")


def gen_loop_lua(path):
    with open(path, "w") as f:
        f.write("""-- loop-heavy benchmark: table ops + arithmetic
local t = {}
for i = 1, 10000 do t[i] = i * 3 end
local s = 0
for k = 1, 300000 do
  s = s + t[(k % 10000) + 1]
  if s > 1e9 then s = s % 999983 end
end
print(s)
""")


def gen_bench_sql(path):
    with open(path, "w") as f:
        f.write("""
CREATE TABLE t(a INTEGER PRIMARY KEY, b TEXT, c REAL);
BEGIN;
WITH RECURSIVE cnt(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM cnt WHERE x < 20000)
INSERT INTO t(b, c) SELECT 'value_' || x, x * 1.5 FROM cnt;
COMMIT;
SELECT count(*), sum(c), min(a), max(a) FROM t;
CREATE INDEX idx_t_b ON t(b);
SELECT count(*) FROM t WHERE b LIKE 'value_1%';
SELECT a FROM t ORDER BY c DESC LIMIT 10;
""")


def gen_pcap(path, n_packets=8):
    """Small valid libpcap file with Ethernet/IPv4/UDP packets (for tcpdump -r)."""
    def ip_checksum(hdr):
        s = 0
        for i in range(0, len(hdr), 2):
            s += (hdr[i] << 8) + (hdr[i + 1] if i + 1 < len(hdr) else 0)
        while s >> 16:
            s = (s & 0xFFFF) + (s >> 16)
        return (~s) & 0xFFFF

    pcap = struct.pack("<IHHiIII", 0xA1B2C3D4, 2, 4, 0, 0, 65535, 1)
    eth = bytes.fromhex("001122334455") + bytes.fromhex("66778899aabb") + b"\x08\x00"
    for i in range(n_packets):
        payload = (f"funfuse benchmark packet {i}".encode())
        udp_len = 8 + len(payload)
        ip_total = 20 + udp_len
        ip_hdr = struct.pack(">BBHHHBBH4s4s", 0x45, 0, ip_total, 0x1234, 0x4000,
                             64, 17, 0, bytes([10, 0, 0, 1]), bytes([10, 0, 0, 2]))
        ip_hdr = ip_hdr[:10] + struct.pack(">H", ip_checksum(ip_hdr)) + ip_hdr[12:]
        udp_hdr = struct.pack(">HHHH", 12345 + i, 54321, udp_len, 0)
        pkt = eth + ip_hdr + udp_hdr + payload
        pcap += struct.pack("<IIII", 1700000000 + i, 0, len(pkt), len(pkt)) + pkt
    with open(path, "wb") as f:
        f.write(pcap)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    default_out = os.path.join(os.path.dirname(os.path.dirname(here)), "bench_inputs")
    ap = argparse.ArgumentParser()
    ap.add_argument("--outdir", default=default_out)
    ap.add_argument("--force", action="store_true")
    args = ap.parse_args()
    out = os.path.abspath(args.outdir)
    os.makedirs(out, exist_ok=True)

    def need(name):
        p = os.path.join(out, name)
        return p if (args.force or not os.path.exists(p)) else None

    if need("random_10M.bin"):
        gen_random_bin(os.path.join(out, "random_10M.bin"), 10 * 1024 * 1024, seed=12345)
    if need("big.txt"):
        gen_text(os.path.join(out, "big.txt"), 20 * 1024 * 1024, seed=777)
    if need("lines_200k.txt"):
        gen_lines(os.path.join(out, "lines_200k.txt"), 200_000, seed=99)
    if need("primes.txt"):
        gen_primes(os.path.join(out, "primes.txt"))
    if need("big.xml"):
        gen_xml(os.path.join(out, "big.xml"), 5 * 1024 * 1024, seed=31337)
    if need("test.png"):
        gen_png(os.path.join(out, "test.png"))
    if need("fib.lua"):
        gen_fib_lua(os.path.join(out, "fib.lua"))
    if need("loop.lua"):
        gen_loop_lua(os.path.join(out, "loop.lua"))
    if need("bench.sql"):
        gen_bench_sql(os.path.join(out, "bench.sql"))
    if need("zmtp1.pcap"):
        gen_pcap(os.path.join(out, "zmtp1.pcap"))
    if need("big.txt.gz"):
        with open(os.path.join(out, "big.txt"), "rb") as src, \
             gzip.open(os.path.join(out, "big.txt.gz"), "wb", compresslevel=6) as dst:
            dst.write(src.read())

    for name in sorted(os.listdir(out)):
        print(f"  {name}  {os.path.getsize(os.path.join(out, name))} bytes")


if __name__ == "__main__":
    main()
