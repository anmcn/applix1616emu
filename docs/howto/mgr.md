# HOWTO: MGR

MGR is the Bellcore window system (1988), ported to the 1616 by Andrew Morton
in 1989. It draws a 960 x 512 one-bit screen with overlapping windows, each
running a 1616/OS shell. The library disks are a082 (boot disk: MGR, demos,
fonts, icons), a081 (support disk: manual pages, libraries, the screen set-up
sources) and a087 (source, disk 1 of 6). b154 and b156 are copies of the boot
disk and b155 of the support disk. With the steps below MGR starts from the
a082 floppy image unchanged, opens its two shell windows and runs its demos,
on both V4.7x and V4.5a. Background is in `docs/software-notes.md`, "MGR",
and `docs/emulator-design.md`, "Video modes and CRTC".

## What MGR needs

- **64 KB of video RAM.** MGR checks the setting and otherwise stops with
  "Incorrect video RAM space setting in MRDRIVERS: fix & reboot". The setting
  comes from `mrdrivers` on the boot device. a082 has one at its root (with
  no drivers in it), so booting from the a082 floppy gives "64K video
  memory" on the boot screen.
- **Its assigns.** MGR reads `/usr/lib/environ` and looks for its fonts and
  icons under `/mgr`. `autoexec.shell` in the root of a082 makes these
  assigns relative to the current directory (`assign /mgr .`,
  `assign /usr/lib ./lib`), adds `bin` to the path, sets serial A for the
  mouse and binds function key 8 to the MGR command. Run it from the
  directory that holds MGR.
- **The MGR PAL.** The 960 x 512 mode is the one-bit mode of Revision C
  boards with the MGR PAL at U3. The emulator fits it by default
  (`--no-mgr-pal` removes it). `environ` names the set-up program
  (`MGRSCREENINIT=960b`) and the one that restores the 1616/OS screen on exit
  (`MGRCLEANUP=640`).
- **A mouse for the menus.** MGR reads a three-button Mouse Systems mouse on
  serial A at 1200 baud. `--serial-a mouse` emulates one. The keyboard alone
  is enough to type into the windows.
- **Memory.** It runs with the default 4 MB memory board and on an
  unexpanded 1616 (`--ram-exp 0`) alike.

## Steps

Run from the repository root, with the emulator built (`make`) and the disk
library in `../software/disks` (`docs/howto/disk-library.md`). The scratch
directory is `$M`. Booting writes nothing to the floppy, but work on a copy,
since the library images are read only.

1. Copy the boot disk:

```sh
M=/tmp/mgr
mkdir -p $M
cp ../software/disks/a082-mgr-boot-disk-1.raw $M/f0.img
chmod u+w $M/f0.img
```

2. Start the emulator with the floppy as `/f0` and the mouse on serial A.
   The boot screen shows "Loading /f0/mrdrivers" and "64K video memory":

```sh
./build/emu1616 --fd0 $M/f0.img --serial-a mouse
```

3. At the 1616/OS prompt:

```
cd /f0
autoexec
mgr -F /mgr/font-16/greek.fnt -c
```

   `autoexec` prints "Function key 8 starts mgr"; after it, F8 types the
   third line. `-c` shows the Bellcore copyright screen, which waits for a
   key. Then the windows listed in `/mgr/.mgrc` open: a large shell window on
   the left and a small one on the right. Typing goes to the large one, which
   is the active window.

4. Try the demos in `bin` from a window, for example `hilbert`, `clock`,
   `bounce` or `stringart`. `dir bin` lists them. `ls` is not a 1616/OS
   command, so typing it gives "Cannot execute ls".

A headless check: the screen dump at 90 s shows the two windows, with the
Hilbert curve drawn in the large one. Add `--rom-h rom/1616_U25H.rom
--rom-l rom/1616_U26L.rom` for V4.5a, which gives the same picture.

```sh
./build/emu1616 --headless --fd0 $M/f0.img --seconds 90 --keys-at 8 \
    --keys 'cd /f0\nautoexec\nmgr -F /mgr/font-16/greek.fnt -c\n hilbert\n' \
    --dump-fb $M/mgr.ppm
```

The space after the MGR command answers the copyright screen. Keys typed
ahead wait in the 1616/OS keyboard buffer until MGR reads them.

## Using MGR

From `mgr.doc` on a082, and `mgr.man` on a081:

- **Mouse.** In the window, click to capture the host mouse (the click is
  not passed on). Ctrl+Shift+F10, or the window losing focus, releases it.
  The middle button opens a window's menu and the left button opens the
  system menu. MGR's sensitivity is `MOUSEXSCALE` and `MOUSEYSCALE` in
  `lib/environ` (160 on a082, where 100 is 1:1). For a Microsoft mouse use
  `--serial-a mouse:ms` and set `MICROSOFTMOUSE` in `environ`.
- **Keys.** MGR's "buckey" keys are Alt plus a letter. The 1616 port moves
  Alt+N (new shell window) to Alt+A and Alt+C (start a text cut) to Alt+K.
  Alt+M (upper case) disconnects the mouse and connects it again.
- **Starting directory.** `mcd .` makes new shell windows start in the
  current directory.
- **Menus to try.** `cat tree.out` in a window downloads a set of nested
  menus to it; the middle button then shows them.
- **Leaving MGR.** The left button over the background (outside every
  window) opens the system menu: "new window", "redraw" and "quit". By
  `mgr.man`, "quit" asks for confirmation, and Left-Q (here Alt+Q) also
  quits; `MGRCLEANUP` then puts the 1616/OS screen back. Opening this menu
  was checked through the control socket; choosing "quit" there closed the
  menu without a visible confirmation, so quitting has not been confirmed.

## Running from a hard disk

MGR also runs from a 1616/OS hard disk with the tree under `/h0/mgr`
(`cd /h0/mgr`, `autoexec`, then the same command). The boot device's
`mrdrivers` must then give 64 KB of video RAM: copy a082's `mrdrivers` to
`/h0`, or build one with `buildmrd` (one made by the SSEG installer for its
EGA modes also works). A hard disk image with the boot and support disks can
be built on the host:

```sh
export APPLIX_DISKS=../software/disks
mkdir -p $M/tree/mgr
python3 tools/disklib.py get a081 / $M/tree/mgr
python3 tools/disklib.py get a082 / $M/tree/mgr
cp $M/tree/mgr/mrdrivers $M/tree/mrdrivers
python3 tools/disklib.py mkfs $M/h0.img $M/tree --blocks 8192 --name mgrhd
```

Then boot it and run MGR from `/h0/mgr`. The boot screen shows "Loading
/h0/mrdrivers" and "64K video memory". The image has no boot program, so the
prompt is `/rd>`:

```sh
./build/emu1616 --scsi 0=parts:$M/h0.img --serial-a mouse
```

```
cd /h0/mgr
autoexec
mgr -F /mgr/font-16/greek.fnt -c
```

## Open items

- Only the demos named above were run. The a081 support disk's programs
  (`bin`, `plot`) and the a087 source have not been tried.
- Through the control socket (`tools/emu1616ctl mouse`), MGR moved the
  pointer for moves of up to a few dozen counts per command. A single move of
  700 went only part of the way, and one of 3000 did nothing. The emulator
  splits large moves into packets of 127 counts. Why MGR loses them is not
  known; scripts should move in small steps, as a real mouse does.
- Quitting from the system menu (see "Using MGR") is unconfirmed.
- The joystick option (`JOYSTICK` in `environ`) needs a joystick on the
  1616's analogue inputs, which the emulator does not have.
- The other screen set-ups in a082 `bin` (`640`, `960`, `1440x256`) and the
  sources in a081 `hires_setup` (up to 1440 pixels wide) have not been
  tried as `MGRSCREENINIT`.
