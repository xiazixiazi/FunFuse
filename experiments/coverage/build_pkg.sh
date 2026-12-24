#!/usr/bin/env bash
# build_pkg.sh <pkg> <level> <variant> [--force]
#
# Builds one benchmark (package, optimization level, variant) through the
# per-TU wrapper of the coverage experiment:
#   base  — plain clang build (reference)
#   fused — clang -O<level> -emit-llvm -> opt -passes=func-fuse-v3.1
#           -> clang -O0 -c, with FUSION_COVERAGE_STATS/DETAIL inherited
#           from the caller
#
# Layout (all configurable through environment variables):
#   dataset_src/            benchmark source archives ($DATASET_SRC)
#   work/<pkg>-<lvl>-<var>/ extracted + built tree ($FUNFUSE_WORK)
#   results/coverage/       logs, markers, aggregated stats ($FUNFUSE_RESULTS)
#
# Environment:
#   LLVM_BIN            clang/clang++ bin dir (default /usr/local/bin)
#   OPT_BIN             opt that can load FuncFuseV31.so (default $LLVM_BIN/opt)
#   FUSE_PLUGIN         plugin path (default <repo>/FuncFuseV31.so)
#   DATASET_SRC         directory with the source archives (default <repo>/dataset_src)
#   FUNFUSE_WORK        build tree root (default <repo>/work)
#   FUNFUSE_RESULTS     result root (default <repo>/results/coverage)
#   JOBS                parallel make jobs (default nproc)
#
# Usage:
#   FUSION_COVERAGE_STATS=1 FUSION_COVERAGE_DETAIL=1 \
#     experiments/coverage/build_pkg.sh curl O2 fused

set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
PKG="$1"; LEVEL="$2"; VARIANT="$3"; FORCE="${4:-}"

WRAP="$HERE/cc-wrapper.sh"
CXXWRAP="$HERE/cxx-wrapper.sh"
FUSE_PLUGIN="${FUSE_PLUGIN:-$ROOT/FuncFuseV31.so}"
BINDIR="${LLVM_BIN:-/usr/local/bin}"
OPT_BIN="${OPT_BIN:-$BINDIR/opt}"
DATASET_SRC="${DATASET_SRC:-$ROOT/dataset_src}"
WORK="${FUNFUSE_WORK:-$ROOT/work}"
RESULTS="${FUNFUSE_RESULTS:-$ROOT/results/coverage}"
JOBS="${JOBS:-$(nproc)}"

WORKDIR="$WORK/$PKG-$LEVEL-$VARIANT"
MARKER="$RESULTS/.done/$PKG.$LEVEL.$VARIANT.done"
LOG="$RESULTS/logs/$PKG.$LEVEL.$VARIANT.log"

case "$VARIANT" in
  base|fused) ;;
  *) echo "[FAIL] unknown variant '$VARIANT' (use base|fused)"; exit 1 ;;
esac
[ "$VARIANT" = "fused" ] && [ ! -f "$FUSE_PLUGIN" ] && {
  echo "[FAIL] fuse plugin missing: $FUSE_PLUGIN"
  echo "       build it: cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DLLVM_DIR=/path/to/llvm-14/lib/cmake/llvm -S $ROOT -B $ROOT/build && ninja -C $ROOT/build"
  exit 1
}

# Pass the wrapper configuration to every compiler invocation.
export WRAPPER_OPT="$LEVEL" WRAPPER_VARIANT="$VARIANT" WRAPPER_LOG="$LOG" \
       WRAPPER_BINDIR="$BINDIR" WRAPPER_OPT_BIN="$OPT_BIN" \
       FUSE_PLUGIN="$FUSE_PLUGIN" PATH="$BINDIR:$PATH"

# Per-TU pass log so parallel make does not interleave the
# [func-fusion-cov]/[func-fusion-pair]/[func-fusion-stats] lines.
if [ "$VARIANT" = "fused" ]; then
  export WRAPPER_TU_LOG_DIR="$RESULTS/logs/tu.$PKG.$LEVEL.$VARIANT"
fi

TARBALL=$(ls "$DATASET_SRC"/$PKG-*.tar.* "$DATASET_SRC"/$PKG-*.zip 2>/dev/null | head -1)
SRCNAME=""   # extracted directory inside WORKDIR

if [ -f "$MARKER" ] && [ "$FORCE" != "--force" ]; then
  echo "[skip] $PKG $LEVEL $VARIANT (done)"
  exit 0
fi
if [ -z "$TARBALL" ]; then
  echo "[FAIL] no source archive for $PKG under $DATASET_SRC"
  exit 1
fi

mkdir -p "$WORK" "$RESULTS/logs" "$RESULTS/.done"
rm -rf "$WORKDIR"; mkdir -p "$WORKDIR"
: > "$LOG"

extract() {
  case "$TARBALL" in
    *.zip)  unzip -q "$TARBALL" -d "$WORKDIR" ;;
    *.tar.xz|*.tar.gz|*.tgz) tar -xf "$TARBALL" -C "$WORKDIR" ;;
  esac
  SRCNAME=$(find "$WORKDIR" -mindepth 1 -maxdepth 1 -type d | head -1)
}

build() {
  local level_cc="${WRAPPER_OPT}"
  case "$PKG" in
    lua)
      cd "$SRCNAME" && make -j"$JOBS" linux CC="$WRAP" MYCFLAGS="-$level_cc" >>"$LOG" 2>&1 ;;
    coreutils)
      cd "$SRCNAME" && ./configure CC="$WRAP" CFLAGS="-$level_cc" --quiet >>"$LOG" 2>&1
      make -j"$JOBS" >>"$LOG" 2>&1 ;;
    binutils)
      mkdir -p "$SRCNAME/b" && cd "$SRCNAME/b"
      ../configure CC="$WRAP" CFLAGS="-$level_cc" --disable-werror --quiet >>"$LOG" 2>&1
      make -j"$JOBS" >>"$LOG" 2>&1 ;;
    curl)
      cd "$SRCNAME" && ./configure CC="$WRAP" CFLAGS="-$level_cc" --disable-shared \
        --without-ssl --without-libidn2 --without-zstd --without-brotli \
        --without-libpsl --disable-ldap --quiet >>"$LOG" 2>&1
      make -j"$JOBS" >>"$LOG" 2>&1 ;;
    libxml2)
      cd "$SRCNAME" && ./configure CC="$WRAP" CFLAGS="-$level_cc" --disable-shared \
        --without-python --without-lzma --quiet >>"$LOG" 2>&1
      make -j"$JOBS" >>"$LOG" 2>&1 ;;
    libpng)
      cd "$SRCNAME" && ./configure CC="$WRAP" CFLAGS="-$level_cc" --disable-shared --quiet >>"$LOG" 2>&1
      make -j"$JOBS" >>"$LOG" 2>&1 ;;
    libpcap)
      # static libpcap.a must not carry unresolved external deps
      # (breaks tcpdump's -lpcap link test): disable every optional module
      cd "$SRCNAME" && ./configure CC="$WRAP" CFLAGS="-$level_cc" --disable-shared \
        --disable-dbus --disable-bluetooth --disable-rdma --disable-usb \
        --disable-netmap --without-libnl --prefix="$WORK/install" --quiet >>"$LOG" 2>&1
      make -j"$JOBS" >>"$LOG" 2>&1
      make install >>"$LOG" 2>&1 ;;
    tcpdump)
      cd "$SRCNAME" && ./configure CC="$WRAP" CFLAGS="-$level_cc" \
        CPPFLAGS="-I$WORK/install/include" LDFLAGS="-L$WORK/install/lib" --quiet >>"$LOG" 2>&1
      make -j"$JOBS" >>"$LOG" 2>&1 ;;
    sqlite)
      # sqlite's autosetup configure reads CC/CFLAGS from the environment
      cd "$SRCNAME" && CC="$WRAP" CFLAGS="-$level_cc" ./configure --disable-shared --quiet >>"$LOG" 2>&1
      # sqlite's Makefile compiles shell.c+sqlite3.c directly into the binary;
      # multi-input compiles bypass the wrapper, so after `make sqlite3`
      # (which generates the amalgamation) rebuild per-TU objects through
      # the wrapper
      make -j"$JOBS" sqlite3 >>"$LOG" 2>&1
      DEFS="-DNDEBUG -fPIC -DSQLITE_ENABLE_MATH_FUNCTIONS -DSQLITE_ENABLE_PERCENTILE \
            -DSQLITE_HAVE_ZLIB=1 -DSQLITE_THREADSAFE=1 -D_HAVE_SQLITE_CONFIG_H \
            -DBUILD_sqlite -I. -I./src -I./ext/rtree -I./ext/icu -I./ext/fts3 \
            -I./ext/session -I./ext/misc"
      LDEFS="-DHAVE_READLINE=1 -DSQLITE_DQS=0 -DSQLITE_ENABLE_BYTECODE_VTAB \
             -DSQLITE_ENABLE_DBPAGE_VTAB -DSQLITE_ENABLE_DBSTAT_VTAB \
             -DSQLITE_ENABLE_EXPLAIN_COMMENTS -DSQLITE_ENABLE_FTS4 \
             -DSQLITE_ENABLE_OFFSET_SQL_FUNC -DSQLITE_ENABLE_RTREE \
             -DSQLITE_ENABLE_STMTVTAB -DSQLITE_ENABLE_UNKNOWN_SQL_FUNCTION \
             -DSQLITE_OMIT_READLINE_COMPLETION -DSQLITE_STRICT_SUBTYPE=1"
      "$WRAP" $DEFS -c sqlite3.c -o sqlite3.o >>"$LOG" 2>&1
      "$WRAP" $DEFS -c shell.c -o shell.o >>"$LOG" 2>&1
      "$BINDIR/clang" shell.o sqlite3.o $LDEFS -rpath /usr/local/lib \
        -lm -lz -lreadline -lncurses -o sqlite3 >>"$LOG" 2>&1 ;;
    openssl)
      # -no-integrated-as: clang 14's IAS rejects openssl's perlasm .s files
      cd "$SRCNAME" && ./config no-shared CC="$WRAP" \
        CFLAGS="-$level_cc -no-integrated-as" >>"$LOG" 2>&1
      # sequential targets: building them together schedules shared .o files
      # twice, racing two wrapper instances on the same .d.tmp depfile
      make -j"$JOBS" build_libs >>"$LOG" 2>&1
      make -j"$JOBS" build_apps >>"$LOG" 2>&1 ;;
    leveldb)
      cd "$SRCNAME" && cmake -S . -B build -G Ninja \
        -DCMAKE_C_COMPILER="$WRAP" -DCMAKE_CXX_COMPILER="$CXXWRAP" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE="" \
        -DCMAKE_CXX_FLAGS_RELEASE="" -DLEVELDB_BUILD_TESTS=OFF \
        -DLEVELDB_BUILD_BENCHMARKS=OFF >/dev/null
      ninja -C build >>"$LOG" 2>&1
      # benchmark driver (compiled unobfuscated; linked against this variant's
      # libleveldb.a) — used by the runtime overhead measurement
      DRIVER="$HERE/../overhead/leveldb_driver.cc"
      if [ -f "$DRIVER" ]; then
        "$BINDIR/clang++" -O2 -std=c++14 "$DRIVER" \
          -I"$SRCNAME/include" "$SRCNAME/build/libleveldb.a" -lpthread \
          -o "$WORKDIR/leveldb-driver" >>"$LOG" 2>&1
      fi ;;
    *)
      echo "[FAIL] unknown package: $PKG"; return 1 ;;
  esac
  return $?
}

# expected build artifact — guards against silent no-op builds
artifact_check() {
  local rel="$1"
  [ -z "$rel" ] && return 0
  local f
  f=$(find "$WORKDIR" -type f -name "$(basename "$rel")" | head -1)
  [ -n "$f" ] || { echo "[FAIL artifact] $PKG $LEVEL $VARIANT: missing $rel"; return 1; }
}

extract || { echo "[FAIL extract] $PKG $LEVEL $VARIANT"; exit 1; }
SRCNAME_REL=$(basename "$SRCNAME")

build || { echo "[FAIL build] $PKG $LEVEL $VARIANT (rc=$?)"; exit 1; }

case "$PKG" in
  lua)       artifact_check "src/lua" || exit 1 ;;
  coreutils) artifact_check "src/ls" || exit 1 ;;
  binutils)  artifact_check "binutils/objdump" || exit 1 ;;
  curl)      artifact_check "src/curl" || exit 1 ;;
  libxml2)   artifact_check "xmllint" || exit 1 ;;
  libpng)    artifact_check "pngtest" || exit 1 ;;
  libpcap)   artifact_check "libpcap.a" || exit 1 ;;
  tcpdump)   artifact_check "tcpdump" || exit 1 ;;
  sqlite)    artifact_check "sqlite3" || exit 1 ;;
  openssl)   artifact_check "apps/openssl" || exit 1 ;;
  leveldb)   artifact_check "libleveldb.a" || exit 1 ;;
esac

# marker with metadata
{
  echo "pkg=$PKG level=$LEVEL variant=$VARIANT"
  echo "tarball=$TARBALL"
  echo "srcname=$SRCNAME_REL"
  echo "clang=$("$BINDIR/clang" --version | head -1)"
  echo "opt=$("$OPT_BIN" --version | head -1)"
  grep -c "OPT-FALLBACK" "$LOG" 2>/dev/null | sed 's/^/opt_fallbacks=/'
  grep -c "OPT-TIMEOUT" "$LOG" 2>/dev/null | sed 's/^/opt_timeouts=/'
} > "$MARKER"
echo "[done] $PKG $LEVEL $VARIANT"
