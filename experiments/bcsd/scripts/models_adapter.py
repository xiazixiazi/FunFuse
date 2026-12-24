#!/usr/bin/env python3
"""models_adapter.py — unified per-model function-embedding adapters for BCSD.

Each of the 8 evaluated BCSD models exposes a slightly different embedding
entry point. This module resolves the model directory and returns

    {function_name: [float, ...]}   for one input binary / object file.

Model directories are resolved in this order:
  1. $BCSD_<MODEL>_DIR              (e.g. BCSD_CLAP_DIR)
  2. $BCSD_MODELS_DIR/<name-or-alias>
  3. built-in fallback locations on the development machine

External model weights are not shipped with this repository (see README).
"""

import importlib.util
import os
import pickle
import shutil
import subprocess
import sys
import tempfile

MODELS = ["clap", "jtrans", "safe", "gemini", "asm2vec", "graphemb", "protst", "orcas"]
MODEL_DIMS = {"clap": 768, "jtrans": 768, "safe": 100, "gemini": 64,
              "asm2vec": 200, "graphemb": 64, "protst": 768, "orcas": 128}

_ALIASES = {
    "clap": ["clap", "CLAP"],
    "jtrans": ["jtrans", "jtrans_model", "jTrans"],
    "safe": ["safe", "SAFE"],
    "gemini": ["gemini", "Gemini"],
    "asm2vec": ["asm2vec", "Asm2Vec"],
    "graphemb": ["graphemb", "GraphEmb"],
    "protst": ["protst", "ProTST"],
    "orcas": ["orcas", "ORCAS"],
}

_FALLBACK_DIRS = {
    "clap": ["/home/wr/my_lib/my_paper/func_split/bcsd_model/CLAP",
             "/home/wr/my_lib/my_paper/chapter6_all_obf_system/bcsd_model/CLAP"],
    "jtrans": ["/home/wr/my_lib/my_paper/func_split/bcsd_model/jtrans_model",
               "/home/wr/my_lib/my_paper/chapter6_all_obf_system/bcsd_model/jtrans_model"],
    "safe": ["/home/wr/my_lib/my_paper/chapter6_all_obf_system/bcsd_model/SAFE"],
    "gemini": ["/home/wr/my_lib/bcsd_model/gemini",
               "/home/wr/my_lib/my_paper/chapter6_all_obf_system/bcsd_model/gemini"],
    "asm2vec": ["/home/wr/my_lib/bcsd_model/asm2vec"],
    "graphemb": ["/home/wr/my_lib/bcsd_model/graphemb"],
    "protst": ["/home/wr/my_lib/bcsd_model/protst"],
    "orcas": ["/home/wr/my_lib/bcsd_model/orcas"],
}


def model_dir(name):
    name = name.lower()
    if name not in MODELS:
        raise ValueError(f"unknown model {name!r}; choose from {MODELS}")
    env = os.environ.get(f"BCSD_{name.upper()}_DIR")
    if env:
        if os.path.isdir(env):
            return env
        raise FileNotFoundError(f"BCSD_{name.upper()}_DIR is not a directory: {env}")
    root = os.environ.get("BCSD_MODELS_DIR")
    if root:
        for a in _ALIASES[name]:
            cand = os.path.join(root, a)
            if os.path.isdir(cand):
                return cand
    for cand in _FALLBACK_DIRS[name]:
        if os.path.isdir(cand):
            return cand
    raise FileNotFoundError(
        f"model directory for {name} not found; set BCSD_{name.upper()}_DIR "
        f"or BCSD_MODELS_DIR (see README / model_manifest.json)")


def _load_module(mod_name, path):
    spec = importlib.util.spec_from_file_location(mod_name, path)
    if spec is None or spec.loader is None:
        raise ImportError(f"cannot load {path}")
    mod = importlib.util.module_from_spec(spec)
    sys.modules[mod_name] = mod
    spec.loader.exec_module(mod)
    return mod


def _setup_r2():
    """Prepend radare2 to PATH / LD_LIBRARY_PATH for r2pipe-based models."""
    r2_bin = os.environ.get("RADARE2_BIN")
    r2_lib = os.environ.get("RADARE2_LIB")
    if not r2_bin:
        exe = shutil.which("r2")
        if exe:
            r2_bin = os.path.dirname(exe)
    if not r2_bin:
        # bundled radare2 shipped inside the GraphEmb / ORCAS model dirs
        for cand in ("/home/wr/my_lib/bcsd_model/orcas/tools/radare2",
                     "/home/wr/my_lib/bcsd_model/graphemb/tools/radare2"):
            if os.path.isdir(os.path.join(cand, "bin")):
                r2_bin = os.path.join(cand, "bin")
                r2_lib = r2_lib or os.path.join(cand, "lib")
                break
    if not r2_bin:
        raise RuntimeError(
            "radare2 not found: set RADARE2_BIN (and RADARE2_LIB) or add r2 to PATH "
            "(see experiments/bcsd/README.md, setup_radare2.sh)")
    os.environ["PATH"] = r2_bin + os.pathsep + os.environ.get("PATH", "")
    if r2_lib:
        os.environ["LD_LIBRARY_PATH"] = r2_lib + os.pathsep + os.environ.get("LD_LIBRARY_PATH", "")


def _to_lists(d):
    out = {}
    for k, v in d.items():
        try:
            out[k] = [float(x) for x in v]
        except Exception:  # noqa: BLE001
            import numpy as np
            out[k] = [float(x) for x in np.asarray(v).ravel()]
    return out


def _embed_asm2vec(obj_file):
    mdir = model_dir("asm2vec")
    model_path = os.environ.get("ASM2VEC_MODEL", os.path.join(mdir, "model.pt"))
    if not os.path.exists(model_path):
        raise FileNotFoundError(f"asm2vec model not found: {model_path}")
    _setup_r2()
    tmp = tempfile.mkdtemp(prefix="asm2vec_bcsd_")
    try:
        os.makedirs(os.path.join(tmp, "output"), exist_ok=True)
        os.symlink(os.path.abspath(model_path), os.path.join(tmp, "model.pt"))
        cmd = [sys.executable, os.path.join(mdir, "bin2vec_asm2vec.py"), "--bin", obj_file]
        r = subprocess.run(cmd, cwd=tmp, capture_output=True, text=True, timeout=3600)
        if r.returncode != 0:
            raise RuntimeError(f"asm2vec failed: {r.stderr[-500:]}")
        pkl_path = os.path.join(tmp, "output", os.path.basename(obj_file) + ".pkl")
        with open(pkl_path, "rb") as f:
            raw = pickle.load(f)
        # map offset keys to function names from the generated .asm files
        addr2name = {}
        tdir = os.path.join(tmp, "temp_dir")
        if os.path.isdir(tdir):
            for fn in os.listdir(tdir):
                name = addr = None
                with open(os.path.join(tdir, fn), errors="ignore") as f:
                    for line in f:
                        line = line.strip()
                        if line.startswith(".name "):
                            name = line.split(None, 1)[1]
                        elif line.startswith(".offset "):
                            addr = line.split(None, 1)[1]
                        if name and addr:
                            break
                if addr:
                    if name and name.startswith("sym."):
                        name = name[4:]
                    addr2name[addr] = name or addr
        out = {}
        for k, v in raw.items():
            key = addr2name.get(k, k)
            out[key] = [float(x) for x in __import__("numpy").asarray(v).ravel()]
        return out
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def get_embed(model, obj_file):
    """Return {function_name: [floats]} for obj_file using the given model."""
    model = model.lower()
    mdir = model_dir(model)

    if model == "asm2vec":
        return _embed_asm2vec(obj_file)

    old_cwd = os.getcwd()
    old_path = list(sys.path)
    try:
        if model in ("safe", "graphemb", "orcas"):
            _setup_r2()
        if model == "clap":
            os.chdir(mdir)
            sys.path.insert(0, mdir)
            mod = _load_module("bcsd_clap_wrapper", os.path.join(mdir, "obj_2_vec_clap.py"))
            return _to_lists(mod.clap_get_embed(obj_file))
        if model == "jtrans":
            os.chdir(mdir)
            sys.path.insert(0, mdir)
            mod = _load_module("bcsd_jtrans_wrapper", os.path.join(mdir, "obj_2_vec_jtrans.py"))
            return _to_lists(mod.jtrans_get_embed(obj_file))
        if model == "safe":
            sys.path.insert(0, mdir)
            mod = _load_module("bcsd_safe_wrapper", os.path.join(mdir, "obj_2_vec_safe.py"))
            return _to_lists(mod.safe_get_embed(obj_file))
        if model == "gemini":
            sys.path.insert(0, mdir)
            mod = _load_module("bcsd_gemini_wrapper", os.path.join(mdir, "obj_2_vec_gemini.py"))
            return _to_lists(mod.gemini_get_embed(obj_file))
        if model == "graphemb":
            sys.path.insert(0, mdir)
            mod = _load_module("bcsd_graphemb_wrapper", os.path.join(mdir, "obj_2_vec_graphemb.py"))
            return _to_lists(mod.graphemb_get_embed(obj_file))
        if model == "protst":
            sys.path.insert(0, mdir)
            mod = _load_module("bcsd_protst_wrapper", os.path.join(mdir, "obj_2_vec_protst.py"))
            return _to_lists(mod.protst_get_embed(obj_file))
        if model == "orcas":
            sys.path.insert(0, mdir)
            mod = _load_module("bcsd_orcas_wrapper", os.path.join(mdir, "obj_2_vec_orcas.py"))
            return _to_lists(mod.orcas_get_embed(obj_file))
    finally:
        sys.path[:] = old_path
        os.chdir(old_cwd)
    raise ValueError(model)
