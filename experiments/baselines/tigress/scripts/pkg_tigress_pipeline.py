#!/usr/bin/env python3
"""
Per-package Tigress obfuscation pipeline for the dataset packages.

Approach per translation unit (.c file):
  1. Preprocess with the package's flags: gcc -E <flags> -I<dirs> file.c
  2. Prepend #include <time.h> (Tigress needs C-lib decls it uses, e.g.
     nanosleep, in the expanded source)
  3. Append 'int main(void){return 0;}' (Tigress is a whole-program
     obfuscator and requires main; it is used as the opaque-structure
     anchor: InitOpaque runs on main only)
  4. tigress with variant transforms; InitOpaque -> main, others -> *
  5. Append a constructor that calls main() so the opaque structures are
     initialized at library-load/program-start time
  6. Write the obfuscated .c into a copied source tree
After all files are obfuscated, the tree is built; main is renamed to
_tig_anchor_main in each .o via objcopy so programs linking the library
don't get duplicate-main errors.

Usage:
  python3 pkg_tigress_pipeline.py --pkg zlib-1.3 --srcdir zlib-1.3 \
      --files "adler32.c,compress.c,..." --cppflags "-D_LARGEFILE64_SOURCE=1 -DHAVE_HIDDEN" \
      --incdirs "." --variants flatten,opaque,flatten_opaque \
      --build "make -j8" --builddir <obf tree>
"""

import os
import re
import sys
import shutil
import argparse
import subprocess
import time

BASE = os.environ.get("TIGRESS_BASE", os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SEED = "2025"
TIMEOUT = 1800
LOG_PATH = os.path.join(BASE, "pkg_pipeline.log")

VARIANTS = {
    "flatten": ["InitEntropy", "Flatten"],
    "opaque": ["InitEntropy", "InitOpaque", "AddOpaque"],
    "flatten_opaque": ["InitEntropy", "InitOpaque", "AddOpaque", "Flatten"],
    "split": ["InitEntropy", "Split"],
}
MAIN_ONLY = {"InitOpaque"}


def log(msg):
    line = f"[{time.strftime('%H:%M:%S')}] {msg}"
    print(line, flush=True)
    with open(LOG_PATH, "a") as f:
        f.write(line + "\n")


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, timeout=TIMEOUT, **kw)


def preprocess(src, out_pro, cppflags, incdirs, cwd):
    cmd = ["gcc", "-E"] + cppflags + [f"-I{d}" for d in incdirs] + [src, "-o", out_pro]
    r = run(cmd, cwd=cwd)
    if r.returncode != 0:
        raise RuntimeError(f"preprocess failed: {r.stderr[-300:]}")
    pro_path = out_pro if os.path.isabs(out_pro) else os.path.join(cwd, out_pro)
    with open(pro_path) as f:
        text = f.read()
    # normalize multi-line 'int\nmain(void)' so Tigress can find main
    text = re.sub(r"\b(int|void)\s*\n(\s*main\s*\()", r"\1 \2", text)
    with open(pro_path, "w") as f:
        f.write(text)


STD_DECLS = """#include <time.h>
extern void *malloc(unsigned long);
extern void free(void *);
extern void *calloc(unsigned long, unsigned long);
extern void *realloc(void *, unsigned long);
"""
PTHREAD_DECLS = """#include <pthread.h>
"""
MINIMAL_PTHREAD = "typedef unsigned long pthread_t;\n"


def strip_metadata(text):
    """Remove Tigress's embedded JSON metadata block (a /* */ comment that can
    break compilation when a string inside contains '*/'). The block sits
    between a plain '/*' line and the first '/* BEGIN' marker after it."""
    lines = text.splitlines()
    for i, line in enumerate(lines):
        s = line.strip()
        if s.startswith("/*") and "BEGIN" not in s and "END" not in s:
            j = i + 1
            while j < len(lines) and not lines[j].strip().startswith("/* BEGIN"):
                j += 1
            region = "\n".join(lines[i:j])
            if '"Transformations"' in region or '"TransformationNumber"' in region:
                if j < len(lines):
                    return "\n".join(lines[:i] + lines[j:])
                return "\n".join(lines[:i])
    return text


def has_main_text(content):
    """True if the (preprocessed) text defines a real main function."""
    pats = [
        r"^[ \t]*(?:int|void)[ \t]+main[ \t]*\([^;]*\)[ \t]*(?:\r?\n[ \t]*)*\{",
        r"^[ \t]*main[ \t]*\([^;]*\)[ \t]*(?:\r?\n[ \t]*)*\{",  # implicit int
    ]
    return any(re.search(p, content, re.M) for p in pats)


def obfuscate_file(src_pro, out_c, variant, real_main, sed_fixes=None, append_fix=None):
    with open(src_pro) as f:
        content = f.read()
    tmp_in = out_c + ".tig.in.c"
    tmp_out = out_c + ".tig.out.c"

    def run_tigress(decls):
        text = f"{decls}\n{content}\n"
        if not real_main:
            text += "int main(void){return 0;}\n"
        with open(tmp_in, "w") as f:
            f.write(text)
        if os.path.isfile(tmp_out):
            os.remove(tmp_out)
        cmd = [os.environ.get("TIGRESS", "tigress"), "--Environment=x86_64:Linux:Gcc", f"--Seed={SEED}", "--noMakeStaticGlobal"]
        for t in VARIANTS[variant]:
            cmd.append(f"--Transform={t}")
            cmd.append("--Functions=main" if t in MAIN_ONLY else "--Functions=*")
            if t == "AddOpaque":
                # 'junk' avoids CIL's bogus-value branches (x + -1 etc.) that
                # break compilation on incomplete types; dead-branch junk code
                # keeps the same predicate safety model.
                cmd.append("--AddOpaqueKinds=junk")
        cmd.append(f"--out={tmp_out}")
        cmd.append(tmp_in)
        r = run(cmd)
        err = (r.stderr or r.stdout or "")
        return r, err

    r, err = run_tigress(STD_DECLS)
    if r.returncode != 0 and "pthread_t" in err:
        r, err = run_tigress(STD_DECLS + PTHREAD_DECLS)
    if r.returncode != 0 and "pthread" in err and "different type qualifiers" in err:
        r, err = run_tigress(STD_DECLS + MINIMAL_PTHREAD)
    os.remove(tmp_in)
    if r.returncode != 0 or not os.path.isfile(tmp_out) or os.path.getsize(tmp_out) == 0:
        if os.path.isfile(tmp_out):
            os.remove(tmp_out)
        raise RuntimeError(f"tigress failed: {err[-300:]}")
    with open(tmp_out) as f:
        cleaned = strip_metadata(f.read())
    # CIL emits NULL as '((void*)0) - -1' in opaque bogus-value branches;
    # pointer arithmetic on an incomplete type does not compile. These
    # branches are dead code (predicates always take the real branch).
    cleaned = cleaned.replace("((void *)0) - -1", "((void *)0)")
    for fix in (sed_fixes or []):
        a, b = fix.split("->", 1)
        cleaned = cleaned.replace(a, b)
    if not real_main:
        cleaned += "\n__attribute__((constructor)) static void _tig_force_init(void){ main(0, (char **)0, (char **)0); }\n"
    if append_fix:
        cleaned += "\n" + append_fix + "\n"
    with open(tmp_out, "w") as f:
        f.write(cleaned)
    os.replace(tmp_out, out_c)
    return real_main


def obfuscate_tree(pkg, srcdir, files, cppflags, incdirs, variant, no_clean=False, sed_fixes=None, append_fix=None):
    """Copy srcdir to <pkg>_<variant>/, obfuscate the listed .c files,
    return (tree path, set of real-main files)."""
    tree = os.path.join(BASE, f"{pkg}_obf_{variant}")
    if os.path.isdir(tree):
        shutil.rmtree(tree)
    shutil.copytree(srcdir, tree)
    if not no_clean:
        run(["bash", "-c", "make clean >/dev/null 2>&1 || true"], cwd=tree)
    program_files = set()
    for fname in files:
        src = os.path.join(tree, fname)
        if not os.path.isfile(src):
            log(f"  WARN: missing {fname}, skip")
            continue
        pro = os.path.join(tree, fname + ".pro.c")
        try:
            # preprocess from the ORIGINAL tree: some sources include other
            # .c files (gnulib: safe-write.c includes safe-read.c with a macro
            # rename); including an already-obfuscated copy breaks the rename
            # and CIL then emits the wrong function set. The original tree is
            # always pre-built, so its generated headers are present too.
            preprocess(fname, pro, cppflags, incdirs, cwd=srcdir)
            with open(pro) as f:
                real_main = has_main_text(f.read())
            if real_main:
                program_files.add(fname[:-2])
            obfuscate_file(pro, src, variant, real_main, sed_fixes, append_fix)
        except Exception as e:
            log(f"  FAIL {pkg}/{variant}/{fname}: {e}")
            # even a TU that failed to obfuscate (and stays original) must
            # keep its real main: check the raw source so the rename pass
            # does not strip the program entry point
            try:
                with open(src) as fh:
                    if has_main_text(fh.read()):
                        program_files.add(fname[:-2])
            except OSError:
                pass
        finally:
            if os.path.isfile(pro):
                os.remove(pro)
    return tree, program_files


def build_tree(tree, buildcmd, cwd_tree=True):
    r = run(["bash", "-c", buildcmd], cwd=tree)
    if r.returncode != 0:
        raise RuntimeError(f"build failed: {(r.stderr or r.stdout or '')[-500:]}")


def rename_main_in_objects(tree, obf_files, program_files):
    """objcopy --redefine-sym main/entropyThread to per-file unique names in
    the obfuscated objects. Real-main (program) objects keep their main and
    only get entropyThread renamed. Handles .o and .lo (PIC) objects."""
    # .c paths without extension, e.g. {'lib/dirname', 'src/dirname'} - the
    # full relative path matters: coreutils has both a lib/dirname.c (gnulib)
    # and a src/dirname.c (program with the real main).
    obf_bases = {f[:-2] for f in obf_files}
    n = 0
    for root, dirs, files in os.walk(tree):
        for f in files:
            if not (f.endswith(".o") or f.endswith(".lo")):
                continue
            p = os.path.join(root, f)
            relp = os.path.relpath(p, tree).replace("/.libs/", "/")
            base = relp[:-2] if relp.endswith(".o") else relp[:-3]
            # match the exact relpath, or a libtool library prefix
            # ('lib/libcurl_la-connect' -> 'lib/connect'). No arbitrary
            # prefix/suffix matching: 'gnulib-tests/bench-md5' must not match
            # the obfuscated base 'lib/md5' (it is its own program with the
            # real main for that binary).
            matched = None
            if base in obf_bases:
                matched = base
            else:
                # libtool prefixes the object with the library/program name:
                # 'lib/libcurl_la-connect' -> 'lib/connect' and
                # 'src/src_ginstall-selinux' -> 'src/selinux'. The dir-aware
                # check keeps this safe: 'gnulib-tests/bench-md5' strips to
                # 'gnulib-tests/md5', which is never an obfuscated TU.
                m = re.match(r"^(.*/)[A-Za-z0-9_.]+-(.+)$", base)
                if m and m.group(1) + m.group(2) in obf_bases:
                    matched = m.group(1) + m.group(2)
            if matched is not None:
                uniq = re.sub(r"\W", "_", matched)
                fls = [f"entropyThread=_tig_entropy_{uniq}"]
                if matched not in program_files:
                    fls.append(f"main=_tig_anchor_{uniq}")
            else:
                # not a listed TU. libtool program objects (e.g. curl-tool_main.o)
                # still carry a Tigress entropyThread definition which would
                # collide at link; rename it based on symbol presence, but
                # never touch main here (this is some other program's entry
                # point, e.g. gnulib bench/test utilities).
                r = run(["nm", "-g", p])
                if r.returncode != 0 or "entropyThread" not in r.stdout:
                    continue
                uniq = re.sub(r"\W", "_", base)
                fls = [f"entropyThread=_tig_entropy_{uniq}"]
            for fl in fls:
                r = run(["objcopy", "--redefine-sym", fl, p])
                if r.returncode != 0 and "symbol" not in r.stderr:
                    log(f"  WARN: objcopy {fl} failed on {p}: {r.stderr[-200:]}")
            # touch the libtool .lo wrapper (lives in the parent dir, not
            # .libs/) so make re-archives/relinks
            for lodir in (root, os.path.dirname(root)):
                lo = os.path.join(lodir, f[:-2] + ".lo")
                if os.path.isfile(lo):
                    os.utime(lo, None)
            n += 1
    return n


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pkg", required=True)
    parser.add_argument("--srcdir", required=True, help="path to extracted source tree")
    parser.add_argument("--files", required=True, help="comma-separated .c files to obfuscate")
    parser.add_argument("--cppflags", default="", help="space-separated -D flags")
    parser.add_argument("--incdirs", default=".", help="comma-separated -I dirs")
    parser.add_argument("--variants", default="flatten,opaque,flatten_opaque")
    parser.add_argument("--build", default="make -j8", help="build command run in the tree")
    parser.add_argument("--no-rename", action="store_true",
                        help="skip objcopy main rename (for programs, not libraries)")
    parser.add_argument("--no-clean", action="store_true",
                        help="skip 'make clean' in the copied tree (packages whose clean deletes generated sources)")
    parser.add_argument("--sed-fix", default="",
                        help="comma-separated 'a->b' string replacements applied to obfuscated output")
    parser.add_argument("--append-fix", default="",
                        help="text appended to each obfuscated .c (\\n escapes honored)")
    args = parser.parse_args()

    variants = [v.strip() for v in args.variants.split(",") if v.strip()]
    files = [f.strip() for f in args.files.split(",") if f.strip()]
    cppflags = args.cppflags.split() if args.cppflags.strip() else []
    incdirs = [d.strip() for d in args.incdirs.split(",") if d.strip()]
    srcdir = os.path.join(BASE, args.srcdir)

    for variant in variants:
        log(f"=== {args.pkg}/{variant}: obfuscating {len(files)} files ===")
        try:
            sed_fixes = [f for f in args.sed_fix.split(",") if f.strip()]
            append_fix = args.append_fix.replace("\\n", "\n") if args.append_fix else None
            tree, program_files = obfuscate_tree(args.pkg, srcdir, files, cppflags, incdirs,
                                                 variant, no_clean=args.no_clean, sed_fixes=sed_fixes,
                                                 append_fix=append_fix)
            log(f"  program (real-main) TUs: {sorted(program_files)}")
            log(f"=== {args.pkg}/{variant}: building (pass 1, link errors tolerated) ===")
            try:
                build_tree(tree, args.build)
            except Exception as e:
                log(f"  pass1 note: {str(e)[-200:]}")
            if not args.no_rename:
                n = rename_main_in_objects(tree, files, program_files)
                log(f"  renamed main in {n} objects")
            try:
                build_tree(tree, args.build)
            except Exception as e:
                log(f"  pass2 note: {str(e)[-150:]}")
            # pass 2 may have compiled objects that pass 1 missed; rename
            # again and do a final build
            if not args.no_rename:
                n = rename_main_in_objects(tree, files, program_files)
                log(f"  renamed main in {n} objects (pass 3)")
            try:
                build_tree(tree, args.build)
                log(f"=== {args.pkg}/{variant}: DONE ===")
            except Exception as e:
                log(f"  BUILD FAIL {args.pkg}/{variant}: {e}")
        except Exception as e:
            log(f"  FAIL {args.pkg}/{variant}: {e}")


if __name__ == "__main__":
    main()
