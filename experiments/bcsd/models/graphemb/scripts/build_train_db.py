#!/usr/bin/env python3
"""build_train_db.py — build the function-graph database for GraphEmb training.

Extracts CFG + per-basic-block instruction strings from ELF object files with
the official RadareFunctionAnalyzer and stores them into a sqlite database
(functions + lstm_cfg tables, the schema expected by
binary_similarity/PairFactory.py), then optionally creates the train /
validation / test splits and the epoch pair tables with DataSplitter.

Usage:
  python3 scripts/build_train_db.py --db /tmp/graphemb_train.db --epochs 8
"""

import argparse
import json
import os
import sqlite3
import sys
import time
from concurrent.futures import ProcessPoolExecutor, as_completed

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)  # graphemb root
R2 = os.path.join(ROOT, "tools", "radare2")
os.environ["PATH"] = os.path.join(R2, "bin") + os.pathsep + os.environ.get("PATH", "")
os.environ["LD_LIBRARY_PATH"] = os.path.join(R2, "lib") + os.pathsep + os.environ.get("LD_LIBRARY_PATH", "")

sys.path.insert(0, ROOT)

from networkx.readwrite import json_graph  # noqa: E402
from dataset_creation.FunctionAnalyzerRadare import RadareFunctionAnalyzer  # noqa: E402

# Default training corpus: zlib + libpcap (not part of the 10-package BCSD
# evaluation set) at three optimization levels.
DEFAULT_SPEC = [
    {"project": "zlib", "optimization": "O0",
     "tree": "/home/wr/my_lib/my_paper/func_split/work/zlib-O0-base"},
    {"project": "zlib", "optimization": "O2",
     "tree": "/home/wr/my_lib/my_paper/ollvm_10_package_codesize_runtime_data/work/zlib-O2-base"},
    {"project": "zlib", "optimization": "O3",
     "tree": "/home/wr/my_lib/my_paper/func_split/work/zlib-O3-base"},
    {"project": "libpcap", "optimization": "O0",
     "tree": "/home/wr/my_lib/my_paper/func_split/work/libpcap-O0-base"},
    {"project": "libpcap", "optimization": "O2",
     "tree": "/home/wr/my_lib/my_paper/ollvm_10_package_codesize_runtime_data/work/libpcap-O2-base"},
    {"project": "libpcap", "optimization": "O3",
     "tree": "/home/wr/my_lib/my_paper/func_split/work/libpcap-O3-base"},
]


def list_objects(tree):
    out = []
    for dp, _dn, fns in os.walk(tree):
        for fn in fns:
            if fn.endswith(".o") and not os.path.islink(os.path.join(dp, fn)):
                out.append(os.path.join(dp, fn))
    return sorted(out)


ANALYZE_TIMEOUT = 60


def analyze_one(task):
    """Analyze one object file; returns list of (project, opt, file, func, cfg, lstm_cfg)."""
    import signal
    project, opt, path = task
    fname = os.path.basename(path)
    rows = []
    an = None

    def _alarm(signum, frame):
        raise TimeoutError("analysis timeout")

    old = signal.signal(signal.SIGALRM, _alarm)
    signal.alarm(ANALYZE_TIMEOUT)
    try:
        an = RadareFunctionAnalyzer(path, use_symbol=True)
        res = an.analyze()
    except Exception as e:  # noqa: BLE001
        return project, opt, fname, [], str(e) or "error"
    finally:
        signal.alarm(0)
        signal.signal(signal.SIGALRM, old)
        if an is not None:
            try:
                an.close()
            except Exception:  # noqa: BLE001
                pass
    for func_name, v in res.items():
        g = v.get("lstm_cfg")
        if g is None or len(g.nodes) == 0:
            continue
        try:
            lstm = json.dumps(json_graph.adjacency_data(g))
            cfg = json.dumps(json_graph.adjacency_data(v["cfg"]))
        except Exception:  # noqa: BLE001
            continue
        rows.append((project, "clang", opt, fname, func_name, cfg, lstm))
    return project, opt, fname, rows, None


def create_tables(conn):
    conn.execute("""CREATE TABLE IF NOT EXISTS functions (
        id INTEGER PRIMARY KEY, project text, compiler text, optimization text,
        file_name text, function_name text, cfg text)""")
    conn.execute("CREATE TABLE IF NOT EXISTS lstm_cfg (id INTEGER PRIMARY KEY, lstm_cfg text)")
    conn.execute("CREATE TABLE IF NOT EXISTS acfg (id INTEGER PRIMARY KEY, acfg text)")
    conn.commit()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--db", default=os.path.join(ROOT, "train_data", "graphemb_train.db"))
    ap.add_argument("--workers", type=int, default=12)
    ap.add_argument("--spec", default="", help="JSON file with the input tree list")
    ap.add_argument("--epochs", type=int, default=8, help="number of pair epochs to create (0 = skip split)")
    ap.add_argument("--val", type=float, default=0.15)
    ap.add_argument("--test", type=float, default=0.15)
    ap.add_argument("--timeout", type=int, default=60, help="per-object analysis timeout (s)")
    args = ap.parse_args()

    global ANALYZE_TIMEOUT
    ANALYZE_TIMEOUT = args.timeout
    spec = DEFAULT_SPEC
    if args.spec:
        spec = json.load(open(args.spec))

    tasks = []
    for s in spec:
        objs = list_objects(s["tree"])
        print(f"[spec] {s['project']} {s['optimization']}: {len(objs)} .o files", flush=True)
        for p in objs:
            tasks.append((s["project"], s["optimization"], p))

    if os.path.exists(args.db):
        os.remove(args.db)
    os.makedirs(os.path.dirname(args.db), exist_ok=True)
    conn = sqlite3.connect(args.db)
    create_tables(conn)

    t0 = time.time()
    nfiles = 0
    nfuncs = 0
    with ProcessPoolExecutor(max_workers=args.workers) as ex:
        futs = {ex.submit(analyze_one, t): t for t in tasks}
        for fut in as_completed(futs):
            project, opt, fname, rows, err = fut.result()
            nfiles += 1
            if err:
                print(f"[fail] {project}/{opt}/{fname}: {err[:120]}", flush=True)
                continue
            for project, compiler, optimization, file_name, function_name, cfg, lstm in rows:
                cur = conn.execute(
                    "INSERT INTO functions (project, compiler, optimization, file_name,"
                    " function_name, cfg) VALUES (?,?,?,?,?,?)",
                    (project, compiler, optimization, file_name, function_name, cfg))
                fid = cur.lastrowid
                conn.execute("INSERT INTO lstm_cfg (id, lstm_cfg) VALUES (?,?)", (fid, lstm))
            nfuncs += len(rows)
            if nfiles % 10 == 0:
                conn.commit()
                print(f"[{nfiles}/{len(tasks)}] {project}/{opt}/{fname}: {len(rows)} funcs "
                      f"(total {nfuncs}, {time.time()-t0:.0f}s)", flush=True)
    conn.commit()
    print(f"[db] {nfiles} files, {nfuncs} functions -> {args.db} ({time.time()-t0:.0f}s)")

    if args.epochs > 0:
        from dataset_creation.DataSplitter import DataSplitter
        sp = DataSplitter(args.db)
        sp.split_data(args.val, args.test)
        sp.create_pairs(args.epochs)
        print(f"[split] created {args.epochs} epoch pairs")
    conn.close()


if __name__ == "__main__":
    main()
