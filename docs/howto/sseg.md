# HOWTO: SSEG

SSEG! (Sixteen Sixteen Enhanced Graphics) is Conal Walsh's graphics and
windowing library for the 1616: a memory resident driver (`SSEG.mrd`) that
programs call, with C, as68k and ssasm libraries, examples and screen savers.
It is on library disks b057 and b058, both titled release 2.7, and a055
(release 2, with the manual). b057 is the later one: its `#mods` starts with
"rel 2.8 - 13 Jan 92", though the driver still signs on as "SSEG v2.7", and it
has two more screen savers (`GenSaver`, `NTS`). This HOWTO uses b057.
Commands, video modes and the mouse settings are in `docs/software-notes.md`,
"SSEG".

With the steps below SSEG loads at boot ("SSEG v2.7 Resident Interface
Loaded") and its examples run, on both V4.7x and V4.5a.

## What SSEG needs

- **The driver in `mrdrivers`.** `SSEG.mrd` is loaded at a level 0 reset
  from `mrdrivers` on the boot device, which `buildmrd` builds. a001
  `/BIN/BUILDMRD.XREL` is used here; its manual is b001 `/DOC/BUILDMRD`.
- **64 KB of video RAM** (`buildmrd -v64`) for the EGA modes 12 and 16. The
  other modes work with the default 32 KB.
- **For modes 12 and 16 in colour, `--no-mgr-pal`.** These modes set the
  CRTC bit that selects MGR's one-bit mode on a board with the MGR PAL. With
  the PAL (the emulator's default) the picture is 1280 x 350 in two-level
  patterns; without it, 640 x 350 in colour (`docs/emulator-design.md`,
  "Video modes and CRTC").
- **A mouse for some programs.** Draw and mw4 need one, enabled through
  `MOUSEPORT` as in step 5.

## Steps

Run from the repository root, with the emulator built (`make`) and the disk
library in `../software/disks` (`docs/howto/disk-library.md`). The scratch
directory is `$S`.

1. Build a hard disk image holding `buildmrd` and the SSEG files. The
   1616/OS file names are not case sensitive, so `/h0/sseg/support/sseg.mrd`
   finds `Support/SSEG.mrd`:

```sh
export APPLIX_DISKS=../software/disks
S=/tmp/sseg
mkdir -p $S/tree/bin $S/tree/sseg
python3 tools/disklib.py get a001 /BIN/BUILDMRD.XREL $S/tree/bin/buildmrd.xrel
for d in Support Examples ScreenSavers; do
    python3 tools/disklib.py get b057 /$d $S/tree/sseg/$d
done
python3 tools/disklib.py mkfs $S/h0.img $S/tree --blocks 8192 --name ssegdisk
```

2. Boot it and build `/h0/mrdrivers`. The image has no boot program, so the
   prompt is `/rd>`, and nothing is on the path: give `buildmrd` in full.

```sh
./build/emu1616 --scsi 0=parts:$S/h0.img --serial-a mouse
```

```
/h0/bin/buildmrd -v64 -o/h0/mrdrivers /h0/sseg/support/sseg.mrd
```

3. Cold start to load it: quit and start the emulator again, which is what was
   checked, or type `syscall .101`, as the `buildmrd` manual says. The boot
   screen shows "Loading /h0/mrdrivers", "64K video memory", "1 drivers
   occupying $B364 bytes" and "SSEG v2.7 Resident Interface Loaded". The driver
   adds the `sseg` command.

4. Run the examples in `/h0/sseg/examples/c`:

| Program | What it does |
|---|---|
| `ssegxmp` | pattern-fill demo with a control panel; Esc exits. `ssegxmp -16` runs it in mode 16 (the mode follows a minus sign) |
| `ssegwink` | windowing demo: F1 help, F2 to F4 add bouncing balls, laser lines and Times Square windows |
| `sortdemo` | sorting algorithms drawn as bars, with sound |
| `four` | four-in-a-line game |
| `draw` | doodle with the mouse; exits at once, without a message, if the mouse is not enabled. A mode number may follow (`draw 16`) |
| `mw4` | Missile Wars; needs the mouse ("Sorry, this program requires a mouse."). Run it from its directory, since it reads `mw4.rsrc` |

   The as68k and ssasm examples (`Patt`, `Wedge`, `FWedge`, `WWedge`) are in
   `/h0/sseg/examples/as68k` and `ssasm`.

5. To use the mouse, the emulator needs `--serial-a mouse` (as in step 2),
   then:

```
set -e MOUSEPORT=sa:
sseg mouse off
sseg mouse on
```

   Click in the window to capture the host mouse; Ctrl+Shift+F10 releases
   it.

6. To change the mode for programs that keep the current one, use
   `sseg mode` with a decimal number: `sseg mode .16`, then `ssegwink`.
   Without the dot the number is read as hexadecimal.

A headless check: the screen dumps at the end show the boot screen with the
SSEG line and then the ssegxmp demo. Add `--rom-h rom/1616_U25H.rom
--rom-l rom/1616_U26L.rom` for V4.5a, which also prints "SCSI ID 1 is not
responding" for the missing `/h1`.

```sh
./build/emu1616 --headless --scsi 0=parts:$S/h0.img --seconds 40 --keys-at 12 \
    --keys '/h0/bin/buildmrd -v64 -o/h0/mrdrivers /h0/sseg/support/sseg.mrd\n'
./build/emu1616 --headless --scsi 0=parts:$S/h0.img --seconds 40 --keys-at 12 \
    --keys '/h0/sseg/examples/c/ssegxmp\n' --dump-fb $S/xmp.ppm
```

## The installer

b057 and b058 also boot into `Install`, which asks about the system and copies
the parts chosen to a target disk. It then says to add `SSEG.mrd` to the boot
disk's `mrdrivers` with `buildmrd` and to do a level 0 reset, which is steps 2
and 3 above. Boot it with `--fd0` on a writable copy of the disk (`disklib.py
work b057`) and the target as `--scsi 0=parts:FILE`. The installer was run from
b058 earlier in this project; this HOWTO does not depend on it.

## Open items

- The screen savers (`/h0/sseg/screensavers`) were not tried. The driver
  reads `SAVERNAME`, `SAVERTIME` and `SAVERKEY`, and `GenSaver` reads
  `GENSAVER`, but their meanings are in appendix E of the 2.7 manual, which
  is not on the disks.
- The release 2 manual (a055 `/SSEG/Help.zoo`) is a zoo archive, and no zoo
  tool is installed here.
- The examples were only started; their controls were not worked through.
  ssegwink, Four and SortDemo were checked as far as their opening screens,
  Draw and mw4 as far as the pointer and the title screen.
