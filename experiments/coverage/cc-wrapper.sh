#!/usr/bin/env bash
# cc-wrapper.sh — per-TU compile driver for the coverage experiment:
#   clang -O2 -emit-llvm -> opt -passes=func-fuse-v3.1 -> clang -O0 -c
#
# Configuration via environment (set by build_pkg.sh):
#   WRAPPER_OPT       O0|O1|O2|O3          bitcode optimization level (default O2)
#   WRAPPER_VARIANT   base|fused           base = plain clang; fused = apply pass
#   FUSE_PLUGIN       path to FuncFuseV31.so (default: <repo>/FuncFuseV31.so)
#   WRAPPER_LOG       build log for fallback/timeout markers (default /dev/null)
#   WRAPPER_TU_LOG_DIR per-TU dir for pass stderr (coverage stats)
#   WRAPPER_BINDIR    bin dir of LLVM 14 clang/clang++ (default /usr/local/bin)
#   WRAPPER_OPT_BIN   path of the opt binary that loads the plugin
#                     (default $WRAPPER_BINDIR/opt)
#   WRAPPER_CXX       1 = act as clang++ (also selected via cxx-wrapper.sh)
#
# Invocation classification: only "clang -c src.c [-o obj.o]" style compiles
# go through the pipeline. Everything else (link, -E, -S, -M/-MM, conftest,
# stdin, asm input) passes through to plain clang.

set -u

BINDIR="${WRAPPER_BINDIR:-/usr/local/bin}"
case "${0##*/}" in
  *++*) CC="$BINDIR/clang++" ;;
  *)    CC="$BINDIR/clang" ;;
esac
[ "${WRAPPER_CXX:-0}" = 1 ] && CC="$BINDIR/clang++"

OPT="${WRAPPER_OPT:-O2}"
VARIANT="${WRAPPER_VARIANT:-base}"
OPT_BIN="${WRAPPER_OPT_BIN:-$BINDIR/opt}"
LOG="${WRAPPER_LOG:-/dev/null}"
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
FUSE_PLUGIN="${FUSE_PLUGIN:-$REPO/FuncFuseV31.so}"

args=("$@")

# ---------- 1. classify the invocation ----------
passthrough=0
have_c=0
src=""
srcs=0
obj=""
obj_given=0
i=0
n=${#args[@]}
while [ $i -lt $n ]; do
  a="${args[i]}"
  case "$a" in
    -E|-S|-M|-MM|-MG|--version|-print-*|-dumpmachine|-dumpversion|-v|-###)
      passthrough=1 ;;
    -emit-llvm|-flto|-flto=*|-fuse-ld=*|-save-temps|-save-temps=*)
      echo "STRIP-FLAG $a ${args[*]}" >>"$LOG"
      passthrough=1 ;;
    -c) have_c=1 ;;
    -o) obj="${args[i+1]}"; obj_given=1 ;;
    -o*) obj="${a#-o}"; obj_given=1 ;;
    -x) : ;; # language flag: kept only for the bitcode step
    *.c|*.cc|*.cpp|*.cxx|*.C|*.i|*.ii|*.m) src="$a"; srcs=$((srcs+1)) ;;
    *.s|*.S|*.asm|*.bc|*.ll) passthrough=1 ;;   # asm / already-bitcode input
    -) passthrough=1 ;;                          # stdin (conftest) input
  esac
  i=$((i+1))
done

# multi-input compiles (clang -c a.c b.c) go through the driver untouched
[ "$srcs" -gt 1 ] && { exec "$CC" "${args[@]}"; }

if [ "$passthrough" = 1 ] || [ -z "$src" ] || [ "$have_c" = 0 ]; then
  exec "$CC" "${args[@]}"
fi

if [ "$VARIANT" = "fused" ] && [ ! -f "$FUSE_PLUGIN" ]; then
  echo "WRAPPER-ERROR: fuse plugin missing for variant=$VARIANT: $FUSE_PLUGIN" >>"$LOG"
  exec "$CC" "${args[@]}"
fi

# ---------- 2. split args: bitcode step / codegen step ----------
# bc_flags: everything except -o/-oX and -c (handled explicitly), and -O*.
#   Dep generation (-MMD/-MD/-MF v/-MP/-MT v) stays in the BC step: clang
#   writes the depfile there, and builds like openssl `mv $@.d.tmp $@.d`
#   require the file to exist.
# cg_flags: bc_flags minus preprocessor/dep flags (meaningless for .bc input
#   and they trip -Werror,-Wunused-command-line-argument builds).
bc_flags=()
i=0
while [ $i -lt $n ]; do
  a="${args[i]}"
  case "$a" in
    -o) i=$((i+1)) ;;                # skip flag + its value
    -o*) ;;
    -c) ;;
    -O|-O0|-O1|-O2|-O3|-Os|-Oz|-Ofast|-O*) ;;   # wrapper controls -O level
    "$src") ;;                       # source is passed explicitly below
    *) bc_flags+=("$a") ;;
  esac
  i=$((i+1))
done
cg_flags=()
i=0; m=${#bc_flags[@]}
while [ $i -lt $m ]; do
  a="${bc_flags[i]}"
  case "$a" in
    # flags taking a value: skip it too (+bottom ++ = two elements)
    -x|-I|-isystem|-iquote|-include|-imacros|-Xpreprocessor|-MF|-MT) i=$((i+1)) ;;
    -I*|-isystem*|-iquote*|-D*|-U*|-include*) ;;
    -MMD|-MD|-MP) ;;
    *) cg_flags+=("$a") ;;
  esac
  i=$((i+1))
done

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Per-TU log for pass stderr. With parallel builds, multiple opt processes
# append to a shared log concurrently and interleave lines, which corrupts
# FUSION_COVERAGE_DETAIL statistics. When WRAPPER_TU_LOG_DIR is set, each TU's
# opt output goes to its own file; fallback/timeout lines still go to $LOG.
TLOG="$LOG"
if [ -n "${WRAPPER_TU_LOG_DIR:-}" ]; then
  mkdir -p "$WRAPPER_TU_LOG_DIR"
  TLOG="$WRAPPER_TU_LOG_DIR/$(printf '%s|%s' "$PWD" "$src" | cksum | cut -d' ' -f1)_$(basename "$src").log"
  : > "$TLOG"
fi

# ---------- 3. bitcode generation ----------
"$CC" "${bc_flags[@]}" -"$OPT" -emit-llvm -c "$src" -o "$tmp/in.bc"
rc=$?
if [ $rc -ne 0 ]; then
  echo "BCGEN-FAIL $src rc=$rc" >>"$LOG"
  exit $rc
fi

# The pass seeds pairing with stableHash(M.getModuleIdentifier()), and LLVM's
# bitcode reader takes the module ID from the INPUT FILE PATH. A random
# mktemp path would silently change the pairing on every run, so hand opt a
# deterministic input path derived from the source path and compile flags.
# (WRAPPER_PIN_MODULE_ID=0 disables.)
if [ "${WRAPPER_PIN_MODULE_ID:-1}" = 1 ]; then
  MID_DIR="${WRAPPER_MID_DIR:-/tmp/funfuse_mid}"
  mkdir -p "$MID_DIR"
  MID_KEY="$(printf '%s|%s|%s' "$src" "${obj:-${src##*/}}" "${bc_flags[*]}" | cksum | cut -d' ' -f1)"
  MID_BC="$MID_DIR/${MID_KEY}_$(basename "$src").bc"
  cp "$tmp/in.bc" "$MID_BC.$$" && mv -f "$MID_BC.$$" "$MID_BC"
else
  MID_BC="$tmp/in.bc"
fi

# ---------- 4. fusion ----------
if [ "$VARIANT" = "fused" ]; then
  # timeout guards against pass failures; failed TUs ship unobfuscated and are
  # logged (OPT-FALLBACK / OPT-TIMEOUT).
  OT="${WRAPPER_OPT_TIMEOUT:-120}"
  if ! timeout "$OT" "$OPT_BIN" -load-pass-plugin="$FUSE_PLUGIN" \
                  -passes=func-fuse-v3.1 "$MID_BC" -o "$tmp/obf.bc" \
                  >>"$TLOG" 2>&1; then
    rc=$?
    [ $rc -eq 124 ] && echo "OPT-TIMEOUT $src (${OT}s)" >>"$LOG" \
                    || echo "OPT-FALLBACK $src rc=$rc" >>"$LOG"
    cp "$tmp/in.bc" "$tmp/obf.bc"
  fi
else
  cp "$tmp/in.bc" "$tmp/obf.bc"
fi

# ---------- 5. codegen ----------
# Codegen always runs at -O0: the IR is already optimized at -O"$OPT" during
# bitcode generation, and re-optimizing here would inline the frozen/fused
# bodies and undo the transformation. Both base and fused TUs go through the
# identical pipeline, so variant comparisons remain valid.
if [ "$obj_given" = 0 ]; then
  # reproduce clang's default: <basename of source>.o in the CURRENT dir
  obj="${src##*/}"
  obj="${obj%.*}.o"
fi
"$CC" "${cg_flags[@]}" -O0 -c "$tmp/obf.bc" -o "$obj"
rc=$?
if [ $rc -ne 0 ]; then
  echo "CG-FAIL $src rc=$rc" >>"$LOG"
fi
exit $rc
