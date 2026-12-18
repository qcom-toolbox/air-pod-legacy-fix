#!/bin/bash
# Repack the Theos .deb for old on-device dpkg (1.14 on iOS 9):
# - paths must start with "./"
# - data/control must be gzip (no lzma/xz)
set -euo pipefail
cd "$(dirname "$0")"

DEB=$(ls -t packages/*.deb | grep -v -- "-legacy.deb$" | head -1)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

mkdir -p "$WORK/root" "$WORK/control"
dpkg-deb -x "$DEB" "$WORK/root"
dpkg-deb -e "$DEB" "$WORK/control"

mkdir -p "$WORK/root/DEBIAN"
cp -p "$WORK/control/"* "$WORK/root/DEBIAN/"

OUT="packages/$(basename "$DEB" .deb)-legacy.deb"
rm -f "$OUT"
# gzip compression and root ownership; dpkg-deb writes "./" paths
COPYFILE_DISABLE=1 dpkg-deb -Zgzip --root-owner-group -b "$WORK/root" "$OUT" >/dev/null
echo "$OUT"
