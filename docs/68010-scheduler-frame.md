# 68010: the scheduler's resume frame in `enterproc`

Status: worked around in the emulator (on by default with `--cpu 68010`).
The underlying question, how real 68010 machines ran this ROM without
failing, is open.

## Symptom

With `--cpu 68010` and the ROM unpatched (`--no-enterproc-fix`), typing
`help`, `ps` and `date` in turn ends with the CPU halted by a double bus
fault after about 10 emulated seconds. Single commands, idle runs of 120 s
and the same sequence on a 68000 all run cleanly. The failure is the same
on every run.

## Mechanism

The scheduler (`kernel.c`, `scheduler()`) switches to a process with
`proc->sp = enterproc(proc->sp)`. `enterproc` (`systrap.as`, ROM offset
`$7C6`) saves the scheduler's context and resumes the process:

```
_enterproc:
    move.w  sr,-(sp)            ; Stack SR for RTE exit
    move.l  6(sp),d0            ; User SP
    movem.l d1-d7/a0-a6,-(sp)   ; Scheduler regs
    move.l  sp,_syssp
    move.l  d0,sp
    movem.l (sp)+,d0-d7/a0-a6   ; User regs
    rte
```

The frame it leaves on the scheduler's stack, from low to high address:

| Bytes | Content | Pushed by |
|---|---|---|
| 56 | D1-D7, A0-A6 | `movem.l` |
| 2 | SR | `move.w sr,-(sp)` |
| 4 | return PC into the scheduler | `jsr` |
| 4 | the argument, `proc->sp` | the C caller |

Every path back to the scheduler (the VIA tick timeslice switch in
`viaaisr.as`, the switch at system call exit in `systrap.as`, and the one in
`_entry`) loads `_syssp`, pops the 56 bytes of registers and executes `rte`.
On a 68000 that pops 6 bytes. On a 68010 `rte` reads the format/offset word
at `6(SP)`, which here is the upper half of the argument (`$0006` for the
stacks seen; any RAM address gives format 0), and pops 8 bytes. The
scheduler's stack pointer therefore ends 2 bytes higher on every context
switch.

Measured at the instruction after the call (`$509F08`): on a 68000 A7 is
`$06F16C` on all 48 switches of the test sequence; on a 68010 it is
`$06F16E`, `$06F170`, ... rising by 2 each time.

### Why it fails

- `scheduler()` is entered once from `startsched()` and never returns. Its
  frame is 68 bytes (`link a6,#-$28` and seven saved registers). The whole
  function was disassembled: every use of A7 is a push or a matched pop, and
  nothing reloads A7, so the drift is never undone.
- After about 14 switches the pushes reach the scheduler's locals. After
  about 32, the pushed argument (a stack address) overwrites the local that
  holds the next process ID, which is copied to `curpid`. The scheduler then
  reads a process table entry at an address such as `$46BF60` and takes a
  bus error.
- The exception handler (`cexception()`, `mon.c`) saves its report with
  `movmem(EXCEPTION_DATA, 0x100000, ...)`, an unindented line that looks
  like leftover debugging. With no expansion RAM nothing answers at
  `$100000`, so the handler takes a second bus error and the CPU halts. With
  expansion RAM fitted the handler would print "Exception: ..." and warm
  boot (`exceprestart` is set by default), losing every process.

An experiment that subtracted the 2 bytes from A7 after each return to the
scheduler ran the same command sequence cleanly, so the drift is the whole
failure.

## What was ruled out

- **CPU semantics.** The Motorola documentation says a 68010 `rte` with
  format 0 restores 4 words, and an unsupported format raises a format error
  (vector 14). It never pops 6 bytes. Musashi follows this, and so does
  Moira's `readRteFrame68010`, whose comments cite results recorded on a
  real 68010. A CPU cannot tell a software-built frame from one pushed by an
  exception: `rte` reads only memory.
- **3-word frames on a 68010.** The OS itself expects the 4-word frame: the
  line-A system call handler (`__linea`, `systrap.as`) finds the caller's
  arguments 2 bytes further up on a 68010, and system calls work in 68010
  mode.
- **The other frames the kernel fakes.** New processes (`kernel.c` near line
  360) and signal handlers (near line 444) both add the 68010 format word
  ("Extra word for 68010"). `enterproc`'s frame is the only faked frame
  without it.
- **A later OS.** `ksrc` is believed to be close to the last release, and
  its `enterproc` and scheduler call are the same as in this ROM. The
  release notes up to 4.7a do not mention a fix.
- **A memory-resident driver fix.** The scheduler calls `enterproc` with
  `jsr $5007c6.l`, not through the RAM system call table, so a driver could
  not replace it without replacing the scheduler. A scan of the 49 floppy
  images in `software/` found one copy of `enterproc`, inside a complete
  V4.5a image on disk A13 (Ep232 source), byte for byte the same.
- **Expansion RAM and clock speed.** Neither changes the drift.
- **An interrupt race.** The scheduler sets the interrupt mask to level 2
  before calling `enterproc`, so the VIA tick cannot preempt the switch.

## The emulator fix

With `--cpu 68010` the emulator patches its copy of the ROM at load time
(`bus_patch_enterproc()` in `src/bus.c`). The replacement routine is placed
in unused ROM space at offset `$1FE00` (`$51FE00`) and the original entry
becomes `jmp $51fe00`:

```
    subq.l  #2,sp               ; make room for the format word
    move.l  2(sp),(sp)          ; move the return address down 2 bytes
    clr.w   4(sp)               ; format 0, vector offset 0
    move.w  sr,-(sp)
    move.l  8(sp),d0            ; the argument, now 2 bytes further up
    movem.l d1-d7/a0-a6,-(sp)
    move.l  sp,_syssp
    move.l  d0,sp
    movem.l (sp)+,d0-d7/a0-a6
    rte
```

The scheduler's frame is then a proper 68010 short frame (SR, PC, format 0)
and `rte` leaves A7 where the caller expects. With it, A7 at `$509F08` stays
at `$06F16C` on the 68010, the same as on a 68000.

- The patch is applied only if the original 24 bytes and the spare space
  match exactly; otherwise the emulator says so and runs the ROM unchanged.
- The ROM checksum the OS prints at boot changes from `$5710FFC2` to
  `$5704D5CB`. It cannot be kept: the checksum is a word sum, and the spare
  space is all `$FFFF`, so nothing can be raised to balance it.
- `--no-enterproc-fix` runs the ROM unpatched (used by the tests to check
  that the failure still halts cleanly). `--enterproc-fix` applies the patch
  on a 68000 too, where it is harmless.
- The V4.7x ROM rebuilt from the published V4.7a source has the same
  correction in its `enterproc` source, used only on a 68010. The emulator
  does not recognise that code and leaves it unpatched, as intended.

## Open items

1. **How did real 68010 machines survive?** Users ran 1616/OS on 68010s for
   years, multi-user and under load, without this failure. By everything
   above, a 68010 running this code would fail within seconds of the first
   few commands. Something about the real machines is different and is not
   known. Ideas that would settle it:
   - Run a short test program on a real 68010, for example one that builds
     a 6-byte frame and executes `rte`, then reports A7.
   - Find a ROM image, or a disk-loaded OS, from a machine that ran a
     68010, and compare its `enterproc` bytes (`40 e7 20 2f 00 06 48 e7 7f
     fe ...` at ROM offset `$7C6`).
   - Ask user group members who ran 68010s which ROM or OS version they used
     and whether they remember 68010-specific patches.
2. **The `$100000` write in `cexception()`.** A genuine OS bug on machines
   without expansion RAM, independent of the CPU. Not worked around. Listed
   as D2 in `docs/os-defects.md`; this frame problem is D1.
