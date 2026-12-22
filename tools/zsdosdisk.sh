#!/bin/sh
# Build a ZRDOS drive A disk (.ds80) holding the ZSDOS distribution disk's
# programs: ZXD (directory), COPY, FILEATTR, DATSWEEP, ZCAL and the rest.
#
#   tools/zsdosdisk.sh ZSDOS2.ZIP OUT.ds80
#
# ZSDOS2.ZIP is "Distribution disk of assembled executables" from the ZSDOS
# General Public Release (GPL, 30 December 1998):
#   http://www.gaby.de/ftp/pub/cpm/znode51/specials/zsdossrc/zsdos2.zip
# Every file in it goes onto the disk, its GPL text included. Which programs
# work under ZRDOS: docs/howto/zrdos.md.
set -eu
[ $# -eq 2 ] || { echo "usage: $0 ZSDOS2.ZIP OUT.ds80" >&2; exit 2; }
zip=$1 out=$2
case "$out" in *.ds80|*.DS80) ;; *) echo "$0: $out: the name must end in .ds80" >&2; exit 2 ;; esac
[ ! -e "$out" ] || { echo "$0: $out exists; not overwritten" >&2; exit 1; }
here=$(dirname "$0")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
unzip -q "$zip" -d "$tmp"
python3 "$here/cpmdisk.py" new "$out"
for f in "$tmp"/*; do
    [ -f "$f" ] || continue
    name=$(basename "$f" | tr a-z A-Z)
    python3 "$here/cpmdisk.py" put -- "$out" "$f" "$name"
done
python3 "$here/cpmdisk.py" ls "$out" >/dev/null
