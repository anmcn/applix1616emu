#!/bin/bash
# Build a 1616/OS hard disk with a working /bin, /sys and /doc from the disk
# library: docs/howto/system-disk.md describes the contents and how to use it.
#
# usage: tools/mksysdisk.sh [--bridge MRD] OUTDIR
#
# Writes OUTDIR/tree (the host tree) and OUTDIR/drive.img, a whole SCSI drive
# for --scsi 0=: partition 0 is the bootable system (/h0, /s0), partition 1
# an empty work file system (/h1, /s1). mrdrivers is made by the real
# buildmrd in one headless emulator run. Needs the emulator built (make) and
# the library in $APPLIX_DISKS (default ../software/disks).
#
# --bridge MRD adds the host bridge driver (gcc1616's build/bridge.mrd) to the
# system's mrdrivers, so a run with --bridge can copy files and run commands
# through the control socket (docs/bridge.md). Without it the disk is unchanged.
set -euo pipefail

bridge=
if [ "${1:-}" = --bridge ]; then bridge=$(realpath "${2:?--bridge needs the driver file}"); shift 2; fi
out=${1:?usage: tools/mksysdisk.sh [--bridge MRD] OUTDIR}
repo=$(cd "$(dirname "$0")/.." && pwd)
export APPLIX_DISKS=${APPLIX_DISKS:-$repo/../software/disks}
disklib="python3 $repo/tools/disklib.py"
emu=$repo/build/emu1616
SYS_BLOCKS=20480   # 20 MB each; the SSDCC limit is 65535
WORK_BLOCKS=20480

[ -e "$out" ] && { echo "$out exists; not overwritten" >&2; exit 1; }
[ -x "$emu" ] || { echo "$emu not built; run make" >&2; exit 1; }
src=$out/src t=$out/tree
mkdir -p "$src" "$t"/bin "$t"/sys/scsi "$t"/doc/{vi,dde/codes,hd,comms,archive}

for d in a001 a074 a077 a083 a094 b006 b057 b077 sw09 sw20 sw23 sw24 sw31 a095; do
    $disklib get $d / "$src/$d" > /dev/null
done

# put DEST FILE...: copy files into DEST with lower-case names, as 1616/OS
# ignores case and mkfs refuses two names that differ only in case.
put() {
    local dest=$1 f; shift
    for f in "$@"; do
        cp -p "$f" "$dest/$(basename "$f" | tr A-Z a-z)"
    done
}

# /bin. Order matters where a program is on several disks: the later copy
# wins, and each choice below keeps the newest build.
put "$t/bin" $(ls -d "$src"/a083/BIN/* | grep -v -E '/(README|DIFF\.XREL|SORT\.EXEC)$')
put "$t/bin" $(ls -d "$src"/a001/BIN/* | grep -v -E '\.bak$|/sstools\.doc$')
put "$t/bin" $(ls -d "$src"/a077/bin/* | grep -v -E '/fscopy(4\.2)?\.xrel$')
put "$t/bin" "$src"/a083/BIN/find.xrel                   # 1990 build; a001's is 1989
put "$t/bin" "$src"/sw09/VI/VI.EXEC "$src"/sw09/VI/CTAGS.XREL
put "$t/bin" "$src"/b077/BIN/dde.xrel "$src"/b077/BIN/wprint.xrel
put "$t/bin" "$src"/sw24/tools/{du,diskstat,install,mkcd,rvuc,xreltoexec}.xrel
put "$t/bin" "$src"/sw24/ledit/ledit.xrel
put "$t/bin" "$src"/sw31/gnudiff/diff.xrel               # GNU diff, for a083's 1988 diff
put "$t/bin" "$src"/a095/zoo/zoo.xrel "$src"/a095/zmodem/rz.xrel \
    "$src"/a095/zmodem/sz.xrel "$src"/a095/xmodem/xmodem.xrel
put "$t/bin" "$src"/sw23/lharc/lhx.xrel "$src"/sw20/fitz/unzip/unzip.xrel
put "$t/bin" "$src"/a094/cs.xrel                         # Cscript, March 1991; a074's is April 1990

# /sys: the user disk's drivers and sources, the memory board SCSI driver,
# SSEG, the boot program, a build script for mrdrivers and a readme.
put "$t/sys" $(ls -d "$src"/a001/SYS/* | grep -v -i '/makemrd\.shell$')
put "$t/sys/scsi" $(ls -d "$src"/b006/scsi/* | grep -v -E '\.(bak|d)$')
put "$t/sys" "$src"/b057/Support/SSEG.mrd
printf '%s\r\n' \
    '; Build /h0/mrdrivers. Cold start afterwards (syscall .101) to load it.' \
    ';   -r96  96 KB RAM disk       -s100  100 KB system stack' \
    ';   -v64  64 KB video RAM, for MGR and the EGA modes of SSEG' \
    ';   -l40  40 command lines kept for recall' \
    '; scsidvr.mrd is the memory board SCSI driver (/s0 to /s3, SCSI ID 0).' \
    '; Add /h0/sys/sseg.mrd to load SSEG, or /h0/sys/scsi/xscsidvr.mrd for' \
    '; a second drive at ID 1 (/x0 to /x3).' \
    '/h0/bin/buildmrd -r96 -s100 -v64 -l40 -o/h0/mrdrivers /h0/sys/scsi/scsidvr.mrd' \
    > "$t/sys/makemrd.shell"
sed 's/$/\r/' > "$t/sys/readme" <<'EOF'
/h0/sys: system files

makemrd.shell   builds /h0/mrdrivers (type /h0/sys/makemrd). It lists the
                RAM disk, stack and video RAM sizes and the drivers; edit
                it, run it, then cold start (syscall .101).
bootv3          the boot program held in the disk's boot block: it sets the
                floppy step rates and, at a level 0 reset, does "cd" to the
                boot disk and runs autoexec. bootv3.s is its source.
scsi/           the memory board SCSI driver. scsidvr.mrd serves SCSI ID 0
                as /s0 to /s3, xscsidvr.mrd ID 1 as /x0 to /x3; scsiutil
                edits the partition table. scsi.doc is the manual, readme
                the driver's wait state commands (sdriver rw, ww, ...).
sseg.mrd        SSEG 2.7 graphics driver (needs -v64).
*.mrd, *.s      memory resident drivers from the user disk, with sources
                (beep, crtc, pipe, tdos). assign.mrd is for 1616/OS V3:
                V4 has assign built in.

The same partition is /h0 through the disk controller card and /s0 through
the memory board. Use only one of them for writing: autoexec does
"assign /h0 /s0" when the SCSI driver has found the drive, as scsi.doc
advises, and leaves /h0 alone on a machine without the memory board.
EOF

# /doc
put "$t/doc" "$src"/a083/BIN/README "$src"/a083/DOC/GREP.DOC \
    "$src"/a001/BIN/sstools.doc "$src"/a001/diskstat.doc "$src"/sw24/tools/tools.doc
mv "$t/doc/readme" "$t/doc/utilities.doc"
put "$t/doc/vi" "$src"/sw09/VI/{STEVIE.DOC,CTAGS.DOC,README}
put "$t/doc/dde" "$src"/b077/DOCCO/{drdoc,overview,wprint}.doc
put "$t/doc/dde/codes" "$src"/b077/CODES/*
put "$t/doc/hd" "$src"/a077/release_notes/*.doc "$src"/b006/scsi/scsi.doc
put "$t/doc/comms" "$src"/a095/zmodem/zmodem.doc "$src"/a095/xmodem/xmodem.doc
put "$t/doc/archive" "$src"/a095/zoo/zoooo.doc "$src"/sw23/lharc/lhx.man \
    "$src"/sw20/fitz/unzip/unzip.doc
cp -p "$src"/sw24/ledit/readme "$t/doc/ledit.doc"
cp -p "$src"/sw31/gnudiff/README "$t/doc/gnudiff.doc"
cp -p "$src"/a074/cs/cs.doc "$t/doc/cs.doc"                  # Cscript V1.1 manual
boot=$src/a001/SYS/BOOTV3

# .exec files load at the address in their directory entry, which get does
# not keep: read it from the source disks (ls shows load=$ADDR).
loads=()
for d in sw09 a077 a083; do
    while read -r p a; do
        n=$(basename "$p" | tr A-Z a-z)
        [ -f "$t/bin/$n" ] && loads+=(--load "/bin/$n=$a")
    done < <($disklib ls $d / -R | sed -n 's/.* \(\/[^ ]*\) load=\$\([0-9A-F]*\)$/\1 \2/p')
done

# First image: autoexec only builds mrdrivers.
printf '%s\r\n' '/h0/sys/makemrd' > "$t/autoexec.shell"
$disklib mkfs "$out/first.img" "$t" --blocks $SYS_BLOCKS --name system --boot "$boot" "${loads[@]}" > /dev/null
timeout 120 "$emu" --headless --scsi 0="parts:$out/first.img" --seconds 30 > "$out/first.log" 2>&1
$disklib get "$out/first.img" /mrdrivers "$t/mrdrivers" > /dev/null \
    || { echo "buildmrd did not write mrdrivers; see $out/first.log" >&2; exit 1; }
rm "$out/first.img"

printf '%s\r\n' \
    'xpath /h0/bin' \
    'if test +isdir /s0/bin then assign /h0 /s0' \
    'echo "Utilities in /h0/bin, documents in /h0/doc, drivers in /h0/sys"' \
    > "$t/autoexec.shell"
$disklib mkfs "$out/h0.img" "$t" --blocks $SYS_BLOCKS --name system --boot "$boot" "${loads[@]}"
mkdir -p "$out/empty"
$disklib mkfs "$out/h1.img" "$out/empty" --blocks $WORK_BLOCKS --name work
rmdir "$out/empty"
$disklib mkscsi "$out/drive.img" "$out/h0.img" "$out/h1.img"
# The partitions are drive.img@0 and drive.img@1 from here on.
[ -z "$bridge" ] || $disklib mrd add "$out/drive.img@0" "$bridge" > /dev/null
rm "$out/h0.img" "$out/h1.img"
