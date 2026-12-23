"""The SSDCC's Z8530 at Z80 ports 60-63 (docs/ssdcc-emulation.md, "Z8530").

  card_scc.py rom FILE     write a small Z80 ROM: it sends "B!" on channel B
                           (ports 60, 61), then echoes each byte received on
                           channel A (ports 62, 63) plus one.
  card_scc.py client PORT  connect to channel A over TCP, send "A1", expect "B2".
"""
import socket
import sys
import time


def rom():
    b = bytearray()
    lab, fix = {}, []

    def e(*x):
        b.extend(x)

    def here(n):
        lab[n] = len(b)

    def jr(op, n):
        e(op, 0)
        fix.append((len(b) - 1, n, 0))

    def addr(n):
        e(0, 0)
        fix.append((len(b) - 2, n, 1))

    def call(n):
        e(0xCD)
        addr(n)

    def putc(name, ctl):  # a = byte; waits for the transmit buffer, then sends
        here(name)
        e(0x47)
        here(name + "w")
        e(0xDB, ctl, 0xE6, 0x04)
        jr(0x28, name + "w")
        e(0x78, 0xD3, ctl + 1, 0xC9)

    e(0x31, 0xF0, 0x7F)  # ld sp,7FF0 (common RAM)
    # Channel A: hardware reset (WR9), then x16 clock, 1 stop bit, Rx 8 bits
    # enabled, Tx 8 bits enabled. Channel B: the same without the reset.
    for ctl, regs in ((0x62, ((9, 0xC0), (4, 0x44), (3, 0xC1), (5, 0x68))),
                      (0x60, ((4, 0x44), (3, 0xC1), (5, 0x68)))):
        for r, v in regs:
            e(0x3E, r, 0xD3, ctl, 0x3E, v, 0xD3, ctl)
    e(0x21)
    addr("msg")
    here("l")
    e(0x7E, 0xB7)
    jr(0x28, "echo")
    call("putb")
    e(0x23)
    jr(0x18, "l")
    here("echo")
    e(0xDB, 0x62, 0xE6, 0x01)
    jr(0x28, "echo")
    e(0xDB, 0x63, 0x3C)
    call("puta")
    jr(0x18, "echo")
    putc("puta", 0x62)
    putc("putb", 0x60)
    here("msg")
    e(*b"B!\n", 0)
    for at, n, kind in fix:
        if kind:
            b[at], b[at + 1] = lab[n] & 255, lab[n] >> 8
        else:
            b[at] = (lab[n] - (at + 1)) & 255
    return bytes(b)


if sys.argv[1] == "rom":
    open(sys.argv[2], "wb").write(rom())
    sys.exit(0)

port = int(sys.argv[2])
for _ in range(100):
    try:
        s = socket.create_connection(("127.0.0.1", port))
        break
    except OSError:
        time.sleep(0.1)
else:
    sys.exit(1)
s.settimeout(0.2)
s.sendall(b"A1")
data = b""
t0 = time.time()
while time.time() - t0 < 20 and len(data) < 2:
    try:
        data += s.recv(16)
    except socket.timeout:
        pass
sys.exit(0 if data == b"B2" else 1)
