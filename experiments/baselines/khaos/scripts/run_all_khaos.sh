#!/usr/bin/env bash
# run_all_khaos.sh [level] — Khaos baseline (fis+fus) across the package half
#
# Package half (sqlite excluded): lua coreutils libpng openssl curl
# (zlib reported separately). Metrics: .text ratio + stripped ELF file size
# ratio. Data goes to work_khaos/ and results_khaos/ (v1.0 tree untouched).
# Usage: scripts/run_all_khaos.sh O2
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LEVEL="${LEVEL:-O2}"
if [ $# -gt 0 ] && [ "${1#O}" != "$1" ]; then LEVEL="$1"; shift; fi

PKGS="${*:-lua coreutils libpng openssl curl}"

for PKG in $PKGS; do
  echo "########## $PKG @ $LEVEL (khaos baseline) ##########"
  for V in base khaos; do
    if [ -f "$ROOT/results_khaos/.done/$PKG.$LEVEL.$V.done" ]; then
      echo "[skip build] $PKG $V (done)"
      continue
    fi
    "$ROOT/scripts/build_pkg_khaos.sh" "$PKG" "$LEVEL" "$V" \
      || { echo "[FAIL build] $PKG $V"; continue; }
  done
  "$ROOT/scripts/run_report_khaos.sh" "$PKG" "$LEVEL" \
    || echo "[FAIL report] $PKG"
done

echo "########## summary ##########"
python3 "$ROOT/scripts/make_summary_khaos.py" zlib lua coreutils libpng openssl curl "$LEVEL" \
  > "$ROOT/results_khaos/report_summary_${LEVEL}_khaos.md"
cat "$ROOT/results_khaos/report_summary_${LEVEL}_khaos.md"
