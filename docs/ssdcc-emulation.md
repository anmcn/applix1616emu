# SSDCC emulation

How the emulator models the 1617 disk co-processor card (SSDCC): what it does
now, and what running the card's own Z80 firmware would take. The 68000 side
of hard disks (units, partition table, size limits) is in
`docs/ssdcc-hard-disk.md`; this document is about the card.

Sources read:

- The card manual, `docs/Applix-1617-Disk-Co-processor-Card.htm`, section 2
  (design overview: Z80 memory and I/O maps, input port, drive select latch,
  interrupts, wait states, 68000 interface) and the start of section 3
  (floppy interface). The WD1772 command summary later in section 3 and the
  diagnostic listing in the appendix were skimmed, not read in full.
- Mark Harvey's ROM release notes on a077 (summarised in
  `docs/ssdcc-hard-disk.md`, "ROM release notes").
- Greyham's replacement firmware, version A.4e, 12 January 1989, on sw07
  (b144 holds the same files, sw06 an older driver set): `doc/dc.doc` (the
  protocol manual), `doc/changes.doc`, `doc/utilitys.doc`, `doc/drives.doc`,
  `harddisk/harddisk.doc`, `read.me`, `mrd/hddvr.c`, `inc/ssdd.h`,
  `inc/checkver.inc`, `loaddc.shell`, and the firmware images in `/hex`.
- The emulator's own `src/ssdcc.c`.

- `docs/programmables/SSDCC V2.2/PAL16L8 ZPAL1 V8.pld.txt`, a 2023
  reconstruction of the Z80 decode PAL marked "first draft guess ... Not
  tested yet"; it agrees with the manual's maps.

Not read: the card schematic, the SPAL equations, and the Z80 code of
Greyham's firmware. The V2.2 ROM has had a targeted disassembly ("Disassembling
the V2.2 ROM").

## Two levels of emulation

1. **Command level (built).** `src/ssdcc.c` answers the byte protocol the
   68000 sees: each command is decoded and carried out against flat 1 KB
   block images. No Z80 runs. This is enough for 1616/OS's own driver, the
   boot, `blockdev` and the disk utilities that use block read and write.
2. **Z80 level (phase 1 built, `--ssdcc-rom FILE`).** Run a Z80 at 8 MHz with
   the card's EPROM, RAM, latch, input port and handshake registers, and emulate
   the WD1772 and, for hard disks, the card's NCR5380. Everything the firmware
   does then works without the emulator knowing the protocol: Z80 memory access
   and calls, the SCSI commands `hdconfig` sends, sector-level floppy access
   (MS-DOS disks), formatting, the card's serial ports, and replacement firmware
   such as Greyham's.

The command level stays useful at the Z80 level as a fallback: it needs no
firmware image and is much faster to start (no spin-up or retry delays).

## Card hardware (manual section 2)

Z80H at 8 MHz (16 MHz oscillator divided by two). The manual says all I/O
and ROM accesses get one wait state and RAM runs without; Greyham's drive
speed figure fits a wait on opcode fetches from the EPROM only (open item
11).

Memory map:

| Z80 address | Contents |
|---|---|
| `0000`–`5FFF` | EPROM (24 KB of a possible 32 KB; size set by a DIP switch) |
| `6000`–`7FFF` | RAM0, always present (common bank) |
| `8000`–`FFFF` | RAM0 (BANK low) or RAM1 (BANK high); with 8 KB chips only the first 8 KB is used, and RAM0's 8 KB repeats at `E000`–`FFFF` |

The Applix firmware keeps its variables from `6000` up (about 1.5 KB) and
its stack from `7800` down; `7800`–`7FFF` is free for user code, and the
interrupt mode 1 vector points at `7800`, which reset sets to a warm start.
A jump table at `0100` starts with cold and warm boot.

I/O map. The ZPAL decodes A7 to A5, so `80`–`FF` select nothing and each
chip below has a 32-port block; a 74LS138 splits `00`–`1F` into 8-port
blocks for the card's own registers:

| Port | Name | Function |
|---|---|---|
| `00` | PORT | read only input port |
| `08` | LATCH | write: drive select latch; read: drive status |
| `10` | ZINTS / ZCLRINT | write (LSB 0): interrupt the 68000 (EIRQ1); read: clear the Z80's pending interrupt |
| `18` | SDATA | read: byte from the 68000; write: byte to the 68000 |
| `20`–`3F` | SCSIBASE | NCR5380 |
| `40`–`5F` | FDCBASE | WD1772 |
| `60`–`7F` | SCCBASE | Z8530 (two serial ports): `60` B control, `61` B data, `62` A control, `63` A data |

Input port (`00`): bit 0 SCOMMAND (the byte in the receive latch was written
to the 68000's command address), bit 1 ZRXRDY (a byte from the 68000 is
waiting), bit 2 ZTXRDY (the 68000 has read the last byte sent), bit 3
diagnostic mode switch. Bit 3 is high with the switch off: the V2.2 ROM tests
it at `05FF` and, while it is low, loops writing a counter to every chip and
testing its RAM.

Drive select latch (`08`, write): bit 7 MAP (unused by Applix firmware),
bit 6 BANK, bit 5 side select, bit 4 motor on and the card's LED, bit 3
drive select 1, bit 2 drive select 0, bit 1 /EJECT, bit 0 /INUSE. Reading
`08` gives bit 1 /DISK CHANGE and bit 0 /READY of the selected drive.
Greyham's firmware never reads the latch back; it keeps a copy, so /EJECT
and /INUSE can be rewired as drive selects 2 and 3. The V2.2 ROM does read
it back: it changes one bit with `IN A,(08)`, `SET` or `RES`, `OUT (08),A`
(at `0B3D`, `0C1C` and others), so bits 7 to 2 must read as written, or the
first such change sets BANK and switches RAM0 out of `8000`–`FFFF`. The
emulator returns the latch in bits 7 to 2 and the drive status in bits 1
and 0 (open item 10).

68000 side (`$FFFFC1` to `$FFFFD1`, odd addresses):

| Address | Access | Function |
|---|---|---|
| `$FFFFC1` | read / write | ZDATA: byte from / to the Z80 |
| `$FFFFC3` | read | SCLRINT: clear the 68000's interrupt |
| `$FFFFC3` | write | SINTZ (LSB 0): interrupt the Z80 |
| `$FFFFC9` | read | bit 7 SRXRDY: a byte from the Z80 is waiting |
| `$FFFFCB` | read | bit 7 STXRDY: the Z80 has taken the last byte |
| `$FFFFCD` | read | bit 7 ZCOMMAND (command flag towards the 68000) |
| `$FFFFD1` | write | SCOMMAND: as ZDATA, with the command flag set |

The command flag is the 68000's A4, latched when it writes: `$FFFFD1` has A4
set and `$FFFFC1` has it clear. ZTXRDY is the complement of SRXRDY and
ZRXRDY the complement of STXRDY, so each direction is a single one-byte
latch with a full flag. The emulator's command-level card already decodes
these addresses (`SSDCC_LO` in `src/bus.c`).

Interrupts: the 68000 can interrupt the Z80 (strapped to /INT or /NMI), and the
Z80 can raise EIRQ1 on the 68000 (strapped to a 68000 level on the main board).
1616/OS uses neither. Minix uses EIRQ1 (`docs/software-notes.md`, "Minix"). The
V2.2 ROM raises it (`OUT (10h)` with 0, at `$1E83`) before the status byte of a
block command while the flag set by `$0D` is non-zero, and lowers it (`OUT
(10h)` with 1, `$1E87`) only at its warm start. The card manual says the 68000
clears it by reading SCLRINT. Minix never does, and it starts its processes with
the interrupt mask at 0, so a latched EIRQ1 would interrupt it forever. Its
install notes ask for the V2.0 ROM, which may pulse the line instead (open item
8). The SCSI chip's IRQ goes to the Z80's NMI on cards running odd-numbered SCSI
ROMs (V2.1, V2.3); V2.0 and V2.2 poll.

WD1772: its INTRQ is not connected; the firmware polls the status register,
including DRQ for each data byte. So the FDC model needs no interrupt, but
the Z80 must keep up with one byte every 32 µs at double density, which a
cycle-counted Z80 and an FDC paced in Z80 cycles give for free.

## Firmware that could run

| Image | Where | Size | Notes |
|---|---|---|---|
| Applix V1.4 | `docs/programmables/SSDCC V1.4/SSDCC ROM V1.4.bin` (same as `rom/ssddromv.14a`) | 32 KB dump | floppy only |
| Mark Harvey V2.2 | `docs/programmables/SSDCC V2.2/SSDCC ROM V2.2.bin`, `rom/ssdcromv.22`, `rom/1616ssdv.022` | 32 KB dumps | floppy and SCSI; all three say "Assembled 21-JUNE-1989" but differ (open item 3); the emulator reports `$22`, as V4.5a expects |
| Greyham DC A.4e | sw07 `/hex/dca4e.hex` | 6,325 bytes at `0000`–`197D` | floppy only, with cache |
| Greyham HD A.4e | b144 `/HEX/HDA4E.HEX` | from `0000` to `26D2` | floppy plus Mark Harvey's SCSI routines ("Assembled 29-OCT-1988"). sw07's copy has a damaged first line that loses the `0000` and `0008` records, so it cannot start |
| Greyham CMD A.4e | sw07 `/cmd/dca4e.cmd` | | TRSDOS load module; loaded into Z80 RAM after each reset by `recvcmd` through the bootstrap `dclim.cmd`; has no fastcopy or read ID |

The Intel hex files decode without checksum errors. Greyham's versions
report themselves as `$Ax` (`readver` prints the byte as two hex digits, so
A.4 is `$A4`); 1616/OS treats anything from `$20` up as a SCSI-capable card.

## Greyham's firmware

Greyham rewrote the card's firmware in Z80 code in 1988–89; it is
distributed as EPROM images and as a RAM-loaded version, free to copy and
modify but not to sell (`doc/copyright.doc`). What it changes, from
`doc/dc.doc` and `doc/changes.doc`:

- **Disk cache.** All free RAM (8 KB to 64 KB, sized at start-up) is a block
  cache with three levels per drive: none (default), read cache (write
  through), and write cache (writes return 0 at once; the first write after
  a disk change is written through to catch write protection). Eviction is
  by use count over an 800-entry table, with dirty blocks kept longer.
  Dirty blocks are written when the card has been idle about 1 s, before
  the motors go off, on `sync` and on a level 0 reset. A reset of the 1616
  loses whatever is still dirty.
- **Per-drive characteristics** for nine logical units (0 to 8): step rate,
  double stepping (40-track disks in 80-track drives), the latch bitmap that
  selects the drive, sector size (128 to 1024), sectors per track, tracks,
  sides, cache level and disk change method. Block numbers are mapped to
  track, side and sector from these. Defaults: units 0 and 1 are the 1616/OS
  floppies, 2 and 3 use /INUSE and /EJECT as drive selects 2 and 3, and 4 to
  7 are MS-DOS drives 0 to 3.
- **Disk change detection** by the drive's DISK CHANGE line, by RDY held
  until the disk is removed, or by DISK CHANGE wired to RDY. Any method
  needs a card modification so drives can be selected with the motor off
  (IC19 pins 2 and 4). The card scans the drives while idle. 1616/OS's
  `DCC_NEWDISK` is ignored because the card knows better.
- **Retries**: seek errors twice after a restore, CRC errors four times,
  record-not-found once after a restore (not on track 0, where the WD1772
  already spends five revolutions).
- **Error messages with numbers**: "Read CRC Error On Unit x, Track y,
  Sector z", "No RDY Signal From Unit x" and so on, formatted by the Z80.
  The codes themselves are declared unstable; only the text is meant to be
  shown, which is how 1616/OS uses them.
- **Formatting** in the background when write caching is on, a single-track
  format (`$05`), and IBM-style index address marks where they fit.
- **Fast copy** (`$18`): a whole-disk mirror copy between two drives,
  reading each track in one revolution by learning its sector order.
- Speed and drive tests: drive revolution timing (`$19`) and read sector ID
  (`$15`).

Commands (`doc/dc.doc`, "Interprocessor Communication"; hex):

| Command | Bytes sent | Reply |
|---|---|---|
| `00` abort | | |
| `01` / `02` block read / write | unit, block word (+ data) | as Applix, but the data length follows the unit's sector size |
| `03` error message | code | string, 0 |
| `04` format | unit, `$B5 $7E`, tracks, skew table (sectors x sides bytes) | error byte |
| `05` format one track side | unit, `$B5 $7E`, track, side, IAM flag, skew table | error byte |
| `07` / `08` / `09` | Z80 memory read, write, call | as Applix |
| `0A` | | version (`$Ax`) |
| `0B`, `0C` | 1616/OS version (ignored), step rate | |
| `0D` | interrupt flag | EIRQ1 raised whenever an error byte is ready |
| `12` / `13` / `14` | set / reset / read latch bits | |
| `15` read sector ID | unit, track, side | error byte, sector |
| `16` / `17` | set / show drive characteristics (9 bytes) | error byte (+ 9 bytes) |
| `18` fast copy | source, destination | error byte |
| `19` drive timing | unit | error byte, 16-bit count |
| `1A` sync | unit (`FF` = all) | error byte |
| `1B` / `1C` | SCSI block read / write (HD version) | as `01` / `02`, unit = partition |
| `40`–`43` | new disk (ignored), reset levels 0 to 2 | |

Commands `16` to `1A` were renumbered in A.4a to avoid the SCSI ROMs'
numbers. `12` still collides with `DCC_DIRREAD` (18) in Mark Harvey's later
headers.

Consequences for the 1616:

- With the HD version, hard disk partitions are reached only through
  `1B`/`1C`, with the partition as the unit. Units 2 and 3 of `01`/`02` are
  floppies. The ROM's `/h0` and `/h1` drivers (which use `01`/`02` units 2
  and 3) therefore do not work; Greyham's `mrd/hddvr.c` replaces them and
  installs one `/hN` per partition, sizing each bitmap buffer from the root
  block instead of using the ROM's fixed buffers (D5 does not apply).
  Booting from a hard disk still needs a floppy for the level 0 reset.
- The ROM still sees a version from `$20` up and installs `/h0` and `/h1`;
  their units select drives that are not there, which is the long pause
  after the version number on a level 0 reset that `dc.doc` warns about.
- `hdconfig` must be the copy linked with Greyham's library: the January
  1989 `hdconfig` reads the partition table as `1B` unit 16, block 0.

`docs/howto/greyham.md` shows how to run it in the emulator: the DC build
from a floppy, its utilities and cache, and the HD build with his driver.

### Why a separate hard disk interface

From his documents (`dc.doc`, `changes.doc`, `harddisk/harddisk.doc`,
`read.me`, `mrd/hddvr.c`) and from running the HD A.4e build with his driver
at the Z80 level:

- **The floppy side came first and took the unit numbers.** His firmware
  has nine logical units, 0 to 8, each with its own drive characteristics
  (step rate, sides, sector size, drive select bitmap, cache level). Units
  2 and 3 are floppies on /INUSE and /EJECT (A.1b, "units 2 and 3 default
  to use INUSE as DS2 and EJECT as DS3") and 4 to 7 are MS-DOS drives, and
  block read and write move the unit's own sector size. So units 2 and 3 of
  `01`/`02` could no longer mean `/h0` and `/h1`; SCSI arrived last (A.4c,
  "Support for SCSI added. Non-trivial.") and needed new commands, `1B` and
  `1C`, with the partition as the unit.
- **The ROM's hard disk drivers were too limited to keep.** They serve two
  partitions with fixed bitmap buffers (OS defect D5). `hddvr.c` installs
  one `/Hn` per partition, up to `/H7` (`MAXUNIT`, 2 in the shipped build),
  and sizes each bitmap from the partition's root block.
- **The cost:** the ROM's own `/h0` and `/h1` stop working, so a level 0
  boot must come from a floppy whose `mrdrivers` holds `hddvr.mrd`;
  `hdconfig` must be his relinked copy; and `hddvr` installs only
  partitions whose root block says OS V3 (`(ssosver & 0xF0) == 0x30`), so a
  V4 file system is skipped.
- **The SCSI code is Mark Harvey's** ("Assembled 29-OCT-1988", and
  `hddvr.c` "was actually written by Mark Harvey; I just modified it a
  lot"), and it drives the card's 5380 differently from the V2.2 ROM:
  initiator ID 7 (it puts `$81` on the bus for target 0; the code computes
  an ID from a variable and then overwrites it), SEL asserted before the
  data bus, and the data phase in DMA mode with `INI` from port `2E`, which
  shows that ports `28`–`3F` give the 5380's DMA data (open item 1). The
  V2.2 ROM uses ID 6, PIO and ports `20`–`27` only.
- **A latent fault:** when a SCSI command fails inside the routine at
  `1A80` (which saves two values and calls the selection at `1E3F`), the
  error path at `1AF6` pops three and returns into empty EPROM, which ends
  in the crash handler at `00E0` with the LED flashing. The emulator hit it
  twice while its 5380 model was wrong. With the model right it still
  happens with no SCSI drive at all: `hddvr`'s probe times out in the
  selection and the card crashes at boot, so the HD build needs a drive on
  the bus.

Two emulator faults came out of this and are fixed: a selection started
only on SEL rising with the data bus already asserted (a target answers the
level), and ports `28`–`3F` were read as registers. Card RAM is now
settable (`--ssdcc-ram 8|32|64`, after the manual's memory map, 64 by
default as on a card with the RAM upgrade); the HD build also runs in 8 KB.

## ZRDOS (CP/M on the card)

Applix sold a CP/M expansion for the card ($150): "a revised ZPAL chip,
called CZPAL, 64k of static RAM (to replace the normal 8 k), and the ZRDOS
and ZCPR3 software, as ported by Conal Walsh", able to read Microbee CP/M
disks (card manual, section 1; Quick Reference Guide, which lists it as a
commercial item). The manual says the latch's MAP bit "is used by the CP/M
convention". CP/M needs RAM from `0000`, so MAP probably maps RAM over the
EPROM; this is an inference, and the CZPAL equations are not in
`docs/programmables`.

The library has three builds, binaries only:

| Disk | Files | Dates |
|---|---|---|
| a052 | `ZRDOS.XREL` (loader), `Z80.SYS` (8,960 bytes), `68K.SYS`, `CONFIG.EXEC`, `ZSTOP.XREL` | 1989 |
| a093 | the same set, plus `68K.XREL`, `con.shell` and `68k.zoo` (an older copy of the same three files) | 1989 to 1995 |
| a108 | the same set, `Z80.SYS` 9,984 bytes | 1990 to 1995 |

sw11 `/zrdos` has Joe Moschini's transfer tools (`atoz`, `ztoa`, `zd`, with
Hi-Tech C source) and `ZRDOS.RAM` (73,728 bytes), a CP/M disk image that
the tools expect on `/rd`.

From the strings: `zrdos.xrel` ("ZRDOS loader program", needs 1616/OS V4)
loads `Z80.SYS` into the card and `68K.SYS` into the 1616, copying
`/RD/68K.XREL`; `68K.SYS` is the 1616 side ("Return to ZRDOS?",
"Returning to 1616/OS..."); `Z80.SYS` is ZRDOS itself ("Copyright (C) 1984,
1985 Dennis L. Wright", "Copyright (c) 1988 Conal Walsh for Applix",
"50944 bytes free", "Insert ZRDOS into drive A"). The disks' start-up
scripts set `option 6` and run `zrdos`; `zstop` disables it.

The emulator runs a052's build on the V2.2 ROM, with sw11's `ZRDOS.RAM` as
drive C: (`docs/howto/zrdos.md`; `tests/run.sh` test 10e). What the code
shows (`Z80.SYS` from offset `80` sits at `C800`; the BIOS is at `DE00`):
- Start-up: the loader writes `Z80.SYS` to `6000` with the ROM's memory
  write command and calls it (command `09`). The stub there sets MAP and
  BANK (`IN A,(08)`, `OR C0h`, `OUT (08),A`) while it runs at `60xx`, takes
  the system from the 68000 into `C800` until SCOMMAND marks the end, and
  jumps to `DE00`. The BIOS writes the CP/M vectors at `0000` and `0005`,
  and `68K.SYS` later jumps through `0001`. So MAP puts RAM at `0000`; the
  emulator gives RAM0 at `0000`–`7FFF` and RAM1 at `8000`–`FFFF` (open
  item 6).
- Handshake: the Z80 sends a byte with `OUT (1C)`, the SDATA latch with A2
  high, which sets the command flag the 68000 reads at `$FFFFCD` (ZCOMMAND).
  `68K.SYS` serves the console and drive C:, the RAM drive in
  `/RD/ZRDOS.RAM` (open item 7). The cold boot asks "Insert ZRDOS into
  drive A and press enter", then reads the command processor from drive C:;
  the warm boot does too ("RAM disk failure - cannot warm boot").
- Floppies: drives A and B are the WD1772's drives 0 and 1, driven by the
  BIOS. It never sets the latch's motor bit (bit 4) and relies on the chip's
  MO output to run the motors (open item 13). It selects a format from the
  drive type at `DE44` (`4F`, 80 cylinders, for both drives) and the sector
  size that Read Address returns. An 80-track drive takes only 512-byte
  sectors: format 4, 2 KB blocks, 256 directory entries, two reserved
  tracks, CP/M track t on cylinder t / 2, side t % 2, sector IDs 1 to 10 on
  both sides with a software skew of 2, 5, 8, 1, 4, 7, 10, 3, 6, 9 (the
  table at `E1D4`). The 40-track formats use IDs 21 to 30 as well. Each DPB
  is preceded by three bytes: the skew table offset, a flags byte (bit 0:
  alternate sides) and the record mask. Between Read Address retries the
  BIOS toggles latch bit 1 (/EJECT in the manual), whose use on a CZPAL
  card is not known.
- Sector transfers: the BIOS reads one byte more than the sector and drops
  the first, and writes one byte from before its buffer first (both builds,
  a052 and a108). With the WD1772's exact count both loops would wait for
  ever, so the card must give one extra transfer ahead of the data; the
  emulator gives a leading byte for `.ds80` images only (open item 15).
- The command processor (ZCPR3) has only `GET`, `GO`, `JUMP`, `NOTE` and
  `REN` built in; `ZRDOS.RAM` holds `MCOPY`, `SSFORMAT`, `DISKCOPY`,
  `FOREIGN`, `SHOW`, `SUB`, `ZXFER` and `COPYALL.SUB`. The ZRDOS system disk
  with the other ZCPR3 utilities is not in the library.

a052 itself does not boot on V4.5a or V4.7x: its 1989 `MRDRIVERS` or
`CONFIG.EXEC` crashes `startup` with an address error, so the HOWTO puts the
ZRDOS files on a disk of their own. ZRDOS was sold, so the images are for
local use only.

## The emulator today

`src/ssdcc.c` implements block read and write, error message, flush, ROM
version (`$22`), step rate, new disk, the reset levels and the interrupt
flag (`$0D` set, `$0E` read). With `--ssdcc-irq LEVEL` (the INT LEVEL
strap), EIRQ1 rises about 4,000 CPU cycles after a block read or write
while the flag is set. It drops when the 68000 reads SCLRINT or when the
CPU acknowledges that level, so it behaves as a pulse. Without the option
the line is not linked, as on a standard machine. At this level, format, Z80
memory access and call, sector access, the SCSI commands and the Z80 serial
port are ignored (logged with `--log-io`). Error codes are the emulator's
own; the texts are the V2.2 ROM's, with the drive number filled in. Disk
changes come through the control socket (`docs/emulator-design.md`,
"SSDCC disk controller").

`--ssdcc-rom FILE` runs the card at the Z80 level instead (`src/ssdcc_z80.c`,
phase 1 below). FILE is a ROM dump (the first 24 KB are used) or an Intel hex
file (a `.hex` name or a first byte `:`; lines that are not records are skipped
with a warning). The Z80 is superzazu/z80 (`vendor/z80`, MIT), counted per
instruction, with one wait state on each opcode fetch from the EPROM (two for a
prefixed instruction) and none on other ROM reads or I/O (open item 11). It is
run up to the 68000's time at every access to the card's registers and once per
CPU slice, so the handshake needs no other timing. `--ssdcc-ram` sets the card's
RAM: 64 KB by default (32 KB 62256s in U1 and U2, at `8000`–`FFFF` while BANK is
low and high), 32 (U1 only) or 8 (the kit's 6264 in U1, repeated over
`8000`–`FFFF`); `6000`–`7FFF` is always RAM0's top 8 KB, as in the manual's
memory map. The 68000's SINTZ sends the Z80 an interrupt (an edge here), and the
Z80's `OUT (10h)` raises or drops EIRQ1, which `--ssdcc-irq` links as at the
command level. The card's NCR5380 is the memory board's chip model
(`src/ncr5380.c`) as a second chip on the same SCSI bus, so the `--scsi` drives
answer it, and the firmware reads the partition table and maps `/h0` and `/h1`
itself; the command level's mapping is not used. Each chip has its own
registers; the selected target, phase and command are the bus's. Neither
initiator arbitrates against the other, which 1616/OS never needs. The card's
chip is at ports `20`–`27` only (open item 1), without DMA. The card's Z8530
is at ports `60`–`63` ("Z8530 on the card" below).
The latch's MAP bit replaces the EPROM with RAM0 at `0000`–`5FFF` (for ZRDOS,
open item 6), and a Z80 write to `1C`–`1F` sets ZCOMMAND, read at `$FFFFCD`.

The WD1772 and two drives (`src/wd1772.c`) serve the `--fd0` and `--fd1`
images, and live floppy changes through the control socket work as at the
command level (a change also sets the drive's /DISK CHANGE until the next
step).
- Geometry: the V2.2 ROM puts block b on cylinder b / 10, side (b % 10) / 5,
  sector (b % 5) + 1 (`0B18`, `0B32`, dividing by 10 at `0B8C`), with 1 KB
  sectors, so an image in block order is in cylinder, side, sector order
  (open item 2). Each track has five sectors in `blockdev`'s order (1, 4,
  2, 5, 3 on side 0; 3, 1, 4, 2, 5 on side 1). A track inside the image is
  always formatted; one past its end has no ID fields.
- ZRDOS disks: an image whose name ends in `.ds80` holds ZRDOS's 80-track
  format instead (see "ZRDOS"): ten 512-byte sectors with IDs 1 to 10 on
  each side, stored in cylinder, side, sector order (819,200 bytes), each
  transfer with one leading byte (open item 15). `tools/cpmdisk.py` makes,
  lists, reads and writes them.
- Drives: the latch's bits 2 and 3 select drive 0 or 1 (bits 0 and 1,
  /INUSE and /EJECT, select no drive), bit 4 or the chip's motor-on output
  runs the motors (open item 13), and bit 5 picks the side. A drive turns at
  300 rpm (200 ms) with a 2 ms index pulse only while a disk is in and the
  motor runs; bytes pass every 32 us. Reading the latch gives /READY (disk
  in and motor on) and /DISK CHANGE.
- Chip: restore, seek, step, step in and step out with the four step rates,
  update and verify (an ID with the track register's number within five
  index pulses); read and write sector with DRQ, lost data and record not
  found; read address (which copies the track into the sector register);
  write track, whose ID and data fields are parsed back into the image's
  blocks; read track (no data); and force interrupt. The motor-on output
  starts with a command, spins up for six index pulses when the spin-up
  bit is clear, and drops nine revolutions after the last command. The
  state is worked out at each register access from the Z80's cycle count.
  Not modelled: multiple-sector commands, CRC errors, sector sizes other
  than 1 KB and the `.ds80` layout's 512 bytes (so MS-DOS disks cannot be
  read), and drives 2 and 3.
- With no disk the chip sees no index pulses, so a read never ends and the
  firmware's own timeout reports it: "Timed out reading - drive is busy"
  from the V2.2 ROM, "Rotational Failure On Unit 0" from Greyham's. The
  command level says "No /RDY signal from /F0" instead.
- `blockdev` formats one cylinder past an 800-block disk (0 to 80); the
  image has no room for it, which `--log-io` notes.

Checked with `tests/run.sh` (test 10) on V4.7x and V4.5a:
- the V2.2 ROM (`rom/ssdcromv.22`): the version `$22`, eight bytes written
  to Z80 RAM with `DCC_WRITEMEM` and read back with `DCC_READMEM`, the
  ROM's "Timed out reading" for `/f0` with no disk, and with floppies:
  booting A01 from `/f0`, copying a file on it, and formatting a blank
  `/f1` with `blockdev` (four tracks), with both disks checked on the host.
  V4.7x prints "V2.2 disk controller" at boot. With SCSI: an SSDCC-only
  machine (`--ram-exp 0 --no-memory-board`) with a two-partition drive made
  by `mkscsi` boots and copies a file from `/h1` to `/h0`, checked on the
  host. By hand: a `mksysdisk.sh` drive boots from `/h0` with and without
  the memory board (with it, the disk's `assign /h0 /s0` takes over), and
  `hdconfig` (a077, June 1990) gets the drive's capacity through the card
  and reads the table: `/h0` and `/h1` with their sizes, from a `mkscsi`
  drive and from a `parts:` drive.
- Greyham's HD A.4e (b144): the version `$A4`, "Rotational Failure On Unit 0"
  with no disk, and the same boot, copy and format. Its drive speed test passes
  ("Unit 0 Too Fast" until the wait states were changed, open item 11). It does
  not answer `DCC_READMEM` or `DCC_WRITEMEM` typed from the monitor, but does
  when his `zmwb` and `zmdb` send them (open item 9). The DC A.4e build (sw07)
  also boots A01 and copies. At start-up it looks for drives on /INUSE and
  /EJECT (its units 2 and 3, used for `/h0` and `/h1`), finds none, and says
  "Seek Failure On Unit 3" after the long pause `dc.doc` describes. With his
  `hddvr.mrd` (b144's own `mrdrivers`) and a two-partition drive, it boots b144
  from `/f0` and lists `/H0` through his `1B` interface; `/h1`, a V4.5 file
  system, is not installed, as his driver intends.

- ZRDOS (a052's loader, sw11's `ZRDOS.RAM`) on the V2.2 ROM with a
  `.ds80` drive A: it boots to the ZCPR3 prompt, `REN` renames a file put
  there by `cpmdisk.py`, and `MCOPY` copies `FOREIGN.COM` from C: to A: and
  verifies it; both files are checked on the host. By hand: `SSFORMAT`
  formats all 160 tracks of drive A.

The test drives the card from the 1616/OS monitor: `mwb ffffd1 NN` sends a
command byte, `mwb ffffc1 NN` an argument, and `mdb ffffc1 ffffc1` reads a
reply byte. `mdb` reads its address twice per line (hex and text), so each
line shows every other byte. `mrdb` reads in a loop until a key is pressed.

## Proposed: Z80 level

Phases, each testable on its own:

1. **Z80 and card glue (built; see "The emulator today").** A vendored Z80 core
   (permissive licence, cycle counted), EPROM, RAM0 and RAM1 with BANK, the
   latch, input port and the two handshake latches with the command flag, run in
   step with the 68000 (8 MHz Z80 against the 68000's 7.5 or 15 MHz). Test:
   Greyham's DC firmware or the V2.2 ROM answers `0A` with its version and
   `07`/`08` round-trip Z80 memory. A `--ssdcc-rom FILE` option selects the
   firmware; without it the command level stays.
2. **WD1772 at sector level (built; see "The emulator today").** Type I
   (restore, seek, step), type II (read and write sector, with DRQ polling, lost
   data and record not found), type III read address; write track for
   formatting, parsing the track bytes into sector IDs. Disks stay flat block
   images; the drive model maps track, side and sector to a block (open item 2).
   Index pulses and rotation timed in Z80 cycles, so the firmware's speed tests
   and timeouts see a 300 RPM drive. /READY, /DISK CHANGE and write protect come
   from the drive model and the control socket. Test: the V2.2 ROM and Greyham's
   DC boot A01 from `/f0`; `blockdev` formats a blank image.
3. **NCR5380 on the card and SCSI disks (built; see "The emulator today").**
   The same chip model as the memory
   board's (phase 3 of `docs/emulator-design.md`), with whole-drive images
   (`--scsi ID=FILE`, `docs/ssdcc-hard-disk.md`). Test: `hdconfig` reads
   capacity and writes the table; `/h0` boots with the V2.2 ROM.
4. **Z8530 on the card** (built): the existing SCC model as a second instance,
   with its channels on host ports ("Z8530 on the card" below).

Rough size: 40 to 70 credits for phases 1 to 3, most of it in the WD1772
(timing and the format path) and in finding why firmware stalls without a
disassembly. Phase 1 alone is about 8 to 12.

## Disassembling the V2.2 ROM

A targeted disassembly, not a full one, is worth doing when either
the whole-drive SCSI mapping needs confirming (`docs/ssdcc-hard-disk.md`,
"The emulator today") or the Z80 level is started.

What it would settle: the partition table's place on the drive, unit 16's
block number and the table format (hard disk open items 1 to 3); the block
to track, side and sector mapping (item 2 below); the NCR5380 register
mapping from the ROM's port accesses (item 1); the ROM's real error codes;
and whether the three V2.2 dumps are different builds (item 3).

Approach and size:

- Targeted, about 6 to 12 credits: start at the command dispatch (easy to
  find from the protocol and the strings) and follow block read and write,
  unit 16, the error message table, and the 5380 and WD1772 routines. The
  findings go into the specs, not a full listing.
- A full annotated disassembly of the 24 KB would be about 30 to 60
  credits, mostly on code the emulator would never need (formatting, raw
  sector access, the SCSI command pass-through).
- Done for units, the partition table, the error messages and the port
  map, with `tools/z80list.py` (the `z80dis` package through `uv`, nothing
  installed); the findings are in `docs/ssdcc-hard-disk.md`. Not yet
  followed: the floppy block mapping (from `$0B18`, item 2) and the 5380
  and WD1772 routines in detail.

Alternative: phase 1 of the Z80 level (about 8 to 12 credits) can run the
real ROM with port and memory tracing, which answers unit 16 and the block
mapping by observation. The 5380 register layout and the WD1772's
expectations are still needed before phases 2 and 3, so a short look at
those routines would come first.

Order: if whole-drive images come next, disassemble first; if the Z80
level comes next, build phase 1 and disassemble only where the ROM stalls.

## Z8530 on the card

With `--ssdcc-rom` the card has a Z8530 at Z80 ports `60`–`63`: `60` channel B
control, `61` B data, `62` A control, `63` A data (A0 selects data or control,
A1 the channel, as wired on the card). It is the same model as the 1616's own
SCC (`src/scc8530.c`, a second instance), so the register set, the Rx FIFO,
the transmit timing and the host devices behave the same: `--ssdcc-serial-a`
and `--ssdcc-serial-b` take the specs of `--serial-a`. The baud rate clock is
3.75 MHz, the card's PCLK.

Not modelled: the interrupt. The card's /SCCIRQ goes to a pin of the
interrupt link block that is open by default, so the Z8530 is polled here and
never raises the Z80's /INT. No firmware we have is known to use the
ports. A byte scan of the V2.2 ROM finds the diagnostic loop that writes a
counter to them (at `0260`), and other matches that are probably data (not
disassembled). Only a test program (`tests/card_scc.py`, test 13) exercises
the registers.

## Open items

1. Resolved: ports `20`–`27` are the 5380's registers 0 to 7 and `28`–`3F`
   its DMA data (DACK). The V2.2 ROM uses only the registers; Greyham's HD
   firmware reads its data phases in DMA mode from port `2E` ("Why a
   separate hard disk interface"). Which address lines the card decodes
   inside `28`–`3F` needs the schematic; the emulator treats them all
   alike.
2. Resolved for the V2.2 ROM: block b is cylinder b / 10, side (b % 10) /
   5, sector (b % 5) + 1 ("The emulator today"). Greyham's firmware reads
   the same images correctly, so it uses the same order for the 1616/OS
   units.
3. Resolved: the three V2.2 dumps are one build (`docs/ssdcc-hard-disk.md`,
   "Z80 ROM V2.2: what the code does"). Previously: they differ
   (`rom/ssdcromv.22` and the
   `docs/programmables` copy in 5,231 bytes) although all carry the same
   assembly date. One may be V2.3 (the NMI build) or a bad read. Running
   each at the Z80 level, or comparing them by disassembly, would tell.
   Greyham's images are free to copy; the Applix ROMs' terms are unknown.
4. Resolved for phase 4 (SCC wiring, from the schematic and the card manual,
   appendices B and C): PCLK is the 7.5 MHz system clock divided by two
   (a flip-flop with /Q back to D), so 3.75 MHz. The channel select (A/B) is
   wired to Z80 A1 and data/control (D/C) to A0, which gives the register map
   in the port table. The SCC's /SCCIRQ reaches pin 6 of the interrupt link
   block, which is not strapped by default (pin 1 is Z80 /INT, pin 3 is /NMI,
   pin 5 is SCSIIRQ, pin 4 is the WD1772's DRQ). The manual asks for pins 3
   and 5 to be linked only for odd-numbered SCSI firmware (V2.1, V2.3).
   Still open: what the SCC's serial lines reach on the connectors beyond
   the default pinouts in the manual.
5. How the card's diagnostic mode (input port bit 3) is entered, and whether
   any test needs it.
6. Resolved by ZRDOS's code ("ZRDOS"): MAP (latch bit 7) puts RAM at
   `0000`–`5FFF` in place of the EPROM. Which RAM, and what MAP does with
   BANK low, needs the CZPAL equations; the emulator maps RAM0 at its own
   address.
7. Partly resolved: ZRDOS uses the card's floppies as A and B and the 1616's
   `/RD/ZRDOS.RAM` through `68K.SYS` as C:, and sends with `OUT (1C)`
   (ZCOMMAND). The commands `68K.SYS` answers have not been listed.
8. How EIRQ1 drops on a real card when the 68000 does not read SCLRINT, as
   with Minix: whether the V2.0 ROM pulses port `10`, or the main board
   clears the request on acknowledge. The emulator clears it on acknowledge.
   Needs the V2.0 ROM or the card schematic.
9. Resolved: Greyham's firmware gives up between argument bytes that come
   too slowly. Typed from the monitor, about half a second apart,
   `DCC_READMEM` and `DCC_WRITEMEM` get no answer; sent at full speed by his
   own `zmwb` and `zmdb` (b144 `/BIN`), both his DC and HD builds write and
   read Z80 memory, as the V2.2 ROM does with either. His `changes.doc`
   (A.2d) describes the Z80's timeout on the 68000, first about 1 ms, then
   "heaps longer".
10. What reading the latch (`08`) gives in bits 7 to 2. The manual names only
   /DISK CHANGE and /READY; the V2.2 ROM's read-modify-write needs the latch
   bits back. Needs the schematic.
11. Wait states. The manual says all I/O transactions and ROM reads get
   one. Greyham's `UTILITYS.DOC` says his drive timing count is "about
   27775" at 300 rpm, 57.6 T-states for a loop of 51 T-states without
   waits. A wait on every ROM read and I/O access gives 63 (25,397 counts,
   which his firmware rejects as "Too Fast"), opcode fetches and I/O 59
   (27,119, also rejected), opcode fetches only 58 (27,586), which the
   emulator uses. The schematic (the U6 flip-flop and the ZPAL's pin 13)
   would settle it.
12. A disk image cannot hold an unformatted track: every track inside the
   image reads as formatted (a blank image gives "Invalid block", not a
   drive error), and the sector order is fixed rather than taken from the
   last format.
13. What runs the drive motors: the manual says latch bit 4 ("motor on and
   the card's LED"), but ZRDOS never sets it and needs the WD1772's MO
   output. The emulator runs them on either. Needs the schematic, or the
   CZPAL, which may route MO.
14. Whether Microbee DS80 disks number side 1 as ZRDOS's format 4 does (IDs 1
   to 10, the BIOS's evidence), and so whether Microbee images work as
   `.ds80` images. Needs a real Microbee disk image.
15. Where ZRDOS's extra byte per sector transfer comes from ("ZRDOS"). The
   WD1772 gives exactly 128 << n bytes, which the V2.2 ROM relies on for
   1 KB sectors. The emulator gives a leading byte for `.ds80` images only,
   so images hold sectors unshifted; if the real card shifts the data, real
   disks would differ by one byte. Needs the schematic or a real disk.
