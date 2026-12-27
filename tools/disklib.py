#!/usr/bin/env python3
"""Applix 1616 disk image library and file system reader.

Builds a library of read-only 1616/OS disk images from archives of zipped raw
images, and lists, searches and extracts files from images without running the
emulator. Python 3 standard library only.

Run disklib.py with no arguments for the list of commands.


IMAGES
======

IMAGE is a library ID (a01, b004, sw12), a .raw file, or a .zip holding one.
IMAGE@N is partition N of a whole-drive SCSI image (the memory board's /sN).
The library is DIR, else $APPLIX_DISKS, else software/disks under the
repository. ls, get, check and find also read Minix V1 file systems (Applix
Minix), recognised by the super block magic.


COMMANDS
========

import
    Unzips every *.zip under SRC that holds a .raw image, checks its md5 file
    if present, and stores it read-only in DIR as ID-title.raw. Titles come
    from index files beside the zips (lines such as "A01<tab>Boot disk"). It
    writes DIR/INDEX.md and DIR/index.json, and keeps existing images.

fsck
    Checks a 1616/OS file system without changing it: the root block, each
    directory (entries, names, block ranges), each file's block map and blocks,
    and the bitmap against what the files own.
      Errors (exit status 1)   a block outside the disk, claimed twice
                               (cross-linked), owned but marked free in the
                               bitmap, a block map or directory that does not
                               fit, a bad size or name.
      Warnings                 blocks marked used that nothing owns (lost),
                               names that differ only in case, odd root block
                               fields.
    It prints the first 20 messages of each kind; -v prints all. Every
    file's block map block counts as owned, a small or empty file's too (the OS
    keeps one for every file, as fscheck does); an empty file without one is a
    warning, as fscheck offers to remove it.

mrd list|add|remove
    The memory resident drivers in /mrdrivers (a 124-byte header, then each
    driver as a relocatable image; the OS loads it at a level 0 reset).
      - list shows the RAM disk size and each driver's sizes.
      - add appends a driver built with gcc1616 --mrd (it carries a signature),
        unless the same or a newer version is there already, and keeps the
        original as /mrdrivers.orig the first time. Safe to repeat.
      - remove IMAGE NAME takes a driver added this way out again.
    Stop the emulator first, as for put.

put, mkdir, rm
    Change the file system in the image in place: put copies host files (or whole
    directories) in, mkdir makes directories, rm removes files (-r: directories
    and what they hold). IMAGE must be an image file (IMAGE@N for a partition).
      - put DEST: an existing directory gets the sources inside it; otherwise
        DEST is the new name, in a directory that exists (one source only).
      - -f replaces a file of the same name. Names keep the case given, and are
        matched ignoring case, as the OS does. --load gives a .exec file its
        load address (HEX, or NAME=HEX for one of several).
      - A directory that is full is moved to a run 4 blocks longer.
      - Files are written with a block map and one block number per data block,
        as mkfs does. Everything is checked with fsck before any block is written,
        and nothing is written if the result has an error the image did not
        already have.
      - Stop the emulator first: the OS holds copies of the bitmap and
        directories in memory.

fsck --fix
    Rewrites the bitmap as fscheck's "Write them out" does: it marks the blocks
    the files own and frees used blocks nothing owns, and changes nothing else
    (no file or directory is touched). It frees nothing while there are errors,
    since a directory that did not parse hides its files.
      - IMAGE must be a file (IMAGE@N for a partition).
      - It needs --backup FILE, a copy of the image made first, or --no-backup.
      - Stop the emulator first: the OS holds a copy of the bitmap in memory
        and writes it back.

mkfs
    Builds a 1616/OS file system image of N 1 KB blocks (default 800, a
    floppy) holding the host directory tree DIR; names are upper-cased.
      --boot FILE       puts FILE (at most 1 KB, such as a001 /SYS/BOOTV3) in
                        the boot block, so the OS boots from the disk and runs
                        its autoexec.
      --load PATH=ADDR  records the hex load address of a .exec file (as ls
                        shows it, load=$ADDR), which get does not keep.

mkscsi
    Builds a SCSI drive image with one partition per file system image, and
    the partition table the memory board's driver and hdconfig expect (see
    SCSI DRIVE IMAGES).

mkminix
    Builds a Minix V1 file system from a Minix mkfs prototype file, as Applix
    Minix's mkfs1616 does. Sources under /PREFIX come from host directory DIR,
    relative ones from beside PROTO (names in any case).


FILE SYSTEM
===========

1616/OS V4 (ksrc/include/blkio.h and files.h), 1 KB blocks.

Block 0 is the root block: seven big-endian words (nblocks, OS version, bitmap
start, directory start, directory blocks, removable, boot block), a 32-bit
random number, then the root directory entry.

A directory is a contiguous run of blocks of 64-byte entries. A file's entry
points at a contiguous run of block-map blocks, each holding 512 block numbers.
Small V4.2 files may list their first four blocks in the entry instead; the OS
still allocates their block map block.


SCSI DRIVE IMAGES
=================

Memory board: scsidvr.c and scsiutil.c on the support disks. 512-byte sectors.

Partition table: sector 0 starts with sixteen little-endian longs, the first
sector of partitions 0-15 in bits 0-20 (scsiutil puts LUN + 1 in bits 24-26;
the driver ignores it). The first partition starts at sector 2. A partition
runs to the next larger start; the driver stops at the first start that is
smaller, and skips equal ones. mkscsi zeros the entries after the end marker so
the driver stops there.

hdconfig fields: mkscsi also writes each partition's size, SCSI ID and LUN from
byte 256, and a checksum in byte 1023, so hdconfig and the SSDCC accept the
table.

Each partition holds a 1616/OS file system as above.
"""
import fnmatch
import hashlib
import json
import os
import re
import shutil
import stat
import struct
import sys
import time
import zipfile

BLK = 1024
DIRENT = 64
DIRECTORY, LINK, HASFFB, HIDDEN = 2, 64, 128, 256
V4_2MAGIC = 0xD742
MAXFFSIZE = 4 * BLK
MONTHS = ["???", "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"]
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SECT = 512
NPARTS = 16
DEFAULT_PREFIX = {"shareware": "sw"}


class FsError(Exception):
    pass


# ---- file system ----

class Entry:
    def __init__(self, raw):
        (name, date, self.uid, self.load, self.size, self.statbits, self.bmb, self.magic) = struct.unpack(
            ">32s8sHIiHHH", raw[:56])
        self.ffblocks = struct.unpack(">4H", raw[56:64])
        self.name = name.split(b"\0", 1)[0].decode("latin-1")
        self.date = date

    @property
    def is_dir(self):
        return bool(self.statbits & DIRECTORY)

    def date_text(self):
        # Two-digit year, read as 1616/OS V4.7x does (dtformat): 0 to 79 are
        # 2000 to 2079, 80 to 99 are 1980 to 1999. A date with no valid month
        # was never set (the clock starts at zero) and shows 1900, as is.
        y, mo, d, h, mi, s = self.date[:6]
        year = 2000 + y if 1 <= mo <= 12 and y < 80 else 1900 + y
        return f"{year:04d}-{mo:02d}-{d:02d} {h:02d}:{mi:02d}:{s:02d}"

    def host_time(self):
        """The date as a host time (the 1616 keeps local time), or None if it was never set."""
        y, mo, d, h, mi, s = self.date[:6]
        if not 1 <= mo <= 12 or not 1 <= d <= 31:
            return None
        year = 2000 + y if y < 80 else 1900 + y
        try:
            return time.mktime((year, mo, d, h, mi, s, 0, 0, -1))
        except (OverflowError, ValueError):
            return None

    def attrs(self):
        return "".join(c if self.statbits & b else "-" for c, b in
                       (("d", DIRECTORY), ("l", LINK), ("L", 4), ("h", HIDDEN)))


class Disk:
    def __init__(self, data, name="image"):
        if len(data) < BLK or len(data) % BLK:
            raise FsError(f"{name}: size {len(data)} is not a whole number of 1 KB blocks")
        self.data, self.name = data, name
        (self.nblocks, self.osver, self.bitmapstart, self.dirstart, self.ndirblocks, self.removable,
         self.bootblock, self.special) = struct.unpack(">7HI", data[:18])
        self.root = Entry(data[18:18 + DIRENT])
        if not self.root.is_dir or self.nblocks == 0 or self.nblocks * BLK > len(data):
            raise FsError(f"{name}: no 1616/OS file system (root block not valid)")

    @property
    def volume(self):
        return self.root.name.lstrip("/")

    def block(self, n):
        if not (0 < n < self.nblocks):
            raise FsError(f"block {n} out of range (disk has {self.nblocks})")
        return self.data[n * BLK:(n + 1) * BLK]

    def entries(self, d):
        """The used entries of directory entry d."""
        out = []
        for b in range(d.bmb, d.bmb + d.size):
            blk = self.block(b)
            for i in range(0, BLK, DIRENT):
                if blk[i] != 0:
                    out.append(Entry(blk[i:i + DIRENT]))
        return out

    def blocks_of(self, e):
        n = (e.size + BLK - 1) // BLK
        if n == 0:
            return []
        if e.size <= MAXFFSIZE and e.statbits & HASFFB and e.magic == V4_2MAGIC and e.ffblocks[0] > 7:
            return list(e.ffblocks[:n])
        nmap = (e.size - 1) // (BLK * 512) + 1
        table = b"".join(self.block(e.bmb + i) for i in range(nmap))
        return list(struct.unpack(f">{n}H", table[:2 * n]))

    def read(self, e):
        return b"".join(self.block(b) for b in self.blocks_of(e))[:e.size]

    def lookup(self, path):
        e = self.root
        for part in [p for p in path.split("/") if p]:
            if not e.is_dir:
                raise FsError(f"{path}: {e.name} is not a directory")
            for c in self.entries(e):
                if c.name.lower() == part.lower():
                    e = c
                    break
            else:
                raise FsError(f"{path}: not found")
        return e

    def walk(self, d=None, prefix=""):
        """Yields (path, entry) for everything under directory d."""
        for e in self.entries(d or self.root):
            p = f"{prefix}/{e.name}"
            yield p, e
            if e.is_dir:
                yield from self.walk(e, p)


# ---- library ----

def lib_dir(args):
    return os.path.abspath(args.get("lib") or os.environ.get("APPLIX_DISKS") or os.path.join(REPO, "software", "disks"))


def load_index(lib):
    try:
        with open(os.path.join(lib, "index.json")) as f:
            return json.load(f)
    except FileNotFoundError:
        return {}


def slug(text, limit=40):
    s = re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")
    return s[:limit].rstrip("-") or "untitled"


def read_titles(folder):
    """Number -> title from index files beside the zips (not the directory listings)."""
    titles = {}
    for f in sorted(os.listdir(folder)):
        if not f.endswith(".txt") or "_dir" in f:
            continue
        with open(os.path.join(folder, f), encoding="latin-1") as fh:
            for line in fh:
                m = re.match(r"\s*[A-Za-z]{0,3}(\d+)\t+(.*\S)", line)
                if m:
                    titles.setdefault(int(m.group(1)), m.group(2).strip())
    return titles


def zip_raw(path):
    """(raw name, bytes, md5 text or None) from a zip, or None if it holds no .raw."""
    with zipfile.ZipFile(path) as z:
        raws = [n for n in z.namelist() if n.lower().endswith(".raw")]
        if len(raws) != 1:
            return None
        md5 = [n for n in z.namelist() if os.path.basename(n) == "md5"]
        return raws[0], z.read(raws[0]), z.read(md5[0]).decode("latin-1") if md5 else None


def collection_prefix(folder, overrides):
    base = os.path.basename(os.path.normpath(folder))
    if base in overrides:
        return overrides[base]
    if base.lower() in overrides:
        return overrides[base.lower()]
    m = re.match(r"(?i)collection[_ -]?([a-z0-9]+)$", base)
    return (m.group(1) if m else slug(base, 8).replace("-", "")).lower()


def cmd_import(args):
    lib = lib_dir(args)
    overrides = dict(DEFAULT_PREFIX)
    for p in args["prefix"]:
        k, _, v = p.partition("=")
        overrides[k] = v
    os.makedirs(lib, exist_ok=True)
    index = load_index(lib)
    added = bad = 0
    folders = {}
    for src in args["pos"]:
        for root, _, files in os.walk(src):
            zips = sorted(f for f in files if f.lower().endswith(".zip"))
            if zips:
                folders[root] = zips
    for folder, zips in sorted(folders.items()):
        prefix = collection_prefix(folder, overrides)
        titles = read_titles(folder)
        nums = {}
        for z in zips:
            m = re.search(r"(\d+)\D*\.zip$", z, re.I)
            if m:
                nums[z] = int(m.group(1))
        width = max(2, len(str(max(nums.values(), default=1))))
        for z in zips:
            if z not in nums:
                continue
            ident = f"{prefix}{nums[z]:0{width}d}"
            zpath = os.path.join(folder, z)
            got = zip_raw(zpath)
            if not got:
                print(f"skip {zpath}: not one .raw image", file=sys.stderr)
                continue
            rawname, data, md5text = got
            digest = hashlib.md5(data).hexdigest()
            if md5text and digest not in md5text:
                print(f"BAD  {zpath}: MD5 {digest} does not match its md5 file", file=sys.stderr)
                bad += 1
                continue
            try:
                d = Disk(data, z)
                volume, boot = d.volume, bool(d.bootblock)
                nfiles = damaged = 0
                for _, e in d.walk():
                    if e.is_dir:
                        continue
                    nfiles += 1
                    try:
                        d.read(e)
                    except FsError:
                        damaged += 1
                fs = "ok"
            except FsError as e:
                volume, boot, nfiles, damaged, fs = "", False, 0, 0, str(e)
            title = titles.get(nums[z]) or volume or rawname
            fname = f"{ident}-{slug(title)}.raw"
            dest = os.path.join(lib, fname)
            old = index.get(ident)
            if old and os.path.exists(os.path.join(lib, old["file"])):
                continue  # keep what is there
            with open(dest, "wb") as f:
                f.write(data)
            os.chmod(dest, stat.S_IRUSR | stat.S_IRGRP | stat.S_IROTH)
            index[ident] = {"file": fname, "title": title, "volume": volume, "bootable": boot, "files": nfiles,
                            "damaged": damaged, "md5": digest, "source": os.path.relpath(zpath, lib), "fs": fs}
            added += 1
    with open(os.path.join(lib, "index.json"), "w") as f:
        json.dump(dict(sorted(index.items(), key=lambda kv: sort_key(kv[0]))), f, indent=1)
    write_catalogue(lib, index)
    print(f"{added} images added, {len(index)} in {lib}" + (f", {bad} failed the MD5 check" if bad else ""))
    return 1 if bad else 0


def sort_key(ident):
    m = re.match(r"([a-z]+)(\d+)$", ident)
    return (m.group(1), int(m.group(2))) if m else (ident, 0)


def write_catalogue(lib, index):
    lines = ["# Applix 1616 disk library", "",
             "Generated by `tools/disklib.py import`; do not edit. Images are read only;",
             "use `tools/disklib.py work ID` for a writable copy.", "",
             "| ID | Title | Volume | Boot | Files | Image |", "|---|---|---|---|---|---|"]
    for ident in sorted(index, key=sort_key):
        e = index[ident]
        title = e["title"].replace("|", "/")
        note = "" if e["fs"] == "ok" else " (no file system)"
        if e.get("damaged"):
            note += f" ({e['damaged']} damaged, see `disklib.py check {ident}`)"
        lines.append(f"| {ident} | {title}{note} | {e['volume']} | {'yes' if e['bootable'] else ''} | "
                     f"{e['files']} | {e['file']} |")
    with open(os.path.join(lib, "INDEX.md"), "w") as f:
        f.write("\n".join(lines) + "\n")


def partitions(data):
    """[(n, first byte, end byte)] of a SCSI drive image, by the driver's rules."""
    if len(data) < 2 * SECT:
        raise FsError("too small for a SCSI drive image")
    raw = struct.unpack("<16I", data[:64])
    starts = [v & 0x1FFFFF for v in raw]
    luns = [(v >> 21) & 7 for v in raw]
    total = len(data) // SECT
    out = []
    for i in range(NPARTS):
        nxt = starts[i + 1] if i + 1 < NPARTS else total
        if starts[i] == nxt:
            continue
        if starts[i] > nxt and i + 1 < NPARTS and luns[i] == luns[i + 1]:
            break
        end = min(nxt if nxt > starts[i] else total, total)
        if 0 < starts[i] < end:
            out.append((i, starts[i] * SECT, end * SECT))
    return out


def resolve(spec, args):
    """IMAGE or IMAGE@N argument -> (label, bytes)."""
    m = re.match(r"(.+)@(\d+)$", spec)
    if m and not os.path.exists(spec):
        label, data = resolve(m.group(1), args)
        for n, lo, hi in partitions(data):
            if n == int(m.group(2)):
                return f"{label}@{n}", data[lo:hi - (hi - lo) % BLK]
        raise FsError(f"{label}: no partition {m.group(2)}")
    if os.path.exists(spec):
        if spec.lower().endswith(".zip"):
            got = zip_raw(spec)
            if not got:
                raise FsError(f"{spec}: does not hold one .raw image")
            return spec, got[1]
        with open(spec, "rb") as f:
            return spec, f.read()
    return lib_path(spec, args), open(lib_path(spec, args), "rb").read()


def lib_path(ident, args):
    lib = lib_dir(args)
    index = load_index(lib)
    e = index.get(ident.lower())
    m = re.match(r"([a-z]+)0*(\d+)$", ident.lower())
    if not e and m:  # a1 and a01 mean a001
        for k, v in index.items():
            if sort_key(k) == (m.group(1), int(m.group(2))):
                e = v
    if not e:
        raise FsError(f"{ident}: not a file and not in the library at {lib} (run import?)")
    return os.path.join(lib, e["file"])


def cmd_list(args):
    index = load_index(lib_dir(args))
    if not index:
        raise FsError(f"no library at {lib_dir(args)} (run import)")
    for ident in sorted(index, key=sort_key):
        e = index[ident]
        print(f"{ident:6} {'B' if e['bootable'] else ' '} {e['files']:4}  {e['title']}")
    return 0


def cmd_path(args):
    print(lib_path(args["pos"][0], args))
    return 0


def cmd_work(args):
    src = lib_path(args["pos"][0], args)
    name = args["pos"][1] if len(args["pos"]) > 1 else os.path.basename(src)
    if not name.endswith(".raw"):
        name += ".raw"
    dest = os.path.join(lib_dir(args), "work", name)
    if os.path.exists(dest):
        raise FsError(f"{dest} exists; not overwritten")
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    shutil.copyfile(src, dest)
    os.chmod(dest, stat.S_IRUSR | stat.S_IWUSR | stat.S_IRGRP | stat.S_IROTH)
    print(dest)
    return 0


def fmt(path, e):
    if hasattr(e, "size_text"):
        size = e.size_text()
    else:
        size = f"{e.size} blk" if e.is_dir else str(e.size)
    load = f" load=${e.load:X}" if getattr(e, "load", 0) and not e.is_dir else ""
    return f"{e.attrs()} {size:>9} {e.date_text():19} {path}{'/' if e.is_dir else ''}{load}"


def cmd_ls(args):
    label, data = resolve(args["pos"][0], args)
    d = open_disk(data, label)
    where = args["pos"][1] if len(args["pos"]) > 1 else "/"
    e = d.lookup(where)
    if not e.is_dir:
        print(fmt(where, e))
        return 0
    base = "" if where.strip("/") == "" else "/" + where.strip("/")
    if args["R"]:
        for p, c in d.walk(e, base):
            print(fmt(p, c))
    else:
        for c in d.entries(e):
            print(fmt(f"{base}/{c.name}", c))
    return 0


def cmd_find(args):
    pat = args["pos"][0].lower()
    lib = lib_dir(args)
    index = load_index(lib)
    if not index:
        raise FsError(f"no library at {lib} (run import)")
    for ident in sorted(index, key=sort_key):
        with open(os.path.join(lib, index[ident]["file"]), "rb") as f:
            try:
                d = open_disk(f.read(), ident)
                for p, e in d.walk():
                    if fnmatch.fnmatch(e.name.lower(), pat) or fnmatch.fnmatch(p.lower(), pat):
                        print(f"{ident:6} {fmt(p, e)}")
            except FsError as err:
                print(f"{ident:6} error: {err}", file=sys.stderr)
    return 0


def cmd_get(args):
    label, data = resolve(args["pos"][0], args)
    d = open_disk(data, label)
    path = args["pos"][1]
    e = d.lookup(path)
    out = args["pos"][2] if len(args["pos"]) > 2 else os.path.basename(path.rstrip("/")) or d.volume
    if not e.is_dir:
        if out == "-":
            sys.stdout.buffer.write(d.read(e))
            return 0
        if os.path.isdir(out):
            out = os.path.join(out, e.name)
        save(out, d.read(e))
        set_time(out, e)
        print(out)
        return 0
    dirs = [(out, e)]
    for p, c in d.walk(e):
        dest = os.path.join(out, *p.strip("/").split("/"))
        if c.is_dir:
            os.makedirs(dest, exist_ok=True)
            dirs.append((dest, c))
        else:
            save(dest, d.read(c))
            set_time(dest, c)
    # Directories last, deepest first: writing into one changes its time.
    for dest, c in sorted(dirs, key=lambda x: -x[0].count(os.sep)):
        set_time(dest, c)
    print(out + "/")
    return 0


def set_time(dest, e):
    """Give a file taken off a disk the date it has there, where there is one."""
    t = e.host_time() if hasattr(e, "host_time") else getattr(e, "mtime", None)
    if t is not None:
        os.utime(dest, (t, t))


def save(dest, data):
    if os.path.exists(dest):
        raise FsError(f"{dest} exists; not overwritten")
    os.makedirs(os.path.dirname(os.path.abspath(dest)), exist_ok=True)
    with open(dest, "wb") as f:
        f.write(data)


def cmd_check(args):
    status = 0
    for spec in args["pos"]:
        try:
            label, data = resolve(spec, args)
            d = open_disk(data, label)
            n = 0
            for p, e in d.walk():
                if not e.is_dir:
                    try:
                        d.read(e)
                        n += 1
                    except FsError as err:
                        print(f"{spec}: {p}: {err}")
                        status = 1
            print(f"{spec}: {n} files read, volume {d.volume}")
        except (FsError, OSError) as err:
            print(f"{spec}: {err}")
            status = 1
    return status


def ranges(blocks, limit=None):
    """Block numbers as "3-5, 9"; with a limit, the first few and "..."."""
    out, start, prev = [], None, None
    for b in sorted(blocks):
        if start is None:
            start = prev = b
        elif b == prev + 1:
            prev = b
        else:
            out.append((start, prev))
            start = prev = b
    if start is not None:
        out.append((start, prev))
    text = [str(a) if a == z else f"{a}-{z}" for a, z in out]
    return ", ".join(text[:limit] + (["..."] if limit and len(text) > limit else []))


def fsck_disk(d, full=False):
    """Check the structure of a 1616/OS file system. Returns (errors, warnings, stats):
    two lists of messages and a dict of counts."""
    errs, warns = [], []
    nb = d.nblocks
    nbitmap = (nb + 8 * BLK - 1) // (8 * BLK)
    stats = {"files": 0, "dirs": 1, "links": 0, "used": 0}
    if d.bitmapstart != 1:
        warns.append(f"root block: the bitmap starts at block {d.bitmapstart}, not 1")
    if d.bitmapstart < 1 or d.bitmapstart + nbitmap > nb:
        errs.append(f"root block: the bitmap ({nbitmap} blocks from {d.bitmapstart}) does not fit the disk")
        return errs, warns, stats
    bitmap = d.data[d.bitmapstart * BLK:(d.bitmapstart + nbitmap) * BLK]
    owner = {}

    def claim(b, who):
        if not 0 < b < nb:
            errs.append(f"{who}: block {b} is outside the disk ({nb} blocks)")
        elif b in owner:
            errs.append(f"{who}: block {b} is also {owner[b]} (cross-linked)")
        else:
            owner[b] = who

    owner[0] = "the root block"
    for i in range(nbitmap):
        claim(d.bitmapstart + i, "the bitmap")
    if d.bootblock:
        claim(d.bootblock, "the boot block")
    slot = d.bitmapstart + nbitmap  # the block after the bitmap is the boot block's, used or not
    if slot < nb and slot not in owner and bitmap[slot >> 3] & (0x80 >> (slot & 7)):
        owner[slot] = "the boot block slot"
    if d.root.bmb != d.dirstart or d.root.size != d.ndirblocks:
        warns.append(f"root block: the root directory entry ({d.root.bmb}+{d.root.size}) differs from "
                     f"the root block's fields ({d.dirstart}+{d.ndirblocks})")
    visited = set()

    def check_dir(e, path):
        who = f"directory {path or '/'}"
        if e.size <= 0 or e.bmb < 1 or e.bmb + e.size > nb:
            errs.append(f"{who}: its {e.size} blocks from {e.bmb} do not fit the disk")
            return
        if e.bmb in visited:
            errs.append(f"{who}: starts at block {e.bmb}, which another directory uses (a loop or a link)")
            return
        visited.add(e.bmb)
        for b in range(e.bmb, e.bmb + e.size):
            claim(b, who)
        names = {}
        for b in range(e.bmb, e.bmb + e.size):
            blk = d.data[b * BLK:(b + 1) * BLK]
            for i in range(0, BLK, DIRENT):
                raw = blk[i:i + DIRENT]
                if raw[0] == 0:
                    continue
                c = Entry(raw)
                p = f"{path}/{c.name}"
                if b"\0" not in raw[:32]:
                    errs.append(f"{p}: the name is not terminated")
                if any(ch < 0x20 or ch > 0x7E or ch == 0x2F for ch in raw[:32].split(b"\0", 1)[0]):
                    errs.append(f"{who}: an entry has a name with a control or '/' character: {c.name!r}")
                key = c.name.lower()
                if key in names:
                    warns.append(f"{who}: {c.name} and {names[key]} are the same name")
                names[key] = c.name
                if c.statbits > 0x3FF:
                    warns.append(f"{p}: unknown status bits {c.statbits:#x}")
                if c.is_dir:
                    stats["dirs"] += 1
                    check_dir(c, p)
                    continue
                if c.statbits & LINK:
                    stats["links"] += 1
                    continue
                stats["files"] += 1
                if c.size < 0:
                    errs.append(f"{p}: size {c.size}")
                    continue
                n = (c.size + BLK - 1) // BLK
                if n == 0:
                    # The OS gives an empty file a block map block too (creat
                    # allocates it and a truncate keeps it); fscheck counts it.
                    if c.bmb == 0:
                        warns.append(f"{p}: an empty file with no block map block "
                                     "(fscheck offers to remove it)")
                    elif c.bmb >= nb:
                        errs.append(f"{p}: its block map block {c.bmb} is not on the disk")
                    else:
                        claim(c.bmb, f"{p} (block map)")
                    continue
                if n >= nb:
                    errs.append(f"{p}: size {c.size} is more than the disk holds")
                    continue
                if c.size <= MAXFFSIZE and c.statbits & HASFFB and c.magic == V4_2MAGIC and c.ffblocks[0] > 7:
                    blocks = list(c.ffblocks[:n])
                    # The OS still allocates the file's block map block and keeps the
                    # same list in it (fscheck counts it as the file's).
                    if c.bmb < 1 or c.bmb >= nb:
                        errs.append(f"{p}: its block map block {c.bmb} is not on the disk")
                    else:
                        claim(c.bmb, f"{p} (block map)")
                        if list(struct.unpack(f">{n}H", d.data[c.bmb * BLK:c.bmb * BLK + 2 * n])) != blocks:
                            warns.append(f"{p}: its block map differs from the block list in its directory entry")
                else:
                    nmap = (c.size - 1) // (BLK * 512) + 1
                    if c.bmb < 1 or c.bmb + nmap > nb:
                        errs.append(f"{p}: its block map ({nmap} blocks from {c.bmb}) is not on the disk")
                        continue
                    for k in range(nmap):
                        claim(c.bmb + k, f"{p} (block map)")
                    table = d.data[c.bmb * BLK:(c.bmb + nmap) * BLK]
                    blocks = list(struct.unpack(f">{n}H", table[:2 * n]))
                for b2 in blocks:
                    claim(b2, p)

    check_dir(d.root, "")

    def used(b):
        return bitmap[b >> 3] & (0x80 >> (b & 7))

    for b in sorted(owner):
        if 0 <= b < nb and not used(b):
            errs.append(f"block {b} ({owner[b]}) is in use but the bitmap says it is free")
    lost = [b for b in range(nb) if b not in owner and used(b)]
    if lost:
        warns.append(f"{len(lost)} blocks are marked used in the bitmap and belong to nothing: {ranges(lost, None if full else 12)}")
    stats["used"] = len(owner)
    stats["owner"] = owner
    stats["free"] = sum(1 for b in range(nb) if not used(b))
    return errs, warns, stats


def locate(spec):
    """IMAGE or IMAGE@N -> (path of the image file, byte offset of the file system) for writing."""
    m = re.match(r"(.+)@(\d+)$", spec)
    path, part = (m.group(1), int(m.group(2))) if m and not os.path.exists(spec) else (spec, None)
    if not os.path.isfile(path) or path.lower().endswith(".zip"):
        raise FsError(f"{spec}: --fix needs an image file (not a library ID or a zip)")
    if part is None:
        return path, 0
    with open(path, "rb") as f:
        data = f.read()
    for n, lo, hi in partitions(data):
        if n == part:
            return path, lo
    raise FsError(f"{path}: no partition {part}")


def fix_bitmap(spec, d, errs, owner, args):
    """Make the bitmap say what the files own, as fscheck does: mark every owned block and
    the root directory's area used, and free the used blocks nothing owns. Only the bitmap
    blocks that change are written. With structural errors the owner list may be incomplete
    (a directory that did not parse hides its files), so nothing is freed then."""
    nb = d.nblocks
    nbitmap = (nb + 8 * BLK - 1) // (8 * BLK)
    old = d.data[d.bitmapstart * BLK:(d.bitmapstart + nbitmap) * BLK]
    new = bytearray(old)
    top = max(d.root.bmb + d.root.size, d.dirstart + d.ndirblocks)
    mark, free = [], []
    for b in range(nb):
        bit, has = 0x80 >> (b & 7), old[b >> 3] & (0x80 >> (b & 7))
        want = b in owner or b < top
        if want and not has:
            new[b >> 3] |= bit
            mark.append(b)
        elif has and not want and not errs:
            new[b >> 3] &= ~bit
            free.append(b)
    if mark:
        print(f"{spec}: marking {len(mark)} blocks used: {ranges(mark, 12)}")
    if free:
        print(f"{spec}: freeing {len(free)} blocks nothing owns: {ranges(free, 12)}")
    if errs and any(b not in owner and old[b >> 3] & (0x80 >> (b & 7)) and b >= top for b in range(nb)):
        print(f"{spec}: not freeing unowned blocks while there are errors")
    if not mark and not free:
        print(f"{spec}: the bitmap needs no change")
        return False
    path, off = locate(spec)
    if args["backup"]:
        if os.path.exists(args["backup"]):
            raise FsError(f"{args['backup']} exists; not overwritten")
        shutil.copyfile(path, args["backup"])
        print(f"{spec}: copy of the image in {args['backup']}")
    with open(path, "r+b") as f:
        for i in range(nbitmap):
            lo = i * BLK
            if new[lo:lo + BLK] != old[lo:lo + BLK]:
                f.seek(off + (d.bitmapstart + i) * BLK)
                f.write(new[lo:lo + BLK])
        f.flush()
        os.fsync(f.fileno())
    print(f"{spec}: bitmap written. The OS keeps its own copy of the bitmap: with the emulator "
          f"stopped this is safe; start it again with a cold reset")
    return True


def cmd_fsck(args):
    status = 0
    if args["fix"] and not (args["backup"] or args["nobackup"]):
        raise FsError("--fix needs --backup FILE (a copy of the image is made first) or --no-backup")
    if args["fix"] and args["backup"] and len(args["pos"]) > 1:
        raise FsError("--backup names one file: fix one image at a time")
    for spec in args["pos"]:
        try:
            label, data = resolve(spec, args)
        except (FsError, OSError) as err:
            print(f"{spec}: {err}")
            status = 1
            continue
        if is_minix(data):
            print(f"{spec}: a Minix file system; fsck checks 1616/OS file systems only")
            status = 1
            continue
        try:
            d = Disk(data, label)
        except FsError as err:
            print(f"{spec}: {err}")
            status = 1
            continue
        errs, warns, st = fsck_disk(d, args["v"])
        print(f"{spec}: volume {d.volume}, {d.nblocks} blocks, OS version ${d.osver:02X}, {st['files']} files, "
              f"{st['dirs']} directories, {st['used']} blocks owned, {st.get('free', 0)} free")
        for kind, msgs in (("error", errs), ("warning", warns)):
            for m in msgs if args["v"] else msgs[:20]:
                print(f"{spec}: {kind}: {m}")
            if not args["v"] and len(msgs) > 20:
                print(f"{spec}: {len(msgs) - 20} more {kind}s (-v shows them)")
        if errs and not args["fix"]:
            status = 1
        if args["fix"]:
            if fix_bitmap(spec, d, errs, st["owner"], args):
                label, data = resolve(spec, args)  # the result, checked again
                d = Disk(data, label)
                errs, warns, st = fsck_disk(d, args["v"])
                for kind, msgs in (("error", errs), ("warning", warns)):
                    for m in msgs[:20]:
                        print(f"{spec}: {kind}: {m}")
            print(f"{spec}: {'clean' if not errs and not warns else f'{len(errs)} errors, {len(warns)} warnings'}")
            status = 1 if errs else status
            continue
        print(f"{spec}: {'clean' if not errs and not warns else f'{len(errs)} errors, {len(warns)} warnings'}")
    return status


def cmd_parts(args):
    label, data = resolve(args["pos"][0], args)
    parts = partitions(data)
    if not parts:
        raise FsError(f"{label}: no partitions (not a SCSI drive image?)")
    print(f"{label}: {len(data) // SECT} sectors")
    for n, lo, hi in parts:
        try:
            d = Disk(data[lo:hi - (hi - lo) % BLK], f"{label}@{n}")
            fs = f"volume {d.volume}, {d.nblocks} blocks"
        except FsError:
            fs = "no 1616/OS file system"
        print(f"  @{n}  sectors {lo // SECT}-{hi // SECT - 1}  ({(hi - lo) // BLK} KB)  {fs}")
    return 0


def hdconfig_fields(table, sizes, scsi_id=0):
    """hdconfig's part of the 1 KB table (docs/ssdcc-hard-disk.md): for
    partition n, its size in sectors, SCSI ID and LUN as big-endian longs at
    256 + 12n, and the checksum in byte 1023, the low byte of the sum of
    bytes 0-1022. Without them hdconfig reports "Partition info not valid"."""
    for n, size in enumerate(sizes):
        struct.pack_into(">III", table, 256 + 12 * n, size, scsi_id, 0)
    table[1023] = sum(table[:1023]) & 0xFF


def cmd_mkscsi(args):
    out, srcs = args["pos"][0], args["pos"][1:]
    if os.path.exists(out):
        raise FsError(f"{out} exists; not overwritten")
    if not 1 <= len(srcs) < NPARTS:  # one entry is the end marker
        raise FsError(f"mkscsi: 1 to {NPARTS - 1} file system images")
    images = []
    for s in srcs:
        label, data = resolve(s, args)
        Disk(data, label)  # must hold a file system
        images.append(data)
    starts, at = [], 2
    for data in images:
        starts.append(at)
        at += len(data) // SECT
    # The entry after the last partition marks its end. scsiutil repeats it to the
    # end of the table, which makes the driver read a root block at the end marker;
    # zeros after it make the driver stop there instead (smaller start, same LUN).
    starts.append(at)
    starts += [0] * (NPARTS - len(starts))
    table = bytearray(struct.pack("<16I", *[s | (1 << 24) if s else 0 for s in starts]))  # LUN 0, as scsiutil writes it
    table = table.ljust(2 * SECT, b"\0")
    hdconfig_fields(table, [len(data) // SECT for data in images])
    with open(out, "wb") as f:
        f.write(table)
        for data in images:
            f.write(data)
    print(out)
    return 0

def build_fs(src, nblocks, volume, mtime=None, boot=None, loads=None, keep_case=False):
    """A 1616/OS file system holding the tree at host directory src, laid out as
    the OS lays out a floppy: root block, bitmap, boot block (unused), root
    directory, then each directory's blocks followed by its files, every file
    as its block-map blocks and then its data in one contiguous run. File names
    are upper-cased, as the Applix floppies have them, unless keep_case: the OS
    keeps a name as it is typed, and compares names ignoring case. mtime, if given, replaces every
    file's date (for reproducible images). boot, if given, is the boot
    program: it goes in the boot block, which the root block then names.
    loads maps a path in the tree ("/BIN/VI.EXEC", upper case) to the load
    address recorded in its entry, which a .exec file is loaded at."""
    loads = dict(loads or {})
    if not 8 <= nblocks <= 65535:
        raise FsError("mkfs: 8 to 65535 blocks")
    img = bytearray(nblocks * BLK)
    nbitmap = (nblocks + 8 * BLK - 1) // (8 * BLK)
    nxt = [nbitmap + 2]  # block 0 root, then the bitmap, then the boot block

    def alloc(n):
        start = nxt[0]
        nxt[0] += n
        if nxt[0] > nblocks:
            raise FsError(f"mkfs: {src} does not fit in {nblocks} blocks")
        return start

    def stamp(path):
        t = time.localtime(mtime if mtime is not None else os.stat(path).st_mtime)
        return bytes([t.tm_year % 100, t.tm_mon, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec, 0, 0])

    def entry(name, date, size, statbits, bmb, load=0):
        return struct.pack(">32s8sHIiHHH4H", name.encode("latin-1"), date, 0, load, size, statbits, bmb, 0, 0, 0, 0, 0)

    def put_dir(path, start):
        names = sorted(os.listdir(path))
        seen = {}
        for n in names:
            u = n.upper()
            if len(u.encode("latin-1", "replace")) > 31 or "/" in u:
                raise FsError(f"mkfs: {os.path.join(path, n)}: names are at most 31 characters")
            if u in seen:
                raise FsError(f"mkfs: {path}: {seen[u]} and {n} are the same name on 1616/OS")
            seen[u] = n
        raw = bytearray()
        for n in names:
            p = os.path.join(path, n)
            if os.path.isdir(p):
                nd = dir_blocks(p)
                s = alloc(nd)
                raw += entry(n if keep_case else n.upper(), stamp(p), nd, DIRECTORY, s)
                put_dir(p, s)
            else:
                with open(p, "rb") as f:
                    data = f.read()
                nb = (len(data) + BLK - 1) // BLK
                bmb = 0 if nb else alloc(1)  # an empty file has a block map block too
                if nb:
                    nmap = (nb - 1) // 512 + 1
                    bmb = alloc(nmap)
                    first = alloc(nb)
                    table = struct.pack(f">{nb}H", *range(first, first + nb))
                    img[bmb * BLK:bmb * BLK + len(table)] = table
                    img[first * BLK:first * BLK + len(data)] = data
                rel = "/" + os.path.relpath(p, src).replace(os.sep, "/").upper()
                raw += entry(n if keep_case else n.upper(), stamp(p), len(data), 0, bmb, loads.pop(rel, 0))
        img[start * BLK:start * BLK + len(raw)] = raw

    def dir_blocks(path):
        return max(4, (len(os.listdir(path)) * DIRENT + BLK - 1) // BLK)

    nroot = dir_blocks(src)
    rootstart = alloc(nroot)
    special = int.from_bytes(hashlib.sha256(f"{volume}{nblocks}".encode()).digest()[:4], "big")
    bootblock = 0
    if boot:
        if len(boot) > BLK:
            raise FsError(f"mkfs: boot program is {len(boot)} bytes; at most {BLK}")
        bootblock = nbitmap + 1
        img[bootblock * BLK:bootblock * BLK + len(boot)] = boot
    img[0:18] = struct.pack(">7HI", nblocks, 0x47, 1, rootstart, nroot, 0, bootblock, special)
    img[18:18 + DIRENT] = entry("/" + (volume if keep_case else volume.upper()), stamp(src), nroot, DIRECTORY, rootstart)
    put_dir(src, rootstart)
    if loads:
        raise FsError(f"mkfs: --load names files not in the tree: {', '.join(sorted(loads))}")
    for b in range(nxt[0]):
        img[BLK + b // 8] |= 0x80 >> (b & 7)
    for b in range(nblocks, nbitmap * 8 * BLK):  # past the end: never free
        img[BLK + b // 8] |= 0x80 >> (b & 7)
    return img, nxt[0]


def cmd_mkfs(args):
    out, src = args["pos"][0], args["pos"][1]
    if os.path.exists(out):
        raise FsError(f"{out} exists; not overwritten")
    if not os.path.isdir(src):
        raise FsError(f"{src}: not a directory")
    nblocks = int(args["blocks"] or 800)
    volume = args["name"] or os.path.basename(os.path.normpath(src))
    boot = None
    if args["boot"]:
        with open(args["boot"], "rb") as f:
            boot = f.read()
    loads = {}
    for spec in args["load"]:
        path, _, addr = spec.partition("=")
        try:
            loads["/" + path.strip("/").upper()] = int(addr.lstrip("$"), 16)
        except ValueError:
            raise FsError(f"mkfs: --load {spec}: want PATH=HEXADDR")
    img, used = build_fs(src, nblocks, volume, boot=boot, loads=loads, keep_case=args["keepcase"])
    Disk(bytes(img), out)  # reads back as a file system
    with open(out, "wb") as f:
        f.write(img)
    print(f"{out}: {nblocks} blocks, {used} used")
    return 0

# ---- writing: put, mkdir, rm ----
#
# The image is changed in memory, the result is checked with fsck, and only the
# blocks that differ are written back. Files are written as the OS reads any
# file: a block map, then data blocks, one block number per entry. The OS keeps
# its own copy of the bitmap and directories while it runs: use these on an image
# the emulator is not running.

GROW = 4  # blocks added when a directory is full


class Dir:
    """A directory being changed: where its blocks are, and where its entry is
    (None for the root, whose entry is in the root block)."""

    def __init__(self, bmb, size, loc):
        self.bmb, self.size, self.loc = bmb, size, loc


class Writer:
    def __init__(self, data, label):
        self.label = label
        self.orig = bytes(data)
        self.data = bytearray(data)
        self.refresh()
        self.cursor = 0
        self.stats = {"files": 0, "dirs": 0, "removed": 0, "blocks": 0}

    def refresh(self):
        self.d = Disk(self.data, self.label)
        self.nb = self.d.nblocks
        self.bm = self.d.bitmapstart * BLK

    # -- the bitmap --
    def used(self, b):
        return self.data[self.bm + (b >> 3)] & (0x80 >> (b & 7))

    def mark(self, b, on):
        if on:
            self.data[self.bm + (b >> 3)] |= 0x80 >> (b & 7)
        else:
            self.data[self.bm + (b >> 3)] &= ~(0x80 >> (b & 7)) & 0xFF

    def alloc_run(self, n):
        """n consecutive free blocks, first fit from the last allocation; None if there is no run."""
        if n <= 0:
            return None
        for lo, hi in ((self.cursor, self.nb), (1, min(self.cursor + n, self.nb))):
            run = 0
            for b in range(lo, hi):
                run = 0 if self.used(b) else run + 1
                if run == n:
                    first = b - n + 1
                    for k in range(first, b + 1):
                        self.mark(k, True)
                    self.cursor = b + 1
                    self.stats["blocks"] += n
                    return first
        return None

    def free(self, blocks):
        for b in blocks:
            self.mark(b, False)
        self.stats["blocks"] -= len(blocks)

    def free_count(self):
        return sum(1 for b in range(self.nb) if not self.used(b))

    # -- directories --
    def slots(self, dr):
        for b in range(dr.bmb, dr.bmb + dr.size):
            for off in range(0, BLK, DIRENT):
                yield b, off, self.data[b * BLK + off:b * BLK + off + DIRENT]

    def find(self, dr, name):
        for b, off, raw in self.slots(dr):
            if raw[0] and Entry(raw).name.lower() == name.lower():
                return b, off, Entry(raw)
        return None

    def open_dir(self, path):
        """The Dir for a path of directories from the root."""
        e = self.d.root
        dr = Dir(e.bmb, e.size, None)
        done = ""
        for part in [p for p in path.split("/") if p]:
            done += "/" + part
            hit = self.find(dr, part)
            if not hit or not hit[2].is_dir:
                raise FsError(f"{done}: {'not found' if not hit else 'not a directory'}")
            dr = Dir(hit[2].bmb, hit[2].size, (hit[0], hit[1]))
        return dr

    def kind_of(self, path):
        """A Dir if path is a directory, "file" if it is a file, None if it is not there."""
        parts = [p for p in path.split("/") if p]
        if not parts:
            return self.open_dir("")
        parent = self.open_dir("/".join(parts[:-1]))
        hit = self.find(parent, parts[-1])
        if not hit:
            return None
        return Dir(hit[2].bmb, hit[2].size, (hit[0], hit[1])) if hit[2].is_dir else "file"

    def set_dir_fields(self, dr):
        """Write dr's block run into its entry (and the root block's copy of the root's)."""
        if dr.loc is None:
            struct.pack_into(">HH", self.data, 6, dr.bmb, dr.size)
            base = 18
        else:
            base = dr.loc[0] * BLK + dr.loc[1]
        struct.pack_into(">i", self.data, base + 46, dr.size)
        struct.pack_into(">H", self.data, base + 52, dr.bmb)
        self.refresh()

    def grow(self, dr):
        new = self.alloc_run(dr.size + GROW)
        if new is None:
            raise FsError("the disk has no room to make a directory bigger")
        old = dr.bmb, dr.size
        self.data[new * BLK:(new + dr.size) * BLK] = self.data[old[0] * BLK:(old[0] + old[1]) * BLK]
        self.data[(new + dr.size) * BLK:(new + dr.size + GROW) * BLK] = bytes(GROW * BLK)
        self.free(range(old[0], old[0] + old[1]))
        dr.bmb, dr.size = new, dr.size + GROW
        self.set_dir_fields(dr)

    def add(self, dr, raw):
        for b, off, cur in self.slots(dr):
            if not cur[0]:
                self.data[b * BLK + off:b * BLK + off + DIRENT] = raw
                return b, off
        self.grow(dr)
        return self.add(dr, raw)

    # -- files --
    def owned(self, e):
        """Every block a file or directory entry owns."""
        if e.is_dir:
            return list(range(e.bmb, e.bmb + e.size))
        n = (e.size + BLK - 1) // BLK
        if n == 0:  # an empty file keeps its block map block
            return [e.bmb] if 0 < e.bmb < self.nb else []
        if e.size <= MAXFFSIZE and e.statbits & HASFFB and e.magic == V4_2MAGIC and e.ffblocks[0] > 7:
            return list(e.ffblocks[:n]) + [e.bmb]
        nmap = (e.size - 1) // (BLK * 512) + 1
        return list(range(e.bmb, e.bmb + nmap)) + self.d.blocks_of(e)

    def remove(self, dr, name, recursive=False):
        hit = self.find(dr, name)
        if not hit:
            raise FsError(f"{name}: not found")
        b, off, e = hit
        if e.is_dir:
            sub = Dir(e.bmb, e.size, (b, off))
            kids = [Entry(r).name for _, _, r in self.slots(sub) if r[0]]
            if kids and not recursive:
                raise FsError(f"{e.name}: directory not empty (-r removes it and what it holds)")
            for k in kids:
                self.remove(sub, k, True)
        self.free(self.owned(e))
        self.data[b * BLK + off:b * BLK + off + DIRENT] = bytes(DIRENT)
        self.stats["removed"] += 1

    @staticmethod
    def check_name(name):
        raw = name.encode("latin-1", "replace")
        if not raw or len(raw) > 31 or any(c < 0x20 or c > 0x7E or c == 0x2F for c in raw):
            raise FsError(f"{name!r}: not a 1616/OS file name (1 to 31 printable characters, no '/')")

    def entry(self, name, date, size, statbits, bmb, load=0):
        return struct.pack(">32s8sHIiHHH4H", name.encode("latin-1"), date, 0, load, size, statbits, bmb, 0, 0, 0, 0, 0)

    @staticmethod
    def stamp(t):
        t = time.localtime(t)
        return bytes([t.tm_year % 100, t.tm_mon, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec, 0, 0])

    def put_file(self, dr, name, content, mtime, load=0, force=False):
        self.check_name(name)
        old = self.find(dr, name)
        if old:
            if old[2].is_dir:
                raise FsError(f"{name}: a directory of that name exists")
            if not force:
                raise FsError(f"{name}: exists (-f replaces it)")
            self.remove(dr, name)
        n = (len(content) + BLK - 1) // BLK
        bmb = 0
        if n:
            nmap = (n - 1) // 512 + 1
            run = self.alloc_run(nmap + n)
            if run is not None:
                bmb, blocks = run, list(range(run + nmap, run + nmap + n))
            else:  # no run that long: the map first, then single blocks wherever there are
                bmb = self.alloc_run(nmap)
                blocks = [self.alloc_run(1) for _ in range(n)] if bmb is not None else [None]
                if bmb is None or None in blocks:
                    raise FsError(f"{name}: the disk is full")
            table = struct.pack(f">{n}H", *blocks)
            self.data[bmb * BLK:bmb * BLK + len(table)] = table
            for i, blk in enumerate(blocks):
                chunk = content[i * BLK:(i + 1) * BLK]
                self.data[blk * BLK:(blk + 1) * BLK] = chunk + bytes(BLK - len(chunk))
        if not n:  # an empty file has a block map block too, as the OS makes it
            bmb = self.alloc_run(1)
            if bmb is None:
                raise FsError(f"{name}: the disk is full")
            self.data[bmb * BLK:(bmb + 1) * BLK] = bytes(BLK)
        self.add(dr, self.entry(name, self.stamp(mtime), len(content), 0, bmb, load))
        self.stats["files"] += 1

    def mkdir(self, dr, name, mtime=None):
        self.check_name(name)
        if self.find(dr, name):
            raise FsError(f"{name}: exists")
        start = self.alloc_run(GROW)
        if start is None:
            raise FsError(f"{name}: the disk is full")
        self.data[start * BLK:(start + GROW) * BLK] = bytes(GROW * BLK)
        loc = self.add(dr, self.entry(name, self.stamp(mtime if mtime is not None else time.time()), GROW, DIRECTORY, start))
        self.stats["dirs"] += 1
        return Dir(start, GROW, loc)

    def put_tree(self, dr, path, name, args, loads):
        if os.path.isdir(path):
            sub = self.find(dr, name)
            if sub and not sub[2].is_dir:
                raise FsError(f"{name}: a file of that name exists")
            sd = Dir(sub[2].bmb, sub[2].size, (sub[0], sub[1])) if sub else self.mkdir(dr, name, os.stat(path).st_mtime)
            for n in sorted(os.listdir(path)):
                self.put_tree(sd, os.path.join(path, n), n, args, loads)
        else:
            with open(path, "rb") as f:
                content = f.read()
            if args["v"]:
                print(f"  {path} -> {name} ({len(content)} bytes)")
            self.put_file(dr, name, content, os.stat(path).st_mtime, loads.get(name.lower(), loads.get("", 0)), args["f"])

    def commit(self, spec):
        """Check the result, then write the blocks that changed."""
        before = fsck_disk(Disk(self.orig, self.label))[0]
        errs = fsck_disk(self.d)[0]
        new = [m for m in errs if m not in before]
        if new:
            raise FsError("not written: the result would have errors:\n  " + "\n  ".join(new[:5]))
        path, off = locate(spec)
        changed = [b for b in range(self.nb)
                   if self.data[b * BLK:(b + 1) * BLK] != self.orig[b * BLK:(b + 1) * BLK]]
        with open(path, "r+b") as f:
            for b in changed:
                f.seek(off + b * BLK)
                f.write(self.data[b * BLK:(b + 1) * BLK])
            f.flush()
            os.fsync(f.fileno())
        return len(changed)


def writer_for(spec, args):
    label, data = resolve(spec, args)
    if is_minix(data):
        raise FsError(f"{spec}: a Minix file system; put, mkdir and rm change 1616/OS file systems only")
    locate(spec)  # an image file, not a library ID or a zip
    return Writer(data, label)


def finish(w, spec, what):
    n = w.commit(spec)
    print(f"{spec}: {what}; {n} blocks written, {w.free_count()} free")
    print(f"{spec}: if an emulator has this image open, stop it first: the OS keeps its own copy of the bitmap")
    return 0


def cmd_put(args):
    spec, srcs, dest = args["pos"][0], args["pos"][1:-1], args["pos"][-1]
    for s in srcs:
        if not os.path.exists(s):
            raise FsError(f"{s}: no such file or directory")
    loads = {}
    for item in args["load"]:
        name, eq, addr = item.rpartition("=") if "=" in item else ("", "", item)
        try:
            loads[name.strip("/").lower()] = int(addr.lstrip("$"), 16)
        except ValueError:
            raise FsError(f"--load {item}: want HEXADDR or NAME=HEXADDR")
    w = writer_for(spec, args)
    parts = [p for p in dest.split("/") if p]
    target = w.kind_of(dest)
    if isinstance(target, Dir):  # DEST is a directory: the sources go inside it
        for s in srcs:
            w.put_tree(target, s, os.path.basename(os.path.normpath(s)), args, loads)
    else:  # DEST is the new name, in a directory that exists
        if len(srcs) > 1:
            raise FsError(f"{dest}: not a directory; with several sources it must be")
        if not parts:
            raise FsError("DEST is empty")
        w.put_tree(w.open_dir("/".join(parts[:-1])), srcs[0], parts[-1], args, loads)
    return finish(w, spec, f"wrote {w.stats['files']} files, {w.stats['dirs']} directories")


def cmd_mkdir(args):
    spec = args["pos"][0]
    w = writer_for(spec, args)
    for path in args["pos"][1:]:
        parts = [p for p in path.split("/") if p]
        if not parts:
            raise FsError(f"{path}: not a directory name")
        w.mkdir(w.open_dir("/".join(parts[:-1])), parts[-1])
    return finish(w, spec, f"made {w.stats['dirs']} directories")


def cmd_rm(args):
    spec = args["pos"][0]
    w = writer_for(spec, args)
    for path in args["pos"][1:]:
        parts = [p for p in path.split("/") if p]
        if not parts:
            raise FsError("the root directory cannot be removed")
        w.remove(w.open_dir("/".join(parts[:-1])), parts[-1], args["R"])
    return finish(w, spec, f"removed {w.stats['removed']} entries")


# ---- memory resident drivers: mrd list, add, remove ----
#
# /mrdrivers is a 124-byte header (include/reloc.h struct mrdriver: 32-bit
# magic1 = 0x601A, version, RAM disk size in KB, memusage, ndrivers, magic2, ...)
# followed by ndrivers relocatable images, each with its own 28-byte header, text,
# data, symbols and relocation table. memusage is what the drivers take in memory:
# the sum of 28 + text + data + bss over the drivers. (ssrom/mon.c reads it.)

MRD_HEADER = 124
REL_HEADER = 28
MRD_SIGNATURE = b"1616BRIDGE-MRD\0"  # at the start of the bridge driver's text (gcc1616 lib/crt0_mrd.s)


class MrdDriver:
    def __init__(self, raw):
        self.raw = raw
        magic, self.text, self.data, self.bss, self.syms = struct.unpack(">H4I", raw[:18])
        if magic != 0x601A:
            raise FsError("not a relocatable driver (bad magic)")
        code = raw[REL_HEADER:REL_HEADER + min(self.text, 64)]
        i = code.find(MRD_SIGNATURE)
        self.name = "bridge" if i >= 0 else None
        self.version = code[i + len(MRD_SIGNATURE)] if i >= 0 and i + len(MRD_SIGNATURE) < len(code) else 0

    @property
    def memory(self):
        return REL_HEADER + self.text + self.data + self.bss


def split_drivers(data):
    """(header bytes, [MrdDriver]) of an mrdrivers file."""
    if len(data) < MRD_HEADER:
        raise FsError("mrdrivers is too short")
    magic, vers, rdsize, memusage, ndrivers, magic2 = struct.unpack(">6I", data[:24])
    if magic != 0x601A or magic2 != 0xD80AB7F1:
        raise FsError("mrdrivers: bad magic numbers")
    out, pos = [], MRD_HEADER
    for i in range(ndrivers):
        if pos + REL_HEADER > len(data):
            raise FsError(f"mrdrivers: driver {i} runs past the end of the file")
        text, dat, bss, syms = struct.unpack(">4I", data[pos + 2:pos + 18])
        body = pos + REL_HEADER + text + dat + syms
        if body + 4 > len(data):
            raise FsError(f"mrdrivers: driver {i} runs past the end of the file")
        end = body + 4
        if struct.unpack(">I", data[body:body + 4])[0]:
            while data[end] != 0:  # the relocation table: bytes up to a 0
                end += 1
            end += 1
        out.append(MrdDriver(data[pos:end]))
        pos = end
    if pos != len(data):
        raise FsError(f"mrdrivers: {len(data) - pos} bytes after the last driver")
    if memusage != sum(d.memory for d in out):
        raise FsError("mrdrivers: memusage does not match the drivers")
    return bytearray(data[:MRD_HEADER]), out


def join_drivers(header, drivers):
    header = bytearray(header)
    struct.pack_into(">II", header, 12, sum(d.memory for d in drivers), len(drivers))
    return bytes(header) + b"".join(d.raw for d in drivers)


def cmd_mrd(args):
    sub, spec = args["pos"][0], args["pos"][1] if len(args["pos"]) > 1 else None
    if sub not in ("list", "add", "remove") or not spec:
        raise FsError(command_usage("mrd"))
    label, data = resolve(spec, args)
    d = Disk(data, label)
    try:
        e = d.lookup("/mrdrivers")
    except FsError:
        raise FsError(f"{spec}: no /mrdrivers file (the OS has no drivers loaded from this disk)")
    header, drivers = split_drivers(d.read(e))
    if sub == "list":
        rd, stack = struct.unpack(">II", header[8:12] + header[24:28])
        print(f"{spec}: /mrdrivers, RAM disk {rd} KB, {len(drivers)} drivers, {sum(x.memory for x in drivers)} bytes of memory")
        for i, x in enumerate(drivers):
            print(f"  {i}: text {x.text}, data {x.data}, bss {x.bss}" +
                  (f"  {x.name} v{x.version}" if x.name else ""))
        return 0
    if len(args["pos"]) < 3:
        raise FsError(command_usage("mrd"))
    if sub == "remove":
        keep = [x for x in drivers if x.name != args["pos"][2]]
        if len(keep) == len(drivers):
            print(f"{spec}: no driver called {args['pos'][2]} (only the bridge driver has a name here)")
            return 0
        new = keep
        what = f"removed {args['pos'][2]}"
    else:  # add
        try:
            with open(args["pos"][2], "rb") as f:
                add = MrdDriver(f.read())
        except OSError as err:
            raise FsError(f"{args['pos'][2]}: {err}")
        if not add.name:
            raise FsError(f"{args['pos'][2]}: not a driver this tool can recognise again (no signature)")
        same = [x for x in drivers if x.name == add.name]
        if same and same[0].version >= add.version:
            print(f"{spec}: {add.name} v{same[0].version} is already in /mrdrivers; nothing changed")
            return 0
        new = [x for x in drivers if x.name != add.name] + [add]
        what = f"{'updated' if same else 'added'} {add.name} v{add.version}"
    w = writer_for(spec, args)
    root = w.open_dir("")
    if not w.find(root, "mrdrivers.orig"):
        w.put_file(root, "mrdrivers.orig", d.read(e), time.time())  # the original, kept once
    w.put_file(root, "mrdrivers", join_drivers(header, new), time.time(), force=True)
    return finish(w, spec, f"{what} ({len(new)} drivers; the OS loads it at the next level 0 reset)")


# ---- Minix V1 file system (Applix Minix: b066 to b069, docs/howto/minix.md) ----
#
# Block 0 boot (unused), 1 super block, then the inode map, the zone map, the
# inodes (32 bytes each, inode 1 first) and the data zones. One zone is one
# 1 KB block here. All fields big-endian; the maps are 32-bit words with bit
# n of a word as 1 << n, as the 68000 build of mkfs1616 writes them.

MINIX_MAGIC = 0x137F
I_TYPE, I_DIR, I_REG, I_BLK, I_CHR = 0o170000, 0o040000, 0o100000, 0o060000, 0o020000
MINIX_INODE, MINIX_DIRENT, MINIX_NDIRECT = 32, 16, 7


def is_minix(data):
    return len(data) >= 2 * BLK and struct.unpack(">I", data[1040:1044])[0] == MINIX_MAGIC


class MinixEntry:
    def __init__(self, name, ino, raw):
        self.name, self.ino = name, ino
        (self.mode, self.uid, self.size, self.mtime, self.gid, self.nlinks) = struct.unpack(">HHIIBB", raw[:14])
        self.zones = struct.unpack(">9H", raw[14:32])

    @property
    def is_dir(self):
        return self.mode & I_TYPE == I_DIR

    def size_text(self):
        if self.mode & I_TYPE in (I_BLK, I_CHR):
            return f"{self.zones[0] >> 8},{self.zones[0] & 255}"
        return str(self.size)

    def attrs(self):
        t = {I_DIR: "d", I_REG: "-", I_BLK: "b", I_CHR: "c"}.get(self.mode & I_TYPE, "?")
        bits = "".join(c if self.mode & (1 << (8 - i)) else "-" for i, c in enumerate("rwxrwxrwx"))
        if self.mode & 0o4000:
            bits = bits[:2] + "s" + bits[3:]
        return t + bits

    def date_text(self):
        return time.strftime("%Y-%m-%d %H:%M:%S", time.gmtime(self.mtime))


class MinixDisk:
    def __init__(self, data, name="image"):
        self.data, self.name = data, name
        (self.ninodes, self.nzones, imap, zmap, self.first, logz, _, magic) = struct.unpack(
            ">6HIi", data[1024:1044])
        if magic != MINIX_MAGIC or logz != 0:
            raise FsError(f"{name}: no Minix file system (or zones larger than a block)")
        self.inode_start = 2 + imap + zmap
        self.root = self.inode(1, "/")
        self.volume = "minix"

    def inode(self, n, name):
        if not 0 < n <= self.ninodes:
            raise FsError(f"inode {n} out of range")
        o = self.inode_start * BLK + (n - 1) * MINIX_INODE
        return MinixEntry(name, n, self.data[o:o + MINIX_INODE])

    def block(self, z):
        if not (self.first <= z < self.nzones) or (z + 1) * BLK > len(self.data):
            raise FsError(f"zone {z} out of range")
        return self.data[z * BLK:(z + 1) * BLK]

    def zones_of(self, e):
        n = (e.size + BLK - 1) // BLK
        zs = list(e.zones[:MINIX_NDIRECT])
        if n > MINIX_NDIRECT and e.zones[7]:
            zs += struct.unpack(">512H", self.block(e.zones[7]))
        if n > MINIX_NDIRECT + 512 and e.zones[8]:
            for z in struct.unpack(">512H", self.block(e.zones[8])):
                zs += struct.unpack(">512H", self.block(z)) if z else [0] * 512
        return zs[:n]

    def read(self, e):
        if e.mode & I_TYPE not in (I_REG, I_DIR):
            return b""
        return b"".join(self.block(z) if z else bytes(BLK) for z in self.zones_of(e))[:e.size]

    def entries(self, d):
        raw = self.read(d)
        out = []
        for i in range(0, len(raw) - MINIX_DIRENT + 1, MINIX_DIRENT):
            (ino,) = struct.unpack(">H", raw[i:i + 2])
            name = raw[i + 2:i + 16].split(b"\0", 1)[0].decode("latin-1")
            if ino and name not in (".", ".."):
                out.append(self.inode(ino, name))
        return out

    def lookup(self, path):
        e = self.root
        for part in [p for p in path.split("/") if p]:
            if not e.is_dir:
                raise FsError(f"{path}: {e.name} is not a directory")
            for c in self.entries(e):
                if c.name == part:
                    e = c
                    break
            else:
                raise FsError(f"{path}: not found")
        return e

    def walk(self, d=None, prefix=""):
        for e in self.entries(d or self.root):
            p = f"{prefix}/{e.name}"
            yield p, e
            if e.is_dir:
                yield from self.walk(e, p)


def open_disk(data, label):
    """A 1616/OS or Minix file system, by its contents."""
    return MinixDisk(data, label) if is_minix(data) else Disk(data, label)


def host_file(path, maps, protodir):
    """A prototype file's source path -> host path, matching names in any case.
    Paths starting with a --map prefix go to its directory; other absolute paths
    are not found; relative ones are relative to the prototype's directory."""
    if path.startswith("/"):
        for prefix, d in sorted(maps, key=lambda m: -len(m[0])):
            p = prefix.rstrip("/").lower()
            if path.lower() == p or path.lower().startswith(p + "/"):
                base, rest = d, path[len(p):]
                break
        else:
            return None
    else:
        base, rest = protodir, path
    for part in [p for p in rest.split("/") if p]:
        try:
            names = os.listdir(base)
        except OSError:
            return None
        hit = part if part in names else next((n for n in names if n.lower() == part.lower()), None)
        if hit is None:
            return None
        base = os.path.join(base, hit)
    return base if os.path.isfile(base) else None


def build_minix(proto_path, maps, now):
    """Minix V1 file system from a prototype file, block for block as Applix
    Minix's mkfs1616 builds it (b067 APPLIX/mkfs1616.c): same allocation order,
    directories stamped with 'now', files with time 0. A source that cannot be
    found gives an empty file and a warning, as mkfs1616 does. Returns the
    image and the warnings."""
    with open(proto_path, "rb") as f:
        lines = [ln.replace(b"\r", b"").decode("latin-1").split() for ln in f.read().split(b"\n")]
    it = iter(lines)
    nxt = lambda: next(it)  # noqa: E731
    protodir = os.path.dirname(os.path.abspath(proto_path))
    warnings = []
    nxt()  # boot block line
    blocks, inodes = (int(x) for x in nxt()[:2])
    if blocks > 32000:
        raise FsError("mkminix: block count too large (mkfs1616 allows 32000)")
    img = bytearray(blocks * BLK)
    # mkfs1616 first checks the device by writing two ints to the last block;
    # they stay unless that block is allocated (the rest of it is stack garbage).
    img[(blocks - 1) * BLK:(blocks - 1) * BLK + 8] = struct.pack(">ii", 0x3245, 0x11FF)
    bs = 8192
    imap, zmap = (inodes + bs) // bs, (blocks + bs - 1) // bs
    ioff = imap + zmap + 2
    initblks = ioff + (inodes + BLK // MINIX_INODE - 1) // (BLK // MINIX_INODE)
    first, zoff = initblks, initblks - 1
    img[BLK:BLK + 20] = struct.pack(">6HIi", inodes, blocks, imap, zmap, first, 0,
                                    (7 + 512 + 512 * 512) * BLK, MINIX_MAGIC)

    def setbits(block, bit, count):
        for i in range(bit, bit + count):
            w, s = divmod(i, 32)
            img[block * BLK + w * 4 + 3 - s // 8] |= 1 << (s % 8)

    inode_map, zone_map = 2, 3
    for nbits, mapblk, allocated in ((inodes + 1, inode_map, None), (blocks - first + 1, None, zmap)):
        residual = nbits % (8 * BLK) or 8 * BLK
        needed = (nbits + bs - 1) >> 13
        if mapblk is not None:
            zone_map += needed - 1
            setbits(mapblk + needed - 1, residual, 8 * BLK - residual)
        else:
            setbits(zone_map + needed - 1, residual, 8 * BLK - residual)
            if needed != allocated:
                setbits(zone_map + allocated - 1, 0, bs)
    setbits(zone_map, 0, 1)
    setbits(inode_map, 0, 1)
    state = {"zone": first, "inode": 1}

    def ino_off(n):
        return ioff * BLK + (n - 1) * MINIX_INODE

    def get(n, fmt, at):
        return struct.unpack_from(fmt, img, ino_off(n) + at)[0]

    def put(n, fmt, at, v):
        struct.pack_into(fmt, img, ino_off(n) + at, v)

    def alloc_inode(mode, uid, gid):
        n = state["inode"]
        state["inode"] += 1
        if n >= inodes:
            raise FsError("mkminix: file system does not have enough inodes")
        put(n, ">H", 0, mode)
        put(n, ">H", 2, uid)
        put(n, ">B", 12, gid & 255)
        setbits(inode_map, n, 1)
        return n

    def alloc_zone():
        z = state["zone"]
        state["zone"] += 1
        if z + 1 > blocks:
            raise FsError("mkminix: file system not big enough for all the files")
        img[z * BLK:(z + 1) * BLK] = bytes(BLK)
        setbits(zone_map, z - zoff, 1)
        return z

    def add_zone(n, z, nbytes, t):
        put(n, ">I", 4, get(n, ">I", 4) + nbytes)
        put(n, ">I", 8, t)
        for k in range(MINIX_NDIRECT):
            if get(n, ">H", 14 + 2 * k) == 0:
                put(n, ">H", 14 + 2 * k, z)
                return
        if get(n, ">H", 14 + 14) == 0:
            put(n, ">H", 14 + 14, alloc_zone())
        ind = get(n, ">H", 14 + 14)
        for i in range(512):
            if struct.unpack_from(">H", img, ind * BLK + 2 * i)[0] == 0:
                struct.pack_into(">H", img, ind * BLK + 2 * i, z)
                return
        raise FsError("mkminix: file has grown beyond single indirect")

    def enter_dir(parent, name, child):
        for k in range(MINIX_NDIRECT):
            z = get(parent, ">H", 14 + 2 * k)
            if z == 0:
                z = alloc_zone()
                put(parent, ">H", 14 + 2 * k, z)
            for i in range(BLK // MINIX_DIRENT):
                o = z * BLK + i * MINIX_DIRENT
                if struct.unpack_from(">H", img, o)[0] == 0:
                    raw = name.encode("latin-1")[:14]
                    img[o:o + MINIX_DIRENT] = struct.pack(">H", child) + raw.ljust(14, b"\0")
                    return
        raise FsError(f"mkminix: directory inode {parent} is full; cannot enter {name}")

    def incr(n, fmt, at, by):
        put(n, fmt, at, get(n, fmt, at) + by)

    def mode_con(p):
        mode = int(p[3:6], 8)
        mode += {"d": I_DIR, "b": I_BLK, "c": I_CHR, "-": I_REG}.get(p[0], 0)
        mode += 0o4000 if p[1] == "u" else 0
        mode += 0o2000 if p[2] == "g" else 0
        return mode

    def eat_dir(parent):
        while True:
            tok = nxt()
            if not tok:
                continue
            if tok[0].startswith("$"):
                return
            name, mode = tok[0], tok[1]
            n = alloc_inode(mode_con(mode), int(tok[2]), int(tok[3]))
            enter_dir(parent, name, n)
            incr(parent, ">I", 4, MINIX_DIRENT)
            incr(n, ">B", 13, 1)
            if mode[0] == "d":
                z = alloc_zone()
                add_zone(n, z, 32, now)
                enter_dir(n, ".", n)
                enter_dir(n, "..", parent)
                incr(parent, ">B", 13, 1)
                incr(n, ">B", 13, 1)
                eat_dir(n)
            elif mode[0] in "bc":
                major, minor, size = (int(x) for x in tok[4:7])
                add_zone(n, (major << 8) | minor, BLK * size, now)
            else:
                src = host_file(tok[4], maps, protodir) if len(tok) > 4 else None
                if src is None:
                    warnings.append(f"cannot find {tok[4] if len(tok) > 4 else '(no source)'} for {name}; "
                                    "entered empty")
                    continue
                with open(src, "rb") as f:
                    data = f.read()
                for i in range(0, len(data), BLK):
                    chunk = data[i:i + BLK]
                    z = alloc_zone()
                    img[z * BLK:z * BLK + len(chunk)] = chunk
                    add_zone(n, z, len(chunk), 0)

    rmode, ruid, rgid = nxt()[:3]
    root = alloc_inode(mode_con(rmode), int(ruid), int(rgid))
    z = alloc_zone()
    add_zone(root, z, 32, now)
    enter_dir(root, ".", root)
    enter_dir(root, "..", root)
    incr(root, ">B", 13, 2)
    try:
        eat_dir(root)
    except StopIteration:
        raise FsError(f"mkminix: {proto_path}: unexpected end of file") from None
    return img, warnings, state["zone"] - first, state["inode"] - 1


def cmd_mkminix(args):
    out, proto = args["pos"][0], args["pos"][1]
    if os.path.exists(out):
        raise FsError(f"{out} exists; not overwritten")
    maps = []
    for m in args["map"]:
        prefix, sep, d = m.partition("=")
        if not sep or not prefix.startswith("/") or not os.path.isdir(d):
            raise FsError(f"--map {m}: want /PREFIX=HOSTDIR")
        maps.append((prefix, d))
    now = int(args["time"]) if args["time"] else int(time.time())
    img, warnings, zones, nodes = build_minix(proto, maps, now)
    for w in warnings:
        print(f"disklib: warning: {w}", file=sys.stderr)
    MinixDisk(bytes(img), out)  # reads back
    with open(out, "wb") as f:
        f.write(img)
    print(f"{out}: {len(img) // BLK} blocks, {zones} data zones and {nodes} inodes used")
    return 0


# Command table: (group, [(command, arguments, what it does)]). Printed by "disklib.py"
# with no arguments; a command given too few arguments prints its own line.
USAGE = [
    ("Library of disk images (docs/howto/disk-library.md)", [
        ("import", "SRC... [--lib DIR] [--prefix NAME=PFX]", "unzip MSPP disk zips into the library"),
        ("list", "[--lib DIR]", "the catalogue"),
        ("path", "ID [--lib DIR]", "path of a library image, for --fd0 \"$(...)\""),
        ("work", "ID [NAME] [--lib DIR]", "a writable copy in DIR/work/"),
        ("find", "PATTERN [--lib DIR]", "find files (glob, any case) on all library disks"),
    ]),
    ("Read an image", [
        ("ls", "IMAGE [DIR] [-R]", "list a directory"),
        ("get", "IMAGE PATH [OUT]", "copy a file or directory tree out, keeping the dates"),
        ("check", "IMAGE...", "read every file and report damage"),
        ("fsck", "[-v] IMAGE...", "check the structure (read-only)"),
        ("parts", "DRIVE", "partition table of a SCSI drive image"),
    ]),
    ("Change an image (stop the emulator first)", [
        ("put", "IMAGE SRC... DEST [-f] [-v] [--load HEX | --load NAME=HEX]...",
         "copy host files or directories into the image; DEST is a directory, or a new name"),
        ("mkdir", "IMAGE PATH...", "make directories"),
        ("rm", "IMAGE PATH... [-r]", "remove files, or directories with -r"),
        ("mrd", "list|add|remove IMAGE [FILE|NAME]",
         "list the drivers in /mrdrivers; add a driver (once), or remove it"),
        ("fsck", "--fix (--backup FILE | --no-backup) IMAGE", "rewrite the bitmap to match the files"),
    ]),
    ("Build an image", [
        ("mkfs", "OUT DIR [--blocks N] [--name VOL] [--boot FILE] [--load PATH=ADDR]... [--keep-case]",
         "1616/OS file system from a host directory (names in upper case unless --keep-case)"),
        ("mkscsi", "OUT FSIMAGE...", "SCSI drive image, one partition per file system"),
        ("mkminix", "OUT PROTO [--map /PREFIX=DIR]... [--time SECONDS]", "Minix V1 file system from a prototype"),
    ]),
]


def usage_text():
    out = ["usage: disklib.py COMMAND [ARGUMENTS]", ""]
    for group, rows in USAGE:
        out.append(group + ":")
        for cmd, argtext, what in rows:
            out.append(f"  {cmd} {argtext}")
            out.append(f"      {what}")
        out.append("")
    out += ["IMAGE is a library ID (a01, b004, sw12), a .raw file, a .zip holding one, or",
            "DRIVE.img@N for partition N of a SCSI drive image (the memory board's /sN).",
            "The library is DIR, else $APPLIX_DISKS, else software/disks.",
            "", "disklib.py help    the full description: file system, fsck, drive images"]
    return "\n".join(out)


def command_usage(cmd):
    return "\n".join(f"usage: disklib.py {c} {a}" for _, rows in USAGE for c, a, _ in rows if c == cmd)



COMMANDS = {"import": (cmd_import, 1), "list": (cmd_list, 0), "path": (cmd_path, 1), "work": (cmd_work, 1),
            "ls": (cmd_ls, 1), "find": (cmd_find, 1), "get": (cmd_get, 2), "check": (cmd_check, 1),
            "fsck": (cmd_fsck, 1), "put": (cmd_put, 3), "mkdir": (cmd_mkdir, 2), "rm": (cmd_rm, 2), "mrd": (cmd_mrd, 2),
            "parts": (cmd_parts, 1), "mkscsi": (cmd_mkscsi, 2), "mkfs": (cmd_mkfs, 2), "mkminix": (cmd_mkminix, 2)}


def version():
    """The emulator release this copy belongs to: VERSION beside tools/."""
    try:
        with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "VERSION")) as f:
            return f.read().strip()
    except OSError:
        return "unknown"


def main(argv):
    if len(argv) >= 2 and argv[1] in ("version", "--version"):
        print(f"disklib {version()}")
        return 0
    if len(argv) >= 2 and argv[1] in ("help", "-h", "--help"):
        print(__doc__.strip())
        return 0
    if len(argv) < 2:
        print(usage_text(), file=sys.stderr)
        return 2
    if argv[1] not in COMMANDS:
        print(f"disklib: unknown command {argv[1]}\n\n{usage_text()}", file=sys.stderr)
        return 2
    fn, need = COMMANDS[argv[1]]
    args = {"pos": [], "lib": None, "prefix": [], "R": False, "v": False, "blocks": None, "name": None, "map": [], "time": None, "boot": None, "load": [], "f": False, "fix": False, "backup": None, "nobackup": False, "keepcase": False}
    it = iter(argv[2:])
    for a in it:
        if a == "--lib":
            args["lib"] = next(it, None)
        elif a == "--prefix":
            args["prefix"].append(next(it, ""))
        elif a == "--map":
            args["map"].append(next(it, ""))
        elif a == "--load":
            args["load"].append(next(it, ""))
        elif a in ("--blocks", "--name", "--time", "--boot"):
            args[a[2:]] = next(it, None)
        elif a in ("-R", "-r"):
            args["R"] = True
        elif a == "-f":
            args["f"] = True
        elif a == "-v":
            args["v"] = True
        elif a == "--fix":
            args["fix"] = True
        elif a == "--no-backup":
            args["nobackup"] = True
        elif a == "--keep-case":
            args["keepcase"] = True
        elif a == "--backup":
            args["backup"] = next(it, None)
        else:
            args["pos"].append(a)
    if len(args["pos"]) < need:
        print(command_usage(argv[1]), file=sys.stderr)
        return 2
    try:
        return fn(args)
    except FsError as e:
        print(f"disklib: {e}", file=sys.stderr)
        return 1
    except BrokenPipeError:
        return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
