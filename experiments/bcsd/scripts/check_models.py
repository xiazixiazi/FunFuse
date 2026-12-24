#!/usr/bin/env python3
"""check_models.py — verify BCSD model directories, weights and dependencies.

Reads data/model_manifest.json and reports, for each of the 8 models, whether
its directory and expected files are present and whether the required
disassembler / Python packages are available.

Usage:
  python3 check_models.py [--models clap jtrans ...]
"""

import argparse
import importlib.util
import json
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from models_adapter import MODELS, model_dir  # noqa: E402

REPO = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
DATA = os.path.join(HERE, "..", "data")

PY_IMPORT = {"torch": "torch", "transformers": "transformers",
             "tensorflow": "tensorflow", "numpy": "numpy", "scipy": "scipy",
             "networkx": "networkx", "r2pipe": "r2pipe",
             "pyelftools": "elftools", "click": "click", "tqdm": "tqdm"}


def find_ida():
    if os.environ.get("IDA_PATH") and os.path.exists(os.environ["IDA_PATH"]):
        return os.environ["IDA_PATH"]
    w = shutil.which("idat64")
    if w:
        return w
    for cand in ("/home/wr/my_lib/idapro-8.2/idat64",
                 "/home/wr/my_program/idapro-8.2/idat64"):
        if os.path.exists(cand):
            return cand
    return None


def find_r2():
    if os.environ.get("RADARE2_BIN"):
        exe = os.path.join(os.environ["RADARE2_BIN"], "r2")
        if os.path.exists(exe):
            return exe
    w = shutil.which("r2")
    if w:
        return w
    for cand in ("/home/wr/my_lib/bcsd_model/orcas/tools/radare2/bin/r2",
                 "/home/wr/my_lib/bcsd_model/graphemb/tools/radare2/bin/r2"):
        if os.path.exists(cand):
            return cand
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--models", nargs="*", default=MODELS)
    args = ap.parse_args()

    manifest = json.load(open(os.path.join(DATA, "model_manifest.json")))["models"]
    ida = find_ida()
    r2 = find_r2()
    print(f"[tools] ida: {ida or 'NOT FOUND'}   radare2: {r2 or 'NOT FOUND'}")

    all_ok = True
    for m in args.models:
        m = m.lower()
        info = manifest.get(m, {})
        try:
            mdir = model_dir(m)
            dir_ok = True
        except Exception as e:  # noqa: BLE001
            mdir = None
            dir_ok = False
            err = str(e)
        missing = []
        if mdir:
            import glob as _glob
            for rel in info.get("expected_files", []):
                if "*" in rel:
                    if not _glob.glob(os.path.join(mdir, rel)):
                        missing.append(rel)
                elif not os.path.exists(os.path.join(mdir, rel)):
                    missing.append(rel)
        deps_missing = []
        dis = info.get("disassembler", "")
        if dis == "ida" and not ida:
            deps_missing.append("ida (set IDA_PATH)")
        if dis == "radare2" and not r2:
            deps_missing.append("radare2 (set RADARE2_BIN or install r2)")
        for p in info.get("python", []):
            mod = PY_IMPORT.get(p, p)
            if importlib.util.find_spec(mod) is None:
                deps_missing.append(f"python:{p}")
        ok = dir_ok and not missing and not deps_missing
        all_ok &= ok
        status = "READY" if ok else "MISSING"
        print(f"[{status:7s}] {m:8s} dir={mdir or '-'}")
        if not dir_ok:
            print(f"            {err}")
        if missing:
            print(f"            missing files: {missing}")
        if deps_missing:
            print(f"            missing deps: {deps_missing}")
    sys.exit(0 if all_ok else 1)


if __name__ == "__main__":
    main()
