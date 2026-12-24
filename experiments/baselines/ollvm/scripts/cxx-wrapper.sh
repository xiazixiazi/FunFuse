#!/usr/bin/env bash
# cc-wrapper.sh — per-TU compile driver: clang -emit-llvm -> opt (obfuscation) -> clang codegen
#
# Configuration via environment (set by build_pkg.sh):
#   WRAPPER_OPT       O0|O1|O2|O3          (optimization level, default O2)
#   WRAPPER_VARIANT   base|mean|domtree|ollvm  (default base)
#   WRAPPER_PLUGIN    path to Obfuscation.so  (required for non-base variants)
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
PLUGIN="${WRAPPER_PLUGIN:-}"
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

# per-file obfuscation exclusions: WRAPPER_SKIP_SUBSTR is a semicolon-separated
# list of substrings; sources matching any of them are compiled UNobfuscated
# (plain clang). Used when a pass miscompiles a specific TU (e.g. flattening
# crashes binutils' build-time generator sysinfo).
if [ -n "${WRAPPER_SKIP_SUBSTR:-}" ] && [ -n "$src" ]; then
  IFS=';' read -ra skips <<< "$WRAPPER_SKIP_SUBSTR"
  for pat in "${skips[@]}"; do
    [ -z "$pat" ] && continue
    case "$src" in
      *"$pat"*)
        echo "SKIP-SRC $src (matches '$pat', compiled unobfuscated)" >>"$LOG"
        exec "$CC" "${args[@]}" ;;
    esac
  done
fi

if [ "$passthrough" = 1 ] || [ -z "$src" ] || [ "$have_c" = 0 ]; then
  exec "$CC" "${args[@]}"
fi

if [ "$VARIANT" != "base" ] && [ -z "$PLUGIN" ]; then
  echo "WRAPPER-ERROR: WRAPPER_PLUGIN unset for variant=$VARIANT" >>"$LOG"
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
  case "$VARIANT" in
    bcf)      passes="bcf" ;;                     # bogus control flow (ratio=0.3 default)
    fla)      passes="flattening" ;;              # control-flow flattening
    sub)      passes="sub" ;;                     # instruction substitution (loop=1)
    ollvm)    passes="bcf,flattening,sub" ;;      # full O-LLVM combination
    *)       passes="bcf,flattening,sub" ;;
  esac
  plugin="$PLUGIN"
  [ "$VARIANT" = "khaos" ] && plugin="${WRAPPER_KHAOS_PLUGIN:-$PLUGIN}"
  # timeout guards against pass bugs (DOMTREE partition can livelock on
  # some O3 CFGs); hung/crashed TUs ship unobfuscated and are logged
  OT="${WRAPPER_OPT_TIMEOUT:-60}"
  timeout "$OT" "$OPT_BIN" -load-pass-plugin="$plugin" -passes="$passes" \
          "$tmp/in.bc" -o "$tmp/obf.bc" >>"$LOG" 2>&1
  rc=$?
  if [ $rc -ne 0 ]; then
    if [ $rc -eq 124 ]; then
      echo "OPT-TIMEOUT $src (${OT}s, shipping unobfuscated TU)" >>"$LOG"
    else
      echo "OPT-FALLBACK $src rc=$rc (shipping unobfuscated TU)" >>"$LOG"
    fi
    cp "$tmp/in.bc" "$tmp/obf.bc"
  fi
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
