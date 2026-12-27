# Applix 1616 emulator

An emulator for the Applix 1616, a 68000-based kit computer designed in
Australia in the mid-1980s. It has 1616/OS V4.7x built in and also runs the
original ROMs (tested with V4.5a). It boots to the shell, and with the SSDCC
disk co-processor card it runs software from floppy and SCSI hard disk images,
either through a fast model of the card's command protocol or by running the
card's own Z80 firmware.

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
- The SSDCC disk co-processor card, at two levels:
  - Command level (the default): the emulator answers the card's protocol
    itself. `/f0` and `/f1` floppies and `/h0` and `/h1` SCSI disks come from
    image files, with no firmware needed and a fast start.
  - Z80 level (`--ssdcc-rom FILE`): the card's Z80 runs its own firmware, with
    the WD1772 floppy controller, the card's NCR5380 SCSI interface and its
    Z8530 serial ports (`--ssdcc-serial-a/b`). The Applix V2.2 ROM,
    Greyham's replacement firmware and ZRDOS (CP/M 2.2 on the card) all run,
    as do sector-level floppy access and formatting.
- The memory board's NCR5380 SCSI interface, with its wait state generator,
  and whole-drive disk images: `/s0` to `/s3` through the `scsidvr` driver.
  As on a real 1616, the ROM has no driver of its own for this interface, so
  `scsidvr` is loaded at boot from `mrdrivers` on a floppy or SSDCC disk.
- A control socket for changing disks and serial devices, resetting and
  typing while running (`tools/emu1616ctl`).
- A host bridge (`--bridge`): with its driver in the guest, the control socket
  copies files in and out of a running 1616/OS and runs commands there.
- A disk tool (`tools/disklib.py`) that unpacks the disk library, and lists,
  extracts, adds and removes files on 1616/OS images, checks and repairs
  their file systems, and manages the `mrdrivers` file, all without running
  the emulator.
- Headless runs with screen dumps, instruction tracing, breakpoints and a
  disassembler, for debugging.

What is not done yet is in the open items of
[docs/emulator-design.md](docs/emulator-design.md) and
[docs/ssdcc-emulation.md](docs/ssdcc-emulation.md).

## ROM

The emulator has a ROM built in: 1616/OS V4.7x, rebuilt from the V4.7a
source Andrew Morton published, with fixes (see
[builtin-rom/README.md](builtin-rom/README.md)). Andrew Morton agreed to it
being included. To run another ROM, such as the 1991 V4.5a, give its two
halves with `--rom-h` (U25, even addresses) and `--rom-l` (U26, odd), or give
the zip that holds them with `--rom` (for example `--rom 1616os_v45.zip`).
Floppy and SCSI images can be given as `.zip` or `.gz` files; they are
unpacked into memory, and changes to them are lost at exit.

## Software and disk images

No Applix software, disk images or SSDCC firmware are included. The Microbee
Software Preservation Project (MSPP) keeps the Applix 1616 disk collections
(Collection A, Collection B and the shareware disks), EPROM images and
documentation at
[microbee-mspp.org](https://www.microbee-mspp.org/repository/?repo=retro&path=Vintage%2FApplix_1616).
[docs/howto/disk-library.md](docs/howto/disk-library.md) says how to download
them and unpack them into a library for the tools, the howtos and the tests.

## Howtos

Step-by-step guides in [docs/howto](docs/howto), using the MSPP disks:

- [disk-library.md](docs/howto/disk-library.md): download and unpack the
  disk collections, find and extract files, put files on an image, and check
  and repair a file system.
- [system-disk.md](docs/howto/system-disk.md): build a SCSI hard disk that
  boots 1616/OS with a `/bin` of utilities, editors and archivers.
- [hitech-c.md](docs/howto/hitech-c.md): compile C programs with the original
  Hi-Tech C compiler, running in the emulator.
- [mgr.md](docs/howto/mgr.md): the MGR window system.
- [sseg.md](docs/howto/sseg.md): the SSEG graphics and windowing library.
- [minix.md](docs/howto/minix.md): Applix Minix, booted to a login prompt.
- [zrdos.md](docs/howto/zrdos.md): ZRDOS (CP/M 2.2) on the SSDCC's Z80.
- [greyham.md](docs/howto/greyham.md): Greyham's SSDCC firmware, with its
  disk cache and logical drives.

## Binary release

Each release on GitHub has a Linux x86-64 bundle,
`emu1616-VERSION-linux-x86_64.tar.gz`, with SDL2 included. Unpack it anywhere
and run `bin/emu1616`; its `INSTALL.txt` gives the requirements. Other
platforms build from source.

## Building

You need a C compiler, `make`, `pkg-config` and the SDL2 and zlib development
packages (`libsdl2-dev` and `zlib1g-dev` on Debian and Ubuntu).

    make
    ./build/emu1616

`make test` runs the smoke tests on the built-in ROM, and again on V4.5a if
its halves are in `rom/1616_U25H.rom` and `rom/1616_U26L.rom`. The screens
were recorded with V4.5a, the reference: other ROMs must match it below the
start-up banner. `tests/run.sh --rom-h FILE --rom-l FILE` runs the suite on
any ROM. The disk tests are skipped when the disk collection is not present
(`$APPLIX_SOFTWARE`, else `software/` in or beside the repository).

## Versions

The version is in `VERSION`, and `emu1616 --version`, `--help` and the control
socket's `status` show it. A build from git between releases adds the commit,
as in `1.0.0-3-gabc1234`. [CHANGES.md](CHANGES.md) lists what each release
changed.

To release: set `VERSION`, add its section to `CHANGES.md`, commit, then tag
and push the tag (`git tag v1.0.0 && git push origin v1.0.0`). The workflow in
`.github/workflows/ci.yml` builds and tests every push, and on a tag runs
`tools/mkdist.sh --release` and attaches the bundle to a GitHub release.
`make dist` builds the same bundle locally, in `dist/`.

## Running

    ./build/emu1616 --fd0 disk.img --scsi 0=parts:hdd.img   # one volume: /h0
    ./build/emu1616 --scsi 0=drive.img    # whole drive: /h0 and /s0

A Dallas SmartWatch clock, which many 1616s had, is fitted by default, set to
the host's time: the built-in V4.7x reads it at every reset, and boot disks
that run `swget` read it too, so the 1616 starts with the right date.
`--no-smartwatch` leaves it out.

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
  [docs/ssdcc-emulation.md](docs/ssdcc-emulation.md): the SSDCC card's hard
  disks, and how both levels of the card are emulated.
- [docs/bridge.md](docs/bridge.md): the host bridge, for copying files in and
  out of a running 1616/OS and running commands there (`--bridge`).
- [docs/os-defects.md](docs/os-defects.md) and
  [docs/68010-scheduler-frame.md](docs/68010-scheduler-frame.md): defects found
  in 1616/OS V4.5a, and the emulator's workaround for its scheduler on a 68010.
- [docs/software-errata.md](docs/software-errata.md): errata for the software on
  the library disks and in firmware images, and what to do instead.

## Licence

MIT; see [LICENSE](LICENSE). The vendored Musashi and SoftFloat code keep their
own licences, Nuklear (`vendor/nuklear`) is MIT or public domain, and the
Z80 core (`vendor/z80`, superzazu/z80) is MIT.
