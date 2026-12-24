#!/usr/bin/env bash
# build_pkg.sh <pkg> <level> <variant> [--force]
#
# Builds one (package, opt-level, variant) into work/<pkg>-<level>-<variant>/,
# then runs the size measurements. Resumable: skips when the .done marker
# exists. Variants: base | mean | domtree | ollvm.
#
# Pinned toolchain (LLVM 14.0.6):
#   clang: /usr/local/bin/clang   (bitcode gen + codegen)
#   opt:   llvm-14-shared/install/bin/opt   (shared LLVM — loads the plugin)

set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PKG="$1"; LEVEL="$2"; VARIANT="$3"; FORCE="${4:-}"

WRAP="$ROOT/scripts/cc-wrapper.sh"
PLUGIN="${OBF_PLUGIN:-$ROOT/plugin/build_linux/Obfuscation.so}"
BINDIR="${LLVM_BIN:-/usr/local/bin}"
OPT_BIN="${OPT_BIN:-$BINDIR/opt}"
WORK="${FUNFUSE_WORK:-$ROOT/work}"
WORKDIR="$WORK/$PKG-$LEVEL-$VARIANT"
RESULTS="${FUNFUSE_RESULTS:-$ROOT/results}"
MARKER="$RESULTS/.done/$PKG.$LEVEL.$VARIANT.done"
LOG="$RESULTS/logs/$PKG.$LEVEL.$VARIANT.log"

export WRAPPER_PLUGIN="$PLUGIN" WRAPPER_OPT="$LEVEL" WRAPPER_VARIANT="$VARIANT" \
       WRAPPER_LOG="$LOG" WRAPPER_BINDIR="$BINDIR" WRAPPER_OPT_BIN="$OPT_BIN" \
       PATH="$BINDIR:$PATH"
# flattening miscompiles binutils' build-time generator sysinfo (segfault
# at build time; bcf/sub/ollvm variants are unaffected) — compile sysinfo
# and its generated lexer unobfuscated in the fla variant only
[ "$PKG" = "binutils" ] && { [ "$VARIANT" = "fla" ] || [ "$VARIANT" = "ollvm" ]; } && \
  export WRAPPER_SKIP_SUBSTR="sysinfo;syslex"
[ "$VARIANT" = "domtree" ] && export OBF_STRATEGY=domtree
export OBF_SEED=42
# param-count experiment: append per-function boundary counts to this file
[ -n "${PARAM_DUMP:-}" ] && export OBF_PARAM_DUMP="$PARAM_DUMP"
# Khaos-Fis variant: plugin path, persistent splits (no re-inline),
# and per-extraction argument-count dump
[ "$VARIANT" = "khaos" ] && export KH_FIS_INLINE=0
[ -n "${KH_PARAM_DUMP:-}" ] && export KH_PARAM_DUMP="$KH_PARAM_DUMP"
export WRAPPER_KHAOS_PLUGIN="$ROOT/khaos_plugin.so"

DATASET_SRC="${DATASET_SRC:-$ROOT/dataset_src}"
TARBALL=$(ls "$DATASET_SRC"/$PKG-*.tar.* "$DATASET_SRC"/$PKG-*.zip 2>/dev/null | head -1)
SRCNAME=""   # extracted dir name inside WORKDIR

if [ -f "$MARKER" ] && [ "$FORCE" != "--force" ]; then
  echo "[skip] $PKG $LEVEL $VARIANT (done)"
  exit 0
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
    zlib)
      # zlib configure takes CC/CFLAGS via ENV, not argv
      cd "$SRCNAME" && CC="$WRAP" CFLAGS="-O${level_cc#O}" \
        ./configure --static >>"$LOG" 2>&1
      make -j56 >>"$LOG" 2>&1 ;;
    lua)
      cd "$SRCNAME" && make -j56 linux CC="$WRAP" MYCFLAGS="-$level_cc" >>"$LOG" 2>&1 ;;
    coreutils)
      cd "$SRCNAME" && ./configure CC="$WRAP" CFLAGS="-$level_cc" --quiet >>"$LOG" 2>&1
      make -j56 >>"$LOG" 2>&1 ;;
    binutils)
      mkdir -p "$SRCNAME/b" && cd "$SRCNAME/b"
      ../configure CC="$WRAP" CFLAGS="-$level_cc" --disable-werror --quiet >>"$LOG" 2>&1
      make -j56 >>"$LOG" 2>&1 ;;
    curl)
      cd "$SRCNAME" && ./configure CC="$WRAP" CFLAGS="-$level_cc" --disable-shared \
        --without-ssl --without-libidn2 --without-zstd --without-brotli \
        --without-libpsl --disable-ldap --quiet >>"$LOG" 2>&1
      make -j56 >>"$LOG" 2>&1 ;;
    libxml2)
      cd "$SRCNAME" && ./configure CC="$WRAP" CFLAGS="-$level_cc" --disable-shared \
        --without-python --without-lzma --quiet >>"$LOG" 2>&1
      make -j56 >>"$LOG" 2>&1 ;;
    libpng)
      cd "$SRCNAME" && ./configure CC="$WRAP" CFLAGS="-$level_cc" --disable-shared --quiet >>"$LOG" 2>&1
      make -j56 >>"$LOG" 2>&1 ;;
    libpcap)
      # static libpcap.a must not carry unresolved external deps
      # (breaks tcpdump's -lpcap link test): disable every optional module
      cd "$SRCNAME" && ./configure CC="$WRAP" CFLAGS="-$level_cc" --disable-shared \
        --disable-dbus --disable-bluetooth --disable-rdma --disable-usb \
        --disable-netmap --without-libnl --enable-remote --prefix="$WORK/install" --quiet >>"$LOG" 2>&1
      make -j56 >>"$LOG" 2>&1
      make install >>"$LOG" 2>&1 ;;
    tcpdump)
      cd "$SRCNAME" && ./configure CC="$WRAP" CFLAGS="-$level_cc" \
        CPPFLAGS="-I$WORK/install/include" LDFLAGS="-L$WORK/install/lib" --quiet >>"$LOG" 2>&1
      make -j56 >>"$LOG" 2>&1
      # copy a test pcap for the runtime benchmark (once)
      [ -f "$ROOT/bench_inputs/zmtp1.pcap" ] || \
        cp "$SRCNAME/tests/zmtp1.pcap" "$ROOT/bench_inputs/zmtp1.pcap" 2>/dev/null || true ;;
    sqlite)
      # sqlite's autosetup configure reads CC/CFLAGS from the environment
      cd "$SRCNAME" && CC="$WRAP" CFLAGS="-$level_cc" ./configure --disable-shared --quiet >>"$LOG" 2>&1
      # sqlite's Makefile compiles shell.c+sqlite3.c directly into the binary;
      # multi-input compiles bypass the wrapper, so after `make sqlite3`
      # (which generates the amalgamation) rebuild per-TU objects through
      # the wrapper — also produces the .o files CER matching needs
      make -j56 sqlite3 >>"$LOG" 2>&1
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
      make -j56 build_libs >>"$LOG" 2>&1
      make -j56 build_apps >>"$LOG" 2>&1 ;;
    leveldb)
      cd "$SRCNAME" && cmake -S . -B build -G Ninja \
        -DCMAKE_C_COMPILER="$WRAP" -DCMAKE_CXX_COMPILER="$ROOT/scripts/cxx-wrapper.sh" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE="" \
        -DCMAKE_CXX_FLAGS_RELEASE="" -DLEVELDB_BUILD_TESTS=OFF \
        -DLEVELDB_BUILD_BENCHMARKS=OFF >/dev/null
      ninja -C build >>"$LOG" 2>&1
      # build the un-obfuscated benchmark driver against this variant's lib
      "$BINDIR/clang++" -O2 -std=c++14 "$ROOT/scripts/leveldb_driver.cc" \
        -I"$SRCNAME/include" "$SRCNAME/build/libleveldb.a" -lpthread \
        -o "$WORKDIR/leveldb-driver" >>"$LOG" 2>&1 ;;
  esac
  local rc=$?
  return $rc
}

measure() {
  local base="$WORK/$PKG-$LEVEL-base"
  if [ "$VARIANT" = "base" ]; then
    return 0   # base carries no ratios; CER/segments are measured by obf variants
  fi
  [ ! -d "$base" ] && { echo "baseline missing: $base"; return 1; }
  local khmap=""
  [ "$VARIANT" = "khaos" ] && [ -n "${KH_PARAM_DUMP:-}" ] && khmap="--khaos-map $KH_PARAM_DUMP"
  python3 "$ROOT/scripts/measure_cer.py" \
    --baseline "$base" --obf "$WORKDIR" --pkg "$PKG" --level "$LEVEL" \
    --variant "$VARIANT" --out "$RESULTS/cer/$PKG.$LEVEL.$VARIANT.csv" \
    $khmap >>"$LOG" 2>&1 || true

  # segment-level ratios on the primary executable
  local exe_rel=""
  case "$PKG" in
    zlib)      exe_rel="minigzip" ;;
    lua)       exe_rel="src/lua" ;;
    coreutils) exe_rel="src/ls" ;;
    binutils)  exe_rel="binutils/objdump" ;;
    curl)      exe_rel="src/curl" ;;
    libxml2)   exe_rel="xmllint" ;;
    libpng)    exe_rel="pngtest" ;;
    tcpdump)   exe_rel="tcpdump" ;;
    sqlite)    exe_rel="sqlite3" ;;
    openssl)   exe_rel="apps/openssl" ;;
    leveldb)   exe_rel="leveldb-driver" ;;
  esac
  local b_exe="" o_exe=""
  [ -n "$exe_rel" ] && b_exe=$(find -L "$base" -type f -name "$(basename "$exe_rel")" | head -1)
  [ -n "$exe_rel" ] && o_exe=$(find "$WORKDIR" -type f -name "$(basename "$exe_rel")" | head -1)
  if [ -n "$b_exe" ] && [ -n "$o_exe" ]; then
    python3 "$ROOT/scripts/measure_segments.py" \
      --base-exe "$b_exe" --obf-exe "$o_exe" --pkg "$PKG" --level "$LEVEL" \
      --variant "$VARIANT" --out "$RESULTS/segments/$PKG.$LEVEL.$VARIANT.csv" \
      --objsum-base "$base" --objsum-obf "$WORKDIR" >>"$LOG" 2>&1 || true
  else
    python3 "$ROOT/scripts/measure_segments.py" \
      --pkg "$PKG" --level "$LEVEL" --variant "$VARIANT" \
      --out "$RESULTS/segments/$PKG.$LEVEL.$VARIANT.csv" \
      --objsum-base "$base" --objsum-obf "$WORKDIR" >>"$LOG" 2>&1 || true
  fi
}

# expected build artifact — guards against silent no-op builds
# (e.g. zlib's unconfigured Makefile exits 0 after printing a message)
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
  zlib)      artifact_check "minigzip" || exit 1 ;;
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

measure

# marker with metadata
{
  echo "pkg=$PKG level=$LEVEL variant=$VARIANT"
  echo "tarball=$TARBALL"
  echo "srcname=$SRCNAME_REL"
  echo "clang=$("$BINDIR/clang" --version | head -1)"
  echo "opt=$("$OPT_BIN" --version | head -1)"
  grep -c "OPT-FALLBACK" "$LOG" | sed 's/^/opt_fallbacks=/'
  grep -c "OPT-TIMEOUT" "$LOG" | sed 's/^/opt_timeouts=/'
} > "$MARKER"
echo "[done] $PKG $LEVEL $VARIANT"
