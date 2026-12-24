# HOWTO: a hard disk system

This builds a 40 MB SCSI drive that boots 1616/OS from its own hard disk, with
the memory board's SCSI driver loaded and a `/bin` of disk, file and Unix-style
utilities, two editors (`vi` and `dde`), archivers and file transfer programs.
`/sys` holds the drivers, the boot program, a build script for `mrdrivers` and
a readme, and `/doc` the programs' manuals. Everything comes from the disk
library. The user's own hard disk was the starting point; this collection
adds the newest build of each program, the newer SCSI driver, GNU diff and
the archivers.

`tools/mksysdisk.sh` builds it on the host in about two seconds. It was
checked on V4.7x and V4.5a.

## Steps

Run from the repository root, with the emulator built (`make`) and the disk
library in `../software/disks` (or `$APPLIX_DISKS`; see
`docs/howto/disk-library.md`).

```sh
tools/mksysdisk.sh /tmp/sys
./build/emu1616 --scsi 0=/tmp/sys/drive.img
```

The boot screen shows "Loading /h0/mrdrivers", "SCSI disk code installed"
and "Booting from /h0". Then `autoexec` runs, prints "Utilities in /h0/bin,
documents in /h0/doc, drivers in /h0/sys", and the prompt is `/s0>`.

`drive.img` is a whole SCSI drive with two partitions: partition 0 is the
system (20 MB), partition 1 an empty file system called `work` (20 MB). The
same partitions are `/h0` and `/h1` through the disk controller card (the
SSDCC) and `/s0` and `/s1` through the memory board, as on a machine with
both cards on one SCSI cable (`docs/emulator-design.md`, "Memory board
SCSI"). `OUTDIR/tree` is the host tree the system partition was built from.
To look at the drive on the host, use `drive.img@0` or `drive.img@1`:

```sh
python3 tools/disklib.py ls /tmp/sys/drive.img@0 /sys
```

## How it is built

1. The script copies the programs, drivers and manuals out of the library
   disks below into a host tree, with names in lower case. 1616/OS ignores
   case in file names, and `disklib.py mkfs` refuses two names that differ
   only in case, so this also merges copies of the same program from
   different disks.
2. `disklib.py mkfs --boot` makes the system partition, with a001's
   `/SYS/BOOTV3` in the boot block. The OS boots only from a disk whose root
   block names a boot block (`docs/ssdcc-hard-disk.md`). `BOOTV3` sets the
   floppy step rates and, at a level 0 reset, does `cd` to the boot disk and
   runs `autoexec`. `mkfs --load` records the load address of each `.exec`
   file (`$4000` for all of these): a `.exec` file is loaded at the address
   in its directory entry, which `disklib.py get` does not keep, and
   without it the OS says "Cannot allocate memory for /s0/bin/vi.exec".
3. `mrdrivers` is made by the real `buildmrd`. The script builds the
   partition once with an `autoexec` that only runs `/h0/sys/makemrd`, boots
   it in one headless run, and copies the new `/mrdrivers` back into the
   tree.
4. It builds the partition again with the final `autoexec.shell`:

```
xpath /h0/bin
if test +isdir /s0/bin then assign /h0 /s0
echo "Utilities in /h0/bin, documents in /h0/doc, drivers in /h0/sys"
```

   `assign /h0 /s0` sends everything through the memory board's driver, so
   the partition is not written through both `/h0` and `/s0`, which
   `scsi.doc` says corrupts it. The `if` makes it conditional (see
   "Scripts"): on a machine without the memory board (`--ram-exp 0
   --no-memory-board`) the driver loads but finds no board, `/s0` is "Bad
   block device", and the assign would take `/h0` down with it.
5. `disklib.py mkscsi` puts the system and work partitions on one drive.

## What is on it

### /bin

| From | Programs |
|---|---|
| a001 (user disk, V4.2) | the standard 1616/OS tools: `blockdev`, `buildmrd`, `chdev`, `chmem`, `chmod`, `chown`, `diskcopy`, `edit`, `fileclean`, `fscheck`, `fscopy`, `genreloc`, `mrdstat`, `ps2`, `rawcopy`, `renlower`, `setenv`, `ssasm`, `sstools` (a file manager; `tools` starts it), `swget`, `swset`, `test`, `umask`, `vcon`, `vconp`, `whois` and others |
| a077 (hard disk support) | `hdconfig` (partitions), `format`, `findbad`, `hdbackup`, `hdrestore`, `undelete`, `rawread`, `rawwrite`, `capacity`, `inquiry`, `sense`, the Adaptec, Xebec and OMTI controller set-up programs, and the other SCSI commands |
| a083 (utilities 1) | Unix-style tools: `grep`, `more`, `head`, `tail`, `wc`, `cmp`, `comm`, `uniq`, `tee`, `split`, `strings`, `sum`, `cal`, `dd`, `pr`, `roff`, `ar`, `find`, `addcr`, `rmcr`, `df` (a hex dump, not disk free space) and others |
| sw31 | GNU `diff`, which replaces a083's 1988 `diff` |
| sw09 | `vi` (STEVIE 3.26) and `ctags` |
| b077 (DrDoc 1.3) | `dde`, the DrDoc editor, and `wprint`, its print formatter |
| sw24 (Andrew Morton's tools) | `du`, `diskstat`, `install`, `mkcd`, `rvuc`, `xreltoexec`, `ledit` (a line editor for terminals) |
| a095 | `zoo`, `rz` and `sz` (zmodem), `xmodem` |
| sw23, sw20 | `lhx` (LHarc extract), `unzip` |
| a094 | `cs`, Cscript (the library calls it Super Script), Andrew Morton's C-like script interpreter |

Where a program is on more than one disk, the newest build is kept:
`blockdev`, `hdbackup`, `hdrestore`, `rawread`, `rawwrite` and `undelete`
from a077, `fscopy` and `mrdstat` from a001, `find` from a083, and `zoo` from
a095, and `cs` from a094 (March 1991; a074 has an April 1990 build, b076
and b186 February 1990).

Left out on purpose:
- a083's `sort.exec` fails on V4.7x and V4.5a with "getfmem: address 0x75EE
  not 32 byte multiple", and no other 1616/OS `sort` is in the library.
- sw20's `wh` (whereis) compares names with a lower-case `.xrel` added, so
  it finds nothing on a disk with upper-case names.
- sw20's `ls` needs `linkmrd` loaded and otherwise crashes, by its own
  documentation.
- `assign.mrd` and `tdos.mrd` are for 1616/OS V3. V4 has `assign` built
  in.

### /sys

| File | What it is |
|---|---|
| `readme` | what is here, and the `/h0` and `/s0` rule |
| `makemrd.shell` | builds `/h0/mrdrivers`; run `/h0/sys/makemrd`, then cold start (`syscall .101`) |
| `bootv3`, `bootv3.s` | the boot program, as in the boot block, and its source |
| `scsi/` | the memory board SCSI driver from b006 (September 1990): `scsidvr.mrd` (ID 0, `/s0` to `/s3`), `xscsidvr.mrd` (ID 1, `/x0` to `/x3`), `scsiutil`, the C sources, `scsi.doc` and the `sdriver` wait state readme |
| `sseg.mrd` | SSEG 2.7 (`docs/howto/sseg.md`); add it to `makemrd.shell` to load it |
| `*.mrd`, `*.s`, `pipe.c` | the user disk's other drivers and their sources: beep, crtc, pipe, tdos, assign, and `ibmfont.s` |

`makemrd.shell` runs:

```
/h0/bin/buildmrd -r96 -s100 -v64 -l40 -o/h0/mrdrivers /h0/sys/scsi/scsidvr.mrd
```

That gives a 96 KB RAM disk, a 100 KB system stack, 64 KB of video RAM (for
MGR and SSEG's EGA modes) and 40 command lines for recall. `-l` is in the
usage message of a001's `buildmrd`; the OS default is 40 (`bshledit.c`).

The SCSI driver is b006's, as on the user's disk. a086's older driver
(June 1990) stopped the boot with a "Line 1111" exception in `<startup>`
with this `mrdrivers`, so `autoexec` never ran.

### /doc

`utilities.doc` (a083's guide to its tools), `grep.doc`, `sstools.doc`,
`diskstat.doc`, `tools.doc` (sw24), `ledit.doc`, `gnudiff.doc`, `cs.doc`
(the Cscript V1.1 manual, from a074), and
directories `vi` (`stevie.doc`, `ctags.doc`), `dde` (`drdoc.doc`,
`overview.doc`, `wprint.doc` and the printer code files in `codes`), `hd`
(the hard disk release notes and `scsi.doc`), `comms` (`zmodem.doc`,
`xmodem.doc`) and `archive` (zoo, lhx and unzip).

## Scripts

The 1616/OS shell runs `.shell` files line by line, with no tests or loops.
Andrew Morton wrote two answers, both in `/h0/bin`:

- `if` and `test` (a001; the sources are in the V4.7 tree,
  `ssrom/tools/if.c` and `test.c`). `if COMMAND then COMMAND [else
  COMMAND]` runs the `then` command when the first exits non-zero, and `if`
  can be nested. `test +MODE ARGS` exits 1 when the condition holds and
  `-MODE` the opposite; the modes are `isthere FILE`, `isdir FILE`, `isolder
  F1 F2`, `islarger F1 F2`, `hasextent FILE EXT` and `error COMMAND`. For
  example `if test -isthere /h1/work then mkdir /h1/work`.
- `cs`, Cscript, "a simple stopgap substitute for the lack of looping,
  tests, etc in 1616/OS .SHELL files" that, in its manual's words, "went
  quite beserk". It interprets a language close to C: `cs FILE [ARGS]` runs
  a script (the manual suggests `.x` files), `cs` alone reads one from the
  keyboard until Ctrl+D, and `cs -i` lists the built-in functions.
  `/h0/doc/cs.doc` is the manual, for V1.1; the a094 build reports version
  1.3, and what changed since V1.1 is not documented in the library.

## Checked

On V4.7x, booted from `drive.img` as above:
- `diskstat /s0 /s1`, `du /h0/doc`, `wc`, `grep`, `head -3`, `cal 1 1990`,
  `mrdstat`, `dir /s1`.
- `copy` to `/s1`, then `diff` of the copy.
- `zoo a` and `zoo l` on `/s1`.
- `vi` on a new file: insert, `:wq`, then `type` shows the text.
- `dde` on a file, and `hdconfig` to its menu.

On V4.5a: the same boot, and `diskstat /s1`.

On both: `cs -i` prints its banner and function list, and `dir /h0` shows
the system partition through `/s0` with the memory board and through the
SSDCC with `--ram-exp 0 --no-memory-board`. A Cscript program has not been
run from a file yet.

## Changing it

The program list is in `tools/mksysdisk.sh`. Add a line there and build
again, or copy files in from a floppy on the running system. To change the
drivers, edit `/h0/sys/makemrd.shell`, run it, and cold start. Partition
sizes are `SYS_BLOCKS` and `WORK_BLOCKS` at the top of the script; the SSDCC
takes at most 65,535 blocks per partition.

Booting from a floppy instead (with `--fd0`), `/h0` still works through the
SSDCC, but `/s0` is missing until the floppy's own `mrdrivers` loads the
SCSI driver.

## Open items

- `option 7` (the default stack for `.exec` files, which the user's disk
  sets to `$10000`) is left at the OS default; `vi` runs without it. Larger
  files in `vi` may need it.
- The clock: `autoexec` does not run `swget`. The built-in V4.7x reads the
  SmartWatch (fitted by default) at every reset, so it is not needed.
- Programs only started, not worked through: `sstools`, `ledit`, `wprint`,
  `rz`, `sz`, `xmodem`, `lhx`, `unzip` and most of the a077 SCSI commands.
- There is no 1616/OS `sort`. Minix's (b069) is a Minix binary.
- `hdconfig` and `scsiutil` keep their partition tables differently
  (`docs/ssdcc-hard-disk.md`); `drive.img`'s table is `mkscsi`'s, read by
  both the SSDCC emulation and `scsidvr.mrd`. Changing it from inside the
  1616 has not been tried.
