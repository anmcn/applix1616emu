"""Serial mouse packets (--serial-a mouse and mouse:ms).

usage: mouse_test.py EMULATOR SCRATCH_DIR

Runs the emulator headless with the mouse on serial A, moves it through the
control socket, and reads the bytes the 1616 takes from the SCC out of the
--log-io output (the OS's serial interrupt reads them whether or not a program
is waiting). Checks both protocols, that large moves are split into packets
without losing any movement, and that nothing is sent while the mouse is still.
"""
import os
import re
import subprocess
import sys
import time

emu, tmp = sys.argv[1], sys.argv[2]
CTL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "emu1616ctl")


def fail(msg):
    print("FAIL mouse: " + msg)
    sys.exit(1)


def run(spec, moves):
    sock, log = os.path.join(tmp, "mouse.sock"), os.path.join(tmp, "mouse.log")

    def ctl(*args):
        r = subprocess.run([sys.executable, CTL, "-s", sock, *args], capture_output=True, text=True, timeout=20)
        if r.returncode:
            fail(f"emu1616ctl {' '.join(args)}: {r.stdout}{r.stderr}")
        return r.stdout

    def wait_until(t):
        while float(re.search(r"time: ([0-9.]+) s", ctl("status")).group(1)) < t:
            time.sleep(0.05)

    with open(log, "w") as f:
        p = subprocess.Popen([emu, "--headless", "--serial-a", spec, "--control", sock, "--log-io",
                              "--seconds", "100000"], stdout=f, stderr=subprocess.STDOUT)
    try:
        for _ in range(100):
            if os.path.exists(sock):
                break
            time.sleep(0.1)
        else:
            fail("no control socket")
        t = 10.0
        wait_until(t)
        for m in moves:
            ctl("mouse", *[str(v) for v in m])
            t += 0.5
            wait_until(t)
    finally:
        p.kill()
        p.wait()
    return [int(b, 16) for b in re.findall(r"SCCA data r = ([0-9a-f]{2})", open(log).read())]


def s8(b):
    return b - 256 if b > 127 else b


# Mouse Systems: 5-byte packets, buttons active low, y positive up.
got = run("mouse", [(10, -5, 1), (300, 0, 0), (0, 0, 6), (0, 0, 0)])
pk = [got[i:i + 5] for i in range(0, len(got), 5)]
if len(got) % 5 or any(p[0] & 0xF8 != 0x80 for p in pk):
    fail(f"Mouse Systems framing: {bytes(got).hex(' ')}")
if pk[0] != [0x83, 10, 5, 0, 0]:
    fail(f"first packet {bytes(pk[0]).hex(' ')}, want 83 0a 05 00 00 (left down, right 10, up 5)")
if sum(s8(p[1]) + s8(p[3]) for p in pk) != 310 or sum(s8(p[2]) + s8(p[4]) for p in pk) != 5:
    fail(f"movement lost: {bytes(got).hex(' ')}")
if [p[0] for p in pk[-2:]] != [0x84, 0x87]:
    fail(f"middle+right then release: {bytes(got).hex(' ')}")

# Microsoft: 3-byte packets, 7 bits, sync bit 6 on the first byte only, y down.
got = run("mouse:ms", [(-70, 20, 1), (0, 0, 2), (0, 0, 0)])
pk = [got[i:i + 3] for i in range(0, len(got), 3)]
if len(got) % 3 or any(p[0] & 0xC0 != 0x40 or p[1] & 0xC0 or p[2] & 0xC0 for p in pk):
    fail(f"Microsoft framing: {bytes(got).hex(' ')}")
dx = ((pk[0][0] & 3) << 6 | pk[0][1]) - (256 if pk[0][0] & 2 else 0)
dy = ((pk[0][0] >> 2 & 3) << 6 | pk[0][2]) - (256 if pk[0][0] & 8 else 0)
if (dx, dy, pk[0][0] & 0x30) != (-70, 20, 0x20):
    fail(f"first packet {bytes(pk[0]).hex(' ')}: dx {dx} dy {dy}")
if pk[1][0] & 0x30 != 0x30 or pk[2][0] & 0x30:
    fail(f"middle should press both buttons, then release: {bytes(got).hex(' ')}")
print("ok")
