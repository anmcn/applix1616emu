# Applix 1616 emulator

An emulator for the Applix 1616, a 68000-based kit computer designed in
Australia in the mid-1980s. It has 1616/OS V4.7x built in and also runs the
original ROMs (tested with V4.5a). It boots to the shell, and with the SSDCC
disk co-processor card it runs software from floppy and SCSI hard disk images.

It is written in C, uses the [Musashi](https://github.com/kstenerud/Musashi)
68000 core and SDL2, and ignores the MMU.

## What works

- 68000 at 7.5 MHz or 68010 at 15 MHz, with up to 4 MB of expansion RAM.
- Video: the 320 and 640 pixel modes with the palette and border colour, CRTC
  reprogramming (used by MGR and SSEG), and MGR's 1-bit mode through the MGR PAL
  board option. A CRT look adds scan lines and beam blur (`--crt-blur
  off|sharp|soft`; sharp by default in the window). `--leds` adds a band of
  LEDs above the picture: power, the 1616's LED1, the SSDCC's and the drives',
  and a SCSI drive's activity light.
- XT keyboard, sound (live, or recorded to a WAV file), and both SCC serial
  channels (stdio, pty, TCP, file, a host serial port for a terminal or
  modem, or a Mouse Systems or Microsoft serial mouse).
- The SSDCC card at the command level: `/f0` and `/f1` floppies and `/h0` and
  `/h1` SCSI disks, from image files.
- The memory board's NCR5380 SCSI interface, with its wait state generator,
  and whole-drive disk images: `/s0` to `/s3` through the `scsidvr` driver.
- A control socket for changing disks and serial devices, resetting and
  typing while running
  (`tools/emu1616ctl`), and a disk library tool (`tools/disklib.py`).
- Headless runs with screen dumps, instruction tracing, breakpoints and a
  disassembler, for debugging.

Not yet done: the SSDCC's own Z80, and booting straight from the memory board's
SCSI (ROM V4.5a needs its driver loaded from another disk first). See the open
items in [docs/emulator-design.md](docs/emulator-design.md).

## ROM

The emulator has a ROM built in: 1616/OS V4.7x, rebuilt from the V4.7a
source Andrew Morton published, with fixes (see
[builtin-rom/README.md](builtin-rom/README.md)). Andrew Morton agreed to it
being included. To run another ROM, such as the 1991 V4.5a, give its two
halves with `--rom-h` (U25, even addresses) and `--rom-l` (U26, odd).

No Applix software or disk images are included.
[docs/howto/disk-library.md](docs/howto/disk-library.md) says where to
download them and how to unpack them for the tools and tests.

## Building

You need a C compiler, `make`, `pkg-config` and the SDL2 development package
(`libsdl2-dev` on Debian and Ubuntu).

    make
    ./build/emu1616

`make test` runs the smoke tests on the built-in ROM, and again on V4.5a if
its halves are in `rom/1616_U25H.rom` and `rom/1616_U26L.rom`. The screens
were recorded with V4.5a, the reference: other ROMs must match it below the
start-up banner. `tests/run.sh --rom-h FILE --rom-l FILE` runs the suite on
any ROM. The disk tests are skipped when the disk collection under
`software/` is not present.

## Running

    ./build/emu1616 --fd0 disk.img --scsi 0=parts:hdd.img   # one volume: /h0
    ./build/emu1616 --scsi 0=drive.img    # whole drive: /h0 and /s0

`--smartwatch` fits the Dallas SmartWatch clock many 1616s had, set to the
host's time, so boot disks that run `swget` start with the right date.

`./build/emu1616 --help` lists every option. Settings can also come from a
file of `key = value` lines (`--config FILE`, or `--config NAME` for a profile
in `~/.config/emu1616`), and `--save-config NAME` writes the current ones
out. Options override the file. Disk images are written in place,
so keep copies of the ones you care about or make them read only.

Keys in the window:

| Key | Action |
|---|---|
| F11 | Reset button (warm reset) |
| Ctrl+Shift+F11 | Power cycle (level 0 start) |
| F12 | Screenshot |
| Ctrl+Shift+F12 | CRT look: sharp, soft, off |
| Ctrl+Shift+F10 | Release the captured mouse |
| Ctrl+Shift+F9 | Settings panel: disks (with a file browser), serial ports, CRT look, power-on settings, reset, save |

## Documentation

- [docs/emulator-design.md](docs/emulator-design.md): design, hardware
  findings, status and open items.
- [docs/software-notes.md](docs/software-notes.md): running MGR and SSEG, and
  their mouse settings.
- [docs/ssdcc-hard-disk.md](docs/ssdcc-hard-disk.md) and
  [docs/ssdcc-emulation.md](docs/ssdcc-emulation.md): the SSDCC card and the
  plan for emulating it fully.
- [docs/bridge.md](docs/bridge.md): the host bridge, for copying files in and
  out of a running 1616/OS and running commands there (`--bridge`).
- [docs/os-defects.md](docs/os-defects.md) and
  [docs/68010-scheduler-frame.md](docs/68010-scheduler-frame.md): defects found
  in 1616/OS V4.5a, and the emulator's workaround for its scheduler on a 68010.

## Licence

MIT; see [LICENSE](LICENSE). The vendored Musashi and SoftFloat code keep their
own licences, Nuklear (`vendor/nuklear`) is MIT or public domain, and the
Z80 core (`vendor/z80`, superzazu/z80) is MIT.
