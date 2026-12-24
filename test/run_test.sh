#!/usr/bin/env bash
# run_test.sh [--rebuild] — functional test for the FuncFuse v3.1 plugin.
#
# 1. compiles test/fuse_test.c to -O2 LLVM bitcode (baseline),
# 2. runs the pass on the bitcode with the bundled (or freshly built) plugin,
# 3. verifies the fused IR with the LLVM verifier,
# 4. builds and runs both baseline and fused binaries,
# 5. checks that the outputs and exit codes are identical, and reports how
#    many functions were fused and which fusion features were exercised.
#
# Environment:
#   LLVM_BIN       directory with clang/opt/llvm-dis (default /usr/local/bin)
#   CLANG, OPT     override the individual tools (useful when clang and opt
#                  come from different LLVM 14 builds)
#   FUNFUSE_SO     plugin path (default: <repo>/FuncFuseV31.so)
#   LLVM_DIR       LLVM 14 cmake dir, required by --rebuild
#   FUSION_SEED    pairing seed (default 12345)
#   KEEP=1         keep the temporary work directory for inspection
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"

LLVM_BIN="${LLVM_BIN:-/usr/local/bin}"
CLANG="${CLANG:-$LLVM_BIN/clang}"
SO="${FUNFUSE_SO:-$ROOT/FuncFuseV31.so}"
PASS_NAME="func-fuse-v3.1"
SEED="${FUSION_SEED:-12345}"

REBUILD=0
[ "${1:-}" = "--rebuild" ] && REBUILD=1

if [ "$REBUILD" = 1 ]; then
  : "${LLVM_DIR:?set LLVM_DIR=<llvm-14-install>/lib/cmake/llvm for --rebuild}"
  cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DLLVM_DIR="$LLVM_DIR" \
        -S "$ROOT" -B "$ROOT/build" >/dev/null || exit 1
  ninja -C "$ROOT/build" >/dev/null || exit 1
  SO="$ROOT/build/FuncFuseV31.so"
fi

if [ ! -f "$SO" ]; then
  echo "error: plugin not found: $SO" >&2
  echo "       build it with: bash test/run_test.sh --rebuild" >&2
  exit 1
fi

# --- pick an opt that can load this plugin ---------------------------------
# A plugin linked against a shared libLLVM-14.so must be loaded by an opt that
# loads the same library. A statically linked opt from another LLVM build
# aborts with "Option ... registered more than once".
plugin_llvm_lib="$(ldd "$SO" 2>/dev/null |
  awk '/libLLVM-[0-9]+\.so/{print $3; exit}')"

opt_loads_plugin_llvm() { # opt_loads_plugin_llvm <opt>
  [ -n "$plugin_llvm_lib" ] || return 0
  ldd "$1" 2>/dev/null | grep -q "$(basename "$plugin_llvm_lib")"
}

if [ -z "${OPT:-}" ]; then
  OPT="$LLVM_BIN/opt"
  if [ -n "$plugin_llvm_lib" ] && ! opt_loads_plugin_llvm "$OPT"; then
    candidate="$(dirname "$(dirname "$plugin_llvm_lib")")/bin/opt"
    if [ -x "$candidate" ] && opt_loads_plugin_llvm "$candidate"; then
      echo "note: $OPT does not load $(basename "$plugin_llvm_lib")"
      echo "      (statically linked LLVM); using the matching opt:"
      echo "      $candidate"
      OPT="$candidate"
    fi
  fi
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/funfuse_test.XXXXXX")"
cleanup() {
  if [ "${KEEP:-0}" = 1 ]; then
    echo "work directory kept: $WORK"
  else
    rm -rf "$WORK"
  fi
}
trap cleanup EXIT

pass=0
fail=0

record() { # record <status> <message>
  if [ "$1" = PASS ]; then pass=$((pass + 1)); else fail=$((fail + 1)); fi
  printf '[%s] %s\n' "$1" "$2"
}

echo "== FuncFuse v3.1 test =="
echo "plugin: $SO"
echo "clang : $CLANG"
echo "opt   : $OPT"
echo "seed  : $SEED"
echo

# 1) baseline bitcode
if ! "$CLANG" -O2 -emit-llvm -c "$HERE/fuse_test.c" -o "$WORK/base.bc" 2>"$WORK/clang.log"; then
  record FAIL "compile test/fuse_test.c to -O2 bitcode"
  cat "$WORK/clang.log"
  exit 1
fi
record PASS "compile test/fuse_test.c to -O2 bitcode"

# 2) run the pass
#    The pass seeds pairing with a hash of the module identifier, which LLVM
#    takes from the input path. Running opt on the relative name "base.bc"
#    from inside $WORK keeps the module id stable, so the pairing is
#    reproducible across runs and machines.
if ! ( cd "$WORK" && FUSION_SEED="$SEED" FUSION_COVERAGE_DETAIL=1 \
       "$OPT" -load-pass-plugin="$SO" -passes="$PASS_NAME" \
       base.bc -o fused.bc 2>fusion.log ); then
  record FAIL "run func-fuse-v3.1"
  echo "--- diagnostics ---"
  grep -m3 -E "LLVM ERROR|CommandLine Error|registered more than once" \
       "$WORK/fusion.log" 2>/dev/null || tail -3 "$WORK/fusion.log"
  echo "---"
  if [ -n "$plugin_llvm_lib" ]; then
    echo "hint: this plugin links $(basename "$plugin_llvm_lib") ($plugin_llvm_lib)."
    echo "      Load it with the opt from the same LLVM installation, e.g."
    echo "      OPT=$(dirname "$(dirname "$plugin_llvm_lib")")/bin/opt \\"
    echo "        bash test/run_test.sh"
  else
    echo "hint: load the plugin with the opt from the same LLVM 14 build"
    echo "      that built it (or rebuild with --rebuild)."
  fi
  exit 1
fi
record PASS "run func-fuse-v3.1"

# 3) verifier
if "$OPT" -passes=verify "$WORK/fused.bc" -o /dev/null 2>"$WORK/verify.log"; then
  record PASS "LLVM verifier accepts the fused module"
else
  record FAIL "LLVM verifier rejected the fused module"
  cat "$WORK/verify.log"
fi

# 4) statistics from the fused IR and the pass log
"$OPT" -S "$WORK/fused.bc" -o "$WORK/fused.ll" 2>/dev/null
n_def=$(grep -c '^define .*_fusion(' "$WORK/fused.ll" 2>/dev/null || true)
n_calls=$(grep -c 'call .*_fusion(' "$WORK/fused.ll" 2>/dev/null || true)
n_disp=$(grep -c 'fusion\.ctrl' "$WORK/fused.ll" 2>/dev/null || true)
n_cross=$(grep -c 'fusion\.cross' "$WORK/fused.ll" 2>/dev/null || true)
n_pairs=$(grep -c '\[func-fusion-pair\]' "$WORK/fusion.log" 2>/dev/null || true)
n_ok=$(grep -c 'ok=1' "$WORK/fusion.log" 2>/dev/null || true)

echo
echo "fused function definitions         : $n_def"
echo "call sites rewritten to fused fns  : $n_calls"
echo "fusion pairs reported              : $n_pairs (ok: $n_ok)"
echo "GF(2) dispatcher markers           : $n_disp"
echo "cross-function edge markers        : $n_cross"
if [ "$n_pairs" -gt 0 ]; then
  echo "return-unification categories      :"
  grep -o 'ret=[a-z_]*' "$WORK/fusion.log" | sort | uniq -c | sed 's/^/  /'
  echo "first fused pairs                  :"
  grep '\[func-fusion-pair\]' "$WORK/fusion.log" | head -3 |
    sed 's/ module=[^ ]*//' | sed 's/^/  /'
fi
echo

[ "$n_def" -ge 1 ] && record PASS "at least one function fused ($n_def)" \
                   || record FAIL "no fused function produced"
[ "$n_disp" -ge 1 ] && record PASS "GF(2) dispatcher emitted" \
                    || record FAIL "no GF(2) dispatcher in the fused IR"
[ "$n_cross" -ge 1 ] && record PASS "cross-function interleaving emitted" \
                     || record FAIL "no cross-function edge in the fused IR"

# 5) build and run both binaries
if ! "$CLANG" -O0 "$WORK/base.bc" -o "$WORK/base" 2>"$WORK/cc_base.log"; then
  record FAIL "build baseline binary"
  exit 1
fi
if ! "$CLANG" -O0 "$WORK/fused.bc" -o "$WORK/fused" 2>"$WORK/cc_fused.log"; then
  record FAIL "build fused binary"
  cat "$WORK/cc_fused.log"
  exit 1
fi
record PASS "build baseline and fused binaries"

"$WORK/base" >"$WORK/base.out" 2>&1; rc_base=$?
"$WORK/fused" >"$WORK/fused.out" 2>&1; rc_fused=$?

if diff -q "$WORK/base.out" "$WORK/fused.out" >/dev/null 2>&1; then
  record PASS "fused binary produces identical output"
else
  record FAIL "fused binary output differs"
  diff -u "$WORK/base.out" "$WORK/fused.out" | head -20
fi

if [ "$rc_base" -eq "$rc_fused" ]; then
  record PASS "identical exit status (both $rc_base)"
else
  record FAIL "exit status differs (baseline $rc_base, fused $rc_fused)"
fi

if grep -q 'self_check=OK' "$WORK/fused.out"; then
  record PASS "program self-check passes after fusion"
else
  record FAIL "program self-check failed after fusion"
fi

# 6) attack-experiment knobs (paper Sections 5.5/5.6)
echo
echo "-- attack-experiment knobs --"

if ( cd "$WORK" && FUSION_SEED="$SEED" FUSION_DISABLE_CROSS_EDGES=1 \
     "$OPT" -load-pass-plugin="$SO" -passes="$PASS_NAME" \
     base.bc -o nocross.bc 2>nocross.log ); then
  "$OPT" -S "$WORK/nocross.bc" -o "$WORK/nocross.ll" 2>/dev/null
  n_x=$(grep -c 'fusion\.cross' "$WORK/nocross.ll" 2>/dev/null || true)
  if [ "$n_x" -eq 0 ] &&
     "$OPT" -passes=verify "$WORK/nocross.bc" -o /dev/null 2>/dev/null; then
    record PASS "FUSION_DISABLE_CROSS_EDGES=1 emits no cross-function edges"
  else
    record FAIL "FUSION_DISABLE_CROSS_EDGES=1 still emitted $n_x cross markers"
  fi
  if "$CLANG" -O0 "$WORK/nocross.bc" -o "$WORK/nocross" 2>/dev/null &&
     "$WORK/nocross" >"$WORK/nocross.out" 2>&1 &&
     diff -q "$WORK/base.out" "$WORK/nocross.out" >/dev/null 2>&1; then
    record PASS "p = 0 configuration preserves program behavior"
  else
    record FAIL "p = 0 configuration changes program behavior"
  fi
else
  record FAIL "run the pass with FUSION_DISABLE_CROSS_EDGES=1"
fi

if ( cd "$WORK" && FUSION_SEED="$SEED" FUSION_SHARE_PARAMS=0 \
     FUSION_COVERAGE_DETAIL=1 \
     "$OPT" -load-pass-plugin="$SO" -passes="$PASS_NAME" \
     base.bc -o noshare.bc 2>noshare.log ); then
  sums=$(awk '{for(i=1;i<=NF;i++){split($i,kv,"=");
                  if(kv[1]=="a_args")a+=kv[2];
                  if(kv[1]=="b_args")b+=kv[2];
                  if(kv[1]=="fused_args")f+=kv[2]}}
              END{print a+0, b+0, f+0}' "$WORK/noshare.log")
  read -r a_args b_args f_args <<<"$sums"
  if [ "$f_args" -eq $((a_args + b_args)) ] && [ "$f_args" -gt 0 ] &&
     "$OPT" -passes=verify "$WORK/noshare.bc" -o /dev/null 2>/dev/null; then
    record PASS "FUSION_SHARE_PARAMS=0 disables parameter sharing (fused_args = a_args + b_args = $f_args)"
  else
    record FAIL "FUSION_SHARE_PARAMS=0 did not disable sharing (a=$a_args b=$b_args fused=$f_args)"
  fi
  if "$CLANG" -O0 "$WORK/noshare.bc" -o "$WORK/noshare" 2>/dev/null &&
     "$WORK/noshare" >"$WORK/noshare.out" 2>&1 &&
     diff -q "$WORK/base.out" "$WORK/noshare.out" >/dev/null 2>&1; then
    record PASS "no-parameter-sharing configuration preserves program behavior"
  else
    record FAIL "no-parameter-sharing configuration changes program behavior"
  fi
else
  record FAIL "run the pass with FUSION_SHARE_PARAMS=0"
fi

echo
echo "== summary: $pass passed, $fail failed =="
if [ "$fail" -ne 0 ]; then
  echo "RESULT: FAIL"
  exit 1
fi
echo "RESULT: PASS"
exit 0
