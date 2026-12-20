#!/bin/sh
# Smoke tests: boot the ROM headless and check the display and the serial console.
# Usage: tests/run.sh [--update]   (--update rewrites the golden screen hash)
set -e
cd "$(dirname "$0")/.."
EMU=build/emu1616
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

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
