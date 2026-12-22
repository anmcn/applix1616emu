#!/usr/bin/env python3
"""ZRDOS (CP/M on the SSDCC) disk images: make, list, extract and add files.

Two formats, from the tables in ZRDOS's BIOS (Z80.SYS, docs/ssdcc-emulation.md,
"ZRDOS"):

  ds80  an 80-track floppy (the BIOS's format 4): 80 cylinders, two sides,
        ten 512-byte sectors (IDs 1-10) on each, 819,200 bytes in cylinder,
        side, sector order, as the emulator's .ds80 images. CP/M track t is
        cylinder t / 2, side t % 2; the BIOS skews sectors in software
        (2, 5, 8, 1, 4, 7, 10, 3, 6, 9). 2 KB blocks, 256 directory
        entries, two reserved tracks.
  ram   the RAM drive C: that 68K.SYS serves from /RD/ZRDOS.RAM (format 6):
        three reserved tracks of 16 records, 1 KB blocks, 64 directory
        entries, as many blocks as the file holds.

The format comes from the name (.ds80, else ram), or from --format.

  cpmdisk.py new IMAGE [--format F] [--kb N]   blank image (ram: N KB, default 72)
  cpmdisk.py ls IMAGE                          list files (user 0 only shown as NAME)
  cpmdisk.py get IMAGE NAME [OUT]              copy a file out
  cpmdisk.py put IMAGE FILE [NAME]             add a file (user 0); replaces one of that name

A new ram image has no system tracks, so ZRDOS cannot cold boot from it; copy
sw11's ZRDOS.RAM and add files to that instead. Python 3 standard library only.
"""
import argparse
import os
import sys

FORMATS = {
    'ds80': dict(block=2048, dirents=256, track=5120, reserved=2, skew=[2, 5, 8, 1, 4, 7, 10, 3, 6, 9], sector=512),
    'ram': dict(block=1024, dirents=64, track=2048, reserved=3, skew=None, sector=128),
}


class Disk:
    def __init__(self, path, fmt=None):
        self.path = path
        self.fmt = fmt or ('ds80' if path.lower().endswith('.ds80') else 'ram')
        self.f = FORMATS[self.fmt]
        self.img = bytearray(open(path, 'rb').read())
        f = self.f
        self.ntracks = len(self.img) // f['track']
        self.nblocks = (self.ntracks - f['reserved']) * f['track'] // f['block']
        if self.fmt == 'ram' and self.nblocks > 256:
            # the BIOS then uses 2 KB blocks (its code at E5D2); not handled here
            sys.exit(f'cpmdisk: {path}: RAM drives over 256 KB are not supported')
        self.wide = self.nblocks > 256  # 16-bit block numbers, 8 per entry
        self.dirblocks = f['dirents'] * 32 // f['block']

    def _off(self, pos):
        """Image offset of data-area byte pos (after the reserved tracks)."""
        f = self.f
        t, p = divmod(pos, f['track'])
        t += f['reserved']
        if f['skew']:
            k, r = divmod(p, f['sector'])
            p = (f['skew'][k] - 1) * f['sector'] + r
        return t * f['track'] + p

    def read(self, pos, n):
        out = bytearray()
        while n > 0:
            s = self.f['sector']
            take = min(n, s - pos % s)
            o = self._off(pos)
            out += self.img[o:o + take]
            pos, n = pos + take, n - take
        return bytes(out)

    def write(self, pos, data):
        i = 0
        while i < len(data):
            s = self.f['sector']
            take = min(len(data) - i, s - pos % s)
            o = self._off(pos)
            self.img[o:o + take] = data[i:i + take]
            pos, i = pos + take, i + take

    def entries(self):
        d = self.read(0, self.f['dirents'] * 32)
        return [d[i * 32:i * 32 + 32] for i in range(self.f['dirents'])]

    def blocks_of(self, e):
        if self.wide:
            return [e[16 + 2 * k] | e[17 + 2 * k] << 8 for k in range(8)]
        return list(e[16:32])

    @staticmethod
    def name_of(e):
        n = bytes(x & 0x7F for x in e[1:9]).decode('latin1').rstrip()
        x = bytes(x & 0x7F for x in e[9:12]).decode('latin1').rstrip()
        return n + ('.' + x if x else '')

    def files(self):
        out = {}
        for i, e in enumerate(self.entries()):
            if e[0] > 15:  # E5 = free; 16-31 are not files
                continue
            key = (e[0], self.name_of(e))
            out.setdefault(key, []).append((e[12] + 32 * e[14], e[15], self.blocks_of(e), i))
        for v in out.values():
            v.sort()
        return out

    def extent_bytes(self):
        return (8 if self.wide else 16) * self.f['block']

    def size(self, exts):
        return (len(exts) - 1) * self.extent_bytes() + exts[-1][1] * 128

    def data(self, exts):
        b = self.f['block']
        raw = b''.join(self.read(n * b, b) for _, _, bl, _ in exts for n in bl if n)
        return raw[:self.size(exts)]

    def save(self):
        with open(self.path, 'wb') as fh:
            fh.write(self.img)


def cpm_name(name):
    base, _, ext = os.path.basename(name).upper().partition('.')
    if not base or len(base) > 8 or len(ext) > 3 or any(c in base + ext for c in ' <>.,;:=?*[]'):
        sys.exit(f'cpmdisk: {name!r} is not a CP/M name (8.3, no wildcards)')
    return base.ljust(8).encode() + ext.ljust(3).encode()


def cmd_new(a):
    if os.path.exists(a.image):
        sys.exit(f'cpmdisk: {a.image} exists; not overwritten')
    fmt = a.format or ('ds80' if a.image.lower().endswith('.ds80') else 'ram')
    size = 819200 if fmt == 'ds80' else a.kb * 1024
    with open(a.image, 'wb') as fh:
        fh.write(b'\xe5' * size)


def cmd_ls(a):
    d = Disk(a.image, a.format)
    free = d.nblocks - d.dirblocks - sum(1 for v in d.files().values() for x in v for n in x[2] if n)
    for (user, name), exts in sorted(d.files().items()):
        print(f'{name if user == 0 else f"{user}:{name}"}\t{d.size(exts)}')
    print(f'{free * d.f["block"] // 1024} KB free', file=sys.stderr)


def cmd_get(a):
    d = Disk(a.image, a.format)
    want = cpm_name(a.name)
    for (user, name), exts in d.files().items():
        if user == 0 and cpm_name(name) == want:
            out = a.out or name
            with open(out, 'wb') as fh:
                fh.write(d.data(exts))
            return
    sys.exit(f'cpmdisk: {a.name} not found')


def cmd_put(a):
    d = Disk(a.image, a.format)
    name = cpm_name(a.name or a.file)
    data = open(a.file, 'rb').read()
    data += b'\x1a' * (-len(data) % 128)  # whole records
    files = d.files()
    ents = d.entries()
    for (user, n), exts in files.items():  # replace a file of that name
        if user == 0 and cpm_name(n) == name:
            for x in exts:
                ents[x[3]] = b'\xe5' + ents[x[3]][1:]
    used = {n for e in ents if e[0] <= 15 for n in d.blocks_of(e) if n}
    free_blocks = [n for n in range(d.dirblocks, d.nblocks) if n not in used]
    free_ents = [i for i, e in enumerate(ents) if e[0] == 0xE5]
    bs, per = d.f['block'], 8 if d.wide else 16
    nblk = -(-len(data) // bs)
    next_ = -(-max(nblk, 1) // per)
    if nblk > len(free_blocks):
        sys.exit(f'cpmdisk: no room for {a.file} ({nblk} blocks, {len(free_blocks)} free)')
    if next_ > len(free_ents):
        sys.exit('cpmdisk: directory full')
    blocks = free_blocks[:nblk]
    for k, n in enumerate(blocks):
        chunk = data[k * bs:(k + 1) * bs]
        d.write(n * bs, chunk + b'\xe5' * (bs - len(chunk)))
    recs = len(data) // 128
    for x in range(next_):
        mine = blocks[x * per:(x + 1) * per]
        rc = min(recs - x * per * bs // 128, 128)
        if d.wide:
            al = b''.join(n.to_bytes(2, 'little') for n in mine).ljust(16, b'\0')
        else:
            al = bytes(mine).ljust(16, b'\0')
        ents[free_ents[x]] = bytes([0]) + name + bytes([x % 32, 0, x // 32, rc]) + al
    d.write(0, b''.join(ents))
    d.save()


def main():
    p = argparse.ArgumentParser(description='ZRDOS (CP/M) disk images', epilog='See the module docstring.')
    sub = p.add_subparsers(dest='cmd', required=True)
    for name, fn, args in (('new', cmd_new, ['image']), ('ls', cmd_ls, ['image']),
                           ('get', cmd_get, ['image', 'name', 'out?']), ('put', cmd_put, ['image', 'file', 'name?'])):
        s = sub.add_parser(name)
        for x in args:
            s.add_argument(x.rstrip('?'), nargs='?' if x.endswith('?') else None)
        s.add_argument('--format', choices=FORMATS)
        if name == 'new':
            s.add_argument('--kb', type=int, default=72)
        s.set_defaults(fn=fn)
    a = p.parse_args()
    a.fn(a)


if __name__ == '__main__':
    main()
