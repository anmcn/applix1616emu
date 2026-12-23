# Changes

## 1.0.0

First release.

- Emulates the Applix 1616 with a 68000 or 68010, its video modes, sound,
  keyboard, serial ports, real-time clock and LEDs, with 1616/OS V4.7x built
  in. Other ROMs, such as the original V4.5a, can be given instead.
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
