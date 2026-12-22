# HOWTO: Minix

Applix Minix (Tangled Web Software, 1988 and 1989) is on library disks b066
(documentation), b067 (boot disk and source), b068 (more source) and b069
(executables). With the steps below it boots to a login prompt, and root gets
a shell in which `ls`, `cat` and `df` work. Background and findings are in
`docs/software-notes.md`, "Minix".

## What Minix needs

- **No MMU.** Minix runs on the plain 68000. It is started from 1616/OS and
  returns to it through system call 101. The b066 notes say the memory
  manager copies a child's data, BSS and stack segments on every fork
  "because of the absence of a memory management unit on the Applix 1616",
  and none of the 298 source files on b067 and b068 touches the memory
  board's MMU at `$F00000`. A later Minix that used the MMU may have
  existed; it is not on these disks.
- **The SSDCC interrupt.** Minix's disk task sends block commands to the
  SSDCC and waits for the card's EIRQ1 interrupt. The install notes wire it
  to level 1 (INT LEVEL pins 5 and 14). In the emulator this is
  `--ssdcc-irq 1`. Without it Minix does one read and then waits forever.
- **An unexpanded 1616 (`--ram-exp 0`).** The console draws at `$78000`, a
  fixed address. That is the screen only when no memory board is fitted:
  with expansion RAM the on-board RAM, and with it the screen, moves above
  the expansion RAM (`$478000` with 4 MB; hardware manual section 4, "RAMs
  Decoding": the 'mem' strap moves it, and 1616/OS finds it at boot in
  `as.as`). With a memory board Minix runs,
  but its output goes to expansion RAM and the screen keeps the 1616/OS text.
- **A Minix root file system.** The library has no Minix root disk, so one
  is built with Minix's `mkfs1616` under 1616/OS. That follows the hard disk
  route in b066 `minix.install`: the Minix tree goes on `/h0`, a 1616/OS file
  system, and the Minix root goes on `/h1`.

## Steps

Run from the repository root, with the emulator built (`make`) and the disk
library in `../software/disks` (`docs/howto/disk-library.md`). The scratch
directory is `$M`.

1. Unpack the boot disk and the executables. The executables, and the help
   file that `PROTO.FULL` installs as `/usr/lib/help`, are `compress` files,
   which `gzip` reads:

```sh
export APPLIX_DISKS=../software/disks
M=/tmp/minix
mkdir -p $M/tree/commands
python3 tools/disklib.py get b067 / $M/tree/minix
python3 tools/disklib.py get b069 / $M/b069
for f in $M/b069/*.XREL.Z; do
    b=$(basename "$f" .Z | tr A-Z a-z)
    gzip -dc "$f" > "$M/tree/commands/$b"
done
gzip -dc $M/tree/minix/MUSTER/HELPFILE.Z > $M/tree/minix/MUSTER/helpfile
```

2. `MINIX.CONFIG` boots from `/f0`; change it so the root is unit 3, `/h1`.
   The file has CRLF line ends, and the edit keeps them:

```sh
sed -i 's/^floppy -u041\r$/floppy -u3\r/' $M/tree/minix/BOOT/MINIX.CONFIG
```

3. Build `/h0`, a 1616/OS file system holding `/minix` and `/commands`
   (about 1.9 MB, too large for a floppy). The 1616/OS side of Minix (the
   `minix` loader and the boot files) is read from here:

```sh
python3 tools/disklib.py mkfs $M/h0.img $M/tree --blocks 8192 \
    --name minixhd
```

4. Build the Minix root for `/h1` from `PROTO.FULL`. `disklib.py mkminix`
   does what Minix's `mkfs1616` does, block for block, in well under a
   second. The prototype's sources under `/minix` and `/commands` come from
   the tree; the others (`rc`, `ttys` and so on) from beside the prototype.
   It warns about the five sources not on the disks (`ar`, `make`, `true`,
   the profiler and `stevie`) and enters them as empty files, as `mkfs1616`
   does. Keep a copy, because booting Minix writes to the root:

```sh
python3 tools/disklib.py mkminix $M/h1.img \
    $M/tree/minix/MUSTER/PROTO.FULL \
    --map /minix=$M/tree/minix --map /commands=$M/tree/commands
cp $M/h1.img $M/h1-fresh.img
python3 tools/disklib.py ls $M/h1.img /etc      # rc, ttys, passwd, ...
```

   The same root can be built under 1616/OS, as the install notes describe:
   on a blank 4 MB `/h1` (`truncate -s 4M`), after the two `assign` commands
   below, `cd /minix/muster` and `/minix/applix/mkfs1616 -f3 proto.full`.
   It prints nothing and needs about 150 emulated seconds (5,100 block reads
   and 6,100 writes); a run cut short leaves a root without `/etc`, and Minix
   then hangs in `init` ("Init can't open /etc/ttys"). Its image differs
   from `mkminix`'s only in garbage bytes: the super block after the magic
   and the end of the last block, which it never clears.

5. Start Minix in a window, and type the commands below at the 1616/OS
   prompt. After about 10 seconds the Minix banner and `login:` appear; log
   in as `root`, which has no password:

```sh
./build/emu1616 --ram-exp 0 --no-memory-board --scsi 0=parts:$M/h0.img,$M/h1.img \
    --ssdcc-irq 1
```

```
assign /minix /h0/minix
assign /commands /h0/commands
cd /minix/boot
minix
```

   A headless check: the screen dump at 40 s shows the banner and `login:`.

```sh
A='assign /minix /h0/minix\nassign /commands /h0/commands\n'
./build/emu1616 --headless --ram-exp 0 --no-memory-board \
    --scsi 0=parts:$M/h0.img,$M/h1.img \
    --ssdcc-irq 1 --seconds 40 --keys-at 8 \
    --keys "${A}cd /minix/boot\nminix\n" --dump-fb $M/login.ppm
```

## What works

Checked as root: `ls -l /`, `cat /etc/message` and `df`. `df` reports
"/etc/mtab: No such file or directory" and prints only its heading, because
nothing has written `/etc/mtab`. `/etc/rc` starts `/etc/update`, which syncs
the disk every 30 seconds. Other commands, mounting `/h0` and leaving Minix
have not been tried.

The headless runs use the default speed, faster than real time. For typing
through the control socket (`tools/emu1616ctl type`) add `--realtime`, so
that the waits between commands match the emulated time.

## Reading the source

The kernel, file system, memory manager, tty and the Applix tools are in ARC
archives on b067 (`KERNEL/KERNEL.ARC`, `FS/FS.ARC` and others) and b068. They
were made by a 68000 port of ARC with 2 pad bytes in each header.
`tools/arc1616.py` converts them to standard ARC, which `nomarch` (Debian and
Ubuntu package `nomarch`) unpacks:

```sh
python3 tools/disklib.py get b067 /KERNEL/KERNEL.ARC $M/kernel.arc
python3 tools/arc1616.py $M/kernel.arc $M/kernel-std.arc
mkdir $M/kernel && (cd $M/kernel && nomarch $M/kernel-std.arc)
```

The files worth reading first are `ssdd.c` and `floppy.c` (the disk task),
`mpx68.as` (vectors and interrupt entry) in the kernel archive, and
`screen.c` (the console) in `KERNEL/TTY/TTY.ARC`.

The `.XREL` files carry symbol tables: after the 28-byte header and the text
and data come 14-byte entries, an 8-byte name, a 2-byte type (`$A2` text,
`$A1` and `$A4` data and BSS) and a 4-byte offset from the start of the text.
With `--dump-ram FILE` and `--break ADDR` they locate Minix's processes and
functions in memory.

## Open items

- Running with a memory board would need the console's `vidram` pointer
  moved to where the on-board RAM appears (`$78000` plus the expansion
  size). It is initialised data in `TTY.XREL`, so a one-word patch might do;
  whether the rest of Minix copes with more than 512 KB is unknown (the
  memory driver sets its limit to `$80000`).
- The install notes ask for the V2.0 SSDCC ROM, and how its EIRQ1 drops is
  not known (`docs/ssdcc-emulation.md`, open item 8).
- The floppy route in `minix.install` needs a Minix root floppy, which is not
  in the library. `PROTO.FLOPPY` could build one on a blank 800-block `/f0`
  image in the same way.
- Only checked on V4.7x so far, after the fixes above. The earlier, failed
  runs behaved the same on V4.5a.
