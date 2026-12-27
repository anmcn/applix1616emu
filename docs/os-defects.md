# 1616/OS defects

Defects found in 1616/OS while building the emulator and the V4.7x rebuild:
in the V4.5a ROM (checksum `$5710FFC2`) and in the V4.7a source as Andrew
Morton published it, with their place in the source and a suggested fix.
Each entry says which versions it affects and its state in V4.7x, the
rebuild built into the emulator (the `os47` repository, whose README lists
every V4.7x change). Emulator workarounds are noted where they exist; the
emulator does not change the OS otherwise.

`ksrc` below is the published V4.7a source (the first commit of `os47`);
line numbers refer to it as published. The V4.5a ROM matches it at every
place checked, except where Andrew's change log (`ssrom/notes`) records a
V4.6a or V4.7a change.

## D1: `enterproc` builds a 68000 frame on a 68010

- **Where:** `systrap.as`, `_enterproc` (ROM offset `$7C6`). Called from
  `kernel.c` line 489, `proc->sp = enterproc(proc->sp)`.
- **Effect:** the scheduler's resume frame is SR plus the return PC (6
  bytes). On a 68010 every `rte` back to the scheduler pops 8, so the
  scheduler's stack rises 2 bytes per context switch. After about 32
  switches the scheduler's locals are overwritten and the system fails. The
  other frames the kernel builds by hand (new processes, `kernel.c` line 360;
  signal handlers, line 444) already add the 68010 word.
- **Versions:** V4.5a and V4.7a.
- **Status:** worked around in the emulator for V4.5a, on by default with
  `--cpu 68010`. How real 68010 machines avoided the failure is not known.
  Details: `docs/68010-scheduler-frame.md`. Fixed in V4.7x with the code
  below; the scheduler's stack stays put across context switches.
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
- **Versions:** V4.5a, V4.7a, and V4.7x (not fixed).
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
- **Versions:** V4.5a, V4.7a and V4.7x.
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
- **Versions:** V4.5a. V4.7a sizes the buffers from the root blocks, which
  removed this defect and introduced D6 and D7.
- **Status:** emulated as is. The emulator warns when the partition it maps
  to `/h0` or `/h1` is larger than that unit's limit.
- **Suggested fix:** in `newdisk()`, refuse a root block whose bitmap does
  not fit the driver's buffer, or size the buffers from the root blocks at
  start-up as the later `ssdddvr.c` does.

## D6: hard disk bitmaps are lost at a warm reset (V4.7a)

- **Where:** `ssdddvr.c` `ssdd_init()`. Since 10 Jan 1993 ("Mahe /h0 and /h1
  bitmap buffers allocated" in `ssrom/notes`, the day before V4.7a was
  created) the `/h0` and `/h1` bitmaps come from `GETMEM(bufsize, 1)`. On a
  warm reset `ssdd_init()` returns early ("Only install once"), but
  `mem_init()` clears the memory manager at every reset, so the drivers keep
  pointing at buffers that are now free memory.
- **Effect:** the next allocations reuse that memory, and the bitmap re-read
  that every reset forces then overwrites them. Booted from a hard disk on
  the SSDCC, the process table was overwritten and the scheduler ran a
  process from address 0: an endless "Exception: Line 1111, process '',
  load = $0, last syscall = 117". Where the reused memory holds something
  less vital, disk writes could allocate blocks from a damaged bitmap.
- **Versions:** V4.7a only. V4.5a keeps the bitmaps in a fixed area between
  the stack and the RAM disk, outside the memory manager (D5). The memory
  board's SCSI driver reinstalls with new buffers at every reset and is not
  affected.
- **Status:** fixed in V4.7x: a warm reset installs the hard disks found at
  the last level 0 reset again, with new buffers. Tested by the emulator's
  "warm reset with hard disks" test.

## D7: a missing hard disk is reported twice at every power-on (V4.7a)

- **Where:** `ssdddvr.c` `ssdd_init()`, which since the same change reads
  each hard disk's root block to size its bitmap, and `mon.c`, which calls
  `ssdd_init()` twice in a level 0 boot (before and after the memory
  manager is set up again).
- **Effect:** without a second drive the boot prints "SCSI ID 1 is not
  responding" (the controller's error text) and "Cannot read root block of
  /h1: Not installed", and then both again.
- **Versions:** V4.7a only; V4.5a reads nothing here and is silent.
- **Status:** fixed in V4.7x: the probe runs with disk messages off and only
  in the first call; the second reinstalls the units found.

## D8: `setdate` cuts a year above 99 to a byte

- **Where:** `inbuilt.c`, `setdate` (case 29), which copies its numbers into
  the 7-byte date array, and `datetime.c` `checkdate()`, which allows 0 to 99.
- **Effect:** `setdate .2080 ...` stores 2080 & `$FF` = 32, which passes the
  check and shows as 1932. (Numbers are hexadecimal unless they start with
  `.`, so `setdate 99 ...` is `$99` and is rejected.)
- **Versions:** V4.5a and V4.7a.
- **Status:** fixed in V4.7x: four-digit years from 1980 to 2079 are stored
  as their last two digits (D9), and other years above 99 are rejected.

## D9: years from 2000 show as 19xx

- **Where:** `datetime.c` `dtformat()`, which shows the two-digit year as
  1900 plus it, for `date`, the reset banner, `dir` and system call 83.
- **Effect:** a Dallas SmartWatch (which keeps two BCD digits) reading 25,
  or `setdate .25 ...`, shows 1925.
- **Versions:** V4.5a and V4.7a.
- **Status:** fixed in V4.7x: 0 to 79 show as 2000 to 2079 and 80 to 99 as
  1980 to 1999; a clock never set still shows 1900. The stored year is
  unchanged, so programs that read the raw date and add 1900 still show
  19xx.

## D10: ^T in the editor calls `fwd_fnw` without its second argument

- **Where:** `seditor.c` `tosedit()`, line 543,
  `delete(fwd_fnw(cur_ptr) - cur_ptr, 0)`. `fwd_fnw(ptr, notedit)` takes two
  arguments and `delete(n)` one, so the `0` is outside the wrong bracket.
- **Effect:** `fwd_fnw` reads `notedit` from whatever word is on the stack.
  When it is not zero, the end-of-buffer test is skipped, and a word search
  at the end of the file can run past the text. Not seen to misbehave: ^T in
  the middle and at the end of a file gave the right text on both V4.5a and
  V4.7x before the fix. The 1993 compiler probably pushed `delete`'s `0`
  before making the inner call, which would leave a zero where `fwd_fnw`
  looks; the V4.5a code has not been checked.
- **Versions:** the V4.7a source; V4.5a probably not affected (above).
- **Status:** fixed in V4.7x: `delete(fwd_fnw(cur_ptr, 0) - cur_ptr)`.
- **Suggested fix:** as in V4.7x.

## D11: Tab completion frees an unset pointer

- **Where:** `leditor.c`, the `CTL('I')` case of the line editor, which
  splits the word at the cursor into a directory and a file name. The third
  test is `else if (!index(dirname, "/"))`: it passes the address of the
  string `"/"` where the character `'/'` was meant, so `index` looks for
  that address's low byte. The last test, `else if (*dirname == 0)`, can
  never be true, as the first branch handles an empty word.
- **Effect:** a word with no `/` that holds that byte, and a word that is
  `/` and a name (`/rd`), take none of the branches. `filename` is left
  unset, and the editor uses it and frees it: "freemem: address 0x3C5C0033
  not a 32 byte multiple" on one machine, a hang here. In V4.7x up to
  1.0.1 the byte is `$70`, `p`, so Tab after `macpic` or `prog` failed and
  after `dir` it did not.
- **Versions:** the V4.7a source. V4.5a did not fail on the same words, as
  its string is elsewhere; its code has not been checked.
- **Status:** fixed in V4.7x: `index(dirname, '/')`, and a word that is `/`
  and a name returns with nothing completed. Test 22 in `tests/run.sh`.
- **Suggested fix:** as in V4.7x.

## Open items

- Each new defect should get an entry here, with the source location, what a
  user sees, the versions it affects, the emulator status, and a suggested
  fix.
- D2 is not fixed in V4.7x.
