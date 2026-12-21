#!/usr/bin/env python3
"""Print the SHA-256 of a binary PPM screen dump (--dump-fb), optionally of
its pixel rows from FROM_ROW down only, so a screen can be compared with
another ROM's while the banner at the top differs.
usage: screen_hash.py FILE.ppm [FROM_ROW]"""
import hashlib
import sys


def rows_from(path, first):
    data = open(path, "rb").read()
    fields, pos = [], 0
    while len(fields) < 4:          # magic, width, height, maxval
        while data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b"#":
            pos = data.index(b"\n", pos)
            continue
        end = pos
        while not data[end:end + 1].isspace():
            end += 1
        fields.append(data[pos:end])
        pos = end
    if fields[0] != b"P6" or int(fields[3]) > 255:
        sys.exit("%s: not an 8-bit binary PPM" % path)
    width, height = int(fields[1]), int(fields[2])
    pixels = data[pos + 1:]
    if not 0 <= first < height:
        sys.exit("%s: row %d outside 0 to %d" % (path, first, height - 1))
    return pixels[first * width * 3:height * width * 3]


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    first = int(sys.argv[2]) if len(sys.argv) == 3 else 0
    print(hashlib.sha256(rows_from(sys.argv[1], first)).hexdigest())
