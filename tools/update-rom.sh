#!/bin/sh
# Copy a 1616/OS V4.7x build into builtin-rom/, the ROM built into the
# emulator, and print its SHA-256 sums for builtin-rom/README.md.
# usage: tools/update-rom.sh [OS47_DIR]   (default ../os47, after tools/build.sh)
set -e
cd "$(dirname "$0")/.."
src=${1:-../os47}/build
for f in rom47_H.rom rom47_L.rom; do
	[ -f "$src/$f" ] || { echo "update-rom: no $src/$f (run tools/build.sh in the 1616/OS tree)" >&2; exit 1; }
	[ "$(wc -c < "$src/$f")" -eq 65536 ] || { echo "update-rom: $src/$f is not 64 KB" >&2; exit 1; }
done
cp "$src/rom47_H.rom" builtin-rom/1616_U25H.rom
cp "$src/rom47_L.rom" builtin-rom/1616_U26L.rom
sha256sum builtin-rom/1616_U25H.rom builtin-rom/1616_U26L.rom
echo "Update the sums in builtin-rom/README.md, then rebuild (make)."
