#!/usr/bin/env python3
"""Recursive-descent Z80 listing of a ROM image, for reading firmware.

Run with the z80dis package (nothing to install):
  uv run --quiet --python 3.12 --with z80dis tools/z80list.py ROM [options]

Starts at the reset and interrupt vectors (0000, 0008 ... 0038, 0066) and any
--entry addresses, follows jumps and calls, and prints the code it reached
in address order, with labels on jump and call targets, the string an
operand points at, and the callers of each routine. Bytes it did not reach
are summarised as data.

  --base HEX        load address of the image (default 0)
  --end HEX         end of ROM: higher addresses are RAM, not traced (default: image end)
  --entry HEX,...   more entry points (jump tables, vectors in RAM)
  --table HEX:N     N two-byte little-endian code addresses at HEX (repeatable)
  --range HEX-HEX   print only this part of the listing
  --refs HEX,...    print only the instructions whose operand is one of these
  --strings         list the strings (5 or more printable bytes) and who uses them
"""
import re
import sys

from z80dis import z80

HEXNUM = re.compile(r"0x([0-9a-fA-F]+)")


def parse(argv):
    a = {"rom": None, "base": 0, "end": None, "entry": [], "table": [], "range": None, "refs": None, "strings": False}
    it = iter(argv)
    for x in it:
        if x == "--base":
            a["base"] = int(next(it), 16)
        elif x == "--end":
            a["end"] = int(next(it), 16)
        elif x == "--entry":
            a["entry"] += [int(v, 16) for v in next(it).split(",")]
        elif x == "--table":
            s, n = next(it).split(":")
            a["table"].append((int(s, 16), int(n)))
        elif x == "--range":
            lo, hi = next(it).split("-")
            a["range"] = (int(lo, 16), int(hi, 16))
        elif x == "--refs":
            a["refs"] = {int(v, 16) for v in next(it).split(",")}
        elif x == "--strings":
            a["strings"] = True
        elif a["rom"] is None:
            a["rom"] = x
        else:
            sys.exit(__doc__)
    if not a["rom"]:
        sys.exit(__doc__)
    return a


class Listing:
    def __init__(self, data, base):
        self.data, self.base = data, base
        self.end = base + len(data)
        self.insn = {}      # addr -> (length, text)
        self.labels = {}    # addr -> set of kinds ("call", "jump")
        self.callers = {}   # target -> [addr]
        self.operand = {}   # addr -> 16-bit operand value, for annotations

    def inrom(self, a):
        return self.base <= a < self.end

    def decode(self, a):
        chunk = self.data[a - self.base:a - self.base + 4]
        try:
            d = z80.decode(chunk, a)
            text = z80.disasm(chunk, a)
        except Exception:
            return None
        if d.len == 0:
            return None
        return d.len, text

    def trace(self, entries):
        todo = list(entries)
        while todo:
            a = todo.pop()
            while self.inrom(a) and a not in self.insn:
                got = self.decode(a)
                if not got:
                    break
                n, text = got
                self.insn[a] = (n, text)
                mnem = text.split()[0].upper()
                args = text[len(mnem):].strip()
                nums = [int(m, 16) for m in HEXNUM.findall(args)]
                if nums and (nums[-1] > 0xFF or mnem in ("JP", "JR", "CALL", "DJNZ")):
                    self.operand[a] = nums[-1]
                target = None
                if mnem in ("JP", "JR", "CALL", "DJNZ") and nums and "(" not in args:
                    target = nums[-1]
                elif mnem == "RST":
                    target = nums[-1] if nums else None
                if target is not None:
                    kind = "call" if mnem in ("CALL", "RST") else "jump"
                    self.labels.setdefault(target, set()).add(kind)
                    self.callers.setdefault(target, []).append(a)
                    if self.inrom(target):
                        todo.append(target)
                conditional = "," in args or mnem == "DJNZ"
                if mnem in ("RET", "RETI", "RETN") and not args:
                    break
                if mnem in ("JP", "JR") and (not conditional or args.startswith("(")):
                    break
                if mnem == "HALT":
                    break
                a += n

    def string_at(self, a):
        if not self.inrom(a):
            return None
        s = bytearray()
        for b in self.data[a - self.base:a - self.base + 60]:
            if b == 0 or b == 0x0D or b == 0x0A:
                break
            if not (0x20 <= b < 0x7F or b == 9):
                return None
            s.append(b)
        return s.decode() if len(s) >= 4 else None

    def label(self, a):
        return f"L{a:04X}"

    def line(self, a):
        n, text = self.insn[a]
        raw = " ".join(f"{b:02X}" for b in self.data[a - self.base:a - self.base + n])
        note = ""
        v = self.operand.get(a)
        if v is not None:
            s = self.string_at(v)
            if s and v not in self.insn:
                note = f'  ; "{s}"'
            elif v in self.labels:
                note = f"  ; {self.label(v)}"
        return f"  {a:04X}  {raw:<12} {text}{note}"

    def print(self, lo, hi):
        a = lo
        while a < hi:
            if a in self.labels:
                who = self.callers.get(a, [])
                frm = ", ".join(f"{c:04X}" for c in who[:8]) + (" ..." if len(who) > 8 else "")
                print(f"{self.label(a)}:  ; {'/'.join(sorted(self.labels[a]))} from {frm}")
            if a in self.insn:
                print(self.line(a))
                a += self.insn[a][0]
                continue
            b = a
            while b < hi and b not in self.insn and b not in self.labels:
                b += 1
            s = self.string_at(a)
            print(f"  {a:04X}  data, {b - a} bytes" + (f'  "{s}"' if s else ""))
            a = b


def main(argv):
    a = parse(argv)
    data = open(a["rom"], "rb").read()
    lst = Listing(data, a["base"])
    if a["end"]:
        lst.end = min(lst.end, a["end"])
    entries = [a["base"] + v for v in (0, 8, 0x10, 0x18, 0x20, 0x28, 0x30, 0x38, 0x66)
               if data[v] != 0xFF] + a["entry"]  # an erased vector is not code
    for start, n in a["table"]:
        for i in range(n):
            o = start - a["base"] + 2 * i
            t = data[o] | data[o + 1] << 8
            entries.append(t)
            lst.labels.setdefault(t, set()).add("table")
            lst.callers.setdefault(t, []).append(start + 2 * i)
    lst.trace(entries)
    if a["refs"] is not None:
        for addr in sorted(lst.insn):
            if lst.operand.get(addr) in a["refs"]:
                print(lst.line(addr))
        return 0
    if a["strings"]:
        users = {}
        for addr, v in lst.operand.items():
            users.setdefault(v, []).append(addr)
        o = 0
        while o < len(data):
            s = lst.string_at(a["base"] + o)
            if s and len(s) >= 5 and (a["base"] + o) not in lst.insn:
                u = ", ".join(f"{x:04X}" for x in users.get(a["base"] + o, []))
                print(f"  {a['base'] + o:04X}  {s!r}" + (f"  used at {u}" if u else ""))
                o += len(s)
            o += 1
        return 0
    lo, hi = a["range"] or (lst.base, lst.end)
    lst.print(lo, hi)
    covered = sum(n for n, _ in lst.insn.values())
    print(f"; {len(lst.insn)} instructions, {covered} of {len(data)} bytes reached as code", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
