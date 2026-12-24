# The host bridge

The bridge copies files in and out of a running 1616/OS and runs commands there,
from the host, while the emulated machine keeps running. It is emulator-only,
and off unless the emulator is started with `--bridge`.

It has three parts:

- A device in the emulator at `$FFD000` (`src/bridge.c`), present only with
  `--bridge`.
- A memory resident driver in the guest, `bridge.mrd`, built in the
  [applix1616gcc](https://github.com/anmcn/applix1616gcc) repository, checked
  out beside this one as `gcc1616` (`mrd/bridge.c`). It goes into a disk's
  `/mrdrivers` once, with `disklib.py mrd add`.
- Control socket commands `file` and `run` (`tools/emu1616ctl`).

## Use

Put the driver on the disk the machine boots from, once. Stop the emulator
first:

```
../gcc1616/tools/gcc1616 --mrd -o bridge.mrd ../gcc1616/mrd/bridge.c ../gcc1616/mrd/bridge_asm.s
python3 tools/disklib.py mrd add hdd.img@0 bridge.mrd
```

`mrd add` appends the driver to `/mrdrivers` and keeps the original as
`/mrdrivers.orig` (once). If the same or a newer bridge driver is already there,
it changes nothing, so it is safe in a script. `mrd list` shows the drivers;
`mrd remove IMAGE bridge` takes it out again. `tools/mksysdisk.sh --bridge
bridge.mrd OUTDIR` builds a system disk with it.

Then start the emulator with the bridge and a control socket, and use it:

```
build/emu1616 --bridge --scsi 0=hdd.img --control /tmp/1616.sock
export EMU1616_CONTROL=/tmp/1616.sock
tools/emu1616ctl status                       # "bridge: on, agent running"
tools/emu1616ctl file put hello.xrel /s0/bin/hello.xrel
tools/emu1616ctl file get /s0/src/find.c find.c
tools/emu1616ctl file ls /s0/bin
tools/emu1616ctl file mkdir /s0/new
tools/emu1616ctl file rm /s0/new/old.txt
tools/emu1616ctl run "hello one two"
```

Each command waits for the guest and prints the result, up to
`$EMU1616_TIMEOUT` seconds (600). The exit status is 0 on success and 1 when
the guest reports an error; the message gives the OS's error text and code
(for example `error: No such file or directory (code -17)`).

- `file put` replaces a file of the same name. `file get` writes the host file
  only when the copy is complete.
- `file ls` prints one line per entry: `d` or `-`, the size (blocks for a
  directory, bytes for a file) and the name.
- `file rm` removes a file. `file mkdir` makes a directory of 4 blocks.
- `run` passes the line to the shell, as if typed, with standard output and
  error sent to the host, and prints what the command wrote. A command that
  exits with a non-zero status adds `[exit status N]`. Output a program writes
  straight to the screen, as the Hi-Tech C library's `printf` does, or draws,
  is not captured.

Requests are served one at a time in the order they arrive. Because the guest
does the work through its own system calls, the OS's copies of the bitmap and
directories stay correct, and these commands are safe while the machine runs.
`disklib.py put` is the offline alternative, for an image the emulator is not
running.

## How it works

At boot the OS calls every driver in `/mrdrivers` with `MRD_SCHEDULER` once the
scheduler has started (`ssrom/kernel.c`, `crankup`). The bridge driver then
tests `$FFD000` for a bus error (the ROM's `berrtest` method). Without
`--bridge` the address is unmapped, the test fails, and the driver does nothing,
so the same disk works on a machine without the device. With it, the driver
starts a background process (`SCHEDPREP`, asynchronous, 8 KB stack), the
"agent".

The agent asks the device for work every 5 ticks (`SLEEP`) and serves one
request with the calls a program would use: `OPEN` and `CREAT`, `READ`,
`WRITE`, `CLOSE`, `RDALLDIR`, `UNLINK`, `MKDIR`, and `EXEC` for `run`. For
`run` it installs a character device `bg:` and runs `COMMAND >bg: }bg:`; the
device's output goes to the host. The OS finds a device by name only if it has
an input half (`chario.c`, `find_driver`), so `bg:` has one that never has a
character.

The device has one register, at `$FFD000`-`$FFD003`. Reading it gives `BRG` and
the protocol version. Writing a guest address to it makes a call: the address
is of a block of five longs, `op`, `a1`, `a2`, `a3`, `ret`, and the call happens
when the last byte is written, so the result is in `ret` before the CPU runs
the next instruction.

| op | Call | Arguments | Result |
|---|---|---|---|
| 0 | PING | | protocol version |
| 1 | POLL | a1 buffer, a2 size (at least 1024) | 1 and the request in the buffer, or 0 |
| 2 | READ | a1 buffer, a2 size | bytes of the request's input (put); 0 at the end |
| 3 | WRITE | a1 buffer, a2 length | the bytes are added to the request's output |
| 4 | DONE | a1 status (0, or an OS error code), a2 message or 0 | the request ends; its client gets the reply |

A request in the POLL buffer: `+0` kind (1 put, 2 get, 3 ls, 4 rm, 5 mkdir,
6 run), `+4` id, `+8` input size, `+12` flags, `+16` the guest path (256
bytes), `+272` the command for `run` (512 bytes).

The device reads and writes guest RAM directly, so a buffer must be in RAM.
The control socket keeps a client's connection open until its request is done;
a client that goes away while waiting has its request dropped (one that has
started finishes unseen).

## Limits

- A `put` is at most 64 MB, held in host memory until the guest has it.
- Paths and commands are 255 and 511 characters at most.
- One request at a time; at most 8 waiting.
- The agent runs at the scheduler's normal priority. A program that locks the
  scheduler (`LOCKIN`) holds up the bridge until it lets go.

## Open items

- `run` captures only standard output and error. Commands that read input get
  an error from `bg:`; there is no way to type to them through the bridge.
- A `get` of a directory, and recursive `put`, are not done: use `run` with
  the OS's `copy`, or `disklib.py put` offline.
- The agent polls. A device interrupt would wake it at once, but the OS's
  interrupt routing for a new device has not been looked at.
