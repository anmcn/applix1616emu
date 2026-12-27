# Changes

## 1.0.2

- In the built-in V4.7x, Tab (filename completion) after some words, such
  as `macpic`, no longer prints a `freemem` error or hangs the machine.
- Floppy and SCSI disk images can be given as `.zip` or `.gz` files, such as
  the zips of the disk collection. They are unpacked into memory: the
  emulator warns at start-up that changes to them are lost at exit, unless
  `emu1616ctl save-image UNIT FILE` saves the disk to a plain file, which the
  emulator then goes on using.
- `--rom FILE` runs a ROM from the zip that holds its two halves (for
  example `1616os_v45.zip`), or from a 128 KB image. `--rom-h` and `--rom-l`
  also take `.gz` files.
- Screen dumps (`--dump-fb`, `--dump-fb-at`) are written as PNG when the file
  name ends in `.png`, and as PPM otherwise. F12 in the window now saves
  `shotNNN.png` instead of `shotNNN.ppm`. Building from source now needs the
  zlib development package.
- `--keys` types bytes 1 to 26 as Ctrl and a letter (Ctrl+A to Ctrl+Z).
- The built-in V4.7x editor (`edit`) no longer stops with a bus error on ^Q0
  to ^Q9 (go to a marker), a fault in the V4.7x rebuild. A latent fault in
  ^T (delete word), found in the published source, is also fixed.
- The built-in V4.7x also finds a disk on SCSI ID 1, as `/x0` to `/x3`, the
  names the original ID 1 driver used. Before, only ID 0 (`/s0` to `/s3`) was
  found. A disk on any other ID now gets a warning at start-up, as no 1616
  driver can reach it.
- `disklib fsck` no longer reports an empty file's block map block as lost, so
  `--fix` no longer frees it. Images repaired with `--fix` that had empty
  files may have a block in use twice; `disklib fsck` now reports this.
- `disklib mkfs` and `put` give an empty file a block map block, as 1616/OS
  does. Before, `fscheck` on the machine offered to remove such files.

## 1.0.1

- The built-in V4.7x is rebuilt with a compiler that keeps to the 68000's
  alignment rules. The earlier build could stop with an address error in the
  ROM screen editor's prompts, such as "Filename?".
- The built-in V4.7x reads a Dallas SmartWatch clock at every reset, so the
  date is right without running `swget` from the start-up files. A 1616
  without one keeps its clock as before. Not yet tried on a real machine.
- A SmartWatch is now fitted by default, set to the host's time;
  `--no-smartwatch` leaves it out (`--smartwatch` is no longer needed).

## 1.0.0

First release.

- Emulates the Applix 1616 with a 68000 or 68010, its video modes, sound,
  keyboard, serial ports, real-time clock and LEDs, with 1616/OS V4.7x built
  in. Other ROMs, such as the original V4.5a, can be given instead.
- The built-in V4.7x has the memory board's SCSI disk driver, so disks on that
  interface work without loading a driver from the boot disk. A driver loaded
  from the boot disk still takes over from the built-in one.
- Emulates the SSDCC disk co-processor card: floppy drives, SCSI hard disks,
  its serial ports, and optionally its own Z80 and firmware.
- Emulates the memory board's SCSI interface and Greyham's hard disk
  interface.
- A control socket and `tools/emu1616ctl` drive a running emulator: change
  disks, type keys, read and change settings, and, with `--bridge` and the
  bridge driver in the guest, copy files in and out and run commands.
- `tools/disklib.py` lists, extracts, checks, repairs and adds files to
  1616/OS disk images without running the emulator.
- A Linux x86-64 binary bundle with SDL2 included is published with each
  release.
