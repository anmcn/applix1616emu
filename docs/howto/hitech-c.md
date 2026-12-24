# HOWTO: compile with the original Hi-Tech C

Applix shipped Hi-Tech C (the compiler for 1616/OS) on a distribution disk. The
preserved disk runs unchanged in the emulator, so a C source file can be
compiled by the compiler of the time. The usual way to build for the 1616 is the
host's cross compiler, set up in the
[applix1616gcc](https://github.com/anmcn/applix1616gcc) repository, checked out
beside this one as `gcc1616` (`tools/gcc1616`). Use Hi-Tech C to build old
sources as they were written, or to see whether a failure of a gcc build comes
from the compiler: build the same source both ways and compare.

`tools/hitech.sh` does the whole job from the host: it boots the compiler disk
in the emulator, compiles your files on a floppy, and gives you the `.xrel`.

## What you need

- The emulator, built (`make`).
- The disk library ([disk-library.md](disk-library.md)), with disk **b150**
  ("C Compiler (Hitech C 3.09)" in the MSPP titles; the compiler prints
  "V4.00"). The library is found through `APPLIX_DISKS`, or
  `software/disks` beside or in the repository.
- Python 3.

## Compile

```
tools/hitech.sh hello.c
```

The compiler's messages are printed, and `hello.xrel` is written next to where
you ran the command (`-o FILE` names it). A program that fails to compile
gives exit status 1 and no `.xrel`; a set-up problem gives 2.

```
tools/hitech.sh -o /tmp/hi.xrel -r "a b" hi.c
```

`-r ARGS` also runs the program once it is built, with those arguments, and
prints what it writes to standard output. It takes a few seconds. Other
options:

- `-I DIR` copies the `.c` and `.h` files of DIR as well. Every `.c` and `.h`
  file beside the first source is copied anyway, so local `#include "x.h"`
  and extra `.c` files work. They go to the root of one 800 KB floppy, with
  names in upper case (1616/OS ignores case).
- Further source files after the first are compiled and linked with it.
- `--` ends the options: what follows goes to `relcc` (for example
  `-- -DDEBUG -O`).
- `TIMEOUT=SECONDS` bounds the run (default 1500). `EMU=PATH` picks another
  emulator build.

The result is an ordinary relocatable program. Copy it to a disk image with
`disklib.py mkfs`, or to a hard disk image with the host tools, and run it by
name without `.xrel`. Do not call a program `test`: the shell has a command of
that name.

## What the script does

It copies b150 and the sources to scratch images (the library stays
unchanged), boots the emulator headless with the compiler disk as `/f0` and the
sources as `/f1`, and types:

```
assign /temp /f1
cd /f1
relcc -v hello.c }sa:
echo DONE >sa:
```

The marker tells the script the compiler has finished; it then reads
`hello.xrel` from the second floppy with `disklib.py get`. The emulator runs
faster than real time, so a small program takes a few seconds.

- `relcc` is Applix's version of the compiler driver. It runs the passes
  named in its output: `cpp`, `p1` (parser), `cg68k` (code generator),
  `as68k`, then `link` with `/hitech/crtapp.obj` and `/hitech/libc.lib`, and
  `objtohex`, which writes the relocatable file.
- `/temp` is where the passes put their files. The disk's own
  `AUTOEXEC.SHELL` assigns it to `/rd`, but the default RAM disk holds 24 KB,
  and a 6 KB source overflows it ("close error (disk space?)", then "Can't
  open /temp/ctmp2..."). `b150/mrdrivers` fixes the size, so `--dip` does not
  help. The script assigns `/temp` to the source floppy instead.
- The compiler's messages go to standard error (`}`), here the serial channel
  A file. `}sa:` is the redirection used by the other tests.
- `/hitech` (the libraries, start-up code and `/hitech/include`) is assigned
  to `/f0` by the disk's own `AUTOEXEC.SHELL`.

## Doing it by hand

Boot the emulator with b150 (a writable copy) as `/f0`:

```
build/emu1616 --fd0 b150.raw --fd1 src.raw
```

The disk's `DEMO.SHELL` shows the commands. Compile with `relcc -v test.c` after
`assign /temp /f1` and `cd /f1` as above. `README` and `APPLIXMODS/readme` on
the disk explain `relcc`; `HITECH.DOC` on b003 lists Andrew Morton's changes to
the libraries.

## Things to know

- The compiler is K&R C (1988). It warns "declared implicit int" for calls
  with no declaration, as in the example below, and builds anyway.
- `printf` from the library writes straight to the screen and ignores `>`
  redirection. Programs that use `PRINTF` from `<syscalls.h>` (the
  1616/OS system calls in upper case) write to the redirected standard
  output, which is what `-r` captures. Do not mix the library's file
  descriptors with the system's own (the disk's readme says why).
- The compiler passes need a lot of memory. If a large source crashes in
  the assembler pass, `HITECH.DOC` suggests a smaller RAM disk and stack.
  Not seen with the programs tried here.
- `sbrk()` does not work in a relocatable program; use `malloc()`.
- Dates in the output file are those of the emulated clock.

## Tried

- `test.c` (the disk's `printf` example): 4266 bytes, prints its message.
- A program using `PRINTF` with arguments: `-r "a b"` printed the right count.
- a083's `/SOURCE/SSTOOLS/FIND.C` (6132 bytes, the source of the
  `find.xrel` on Utilities Disk 1): builds to 7174 bytes. On a copy of a
  hard disk, `find . hitech` from the root of `/s0` prints `D ./hitech`. The
  `find.xrel` on that disk crashes at the same command, so the failure was
  in how that binary was built.

## Open items

- Whether the compiler's C library can be rebuilt from the sources on b150
  (`SOURCES/*.HUF` are Huffman-packed with the disk's own `dehuff`).
- Whether Hi-Tech C 4.0, offered by Applix by post in 1988, survives on any
  disk (`HITECH.DOC` on b003). The b150 compiler prints 4.00.
- A build for hard disk work: the compiler on `/h0`, so that `/temp` can be
  large and the script is unnecessary.
