#!/usr/bin/env bash
# cc-wrapper-khaos.sh — Khaos BASELINE edition (v2.0 comparison target).
#
# Same per-TU driver as cc-wrapper.sh (v1.0) with a `khaos` variant added:
#   opt khaos-fis (fission, no re-inline) -> opt khaos-fus (fusion of
#   fissioned pieces) — both from KhaosBaseline.so, run in separate stages.
#
# Configuration via environment (set by build_pkg_khaos.sh):
#   WRAPPER_OPT       O0|O1|O2|O3          (optimization level, default O2)
#   WRAPPER_VARIANT   base|khaos           (default base)
#   WRAPPER_PLUGINS   ':'-separated plugin paths; for khaos: the
#                     KhaosBaseline.so path (both stages use the same plugin)
#   WRAPPER_LOG       log file for fallbacks (default /dev/null)
#   WRAPPER_BINDIR    bin dir of the LLVM 14 toolchain (default /usr/local/bin)
#   WRAPPER_OPT_BIN   path of the SHARED opt binary (default $WRAPPER_BINDIR/opt)
#   WRAPPER_CXX       1 = act as clang++ (or name this script cxx-wrapper.sh)
#
# Invocation classification: only "clang -c src.c [-o obj.o]" style compiles
# go through the obfuscation pipeline. Everything else (link, -E, -S, -M/-MM,
# conftest, stdin, asm input) passes through to plain clang.

set -u

BINDIR="${WRAPPER_BINDIR:-/usr/local/bin}"
case "${0##*/}" in
  *++*) CC="$BINDIR/clang++" ;;
  *)    CC="$BINDIR/clang" ;;
esac
[ "${WRAPPER_CXX:-0}" = 1 ] && CC="$BINDIR/clang++"

OPT="${WRAPPER_OPT:-O2}"
VARIANT="${WRAPPER_VARIANT:-base}"
PLUGINS="${WRAPPER_PLUGINS:-}"
OPT_BIN="${WRAPPER_OPT_BIN:-$BINDIR/opt}"
LOG="${WRAPPER_LOG:-/dev/null}"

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
      # per-TU pipeline replaces these; note in log and keep going (strip later)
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

if [ "$VARIANT" != "base" ] && [ -z "$PLUGINS" ]; then
  echo "WRAPPER-ERROR: WRAPPER_PLUGINS unset for variant=$VARIANT" >>"$LOG"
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

# ---------- 3. bitcode generation ----------
"$CC" "${bc_flags[@]}" -"$OPT" -emit-llvm -c "$src" -o "$tmp/in.bc"
rc=$?
if [ $rc -ne 0 ]; then
  echo "BCGEN-FAIL $src rc=$rc" >>"$LOG"
  exit $rc
fi

# ---------- 4. obfuscation ----------
if [ "$VARIANT" != "base" ]; then
  IFS=: read -ra plist <<<"$PLUGINS"
  SPLIT_P="${plist[0]:-}"   # Obfuscation.so (func-split)
  FUSE_P="${plist[1]:-}"    # FunctionFusion.so (func-fuse)
  # timeout guards against pass bugs; hung/crashed TUs ship unobfuscated and are logged
  OT="${WRAPPER_OPT_TIMEOUT:-60}"

  case "$VARIANT" in
    khaos)
      # Khaos baseline: fis (fission, pieces kept) then fus in -sep mode
      # (fuse only the fissioned pieces). Two opt stages, same plugin.
      # KH_FIS_INLINE=0 keeps the extracted functions; KH_FUS_SEP=1 selects
      # the fissioned-pieces-only fusion mode.
      if ! KH_FIS_INLINE=0 timeout "$OT" "$OPT_BIN" -load-pass-plugin="$SPLIT_P" -passes=khaos-fis \
                      "$tmp/in.bc" -o "$tmp/fis.bc" >>"$LOG" 2>&1; then
        rc=$?
        [ $rc -eq 124 ] && echo "OPT-TIMEOUT fis $src (${OT}s)" >>"$LOG" \
                        || echo "OPT-FALLBACK fis $src rc=$rc" >>"$LOG"
        cp "$tmp/in.bc" "$tmp/fis.bc"
      fi
      if ! KH_FUS_SEP=1 timeout "$OT" "$OPT_BIN" -load-pass-plugin="$SPLIT_P" -passes=khaos-fus \
                      "$tmp/fis.bc" -o "$tmp/obf.bc" >>"$LOG" 2>&1; then
        rc=$?
        [ $rc -eq 124 ] && echo "OPT-TIMEOUT fus $src (${OT}s)" >>"$LOG" \
                        || echo "OPT-FALLBACK fus $src rc=$rc" >>"$LOG"
        cp "$tmp/fis.bc" "$tmp/obf.bc"
      fi
      ;;
    fus)
      # IMPORTANT: run func-split and func-fuse in SEPARATE opt invocations,
      # each loading only its own plugin. The Obfuscation.so plugin also
      # registers a "func-fuse" name that injects an EXTRA FunctionSplit run;
      # a combined `-passes=func-split,func-fuse` with both plugins loaded
      # therefore executes split TWICE (functions get split recursively,
      # doubling the hot-path dispatch chains — ~3x extra runtime).
      if ! timeout "$OT" "$OPT_BIN" -load-pass-plugin="$SPLIT_P" -passes=func-split \
                      "$tmp/in.bc" -o "$tmp/split.bc" >>"$LOG" 2>&1; then
        rc=$?
        [ $rc -eq 124 ] && echo "OPT-TIMEOUT split $src (${OT}s)" >>"$LOG" \
                        || echo "OPT-FALLBACK split $src rc=$rc" >>"$LOG"
        cp "$tmp/in.bc" "$tmp/split.bc"
      fi
      if ! timeout "$OT" "$OPT_BIN" -load-pass-plugin="$FUSE_P" -passes=func-fuse \
                      "$tmp/split.bc" -o "$tmp/obf.bc" >>"$LOG" 2>&1; then
        rc=$?
        [ $rc -eq 124 ] && echo "OPT-TIMEOUT fuse $src (${OT}s)" >>"$LOG" \
                        || echo "OPT-FALLBACK fuse $src rc=$rc" >>"$LOG"
        cp "$tmp/split.bc" "$tmp/obf.bc"
      fi
      ;;
    split)
      if ! timeout "$OT" "$OPT_BIN" -load-pass-plugin="$SPLIT_P" -passes=func-split \
                      "$tmp/in.bc" -o "$tmp/obf.bc" >>"$LOG" 2>&1; then
        rc=$?
        [ $rc -eq 124 ] && echo "OPT-TIMEOUT $src (${OT}s)" >>"$LOG" \
                        || echo "OPT-FALLBACK $src rc=$rc" >>"$LOG"
        cp "$tmp/in.bc" "$tmp/obf.bc"
      fi
      ;;
    *)  # generic: all plugins loaded together, single passes string
      plugin_args=()
      for p in "${plist[@]}"; do
        [ -n "$p" ] && plugin_args+=("-load-pass-plugin=$p")
      done
      if ! timeout "$OT" "$OPT_BIN" "${plugin_args[@]}" -passes=func-split,func-fuse \
                      "$tmp/in.bc" -o "$tmp/obf.bc" >>"$LOG" 2>&1; then
        rc=$?
        [ $rc -eq 124 ] && echo "OPT-TIMEOUT $src (${OT}s)" >>"$LOG" \
                        || echo "OPT-FALLBACK $src rc=$rc" >>"$LOG"
        cp "$tmp/in.bc" "$tmp/obf.bc"
      fi
      ;;
  esac
else
  cp "$tmp/in.bc" "$tmp/obf.bc"
fi

# ---------- 5. codegen ----------
# Codegen always runs at -O0: the IR is already optimized at -O"$OPT" during
# bitcode generation, and re-optimizing here would INLINE the freshly split
# funcB back into funcA (making every split disappear from the final .o).
# Both baseline and obfuscated TUs go through the identical pipeline, so
# variant comparisons remain valid.
if [ "$obj_given" = 0 ]; then
  # reproduce clang's default: <basename of source>.o in the CURRENT dir
  # (autoconf checks for conftest.o existence even when rc == 0)
  obj="${src##*/}"
  obj="${obj%.*}.o"
fi
"$CC" "${cg_flags[@]}" -O0 -c "$tmp/obf.bc" -o "$obj"
rc=$?
if [ $rc -ne 0 ]; then
  echo "CG-FAIL $src rc=$rc" >>"$LOG"
fi
exit $rc
