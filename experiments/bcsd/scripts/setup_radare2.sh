#!/usr/bin/env bash
# setup_radare2.sh [dest] — fetch radare2 4.5.1 (the version used for the
# BCSD feature extractors) from its GitHub release and unpack it locally.
#
# Default destination: <repo>/tools/radare2 (bin/r2, lib/*.so).
# Sets up nothing system-wide; after unpacking use:
#   export RADARE2_BIN=<dest>/bin RADARE2_LIB=<dest>/lib
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
DEST="${1:-$ROOT/tools/radare2}"
VER="4.5.1"
URL="https://github.com/radareorg/radare2/releases/download/${VER}/radare2-debian-buster_${VER}_amd64.deb"

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
echo "downloading $URL"
curl -fL --retry 3 -o "$tmp/r2.deb" "$URL"
dpkg-deb -x "$tmp/r2.deb" "$tmp/root"
mkdir -p "$DEST"
cp -a "$tmp/root/usr/bin" "$tmp/root/usr/lib" "$tmp/root/usr/share" "$DEST/"
echo "radare2 $VER extracted to $DEST"
echo "export RADARE2_BIN=$DEST/bin RADARE2_LIB=$DEST/lib"
