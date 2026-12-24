#!/usr/bin/env python3
"""
BinDiff similarity for dataset packages: orig vs obfuscated artifacts
(stripped ELFs), plus an own-function similarity computed over the functions
Tigress actually obfuscated (names from the generated obfuscated sources,
addresses from nm on the unstripped orig artifact).

Results: exp_result_<pkg>/bindiff.csv + bindiff_stats.json
"""

import os
import re
import csv
import glob
import json
import shutil
import sqlite3
import argparse
import subprocess
import statistics
from concurrent.futures import ProcessPoolExecutor, as_completed

IDA_PATH = os.environ.get("IDA_PATH") or shutil.which("idat64") or "/opt/idapro-8.2/idat64"
BINDIFF_PATH = os.environ.get("BINDIFF_PATH", "/usr/bin/bindiff")
IDA_TIMEOUT = 900
BINDIFF_TIMEOUT = 300

BASE = os.environ.get("TIGRESS_BASE", os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
VARIANTS = ["flatten", "opaque", "flatten_opaque", "split"]

PKG_ARTIFACTS = {
    "zlib-1.3": ["minigzip"],
    "lua-5.4.0": ["src/lua"],
    "sqlite-src-3530400": ["sqlite3"],
    "tcpdump-4.99.5": ["tcpdump"],
    "libpng-1.6.39": [".libs/libpng16.so.16.39.0"],
    "libpcap-1.10.5": ["libpcap.so.1.10.5"],
    "libxml2-2.9.12": [".libs/xmllint"],
    "curl-8.15.0": ["src/.libs/curl"],
    "openssl-1.1.1": ["apps/openssl", "libcrypto.so.1.1"],
    "binutils-2.30": ["binutils/objdump", "binutils/nm-new"],
    "coreutils-8.30": ["src/ls", "src/md5sum"],
}


def make_stripped(src, dst):
    if os.path.isfile(dst):
        return
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)
    subprocess.run(["strip", dst], check=True)


def create_binexport(stripped_elf, work_dir):
    name = os.path.basename(stripped_elf)
    export_path = os.path.join(work_dir, name + ".BinExport")
    if os.path.isfile(export_path) and os.path.getsize(export_path) > 0:
        return export_path
    local_bin = os.path.join(work_dir, name)
    shutil.copy2(stripped_elf, local_bin)
    cmd = [IDA_PATH, "-OBinExportAutoAction:BinExportBinary",
           f"-OBinExportModule:{export_path}", "-A", local_bin]
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=IDA_TIMEOUT,
                           cwd=work_dir)
    except subprocess.TimeoutExpired:
        raise RuntimeError(f"IDA timeout {name}")
    if p.returncode != 0 or not os.path.isfile(export_path):
        cands = glob.glob(os.path.join(work_dir, name + "*.BinExport"))
        if cands:
            export_path = cands[0]
        else:
            raise RuntimeError(f"IDA failed {name}")
    return export_path


def bindiff_similarity(pe, se, work_dir):
    pn = os.path.splitext(os.path.basename(pe))[0]
    sn = os.path.splitext(os.path.basename(se))[0]
    db = os.path.join(work_dir, f"{pn}_vs_{sn}.BinDiff")
    if not os.path.isfile(db):
        cmd = [BINDIFF_PATH, "--primary", pe, "--secondary", se,
               "--output_dir", work_dir]
        try:
            p = subprocess.run(cmd, capture_output=True, text=True, timeout=BINDIFF_TIMEOUT)
        except subprocess.TimeoutExpired:
            raise RuntimeError("bindiff timeout")
        m = re.search(r"Similarity:\s*([0-9.]+)%\s*\(Confidence:\s*([0-9.]+)%\)", p.stdout or "")
        if m:
            sim, conf = float(m.group(1)) / 100.0, float(m.group(2)) / 100.0
        elif os.path.isfile(db):
            sim, conf = read_db_similarity(db)
        else:
            raise RuntimeError(f"bindiff failed: {(p.stderr or '')[-150:]}")
    else:
        sim, conf = read_db_similarity(db)
    return sim, conf


def read_db_similarity(db_path):
    conn = sqlite3.connect(db_path)
    try:
        cur = conn.cursor()
        cur.execute("select similarity, confidence from metadata;")
        sim, conf = cur.fetchone()
        return float(sim), float(conf)
    finally:
        conn.close()


def obf_function_names(pkg, variant):
    """Function names Tigress obfuscated, from the generated sources."""
    names = set()
    tree = os.path.join(BASE, f"{pkg}_obf_{variant}")
    if not os.path.isdir(tree):
        return names
    for root, dirs, files in os.walk(tree):
        for f in files:
            if f.endswith(".c") and ".pro.c" not in f:
                try:
                    with open(os.path.join(root, f), errors="ignore") as fh:
                        for line in fh:
                            m = re.match(r"/\* BEGIN FUNCTION-DEF (\w+) ", line)
                            if m and not m.group(1).startswith("_"):
                                names.add(m.group(1))
                except OSError:
                    pass
    return names


def orig_addrs(pkg, artifact, names):
    out = subprocess.run(["nm", os.path.join(BASE, pkg, artifact)],
                         capture_output=True, text=True)
    addrs = {}
    for line in out.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[1].lower() in ("t", "w") and parts[2] in names:
            try:
                addrs[int(parts[0], 16)] = parts[2]
            except ValueError:
                pass
    return addrs


def func_similarity(pkg, artifact, variant, db_path):
    names = obf_function_names(pkg, variant)
    if not names:
        return None
    addrs = orig_addrs(pkg, artifact, names)
    if not addrs:
        return None
    conn = sqlite3.connect(db_path)
    try:
        cur = conn.cursor()
        ph = ",".join("?" * len(addrs))
        cur.execute(f"select address1,address2,similarity from function where address1 in ({ph})",
                    list(addrs.keys()))
        rows = cur.fetchall()
    finally:
        conn.close()
    matched = [r[2] for r in rows if r[1] is not None and r[1] != 0]
    return {"n_total": len(addrs), "n_matched": len(matched),
            "match_rate": len(matched) / len(addrs) if addrs else 0.0,
            "own_similarity": statistics.mean(matched) if matched else 0.0}


def process_pair(pkg, artifact, variant):
    work = os.path.join(BASE, f"exp_result_{pkg}", "bindiff_work", f"{artifact.replace('/', '_')}_{variant}")
    os.makedirs(work, exist_ok=True)
    orig = os.path.join(BASE, pkg, artifact)
    obf = os.path.join(BASE, f"{pkg}_obf_{variant}", artifact)
    if not (os.path.isfile(orig) and os.path.isfile(obf)):
        raise RuntimeError(f"missing artifact {pkg}/{variant}/{artifact}")
    o_strip = os.path.join(BASE, f"exp_result_{pkg}", "stripped", "orig",
                           f"{pkg}_{os.path.basename(artifact)}.strip")
    b_strip = os.path.join(BASE, f"exp_result_{pkg}", "stripped", variant,
                           f"{os.path.basename(artifact)}.strip")
    make_stripped(orig, o_strip)
    make_stripped(obf, b_strip)
    oe = create_binexport(o_strip, work)
    be = create_binexport(b_strip, work)
    sim, conf = bindiff_similarity(oe, be, work)
    db = os.path.join(work, f"{os.path.splitext(os.path.basename(oe))[0]}_vs_"
                             f"{os.path.splitext(os.path.basename(be))[0]}.BinDiff")
    fs = func_similarity(pkg, artifact, variant, db) if os.path.isfile(db) else None
    for f in glob.glob(os.path.join(work, "*.i64")) + glob.glob(os.path.join(work, "*.id0")) + \
             glob.glob(os.path.join(work, "*.id1")) + glob.glob(os.path.join(work, "*.nam")) + \
             glob.glob(os.path.join(work, "*.til")):
        try:
            os.remove(f)
        except OSError:
            pass
    return {"pkg": pkg, "artifact": artifact, "variant": variant,
            "similarity": sim, "confidence": conf,
            "n_total": fs["n_total"] if fs else None,
            "n_matched": fs["n_matched"] if fs else None,
            "match_rate": fs["match_rate"] if fs else None,
            "own_similarity": fs["own_similarity"] if fs else None}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pkgs", default=None, help="comma-separated pkgs")
    parser.add_argument("--workers", type=int, default=4)
    args = parser.parse_args()

    pkgs = [p.strip() for p in args.pkgs.split(",")] if args.pkgs else list(PKG_ARTIFACTS)
    tasks = [(p, a, v) for p in pkgs for a in PKG_ARTIFACTS.get(p, []) for v in VARIANTS]
    results = []
    failed = []

    with ProcessPoolExecutor(max_workers=args.workers) as ex:
        futs = {ex.submit(process_pair, p, a, v): (p, a, v) for (p, a, v) in tasks}
        done = 0
        for fut in as_completed(futs):
            p, a, v = futs[fut]
            try:
                r = fut.result()
                results.append(r)
                done += 1
                print(f"[{done}/{len(tasks)}] {p}/{v}/{a}: sim={r['similarity']:.4f} "
                      f"own={r['own_similarity']}", flush=True)
            except Exception as e:
                failed.append((p, a, v, str(e)))
                done += 1
                print(f"[{done}/{len(tasks)}] FAIL {p}/{v}/{a}: {e}", flush=True)

    for p, a, v, err in list(failed):
        try:
            r = process_pair(p, a, v)
            results.append(r)
            failed.remove((p, a, v, err))
            print(f"retry ok {p}/{v}/{a}", flush=True)
        except Exception as e:
            print(f"retry failed {p}/{v}/{a}: {e}", flush=True)

    by_pkg = {}
    for r in results:
        by_pkg.setdefault(r["pkg"], []).append(r)
    for pkg, rows in by_pkg.items():
        out_dir = os.path.join(BASE, f"exp_result_{pkg}")
        os.makedirs(out_dir, exist_ok=True)
        with open(os.path.join(out_dir, "bindiff.csv"), "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=["pkg", "artifact", "variant", "similarity",
                                              "confidence", "n_total", "n_matched",
                                              "match_rate", "own_similarity"])
            w.writeheader()
            w.writerows(rows)
    print("done", len(results), "failed", len(failed))


if __name__ == "__main__":
    main()
