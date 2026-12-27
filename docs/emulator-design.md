# Applix 1616 emulator: design

Status: phases 0 to 2 are built (see "Status and findings" at the end).
Phases 3 and 4 are not started.

## Goal

A faithful emulator of the Applix 1616 that boots 1616/OS (the built-in
V4.7x, `builtin-rom/`, or another ROM given with `--rom-h` and `--rom-l`, or
with `--rom` as a zip of both halves or a 128 KB image; `src/archive.c`),
runs its software, and ultimately boots from SCSI disk images through
the memory-mapped NCR5380 on the RAM expansion board.

Decisions so far:

- Language: C. CPU core: Musashi (vendored in `vendor/musashi`, MIT licence).
  Display, keyboard and timing: SDL2 (2.30.0 installed).
- Target: 68000 at 7.5 MHz (or 68010 at 15 MHz, `--cpu 68010`), 512 KB
  on-board RAM, optionally 1 to 4 MB expansion RAM, 128 KB ROM.
- Out of scope: the expansion board's MMU (never used), the 34010 card, the
  960x512 MGR video mode, and cassette reading. The Z80 disk controller card
  (SSDCC) is out of scope for phases 0 to 2 but may be required for the SCSI
  goal; see open item 1.

Sources used: `docs/Applix-1616-Hardware-and-Construction-Manual` (chapters 3
and 4), `docs/Applix-SCSI_and_memory_board.htm`, `ksrc/include/hwdefs.h`,
`ksrc/include/5380.h`, and the ROM image itself (reset vectors checked).

## Memory map (from the hardware manual, section 3)

| Range | Device |
|---|---|
| `000000`-`07FFFF` | On-board RAM (512 KB), includes the video page |
| `000000`-`3FFFFF` | Expansion RAM (`--ram-exp`, default 4 MB, 0 for none); on-board RAM then moves up by the expansion size (400000 with 4 MB) |
| `500000`-`5FFFFF` | ROM (128 KB, repeated through the megabyte; to confirm) |
| `600000`-`6FFFFF` | Latches and palette (write only, odd byte addresses) |
| `700000`-`7FFFFF` | SCC, input port, VIA, CRTC (partially decoded) |
| `800000`-`FFBFFF` | Searched by the OS every `$4000` for external ROMs |
| `FFDE00`-`FFDFFF` | Memory board NCR5380 SCSI controller |
| `FFFFC0`-`FFFFDF` | SSDCC ports (command-level emulation, see below) |

Peripheral details:

- `600001` centronics latch, `600081` DAC latch, `600101` video latch,
  `600181` analogue mux latch. `600000/20/40/60` are palette entries 0 to 3.
- `700000/2/4/6` SCC B control, B data, A control, A data. `700081` input
  port (DIP switches, joystick, cassette, comparator). `700100` VIA (16
  registers on even addresses, repeated every 512 bytes). `700180/182` CRTC
  address and data.
- The 1616/OS "shadow registers" in RAM near `$300` hold copies of the
  write-only latches. They are software, not hardware.

## Behaviours the emulator must get right

1. **Boot overlay.** From reset until the first CPU write, the ROM answers at
   every address, so the CPU reads SP and PC from the ROM. The ROM's initial SP
   is `$300` and PC is `$500008`. After the first write the normal map
   applies.
2. **Bus errors for unmapped addresses.** Hardware times out an access with no
   DTACK and raises a bus error. The OS scans `$800000` to `$FFC000` for
   external ROMs, so unmapped reads must raise a bus error, not return
   `$FF` or zero. Missing optional cards (SSDCC, SCSI board) must behave this
   way.
3. **Interrupts (autovectored).** Level 2 VIA, level 3 SCC, level 4 cassette
   (not emulated), and the SSDCC's EIRQ1 at the level given by `--ssdcc-irq`.
   The 68000 takes a 3-bit level on IPL0 to IPL2; the emulator keeps the highest
   pending level and updates it whenever a source changes.
4. **Byte lane rules.** SCC and VIA sit on the upper data byte (even
   addresses); latches and the input port on the lower byte (odd addresses).
   The bus layer must present the correct lane for byte, word and long
   accesses.
5. **Video and DRAM refresh.** The frame buffer is ordinary RAM. The emulator
   reads it at display time; wait-state contention with the video circuit is
   ignored in the first version.

## Components

| Module | Emulates | Notes |
|---|---|---|
| `bus.c` | Address decode, RAM, ROM, overlay, bus errors | Single table-driven decode; Musashi callbacks call into it |
| `cpu` (Musashi) | 68000 | Cycle-counted `m68k_execute()` slices |
| `via6522.c` | 6522 VIA | Timers 1 and 2 on the E clock (CPU clock / 10), shift register (keyboard), port A control bits, CA2 = vsync, CB1/CB2 = keyboard |
| `bridge.c` | Host bridge (`--bridge`, emulator only) | A device at `$FFD000` that the guest's bridge driver polls; the control socket's `file` and `run` commands go through it (`docs/bridge.md`) |
| `scc8530.c` | Z8530 | Both channels; channel to host via pty, TCP, stdio, a file or a host serial port, whose line settings and modem lines follow the SCC (see "Host serial ports"). Interrupt vector simulated by the OS, so no vector register is needed |
| `crtc6845.c` | 6845 | Registers 0 to 13; line length from R0 and frame length from R4, R5 and R9, so the vsync interrupt follows reprogrammed timing (about 50 Hz for the OS, 47 Hz for MGR's 960 x 512) |
| `video.c` | Frame buffer to window | 320 and 640 modes and MGR's 1-bit mode, geometry and start address from the CRTC; border colour; page base from the video latch. See "Video modes and CRTC" |
| `crt.c` | Monitor look | `--crt-blur`: scan lines and beam blur, see "CRT look" |
| `mouse.c` | Serial mouse | Mouse Systems or Microsoft packets on an SCC channel, see "Serial mouse" |
| `kbd.c` | XT keyboard | SDL key to XT scan code; delivered through the VIA shift register |
| `ssdcc_z80.c` | SSDCC at the Z80 level (`--ssdcc-rom`) | The vendored Z80 core (`vendor/z80`) with the card's EPROM, RAM, latch, input port and handshake; the card's 5380 is the second chip in `ncr5380.c`. See `docs/ssdcc-emulation.md` |
| `wd1772.c` | The card's WD1772 and two floppy drives | Worked out lazily from the Z80's cycle count at each register access; rotation, index pulses, step rates, DRQ and lost data; serves the `fd0` and `fd1` images |
| `ncr5380.c` | NCR5380s and SCSI disks (the memory board's chip, and the SSDCC's at the Z80 level, on one bus) | Registers at `FFDE00`, the wait state and EOP windows at `+$100` and `+$180`, initiator only; whole-drive images of 512-byte sectors. See "Memory board SCSI" |
| `audio.c` | DAC and mux | Four held levels; output 0 = right, 1 = left; 48 kHz stereo to an SDL queue and `--wav` file |
| `debug.c` | Monitor | Breakpoints, memory and register dump, trace log, disassembly via Musashi |
| `main.c` | Command line, scheduler | Settings from `config.c`, test and debug options, the main loop |
| `config.c` | Settings | The settings table, options, config files; see "Configuration" |
| `live.c` | Live changes | Disk, serial and CRT changes on a running machine; see "Live changes" |
| `panel_nuklear.c` | Settings panel | Nuklear panel over the screen (`panel.h`; `make PANEL=none` leaves it out); see "Front ends" |
| `hostdir.c` | Host directories | Listing for the panel's file browser |

### Timing model

The scheduler runs the CPU in slices of 120 cycles at 7.5 MHz (a quarter of
the OS's 64 microsecond scan line). After each slice the CRTC is advanced by
whole scan lines of (R0 + 1) characters of 533 ns, and the VIA timers and SCC
by the elapsed cycles, and the interrupt level is recalculated. The
main loop paces to real time using SDL ticks, with an option to run unthrottled.

### Headless mode and testing

- `SDL_VIDEODRIVER=dummy` and a flag to write the frame buffer to a PPM/PNG
  file at a given time or on exit, so the boot can be tested without a display.
- Unit tests for the VIA, SCC, CRTC and NCR5380 register behaviour, and for the
  SCSI target using small generated images.
- A scripted boot test: run for N cycles, check that the console banner text
  appears on the serial channel or in a captured frame.

### Video modes and CRTC

Programs may reprogram the 6845 freely; the display follows it:

- R1 characters per row, R6 rows and R9 + 1 scan lines per row (up to 8)
  set the picture size. Each character is one 16-bit word: 4 pixels in 320
  mode, 8 in 640 mode, 16 in MGR mode.
- The start address R12/R13 is honoured. MA0 to MA11 address words within
  an 8 KB bank, and RA0 to RA2 select the bank (A13 to A15), so a frame can
  span 64 KB from the video page; higher MA bits do not reach the RAM. The
  RA2 to A15 connection is inferred: MGR's 512-line modes use 8 lines per
  row and a 64 KB picture from page 14.
- R0 sets the line length and R4, R5 and R9 the frame length, so the vsync
  interrupt rate follows the program (OS ticks driven by vsync change with
  it, as on the real machine).

MGR mode is the 30 MHz one-bit mode of Revision C boards with the MGR PAL at U3
(hardware manual, "MGR mode"). From `mgr/doc/video.doc` (Andrew Morton,
September 1989, on the MGR disks): the PAL takes 6845 pin 17 (MA13), so setting
R12 to `$20` selects it and 0 returns to the normal modes; the palette must be
0, 3, 12, 15 in that mode. That requirement shows how the mode works: the PAL
doubles the pixel clock and shows each palette entry as two half pixels, bits 3
and 2 first, then bits 1 and 0. Each 15 MHz pixel's 2 bits select the entry, so
with MGR's palette the RAM is one bit per pixel. The emulator models it that
way, takes the mode from MA13 of the start address for the whole frame, and
draws a half pixel's 2 bits as black, dark grey, light grey or white (a guess;
the PAL is not dumped, open item 8). The PAL is fitted by default
(`--no-mgr-pal` removes it). MGR's set-up programs (`mgr/support/hires_setup`)
range from 640 to 1440 pixels wide; `960b`, which MGR's `environ` names, gives
960 x 512 at 26.4 kHz and 47 Hz. Border bit 3 is used by a separate
vsync-inversion modification for multisync monitors; it has no effect here.

Conal Walsh's SSEG (EGA mode, 640 x 350) also sets MA13: its CRTC table
(`VIDEO.EGA` on sw18, `dc.w $2000 ;zero disp reg & set EGA bit`) uses it
for the optional vsync inverter at U65 that the hardware manual describes
for "some monitors in EGA mode". The rest of the table is R0 101, R1 80, R6
50 rows of R9 + 1 = 7 lines, in 640 mode, with 64 KB pages. On a board with
the MGR PAL the same bit selects the 1-bit mode, so the two programs need
different boards. Nothing in the registers tells them apart reliably: MGR's
`1024` set-up uses SSEG's R0 and R1, and MGR leaves EN640 set as SSEG does.
The emulator therefore makes the PAL a board option: fitted by default, and
`--no-mgr-pal` for a board without it, where MA13 has no effect on the
picture. How real machines with the MGR PAL ran SSEG is open item 8.

SSEG 2.7 (b057, b058; manual `sseg.csh` in a055 `/SSEG/Help.zoo`) offers modes 0
(320 x 200), 1 (640 x 200), 12 (320 x 350) and 16 (640 x 350). Programs choose
with `tinit(mode)`, and the shell with `sseg mode .16` (the 1616/OS shell reads
plain numbers as hex, so `sseg mode 16` asks for mode 22 and gets mode 1). Modes
12 and 16 need at least 64 KB of video RAM in `MRDRIVERS`; the installer and the
demos stay in mode 1 unless asked. In mode 16 with the MGR PAL fitted, each
2-bit pixel is clocked out as two half pixels from its palette entry: the
picture is 1280 x 350, which the window scales to the same layout, and colours
become two-level patterns set by SSEG's palette (white and black stay as they
are). This is probably close to what a real board with the PAL showed, and fits
users' memory that one machine ran both MGR and SSEG. `--no-mgr-pal` gives the
640 x 350 picture in colour.

Running MGR from a hard disk image (more, and SSEG's commands and settings,
in `docs/software-notes.md`): MGR needs 64 KB of video RAM, set in the
boot device's `mrdrivers` (MGR supplies one as `/mgr/mrdrivers`); with the
OS default of 32 KB it stops with "Incorrect video RAM space setting in
MRDRIVERS". It reads `/usr/lib/environ` through the assigns in
`/mgr/autoexec.shell`, so run that from the `mgr` directory first. Checked
with a 4 MB 68010: `mgr -F /mgr/font-16/greek.fnt -c` shows the Bellcore
screen and, after a key, the two shell windows from `.mgrc`. The mouse is
not emulated.

### Serial mouse

MGR and SSEG both read a serial mouse, by default a three-button Mouse
Systems ("PC Systems") mouse at 1200 baud with 8 data bits; both can use a
two-button Microsoft mouse instead (MGR: `MICROSOFTMOUSE` in its `environ`
file and `serial a .1200 7 7 0 0`; SSEG: its `MSOFTMOUSE` setting, with
`MOUSEPORT` choosing the port). `--serial-a mouse` (or `--serial-b`) puts an
emulated Mouse Systems mouse on that channel and `mouse:ms` a Microsoft one;
the mouse is off unless asked for, because serial A is sometimes the console.

- Mouse Systems packets are 5 bytes: `80` plus the buttons active low (left
  4, middle 2, right 1), then two (dx, dy) pairs with y positive up.
  Microsoft packets are 3 bytes of 7 bits, with the top bits of dx and dy in
  the first byte and y positive down; the middle button is sent as both
  buttons, which MGR reads as its third.
- Host movement adds up until the SCC takes the next byte; a packet is built
  only when the previous one has been read, so the 1616 sets the pace and no
  movement is lost. Moves larger than 127 are split over packets. Nothing is
  sent while the mouse is still.
- In the window, a click captures the host mouse (the click itself is not
  passed on), the window title says so, and Ctrl+Shift+F10 or losing focus
  releases it. Movement is the host's raw relative motion; MGR's
  `MOUSEXSCALE` and `MOUSEYSCALE` and SSEG's `MSPEED` set the sensitivity.
- The control socket's `mouse DX DY [BUTTONS]` (x right, y down; buttons 1
  left, 2 middle, 4 right) moves it without a window; `tests/mouse_test.py`
  checks both protocols this way, reading what the 1616 takes from the SCC
  out of `--log-io`.

The mouse ignores the line settings the program chooses (baud rate, data
bits); the bytes arrive at the SCC's fixed character time (`--baud`).

### Host serial ports

`--serial-a tty:DEVICE` (or `--serial-b`) connects a channel to a host
serial port, such as `/dev/ttyUSB0`, for a terminal or a modem; a 1616 ran
a multi-user bulletin board this way. `src/serial.c` opens it raw, without
the kernel's carrier handling or flow control, and `src/scc8530.c` passes
on what the 1616 programs:

- **Line settings.** The baud rate comes from the time constant (WR12,
  WR13) and clock mode (WR4) with a 3.75 MHz generator clock, as
  1616/OS's `brclock` (`ssrom/serial.c`: time constant = clock / (32 x
  baud) - 2), rounded to the nearest standard rate (9600 is 9615 on the
  1616). Data bits come from WR5, parity and stop bits from WR4 (1.5 stop
  bits become 2). 1616/OS writes these registers one at a time, so the
  settings are applied 1 ms of emulated time after the last write, not at
  each half-programmed step.
- **Modem lines.** WR5's DTR, RTS and break go to the port. DCD and CTS
  are read about every 5 ms of emulated time, shown in RR0, and latch the
  external/status interrupt (RR3, vector code 5 for A and 1 for B) when
  WR15 enables that source and WR1 enables the interrupt. 1616/OS sets
  WR15 for DCD when a hang-up mode is chosen, and its handler then signals
  or logs out the user.
- **Auto enables.** With WR3's auto enables on (1616/OS turns them on with
  hardware flow control, its default), CTS gates the transmitter, which
  holds its byte until CTS returns, and DCD gates the receiver, which
  drops bytes while DCD is off. A cable without DCD and CTS (three wires)
  therefore needs `tty:DEVICE,local`, which reports both as on; the
  emulator warns at start-up if either is off.
- **Pacing.** The character time follows the programmed rate, and the
  transmitter stays busy while the kernel's output queue holds more than
  16 bytes, so a fast headless run waits for the real line instead of
  losing bytes.

Other backends carry bytes only, with DCD and CTS on, as before. The
device's settings are put back at exit.

The control socket's `serial a|b SPEC` plugs another device into a running
channel (any `--serial-a` SPEC), and `serial a|b unplug` pulls the cable:
no data, and DCD and CTS off, so the 1616 sees a hang-up as on a real
machine. The new device gets the current settings and DTR and RTS.

`tests/tty_test.py` checks this on a pty pair, which is a terminal device
without modem lines: the speed and stop bits in the device's termios (a
pty forces 8 data bits and no parity, so those are checked in the
`--log-io` line), bytes both ways, and unplugging and plugging the port
back in. The modem lines need a real port. A loopback plug on a USB
serial adapter (TX to RX, RTS to CTS, DTR to DSR and DCD) shows them:
with `--serial-a tty:/dev/ttyUSB0`, text sent to `sa:` comes back, and
pulling the plug stops output until it is pushed back. Two adapters with
a null-modem cable, or the `tty0tty` kernel module, give a far end to
type on.

### CRT look

`--crt-blur off|sharp|soft` chooses whether and how `src/crt.c` draws the
display as a 15 kHz monitor shows it. In a window the default is sharp, and
Ctrl+Shift+F12 cycles sharp, soft, off. Headless runs default to off, so their
screen dumps are the exact frame. The soft level is described first. Each scan
line is a horizontal beam with a Gaussian profile whose width grows with
brightness (sigma 0.16 of the line spacing at black, 0.28 at full brightness),
so the gaps between lines show in dark and mid tones and close up in bright
ones. Each line keeps its energy whatever its width. Along the line the beam
blurs neighbouring pixels (sigma 0.75 of an output column), which softens
640-mode pixels more than 320-mode ones, as on a real tube. The sums are done in
linear light (gamma 2.2) and converted back. The border is part of the picture,
so it gets scan lines too.

The result is always 1280 x 960 (4:3) and is scaled to the window with linear
filtering. A changed frame takes about 6 ms for a typical 640 x 200 screen
(10 ms for one full of random pixels) and about 14 ms for MGR's 960 x 512,
on one core; black pixels are skipped, and an unchanged frame is detected
and costs nothing. The emulation itself uses about 1% of a core, so this
fits in a frame time. The beam has a fixed size on the screen, so in units
of scan lines it widens with the line count: 512-line modes merge their
lines instead of showing gaps, as on a real tube.

There are two blur levels. Soft (`--crt-blur soft`) is as above. Sharp
(the default) blurs along the line with sigma 0.4 instead of 0.75
output columns and keeps only 40% of the spot's growth with the line count,
so MGR's one-pixel detail and dither patterns survive; in the 200-line modes
the scan lines are unchanged. With the CRT look on, `--dump-fb`,
`--dump-fb-at` and F12 write the simulated 1280 x 960 picture; with it off
(`--crt-blur off`, or a headless run without `--crt-blur`) they write the
exact frame, which is what the tests compare. A dump is a PNG when its name
ends in `.png` (zlib compression, 8-bit RGB) and a binary PPM otherwise; the
tests hash PPMs, and F12 writes `shotNNN.png` in the current directory.

Not modelled: curvature, a shadow mask or aperture grille, phosphor
persistence and glow. The tuning was judged by eye, not against a real 1616
monitor (open item 7).

### LEDs

`--leds` (a power-on setting, off by default) adds a band 20 pixels high above
the picture: square red LEDs in black bezels, each with a label. The window
grows by the band; the picture, the CRT look and the screen dumps are as
before, and the captured mouse is relative, so it needs no offset. `leds.c`
holds the states and `ledband.c` draws them (a built-in 5 x 7 font for the
labels). The LEDs are the machine's own:

- **PWR**: the 1616's LED2, always on.
- **LED1**: the 1616's test indicator, bit 3 of the analogue multiplexer latch
  (U18, `$600181`), active low (`LEDBIT` in `ksrc/include/hwdefs.h`). In normal
  running the kernel lights it for every RAM disk block read and write
  (`rddriver.c`), so it is the RAM disk's activity light, and it flashes while
  a cassette is read (`casio2.c`). Programs set it with system call 75, and the
  self-tests that the DIP switches select flash it. It is lit while the
  latch is cleared at reset, until the OS writes it.
- **SSDCC**: the card's LED, bit 4 of its drive select latch, which is also
  motor on (card manual, section 2). Greyham's firmware flashes it in its
  crash loop. Shown only when the card is fitted.
- **F0, F1**: the floppy drives' own LEDs, lit while the drive is selected
  (latch bits 2 and 3). The card does not drive them with `/INUSE` (the
  drives' IU jumper is unsupported, Greysoft), and the V2.2 ROM leaves the
  last drive selected, so F0 stays lit after a boot, as Greysoft says a drive's
  LED does. That is an inference from one remark (open item 13).

A gear at the right end of the band is the settings button: it lights under
the pointer and a click opens the settings panel (see "Front ends"). It is
drawn only when the panel is available (not with `--no-panel` or `make
PANEL=none`). While the mouse is captured the pointer is not on the window, so
use Ctrl+Shift+F10 first, or Ctrl+Shift+F9, which opens the panel directly.

- **HD**: a SCSI drive's own LED, lit while a target holds `BSY` on the bus
  that the memory board's 5380 and the SSDCC's share (`ncr5380.c`). Nothing
  in the 1616 drives it: it stands for the drive's front-panel activity
  light, which is on in the real machine whenever the drive is busy. Shown
  when a drive is attached.

At the command level the card has no latch. There the card's LED and the
unit's LED (a floppy's, or HD for a hard disk) are lit for a nominal 25 ms for
each block command.

Each LED counts the cycles it was on since the last frame, so a flash shorter
than a frame is a dimmer light, and a light seen in a frame stays for two more
frames (no fading), so a short flash is not missed. A crash loop shows as a
flickering glow, a block command as a blink. The control socket's
`leds` prints each fitted LED as `NAME on|off EDGES`, where EDGES is the
number of times it has come on; tests use it, because a headless run has no
window. A window screenshot is the only check of the band's looks, taken under
Xvfb.

### Memory board SCSI

`src/ncr5380.c` emulates the memory board's NCR5380 and the disks on its SCSI
bus. Sources: the board's manual `scsi.doc` and readme, the driver source
`scsidvr.c` (memory board support disks a075, a086, b006 and b008; the source
is on b006), and the low-level code it links with, `ksrc/ssrom/scsi.c` and
`haulio.as`.

- **Driver.** ROM V4.5a has no driver for this port (open item 1). The
  `scsidvr.mrd` memory-resident driver, loaded from `mrdrivers` on the boot
  disk, installs `/s0` to `/s3` for SCSI ID 0, one per partition;
  `xscsidvr.mrd` is the same driver for ID 1, as `/x0` to `/x3`. So the
  machine boots from a floppy (or `/h0`) and then uses `/s0`. Disk a086 has a
  ready-made `scsi_mrdrivers`. The V4.7a source tree has the driver
  (`ksrc/ssrom/scsidvr.c`, `scsi.c`, `haulio.as`), but its makefile does not
  link them into the ROM and nothing calls `scsi_init()`, so V4.7a needs the
  MRD too. The built-in V4.7x has V1.2 of the driver in ROM (`../os47`
  README, V4.7x): `/s0` to `/s3` for ID 0 and `/x0` to `/x3` for ID 1, with no
  MRD (tests 7b and 7c). A drive on IDs 2 to 5 or 7 gets a start-up warning:
  no 1616 driver serves it. A `scsidvr.mrd`
  loaded from `mrdrivers` replaces them: in test 7 its `sdriver rw ww`
  reaches the copy, which only the MRD's driver sees.
- **Address map.** The registers are at `$FFDE00` + 8 x n (n = 0 to 7), on the
  upper data lane. `$FFDF00` (output) and `$FFDF30` (input) are the same data
  registers through the wait state generator: the SCSI PAL holds /DTACK until
  the 5380 asserts DRQ. `$FFDF80` and `$FFDFB0` do the same and also assert
  /EOP, which ends a DMA transfer. The 5380 is present whenever the memory board
  is: with expansion RAM (`--ram-exp` 1 or more), or with a drive (`--scsi`) and
  no RAM. `--no-memory-board` (with `--ram-exp 0`) leaves the board out, for a
  machine whose drives are reached through the SSDCC only. The SCSI part decodes
  its addresses on its own (a086 `howitworks.doc`, 2.6), and the board's base
  address PAL enables RAM only for the banks its switches select; the
  construction notes run the board with the 1616's MEM strap at 0 MB. So
  `--ram-exp 0 --scsi 0=...` is a board with no RAM mapped and the on-board RAM
  at `$000000`, and `/s0` works (checked by booting a drive built by
  `tools/mksysdisk.sh`). With neither, the addresses bus error, which is how the
  driver's `isthere()` test finds no board.
- **5380 model.** Initiator only; the driver selects without arbitrating. A
  target answers a selection while SEL is asserted with its ID bit on the
  data bus and BSY clear, whatever order the initiator asserts them in. DRQ
  is set when DMA mode is on, a transfer has been started (register 5 for send,
  register 7 for initiator receive), the target asserts REQ in a phase that
  matches the target command register, the direction agrees, and the transfer
  has not ended. The PAL asserts DACK in the wait window, so any access there
  is a DMA access whatever the register bits. A target is always ready, so a
  wait ends at once; an access with no DRQ would wait until the 1616's bus
  timeout on the real board, so here it is a bus error (`haulio()` installs a
  handler for that). An EOP access sets the end of DMA flag, which clears when
  DMA mode is turned off. Status and message bytes use the REQ/ACK handshake
  through the initiator command register.
- **Wait states.** The driver starts with them off; `sdriver rw ww` turns them
  on for reads and writes (`rn`, `wn` turn them off). With them on, it checks
  DRQ once per 512 bytes and then moves the sector in an unrolled loop;
  without them it checks before every byte. A file copy of 255,408 DMA bytes
  made 256,063 bus and status reads with them off and 38,573 with them on
  (`--log-io` prints both counts at exit). The readme gives an interleave of 2
  with wait states and 3 without, and warns that Adaptec controllers fail with
  read wait states. The emulator has no transfer timing, so the speed gain
  does not show.
- **Targets.** `--scsi ID=IMG`, repeatable, one drive per ID on the bus the
  two cards share. IMG is a whole drive of 512-byte sectors with its
  partition table, written in place. `parts:A,B,...` builds a drive from
  volume files instead, one file system image each (1 KB blocks), as
  partitions 0, 1 and so on: sectors 0 and 1 hold a table made at start-up
  in `mkscsi`'s form (each start, then one more entry at the end of the
  drive, and `hdconfig`'s sizes and checksum), and each volume follows the
  one before it from sector 2. Writes
  to the table are kept in memory only, with a warning; writes to a volume
  go to its file. At most 14 volumes (the SSDCC's units 2 to 15) and 1 GB
  (21-bit starts); a warning past four, the number `scsidvr.mrd` reads. A
  single file without a table (first start not sector 2) gets a warning
  that names the `parts:` form. A comma cannot be part of a volume's file
  name. A read-only file answers writes with CHECK CONDITION (data
  protect). LUN 0 only. Commands: TEST UNIT READY,
  REZERO, REQUEST SENSE (four-byte form for length 0, else extended), FORMAT
  UNIT, READ and WRITE (6 and 10), SEEK, INQUIRY, MODE SELECT (data ignored),
  MODE SENSE (6), START/STOP, PREVENT/ALLOW, READ CAPACITY and VERIFY. FORMAT
  does not change the image.
- **Partition table** (`scsiutil.c`, `scsidvr.c`). Sector 0 starts with
  sixteen little-endian longs, the first sector of each partition in bits 0
  to 20. `scsiutil` writes LUN + 1 in bits 24 to 26, which the driver ignores.
  The first partition starts at sector 2. A partition runs to the next larger
  start; the driver skips equal starts and stops at the first smaller one.
  `scsidvr.mrd` reads four partitions and `scsidvr6.mrd` six. Each partition
  holds a 1616/OS file system, whose root block gives its size; the driver's
  bitmap buffer limit (20,000 bytes) allows 160,000 blocks per partition.
  `tools/disklib.py` reads partitions as `IMAGE@N`, lists the table with
  `parts` and builds a drive from file system images with `mkscsi`. Its
  `mkfs` builds a file system image from a host directory tree (with `--boot`
  a boot program in the boot block, and `--load` the load address of `.exec`
  files), and `mkminix` a Minix root from a Minix prototype file
  (`docs/howto/minix.md`). `tools/mksysdisk.sh` builds a bootable two-partition
  drive with utilities and the SCSI driver (`docs/howto/system-disk.md`).
- **No drive attached.** With the board fitted and no drive, the driver
  prints its selection and partition table errors at boot, then "SCSI disk
  code installed" anyway; `/s0` then gives "Bad block device". This follows
  from the driver source.
- **Same disk through the SSDCC.** The SSDCC's SCSI port and the memory
  board share the cable, so the drive on ID 0 is also the SSDCC's hard disk.
  `--scsi 0=` fits the card and maps `/h0` and `/h1` to partitions 0 and 1
  of the drive, reading
  the table at start-up, at a cold reset and on `DCC_NEWDISK` (details in
  `docs/ssdcc-hard-disk.md`, "The emulator today"). That is how a machine
  with both cards boots: the ROM boots from `/h0` through the SSDCC, loads
  `/h0/mrdrivers` with `scsidvr.mrd`, and the driver then installs `/s0` on
  the same partition. `scsi.doc` (section 1.4) warns that writing to a
  partition through both `/h0` and `/s0` corrupts it, and suggests
  `assign /h0 /s0` in `autoexec.shell`; the emulator, like the hardware,
  does not stop it. Both cards are ID 6 on the bus: the SSDCC's own ID
  defaults to `$40`, and the memory board driver (`ssrom/scsi.c`) selects
  with the target's bit alone. Neither arbitrates or reselects, so the
  shared ID never meets itself on the bus. There is no option for separate
  buses (open item 12).
- Not modelled: arbitration, reselection, target mode, the 5380 interrupt and
  parity, transfer time, and disk changes through the control socket.

### SmartWatch

Many owners fitted a Dallas DS1216E SmartWatch/ROM, a clock chip with its
own battery in a socket under the low ROM (U26L). Jeremy Fitzhardinge's
programs on disk a070 use it: `swget` reads it into the system clock and
`swset` writes the system clock to it, and boot disks run `swget` from
their start-up files; the built-in V4.7x reads it at every reset (os47
`ssrom/datetime.c`, `sw_init`). One is fitted by default, set to the host's
local time; `--no-smartwatch` leaves it out, and `--smartwatch-time
"YYYY-MM-DD HH:MM:SS"` starts it at a given time instead, for tests
(`src/smartwatch.c`). The test suite runs without it, so that screens do not
depend on the host's clock, except in the SmartWatch tests.

- The chip sees the ROM's address lines, not the CPU's: CPU A1 is its A0,
  the data bit being written, and CPU A3 is its A2, low for a write and
  high for a read. So every ROM read that selects U26L (an odd byte, or any
  word or long read) is a chip access; `swget` writes bits by reading
  `$508001` or `$508003` and reads them from `$508009`.
- While idle, each write is compared with the 64-bit key `C5 3A A3 5C C5 3A
  A3 5C`, bit 0 first. A wrong bit aborts the match and a read restarts it,
  so the ROM reads of normal running never wake it. After the key, the next
  64 accesses read or write the eight BCD registers (hundredths, seconds,
  minutes, hours with the 12 hour and PM bits, day of week with the reset
  and oscillator bits, date, month, year), bit 0 of the first register
  first. During those accesses the ROM is off and the chip drives D0; the
  emulator returns 0 in the other bits.
- The time is latched when a read-out starts, and advances with emulated
  time. A write sets the clock (the year's two digits as 2000 to 2079 below
  80). Nothing is kept after the emulator exits, so `swset` lasts for the
  run.

### SSDCC disk controller

The SSDCC (the 1617 disk co-processor card) is emulated at its command level
(`src/ssdcc.c`). The Z80, the floppy controller and the card's SCSI port are
not modelled: the emulator answers the byte protocol that the OS driver
(`ksrc/ssrom/ssdddvr.c`, `ssddfns.as`) speaks, from image files.
`--ssdcc-rom FILE` runs the card's own Z80 firmware instead
(`src/ssdcc_z80.c`, with the WD1772 and drives in `src/wd1772.c` and the
card's 5380 in `src/ncr5380.c`), with floppies and the `--scsi` drives
(`docs/ssdcc-emulation.md`, "The emulator today").

- Options `--fd0`, `--fd1` (units 0 and 1, `/f0` and `/f1`). An image is a flat
  file of 1 KB logical blocks; the floppy collection's `.raw` files (819,200
  bytes, 800 blocks) load as they are, and so do the collection's zips. A `.gz`
  or `.zip` image (floppy, SCSI drive or `parts:` volume) is unpacked into an
  anonymous memory file (`memfd_create`, `src/archive.c`), so the drives use it
  through a file descriptor like any image; writes stay in memory and are lost
  at exit, with a warning at start-up, unless `emu1616ctl save-image` writes
  them to a file (see "Changing disks while running"). From a zip the image is
  its one file ending `.raw` or `.img`, or its only file; a zip with several is
  refused. The zip reader takes stored and deflated entries and checks their
  CRCs; Zip64 and encryption are refused. Units 2 and 3 (`/h0` and `/h1`) are
  partitions 0 and 1 of the drive on SCSI ID 0, as on the real card ("Memory
  board SCSI"). A single file system image is attached as `--scsi 0=parts:FILE`,
  two as `--scsi 0=parts:H0,H1`. The earlier `--hd0` and `--hd1` options, and
  `hd0` and `hd1` in config files, now fail with a message that gives this form.
- `--ssdcc-serial-a SPEC` and `--ssdcc-serial-b SPEC` give the card's two
  Z8530 channels (Z80 ports `60`-`63`) the same host devices as `--serial-a`.
  They apply with `--ssdcc-rom` only, at power on.
- `--ssdcc-irq LEVEL` links the card's EIRQ1 to a 68000 level (1, 5, 6 or
  7), as the INT LEVEL strap does. 1616/OS polls the card and needs none;
  Minix needs level 1 (`docs/ssdcc-emulation.md`, "The emulator today").
- The card answers at `$FFFFC0`-`$FFFFDF` (odd lane) only when a floppy unit is
  given, as an image or as `empty` (the card fitted, nothing in that unit), when
  there is a drive on SCSI ID 0, or when there are drives and no memory board.
  Without one the OS's presence probe takes a bus error and no disk devices are
  installed, as on a machine without the card.
- Images larger than 65,536 blocks are cut to that size with a warning: block
  numbers are 16 bits in the card protocol and in the root block.
- Writes go straight to the image file. An image without write permission is
  attached read only and writes fail with "Write Protected".
- The card reports ROM version `$22` (V2.2), so the OS installs `/h0` and
  `/h1` as well. The V4.5a ROM installs them without reading their root blocks
  (unlike `ssdd_init()` in `ksrc/ssrom/ssdddvr.c`, which probes them first).
- Start-up pause: `mon.c` looks for `mrdrivers` on each device and retries
  `/h0` ten times, one second apart, while it gives an I/O error (time for a
  drive to spin up). With `/h0` absent or empty every boot pauses about 10 s;
  with switch 2 open (input port bit 6) `/h0` is searched twice, about 20 s.
  Expected to match a real V2.2 card without a disk; not checked on hardware.
- Console: switch 2 (input port bit 6) moves the console to serial A only when
  no disk controller is present (`mon.c`, `if (!ssddvers) set_io(1)`). With
  the card fitted the console stays on the video display.
- Bytes from the card are queued at once: RXRDY is set while the queue holds
  data, TXRDY is always set, and the card never interrupts the 68000.
- Emulated commands: block read and write, error message, flush, get and send
  ROM version, step rate, new disk and the reset levels. Others (format, Z80
  memory access and call, odd-sector access, the SCSI extras, the Z80 serial
  port, the interrupt flags) are ignored, with a `--log-io` line. The
  commands are listed in `docs/ssdcc-hard-disk.md`, from the ROM release
  notes on a077.
- Status codes are the emulator's own (the Z80's numbering is not known);
  the OS only displays the text that the error message command returns, and
  the texts are taken from the V2.2 ROM: "No /RDY signal from /F0" or "/F1" (no
  image in a floppy unit), "SCSI ID 0 is not responding" (no image in `/h0`;
  ID 1 for `/h1`, which the emulator treats as a second drive),
  "Record not found" (block past the end), "Write Protected" and "Unit No.
  requested is too big".

Checked with the A01 boot disk (`a001` in the disk library below): the
ROM boots from `/f0`, runs the disk's `autoexec.shell` and its sign-on
program, and reaches the `/f0>` prompt on both CPUs. `copy` into `bin/` writes
eight blocks, and the file reads back after a fresh boot. The sign-on program
(`signonold`) has the video page hard-coded at `$178000` (`pagef` in
`signonold.s` on the disk), so it draws correctly only with `--ram-exp 1`;
with 4 MB it writes to expansion RAM and leaves the console garbled;
without expansion RAM it takes a bus error, which matches an unexpanded
machine (manual section 4, "RAMs": nothing answers at `$100000`).

Hard disks behind the card (units, the partition table, size limits, and
how the emulator maps a whole-drive image) are described in
`docs/ssdcc-hard-disk.md`. In short: give `blockdev` at most 40,960 blocks
for `/h0` and 16,384 for `/h1`, then restart (or `reset cold`).

#### Disk library

`tools/disklib.py` turns archives of zipped raw images into a library of
read-only images with short IDs and a catalogue (`INDEX.md`, `index.json`),
and reads the 1616/OS file system directly (`ls`, `find`, `get`, `check`).
The file system layout it uses is in its header comment, from
`ksrc/include/blkio.h` and `files.h`. It needs only the Python standard
library and takes all paths as arguments (`--lib`, or `$APPLIX_DISKS`).
Collection IDs come from the folder name (`Collection_A` gives `a`,
`--prefix NAME=PFX` overrides, `Shareware` is `sw`) and titles from index
files beside the zips.

Checked against the MSPP directory listings: the full file lists (paths,
sizes, dates) of 163 of the 166 listed disks match. The other three are gaps
in the listings (a directory not listed, a `_` shown as `\`, a duplicated
root). Three files on sw04 and sw08 have block numbers past the end of the
disk; the imaging reports show no read errors, so the damage was on the
original disks.

#### Changing disks while running

`--control PATH` opens a Unix socket (mode 0600, owner only) and
`tools/emu1616ctl` sends it one command per connection: `status`, `insert UNIT
PATH`, `eject UNIT`, `reset [cold]`, `type TEXT`, `mouse DX DY [BUTTONS]` and
`serial a|b SPEC|unplug` (see "Host serial ports"), `get`, `set KEY VALUE` and
`save PATH` (see "Configuration"), `save-image [-f] UNIT PATH`, `panel
open|close` (see "Front ends") and `leds` (see "LEDs").

`save-image` writes the image in `fd0`, `fd1` or `scsiN` to a plain file and
switches the unit to it, so the changes to an image unpacked from a `.gz` or
`.zip` survive the exit; it also works as "save as" for an ordinary image. The
copy goes to a temporary file in the same directory and is renamed into place;
an existing file is replaced only with `-f`. It waits until neither the SSDCC
nor the SCSI bus is in the middle of a command. The drives write every sector
at once and 1616/OS keeps no write cache, so the copy is the disk as it is at
that moment; saving while a program is still writing gives what pulling the
disk out then would. The settings follow (`get`, `save`). A drive built from
volume files (`parts:`) is refused (test 21).
The reply starts with `ok` or `error:`. The tool sends absolute paths, because
the emulator may run in another directory; it reads the socket from `-s PATH` or
`$EMU1616_CONTROL`. `src/control.c` polls the socket once per emulated frame, so
commands run between instructions without locks.

- A floppy change (`fd0`, `fd1`) takes effect at once. The OS needs no
  signal: after about 2 s idle (`BDTIMEOUT` in `blockio.c`) it re-reads the
  root block and compares its random number and date, so a new disk is seen
  at the next access. A change made while the old disk still has an unwritten
  bitmap gives the OS's own "Device swapped, write still pending!" warning.
- Hard disks are SCSI drives (`scsi0` to `scsi7`), which change with the
  power off: `set scsi0 ...` waits for the power cycle at `reset cold`. The
  OS reads the bitmap of a fixed disk only at start-up (SCSI supplement,
  section 2), and a warm reset does not install the drivers again, so a live
  change would leave the OS working from the old disk's bitmap.
- A change waits while the card is in the middle of a command, so a block
  transfer never spans two images.
- `reset cold` clears RAM and the CRTC, which makes the OS do a level 0 start;
  `reset` is the reset button (F11). In the window, Ctrl+Shift+F11 does the
  same as `reset cold`.
- `--reset-at S` presses the reset button at S emulated seconds, without a
  control socket. Unlike a reset through the socket, which lands at a wall
  clock moment, it falls on the same frame on every run, so the tests can
  compare the screen after a warm reset.
- `type` queues keystrokes like `--keys`. With the card fitted the console is
  on the video display, so scripts redirect output to serial A (`dir /f0 >sa:
  }sa:`); `tests/control_test.py` works this way.
- The socket path is refused if it is a live socket or a file of another
  kind; a socket left by an emulator that has exited is replaced. The socket
  file is removed at exit.

### Configuration

The user-facing settings are one table, `tab[]` in `src/config.c`, and one
struct, `emu_config` in `src/config.h`. Each entry gives a key, a value type
(text, path, device spec, integer, hex, real, on/off, or a choice of words), a
range or word list, a group (machine, media, ports, display, host), whether it
can change while running, and its help text. The command line, config files,
`--help`, the control socket and any future front end all read the same table,
so a new setting is one table entry plus the code that uses it.

- The key is also the option: `--KEY VALUE`, or `--KEY` and `--no-KEY` for an
  on/off setting (`--no-audio`, `--no-mgr-pal`). `--scsi ID=IMG` sets `scsiID`.
  Settings marked "auto" accept `auto` (the default worked out at start-up:
  the CPU's clock, the enterproc fix, the CRT look, the serial rate).
- Test and debug options (`--seconds`, `--dump-fb`, `--keys`, `--trace-*` and
  so on) stay command-line only, in `main.c`. They describe one run, not a
  machine.
- `--config NAME` reads `key = value` lines (`#` starts a comment line; an
  empty value means the default) before the options, so options given as well
  override the file wherever `--config` is on the line. NAME with no `/` and
  no `.conf` is a profile, `$XDG_CONFIG_HOME/emu1616/NAME.conf` (else
  `~/.config/emu1616`). Relative paths in a file are from the file's
  directory, so a profile can sit beside its disk images.
- `--save-config NAME` writes the settings (file and options combined) and
  exits. The file lists every setting by group, with the defaults commented
  out, and has absolute paths. It is written to a temporary file and renamed.
- The control socket's `get [KEY]` lists the running machine's settings
  (with `# next power cycle: VALUE` after one that is changed for then),
  `set KEY VALUE` changes one, and `save PATH` writes the settings for the
  next power cycle as a config file.

#### Live changes

`live_set()` in `src/live.c` is the one way to change a running machine. The
control socket's `insert`, `eject`, `serial` and `set`, and the window's
Ctrl+Shift+F12, all go through it, so they behave the same and `g_cfg` always
says what is fitted now. It parses and checks the value before touching the
machine, and returns "wait" while the SSDCC is busy, so a caller tries again
next frame. Live settings are the SSDCC floppy units (`fd0`, `fd1`, with
`empty` to eject), `serial-a`, `serial-b` and `crt-blur`.

Every other setting is hardware that changes with the power off. `live_set()`
stores it in `g_next`, the settings for the next power cycle (an empty value
restores the default); live changes go to both. A power cycle (`reset cold`,
Ctrl+Shift+F11, the panel's button) with a power-on setting changed checks
`g_next` with `config_check()`, gives back the host's resources (window,
sound, control socket, serial ports, with a tty's settings restored) and
runs the emulator again in the same process (`execvp`) with `g_next` as
options (`config_argv()`). Rebuilding from the options reuses the start-up
path instead of a second way to tear down and rebuild every device. Test and
debug options (`--seconds`, `--keys`, ...) are not carried. With nothing
changed, a power cycle is the cold reset it was. If `g_next` fails the check
(`rom-h` without `rom-l`), the control socket refuses `reset cold`, the panel
shows the error, and Ctrl+Shift+F11 does a plain cold reset and logs why.

#### Front ends

The window has a settings panel, drawn over the screen with Nuklear
(`vendor/nuklear`, v4.13.4: one header and its SDL2 renderer backend, so no
new system dependency). Ctrl+Shift+F9 opens and closes it, as does the
control socket's `panel open|close`, which scripts use.

- **Layout from the table.** `src/panel_nuklear.c` gives each setting a row
  chosen by its value type: on/off and a choice of words are drop-downs
  (with `auto` where allowed), applied at once; anything else is a text field
  with Apply (or Return), and a live disk or port also has Eject or Unplug.
  A path also has a "..." button: a file browser (`src/hostdir.c` lists the
  directory) that opens in the directory it last showed, for any setting.
  That is kept in `$EMU1616_BROWSE_DIR`, so it survives a power cycle's
  restart, but not a new run. The first time it starts in the current
  image's directory, else `$APPLIX_DISKS` (the disk library, as for
  `tools/disklib.py`), else the current directory. Picking a file applies
  it.
  Rows are grouped as in the table and the help text's first line is the
  tooltip, so a new setting appears without panel code. Live settings come
  first; power-on settings are under a fold and take effect at the next power
  cycle, whose button then reads "Power cycle (new settings)". Save writes the
  next power cycle's settings to a path or profile name. Reset and Power
  cycle send the reset request.
  Changes go through `live_set()`; a disk change that has to wait for the
  SSDCC is retried each frame.
- **Input.** While the panel is shown it gets every key and mouse event; the
  1616 gets none. On opening, the keys the 1616 holds down are released (the
  Ctrl and Shift of Ctrl+Shift+F9 among them) and a captured mouse is let go.
  The screen keeps its 640 x 480 logical size; the panel is drawn in output
  pixels so its text stays sharp, and mouse positions are converted. Its size
  doubles on outputs 1400 pixels high or more.
- **Swapping the toolkit.** `src/panel.h` is the whole interface (init with
  the SDL window and renderer, open, input begin, each event, draw, shut
  down), and `make PANEL=NAME` links `src/panel_NAME.c`. Another toolkit is
  one new file; `config.c` and `live.c` know nothing about SDL or a toolkit.
  Nuklear is compiled on its own (`src/nk_impl.c`, options in
  `src/nk_config.h`) without the project's warnings.
- **Optional.** `make PANEL=none` builds without it (no Nuklear code is
  linked), and `--no-panel` (`panel = off`) leaves it out at run time; the
  window then has only its hot keys, for a plain 1990s machine. The panel
  never draws into the frame buffer that `--dump-fb` and the tests read.
- **Nuklear details found in testing.** `NK_KEYSTATE_BASED_INPUT` is needed:
  without it the backend's Ctrl+letter shortcuts fire when a plain letter's
  press and release land in one frame (a fast "b" moved the cursor to the
  start of the line). The backend reads Ctrl from `SDL_GetModState()`, the
  state after the frame's events, so each key event's own modifiers are set
  for it. The close button acts on the press, so the release can arrive after
  the panel is hidden; opening releases every button, or the next mouse move
  would drag the panel.
- **Other front ends.** A program in another process can use the control
  socket (`get`, `set`, `save`).

Host specifics are kept in one place each, so a port to another host changes
known functions: the profile directory and absolute paths (`config_dir()` and
`abs_path()` in `config.c`), directory listing for the file browser
(`hostdir.c`), the control socket (Unix domain, `control.c`), the host
serial port (termios, `serial.c`), and the restart at a power cycle
(`execvp` in `main.c`).

## Phases

| Phase | Result | Estimated credits |
|---|---|---|
| 0 | Repo layout, vendored Musashi, Makefile, ROM loading and interleave, this design confirmed | 6 to 9 |
| 1 | Boots in the ROM, serial console on a pty or stdio, VIA/SCC/CRTC working, framebuffer dump | 15 to 25 |
| 2 | SDL window, palette, 320/640 modes, XT keyboard | 8 to 14 |
| 3 | Expansion RAM, NCR5380 and SCSI disk target, boot from an image | 15 to 25 |
| 4 | Debugger, sound, polish; optional SSDCC/Z80 | not estimated |

Estimates follow the 0.6 credits per round trip rule, plus 50% for the new
library. The main risk is the ROM's hardware probing at boot (unknown until
phase 1 runs).

## Status and findings

Built and tested (`make test`):

- Phase 0: Musashi vendored in `vendor/musashi` (configured from the Makefile,
  sources untouched), ROM interleave, memory map, boot overlay.
- Phase 1: the real ROM boots to the 1616/OS V4.5a banner, passes its ROM
  checksum, sizes RAM, probes for the disk controller and expansion boards (bus
  errors), and reaches the `/rd>` shell with the RAM disk. VIA, SCC and CRTC
  work to the level the OS needs. The shell responds on the video console and
  on the SCC serial channels.
- Phase 2: SDL window (4:3, border colour from the video latch), XT keyboard
  through the VIA shift register, F11 warm reset (the reset button),
  Ctrl+Shift+F11 power cycle (level 0 start), F12 screenshot. `--headless`
  runs without a window. `--crt-blur` sets the scan lines and beam blur: off,
  sharp (the window default) or soft; Ctrl+Shift+F12 cycles them.
- Phase 3: expansion RAM (`--ram-exp`), and the memory board's NCR5380 with
  whole-drive SCSI images (`--scsi ID=IMG`). The `scsidvr` driver from the
  memory board support disks installs `/s0` and `/s1` from a two-partition
  image and copies files with wait states on and off. See "Memory board
  SCSI".

Findings that differ from, or are missing in, the hardware manual:

- Vertical sync goes to VIA **CA2**, not CA1. `vsint.c` clears IFR bit 0 and the
  OS enables `IER` bit 0. CA1 is the printer acknowledge.
- The shift register holds the **bit-reversed** scan code (`kbdriver.c` calls
  `revbyte`). A keyboard reset (PA6 released) is answered with `0xAA`.
- On-board RAM appears twice in its 1 MB slot (19 address lines). The RAM sizing
  code in `as.as` relies on it to detect the absence of a 1 MB expansion.
- Input port: bit 7 is the run/test switch (1 = run), bit 6 sends the console to
  SCC channel A when set and no disk controller is fitted, bits 5 and 4 set the
  RAM disk size. The default is `$B0` (run, video console, 24 KB RAM disk).
  `--dip` changes it.
- 320 mode: the even pixel is the high nibble. 640 mode: leftmost pixel in the
  top two bits. Scan lines of a character row are interleaved in 8 KB banks.

- 68010 at 15 MHz (`--cpu 68010`): the OS detects the processor (it executes
  `MOVE CCR,D0` and catches the illegal instruction on a 68000) and the speed
  (it times a beep). The E clock is the CPU clock divided by 10, so it is
  1.5 MHz at 15 MHz; the OS doubles its timer 1 preload when it sees 15 MHz.
- Sound: the DAC feeds four holding capacitors through a multiplexer
  (`audio.c`). The beep is on the right channel only and plays at about
  1378 Hz on a 68000; on a 68010 the
  start-up beep sounds twice as high, because the OS plays it before it has
  doubled its timer preload for 15 MHz.
- The CPU runs in quarter-scan-line slices and peripheral interrupts are
  sampled at slice ends, which limits interrupt latency to 120 cycles at
  7.5 MHz. A full-line slice capped the 15 MHz beep interrupt rate.
- The beep (and cassette writing) runs on a level 4 interrupt: VIA timer 1
  drives PB7, whose rising edge sets a flip-flop that PA2 low enables and
  PA2 high clears. Without it the OS waits out a timeout and misjudges the
  CPU speed.

- 68010 context switches: the ROM's `enterproc` builds a 68000-style resume
  frame for the scheduler, so on a 68010 the scheduler's stack rises 2 bytes
  per switch until it fails. The emulator patches `enterproc` by default with
  `--cpu 68010` (the boot checksum then reads `$5704D5CB`). Full write-up,
  including the open question of how real 68010 machines survived:
  `docs/68010-scheduler-frame.md`. OS defects found so far are listed in
  `docs/os-defects.md`.
- A bus error raised while taking a bus error is a double bus fault. The CPU
  halts (as on a real 68000) and the emulator stops, exit status 3. In window
  mode the display stays up and F11 resets.

Known limitations:

- On a 68000, Musashi builds a 68010-style stack frame for bus errors. The OS
  probe code restores the stack itself, so this has no effect so far, but a
  bus error handler that reads the frame would see wrong data. The 68010 mode
  uses the correct frame.
- No wait-state or video contention timing. The manual gives one wait state
  for most memory and four with video enabled at 15 MHz, so the emulated
  68010 runs somewhat faster than the real machine. Speed detection is
  unaffected.
- SCC: no modem status interrupts, break, or DPLL; one fixed character time
  (`--baud`).
- VIA: no pulse counting on PB6, no PB7 timer output, CB1/CB2 not modelled
  (the shift register is loaded directly).
- CRTC status register and light pen are not modelled. Interlace (R8), the
  vsync width, the cursor and changing mode or start address part way down a
  frame are not modelled either; the display uses the registers as they are
  when the frame is drawn.
- Audio: multiplexer output 0 is the right channel and output 1 the left (from
  the schematics). Outputs 2 and 3 are the user port outputs AO0 and AO1 and are
  not played. Capacitor decay is ignored. The analogue inputs and the DAC-based
  ADC (joystick and the six inputs) are not modelled; the comparator bit reads
  0.
- Cassette read and the Centronics port are latches only. Nothing reads their
  output.

Next: check the SCSI model against an image of a real drive (open item
2), then the phase 4 items.

## Open items

1. **SCSI boot path (found in `ksrc/ssrom`, ROM V4.5a).** The ROM contains
   only the SSDCC driver (`ssdd_init()` in `mon.c`), which serves `/F0`, `/F1`,
   `/H0` and `/H1`. The driver for the memory board's 5380 (`scsidvr.c`) is a
   memory-resident driver (MRD) that is not in the ROM image (the string "SCSI
   disk code installed" is absent). It is loaded from a file called
   `mrdrivers` on a device the ROM can already read. So a disk on the memory
   board's SCSI cannot be the first boot device with this ROM. The options
   are: (a) emulate the SSDCC, so `/H0` boots through its SCSI port and the
   Z80 ROM in `docs/programmables/SSDCC V2.2`; (b) boot from a floppy image
   (also needs the SSDCC) and load the MRD; (c) supply a small external ROM
   at `$800000` or above (magic `12 B5 06 A7`, called at start + 4) that
   installs the memory board driver; (d) a non-faithful shortcut in the
   emulator. Route (b) is now available: the SSDCC is emulated at the
   command level (see "SSDCC disk controller"), and `/h0` images work through
   it too. Route (b) is built for the memory board: see "Memory board
   SCSI". The user's drive was on the memory board (`/s0`, `/s1`). This is
   inferred from `mon.c`, `scsidvr.c` and the ROM strings; the ROM has not
   been disassembled. The built-in V4.7x has the driver in ROM, so a drive
   on the memory board is also a boot device. Booting from `/s0` alone is
   not tried: the emulator always fits the SSDCC, which reaches the same
   drive as `/h0`.
2. **Disk image format.** Resolved for floppies: the collection's `.raw`
   images are flat files of 1 KB logical blocks in block order (block 0 is
   the root block). A memory board drive image is assumed to be 512-byte sectors
   with the partition table in sector 0 and a file system in each partition
   ("Memory board SCSI"). Confirm against an image of a real drive.
3. **Palette and latch data path.** Resolved for the emulator: the OS writes
   bytes to the even palette addresses and the odd latch addresses
   (`vdriver.c`), so the palette sits on the upper data lane and the latches on
   the lower lane. Not checked against the PAL equations.
4. **Input port bits.** Mostly resolved, see findings. Bits 5 and 4 (RAM disk
   size) and the use of bits 2 and 3 (joystick) are not verified.
5. **ROM mirror.** Unverified. The emulator repeats the 128 KB image across
   `500000` to `5FFFFF` and the OS has not complained.
6. **Z80 / SSDCC card.** No longer required for booting, since the command-level
   SSDCC covers the OS driver. Programs that load code into the Z80, format
   disks or use the card's serial port would need it. It needs a Z80 core, the
   SSDCC ROM (available in `docs/programmables`), a WD1772, the Z80-side 5380
   and a Z8530 for its serial ports. The card hardware, the firmware images
   available (Applix V1.4 and V2.2, Greyham's A.4e) and a phased plan are in
   `docs/ssdcc-emulation.md`, estimated there at 40 to 70 credits.
7. **CRT look.** The `--crt-blur` beam widths and blur were set by eye. Photos
   of a 1616 on its usual monitor would show whether the scan lines should be
   stronger or weaker, and whether the colours were RGB-sharp or softer.
8. **MGR PAL.** The U3 PAL is not dumped. Whether it uses more than MA13 to
   select the 1-bit mode (which would let SSEG's EGA mode run on the same board)
   is not known; SSEG 2.7's CRTC table was not found in its binaries, so it may
   differ from the sw18 source. The emulator models the PAL as clocking each
   palette entry out as two half pixels (bits 3-2, then 1-0), which fits the
   documented palette setting and the user's memory of the board. Still assumed:
   the grey levels for half-pixel values 1 and 2, and that RA2 reaches A15. A
   PAL dump, or a photo of MGR on a real 1616 with another palette, would
   confirm or correct this.
9. **Memory board SCSI details.** Not known from the sources: whether the 5380's
   interrupt line is connected, how long the bus timeout is when a wait state
   access gets no DRQ, and why Adaptec controllers fail with read wait states
   (a086 `/scsi/readme`). An image of a real drive would confirm the partition
   table layout and the sector size; a disk formatted with 256-byte or 1 KB
   sectors would need the driver's `b4` or `b1` option, which the emulated disk
   does not support.
10. **Host serial ports.** Checked only on a pty, which has no modem lines;
    DTR, RTS, DCD, CTS and break need a check on a real port (a loopback
    plug, see "Host serial ports"). Not modelled: receiving a break, and
    parity and framing errors.
11. **Settings panel.** Built (see "Front ends"). The file browser shows file
    names only; the disk library's titles (`index.json`) would need a JSON
    reader in C or a catalogue `disklib.py` writes in a simpler form. Checked
    under Xvfb only, by synthetic clicks and keys; the HiDPI size step (double
    at 1400 pixels high) is a guess, untried on a real high-density screen.
    The browser sets a path setting to the one file chosen, so a `parts:`
    list for a SCSI drive is typed in the field.
12. **Separate SCSI buses.** The SSDCC and the memory board are modelled on
    one cable (`scsi.doc` describes them sharing it). A machine with each
    card on its own cable would need a target list for the SSDCC alone (for
    example `--ssdcc-scsi ID=IMG`); no such machine is known.
13. **LED details.** The drive LEDs follow drive select, which is inferred
    (see "LEDs"); a real drive's LED may light only while it is accessed. The
    command level's 25 ms per block command is nominal. The multiplexer latch
    is cleared at reset (as `bus_reset` models it), which lights LED1 until
    the OS writes the latch; whether the real latch resets is not known. All
    LEDs are red here, as chosen; the manual suggests yellow for LED1 and
    green for LED2, and a red part for the card's LED.
