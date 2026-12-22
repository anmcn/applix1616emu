# SSDCC hard disks: units, partition table and size limits

How the SSDCC (1617 disk co-processor card) presents a SCSI hard disk to
1616/OS, from the Applix sources on the disk images, and what that means for
the emulator. Disk IDs are those of the disk library (`tools/disklib.py`);
`disklib.py get ID PATH -` prints a source file.

Sources read:

- `hdconfig.c` and `hdconfig.h`, "Hard Disk configuration program",
  9 June 1990, Mark Harvey (a077 and b032 `/src`). Older copies: b011 and
  b031 (1989), sw07 and b144 `/harddisk` (January 1989).
- `config.c`, `config.h` and `mac.h`, "Hard Disk Configuration Program V2.0",
  20 June 1990 (a077 `/src`).
- `hddvr.c`, an MRD that adds `/h2` and `/h3` (a077 `/src`); `hread.c`
  (sw07 `/HD_LIB`).
- `blockdev.c` V3.0, January 1990 (b007 `/tools`). The A01 boot disk carries
  a slightly later build (`/BIN/blockdev.xrel`, March 1990); its behaviour
  below was checked in the emulator.
- `ssdd.h` versions from 1988 to July 1990 (b144, a077, sw28), and the ROM
  driver `ksrc/ssrom/oldssdddvr.c` with `ksrc/include/reloc.h`.
- The memory board driver `ksrc/ssrom/scsidvr.c`, its manual `scsi.doc`
  (a086 `/scsi`) and `scsiutil.c` (b006 `/scsi`).
- The ROM release notes and utility sources on a077 (section "ROM release
  notes").
- Greyham's replacement firmware and its hard disk driver (sw07, b144);
  summarised in `docs/ssdcc-emulation.md`, "Greyham's firmware".
- SCSI supplement (`docs/Applix-1617-SCSI-Hard-Disk-Supplement.pdf`),
  chapters 2 and 3.

The Z80 ROM's handling of units and the partition table has been checked by
a targeted disassembly ("Z80 ROM V2.2: what the code does"); the rest of
the card's side is inferred from the 68000 programs that
talk to it and from the ROM release notes.

## Units

The 68000 names a partition by a unit number in block read and write
commands (`DCC_BLKREAD` 1, `DCC_BLKWRITE` 2: unit byte, block word, 1 KB of
data).

| Unit | Device | Installed by |
|---|---|---|
| 0, 1 | `/f0`, `/f1` floppies | ROM |
| 2, 3 | `/h0`, `/h1`: partitions 0 and 1 | ROM, if the card reports V2.0 or later |
| 4, 5 | `/h2`, `/h3`: partitions 2 and 3 | `hddvr.c` MRD |
| 16 | the partition table itself | used by `hdconfig` and `config` |

Unit `2 + n` is partition table entry `n`; the table allows 14 entries
(`hdconfig -p nn`). The ROM installs `/h0` and `/h1` without reading their
root blocks (`oldssdddvr.c`, unlike `ssdddvr.c`), so an absent disk shows up
only when it is used, and at start-up as a 10 s pause while `mon.c` retries
`/h0/mrdrivers`.

## Partition table (hdconfig format)

`hdconfig` reads and writes the table as one 1 KB block with `hread(1, buf, 16)`
and `hwrite(1, buf, 16)`: unit 16, block number 1. The comment says "in Vers >
2.2 block No. is the scsi device ID", and the value passed is `1`, which is the
ID 0 bit mask (`changeid(0) = 1 << 0`). Every copy from February 1989 on passes
1; the January 1989 copy on Greyham's disk (sw07 `/harddisk`) passes block 0, so
the convention changed between them. What block 1 of unit 16 means to a V2.2
ROM, and where on the drive the table is stored, is not stated, beyond the
release notes' "stored on SCSI drive 0, LUN 0". Partitions on SCSI ID 0, LUN 0
start at 512-byte sector 2 (`BLOCK_OFFSET`), so the table most likely occupies
sectors 0 and 1 of that drive (the first 1 KB). The memory board driver reads
its table from exactly there, and the two share disks (next section), which
supports this. The V2.2 ROM confirms it: it reads sectors 0 and 1 of ID 0
("Z80 ROM V2.2: what the code does").

Layout of the 1 KB table, all sector numbers in 512-byte sectors:

| Offset | Size | Content |
|---|---|---|
| `0 + 4n` | 3 | start sector of partition `n`, low byte first ("reverse order for the Z80"); the top three bits of the third byte hold the LUN |
| `3 + 4n` | 1 | SCSI target as a bit mask, `1 << id` |
| `256 + 12n` | 4 | partition size in sectors, big-endian |
| `260 + 12n` | 4 | SCSI ID, big-endian |
| `264 + 12n` | 4 | LUN, big-endian |
| 1023 | 1 | checksum: the low byte of the sum of bytes 0 to 1022 |

The first group is what the Z80 uses: bytes 2, 1 and 0 of an entry are
bytes 1 to 3 of a SCSI 6-byte READ or WRITE command (LUN and the 21-bit
sector address), and byte 3 selects the target. The second group lets
`hdconfig` show and edit the table.

`hdconfig` builds the start sectors by laying the partitions of each
target and LUN end to end: ID 0 LUN 0 starts at sector 2, other targets and
LUNs at sector 0. Sizes are typed in 1 KB blocks and stored doubled. The
largest size accepted is 65536 blocks (`SMAXSIZE`), but the OS limits below
are lower. After writing it sends `DCC_NEWDISK` so the card re-reads the
table. A table with a bad checksum is reported as "Partition info not
valid".

A 1 KB block of partition `n` at block `b` is therefore sectors
`start(n) + 2b` and `start(n) + 2b + 1` on the partition's target and LUN.

## Partition table (config V2.0 format)

`config.c` (June 1990) writes a different 1 KB block through the same unit
16 call. It starts like an Apple driver descriptor block (`sbSig` `$4552`,
block size, block count), has 16 entries of 16 bytes at offset 128
(offset in blocks, size in blocks, file system type `$16164F53`, SCSI ID,
LUN, block size code, spare), the magic number `$4D61726B` ("Mark") and a
version, and an Apple partition map in its second 512 bytes. Partitions start
at block 1. The program falls back to showing the old format when the magic
number is missing. It needs a later Z80 ROM than V2.2, which reads only the
hdconfig layout's first group ("Z80 ROM V2.2: what the code does").

## Other SCSI commands used by hdconfig

| Command | Bytes sent after it | Reply |
|---|---|---|
| `DCC_SET_ID` 40 | target bit mask | none |
| `DCC_SCSICMND` 38 | 10-byte command block, source address word, destination address word (Z80 buffer, `$7900`) | error byte, SCSI status byte, message byte |
| `DCC_READMEM` 7 | address word, length word | that many bytes of Z80 memory |
| `DCC_SFMT` 36 | magic word `$A45B`, interleave, defect list type (with the LUN bits), LUN | one status byte when the format ends |
| `DCC_SENSE` 37 | (defined; `hdconfig` sends REQUEST SENSE through `DCC_SCSICMND` instead) | |

`hdconfig` uses `DCC_SCSICMND` for TEST UNIT READY (`$00`), READ CAPACITY
(`$25`: capacity and block length, read back from `$7900` with
`DCC_READMEM`) and REQUEST SENSE (`$03`, 40 bytes). It probes IDs 0 to 3 and
LUNs 0 to 3 for the size display. The 1989 headers also define
`DCC_SCSREAD` 27 and `DCC_SCSWRITE` 28, dropped from the 1990 headers. These
are the block read and write of Greyham's HD firmware, where the unit is the
partition number; with that firmware the ROM's `/h0` and `/h1` do not work
and his `hddvr.c` MRD installs one device per partition, with bitmap
buffers sized from each root block.

## Size limits

Three limits apply, all below what the hardware could address:

1. **Block numbers are 16 bits.** The card protocol sends a block word, and
   the root block's `nblocks` field is an unsigned short. A partition can
   hold at most 65,535 blocks, and `blockdev` rounds the count down to a
   multiple of 8, so 65,528 in practice.
2. **The ROM's bitmap buffers are fixed.** `oldssdddvr.c` gives `/h0` the bitmap
   buffer at `bitmaps + 3 KB` and `/h1` the one at `bitmaps + 8 KB`; `reloc.h`
   sets `HD0SIZE` 5 and `HD1SIZE` 2 (KB of bitmap). One KB of bitmap covers 8192
   blocks, so `/h0` can be at most 40,960 blocks (40 MB) and `/h1` at most
   16,384 blocks (16 MB). The supplement says 40 MB and 8 MB; the V2.2 ROM
   release notes give 16 MB for both on 1616/OS V3 and, from V4.0, 40 MB and
   16 MB, which matches the buffers. Nothing checks this: a larger partition's
   bitmap overwrites the next buffer (`/h0` into `/h1`'s, `/h1` into the
   character driver table). OS defect D5.
3. **`blockdev` does not check the count.** It reads the number of blocks
   into an `int` and stores it in the 16-bit field: 65,536 becomes 0 and
   102,400 becomes 36,864. OS defect D4.

Checked in the emulator with `blockdev /h0` (A01) on blank images, then a
fresh boot, `dir /h0` and a copy:

| Image | Blocks entered | Root block `nblocks` | Result |
|---|---|---|---|
| 10 MB | 10,240 | 10,240 | works |
| 40 MB | 40,960 | 40,960 | works |
| 48 MB | 49,152 | 49,152 | appears to work; the bitmap overruns into `/h1`'s buffer |
| 64 MB | 65,536 | 0 | "Directory error on /h0: Invalid block" |
| 100 MB | 102,400 | 36,864 | works, as a 36 MB disk |

So a `/h0` image should be at most 40 MB and given at most 40,960 blocks, and
a `/h1` image at most 16,384 blocks. The emulator warns when a hard disk image
is larger than that. The OS reads a fixed disk's bitmap only at start-up, so
start the emulator again (or `reset cold`) after `blockdev`.

## Memory board driver (`/s0` to `/s3`)

The memory/SCSI board's NCR5380 is driven by an MRD, not the ROM:
`ksrc/ssrom/scsidvr.c` (driver version `$11`) with `scsi.c`, documented in
`scsi.doc` (a075, a086 `/scsi`). Its partitioning program is `scsiutil -p`
(source `scsiutil.c`, July 1990, b006 `/scsi`). The disk is the same disk:
`scsi.doc` section 1.4 says that with the board and the SSDCC on one SCSI
cable the first partition is reachable as both `/s0` and `/h0`, and tells the
user to `assign /h0 /s0` (and so on) so that only one driver writes to it.

How the driver finds its partitions (`init_scsi()`):

1. It reads 1 KB at block 0 of the drive, sectors 0 and 1, with partition
   offset 0. The target is fixed when the driver is built: ID 0 for
   `scsidvr.mrd`, ID 1 for `xscsidvr.mrd` (devices `/x0` to `/x3`). The LUN
   is always 0.
2. It takes the first four 32-bit words, low byte first, keeps the low 24
   bits and halves them: the start of each partition in 1 KB blocks. This is
   the same first group of entries that `hdconfig` writes. Byte 3 (the
   target mask) is ignored, and so are the sizes at offset 256 and the
   checksum.
3. Partition `i` exists while the next start is greater than its own; the
   fourth is always tried. A partition's size is not taken from the table
   but from its own root block (`nblocks`).
4. For each partition whose root block reads and has `nblocks` > 0 it
   allocates a bitmap buffer of that size (at most 20,000 bytes, about
   160,000 blocks) and installs `/s0` to `/s3` as multi-block drivers.
5. Block `b` of partition `i` is 512-byte sectors `2 (start + b)` and the
   next, on the fixed target and LUN 0.

`scsiutil -p` reads and writes only sector 0. It writes 16 entries: the start
sector of each partition, counted from sector 2, with `LUN + 1` in byte 3,
and every entry after the last holds the end of the last partition. That end
marker is what lets the driver see the last partition. It does not write the
sizes at offset 256 or the checksum in byte 1023.

Differences from the SSDCC (`/h0`, `/h1`):

| | SSDCC with ROM driver | Memory board MRD |
|---|---|---|
| Devices | `/h0`, `/h1` (`/h2`, `/h3` with `hddvr.mrd`) | `/s0` to `/s3` (`/x0` to `/x3` for ID 1) |
| Table read by | the Z80, sectors 0 and 1 of ID 0 | the 68000, sector 0 and 1 of the drive |
| Target and LUN | per partition, from the table | fixed: one target per driver build, LUN 0 |
| Partition sizes | the table | each partition's root block |
| Bitmap buffers | fixed, 40,960 and 16,384 blocks (D5) | sized from the root block |
| Largest partition | 40 MB for `/h0` | 65,535 blocks (16-bit `nblocks`), about 64 MB |
| Checksum | checked by `hdconfig` | not checked |

Points where the two tools' tables disagree:

- `hdconfig` writes only `No_part` entries, so nothing records where its
  last partition ends; the entry after it is whatever the block held before.
  The memory board driver then installs that last partition only if the
  following entry happens to be larger, or if it is the fourth. A table
  written by `hdconfig` alone may lose the last `/s` device.
- `hdconfig` puts the LUN in the top three bits of byte 2, which the memory
  board driver keeps as part of the 24-bit start. With LUN 0 (the only case
  the driver supports) these bits are zero.
- `scsiutil` changes sector 0 only, so the sizes at offset 256 and the
  checksum go stale and `hdconfig` then reports "Checksum error in partition
  table".
- `scsiutil` assumes 512-byte sectors; `hdconfig` also handles drives with
  1 KB sectors.

## ROM release notes

a077 `/release_notes` holds Mark Harvey's notes for the card's ROMs:
`v2.0_rom.doc` (ROMs dated 20 November 1988), `v2.2_rom.doc` and `v2.d`
(V2.2/2.3, 30 July 1989; `v2.d` is the newer, DrDoc source) and
`programs.doc` (the utilities, 21 August 1989). They describe the commands
from the 68000's side; there is no Z80 source on the disk.

Units and the table:

- Block read and write accept units 0 to 16. Units 0 and 1 are the floppies,
  2 to 15 are hard disk partitions, and "Unit 16 is special and specifies a
  read of the SCSI partition table".
- "The partition table is stored on SCSI drive 0, LUN 0 so this one MUST be
  formatted first and always be on the SCSI bus." Which sectors of that
  drive hold it is not stated.
- Drives are formatted with 512-byte sectors; "internal routines read in 2
  sectors to make up 1 K blocks", because not all drives can be formatted
  with 1 KB sectors.
- The target used outside the table (`DCC_SET_ID`) defaults to mask 1
  (ID 0), and the card's own ID (`DCC_SETZ80_ID`) to `$40` (ID 6). Both go
  back to these defaults at every reset.

Preparing a drive, in the notes' order: run `adaptec.xrel` or `xebec.xrel`
if the drive is behind one of those controllers, format it with `hdconfig`
option 0, set the partitions with option 2, then run `blockdev` on each
partition "to allow the 1616 OS to write in its boot block etc.", and reset
if the partition was not marked removable so the OS reads its bitmap. The
OS boots only from a partition whose root block names a boot block
(`bootup()` in `ksrc/ssrom/blockio.c`; Tech Ref 5-5), so a partition
initialised without a boot program loads `/h0/mrdrivers` but is skipped
when the OS looks for a disk to boot, and `autoexec.shell` does not run.
The standard boot program is `bootv3` (a001 `/SYS/BOOTV3`, a077
`/sys/bootv3`). A Xebec controller forgets the drive parameters at every
reset, so a drive behind one cannot be booted from.

Commands not covered above, with the bytes sent after the command byte:

| Command | Bytes sent | Reply | Use |
|---|---|---|---|
| `$04` format floppy | unit, magic word `$B57E`, track count, 10-byte sector order | error byte | `blockdev` uses 1, 4, 2, 5, 3 on side 0 and 3, 1, 4, 2, 5 on side 1 |
| `$0D` set interrupt | 2 bytes, one bit per unit (bit 7 of the first is unit 0) | none | interrupt the 68000 before the error byte; for Minix, unused by 1616/OS; only zero or non-zero is tested; emulated (`--ssdcc-irq`) |
| `$0E` read interrupt flags | none | 2 bytes | |
| `$10` read sector | unit, size code (0 = 128 to 3 = 1024 bytes), track, sector (from 1), side | error byte, then the data if it is 0 | floppies only; used by a077's MS-DOS disk tool `dos.exec` |
| `$11` write sector | as `$10`, then the data | error byte | |
| `$21` rezero | none | | |
| `$22` reset SCSI bus | none | | |
| `$23` start/stop | 1 byte: bit 0 = start, LUN in bits 5 to 7 | | `shutdown` and `startup` park and wake a drive |
| `$25` sense | none | 4 bytes: error number, then the block number with the LUN in the top 3 bits of the first byte | |
| `$27` status | none | status and message bytes of the last SCSI command | |

The error message command returns at most 64 characters. Error code 9 is
special: its message is the ROM's assembly date (`sdc_id.xrel`); `hdconfig`
V1.1 needs a ROM assembled after 20 October 1988.

Z80 memory: ROM at `$0000`–`$5FFF`, RAM at `$6000`–`$7FFF`, and an optional
second bank at `$8000`–`$FFFF`. The ROM's variables start at `$6000` (about
1.5 KB) and its stack at `$7800`, so the area above `$7800` is free for user
code (the `$7900` buffer of `DCC_SCSICMND`). The Z80 runs in interrupt
mode 1 with the maskable interrupt vectored through `$7800`, which reset
points at a warm start. V2.1 and later use the NMI, which must be strapped
on the card. A jump table at `$100` starts with cold and warm boot. User
code must keep IX and IY, which the ROM uses as pointers.

## The emulator today

The drive on `--scsi 0=` (shared with the memory board's NCR5380) serves
units 2 and 3. It is a whole-drive image of 512-byte sectors, or a drive
built from volume files with `parts:H0,H1`, whose table the emulator makes
(`docs/emulator-design.md`, "Memory board SCSI"). The emulator reads the
table from the drive's first 1 KB at start-up, at a cold reset and on
`DCC_NEWDISK`, and maps unit `2 + n` to entry `n`:

- the start is bits 0 to 20 of the entry and the target is the mask in
  byte 3 (`scsiutil` writes `LUN + 1` there, which for LUN 0 is mask 1, ID 0);
  an entry with LUN bits set is left unmapped;
- the size is `hdconfig`'s size field when the checksum is good, else up to the
  next larger start (the memory board driver's rule), else to the end of the
  drive; capped at 65,536 blocks;
- a missing entry or target leaves the unit empty ("SCSI ID n is not
  responding").

This matches the V2.2 ROM, which reads the table from sectors 0 and 1 of
ID 0 ("Z80 ROM V2.2: what the code does"). Differences: the ROM reads a
re-loaded table from partition 0's target rather than always ID 0, maps
units 2 to 15 where the emulator has only `/h0` and `/h1`, and does not
check a partition's size, where the emulator ends each unit at its
partition. `disklib.py mkscsi` turns flat images into such a drive, one
partition each, with `hdconfig`'s sizes, IDs and checksum, so `hdconfig`
accepts the table; `parts:` does the same without copying the images.

Unit 16, `DCC_SET_ID`, `DCC_SCSICMND`, `DCC_READMEM` and `DCC_SFMT` are still
ignored, so `hdconfig` and `config` cannot run; `scsiutil` (memory board) can
change the table instead. Disks made with `blockdev` work, once `blockdev` has
also written a boot program if the disk is to boot. Sector access (`$10`,
`$11`) is ignored too, so `dos.exec` cannot read MS-DOS floppies, and error
code 9 returns "Invalid error number" instead of a date.

## Z80 ROM V2.2: what the code does

A targeted disassembly of `docs/programmables/SSDCC V2.2/SSDCC ROM V2.2.bin`
(listing tool: `tools/z80list.py`; addresses are Z80 addresses). Only the
command dispatch, the block read path, the partition table and the error
messages were followed.

- **Size and dumps.** The program is 8 KB (`$0000`-`$1FFF`); `$2000`-`$5FFF`
  is erased. `rom/1616ssdv.022` is identical below `$6000` and also holds a
  capture of the card's RAM (`$6000`-`$7FFF`). `rom/ssdcromv.22` differs only
  in the erased `$4000`-`$5FFF`, where every difference is `$FF` read as
  `$7F`: a reading fault, not another build. All three are the same ROM.
- **Command loop** (`$0133`): waits for bit 1 of port `$00`, reads the byte
  from port `$18`, and dispatches on it (`DCC_BLKREAD` 1 at `$0349`,
  `DCC_BLKWRITE` 2 at `$047C`, `DCC_ERRMES` 3 at `$1747`, `DCC_NEWDISK` `$40`
  at `$0254`).
- **Units** (`$04A4`): units 0 and 1 go to the floppy code (`$0B18`); unit 16
  takes the low byte of the block number as a SCSI target mask and reads or
  writes block 0 of that target, so `hdconfig`'s block 1 means sectors 0 and
  1 of ID 0 (the January 1989 copy's block 0 selects no target at all); units
  above 16 give error `$10`; units 2 to 15 use partition entry `unit - 2`.
- **Partition mapping** (`$0435`): the block number is doubled into 512-byte
  sectors and the entry's first three bytes (low byte first, the LUN in the
  top bits of the third) are added to it; the entry's fourth byte becomes the
  target mask. Nothing checks a size or the table's checksum, so a block past
  the end of a partition reaches the next one.
- **Loading the table** (`$03AF`, read at `$067A`): when the flag at `$60CC`
  is set, the ROM sends READ(6) for sectors 0 and 1 (length 2) to the target
  whose mask is at `$603C`, and copies the first 56 bytes of the result (14
  entries) to `$6039`. It tries three times, then reports error `$12` ("Can
  not read partition table on Scsi device") and tries again at the next
  access. `$603C` is byte 3 of entry 0: at reset it holds the ROM's default
  (mask 1, ID 0); after a load it holds the loaded table's own entry 0, so a
  later re-read goes to the target of partition 0.
- **When it is read**: the card's reset code (`$0206`) copies a default table
  from `$05C7` (four 8 MB partitions on ID 0 at sectors 2, 16386, 32770 and
  49154, never used for transfers) and sets the flag; `DCC_NEWDISK` sets it
  again. So the table is read at the first hard disk access after a reset or
  a `DCC_NEWDISK`.
- **Only the first group of the table is used.** The sizes, IDs and LUNs at
  offset 256 and the checksum are `hdconfig`'s own; the `config` V2.0 layout
  (entries at offset 128) would not work with this ROM.

Error codes, from the message routine (`$1747`); the OS shows only the text:

| Code | Message | Code | Message |
|---|---|---|---|
| `$01` | FDC Still busy | `$12` | Can not read partition table on Scsi device |
| `$02` | Timed out reading - drive is busy | `$13` | unexpected loss of /busy on scsi bus |
| `$03` | Record not found | `$16` | No /RDY signal from /F, then the unit |
| `$04` | LOST DATA | `$17` | Read error or Write error, SCSI ID, LUN, block |
| `$05` | Need to force an intrupt to FDC | `$18` | Function not operative at the moment |
| `$06` | Write Protected | `$19` | Bad magic No. for format |
| `$07` | Format error | `$20`-`$23` | 128 to 1024 byte sector disk. No read performed |
| `$08` | CRC error in data | `$24`-`$27` | Error in bus phase - Command, Data, Status, Message expected |
| `$09` | the sign-on ("Written By Mark Harvey") | `$28` | Set up FDC OK ready fro read / write |
| `$0A` | SCSI bus is in a free state | `$0B`, `$0C` | Read error, Write error, with the SCSI status |
| `$0D` | Error in sending SCSI sommand block | `$0E` | Error in bus phase |
| `$0F` | SCSI ID n is not responding | `$10` | Unit No. requested is too big |
| `$11` | SCSI bus timeout | other | Invalid error number |

Port use, from the IN and OUT instructions: `$20`-`$27` are the card's
NCR5380 registers 0 to 7 (the ROM polls `$24`, current bus status, and `$25`,
bus and status, and writes `$21`-`$23`, the initiator command, mode and target
command registers); `$28`-`$3F` are not used. `$40`-`$43` behave like the
WD1772 (status or command, track, sector, data) and `$60`-`$63` like the
Z8530 (`$30`, error reset, written to `$60` and `$62`); `$00`, `$08`, `$10`,
`$18` and `$1C` are the 68000 interface and the card's latches. These last
three groups were not traced in detail.

## Open items

1. Resolved: the V2.2 ROM reads the table from sectors 0 and 1 of the drive
   (READ(6), length 2), at first from ID 0, and unit 16's block number is the
   target mask ("Z80 ROM V2.2: what the code does").
2. Resolved for V2.2: it reads only the first 56 bytes (`hdconfig`'s first
   group); the `config` V2.0 format needs a later ROM, which one is not known.
3. Resolved: units 2 to 15 map to entries 0 to 13; only `/h0` to `/h3` have
   drivers in the sources found.
4. The user's old drive was on the memory board (`/s0`, `/s1`), booted
   through the SSDCC's `/h0`. A dump would confirm the table it carries.
