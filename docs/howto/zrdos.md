# HOWTO: ZRDOS (CP/M on the SSDCC)

ZRDOS is CP/M 2.2 for the SSDCC disk controller card's Z80: Dennis L.
Wright's ZRDOS with a ZCPR3 command processor, ported to the Applix by Conal
Walsh in 1988 and sold by Applix with a revised card PAL (the CZPAL) and
64 KB of card RAM. The 1616 is the terminal and holds a RAM drive for it. The
emulator runs it at the card's Z80 level (`--ssdcc-rom`,
`docs/ssdcc-emulation.md`, "ZRDOS"). This HOWTO builds a loader disk, starts
ZRDOS, and uses its RAM drive and a CP/M floppy.

ZRDOS was a commercial product. The library disks that hold it are for local
use; do not pass the files on.

## What it needs

- **The card at the Z80 level** with the Applix V2.2 ROM (`rom/ssdcromv.22`)
  and 64 KB of card RAM (the default of `--ssdcc-ram`). The loader puts
  ZRDOS into the card's RAM through the ROM's memory write and call
  commands. Greyham's firmware has not been tried.
- **Library disk a052** ("Zrdos Boot disk loader old ver"): the loader
  `ZRDOS.XREL`, ZRDOS itself in `Z80.SYS`, the 1616 side in `68K.SYS`, and
  `ZSTOP.XREL`. a093 and a108 hold later builds of the same files, not tried
  here. Do not boot a052 itself: its 1989 `MRDRIVERS` or `CONFIG.EXEC`
  crashes `startup` with an address error on V4.5a and V4.7x.
- **Library disk sw11** (`/zrdos`): `ZRDOS.RAM`, the image of the RAM drive
  C:, which holds the CP/M system tracks and the utilities, plus Joe
  Moschini's tools for moving files between it and 1616/OS.
- **A larger RAM disk.** `ZRDOS.RAM` (72 KB) must be on `/rd`, and the
  default RAM disk is 24 KB. `--dip 80` sets the RAM disk switches for
  304 KB.
- **A CP/M floppy for drive A**, as a `.ds80` image: the format ZRDOS's BIOS
  uses on an 80-track drive (80 cylinders, two sides, ten 512-byte sectors).
  ZRDOS logs in drive A at start-up and waits for ever if `/f0` is empty.
  `tools/cpmdisk.py` makes, lists and fills these images.

## Steps

Run from the repository root, with the emulator built (`make`) and the disk
library in `../software/disks` (or `$APPLIX_DISKS`; see
`docs/howto/disk-library.md`).

1. Build a 1616/OS disk with the ZRDOS files:

```sh
D=/tmp/zrdos; mkdir -p $D/files
for f in ZRDOS.XREL Z80.SYS 68K.SYS ZSTOP.XREL; do
    python3 tools/disklib.py get a052 /$f $D/files/$f
done
python3 tools/disklib.py get sw11 /zrdos/ZRDOS.RAM $D/files/ZRDOS.RAM
python3 tools/disklib.py mkfs $D/loader.raw $D/files --load 68K.SYS=3C00
```

2. Make drive A, a blank CP/M disk:

```sh
python3 tools/cpmdisk.py new $D/a.ds80
```

3. Start the emulator with the loader disk in `/f1` and drive A in `/f0`:

```sh
./build/emu1616 --dip 80 --ssdcc-rom rom/ssdcromv.22 --fd0 $D/a.ds80 --fd1 $D/loader.raw
```

   The banner says "304K RAM disk" and "V2.2 disk controller".

4. At the `/rd>` prompt, copy the RAM drive to `/rd` and start ZRDOS:

```
cd /f1
copy ZRDOS.RAM /rd
option 6 100
zrdos
```

   `option 6 100` is what the library disks' start-up files set before
   `zrdos`. The loader prints "ZRDOS loader program." and then ZRDOS
   asks "Insert ZRDOS into drive A and press enter". Press Return. The
   screen clears to the ZRDOS v1.7 box, "50944 bytes free.", and the
   ZCPR3 prompt `A0>`, after "STARTUP ?" (there is no start-up file).

5. Use it. The command processor's only built-ins are `GET`, `GO`, `JUMP`,
   `NOTE` and `REN`; there is no `DIR`, `ERA` or `TYPE`. The programs are on
   the RAM drive:

```
c:
foreign
mcopy a:=c:foreign.com
```

   `C:` holds `COPYALL.SUB`, `DISKCOPY.COM`, `FOREIGN.COM`, `MCOPY.COM`,
   `SHOW.COM`, `SSFORMAT.COM`, `SUB.COM` and `ZXFER.COM`. `FOREIGN` prints
   "The foreign disk format has been installed". `MCOPY` copies, then
   verifies, and reports "0 Errors". MCOPY reads the keyboard while it
   runs, so do not type ahead of it.

6. Format a disk with `SSFORMAT`. The answers are single keys: drive `a`,
   sides `1`, density `d`, track `*` (all), sector size `2` (512 bytes),
   tracks `80`, then Space to start. It writes all 160 tracks.

7. Move files between the host and drive A with `tools/cpmdisk.py`, with
   the emulator stopped (or the disk out of the drive):

```sh
python3 tools/cpmdisk.py ls $D/a.ds80
python3 tools/cpmdisk.py get $D/a.ds80 FOREIGN.COM $D/foreign.com
python3 tools/cpmdisk.py put $D/a.ds80 some.com SOME.COM
```

   The same commands work on `ZRDOS.RAM`, the RAM drive's image, which is how
   to add programs to C:. Copy the changed file back onto the loader disk
   (step 1) so that step 4 copies it to `/rd`.

8. For a disk of programs with a directory lister, use the ZSDOS
   distribution disk. ZSDOS is a CP/M BDOS replacement by Harold F. Bower
   and Cameron W. Cotrill, released under the GPL in 1998
   ([zsdos.htm](http://www.gaby.de/ftp/pub/cpm/znode51/specials/zsdossrc/zsdos.htm)).
   Its `zsdos2.zip` holds the assembled programs, which
   `tools/zsdosdisk.sh` puts on a new `.ds80` disk (46 files, 426 KB
   free):

```sh
curl -o $D/zsdos2.zip http://www.gaby.de/ftp/pub/cpm/znode51/specials/zsdossrc/zsdos2.zip
tools/zsdosdisk.sh $D/zsdos2.zip $D/zsdos.ds80
./build/emu1616 --dip 80 --ssdcc-rom rom/ssdcromv.22 --fd0 $D/zsdos.ds80 --fd1 $D/loader.raw
```

   (The site's HTTPS certificate has expired; plain HTTP works.) Under
   ZRDOS these work: `ZXD` (directory list, Space for more), `FILEATTR`
   (lists the files with their attributes), `COPY` (copies and verifies;
   `copy a:x.com=a:zcal.com`), `DATSWEEP` (full-screen file manager),
   `ZPATH` (shows the ZCPR3 path) and `ZCAL` ("No clock", then its help).
   `TD` and `ZSCONFIG` stop with "ZSDOS or ZDDOS is required" and "DOS is
   not ZSDOS or ZDDOS". `FILEDATE` wants a DateStamper disk ("!!!TIME&.DAT
   missing"). The rest (`SETTERM`, `ZCNFG`, `PUTDS`, `INITDIR` and the
   stamp and clock tools) have not been tried; most are for ZSDOS itself.

## How it works

The loader sends `Z80.SYS` into the card's RAM at `6000` with the V2.2 ROM's
memory write command and calls it. A short stub sets the latch's MAP bit,
which takes the EPROM out of `0000`–`5FFF` and gives the Z80 64 KB of RAM.
It then takes the rest of the system from the 1616 into `C800` and jumps to
the BIOS at `DE00`. The BIOS talks to `68K.SYS` over the card's one-byte
handshake for the console and for drive C:, the RAM drive in
`/RD/ZRDOS.RAM`. It sends with `OUT (1C)`, which sets the command flag the
68000 sees at `$FFFFCD`. Drive A is the WD1772's drive 0, driven directly by
the BIOS. Drive B would be drive 1, here the 1616 loader disk, so do not use
it. `docs/ssdcc-emulation.md`, "ZRDOS", has the details.

## Open items

- Leaving ZRDOS and returning to 1616/OS (`68K.SYS` asks "Return to
  ZRDOS?", and `ZSTOP.XREL` turns ZRDOS off) has not been tried.
- The ZRDOS system disk itself, with ZCPR3's transient utilities (`DIR` and
  others), is not in the library. The RAM drive's programs and the ZSDOS
  disk's (step 8) stand in for it.
- Running ZSDOS itself in place of ZRDOS's BDOS (`ZSDOS.ZRL` at `D000`
  under the Applix BIOS) has not been tried; it would no longer be ZRDOS.
- Whether real Microbee DS80 disks number their sectors as this format
  does, and so whether Microbee images can be used directly, is not known
  (`docs/ssdcc-emulation.md`, open item 14).
- The a093 and a108 builds, the 40-track formats and `FOREIGN`'s other
  format have not been tried.
- The Z8530 serial ports on the card are not emulated; whether ZRDOS uses
  them is not known.
