#!/bin/sh
# Smoke tests: boot the ROM headless and check the display and the serial console.
# Usage: tests/run.sh [--update] [--rom-h FILE --rom-l FILE]
#   With no ROM given, the tests run on the built-in 1616/OS V4.7x.
#   --rom-h, --rom-l   run them on that ROM instead.
#   The screens were recorded with 1616/OS V4.5a, the reference (not
#   distributed; tests/rom-v4.5a.sha256 identifies it). On the reference the
#   whole screen must match and --update may rewrite the hashes; on any
#   other ROM the screen below the banner must match the reference's. The
#   test of the emulator's V4.5a enterproc patch runs on the reference only.
set -e
UPDATE=0 ROM_H= ROM_L=
while [ $# -gt 0 ]; do
    case $1 in
    --update) UPDATE=1 ;;
    --rom-h) ROM_H=$(realpath "$2"); shift ;;
    --rom-l) ROM_L=$(realpath "$2"); shift ;;
    *) echo "usage: tests/run.sh [--update] [--rom-h FILE --rom-l FILE]" >&2; exit 2 ;;
    esac
    shift
done
if { [ -n "$ROM_H" ] && [ -z "$ROM_L" ]; } || { [ -z "$ROM_H" ] && [ -n "$ROM_L" ]; }; then
    echo "tests/run.sh: give both --rom-h and --rom-l" >&2; exit 2
fi
cd "$(dirname "$0")/.."
REFERENCE=0
[ -z "$ROM_H" ] || [ "$(cat "$ROM_H" "$ROM_L" | sha256sum | cut -d' ' -f1)" != "$(cat tests/rom-v4.5a.sha256)" ] ||
    REFERENCE=1
[ "$UPDATE" = 0 ] || [ "$REFERENCE" = 1 ] ||
    { echo "tests/run.sh: --update records the reference V4.5a ROM's screens only" >&2; exit 2; }
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
# The emulator, through a wrapper so that tests which take it as one program
# (the mouse test) get the same options: the ROM, and no SmartWatch, which is
# fitted by default with the host's time and would make the screens differ
# from run to run. The SmartWatch tests fit one with --smartwatch-time.
if [ -n "$ROM_H" ]; then
    printf '#!/bin/sh\nexec "%s" --rom-h "%s" --rom-l "%s" --no-smartwatch "$@"\n' "$(pwd)/build/emu1616" "$ROM_H" "$ROM_L" > "$T/emu"
    echo "ROM: $ROM_H, $ROM_L$([ "$REFERENCE" = 1 ] && echo " (reference V4.5a)")"
else
    printf '#!/bin/sh\nexec "%s" --no-smartwatch "$@"\n' "$(pwd)/build/emu1616" > "$T/emu"
    echo "ROM: built-in V4.7x"
fi
chmod +x "$T/emu"
EMU=$T/emu
# Check a screen dump: on the reference ROM the whole screen against
# tests/NAME.sha256, and on any ROM the rows from FROM_ROW down against
# tests/NAME.below.sha256 (both recorded with the reference).
check_screen() {    # NAME FILE.ppm FROM_ROW LABEL
    below=$(python3 tests/screen_hash.py "$2" "$3")
    if [ "$REFERENCE" = 1 ]; then
        got=$(sha256sum "$2" | cut -d' ' -f1)
        if [ "$UPDATE" = 1 ]; then echo "$got" > "tests/$1.sha256"; echo "$below" > "tests/$1.below.sha256"; fi
        want=$(cat "tests/$1.sha256")
        [ "$got" = "$want" ] || { echo "FAIL $4: screen hash $got, expected $want"; exit 1; }
    fi
    want=$(cat "tests/$1.below.sha256") why="as V4.5a"
    # V4.7x differs from V4.5a where the screen shows a warm reset: V4.5a prints
    # an error for each empty floppy drive and V4.7x does not (../os47 README).
    # tests/NAME.v47.sha256 is the V4.7x screen, checked by eye to be the
    # reference's with those lines removed. It is used on any ROM but the reference.
    if [ "$REFERENCE" = 0 ] && [ -f "tests/$1.v47.sha256" ]; then
        want=$(cat "tests/$1.v47.sha256") why="as the V4.5a screen less the empty drives' errors"
    fi
    [ "$below" = "$want" ] ||
        { echo "FAIL $4: screen hash from row $3 down $below, expected $want ($why)"; exit 1; }
}
# The disk collection (not in the repository): $APPLIX_SOFTWARE, else software/
# here or beside the repository. Tests that need it are skipped without it.
SW=${APPLIX_SOFTWARE:-software}
[ -d "$SW" ] || [ ! -d ../software ] || SW=../software

# 1. Video console: boot, type "help", compare the screen with the golden hash.
timeout 120 $EMU --headless --seconds 14 --keys-at 8 --keys 'help\n' --dump-fb "$T/help.ppm" 2>/dev/null
# Row 72 is the first row below the nine-line start-up banner.
check_screen help "$T/help.ppm" 72 video
[ "$UPDATE" = 0 ] || echo "updated"
echo "ok   video console (boot, keyboard, help)"

# 1b. 15 MHz 68010: the OS must detect both the processor and the speed.
timeout 120 $EMU --headless --cpu 68010 --seconds 14 --keys-at 8 --keys 'help\n' --dump-fb "$T/help10.ppm" 2>/dev/null
check_screen help10 "$T/help10.ppm" 72 68010
echo "ok   15 MHz 68010 boot (CPU and speed detected)"

# 1f. Settings (docs/emulator-design.md, "Configuration"): a config file boots
# the same machine as the options, a saved file reads back unchanged, and the
# control socket reads, changes and saves the running machine's settings.
mkdir -p "$T/cfg"
printf '# 1b from a file\ncpu = 68010\nheadless = on\n' > "$T/cfg/m10.conf"
timeout 120 $EMU --config "$T/cfg/m10.conf" --seconds 14 --keys-at 8 --keys 'help\n' --dump-fb "$T/cfg10.ppm" \
    2>/dev/null
cmp -s "$T/help10.ppm" "$T/cfg10.ppm" || { echo "FAIL settings: config file boot differs from the options"; exit 1; }
: > "$T/cfg/a.img"
$EMU --cpu 68010 --fd0 "$T/cfg/a.img" --crt-blur soft --no-audio --scsi 3=x.img --serial-b tty:/dev/null,local \
    --save-config "$T/cfg/s1.conf" 2>/dev/null
$EMU --config "$T/cfg/s1.conf" --save-config "$T/cfg/s2.conf" 2>/dev/null
[ "$(tail -n +2 "$T/cfg/s1.conf")" = "$(tail -n +2 "$T/cfg/s2.conf")" ] ||
    { echo "FAIL settings: saved file does not read back the same"; exit 1; }
grep -qx "scsi3 = $(pwd)/x.img" "$T/cfg/s1.conf" || { echo "FAIL settings: relative path not saved absolute"; exit 1; }
! $EMU --ram-exp 7 2>/dev/null || { echo "FAIL settings: out-of-range value accepted"; exit 1; }
$EMU --scsi 2=parts:x.img,y.img --save-config "$T/cfg/s3.conf" 2>/dev/null
grep -qx "scsi2 = parts:$(pwd)/x.img,$(pwd)/y.img" "$T/cfg/s3.conf" ||
    { echo "FAIL settings: parts: volumes not saved absolute"; exit 1; }
$EMU --hd0 x.img 2>&1 | grep -q "parts:" || { echo "FAIL settings: --hd0 without a hint"; exit 1; }
! $EMU --no-memory-board --save-config "$T/cfg/s4.conf" 2>/dev/null ||
    { echo "FAIL settings: no memory board with expansion RAM accepted"; exit 1; }
timeout 60 $EMU --headless --control "$T/cfg/ctl" --seconds 100000 2>/dev/null &
EPID=$!
for _ in $(seq 50); do [ -S "$T/cfg/ctl" ] && break; sleep 0.1; done
C="tools/emu1616ctl -s $T/cfg/ctl"
rc=0
{ $C set crt-blur soft >/dev/null && [ "$($C get crt-blur)" = "crt-blur = soft" ] &&
  ! $C set crt-blur auto 2>/dev/null && ! $C set ram-exp 9 2>/dev/null &&
  $C serial b unplug >/dev/null && $C set ram-exp 2 >/dev/null &&
  [ "$($C get ram-exp)" = "ram-exp = 4  # next power cycle: 2" ] &&
  $C save "$T/cfg/live.conf" >/dev/null && grep -qx 'crt-blur = soft' "$T/cfg/live.conf" &&
  grep -qx 'serial-b = unplugged' "$T/cfg/live.conf" && grep -qx 'ram-exp = 2' "$T/cfg/live.conf"; } ||
    rc=1
# A power cycle with a power-on setting changed runs the emulator again (same
# process) with the new settings and keeps the live ones.
[ "$rc" -ne 0 ] || $C reset cold >/dev/null || rc=2
for _ in $(seq 50); do [ "$($C get ram-exp 2>/dev/null)" = "ram-exp = 2" ] && break; sleep 0.1; done
[ "$rc" -ne 0 ] || { [ "$($C get ram-exp)" = "ram-exp = 2" ] && [ "$($C get crt-blur)" = "crt-blur = soft" ] &&
    [ "$($C get serial-b)" = "serial-b = unplugged" ] && kill -0 $EPID; } || rc=3
kill $EPID 2>/dev/null || true
wait $EPID 2>/dev/null || true
[ "$rc" -eq 0 ] || { echo "FAIL settings: control socket get, set, save or power cycle (step $rc)"; exit 1; }
echo "ok   settings: config file boot, save round trip, live get, set and save, power cycle with new settings"

# 1c. Sound: the start-up beep reaches the audio output with the right pitch.
for spec in 68000:1378 68010:2756; do
    cpu=${spec%:*}; hz=${spec#*:}
    timeout 120 $EMU --headless --cpu $cpu --seconds 4 --wav "$T/beep.wav" 2>/dev/null
    python3 tests/wav_check.py "$T/beep.wav" $hz > "$T/beep.txt" || { echo "FAIL audio ($cpu)"; exit 1; }
    echo "ok   audio beep on $cpu: $(cat "$T/beep.txt")"
done

# 1d. 68010 context switches (docs/68010-scheduler-frame.md). With the enterproc
# fix (the default) the command sequence must run cleanly. Without it the ROM's
# scheduler stack drifts until a double bus fault, which must halt cleanly
# (exit 3), never crash the emulator.
SEQ='help\nps\ndate\nps\nhelp\n'
rc=0
timeout 120 $EMU --headless --cpu 68010 --seconds 40 --keys-at 8 --keys "$SEQ" >/dev/null 2>&1 || rc=$?
[ "$rc" -eq 0 ] || { echo "FAIL 68010 with enterproc fix: exit status $rc"; exit 1; }
echo "ok   68010 context switches with the enterproc fix"
rc=0
if [ "$REFERENCE" = 0 ]; then
    echo "skip 68010 unpatched halt (the emulator's enterproc patch is for V4.5a)"
else
    timeout 120 $EMU --headless --cpu 68010 --no-enterproc-fix --seconds 40 --keys-at 8 --keys "$SEQ" >/dev/null 2>&1 || rc=$?
    [ "$rc" -eq 3 ] || { echo "FAIL 68010 unpatched: expected the double fault halt (3), got $rc"; exit 1; }
    echo "ok   68010 unpatched ROM still halts cleanly on the double bus fault"
fi

# 1e. Reset button (--reset-at): a warm reset a few seconds after boot must be
# a level 2 reset, which prints one banner line (with the time) and a prompt.
# Compared from row 8, below that line.
timeout 120 $EMU --headless --seconds 16 --reset-at 8 --dump-fb "$T/reset.ppm" 2>/dev/null
check_screen reset "$T/reset.ppm" 8 "warm reset"
echo "ok   warm reset is a level 2 reset"

# 2. Serial console: switch 2 open sends the console to SCC channel A.
timeout 120 $EMU --headless --dip f0 --serial-a "file:$T/a.txt" --seconds 6 2>/dev/null
grep -q "/rd>" "$T/a.txt" || { echo "FAIL serial: no prompt on channel A"; exit 1; }
echo "ok   serial console output on SCC channel A"

# 3. Serial round trip: type "help" over TCP into channel A and read the command list.
PORT=$((20000 + $$ % 20000))
timeout 120 $EMU --headless --dip f0 --serial-a "tcp:$PORT" --seconds 12 2>/dev/null &
EPID=$!
if python3 tests/serial_roundtrip.py "$PORT"; then
    echo "ok   serial round trip (TCP to SCC channel A)"
else
    kill $EPID 2>/dev/null || true
    echo "FAIL serial: no reply to help"
    exit 1
fi
kill $EPID 2>/dev/null || true
wait $EPID 2>/dev/null || true

# 4. SSDCC floppy (docs/emulator-design.md, "SSDCC disk controller"): boot the
# A01 boot disk from /f0, list it, then copy a file and check the image changed.
# Needs the disk collection, which is not in the repository; skipped without it.
ZIP=$SW/microbee-mspp/Collection_A/applix_a0001.zip
if [ -f "$ZIP" ] && command -v unzip >/dev/null; then
    unzip -q -o "$ZIP" -d "$T"
    IMG="$T/applix_a0001/applix_a0001.raw"
    chmod 444 "$IMG"
    # --ram-exp 1: the disk's sign-on program (signonold.s) has the video page
    # hard-coded at $178000, right only with 1 MB of expansion RAM.
    timeout 200 $EMU --headless --ram-exp 1 --fd0 "$IMG" --seconds 45 --keys-at 35 --keys 'dir\n' \
        --dump-fb "$T/fdir.ppm" 2>/dev/null
    got=$(sha256sum "$T/fdir.ppm" | cut -d' ' -f1)
    if [ "$UPDATE" = 1 ]; then echo "$got" > tests/fdir.sha256; fi
    want=$(cat tests/fdir.sha256)
    [ "$got" = "$want" ] || { echo "FAIL floppy boot: screen hash $got, expected $want"; exit 1; }
    echo "ok   SSDCC floppy boot from /f0 and directory listing"
    cp "$IMG" "$T/rw.raw"; chmod 644 "$T/rw.raw"
    timeout 200 $EMU --headless --ram-exp 1 --fd0 "$T/rw.raw" --seconds 45 --keys-at 35 \
        --keys 'copy read.me bin/copied.txt\n' 2>"$T/fw.txt" >/dev/null
    n=$(grep -c "Regards" "$T/rw.raw" || true)
    [ "$n" -eq 2 ] || { echo "FAIL floppy write: copied text found $n times, expected 2"; exit 1; }
    echo "ok   SSDCC floppy write ($(grep 'block writes' "$T/fw.txt" | sed 's/ssdcc: //'))"
    # Shell wildcards (glob_match): *, ?, ranges, ~ sets, escapes, no match.
    K='echo *.shell* ?????.* [a-m]* \necho *[~a-r]* s[~i]* *.x?el\necho READ.ME [r]ead.m\\e bin/* *.zzz\n'
    timeout 200 $EMU --headless --ram-exp 1 --fd0 "$IMG" --seconds 50 --keys-at 35 --keys "$K" \
        --dump-fb "$T/wild.ppm" 2>/dev/null
    check_screen wild "$T/wild.ppm" 0 "wildcards"
    echo "ok   shell wildcard expansion on /f0"
    # SmartWatch (--smartwatch-time): the boot disk reads it at start-up;
    # swset from disk a070 writes it and swget reads it back after setdate
    # changed the system clock. Years in the 1990s, which every ROM shows.
    A070=$SW/disks/a070-smart-watch-support-files.raw
    if [ -f "$A070" ]; then
        cp "$A070" "$T/a070.raw"; chmod 444 "$T/a070.raw"
        K='date\nsetdate .98 .6 .15 .10 .20 .30\n/f1/swset\nsetdate .88 .1 .1 .0 .0 .0\n/f1/swget\ndate\n'
        timeout 200 $EMU --headless --ram-exp 1 --fd0 "$IMG" --fd1 "$T/a070.raw" \
            --smartwatch-time "1997-03-04 05:06:07" --seconds 50 --keys-at 35 --keys "$K" \
            --dump-fb "$T/smartwatch.ppm" 2>/dev/null
        check_screen smartwatch "$T/smartwatch.ppm" 0 "smartwatch"
        echo "ok   SmartWatch: read at boot, swset and swget"
    else
        echo "skip SmartWatch test ($A070 not present)"
    fi
else
    echo "skip SSDCC floppy tests ($ZIP not present)"
fi

# V4.7x reads the SmartWatch at reset, with no disk and no swget; without one
# the clock stays unset. V4.5a does not read it.
if [ "$REFERENCE" = 0 ]; then
    for sw in on off; do
        o=; [ $sw = on ] && o=1
        : > "$T/swclock.txt"
        timeout 100 $EMU --headless ${o:+--smartwatch-time "2024-12-25 10:20:30"} --seconds 25 --keys-at 15 \
            --keys 'date >sa:\n' --serial-a "file:$T/swclock.txt" >/dev/null 2>&1
        got=$(tr -d '\r' < "$T/swclock.txt")
        want="10:20:44 25 Dec 2024"; [ $sw = off ] && want="00:00:14 00 ??? 1900"
        [ "$got" = "$want" ] || { echo "FAIL SmartWatch at reset ($sw): date shows '$got', expected '$want'"; exit 1; }
    done
    echo "ok   V4.7x reads the SmartWatch at reset; without one the clock stays unset"
fi

# 5. Control socket (tools/emu1616ctl): insert, swap and eject a floppy on a
# running machine, and a SCSI drive change held for the power cycle.
ZIP13=$SW/microbee-mspp/Collection_A/applix_a0013.zip
if [ -f "$ZIP" ] && [ -f "$ZIP13" ] && command -v unzip >/dev/null; then
    unzip -q -o "$ZIP13" -d "$T"
    chmod 444 "$T/applix_a0013/applix_a0013.raw"
    PORT=$((20000 + ($$ + 1) % 20000))
    timeout 120 $EMU --headless --serial-a "tcp:$PORT" --fd0 empty --control "$T/ctl" \
        --seconds 100000 >"$T/ctl.log" 2>&1 &
    EPID=$!
    rc=0
    timeout 100 python3 tests/control_test.py "$PORT" "$T/ctl" "$IMG" "$T/applix_a0013/applix_a0013.raw" || rc=$?
    kill $EPID 2>/dev/null || true
    wait $EPID 2>/dev/null || true
    [ "$rc" -eq 0 ] || { echo "FAIL control socket (status $rc)"; exit 1; }
    [ ! -e "$T/ctl" ] || { echo "FAIL control socket: socket file left behind"; exit 1; }
    echo "ok   control socket: floppy insert, swap and eject; hard disk at cold reset"
else
    echo "skip control socket test ($ZIP or $ZIP13 not present)"
fi

# Serial mouse: packets for both protocols, moved through the control socket.
if timeout 200 python3 tests/mouse_test.py "$EMU" "$T" >"$T/mouse.txt" 2>&1 && grep -qx ok "$T/mouse.txt"; then
    echo "ok   serial mouse: Mouse Systems and Microsoft packets, split moves, buttons"
else
    echo "FAIL serial mouse: $(cat "$T/mouse.txt")"; exit 1
fi

# Host serial port (tty backend on a pty): line settings, data both ways, and
# unplugging and plugging the port back in through the control socket.
if timeout 200 python3 tests/tty_test.py "$EMU" "$T" >"$T/tty.txt" 2>&1 && grep -qx ok "$T/tty.txt"; then
    echo "ok   host serial port: SCC settings to termios, data both ways, unplug and replug"
else
    echo "FAIL host serial port: $(cat "$T/tty.txt")"; exit 1
fi

# 6. Disk library tool (tools/disklib.py): import a collection into a scratch
# library, then read files from an image and from a zip.
COLL=$SW/microbee-mspp/Collection_A
if [ -d "$COLL" ]; then
    DL="python3 tools/disklib.py"
    $DL import "$COLL" --lib "$T/lib" >/dev/null || { echo "FAIL disklib import"; exit 1; }
    p=$($DL path a1 --lib "$T/lib")
    [ -f "$p" ] && [ ! -w "$p" ] || { echo "FAIL disklib: a1 not a read-only image ($p)"; exit 1; }
    $DL ls a001 --lib "$T/lib" | grep -q "145 1990-09-02 15:33:35 /autoexec.shell" ||
        { echo "FAIL disklib ls: autoexec.shell entry"; exit 1; }
    $DL get "$ZIP" /read.me - | grep -q "Regards" || { echo "FAIL disklib get from zip"; exit 1; }
    $DL find 'beep.mrd' --lib "$T/lib" | grep -q "^a001 .*/SYS/BEEP.MRD" || { echo "FAIL disklib find"; exit 1; }
    w=$($DL work a1 scratch --lib "$T/lib")
    [ -w "$w" ] && cmp -s "$w" "$p" || { echo "FAIL disklib work copy"; exit 1; }
    $DL check "$p" >/dev/null || { echo "FAIL disklib check"; exit 1; }
    echo "ok   disk library: import, path, ls, get from zip, find, work copy, check"
else
    echo "skip disk library test ($COLL not present)"
fi

# disklib mkfs: build a file system from a host tree (nested directories, an
# empty file, a file needing two block-map blocks) and read every file back.
python3 - "$T/mkfs" <<'PY'
import os, sys
r = sys.argv[1]
os.makedirs(f"{r}/Sub/Deeper")
open(f"{r}/empty", "wb").close()
open(f"{r}/Sub/small.txt", "wb").write(b"hello\n")
open(f"{r}/Sub/Deeper/big.bin", "wb").write(bytes(i * 7 % 251 for i in range(600 * 1024 + 5)))
for i in range(40):
    open(f"{r}/f{i:02d}", "wb").write(bytes([i]) * (i * 100))
PY
python3 tools/disklib.py mkfs "$T/mkfs.img" "$T/mkfs" --blocks 2000 --name test >/dev/null \
    || { echo "FAIL disklib mkfs"; exit 1; }
python3 tools/disklib.py check "$T/mkfs.img" >/dev/null || { echo "FAIL disklib mkfs: check"; exit 1; }
python3 tools/disklib.py get "$T/mkfs.img" / "$T/mkfs.out" >/dev/null || { echo "FAIL disklib mkfs: get"; exit 1; }
(cd "$T/mkfs" && find . -type f | sort | while read -r f; do
    u=$(echo "$f" | tr a-z A-Z); cmp -s "$f" "$T/mkfs.out/$u" || echo "$f"; done) | grep -q . \
    && { echo "FAIL disklib mkfs: files differ"; exit 1; }
python3 tools/disklib.py mkfs "$T/mkfs2.img" "$T/mkfs" --blocks 600 >/dev/null 2>&1 \
    && { echo "FAIL disklib mkfs: overfull image accepted"; exit 1; }
python3 - "$T/boot.bin" <<'PY'
import sys
open(sys.argv[1], "wb").write(bytes(range(256)) + b"BOOT")
PY
python3 tools/disklib.py mkfs "$T/mkfs3.img" "$T/mkfs" --blocks 9000 --boot "$T/boot.bin" \
    --load /sub/small.txt=4000 >/dev/null || { echo "FAIL disklib mkfs --boot --load"; exit 1; }
python3 - "$T/mkfs3.img" "$T/boot.bin" <<'PY' || { echo "FAIL disklib mkfs: boot block"; exit 1; }
import struct, sys
img, boot = open(sys.argv[1], "rb").read(), open(sys.argv[2], "rb").read()
bb = struct.unpack(">7H", img[:14])[6]
assert bb == 3, bb  # 9000 blocks: root block, two bitmap blocks, then the boot block
assert img[bb * 1024:bb * 1024 + len(boot)] == boot
PY
python3 tools/disklib.py ls "$T/mkfs3.img" /SUB | grep -q "/SUB/SMALL.TXT load=\$4000$" \
    || { echo "FAIL disklib mkfs: load address"; exit 1; }
python3 tools/disklib.py mkfs "$T/mkfs4.img" "$T/mkfs" --load /nothere=4000 >/dev/null 2>&1 \
    && { echo "FAIL disklib mkfs: --load of a missing file accepted"; exit 1; }
# fsck: the images mkfs makes are clean (also with a boot block), and a
# bitmap bit cleared under a file, a block shared by two files, a block off the
# disk and a directory off the disk are each an error (exit status 1).
python3 tools/disklib.py fsck "$T/mkfs3.img" >/dev/null ||
    { echo "FAIL disklib fsck: an image from mkfs is not clean"; exit 1; }
python3 - "$T/mkfs3.img" "$T" <<'PY' || { echo "FAIL disklib fsck: building the damaged images"; exit 1; }
import struct, sys
img, t = bytearray(open(sys.argv[1], "rb").read()), sys.argv[2]
B = 1024
root = struct.unpack(">H", img[6:8])[0]
def entry(name, d=root, nd=4):
    for b in range(d, d + nd):
        for i in range(0, B, 64):
            o = b * B + i
            if img[o:o + 32].split(b"\0")[0] == name:
                return o
def blocks(o):
    bm = struct.unpack(">H", img[o + 52:o + 54])[0]
    return bm, struct.unpack(">H", img[bm * B:bm * B + 2])[0]
f1, f2 = entry(b"F10"), entry(b"F25")  # one block, and three
for n, edit in enumerate((
        lambda c: c.__setitem__(B + blocks(f1)[1] // 8, c[B + blocks(f1)[1] // 8] & ~(0x80 >> (blocks(f1)[1] & 7))),
        lambda c: c.__setitem__(slice(blocks(f2)[0] * B, blocks(f2)[0] * B + 2), struct.pack(">H", blocks(f1)[1])),
        lambda c: c.__setitem__(slice(blocks(f2)[0] * B, blocks(f2)[0] * B + 2), struct.pack(">H", 60000)),
        lambda c: c.__setitem__(slice(entry(b"SUB") + 52, entry(b"SUB") + 54), struct.pack(">H", 8999))), 1):
    c = bytearray(img)
    edit(c)
    open("%s/fsck%d.img" % (t, n), "wb").write(c)
PY
for n in 1 2 3 4; do
    python3 tools/disklib.py fsck "$T/fsck$n.img" >/dev/null && { echo "FAIL disklib fsck: damage $n not found"; exit 1; }
done
echo "ok   disk library: mkfs from a host tree, read back; fsck clean and four kinds of damage"
# An empty file has a block map block, as the OS gives it (creat allocates one,
# a truncate keeps it): mkfs and put allocate it, fsck counts it, rm frees it.
mkdir -p "$T/empty" && : > "$T/empty/e1" && : > "$T/e2"
python3 tools/disklib.py mkfs "$T/empty.img" "$T/empty" --blocks 800 >/dev/null &&
    python3 tools/disklib.py put "$T/empty.img" "$T/e2" / >/dev/null ||
    { echo "FAIL disklib: making an image with empty files"; exit 1; }
python3 - "$T/empty.img" <<'PY' || { echo "FAIL disklib: an empty file has no block map block"; exit 1; }
import sys
sys.path.insert(0, "tools")
import disklib as D
d = D.Disk(open(sys.argv[1], "rb").read())
sys.exit(0 if all(d.lookup(n).bmb for n in ("/E1", "/e2")) else 1)
PY
python3 tools/disklib.py fsck "$T/empty.img" | grep -q ": clean$" ||
    { echo "FAIL disklib fsck: an empty file's block map block counted as lost"; exit 1; }
python3 tools/disklib.py rm "$T/empty.img" /e2 >/dev/null &&
    python3 tools/disklib.py fsck "$T/empty.img" | grep -q ": clean$" ||
    { echo "FAIL disklib rm: an empty file's block map block not freed"; exit 1; }
echo "ok   disk library: empty files have a block map block (mkfs, put, fsck, rm)"

# 7. Memory board SCSI (docs/emulator-design.md, "Memory board SCSI"): build a
# two-partition drive with disklib mkscsi, install the scsidvr MRD from the A86
# support disk as the boot floppy's mrdrivers, then copy a file /s1 -> /s0 -> /s1
# with the wait state generator on and check it, and that the wait state path
# ran (about one bus and status poll per 512 bytes instead of one per byte).
A86=$SW/microbee-mspp/Collection_A/applix_a0086.zip
A26=$SW/microbee-mspp/Collection_A/applix_a0026.zip
B176=$SW/microbee-mspp/Collection_B/applix_176.zip
if [ -f "$A86" ] && [ -f "$A26" ] && [ -f "$B176" ] && command -v unzip >/dev/null; then
    DL="python3 tools/disklib.py"
    unzip -q -o "$A86" -d "$T"
    BOOT="$T/applix_a0086/applix_a0086.raw"
    chmod 644 "$BOOT"
    $DL mkscsi "$T/sd.img" "$A26" "$B176" >/dev/null || { echo "FAIL scsi: mkscsi"; exit 1; }
    python3 -c 'import struct,sys; d=open(sys.argv[1],"rb").read(1024)
sys.exit(not ([struct.unpack_from(">I",d,256+12*n)[0] for n in range(3)] == [1600,1600,0] and sum(d[:1023])&255 == d[1023]))' \
        "$T/sd.img" || { echo "FAIL scsi: mkscsi table without hdconfig sizes and checksum"; exit 1; }
    timeout 200 $EMU --headless --fd0 "$BOOT" --seconds 40 --keys-at 30 \
        --keys 'copy /f0/scsi_mrdrivers /f0/mrdrivers\n' >/dev/null 2>&1
    $DL ls "$BOOT" /mrdrivers | grep -q " 7311 " || { echo "FAIL scsi: mrdrivers not replaced"; exit 1; }
    timeout 200 $EMU --headless --fd0 "$BOOT" --scsi 0="$T/sd.img" --serial-a "file:$T/s.txt" --seconds 60 \
        --keys-at 32 --log-io \
        --keys 'sdriver rw ww\ncopy /s1/grep.xrel /s0/g.xrel\ncopy /s0/g.xrel /s1/g2.xrel\ndir /s1 >sa: }sa:\ndir /h1 >sa: }sa:\n' \
        >/dev/null 2>"$T/s.log"
    grep -q "g2.xrel" "$T/s.txt" || { echo "FAIL scsi: no g2.xrel in the /s1 listing"; exit 1; }
    # The SSDCC sees the same drive: /h1 is partition 1 through the card.
    grep -q "Device: /h1 " "$T/s.txt" && [ "$(grep -c g2.xrel "$T/s.txt")" -eq 2 ] ||
        { echo "FAIL scsi: /h1 (SSDCC view of partition 1) does not show g2.xrel"; exit 1; }
    $DL get "$B176" /grep.xrel "$T/want" >/dev/null
    $DL get "$T/sd.img@1" /g2.xrel "$T/got" >/dev/null || { echo "FAIL scsi: g2.xrel not on partition 1"; exit 1; }
    cmp -s "$T/want" "$T/got" || { echo "FAIL scsi: copied file differs"; exit 1; }
    set -- $(sed -n 's/^scsi: \([0-9]*\) DMA bytes, \([0-9]*\) bus and status reads$/\1 \2/p' "$T/s.log")
    [ -n "$1" ] && [ "$2" -lt $(($1 / 4)) ] ||
        { echo "FAIL scsi: wait state path not used ($1 DMA bytes, $2 status reads)"; exit 1; }
    # A board with no RAM mapped (--ram-exp 0) still has its SCSI port.
    timeout 200 $EMU --headless --ram-exp 0 --fd0 "$BOOT" --scsi 0="$T/sd.img" \
        --serial-a "file:$T/s0.txt" --seconds 45 --keys-at 32 --keys 'dir /s1 >sa: }sa:\n' >/dev/null 2>&1
    grep -q "g2.xrel" "$T/s0.txt" || { echo "FAIL scsi: no /s1 with --ram-exp 0 (board without RAM)"; exit 1; }
    # The same drive from volume files (--scsi 0=parts:A,B): the copy lands in B's file.
    unzip -q -o "$A26" -d "$T"
    unzip -q -o "$B176" -d "$T"
    V0="$T/applix_a0026/applix_a0026.raw" V1="$T/applix_176/applix_176.raw"
    chmod 644 "$V0" "$V1"
    timeout 200 $EMU --headless --fd0 "$BOOT" --scsi 0="parts:$V0,$V1" --serial-a "file:$T/sp.txt" --seconds 60 \
        --keys-at 32 \
        --keys 'sdriver rw ww\ncopy /s1/grep.xrel /s0/g.xrel\ncopy /s0/g.xrel /s1/g2.xrel\ndir /s1 >sa: }sa:\ndir /h1 >sa: }sa:\n' \
        >/dev/null 2>&1
    grep -q "Device: /h1 " "$T/sp.txt" && [ "$(grep -c g2.xrel "$T/sp.txt")" -eq 2 ] ||
        { echo "FAIL scsi: parts: drive, /s1 and /h1 do not both show g2.xrel"; exit 1; }
    $DL get "$V1" /g2.xrel "$T/gotp" >/dev/null && cmp -s "$T/want" "$T/gotp" ||
        { echo "FAIL scsi: parts: copy not in the second volume file"; exit 1; }
    echo "ok   memory board SCSI: MRD install, /s0 and /s1, wait state copy, same drive as /h1, no RAM, volume files ($(grep '^scsi: .*sector' "$T/s.log" | sed 's/scsi: //'))"
else
    echo "skip memory board SCSI test (A86, A26 or B176 zip not present)"
fi
# 7b. The built-in V4.7x has the memory board SCSI driver in ROM (../os47
# README.md): with no floppy and no MRD, copy a file /s1 -> /s0 and check it on
# the host. On V4.7x test 7 also shows that scsidvr.mrd replaces the ROM's /s0:
# its "sdriver rw ww" setting reaches the copy only through the MRD's driver.
if [ -z "$ROM_H" ] && [ -f "$A26" ] && [ -f "$B176" ]; then
    python3 tools/disklib.py mkscsi "$T/rs.img" "$A26" "$B176" >/dev/null || { echo "FAIL ROM scsi: mkscsi"; exit 1; }
    timeout 200 $EMU --headless --scsi 0="$T/rs.img" --serial-a "file:$T/rs.txt" --seconds 40 --keys-at 15 \
        --keys 'copy /s1/grep.xrel /s0/g.xrel\ndir /s0 >sa: }sa:\n' >/dev/null 2>&1
    grep -q "g.xrel" "$T/rs.txt" || { echo "FAIL ROM scsi: no g.xrel in the /s0 listing"; exit 1; }
    python3 tools/disklib.py get "$T/rs.img@0" /g.xrel "$T/rs0" >/dev/null &&
        python3 tools/disklib.py get "$T/rs.img@1" /grep.xrel "$T/rs1" >/dev/null &&
        cmp -s "$T/rs0" "$T/rs1" || { echo "FAIL ROM scsi: copied file differs"; exit 1; }
    echo "ok   memory board SCSI driver in ROM: /s0 and /s1 without the MRD, copy checked"
elif [ -n "$ROM_H" ]; then
    echo "skip ROM SCSI driver test (built-in V4.7x only)"
else
    echo "skip ROM SCSI driver test (A26 or B176 zip not present)"
fi

# 7c. The ROM's driver serves SCSI IDs 0 and 1, as scsidvr.mrd and
# xscsidvr.mrd did (../os47 README.md, V4.7x): ID 0 as /s0 to /s3 and ID 1 as
# /x0 to /x3. Copy /x1 -> /x0 -> /s0 and check both copies on the host.
if [ -z "$ROM_H" ] && [ -f "$A26" ] && [ -f "$B176" ]; then
    python3 tools/disklib.py mkscsi "$T/i0.img" "$A26" >/dev/null &&
        python3 tools/disklib.py mkscsi "$T/i1.img" "$A26" "$B176" >/dev/null || { echo "FAIL ROM scsi ID 1: mkscsi"; exit 1; }
    timeout 200 $EMU --headless --scsi 0="$T/i0.img" --scsi 1="$T/i1.img" --serial-a "file:$T/i.txt" --seconds 40 \
        --keys-at 15 --keys 'copy /x1/grep.xrel /x0/g.xrel\ncopy /x0/g.xrel /s0/g2.xrel\ndir /x0 >sa: }sa:\ndir /s0 >sa: }sa:\n' \
        >/dev/null 2>&1
    grep -q "Device: /x0 " "$T/i.txt" && grep -q "g2.xrel" "$T/i.txt" ||
        { echo "FAIL ROM scsi ID 1: no /x0, or no g2.xrel in the /s0 listing"; exit 1; }
    python3 tools/disklib.py get "$T/i1.img@1" /grep.xrel "$T/iw" >/dev/null &&
        python3 tools/disklib.py get "$T/i1.img@0" /g.xrel "$T/ia" >/dev/null &&
        python3 tools/disklib.py get "$T/i0.img@0" /g2.xrel "$T/ib" >/dev/null &&
        cmp -s "$T/iw" "$T/ia" && cmp -s "$T/iw" "$T/ib" || { echo "FAIL ROM scsi ID 1: copied file differs"; exit 1; }
    echo "ok   memory board SCSI driver in ROM: ID 0 as /s0 and ID 1 as /x0 and /x1, copies checked"
else
    echo "skip ROM SCSI ID 1 test (built-in V4.7x, A26 and B176 needed)"
fi

# 8. Warm reset with hard disks: boot from a two-partition drive on the memory
# board SCSI (seen by the SSDCC as /h0 and /h1), press reset, then list /h0.
# The machine must boot from the disk again and read /h0's bitmap. 1616/OS
# V4.7a reused the hard disks' bitmap buffers after a warm reset and crashed
# here (../os47 README.md, V4.7x).
if [ -f "$A26" ] && [ -f "$B176" ]; then
    python3 tools/disklib.py mkscsi "$T/hr.img" "$A26" "$B176" >/dev/null || { echo "FAIL hard disk reset: mkscsi"; exit 1; }
    timeout 200 $EMU --headless --scsi 0="$T/hr.img" --seconds 30 --reset-at 15 --keys-at 24 --keys 'dir /h0\n' \
        --dump-fb "$T/hdreset.ppm" 2>/dev/null
    check_screen hdreset "$T/hdreset.ppm" 8 "hard disk reset"
    echo "ok   warm reset with hard disks: boots from /h1 again, /h0 readable"
else
    echo "skip hard disk reset test (A26 or B176 zip not present)"
fi

# 9. Applix Minix (docs/howto/minix.md): build /h0 (the Minix tree, a 1616/OS
# file system) with disklib mkfs and the Minix root on /h1 with disklib
# mkminix, then boot Minix on an unexpanded 1616 with the SSDCC interrupt on
# level 1. Without the interrupt Minix's disk task waits after its first read.
B067=$SW/disks/b067-2-minix-boot-disk-source.raw
B069=$SW/disks/b069-4-minix-executables.raw
if [ -f "$B067" ] && [ -f "$B069" ]; then
    DL="python3 tools/disklib.py"
    X=$T/mx
    mkdir -p "$X/tree/commands"
    $DL get "$B067" / "$X/tree/minix" >/dev/null && $DL get "$B069" / "$X/b069" >/dev/null ||
        { echo "FAIL Minix: get"; exit 1; }
    for f in "$X"/b069/*.XREL.Z; do
        gzip -dc "$f" > "$X/tree/commands/$(basename "$f" .Z | tr A-Z a-z)"
    done
    gzip -dc "$X/tree/minix/MUSTER/HELPFILE.Z" > "$X/tree/minix/MUSTER/helpfile"
    sed -i 's/^floppy -u041\r$/floppy -u3\r/' "$X/tree/minix/BOOT/MINIX.CONFIG"
    $DL mkfs "$X/h0.img" "$X/tree" --blocks 8192 --name minixhd >/dev/null ||
        { echo "FAIL Minix: mkfs"; exit 1; }
    $DL mkminix "$X/h1.img" "$X/tree/minix/MUSTER/PROTO.FULL" --map /minix="$X/tree/minix" \
        --map /commands="$X/tree/commands" --time 0 >/dev/null 2>"$X/warn.txt" ||
        { echo "FAIL Minix: mkminix"; cat "$X/warn.txt"; exit 1; }
    [ "$(grep -c warning "$X/warn.txt")" -eq 5 ] ||
        { echo "FAIL Minix: expected 5 missing sources (ar, make, true, prof, stevie)"; exit 1; }
    $DL ls "$X/h1.img" /etc/ttys | grep -q ' 4 ' || { echo "FAIL Minix: /etc/ttys not on the root"; exit 1; }
    A='assign /minix /h0/minix\nassign /commands /h0/commands\n'
    timeout 200 $EMU --headless --ram-exp 0 --no-memory-board --scsi 0="parts:$X/h0.img,$X/h1.img" --ssdcc-irq 1 --seconds 40 \
        --keys-at 8 --keys "${A}cd /minix/boot\nminix\n" --dump-fb "$T/minix.ppm" 2>/dev/null
    check_screen minix "$T/minix.ppm" 0 "Minix login"
    echo "ok   Minix: root built by disklib mkminix, boots to login with the SSDCC interrupt"
else
    echo "skip Minix test (b067 or b069 not present)"
fi

# 10. SSDCC at the Z80 level (docs/ssdcc-emulation.md, "The emulator today"):
# the card's own firmware on the emulated Z80 and WD1772.
# a) No disk: the version command, eight bytes written into Z80 RAM and read
#    back (DCC_WRITEMEM, DCC_READMEM), driven from the monitor, and the
#    firmware's own error for /f0 with no index pulses. mdb reads its address
#    twice per line (hex and text), so each line shows every other byte.
#    Greyham's build gives up between bytes typed this slowly (open item 9),
#    so only its version and error are checked here; (d) writes and reads
#    its memory with his own zmwb and zmdb.
# b) Floppies: boot A01 from /f0, copy a file on it, and format a blank /f1
#    (four tracks) with blockdev; both disks are then checked on the host.
# Firmware: the Applix V2.2 ROM (rom/ssdcromv.22, not distributed) and
# Greyham's HD A.4e (b144 /HEX/HDA4E.HEX).
K='mwb ffffd1 0a\nmdb ffffc1 ffffc1 >sa:\nmwb ffffd1 08\n'
for b in 78 00 00 08 de ad be ef 12 34 56 78; do K="${K}mwb ffffc1 $b\n"; done
K="${K}mwb ffffd1 07\n"
for b in 78 00 00 08; do K="${K}mwb ffffc1 $b\n"; done
for i in 1 2 3 4; do K="${K}mdb ffffc1 ffffc1 >sa:\n"; done
K="${K}dir /f0 >sa: }sa:\n"
B144=$(ls "$SW"/disks/b144-*.raw 2>/dev/null | head -1)
[ -z "$B144" ] || python3 tools/disklib.py get "$B144" /HEX/HDA4E.HEX "$T/hda4e.hex" >/dev/null
A01=$(ls "$SW"/disks/a001-*.raw 2>/dev/null | head -1)
for fw in "rom/ssdcromv.22:22 DE BE 12 56 :Timed out reading" "$T/hda4e.hex:A4 :Rotational Failure On Unit 0"; do
    f=${fw%%:*} rest=${fw#*:} want=${rest%%:*} err=${rest#*:} ver=${rest%% *} n=$(basename "${fw%%:*}")
    if [ ! -f "$f" ]; then echo "skip Z80-level SSDCC with $n (not present)"; continue; fi
    : > "$T/z80.txt"
    timeout 200 $EMU --headless --ssdcc-rom "$f" --seconds 60 --keys-at 20 --keys "$K" \
        --serial-a "file:$T/z80.txt" >/dev/null 2>"$T/z80.log"
    got=$(tr -d '\r' < "$T/z80.txt" | sed -n 's/^FFFFC1-\([0-9A-F][0-9A-F]\).*/\1/p' | tr '\n' ' ')
    [ "${got#"$want"}" != "$got" ] ||
        { echo "FAIL Z80-level SSDCC ($n): version and memory read back \"$got\""; exit 1; }
    grep -q "$err" "$T/z80.txt" || { echo "FAIL Z80-level SSDCC ($n): no \"$err\" for /f0"; exit 1; }
    what="version \$$ver"
    [ "$want" = "$ver " ] || what="$what, Z80 memory write and read"
    what="$what, \"$err\" with no disk"
    if [ -n "$A01" ]; then
        cp "$A01" "$T/z0.raw" && chmod 644 "$T/z0.raw"
        rm -f "$T/z1.raw" && truncate -s 819200 "$T/z1.raw"
        timeout 300 $EMU --headless --ssdcc-rom "$f" --fd0 "$T/z0.raw" --fd1 "$T/z1.raw" --seconds 75 --keys-at 30 \
            --keys 'copy /f0/sys/bootv3 /f0/bin/c2\nblockdev /f1\n0\n4\n\n\n\n ' >/dev/null 2>"$T/z80.log"
        rm -f "$T/zb.want" "$T/zb.got"
        python3 tools/disklib.py get "$A01" /SYS/BOOTV3 "$T/zb.want" >/dev/null
        python3 tools/disklib.py get "$T/z0.raw" /bin/c2 "$T/zb.got" >/dev/null 2>&1 && cmp -s "$T/zb.want" "$T/zb.got" ||
            { echo "FAIL Z80-level SSDCC ($n): copy on the A01 floppy missing or wrong"; exit 1; }
        python3 tools/disklib.py check "$T/z0.raw" >/dev/null ||
            { echo "FAIL Z80-level SSDCC ($n): A01 damaged after the copy"; exit 1; }
        python3 tools/disklib.py check "$T/z1.raw" 2>&1 | grep -q "volume BLANK" ||
            { echo "FAIL Z80-level SSDCC ($n): blockdev did not format /f1"; exit 1; }
        what="$what; boots A01, copy and format ($(sed -n 's/^wd1772: //p' "$T/z80.log"))"
    fi
    echo "ok   Z80-level SSDCC ($n): $what"
done
# c) SCSI through the card's own 5380 (V2.2 ROM): an SSDCC-only machine boots
#    from a two-partition drive and copies a file from /h1 to /h0. Greyham's
#    HD build reaches partitions with its own commands and driver (dc.doc), so
#    it is not tried here.
if [ -f rom/ssdcromv.22 ] && [ -f "$A26" ] && [ -f "$B176" ]; then
    python3 tools/disklib.py mkscsi "$T/zs.img" "$A26" "$B176" >/dev/null
    : > "$T/zs.txt"
    timeout 200 $EMU --headless --ssdcc-rom rom/ssdcromv.22 --scsi 0="$T/zs.img" --ram-exp 0 --no-memory-board \
        --seconds 50 --keys-at 30 --keys 'copy /h1/grep.xrel /h0/g.xrel\ndir /h0 >sa: }sa:\n' \
        --serial-a "file:$T/zs.txt" >/dev/null 2>"$T/zs.log"
    rm -f "$T/zs.want" "$T/zs.got"
    python3 tools/disklib.py get "$B176" /grep.xrel "$T/zs.want" >/dev/null
    grep -q "g.xrel" "$T/zs.txt" && python3 tools/disklib.py get "$T/zs.img@0" /g.xrel "$T/zs.got" >/dev/null &&
        cmp -s "$T/zs.want" "$T/zs.got" ||
        { echo "FAIL Z80-level SSDCC SCSI: copy /h1 -> /h0 through the card's 5380"; exit 1; }
    echo "ok   Z80-level SSDCC SCSI (ssdcromv.22): boot from /h0, copy /h1 -> /h0 ($(sed -n 's/^scsi: //p' "$T/zs.log"))"
else
    echo "skip Z80-level SSDCC SCSI (rom/ssdcromv.22, A26 or B176 not present)"
fi
# d) Greyham's own hard disk interface: his HD A.4e firmware with his hddvr.mrd
#    driver (already in b144's mrdrivers) boots b144 from /f0 and lists /h0, a
#    V3.0 file system (the driver installs only those; A26 is one). His code
#    selects with SEL before the data bus and reads the data phase in DMA mode
#    from port 2E (docs/ssdcc-emulation.md, "Greyham's firmware").
if [ -f "$T/hda4e.hex" ] && [ -f "$A26" ] && [ -f "$B176" ]; then
    cp "$B144" "$T/zg.raw" && chmod 644 "$T/zg.raw"
    rm -f "$T/zg.img" && python3 tools/disklib.py mkscsi "$T/zg.img" "$A26" "$B176" >/dev/null
    : > "$T/zg.txt"
    timeout 300 $EMU --headless --ssdcc-rom "$T/hda4e.hex" --fd0 "$T/zg.raw" --scsi 0="$T/zg.img" --ram-exp 0 \
        --no-memory-board --seconds 65 --keys-at 40 \
        --keys 'dir /h0 >sa: }sa:\n/f0/bin/zmwb 7800 de ad be ef 12 34 56 78\n/f0/bin/zmdb 7800 7807 >sa: }sa:\n' \
        --serial-a "file:$T/zg.txt" \
        >/dev/null 2>"$T/zg.log"
    want=$(python3 tools/disklib.py ls "$T/zg.img@0" / | awk 'NR==1{print $NF}' | sed 's|^/||; s|/$||')
    grep -q "Device: /H0" "$T/zg.txt" && grep -q -i -- "$want" "$T/zg.txt" ||
        { echo "FAIL Z80-level SSDCC (Greyham's hddvr): /h0 not listed (want $want)"; exit 1; }
    grep -q "^7800-DE AD BE EF 12 34 56 78" "$T/zg.txt" ||
        { echo "FAIL Z80-level SSDCC (Greyham's zmwb/zmdb): Z80 memory not written and read back"; exit 1; }
    echo "ok   Z80-level SSDCC (Greyham's HD A.4e and hddvr.mrd): /h0 through his SCSI interface, zmwb/zmdb ($(sed -n 's/^scsi: //p' "$T/zg.log"))"
else
    echo "skip Greyham's hard disk interface (b144, A26 or B176 not present)"
fi
# e) ZRDOS (CP/M on the card, a052's loader with sw11's ZRDOS.RAM as its RAM
#    drive C:) on the V2.2 ROM: the loader sets the latch's MAP bit for RAM at
#    0000 and sends with OUT (1C) (ZCOMMAND); drive A is a .ds80 image with
#    512-byte sectors, the motor run by the WD1772's MO output
#    (docs/ssdcc-emulation.md, "ZRDOS"). REN renames a file on A (directory
#    read and write) and MCOPY copies a file from C: to A: and verifies it;
#    both are checked on the host. --dip 80 gives a 304 KB RAM disk for
#    ZRDOS.RAM. MCOPY reads the console while it runs, so it comes last.
A52=$(ls "$SW"/disks/a052-*.raw 2>/dev/null | head -1)
SW11=$(ls "$SW"/disks/sw11-*.raw 2>/dev/null | head -1)
if [ -f rom/ssdcromv.22 ] && [ -n "$A52" ] && [ -n "$SW11" ]; then
    rm -rf "$T/zr" && mkdir "$T/zr"
    for f in ZRDOS.XREL Z80.SYS 68K.SYS ZSTOP.XREL; do python3 tools/disklib.py get "$A52" "/$f" "$T/zr/$f" >/dev/null; done
    python3 tools/disklib.py get "$SW11" /zrdos/ZRDOS.RAM "$T/zr/ZRDOS.RAM" >/dev/null
    rm -f "$T/zl.raw" "$T/za.ds80" && python3 tools/disklib.py mkfs "$T/zl.raw" "$T/zr" --load 68K.SYS=3C00 >/dev/null
    python3 tools/cpmdisk.py get "$T/zr/ZRDOS.RAM" SUB.COM "$T/zsub" && python3 tools/cpmdisk.py get "$T/zr/ZRDOS.RAM" FOREIGN.COM "$T/zfor"
    python3 tools/cpmdisk.py new "$T/za.ds80" && python3 tools/cpmdisk.py put "$T/za.ds80" "$T/zsub" X.COM
    timeout 200 $EMU --headless --dip 80 --ssdcc-rom rom/ssdcromv.22 --fd0 "$T/za.ds80" --fd1 "$T/zl.raw" --seconds 90 \
        --keys-at 25 --keys 'cd /f1\ncopy ZRDOS.RAM /rd\noption 6 100\nzrdos\n\nc:\nren a:y.com=a:x.com\nmcopy a:=c:foreign.com\n' \
        >/dev/null 2>"$T/zr.log"
    rm -f "$T/zy" "$T/zf"
    python3 tools/cpmdisk.py get "$T/za.ds80" Y.COM "$T/zy" 2>/dev/null && cmp -s "$T/zy" "$T/zsub" ||
        { echo "FAIL ZRDOS: REN on drive A (Y.COM missing or wrong)"; exit 1; }
    python3 tools/cpmdisk.py get "$T/za.ds80" FOREIGN.COM "$T/zf" 2>/dev/null && cmp -s "$T/zf" "$T/zfor" ||
        { echo "FAIL ZRDOS: MCOPY from C: to A: (FOREIGN.COM missing or wrong)"; exit 1; }
    echo "ok   ZRDOS (a052, sw11's ZRDOS.RAM, ssdcromv.22): boots, REN and MCOPY on a .ds80 drive A ($(sed -n 's/^wd1772: //p' "$T/zr.log"))"
else
    echo "skip ZRDOS (rom/ssdcromv.22, a052 or sw11 not present)"
fi

# 11. LEDs (docs/emulator-design.md, "LEDs"): the control socket's "leds" reads
#     the states without a window. LED1 follows bit 3 of the multiplexer latch,
#     active low (written from the monitor); a block command at the command
#     level lights the card's LED and the drive's; a hard disk copy lights HD.
#     --ram-exp 1: A01's sign-on program writes a video page hard-coded at
#     $178000 (test 4), and with more RAM that page is memory the system uses.
if [ -n "$A01" ]; then
    cp "$A01" "$T/led.raw" && cp "$A01" "$T/led2.raw" && chmod 644 "$T/led.raw" "$T/led2.raw"
    timeout 100 $EMU --headless --ram-exp 1 --fd0 "$T/led.raw" --scsi 0="parts:$T/led2.raw" --control "$T/led.ctl" \
        --seconds 100000 2>/dev/null &
    EPID=$!
    for _ in $(seq 50); do [ -S "$T/led.ctl" ] && break; sleep 0.1; done
    C="tools/emu1616ctl -s $T/led.ctl"
    led() { $C leds | awk -v n="$1" '$1 == n {print $2, $3}'; }
    sleep 4
    rc=0
    [ "$(led power | cut -d' ' -f1)" = on ] || rc=1
    [ "$(led led1 | cut -d' ' -f1)" = off ] || rc=2
    $C type 'mwb 600181 f7\n' >/dev/null; sleep 2
    [ "$(led led1 | cut -d' ' -f1)" = on ] || rc=3
    $C type 'mwb 600181 ff\n' >/dev/null; sleep 2
    [ "$(led led1 | cut -d' ' -f1)" = off ] || rc=4
    before=$(led f0 | cut -d' ' -f2)
    $C type 'dir /f0\n' >/dev/null; sleep 4
    [ "$(led f0 | cut -d' ' -f2)" -gt "$before" ] && [ "$(led ssdcc | cut -d' ' -f2)" -gt 0 ] || rc=5
    before=$(led hd | cut -d' ' -f2)
    $C type 'copy /h0/sys/bootv3 /rd/hd\n' >/dev/null; sleep 4
    [ "$(led hd | cut -d' ' -f2)" -gt "$before" ] || rc=6
    kill $EPID 2>/dev/null || true
    wait $EPID 2>/dev/null || true
    [ "$rc" -eq 0 ] || { echo "FAIL LEDs: control socket leds (step $rc)"; exit 1; }
    echo "ok   LEDs: power on, LED1 follows the multiplexer latch, a block command lights the card and F0, a hard disk read lights HD"
else
    echo "skip LEDs (A01 not present)"
fi

# 12. V4.7x changes to the line editor and the reset (os47 README, "V4.7x"; not
#     on the reference V4.5a, which prints the errors and completes exactly).
#     a) A warm reset with empty floppy drives prints no error for each; the
#        screen below the first three text rows (y 28 down) stays black.
#     b) Tab completes a file name typed in the other case: "/f0/sys/boo" and
#        Tab gives BOOTV3, so the copy to /rd/bt works.
if [ "$REFERENCE" = 0 ]; then
    timeout 60 $EMU --headless --fd0 empty --fd1 empty --seconds 20 --reset-at 10 --dump-fb-at 19:"$T/wr.ppm" >/dev/null 2>&1
    lit=$(python3 - "$T/wr.ppm" <<'PY'
import sys
d = open(sys.argv[1], 'rb').read()
tok, pos = [], 0
while len(tok) < 4:
    while d[pos:pos + 1].isspace(): pos += 1
    s = pos
    while not d[pos:pos + 1].isspace(): pos += 1
    tok.append(d[s:pos])
w, h = int(tok[1]), int(tok[2])
px = d[pos + 1:]
print(sum(1 for y in range(28, h) for x in range(w) if any(px[(y * w + x) * 3:(y * w + x) * 3 + 3])))
PY
)
    [ "$lit" = 0 ] || { echo "FAIL warm reset with empty floppy drives printed messages ($lit lit pixels below row 28)"; exit 1; }
    if [ -n "$A01" ]; then
        cp "$A01" "$T/tab.raw" && chmod 644 "$T/tab.raw"
        : > "$T/tab.txt"
        K=$(printf 'copy /f0/sys/boo\t /rd/bt')'\ndir /rd >sa: }sa:\n'
        timeout 100 $EMU --headless --fd0 "$T/tab.raw" --seconds 40 --keys-at 20 --keys "$K" \
            --serial-a "file:$T/tab.txt" >/dev/null 2>&1
        tr -d '\r' < "$T/tab.txt" | grep -q ' bt$' ||
            { echo "FAIL Tab completion: /f0/sys/boo did not complete to BOOTV3 (no /rd/bt)"; exit 1; }
        echo "ok   V4.7x: a warm reset with empty drives is quiet, and Tab completes a name typed in the other case"
    else
        echo "ok   V4.7x: a warm reset with empty drives is quiet (Tab completion skipped: A01 not present)"
    fi
fi

# 13. The disk card's Z8530 (Z80 ports 60-63): a small Z80 program sends on
# channel B (file) and echoes channel A (TCP) plus one. Both ROMs.
python3 tests/card_scc.py rom "$T/cardscc.bin"
: > "$T/cardb.txt"
PORT=$((20000 + ($$ + 7) % 20000))
timeout 60 $EMU --headless --realtime --ssdcc-rom "$T/cardscc.bin" --ssdcc-serial-a "tcp:$PORT" \
    --ssdcc-serial-b "file:$T/cardb.txt" --seconds 10 >/dev/null 2>&1 &
EPID=$!
if python3 tests/card_scc.py client "$PORT" && [ "$(cat "$T/cardb.txt")" = "$(printf 'B!\n')" ]; then
    echo "ok   SSDCC Z8530: channel B sends, channel A echoes (Z80 ports 60-63)"
else
    kill $EPID 2>/dev/null || true
    echo "FAIL SSDCC Z8530: no echo on channel A, or no output on channel B"
    exit 1
fi
kill $EPID 2>/dev/null || true
wait $EPID 2>/dev/null || true

# 14. Hi-Tech C in the emulator (docs/howto/hitech-c.md): compile and run a
# program that uses PRINTF, then check that a source with an error gives exit
# status 1 and no output file. Needs library disk b150; skipped without it.
B150=$(ls "$SW"/disks/b150-*.raw 2>/dev/null | head -1)
if [ -n "$B150" ] && command -v python3 >/dev/null; then
    rm -rf "$T/ht" && mkdir "$T/ht"
    printf '#include <syscalls.h>\n#include "ht.h"\nmain(argc, argv)\nint argc;\nchar **argv;\n{\n\tPRINTF("hitech %%s %%d\\n", WORD, argc - 1);\n}\n' > "$T/ht/hi.c"
    printf '#define WORD "ok"\n' > "$T/ht/ht.h"
    printf 'main()\n{\n\tthis is not C;\n}\n' > "$T/ht/bad.c"
    APPLIX_DISKS="$SW/disks" timeout 300 tools/hitech.sh -o "$T/ht/hi.xrel" -r "a b" "$T/ht/hi.c" > "$T/ht/log.txt" 2>&1 ||
        { echo "FAIL Hi-Tech C: hi.c did not compile and run"; cat "$T/ht/log.txt"; exit 1; }
    grep -q '^hitech ok 2$' "$T/ht/log.txt" ||
        { echo "FAIL Hi-Tech C: the program did not print 'hitech ok 2'"; cat "$T/ht/log.txt"; exit 1; }
    [ "$(head -c 2 "$T/ht/hi.xrel" | xxd -p)" = 601a ] ||
        { echo "FAIL Hi-Tech C: the output has no .xrel header"; exit 1; }
    if APPLIX_DISKS="$SW/disks" timeout 300 tools/hitech.sh -o "$T/ht/bad.xrel" "$T/ht/bad.c" > "$T/ht/bad.txt" 2>&1; then
        echo "FAIL Hi-Tech C: a source with an error gave exit status 0"; exit 1
    fi
    [ ! -e "$T/ht/bad.xrel" ] || { echo "FAIL Hi-Tech C: a failed compile left an output file"; exit 1; }
    echo "ok   Hi-Tech C: a program compiled by the original compiler runs; an error gives exit status 1"
else
    echo "ok   Hi-Tech C skipped (library disk b150 not present)"
fi

# 15. disklib fsck: a small V4.2 file (first blocks in the directory entry) keeps
# its block map block, which counts as owned (no "lost" warning); --fix writes
# the bitmap as fscheck does: marks owned blocks, frees unowned ones (not while
# there are errors), needs --backup or --no-backup, and changes nothing else.
python3 - "$T/mkfs3.img" "$T" <<'PY' || { echo "FAIL disklib fsck --fix: building the images"; exit 1; }
import struct, sys
img, t = bytearray(open(sys.argv[1], "rb").read()), sys.argv[2]
B = 1024
root = struct.unpack(">H", img[6:8])[0]
def entry(name, d=root, nd=4):
    for b in range(d, d + nd):
        for i in range(0, B, 64):
            o = b * B + i
            if img[o:o + 32].split(b"\0")[0] == name:
                return o
def free_block():
    bm = struct.unpack(">H", img[4:6])[0] * B
    return next(b for b in range(1, 8999) if not img[bm + b // 8] & (0x80 >> (b & 7)))
def setbit(c, b, on):
    bm = struct.unpack(">H", c[4:6])[0] * B
    c[bm + b // 8] = (c[bm + b // 8] | (0x80 >> (b & 7))) if on else (c[bm + b // 8] & ~(0x80 >> (b & 7)))
# 1. F10 as a small file: its map block stays allocated, the entry lists the block
c = bytearray(img)
o = entry(b"F10")
bm = struct.unpack(">H", c[o + 52:o + 54])[0]
first = struct.unpack(">H", c[bm * B:bm * B + 2])[0]
c[o + 50:o + 52] = struct.pack(">H", struct.unpack(">H", c[o + 50:o + 52])[0] | 128)
c[o + 54:o + 56] = struct.pack(">H", 0xD742)
c[o + 56:o + 58] = struct.pack(">H", first)
open(t + "/ffb.img", "wb").write(c)
# 2. a used block that nothing owns
c = bytearray(img)
setbit(c, free_block(), True)
open(t + "/lostb.img", "wb").write(c)
# 3. a lost block and a cross-linked block: nothing may be freed
c = bytearray(open(t + "/fsck2.img", "rb").read())
setbit(c, free_block(), True)
open(t + "/lostx.img", "wb").write(c)
PY
python3 tools/disklib.py fsck "$T/ffb.img" | grep -q ': clean$' ||
    { echo "FAIL disklib fsck: a small file's block map block is reported as lost"; exit 1; }
python3 tools/disklib.py fsck "$T/lostb.img" | grep -q 'belong to nothing' ||
    { echo "FAIL disklib fsck: a lost block is not reported"; exit 1; }
python3 tools/disklib.py fsck --fix "$T/lostb.img" >/dev/null 2>&1 &&
    { echo "FAIL disklib fsck --fix: accepted without --backup or --no-backup"; exit 1; }
cp "$T/lostb.img" "$T/lostb.orig"
python3 tools/disklib.py fsck --fix --backup "$T/lostb.bak" "$T/lostb.img" >/dev/null ||
    { echo "FAIL disklib fsck --fix: a lost block was not fixed"; exit 1; }
cmp -s "$T/lostb.bak" "$T/lostb.orig" || { echo "FAIL disklib fsck --fix: the backup differs from the image"; exit 1; }
python3 tools/disklib.py fsck "$T/lostb.img" | grep -q ': clean$' ||
    { echo "FAIL disklib fsck --fix: the image is not clean afterwards"; exit 1; }
cp "$T/lostb.orig" "$T/lostb2.img"
python3 tools/disklib.py fsck --fix --backup "$T/lostb.bak" "$T/lostb2.img" >/dev/null 2>&1 &&
    { echo "FAIL disklib fsck --fix: overwrote an existing backup"; exit 1; }
[ "$(cmp -l "$T/lostb.orig" "$T/lostb.img" | wc -l)" -le 1 ] ||
    { echo "FAIL disklib fsck --fix: changed more than one bit"; exit 1; }
# a bit cleared under a file (an error) is set again
cp "$T/fsck1.img" "$T/fix1.img"
python3 tools/disklib.py fsck --fix --no-backup "$T/fix1.img" >/dev/null &&
    python3 tools/disklib.py fsck "$T/fix1.img" | grep -q ': clean$' ||
    { echo "FAIL disklib fsck --fix: a bit cleared under a file was not set"; exit 1; }
# with an error left (cross-linked blocks), nothing is freed
python3 tools/disklib.py fsck --fix --no-backup "$T/lostx.img" > "$T/lostx.txt" || true
grep -q 'not freeing' "$T/lostx.txt" && grep -q 'belong to nothing' "$T/lostx.txt" ||
    { echo "FAIL disklib fsck --fix: freed blocks while there were errors"; exit 1; }
echo "ok   disk library: fsck counts a small file's map block, --fix repairs the bitmap only"

# 16. disklib put, mkdir, rm: files go in and come back identical, a full directory
# grows, nothing is written when an operation fails, and the images stay fsck-clean.
DL="python3 tools/disklib.py"
rm -rf "$T/pw" && mkdir -p "$T/pw/base/sub" "$T/pw/many" "$T/pw/new/deep"
printf 'one\n' > "$T/pw/base/a.txt"; printf 'two\n' > "$T/pw/base/sub/b.txt"
python3 - "$T/pw" <<'PY'
import os, sys
r = sys.argv[1]
open(r + "/new/empty", "wb").close()
open(r + "/new/small", "wb").write(b"hello\n")
open(r + "/new/three.bin", "wb").write(bytes(i * 5 % 251 for i in range(3000)))
open(r + "/new/deep/big.bin", "wb").write(bytes(i * 7 % 251 for i in range(600 * 1024 + 5)))  # two block map blocks
for i in range(70):
    open(f"{r}/many/m{i:02d}", "wb").write(b"%d\n" % i)
PY
$DL mkfs "$T/pw/p.img" "$T/pw/base" --blocks 2000 >/dev/null || { echo "FAIL disklib put: mkfs"; exit 1; }
free() { $DL fsck "$1" | sed -n 's/.* \([0-9]*\) free$/\1/p'; }
clean() { $DL fsck "$1" | grep -q ': clean$'; }
same() { $DL get "$1" "$2" "$T/pw/got" >/dev/null && cmp -s "$T/pw/got" "$3"; rm -f "$T/pw/got"; }
free0=$(free "$T/pw/p.img")
# a tree, a file under a new name, and a file into a directory
$DL put "$T/pw/p.img" "$T/pw/new" /newtree >/dev/null && $DL put "$T/pw/p.img" "$T/pw/new/small" /sub/renamed.txt >/dev/null &&
    $DL put "$T/pw/p.img" "$T/pw/new/three.bin" /sub >/dev/null || { echo "FAIL disklib put: could not put"; exit 1; }
clean "$T/pw/p.img" || { echo "FAIL disklib put: the image is not clean after put"; exit 1; }
same "$T/pw/p.img" /newtree/deep/big.bin "$T/pw/new/deep/big.bin" && same "$T/pw/p.img" /newtree/empty "$T/pw/new/empty" &&
    same "$T/pw/p.img" /SUB/RENAMED.TXT "$T/pw/new/small" && same "$T/pw/p.img" /sub/three.bin "$T/pw/new/three.bin" &&
    same "$T/pw/p.img" /a.txt "$T/pw/base/a.txt" || { echo "FAIL disklib put: a file did not read back the same"; exit 1; }
# rm gives the blocks back
$DL rm "$T/pw/p.img" /sub/renamed.txt /sub/three.bin >/dev/null && $DL rm "$T/pw/p.img" /newtree 2>/dev/null && { echo "FAIL disklib rm: removed a directory without -r"; exit 1; }
$DL rm -r "$T/pw/p.img" /newtree >/dev/null && clean "$T/pw/p.img" && [ "$(free "$T/pw/p.img")" = "$free0" ] ||
    { echo "FAIL disklib rm: the free blocks are not back, or the image is not clean"; exit 1; }
# mkdir
$DL mkdir "$T/pw/p.img" /d1 /d1/d2 >/dev/null && $DL ls "$T/pw/p.img" /d1 | grep -q '/D1/D2/\|/d1/d2/' && clean "$T/pw/p.img" ||
    { echo "FAIL disklib mkdir"; exit 1; }
# a full directory (a new one holds 64) grows
$DL put "$T/pw/p.img" "$T/pw/many"/* / >/dev/null && clean "$T/pw/p.img" && same "$T/pw/p.img" /m69 "$T/pw/many/m69" &&
    same "$T/pw/p.img" /m00 "$T/pw/many/m00" && same "$T/pw/p.img" /a.txt "$T/pw/base/a.txt" ||
    { echo "FAIL disklib put: a full directory did not grow, or lost a file"; exit 1; }
# failures leave the image as it was
cp "$T/pw/p.img" "$T/pw/p.before"
$DL put "$T/pw/p.img" "$T/pw/new/small" /a.txt >/dev/null 2>&1 && { echo "FAIL disklib put: replaced a file without -f"; exit 1; }
$DL put "$T/pw/p.img" "$T/pw/new/small" /nodir/x >/dev/null 2>&1 && { echo "FAIL disklib put: into a missing directory"; exit 1; }
$DL put "$T/pw/p.img" "$T/pw/new/small" "/$(printf 'x%.0s' $(seq 40))" >/dev/null 2>&1 && { echo "FAIL disklib put: a name over 31 characters"; exit 1; }
head -c 3000000 /dev/zero > "$T/pw/huge"
$DL put "$T/pw/p.img" "$T/pw/huge" /huge >/dev/null 2>&1 && { echo "FAIL disklib put: a file bigger than the disk"; exit 1; }
cmp -s "$T/pw/p.img" "$T/pw/p.before" || { echo "FAIL disklib put: a failed put changed the image"; exit 1; }
$DL put -f "$T/pw/p.img" "$T/pw/new/small" /a.txt >/dev/null && same "$T/pw/p.img" /a.txt "$T/pw/new/small" && clean "$T/pw/p.img" ||
    { echo "FAIL disklib put -f: did not replace"; exit 1; }
python3 -c "import sys, zipfile; z = zipfile.ZipFile(sys.argv[2], 'w'); z.write(sys.argv[1], 'p.raw')" "$T/pw/p.img" "$T/pw/p.zip"
$DL put "$T/pw/p.zip" "$T/pw/new/small" /x >/dev/null 2>&1 && { echo "FAIL disklib put: wrote into a zip"; exit 1; }
# the OS reads what put wrote: put a Hi-Tech program on a copy of b150 and run it (needs b150)
B150=$(ls "$SW"/disks/b150-*.raw 2>/dev/null | head -1)
if [ -n "$B150" ] && [ -x tools/hitech.sh ]; then
    printf '#include <syscalls.h>\nmain(argc, argv)\nint argc;\nchar **argv;\n{\n\tPRINTF("put ok, %%d args\\n", argc - 1);\n}\n' > "$T/pw/pt.c"
    APPLIX_DISKS="$SW/disks" tools/hitech.sh -o "$T/pw/pt.xrel" "$T/pw/pt.c" >/dev/null 2>&1 || { echo "FAIL disklib put: building the test program"; exit 1; }
    cp "$B150" "$T/pw/b150.raw" && chmod u+w "$T/pw/b150.raw"
    $DL mkdir "$T/pw/b150.raw" /putdir >/dev/null && $DL put "$T/pw/b150.raw" "$T/pw/pt.xrel" /putdir >/dev/null ||
        { echo "FAIL disklib put: into a library disk copy"; exit 1; }
    : > "$T/pw/sa.txt"
    timeout 120 $EMU --headless --fd0 "$T/pw/b150.raw" --seconds 50 --keys-at 25 --keys '/f0/putdir/pt a b >sa:\n' \
        --serial-a "file:$T/pw/sa.txt" >/dev/null 2>&1
    grep -q 'put ok, 2 args' "$T/pw/sa.txt" || { echo "FAIL disklib put: the OS did not run the program put on the disk"; exit 1; }
    echo "ok   disk library: put, mkdir and rm; a program put on a disk runs on the 1616"
else
    echo "ok   disk library: put, mkdir and rm (run on the 1616 skipped: b150 or hitech.sh not present)"
fi

# 17. The host bridge (docs/bridge.md): the bridge driver from ../gcc1616 goes into a
# floppy's mrdrivers (once: a second add changes nothing), and with --bridge the
# control socket's file and run commands work on the running 1616/OS. Needs the
# gcc1616 repository and its cross compiler, and a library disk with an mrdrivers.
B003=$(ls "$SW"/disks/b003-*.raw 2>/dev/null | head -1)
if [ -x ../gcc1616/tools/gcc1616 ] && [ -n "$B003" ] &&
        ../gcc1616/tools/gcc1616 --mrd -w -o "$T/bridge.mrd" ../gcc1616/mrd/bridge.c ../gcc1616/mrd/bridge_asm.s >/dev/null 2>&1; then
    rm -rf "$T/bf" && mkdir "$T/bf"
    python3 tools/disklib.py get "$B003" /mrdrivers "$T/bf/mrdrivers" >/dev/null
    python3 tools/disklib.py mkfs "$T/bridge.img" "$T/bf" --name bridge >/dev/null
    EMU=$EMU timeout 300 tests/bridge_ops.sh "$T/bridge.img" "$T/bridge.mrd" || exit 1
    # Without --bridge the driver must stay quiet: no device, no agent, and the disk still boots.
    cp "$T/bridge.img" "$T/bridge2.img" && python3 tools/disklib.py mrd add "$T/bridge2.img" "$T/bridge.mrd" >/dev/null
    timeout 60 $EMU --headless --fd0 "$T/bridge2.img" --seconds 30 --keys-at 20 --keys 'echo booted >sa:\n' \
        --serial-a "file:$T/bridge2.txt" >/dev/null 2>&1
    grep -q booted "$T/bridge2.txt" || { echo "FAIL bridge: with --bridge off the disk with the driver does not boot to a prompt"; exit 1; }
    echo "ok   bridge: the driver does nothing without --bridge"
else
    echo "ok   bridge skipped (needs ../gcc1616 with its cross compiler, and library disk b003)"
fi

# 18. The ROM editor (edit): go to a marker (^K1 sets it, ^Q1 goes back to it)
# and delete a word (^T). V4.7x up to 1.0.1 took the marker from the wrong
# place (a bracket repair error) and stopped with a bus error; ^T called
# fwd_fnw without its second argument (../os47 README, V4.7x). Control
# characters in --keys type as Ctrl and the letter.
# printf octal: \021 ^Q, \013 ^K, \001 ^A, \024 ^T; \\n stays the --keys Return.
ED_KEYS=$(printf 'edit /rd/t\\none\\ntwo\\nthree\\n\021r\0131\021c\0211X\013x\\ntype /rd/t >sa:\\n')
ED_KEYS=$ED_KEYS$(printf 'edit /rd/u\\none two three\001\001\024\013x\\ntype /rd/u >sa:\\n')
timeout 120 $EMU --headless --seconds 40 --keys-at 12 --serial-a "file:$T/ed.txt" --keys "$ED_KEYS" >/dev/null 2>&1
[ "$(tr -d '\r' < "$T/ed.txt" | head -1)" = Xone ] || { echo "FAIL editor: ^Q1 did not go back to marker 1"; exit 1; }
tr -d '\r' < "$T/ed.txt" | grep -qx "one three" || { echo "FAIL editor: ^T did not delete the word"; exit 1; }
echo "ok   editor: ^K1 and ^Q1 marker, ^T word delete"

# 19. Screen dumps as PNG: a name ending in .png gives a PNG with the same
# pixels as the PPM taken at the same moment (decoded with Python's zlib: one
# IHDR, IDAT and IEND, 8-bit RGB, filter 0 on every row). With the CRT look on
# too, which writes the 1280 x 960 picture.
for blur in off soft; do
    timeout 60 $EMU --headless --crt-blur $blur --seconds 6 --dump-fb-at "5:$T/d.png" --dump-fb-at "5:$T/d.ppm" \
        >/dev/null 2>&1
    python3 - "$T/d.png" "$T/d.ppm" <<'PY' || { echo "FAIL png: --crt-blur $blur dump differs from the PPM"; exit 1; }
import struct, sys, zlib
png, ppm = open(sys.argv[1], "rb").read(), open(sys.argv[2], "rb").read()
assert png[:8] == b"\x89PNG\r\n\x1a\n"
pos, idat, ihdr = 8, b"", None
while pos < len(png):
    n, t = struct.unpack(">I4s", png[pos:pos + 8]); d = png[pos + 8:pos + 8 + n]
    assert zlib.crc32(t + d) == struct.unpack(">I", png[pos + 8 + n:pos + 12 + n])[0], t
    if t == b"IHDR": ihdr = struct.unpack(">IIBBBBB", d)
    if t == b"IDAT": idat += d
    pos += 12 + n
w, h = ihdr[:2]; assert ihdr[2:] == (8, 2, 0, 0, 0)
raw = zlib.decompress(idat); row = 1 + 3 * w
assert len(raw) == row * h and all(raw[y * row] == 0 for y in range(h))
pix = b"".join(raw[y * row + 1:(y + 1) * row] for y in range(h))
head = b"P6\n%d %d\n255\n" % (w, h)
assert ppm.startswith(head) and ppm[len(head):] == pix
PY
done
echo "ok   png: screen dumps as PNG match the PPM ($(wc -c < "$T/d.png") bytes, CRT look, against $(wc -c < "$T/d.ppm"))"

# 20. Compressed images and ROMs (archive.c): --rom with a zip of both halves
# and with a gzipped 128 KB image gives the same screen as --rom-h/--rom-l; a
# zipped floppy (A86) boots and takes a write, with a warning, and the zip is
# left as it was; a gzipped SCSI drive takes a copy between its partitions.
if [ -f rom/1616os_v45.zip ] && [ -f rom/1616oshv.045 ] && [ -f rom/1616oslv.045 ]; then
    $EMU --headless --rom-h rom/1616oshv.045 --rom-l rom/1616oslv.045 --seconds 8 --dump-fb "$T/ra.ppm" >/dev/null 2>&1
    $EMU --headless --rom rom/1616os_v45.zip --seconds 8 --dump-fb "$T/rb.ppm" >/dev/null 2>&1
    unzip -p rom/1616os_v45.zip 1616osv.045 | gzip > "$T/rw.gz"
    $EMU --headless --rom "$T/rw.gz" --seconds 8 --dump-fb "$T/rc.ppm" >/dev/null 2>&1
    cmp -s "$T/ra.ppm" "$T/rb.ppm" && cmp -s "$T/ra.ppm" "$T/rc.ppm" ||
        { echo "FAIL archive: --rom from a zip or .gz does not boot as the halves do"; exit 1; }
    echo "ok   archive: --rom from a zip of the halves and from a gzipped whole image"
else
    echo "skip archive ROM test (rom/1616os_v45.zip and its halves not present)"
fi
if [ -f "$A86" ] && [ -f "$A26" ] && [ -f "$B176" ]; then
    before=$(md5sum < "$A86")
    timeout 100 $EMU --headless --fd0 "$A86" --seconds 40 --keys-at 25 --serial-a "file:$T/az.txt" \
        --keys 'copy /f0/mrdrivers /f0/newfile\ndir /f0 >sa: }sa:\n' >/dev/null 2>"$T/az.err"
    grep -q newfile "$T/az.txt" && grep -q "is compressed: it is unpacked into memory" "$T/az.err" &&
        [ "$before" = "$(md5sum < "$A86")" ] ||
        { echo "FAIL archive: zipped floppy does not boot, take a write and stay unchanged"; exit 1; }
    python3 tools/disklib.py mkscsi "$T/zsd.img" "$A26" "$B176" >/dev/null && gzip -f "$T/zsd.img"
    timeout 100 $EMU --headless --scsi 0="$T/zsd.img.gz" --seconds 30 --keys-at 15 --serial-a "file:$T/zs2.txt" \
        --keys 'copy /s1/grep.xrel /s0/g.xrel\ndir /s0 >sa: }sa:\n' >/dev/null 2>&1
    grep -q g.xrel "$T/zs2.txt" || { echo "FAIL archive: gzipped SCSI drive does not take a copy"; exit 1; }
    echo "ok   archive: zipped floppy boots and takes a write (zip unchanged), gzipped SCSI drive"
else
    echo "skip archive disk test (A86, A26 or B176 zip not present)"
fi

# 21. Keeping the changes to a compressed image (tests/save_image_test.py):
# emu1616ctl save-image writes a zipped floppy and a gzipped SCSI drive to
# plain files, the units go on with those files, and a parts: drive is refused.
if [ -f "$A86" ] && [ -f "$A26" ] && [ -f "$B176" ]; then
    python3 tools/disklib.py mkscsi "$T/sisd.img" "$A26" "$B176" >/dev/null && gzip -f "$T/sisd.img"
    unzip -q -o "$A26" -d "$T/si"
    chmod 644 "$T/si/applix_a0026/applix_a0026.raw"
    if timeout 200 python3 tests/save_image_test.py "$EMU" "$T" "$A86" "$T/sisd.img.gz" \
        "$T/si/applix_a0026/applix_a0026.raw" >"$T/si.txt" 2>&1 && grep -qx ok "$T/si.txt"; then
        echo "ok   save-image: zipped floppy and gzipped SCSI drive saved and used; parts: refused"
    else
        echo "FAIL save-image: $(cat "$T/si.txt")"; exit 1
    fi
else
    echo "skip save-image test (A86, A26 or B176 zip not present)"
fi

# 22. Filename completion (Tab in the line editor): words with no match, one
# with the letter p (V4.7x up to 1.0.1 freed an unset pointer: the low byte of
# the "/" string's address is $70), a device (/rd), and real completions in
# the current directory and after a path (os-defects D11).
TAB=$(printf '\t')
TAB_KEYS="cd /rd\\nmacpic$TAB\\nprog$TAB\\n/rd$TAB\\necho >/rd/macpicfile\\nmacp$TAB >sa: }sa:\\n"
TAB_KEYS="${TAB_KEYS}type /rd/macp$TAB >sa:\\necho tab-done >sa:\\n"
timeout 120 $EMU --headless --ram-exp 0 --seconds 30 --keys-at 8 --serial-a "file:$T/tab.txt" --keys "$TAB_KEYS" \
    >/dev/null 2>&1
grep -q 'tab-done' "$T/tab.txt" || { echo "FAIL tab: the shell did not get through the Tab words"; exit 1; }
grep -q 'macpicfile' "$T/tab.txt" || { echo "FAIL tab: macp and Tab did not complete to macpicfile"; exit 1; }
echo "ok   tab: completion after macpic, prog and /rd, and of macp and /rd/macp"
