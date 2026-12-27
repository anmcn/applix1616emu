# Running software in the emulator

Notes on getting particular 1616 packages to run in the emulator: what they
need from the machine, the emulator options to use, and their own commands
and settings. How the emulator models the hardware is in
`docs/emulator-design.md`; disk IDs are those of the disk library
(`tools/disklib.py`).

## General

- The 1616/OS shell reads plain numbers as hex. Decimal needs a leading dot:
  `option 6 .256`, `sseg mode .16`.
- 1616/OS V4 environment variables are set with the shell's `set` command:
  `set -e NAME=value` sets one, `set` lists them and `set -` deletes them
  all. Put the lines in `autoexec.shell` to keep them.
- Some programs need more than the default 32 KB of video RAM. The amount
  is set in the boot device's `mrdrivers` file (made with `buildmrd`) and
  takes effect at a level 0 reset (power on, or Ctrl+Shift+F11 in the
  window). The boot screen shows it ("64K video memory").
- A mouse needs `--serial-a mouse` (or `mouse:ms`, or `--serial-b`). Click
  in the window to capture the host mouse; Ctrl+Shift+F10 releases it.
- The default CRT look in the window, `--crt-blur sharp`, suits MGR's high
  resolution modes; `--crt-blur off` shows the exact pixels.

## Memory board SCSI disks (/s0 to /s3)

Disks on the memory board's SCSI port need the `scsidvr` driver. The
built-in V4.7x has it in ROM, so `/s0` (ID 0) and `/x0` (ID 1) appear with
no MRD. On V4.5a the
driver is loaded from `mrdrivers` on the boot disk; on V4.7x an MRD loaded
that way replaces the ROM's driver. How the emulator models the port is in
`docs/emulator-design.md`, "Memory board SCSI".

- A ready drive with the driver, utilities and editors: `tools/mksysdisk.sh`
  (`docs/howto/system-disk.md`).
- Attach a whole-drive image with `--scsi 0=drive.img` (ID 0 is `/s0` to
  `/s3`, ID 1 is `/x0` to `/x3`; on V4.5a ID 1 needs `xscsidvr.mrd`). The
  1616's drivers serve no other ID. `--scsi` fits the memory
  board even with `--ram-exp 0`, as a board with no RAM mapped.
- The same drive is the SSDCC's `/h0` and `/h1` (partitions 0 and 1), so a
  machine with both cards boots from `/h0` with no floppy: put
  `scsidvr.mrd` in `/h0/mrdrivers` and the driver adds `/s0` at boot. To add
  it, copy `/scsi/scsidvr.mrd` from b006 into `/h0/sys` and run `buildmrd`
  there with the existing driver list plus `scsidvr.mrd` (the options and
  list are in the disk's `makemrd.shell`, if it has one).
- A boot disk with the driver: make a work copy of a086 (`disklib.py work
  a86`), boot it, and type `copy /f0/scsi_mrdrivers /f0/mrdrivers`. The next
  boot shows "SCSI disk code installed". The driver files and the manual
  (`/scsi/scsi.doc`) are on a075, a086, b006 and b008; b006 has the source.
- Wait states make the driver faster on a real machine (the readme gives the
  best interleave as 2 with them and 3 without):
  `sdriver rw ww` turns them on (put it in `autoexec.shell`); `rn` and `wn`
  turn them off.
- The manual suggests `cd /s0!assign /h0 /s0!assign /h1 /s1` at the top of
  `autoexec.shell`, so that programs that name `/h0` use `/s0`.
- `disklib.py parts drive.img` lists the partitions, `disklib.py ls
  drive.img@1` lists `/s1`, and `disklib.py mkscsi drive.img a26 b176` builds
  a drive from file system images, one partition each (a flat `/h0` image
  becomes partition 0 this way). `scsiutil` on the
  support disks changes the partition table from inside the 1616.

## MGR (Bellcore window manager)

Sources: `mgr/README`, `mgr/doc/mgr.doc` and `mgr/doc/video.doc` on the MGR
disks (a081, a082, a087, and an installed copy under `/mgr`).

Needs:

- 64 KB of video RAM. Without it MGR stops with "Incorrect video RAM space
  setting in MRDRIVERS: fix & reboot". MGR supplies a suitable file as
  `/mgr/mrdrivers` (no drivers in it); any `mrdrivers` set for 64 KB works,
  such as one built while installing SSEG for its EGA modes.
- Its environment file `/usr/lib/environ`, found through the assigns in
  `/mgr/autoexec.shell` (`assign /mgr .`, `assign /usr/lib ./lib`). The file
  sets the screen size (`WIDE`, `HIGH`, `MAX_X`, `MAX_Y`), `HOME`, and
  `MGRSCREENINIT`, the program that sets up the display (`960b` gives
  960 x 512). `MGRCLEANUP` restores the display on exit.
- The MGR PAL, which the emulator fits by default.
- Memory: the emulator's default 4 MB expansion is plenty.

To run it from a hard disk with MGR under `/h0/mgr`:

    cd /h0/mgr
    autoexec
    mgr -F /mgr/font-16/greek.fnt -c

The Bellcore screen waits for a key; then the windows in `/mgr/.mgrc`
open. `autoexec` also binds the command to function key 8.

Mouse: MGR expects a three-button Mouse Systems ("PC Systems") mouse on
serial A, 5-byte packets at 1200 baud and 8 bits (`autoexec` sets
`serial a .1200 8 8 0 0`). Run the emulator with `--serial-a mouse`. Other
settings in `environ`:

| Setting | Effect |
|---|---|
| `MICROSOFTMOUSE` | use a two-button Microsoft mouse (3-byte packets, `serial a .1200 7 7 0 0`); both buttons together act as the third. Use `--serial-a mouse:ms` |
| `MOUSEXSCALE`, `MOUSEYSCALE` | sensitivity, 100 = 1:1 (the installed `environ` has 160) |
| `NONLINEARMOUSE` | move further when the mouse moves faster |
| `JOYSTICK` | use the joystick instead (not emulated) |

`mgr -m FILE` reads the mouse from another port. Alt+M (upper case M)
disconnects MGR from the mouse and connects it again.

Step-by-step setup: `docs/howto/mgr.md`.

## SSEG (Sixteen Sixteen Enhanced Graphics)

Conal Walsh's windowing graphics library, a memory resident driver used by
programs such as the examples on its disks. Release 2.7 is on b057
(distribution, with sources of the examples and screen savers) and b058
(installation); release 2 is on a055 with its manual. The manual is
`sseg.csh` inside a055 `/SSEG/Help.zoo`, a zoo archive (no zoo tool is
installed here; it was read with a throwaway extractor).

Installing: boot b058 (it runs `install`), choose the parts and the target
disk, then add `SSEG.mrd` to the boot disk's `mrdrivers` with `buildmrd` as
the installer says, and do a level 0 reset. The boot screen then shows
"SSEG v2.7 Resident Interface Loaded".

### Commands

The driver adds an `sseg` command to the shell:

| Command | Effect |
|---|---|
| `sseg mode NN` | set the video mode (decimal: `sseg mode .16`); "Mode not available" if it cannot, for example because another program owns the screen |
| `sseg mouse on`, `sseg mouse off` | enable or disable the mouse; the mouse settings below are read when it is enabled |
| `sseg saver on`, `sseg saver off` | enable or disable the screen saver |
| `sseg kill` | remove SSEG ("SSEG disabled", or "Cannot disable SSEG") |

### Video modes

| Mode | Picture | Colours |
|---|---|---|
| 0 | 320 x 200 | 16 |
| 1 | 640 x 200 | 4 (the 1616/OS default) |
| 12 | 320 x 350 | 16 |
| 16 | 640 x 350 | 4 |

Programs choose with `tinit(mode)`; the installer and the demos stay in the
current mode unless asked (`ssegxmp -16` asks for mode 16). Modes 12 and 16
are SSEG's EGA modes: they need at least 64 KB of video RAM, and a monitor
that can show 350 lines. They set the CRTC's "EGA bit", which on a board
with the MGR PAL selects MGR's mode; in the emulator the picture then shows
in two-level patterns. Use `--no-mgr-pal` to see them in colour
(`docs/emulator-design.md`, "Video modes and CRTC").

### Mouse and joystick settings

Environment variables, read when the mouse is enabled (`sseg mouse on`). The
defaults are the manual's.

| Variable | Default | Meaning |
|---|---|---|
| `MOUSEPORT` | none | serial device of the mouse, `sa:` with `--serial-a mouse`. Without it the mouse is not enabled |
| `MMCOL` | 2 | horizontal sensitivity, mickeys per pixel (larger is slower) |
| `MMROW` | 4 | vertical sensitivity, mickeys per pixel |
| `MSPEED` | 64 | double-speed threshold, mickeys per second |
| `MCLICKTIME` | 25 | double-click time in ticks (`MDBLTIME` in the release 2 manual) |
| `MSOFTMOUSE` | none | if set, a Microsoft 3-byte mouse (use `--serial-a mouse:ms`); otherwise the 5-byte mouse Applix sold |
| `JOYSTICK` | none | if set, use the joystick instead of a mouse (not emulated) |
| `JOYSAMPLE` | 2 | joystick sampling interval, x 20 ms |
| `JSXSENS`, `JSYSENS` | 6, 4 | joystick sensitivity, pixels per unit of threshold |
| `JSXTHRESH`, `JSYTHRESH` | 25, 25 | joystick movement threshold, n/128 |
| `JSXNEG`, `JSYNEG` | 0, 0 | invert an axis if non-zero |
| `JSSWAP` | 0 | swap the axes if non-zero |

To use the mouse:

    set -e MOUSEPORT=sa:
    sseg mouse off
    sseg mouse on

with the emulator started with `--serial-a mouse`. Programs such as mw4
(`/sseg/examples/mw4`) then take the mouse.

### Screen saver settings

The 2.7 driver also reads `SAVERNAME`, `SAVERTIME` and `SAVERKEY`, and the
sample `GenSaver` reads `GENSAVER` (a command line to run as the saver).
Their meanings are in appendix E of the 2.7 manual, which is not among the
disks found; the release 2 manual on a055 predates them.

Step-by-step setup: `docs/howto/sseg.md`.

## Minix (b066 to b069)

Step-by-step setup: `docs/howto/minix.md`.

Applix Minix (Tangled Web Software, 1988 and 1989) runs on the plain 68000
with no MMU: b066 says fork copies the child's segments because the 1616 has
none, and no source on b067 or b068 touches the MMU at `$F00000`. It is
started from 1616/OS (`minix` in `/minix/boot`) and returns through system
call 101. Its single disk task serves `/f0` to `/h1` by sending block read and
write commands to the SSDCC. It sets the card's interrupt flag (`$0D`) and
waits for EIRQ1, which the install notes wire to level 1 (INT LEVEL pins 5 and
14). The kernel installs its handler on the level 1 and level 5 autovectors
(`$64`, `$74`). Run it with `--ssdcc-irq 1`.

State (V4.7x): boots to `login:`, and root gets a shell in which `ls`, `cat`
and `df` work. It needs an unexpanded 1616 (`--ram-exp 0`): the console draws
at the fixed address `$78000`, which is the screen only without a memory
board. With one, the on-board RAM moves above the expansion RAM, and Minix
runs with its output in expansion RAM while the screen keeps the 1616/OS text.

Setting up, by the hard disk route in b066 `minix.install`:

- The sources on b067 and b068 are ARC archives written by a 68000 port of ARC:
  each header has 2 pad bytes after the 13-byte name. `tools/arc1616.py`
  removes them, and `nomarch` unpacks the result.
- The b069 executables and b067's `HELPFILE.Z` are `compress` files; `gzip -d`
  unpacks them on the host.
- No Minix root disk is in the library. `disklib.py mkminix` builds one from
  `proto.full` on the host, block for block as Minix's `mkfs1616` does under
  1616/OS. The sources come from `/minix` and `/commands`, which `disklib.py
  mkfs` also puts on a `/h0` image (about 1.9 MB, too large for a floppy) for
  the 1616/OS side. `proto.full` names `ar`, `make`, `true`, the profiler and
  `stevie`, which are not on the disks; both tools enter them as empty files.
  `minix.config` needs `floppy -u3` for a root on `/h1`.
- `mkfs1616` itself takes about 150 emulated seconds and prints nothing. Cut
  short, it leaves a root without `/etc`, and `init` then hangs after printing
  "Init can't open /etc/ttys" to a console that cannot show it. It leaves
  stack garbage after the super block's magic and in the last block, which
  `mkminix` writes as zeros; every other block is the same.

## ZRDOS (a052, a093, a108; sw11)

Step-by-step setup: `docs/howto/zrdos.md`.

ZRDOS with ZCPR3 is CP/M 2.2 on the SSDCC's Z80 (Conal Walsh, 1988; sold by
Applix with the CZPAL and 64 KB of card RAM). It needs the card at the Z80
level (`--ssdcc-rom`) and runs on the V2.2 ROM. The loader `zrdos` puts
`Z80.SYS` into the card; `68K.SYS` is the console and serves the RAM drive C:
from `/RD/ZRDOS.RAM` (sw11). Drive A is a floppy in ZRDOS's own 80-track
format with 512-byte sectors, a `.ds80` image that `tools/cpmdisk.py` makes
and fills. What the code does, and what the emulator had to add (the MAP bit,
the Z80's command flag, motor on from the WD1772, the format):
`docs/ssdcc-emulation.md`, "ZRDOS".

State (V4.7x and V4.5a): boots to the `A0>` prompt; the RAM drive's programs
run, `MCOPY` copies to drive A and verifies, and `SSFORMAT` formats it. a052
itself does not boot (its 1989 drivers crash `startup`), and the ZRDOS system
disk with ZCPR3's utilities is not in the library. The GPL ZSDOS distribution
disk's programs stand in for it (`tools/zsdosdisk.sh`): `ZXD`, `COPY`,
`FILEATTR`, `DATSWEEP` and `ZPATH` run; `TD` and `ZSCONFIG` need ZSDOS.

## Hi-Tech C (b150)

Step-by-step setup: `docs/howto/hitech-c.md`.

Applix's Hi-Tech C distribution disk (K&R C for 1616/OS; the `relcc` driver
runs `cpp`, `p1`, `cg68k`, `as68k`, `link` and `objtohex`) runs as it is.
`tools/hitech.sh` boots it in the emulator, compiles files on a second floppy
and returns the `.xrel`, optionally running the program. The 24 KB RAM disk is
too small for the temporary files of a 6 KB source, so `/temp` goes to the
source floppy. a083's `FIND.C` builds with it and does not crash where the
`find.xrel` from Utilities Disk 1 does.

## Open items

- The SSEG 2.7 manual (with its screen saver appendix) has not been found.
- The joystick is not emulated, so `JOYSTICK` in MGR or SSEG does nothing
  useful.
- Minix with a memory board: the console's `vidram` (initialised data in
  `TTY.XREL`) would need to point at the on-board RAM's new address, and
  whether the rest of Minix copes with more than 512 KB is unknown.
