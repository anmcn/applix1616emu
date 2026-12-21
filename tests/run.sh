#!/bin/sh
# Smoke tests: boot the ROM headless and check the display and the serial console.
# Usage: tests/run.sh [--update]   (--update rewrites the golden screen hash)
set -e
cd "$(dirname "$0")/.."
EMU=build/emu1616
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
# The disk collection (not in the repository): $APPLIX_SOFTWARE, else software/
# here or beside the repository. Tests that need it are skipped without it.
SW=${APPLIX_SOFTWARE:-software}
[ -d "$SW" ] || [ ! -d ../software ] || SW=../software

# 1. Video console: boot, type "help", compare the screen with the golden hash.
timeout 120 $EMU --headless --seconds 14 --keys-at 8 --keys 'help\n' --dump-fb "$T/help.ppm" 2>/dev/null
got=$(sha256sum "$T/help.ppm" | cut -d' ' -f1)
if [ "$1" = "--update" ]; then echo "$got" > tests/help.sha256; echo "updated"; fi
want=$(cat tests/help.sha256)
[ "$got" = "$want" ] || { echo "FAIL video: screen hash $got, expected $want"; exit 1; }
echo "ok   video console (boot, keyboard, help)"

# 1b. 15 MHz 68010: the OS must detect both the processor and the speed.
timeout 120 $EMU --headless --cpu 68010 --seconds 14 --keys-at 8 --keys 'help\n' --dump-fb "$T/help10.ppm" 2>/dev/null
got=$(sha256sum "$T/help10.ppm" | cut -d' ' -f1)
if [ "$1" = "--update" ]; then echo "$got" > tests/help10.sha256; fi
want=$(cat tests/help10.sha256)
[ "$got" = "$want" ] || { echo "FAIL 68010: screen hash $got, expected $want"; exit 1; }
echo "ok   15 MHz 68010 boot (CPU and speed detected)"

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
timeout 120 $EMU --headless --cpu 68010 --no-enterproc-fix --seconds 40 --keys-at 8 --keys "$SEQ" >/dev/null 2>&1 || rc=$?
[ "$rc" -eq 3 ] || { echo "FAIL 68010 unpatched: expected the double fault halt (3), got $rc"; exit 1; }
echo "ok   68010 unpatched ROM still halts cleanly on the double bus fault"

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
    if [ "$1" = "--update" ]; then echo "$got" > tests/fdir.sha256; fi
    want=$(cat tests/fdir.sha256)
    [ "$got" = "$want" ] || { echo "FAIL floppy boot: screen hash $got, expected $want"; exit 1; }
    echo "ok   SSDCC floppy boot from /f0 and directory listing"
    cp "$IMG" "$T/rw.raw"; chmod 644 "$T/rw.raw"
    timeout 200 $EMU --headless --ram-exp 1 --fd0 "$T/rw.raw" --seconds 45 --keys-at 35 \
        --keys 'copy read.me bin/copied.txt\n' 2>"$T/fw.txt" >/dev/null
    n=$(grep -c "Regards" "$T/rw.raw" || true)
    [ "$n" -eq 2 ] || { echo "FAIL floppy write: copied text found $n times, expected 2"; exit 1; }
    echo "ok   SSDCC floppy write ($(grep 'block writes' "$T/fw.txt" | sed 's/ssdcc: //'))"
else
    echo "skip SSDCC floppy tests ($ZIP not present)"
fi

# 5. Control socket (tools/emu1616ctl): insert, swap and eject a floppy on a
# running machine, and a hard disk change held until a cold reset.
ZIP13=$SW/microbee-mspp/Collection_A/applix_a0013.zip
if [ -f "$ZIP" ] && [ -f "$ZIP13" ] && command -v unzip >/dev/null; then
    unzip -q -o "$ZIP13" -d "$T"
    chmod 444 "$T/applix_a0013/applix_a0013.raw"
    PORT=$((20000 + ($$ + 1) % 20000))
    timeout 120 $EMU --headless --serial-a "tcp:$PORT" --fd0 empty --hd0 empty --control "$T/ctl" \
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
    echo "ok   memory board SCSI: MRD install, /s0 and /s1, wait state copy, same drive as /h1 ($(grep '^scsi: .*sector' "$T/s.log" | sed 's/scsi: //'))"
else
    echo "skip memory board SCSI test (A86, A26 or B176 zip not present)"
fi
