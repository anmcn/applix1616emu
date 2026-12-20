# 1616/OS defects

Defects found in 1616/OS V4.5a (ROM checksum `$5710FFC2`) while building the
emulator, with their place in the source (`ksrc/ssrom`) and a suggested
source-level fix. This list is the starting point if we ever build our own
OS version. Emulator workarounds are noted where they exist; the emulator
does not change the OS otherwise.

Source line numbers refer to `ksrc` as supplied. `ksrc` is believed to be
close to the last release and matches the ROM at every place checked so far.

## D1: `enterproc` builds a 68000 frame on a 68010

- **Where:** `systrap.as`, `_enterproc` (ROM offset `$7C6`). Called from
  `kernel.c` line 489, `proc->sp = enterproc(proc->sp)`.
- **Effect:** the scheduler's resume frame is SR plus the return PC (6
  bytes). On a 68010 every `rte` back to the scheduler pops 8, so the
  scheduler's stack rises 2 bytes per context switch. After about 32
  switches the scheduler's locals are overwritten and the system fails. The
  other frames the kernel builds by hand (new processes, `kernel.c` line 360;
  signal handlers, line 444) already add the 68010 word.
- **Status:** worked around in the emulator, on by default with
  `--cpu 68010`. How real 68010 machines avoided the failure is not known.
  Details: `docs/68010-scheduler-frame.md`.
- **Suggested fix:** build a short 68010 frame when `_is68010` is set:

```
_enterproc:
        tst.b   _is68010
        beq.b   ep000
        subq.l  #2,sp           ; 68010: room for the format word
        move.l  2(sp),(sp)      ; return address down 2 bytes
        clr.w   4(sp)           ; format 0
        move.w  sr,-(sp)
        move.l  8(sp),d0        ; user SP
        bra.b   epsave
ep000:  move.w  sr,-(sp)        ; 68000 frame
        move.l  6(sp),d0        ; user SP
epsave: movem.l d1/d2/d3/d4/d5/d6/d7/a0/a1/a2/a3/a4/a5/a6,-(sp)
        move.l  sp,_syssp
        move.l  d0,sp
        movem.l (sp)+,d0/d1/d2/d3/d4/d5/d6/d7/a0/a1/a2/a3/a4/a5/a6
        rte
```

`tst.b` only reads the flags, so it does not disturb the SR value that is
pushed afterwards except for the condition codes, which the scheduler does
not depend on across the call.

## D2: the exception handler writes to `$100000`

- **Where:** `mon.c`, `cexception()`, the unindented line
  `movmem(EXCEPTION_DATA, 0x100000, sizeof(*EXCEPTION_DATA));` after the
  exception report is built.
- **Effect:** on a machine without expansion RAM nothing answers at
  `$100000`. The handler takes a second bus error while handling the first,
  and the CPU halts instead of printing "Exception: ..." and restarting. On
  machines with expansion RAM it overwrites whatever is at `$100000`. It
  looks like leftover debugging.
- **Status:** not worked around. In the emulator a halted CPU stops headless
  runs with exit status 3; in window mode F11 resets.
- **Suggested fix:** remove the line, or guard it with a check that RAM
  exists at the target.

## D3 (cosmetic): the start-up beep is an octave high at 15 MHz

- **Where:** `mon.c` lines 503-508. The OS plays the beep to time the CPU
  speed, assuming 7.5 MHz while it plays.
- **Effect:** at 15 MHz the E clock is twice as fast, so the start-up beep
  plays at about 2756 Hz instead of 1378 Hz. Later beeps use the doubled
  timer preload and sound right.
- **Status:** emulated as is.
- **Suggested fix:** none needed; it is how the speed test works.

## D4: `blockdev` truncates block counts of 65,536 and more

- **Where:** `blockdev.c` V3.0 (`doformat()`, b007 `/tools` in the disk
  library); the A01 build behaves the same. Not in the ROM.
- **Effect:** "Number of blocks on device?" is read into an `int` and stored
  in the root block's 16-bit `nblocks` with no range check. 65,536 becomes 0,
  and the disk then gives "Directory error: Invalid block"; 102,400 becomes
  36,864 and the disk works at that size. See
  `docs/ssdcc-hard-disk.md`, "Size limits".
- **Status:** a property of the program; nothing to emulate.
- **Suggested fix:** reject counts above the partition's limit (D5), or
  65,528 at most.

## D5: no check against the ROM's fixed hard disk bitmap buffers

- **Where:** `oldssdddvr.c` `ssdd_init()` installs `/h0` and `/h1` with
  bitmap buffers of `HD0SIZE` (5 KB) and `HD1SIZE` (2 KB) from `reloc.h`;
  `blockio.c` `newdisk()` reads the bitmap into the buffer without comparing
  its size.
- **Effect:** a `/h0` partition over 40,960 blocks (40 MB) overwrites `/h1`'s
  bitmap; a `/h1` partition over 16,384 blocks (16 MB) overwrites the
  character driver table that follows the buffers. Nothing is reported.
- **Status:** emulated as is. The emulator warns when a `--hd0` or `--hd1`
  image is larger than its partition's limit.
- **Suggested fix:** in `newdisk()`, refuse a root block whose bitmap does
  not fit the driver's buffer, or size the buffers from the root blocks at
  start-up as the later `ssdddvr.c` does.

## Open items

- Each new defect should get an entry here, with the source location, what a
  user sees, the emulator status, and a suggested fix.
- D1's suggested fix is untested: it needs an OS build from `ksrc`, which
  needs the Hitech C toolchain or a replacement. Not yet investigated.
