# Software errata

Faults found in the software on the library disks and in firmware images,
so they are not investigated again. Each entry gives the symptom, the
cause, what to do instead, and where the detail is. Faults in 1616/OS
itself are in `os-defects.md`; faults in the emulator are fixed, not listed.

Check here first when a program from a disk misbehaves. Add an entry once a
fault is shown to be in the disk's software and not in the emulator or the
ROM.

## Sign-on and boot disks

- **a001's sign-on program (`signonold`)** has its video page hard-coded at
  `$178000` (`pagef` in `signonold.s` on the disk), which is right only with
  1 MB of expansion RAM. With any other amount it writes into RAM it does
  not own: with 4 MB the console is garbled, and depending on where the
  system's allocations land it overwrites a process table entry. Then the
  program's exit, at the first key, prints "freemem: address 0x0 not in
  arena" and "freemem(0x0)[0x0] returns 0xFFFFFFEC" twice and the machine
  hangs at the APPLIX logo. Whether it hits depends on the memory layout
  (the size of a driver's bitmap buffer changed it), so it can appear after
  an unrelated ROM or driver change. Run a001 with `--ram-exp 1`
  (`tests/run.sh` tests 4 and 11; `emulator-design.md`, "SSDCC disk
  controller").
- **a052 (ZRDOS boot disk)** does not boot on V4.5a or V4.7x: its 1989
  `MRDRIVERS` or `CONFIG.EXEC` crashes `startup` with an address error. Put
  its ZRDOS files on a disk of their own (`howto/zrdos.md`).
- **A bootable floppy takes the boot.** With a boot disk in `/f0`, the
  machine boots from it and runs its `mrdrivers`, not the hard disk's, so an
  MRD expected from the hard disk (for example `scsidvr.mrd`, which adds
  `/s0`) is not loaded. Not a fault, but it made a set of test runs invalid
  once.

## Programs

- **`find.xrel` from Utilities Disk 1** crashes on `find . hitech` from the
  root of a hard disk. The fault is in how that binary was built: a083's
  `/SOURCE/SSTOOLS/FIND.C`, its source, built with Hi-Tech C or with gcc
  (`../gcc1616`), works on the same disk (`howto/hitech-c.md`,
  `software-notes.md`).
- **a083's `sort.exec`** fails on V4.7x and V4.5a with "getfmem: address
  0x75EE not 32 byte multiple". No other 1616/OS `sort` is in the library
  (`howto/system-disk.md`).
- **sw20's `wh` (whereis)** adds a lower-case `.xrel` to the name it looks
  for, so it finds nothing on a disk with upper-case names.
- **sw20's `ls`** needs `linkmrd` loaded and otherwise crashes, as its own
  documentation says.
- **`assign.mrd` and `tdos.mrd`** are for 1616/OS V3; V4 has `assign` built
  in.
- **`mkfs1616` (Applix Minix)** prints nothing for about 150 emulated
  seconds. Cut short, it leaves a root without `/etc`, and Minix then hangs
  in `init` ("Init can't open /etc/ttys") on a console that cannot show it.
  It also leaves garbage bytes after the super block's magic and at the end
  of the last block (`howto/minix.md`).
- **`fscheck` V1.3a** (a001, a083 and b003 `/bin`) reads only a file's
  first block map block. For a file over 512 KB it reads past its 512-entry
  buffer and offers to remove blocks or directories that are fine ("Directory
  / uses blocks 514 to 33686531: remove this directory?"); answering yes, or
  `-y`, destroys data. Its full check also takes over an hour on a 40 MB
  partition. **V1.4** (a055 `/FSUTILS/FSCHECK.C`, CPW) checks large files, but
  gives an empty file no block map block, so it reports that block as in no
  file and `-y` frees it. Use V1.5a, which is in the starter disk's `/bin`
  (source and details in the disk repository's `src/fscheck`).
- **MacPic (MacPaint viewer)**: the 1988 V2.x `MACPIC.EXEC` (b019, b161,
  b190) and V4.1 (sw19 `/newmacpic`) draw at a fixed address (`$78000`,
  `$10000`), so with a memory board the screen stays black; run them with
  `--ram-exp 0`. V4.3 (b041 `/andrewm/macpic43`) tests the RAM disk size
  (`rdsize`) where it means `vramspace`, so it uses video pages 14 and 15
  without owning page 14 and writes over the 32 KB below the screen; its
  assembler routines also leave registers damaged. It shows pictures in
  the emulator anyway. Use V4.4, in the starter disk's `/bin` (source and
  details in the disk repository's `src/macpic`).

## Drivers

- **`scsidvr.mrd`** (memory board SCSI, all versions seen): with no drive
  on the bus, its first partition table read waits out six full timeouts,
  about 7 s at 7.5 MHz, on every boot. Its transfer routine also
  increments and decrements the long word at address 0 on every transfer,
  because the pointer to the process lock is never set; the net change is
  zero. V4.7x's built-in copy avoids both (`../os47` README, V4.7x).
- **An older `scsidvr.mrd` replaces V4.7x's built-in driver.** The a075 and
  a086 builds are older than the built-in V1.2, and an MRD in `mrdrivers`
  takes over `/s0` to `/s3`. Take it out of `mrdrivers` on V4.7x.
- **Writing one partition through both `/h0` and `/s0`** corrupts it, as
  `scsi.doc` (section 1.4) warns: the two drivers keep separate bitmaps. The
  disk's advice is `assign /h0 /s0` in `autoexec.shell`
  (`howto/system-disk.md`, `emulator-design.md`, "Memory board SCSI").

## Firmware

- **Greyham's HD build of the SSDCC firmware** crashes at boot when no SCSI
  drive answers: `hddvr`'s probe times out in the selection, and the error
  path at `1AF6` pops three values where two were pushed and returns into
  empty EPROM. The card ends in its crash handler at `00E0` with the LED
  flashing. Give it a drive on the bus (`ssdcc-emulation.md`).

## Open items

- a093 and a108 hold later builds of the ZRDOS loader; whether they boot
  where a052 crashes is not tried.
- MacPic V4.3 was reported not to work at all on a real machine; the
  emulator does not show that, and what else was different is not known.
- The other programs on the disks have not been checked systematically;
  entries come from what was tried.
