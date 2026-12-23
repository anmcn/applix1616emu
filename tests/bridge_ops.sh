#!/bin/bash
# The host bridge end to end (docs/bridge.md): boots a copy of a 1616/OS disk that
# has the bridge driver in its mrdrivers, with --bridge, then copies a file in and
# out, lists, makes and removes, and runs commands through the control socket.
#
#   tests/bridge_ops.sh DISK.img[@N] BRIDGE.mrd
#
# DISK is copied first; the original is not changed. Prints ok/FAIL lines and exits
# 1 on the first failure. EMU is the emulator (default build/emu1616).
cd "$(dirname "$0")/.."
EMU=${EMU:-build/emu1616}
DL="python3 tools/disklib.py"
spec=$1 mrd=$2
img=${spec%@*}
part=; [ "$img" != "$spec" ] && part=@${spec##*@}
T=$(mktemp -d)
EPID=
trap '[ -n "$EPID" ] && kill $EPID 2>/dev/null; wait 2>/dev/null; rm -rf "$T"' EXIT
fail() { echo "FAIL bridge: $*"; exit 1; }

cp "$img" "$T/disk.img" && chmod u+w "$T/disk.img"
$DL mrd add "$T/disk.img$part" "$mrd" > /dev/null || fail "mrd add"
$DL mrd add "$T/disk.img$part" "$mrd" | grep -q "already in" || fail "a second mrd add changed the disk"
case $part in
'') media="--fd0 $T/disk.img" ;;
*) media="--scsi 0=$T/disk.img" ;;
esac
$EMU --headless --bridge $media --control "$T/sock" --seconds 100000 > "$T/emu.log" 2>&1 &
EPID=$!
C="tools/emu1616ctl -s $T/sock"
export EMU1616_TIMEOUT=120
for i in $(seq 120); do
    $C status 2>/dev/null | grep -q "agent running" && break
    kill -0 $EPID 2>/dev/null || fail "the emulator stopped: $(tail -3 "$T/emu.log")"
    sleep 1
done
$C status | grep -q "agent running" || fail "the agent did not start ($($C status 2>&1 | tail -1))"
root=$([ -n "$part" ] && echo /h0 || echo /f0)
[ -n "$part" ] && [ "$($C file ls /s0 2>/dev/null | wc -l)" -gt 0 ] && root=/s0

head -c 6000 /dev/urandom > "$T/in.bin"
$C file put "$T/in.bin" $root/bridged.bin || fail "put"
$C file get $root/bridged.bin "$T/out.bin" || fail "get"
cmp -s "$T/in.bin" "$T/out.bin" || fail "the file came back different"
$C file ls $root | grep -qi ' bridged.bin$' || fail "ls does not show the file"
$C file mkdir $root/bdir && $C file ls $root | grep -qi '^d .* bdir$' || fail "mkdir"
$C file rm $root/bridged.bin && ! $C file ls $root | grep -qi 'bridged.bin' || fail "rm"
$C file get $root/nosuchfile "$T/x" 2> "$T/err" && fail "get of a missing file succeeded"
grep -q "code -17" "$T/err" && [ ! -e "$T/x" ] && [ ! -e "$T/x.part" ] || fail "a failed get: wrong error, or a file left behind"
$C run "echo hello from run" > "$T/run.txt" || fail "run"
tr -d '\r' < "$T/run.txt" | grep -qx "hello from run" || fail "run: no output ($(head -c 200 "$T/run.txt"))"
$C run "dir $root" | tr -d '\r' | grep -qi bdir || fail "run: dir output"
$C run "nosuchcommand" | grep -q "exit status" || fail "run: no exit status for a missing command"
echo "ok   bridge: put, get, ls, mkdir, rm and run on a running 1616/OS"
