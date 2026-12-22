# HOWTO: Greyham's SSDCC firmware

Greyham wrote his own firmware for the SSDCC disk controller card in 1988 and
1989, to replace the Applix ROM on the card's Z80. Version A.4e (12 January
1989) adds a disk cache in the card's RAM and nine logical drives with
settable characteristics: step rate, sides, sector size, which drive select
line, cache level. It also adds formatting, a whole-disk fast copy, MS-DOS
disk tools, Z80 memory tools and, in its HD build, SCSI hard disks through
an interface of its own. It is free to copy but not to sell
(`/DOC/COPYRIGHT.DOC`).

It comes as EPROM images for two builds: DC, for floppies only, and HD,
which adds SCSI. The utilities, MRDs and manuals come with them. The emulator
runs it at the card's Z80 level (`--ssdcc-rom`, `docs/ssdcc-emulation.md`).
This HOWTO boots it from a floppy, uses its tools and cache, and reaches a
hard disk through Greyham's own driver.

## What it needs

- **The card at the Z80 level.** `--ssdcc-rom FILE` runs the firmware on an
  emulated Z80 with the card's WD1772, its SCSI chip and 64 KB of RAM (the
  default of `--ssdcc-ram`). The built-in command-level card knows nothing
  of Greyham's commands.
- **Library disk b144** ("Greyhams Conversion - Disk Cache 2"): the
  firmware in `/HEX`, the utilities in `/BIN`, the drivers in `/MRD` and the
  manuals in `/DOC`, of which `DC.DOC` is the main one. sw07 has the same
  files, but its `HDA4E.HEX` has a damaged first line and does not start.
  b144 boots, and its `mrdrivers` already holds Greyham's floppy and hard
  disk drivers.
- **For hard disks:** a SCSI drive whose partitions hold 1616/OS V3 file
  systems, because Greyham's driver installs no others (step 5). The level
  0 boot must come from a floppy.

## Steps

Run from the repository root, with the emulator built (`make`) and the disk
library in `../software/disks` (or `$APPLIX_DISKS`; see
`docs/howto/disk-library.md`).

1. Make a writable copy of b144 and take the firmware off it:

```sh
D=/tmp/grey; mkdir -p $D
python3 tools/disklib.py work b144 $D/b144
python3 tools/disklib.py get $D/b144.raw /HEX/DCA4E.HEX $D/dca4e.hex
python3 tools/disklib.py get $D/b144.raw /HEX/HDA4E.HEX $D/hda4e.hex
```

2. Boot b144 with the DC build:

```sh
./build/emu1616 --ssdcc-rom $D/dca4e.hex --fd0 $D/b144.raw
```

   The banner shows "V10.4 disk controller": V4.7x prints the version
   byte `$A4` in decimal. On a level 0 reset the OS probes `/h0` and `/h1`,
   which this firmware treats as floppy units 2 and 3. Each probe restores a
   drive that is not there, which is the long pause `DC.DOC` warns about.
   b144's start-up file then shows its `READ.ME`, and the prompt is `/rd>`.

3. Try the utilities. They are in `/f0/bin`, which is not on the path:

```
xpath /f0/bin
readver
drivparm
drivetime 0
```

   `readver` prints "SSDCC Firmware Version:A.4". `drivparm` lists the nine
   logical units:

```
unit stepr 2step bitmap sizecode secpertrak tracks sides cachlev cngmet
 0     1     0     04      3        .5       .80     2      0      0
 1     1     0     08      3        .5       .80     2      0      0
 2     2     0     01      3        .5       .80     2      0      0
 3     2     0     02      3        .5       .80     2      0      0
 4     2     1     04      2        .9       .40     2      0      0
 ...
```

   Units 0 and 1 are the 1616/OS floppies on drive selects 0 and 1. Units 2
   and 3 use the /INUSE and /EJECT lines as drive selects 2 and 3, and 4 to
   7 are MS-DOS formats (512-byte sectors, 9 per track, 40 tracks).
   `drivetime 0` times the drive's rotation until Alt-C; it prints 27585
   over and over. `UTILITYS.DOC` gives "about 27775" for 300 rpm.

4. Turn on the cache. The last two `drivparm` fields are the cache level
   (0 none, 1 read, 2 write) and the disk change method. The others must be
   given as they are. For write caching on `/f1`, with a writable copy of
   A01 there (`--fd1`, after `disklib.py work a001 $D/a001`):

```
drivparm 1 1 0 8 3 .5 .80 2 2 0
copy /f0/doc/dc.doc /f1/bin/dc.doc
sync
```

   With write caching a write returns at once, and the block reaches the
   disk at `sync` or when the card has been idle for about a second. Run
   `sync` before changing a disk: the card cannot see a change (`cngmet`
   0) without a modification to the card (`DC.DOC`). b144 itself is full,
   so copy onto another disk.

5. Hard disks need the HD build and a drive. Greyham's driver,
   `/MRD/HDDVR.MRD`, which is already in b144's `mrdrivers`, installs a
   `/Hn` only for a partition whose root block says OS V3. a026 is one;
   b176 (V4.5) is not, so it shows what happens to a V4 partition:

```sh
python3 tools/disklib.py mkscsi $D/hd.img a026 b176
./build/emu1616 --ssdcc-rom $D/hda4e.hex --fd0 $D/b144.raw --scsi 0=$D/hd.img \
    --ram-exp 0 --no-memory-board
```

   `dir /h0` lists a026 (`flex`, `sed`, `autoexec.shell`) through Greyham's
   SCSI commands. `/h1` is "Bad block device": the driver skipped the V4.5
   partition. `--ram-exp 0 --no-memory-board` gives a machine with the
   SSDCC alone.

6. Read and write the card's memory with `zmwb` and `zmdb`:

```
/f0/bin/zmwb 7800 de ad be ef
/f0/bin/zmdb 7800 7803
```

   `zmdb` prints `7800-DE AD BE EF`. Greyham's firmware gives up between
   bytes that come slowly, so these commands must come from a program, as
   here. Typed from the 1616/OS monitor (`mwb ffffd1 08` and so on) they
   get no answer (`docs/ssdcc-emulation.md`, open item 9).

## The hard disk interface

The HD build reaches partitions with commands of its own, `1B` and `1C`,
not the ROM's block read and write. That is because its floppy side took
the unit numbers: units 2 and 3 are floppies. So the ROM's own `/h0` and
`/h1` do not work with it, the level 0 boot must come from a floppy, and
`hdconfig` must be Greyham's relinked copy (`/HARDDISK/HARDDISK.DOC`).
`HDDVR.MRD` installs `/H0` to `/H2` (`MAXUNIT` 2 in `/MRD/MAKEHD.SHELL`) and
sizes each bitmap from the partition's root block. `docs/ssdcc-emulation.md`,
"Why a separate hard disk interface", has the reasons and what running it
showed about the card's SCSI chip.

Two things to know:
- **The HD build needs a drive.** With no SCSI drive on the bus, the
  driver's probe at boot fails, and an error path in the firmware returns
  into empty EPROM. The card stops in its crash loop (the LED flashes), and
  the OS reports "Disk controller timeout". Use the DC build without a hard
  disk; `READ.ME` says the same for another reason ("less cache space").
- **New partitions are V4.** 1616/OS V4's `blockdev` and `disklib.py mkfs`
  (`$47`) write V4 root blocks, which `HDDVR.MRD` skips. A V3 partition has
  to come from a disk made under 1616/OS V3, such as a026.

## Checked

On V4.7x, as above: the DC build boots b144; `readver`, `drivparm`,
`drivetime 0` and `sync` work; a copy onto `/f1` at cache levels 0, 1 and 2
reaches the disk; and `zmwb` and `zmdb` work under both builds. The HD build
lists `/H0` from a026. On V4.7x and V4.5a, `tests/run.sh` (test 10) checks
that the HD build boots A01, copies a file and formats a blank disk, and
that it lists `/H0` with `HDDVR.MRD` and writes and reads Z80 memory with
`zmwb` and `zmdb`.

## Open items

- The MS-DOS tools (`dosdir`, `dosget`, `dosput`, `dosinit` and the
  rest): the emulator's drives hold 1 KB sectors only, so 512-byte MS-DOS
  disks cannot be read (`docs/ssdcc-emulation.md`, "The emulator today").
- Not tried: `fastcopy` (it needs two drives with identical
  characteristics), `format`, background formatting, `greysboot3` with
  `autoexec0`, the RAM-loaded `.CMD` version (`recvcmd`), and Greyham's
  `hdconfig` and `adaptec`.
- Disk change methods 2 to 4 need the card modification described in
  `DC.DOC`, which the emulator does not model.
