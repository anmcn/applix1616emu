# The built-in ROM

These files are the ROM built into the emulator: 1616/OS V4.7x, rebuilt with
gcc 13.2 for m68k-elf (built by applix1616gcc's `tools/build-toolchain.sh`)
from the V4.7a source that Andrew Morton published, with the bracket
repair, the build fixes and the V4.7x changes described in the README of the
1616/OS rebuild (the `os47` repository). The emulator runs it unless
`--rom-h` and `--rom-l` name other files. The two files are the byte lanes
of the 128 KB image, as the board's two 64 KB EPROMs hold them:

| File | Socket | Addresses | SHA-256 |
|---|---|---|---|
| `1616_U25H.rom` | U25 | even (D8-D15) | `0ea42a0f85d8d2cecfe145409596db77429c662ea570b63a4f74deef0d799fda` |
| `1616_U26L.rom` | U26 | odd (D0-D7) | `400dbc90ab34588b9bd0d5c18171eaebb7442ef13a377e85e718a9214cd9ad8c` |

To replace them with a new build, run `tools/build.sh` in the 1616/OS tree,
then `tools/update-rom.sh` here (it copies the build from `../os47` and
prints the sums for this table), and `make`.

Andrew Morton agreed on 20 December 2026 to the 1616 ROMs being built into
the emulator and published with it.

## Other ROMs

The 1991 V4.5a ROM is not included. It is the reference for the tests
(`tests/rom-v4.5a.sha256` identifies it): put its halves in `rom/` as
`1616_U25H.rom` and `1616_U26L.rom` (`rom/` may be a symlink; git ignores
it) for `make test` to run the suite on it as well, or run it with
`--rom-h` and `--rom-l`.
