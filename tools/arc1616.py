#!/usr/bin/env python3
"""Convert a 1616 ARC archive to standard ARC, for nomarch or arc.

The 1616 port of ARC (used for the Minix sources on b067 and b068) writes the
member header as a 68000 C struct: the 13-byte name is followed by 2 pad bytes
before the little-endian sizes, date, time and CRC. Removing them gives a
standard archive.

  arc1616.py IN.ARC OUT.ARC
  nomarch OUT.ARC              (in the directory to unpack into)
"""
import struct
import sys


def convert(d):
    out, i = bytearray(), 0
    while i < len(d) and d[i] == 0x1A and d[i + 1] != 0:
        method = d[i + 1]
        old = method == 1  # method 1 headers have no original-size field
        hlen = 27 if old else 31
        rest = d[i + 17:i + hlen]
        (csize,) = struct.unpack("<I", rest[:4])
        out += d[i:i + 15] + rest + d[i + hlen:i + hlen + csize]
        i += hlen + csize
    if i < len(d) and d[i] != 0x1A:
        raise ValueError(f"no ARC header at offset {i}")
    return bytes(out + b"\x1a\x00")


def main(argv):
    if len(argv) != 3:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    with open(argv[1], "rb") as f:
        data = convert(f.read())
    with open(argv[2], "wb") as f:
        f.write(data)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
