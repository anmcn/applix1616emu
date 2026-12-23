#!/bin/bash
# Compile C programs with the original Hi-Tech C compiler, running in the
# emulator (docs/howto/hitech-c.md).
#
#   tools/hitech.sh [-o OUT.xrel] [-r ARGS] [-I DIR] SRC.c [SRC2.c ...] [-- RELCC-FLAGS]
#
# Boots the compiler disk (library disk b150) in the emulator, copies the
# sources to a second floppy, runs relcc there and writes the .xrel (the first
# source's name, or -o). The compiler's messages go to standard output. Every
# .c and .h file in the directories of the sources and of any -I is copied
# to the root of the second floppy (names are upper-cased; the 1616/OS shell
# ignores case; at most about 750 KB in all). -r also runs the program, with
# ARGS ("" for none), once it is built, and prints what it writes to its
# standard output (programs that use syscalls.h's PRINTF; the library's printf
# writes straight to the screen).
#
# Needs: the disk library (docs/howto/disk-library.md; APPLIX_DISKS or
# software/disks), build/emu1616 and python3. Exit status 0 if the .xrel was
# written, 1 if the compiler failed, 2 for a usage or set-up error.
# TIMEOUT (seconds, default 1500) bounds the whole run.
here=$(cd "$(dirname "$0")/.." && pwd)
EMU=${EMU:-$here/build/emu1616}
out=; run=; dirs=(); srcs=(); flags=()
while [ $# -gt 0 ]; do
    case $1 in
    -o) out=$2; shift 2 ;;
    -r) run=${2:-.}; shift 2 ;;
    -I) dirs+=("$2"); shift 2 ;;
    --) shift; flags=("$@"); break ;;
    -*) echo "hitech.sh: unknown option $1" >&2; exit 2 ;;
    *) srcs+=("$1"); shift ;;
    esac
done
[ ${#srcs[@]} -gt 0 ] || { sed -n 2,21p "$0" | sed 's/^# \{0,1\}//' >&2; exit 2; }
[ -x "$EMU" ] || { echo "hitech.sh: $EMU is not built (make)" >&2; exit 2; }
for s in "${srcs[@]}"; do [ -f "$s" ] || { echo "hitech.sh: $s: no such file" >&2; exit 2; }; done

lib=${APPLIX_DISKS:-}
[ -n "$lib" ] || { [ -d "$here/software/disks" ] && lib=$here/software/disks; }
[ -n "$lib" ] || { [ -d "$here/../software/disks" ] && lib=$here/../software/disks; }
[ -n "$lib" ] || { echo "hitech.sh: no disk library (set APPLIX_DISKS)" >&2; exit 2; }
disk=$(python3 "$here/tools/disklib.py" path b150 --lib "$lib") ||
    { echo "hitech.sh: library disk b150 (the Hi-Tech C disk) is not in $lib" >&2; exit 2; }

T=$(mktemp -d) || exit 2
EPID=
cleanup() { [ -n "$EPID" ] && kill "$EPID" 2>/dev/null; wait 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT

# The compiler disk (a writable copy) and the source disk.
cp "$disk" "$T/cc.raw" && chmod u+w "$T/cc.raw"
mkdir "$T/src"
for d in "$(dirname "${srcs[0]}")" "${dirs[@]}"; do
    for f in "$d"/*.[chCH]; do [ -f "$f" ] && cp "$f" "$T/src/"; done
done
for s in "${srcs[@]}"; do cp "$s" "$T/src/"; done
python3 "$here/tools/disklib.py" mkfs "$T/src.raw" "$T/src" --name SRC >/dev/null ||
    { echo "hitech.sh: the sources do not fit on a floppy" >&2; exit 2; }

# The compile runs on the second floppy: the RAM disk (24 KB) is too small for
# the compiler's temporary files. The second command writes the marker.
names=
for s in "${srcs[@]}"; do names="$names $(basename "$s")"; done
base=$(basename "${srcs[0]}"); base=${base%.*}
K="assign /temp /f1\ncd /f1\nrelcc -v ${flags[*]}$names }sa:\n"
[ -z "$run" ] || K="$K$base ${run#.} >sa: }sa:\n"
K="${K}echo DONE >sa:\n"
: > "$T/sa.txt"
"$EMU" --headless --fd0 "$T/cc.raw" --fd1 "$T/src.raw" --seconds 3000 \
    --keys-at 25 --keys "$K" --serial-a "file:$T/sa.txt" >"$T/emu.log" 2>&1 &
EPID=$!
limit=$(( $(date +%s) + ${TIMEOUT:-1500} ))
until grep -q DONE "$T/sa.txt" 2>/dev/null; do
    kill -0 "$EPID" 2>/dev/null || break
    [ "$(date +%s)" -lt "$limit" ] || { echo "hitech.sh: timed out" >&2; break; }
    sleep 1
done
kill "$EPID" 2>/dev/null; wait "$EPID" 2>/dev/null; EPID=

tr -d '\r' < "$T/sa.txt" | grep -v '^DONE$'
[ -n "$out" ] || out=$base.xrel
if python3 "$here/tools/disklib.py" get "$T/src.raw" "/$base.xrel" "$T/out.xrel" >/dev/null 2>&1; then
    cp "$T/out.xrel" "$out"
    echo "hitech.sh: wrote $out ($(stat -c %s "$out") bytes)" >&2
else
    echo "hitech.sh: no $base.xrel was produced" >&2
    exit 1
fi
