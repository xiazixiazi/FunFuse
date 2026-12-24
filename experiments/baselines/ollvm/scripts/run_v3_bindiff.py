#!/usr/bin/env python3
"""BinDiff whole-ELF similarity for the v3 (bcf prob=0.3) builds.

For each package:
  - base BinExport is produced from the ALREADY EXISTING base.i64 of the
    original experiment (results/bindiff/<pkg>/base.i64) — read-only.
  - the new v3 bcf/ollvm executables are stripped and analyzed headlessly
    with IDA Pro 8.2, exported with BinExport, and diffed against base.

Outputs (inside the v3 folder):
  bindiff/<pkg>/{base,bcf,ollvm}.{i64,BinExport,export.log}
  bindiff/<pkg>/base_vs_<variant>.BinDiff + .official.txt
  data/bindiff_similarity_v3.csv      (one row per pkg x variant)
  bindiff/bins/<pkg>/<variant>/<exe>  (stripped inputs)

Usage: python3 scripts/run_v3_bindiff.py [--pkg PKG] [--jobs N]
"""
import argparse
import concurrent.futures
import csv
import os
import re
import shutil
import subprocess
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, ".."))
EXPERIMENT = os.path.abspath(os.path.join(ROOT, ".."))
OLD_BINDIFF = os.environ.get("OLD_BINDIFF", os.path.join(ROOT, "prev_bindiff"))
IDAT = os.environ.get("IDAT") or shutil.which("idat64") or "/opt/idapro-8.2/idat64"
BINDIFF = os.environ.get("BINDIFF", "/usr/bin/bindiff")

BINS = os.path.join(ROOT, "bindiff", "bins")
OUT = os.path.join(ROOT, "bindiff")
DONE = os.path.join(OUT, ".done")
DATA = os.path.join(ROOT, "data")

PACKAGES = ["zlib", "lua", "libpng", "libxml2", "tcpdump", "curl",
            "sqlite", "openssl", "leveldb", "coreutils", "binutils",
            "libpcap"]
VARIANTS = ["sub", "fla", "bcf", "ollvm"]

# pkg: exe basename, relative path inside work/<pkg>-O2-<variant>/, timeout
EXES = {
    "zlib": ("minigzip", "zlib-1.3/minigzip", 600),
    "lua": ("lua", "lua-5.4.0/src/lua", 600),
    "libpng": ("pngtest", "libpng-1.6.39/pngtest", 600),
    "libxml2": ("xmllint", "libxml2-2.9.12/xmllint", 600),
    "tcpdump": ("tcpdump", "tcpdump-4.99.5/tcpdump", 900),
    "curl": ("curl", "curl-8.15.0/src/curl", 900),
    "sqlite": ("sqlite3", "sqlite-src-3530400/sqlite3", 900),
    "openssl": ("openssl", "openssl-1.1.1/apps/openssl", 1800),
    "leveldb": ("leveldb-driver", "leveldb-driver", 600),
    "coreutils": ("ls", "coreutils-8.30/src/ls", 900),
    "binutils": ("objdump", "binutils-2.30/b/binutils/objdump", 1800),
    "libpcap": ("rpcapd", "libpcap-1.10.5/rpcapd/rpcapd", 600),
}

SIM_RE = re.compile(r"Similarity:\s*([0-9.]+)%\s*\(Confidence:\s*([0-9.]+)%\)")
MAT_RE = re.compile(r"matched:\s*(\d+)\s+of\s+(\d+)/(\d+)")


def run(cmd, timeout, log):
    with open(log, "a") as f:
        f.write("$ " + " ".join(cmd) + "\n")
        try:
            r = subprocess.run(cmd, capture_output=True, text=True,
                               timeout=timeout)
            f.write((r.stdout or "")[-2000:] + (r.stderr or "")[-2000:] +
                    f"\nrc={r.returncode}\n")
            return r.returncode, r.stdout
        except subprocess.TimeoutExpired:
            f.write("TIMEOUT\n")
            return 124, ""


def prepare_bin(pkg, variant):
    exe, rel, _timeout = EXES[pkg]
    src = os.path.join(ROOT, "work", f"{pkg}-O2-{variant}", rel)
    if not os.path.exists(src):
        print(f"FAIL {pkg}/{variant}: missing {src}")
        return None
    dstdir = os.path.join(BINS, pkg, variant)
    os.makedirs(dstdir, exist_ok=True)
    dst = os.path.join(dstdir, exe)
    subprocess.run(["cp", "-f", src, dst], check=True)
    subprocess.run(["strip", "--strip-all", dst], check=True)
    return dst


def export_base(pkg):
    exe, _rel, timeout = EXES[pkg]
    pdir = os.path.join(OUT, pkg)
    os.makedirs(pdir, exist_ok=True)
    binexport = os.path.join(pdir, "base.BinExport")
    if os.path.exists(binexport):
        return True
    src_db = os.path.join(OLD_BINDIFF, pkg, "base.i64")
    if not os.path.exists(src_db):
        # no saved base database: analyze the base executable from the build tree
        exe, rel, tmo = EXES[pkg]
        base_src = os.path.join(ROOT, "work", f"{pkg}-O2-base", rel)
        if not os.path.exists(base_src):
            print(f"FAIL {pkg}: no base.i64 at {src_db} and no base binary at {base_src}")
            return False
        os.makedirs(pdir, exist_ok=True)
        os.makedirs(os.path.dirname(src_db), exist_ok=True)
        tmp_bin = os.path.join(pdir, "base.bin")
        subprocess.run(["cp", "-f", base_src, tmp_bin], check=True)
        subprocess.run(["strip", "--strip-all", tmp_bin], check=True)
        log = os.path.join(pdir, "base.analyze.log")
        rc, _ = run([IDAT, "-A", "-B", f"-o{src_db}", tmp_bin], timeout, log)
        if rc != 0 or not os.path.exists(src_db):
            print(f"FAIL {pkg}: base analyze rc={rc}")
            return False
    log = os.path.join(pdir, "base.export.log")
    rc, _ = run([IDAT, "-A", "-OBinExportAutoAction:BinExportBinary",
                 f"-OBinExportModule:{binexport}", src_db], timeout, log)
    if rc != 0 or not os.path.exists(binexport):
        print(f"FAIL {pkg}: base export rc={rc}")
        return False
    return True


def export_variant(pkg, variant):
    exe, _rel, timeout = EXES[pkg]
    bin_path = os.path.join(BINS, pkg, variant, exe)
    pdir = os.path.join(OUT, pkg)
    db = os.path.join(pdir, f"{variant}.i64")
    binexport = os.path.join(pdir, f"{variant}.BinExport")
    if os.path.exists(binexport):
        return True
    log = os.path.join(pdir, f"{variant}.export.log")
    if not os.path.exists(db):
        rc, _ = run([IDAT, "-A", "-B", f"-o{db}", bin_path], timeout, log)
        if rc != 0 or not os.path.exists(db):
            print(f"FAIL analyze {pkg}/{variant} rc={rc}")
            return False
    rc, _ = run([IDAT, "-A", "-OBinExportAutoAction:BinExportBinary",
                 f"-OBinExportModule:{binexport}", db], timeout, log)
    if rc != 0 or not os.path.exists(binexport):
        print(f"FAIL export {pkg}/{variant} rc={rc}")
        return False
    return True


def diff(pkg, variant):
    pdir = os.path.join(OUT, pkg)
    primary = os.path.join(pdir, "base.BinExport")
    secondary = os.path.join(pdir, f"{variant}.BinExport")
    txt = os.path.join(pdir, f"base_vs_{variant}.official.txt")
    mark = os.path.join(DONE, f"{pkg}.{variant}.diff.done")
    if os.path.exists(mark) and os.path.exists(txt):
        return True
    try:
        r = subprocess.run([BINDIFF, f"--primary={primary}",
                            f"--secondary={secondary}",
                            f"--output_dir={pdir}"],
                           capture_output=True, text=True, timeout=1800)
    except subprocess.TimeoutExpired:
        print(f"FAIL diff {pkg}/{variant} TIMEOUT")
        return False
    open(txt, "w").write(r.stdout + r.stderr)
    if r.returncode != 0 or not SIM_RE.search(r.stdout):
        print(f"FAIL diff {pkg}/{variant} rc={r.returncode}")
        return False
    m = SIM_RE.search(r.stdout)
    open(mark, "w").write(f"similarity={m.group(1)} confidence={m.group(2)}\n")
    return True


def process_pkg(pkg):
    t0 = time.time()
    ok = export_base(pkg)
    for v in VARIANTS:
        if prepare_bin(pkg, v):
            ok = export_variant(pkg, v) and ok
        else:
            ok = False
    for v in VARIANTS:
        ok = diff(pkg, v) and ok
    print(f"[{pkg}] {'ok' if ok else 'FAIL'} in {time.time()-t0:.0f}s")
    return pkg, ok


def collect():
    rows = []
    for pkg in PACKAGES:
        for v in VARIANTS:
            txt = os.path.join(OUT, pkg, f"base_vs_{v}.official.txt")
            sim = conf = nm = np_ = ns = ""
            if os.path.exists(txt):
                content = open(txt).read()
                sm = SIM_RE.search(content)
                mm = MAT_RE.search(content)
                if sm:
                    sim = round(float(sm.group(1)), 4)
                    conf = round(float(sm.group(2)), 4)
                if mm:
                    nm, np_, ns = mm.group(1), mm.group(2), mm.group(3)
            rows.append([pkg, v, sim, conf, nm, np_, ns])
    os.makedirs(DATA, exist_ok=True)
    path = os.path.join(DATA, "bindiff_similarity_v3.csv")
    with open(path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["pkg", "variant", "official_similarity_pct",
                    "official_confidence_pct", "n_matched",
                    "n_primary_funcs", "n_secondary_funcs"])
        w.writerows(rows)
    print(f"wrote {path}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pkg", default="")
    ap.add_argument("--jobs", type=int, default=3)
    args = ap.parse_args()
    pkgs = [args.pkg] if args.pkg else PACKAGES
    os.makedirs(DONE, exist_ok=True)
    os.makedirs(BINS, exist_ok=True)
    if len(pkgs) == 1:
        process_pkg(pkgs[0])
    else:
        with concurrent.futures.ProcessPoolExecutor(max_workers=args.jobs) as ex:
            list(ex.map(process_pkg, pkgs))
    collect()


if __name__ == "__main__":
    main()
