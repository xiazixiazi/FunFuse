#!/usr/bin/env bash
# run_overhead.sh [pkg...] — reproduce the program-size and runtime overhead
# measurements (Code Expansion Ratio and execution-time ratio).
#
# Size:  per-fused-.o .text ratio + all-ELF .text / stripped-size ratios
# Runtime: representative ELF per package (measure_runtime.py) and the
#          multi-tool workloads for coreutils/binutils (measure_multitool_runtime.py)
#
# Build trees are reused from the coverage experiment
# (work/<pkg>-<level>-{base,fused}); missing ones are built through
# experiments/coverage/build_pkg.sh.
#
# Usage:
#   bash experiments/overhead/run_overhead.sh
#   bash experiments/overhead/run_overhead.sh curl lua
#
# Environment: LLVM_BIN, OPT_BIN, FUSE_PLUGIN, DATASET_SRC, FUNFUSE_WORK,
# FUNFUSE_INPUTS, FUNFUSE_RESULTS, JOBS (see README.md).

set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
COV="$HERE/../coverage"
PKGS="${*:-sqlite lua coreutils binutils curl libxml2 libpng tcpdump openssl leveldb}"
LEVEL="${LEVEL:-O2}"
OUT="${FUNFUSE_RESULTS:-$ROOT/results/overhead}"
WORK="${FUNFUSE_WORK:-$ROOT/work}"
INPUTS="${FUNFUSE_INPUTS:-$ROOT/bench_inputs}"

export FUNFUSE_WORK="$WORK" FUNFUSE_INPUTS="$INPUTS" FUNFUSE_RESULTS="$OUT"

# 1. deterministic workload inputs
if [ ! -f "$INPUTS/big.txt" ] || [ ! -f "$INPUTS/zmtp1.pcap" ]; then
  echo "== generating benchmark inputs into $INPUTS"
  python3 "$HERE/gen_inputs.py" --outdir "$INPUTS" || exit 1
fi

mkdir -p "$OUT/size/obj_ratio" "$OUT/size/elf_ratio" "$OUT/runtime"

need_build() {
  [ -d "$WORK/$1-$LEVEL-base" ] && [ -d "$WORK/$1-$LEVEL-fused" ]
}

# static libpcap is needed to build/link tcpdump
if [[ " $PKGS " == *" tcpdump "* ]]; then
  if [ ! -d "$WORK/libpcap-$LEVEL-base" ]; then
    bash "$COV/build_pkg.sh" libpcap "$LEVEL" base || exit 1
  fi
fi

for p in $PKGS; do
  echo "================ $p ================"
  if ! need_build "$p"; then
    echo "== building $p ($LEVEL base + fused)"
    bash "$COV/build_pkg.sh" "$p" "$LEVEL" base  || exit 1
    bash "$COV/build_pkg.sh" "$p" "$LEVEL" fused || exit 1
  fi
  B="$WORK/$p-$LEVEL-base"
  V="$WORK/$p-$LEVEL-fused"

  # 2. code-size metrics
  python3 "$HERE/measure_fused_objs.py" \
    --pkg "$p" --base-tree "$B" --obf-tree "$V" --outdir "$OUT/size/obj_ratio" \
    || echo "[warn] measure_fused_objs failed for $p"
  python3 "$HERE/measure_all_elfs.py" \
    --pkg "$p" --base-tree "$B" --obf-tree "$V" --outdir "$OUT/size/elf_ratio" \
    || echo "[warn] measure_all_elfs failed for $p"
done

python3 "$HERE/aggregate_size.py" --root "$OUT/size"

# 3. runtime on representative ELFs
PKGS_COMMA="$(echo $PKGS | tr ' ' ',')"
python3 "$HERE/measure_runtime.py" --level "$LEVEL" \
  --packages "$PKGS_COMMA" --outdir "$OUT/runtime" || true

# 4. multi-tool runtime for coreutils / binutils when they are in the subset
for p in coreutils binutils; do
  if [[ " $PKGS " == *" $p "* ]] && need_build "$p"; then
    python3 "$HERE/measure_multitool_runtime.py" --pkg "$p" --level "$LEVEL" \
      --outdir "$OUT/runtime/multitool/$p" || true
  fi
done

echo "[done] overhead results under $OUT"
