"""Disk changes through the control socket.

usage: control_test.py SERIAL_PORT CONTROL_SOCKET IMAGE_A01 IMAGE_A13

The emulator runs with the SSDCC fitted (fd0 and hd0 empty), serial A on TCP
and --control. With a disk controller fitted the OS keeps the console on the
video display, so commands are typed through the control socket and their
output and errors redirected to serial A (">sa: }sa:"). Every disk change goes
through tools/emu1616ctl. Floppy changes must be seen by the OS without a
reset; a hard disk change must wait for "reset cold".
"""
import os
import re
import socket
import subprocess
import sys
import time

port, sock, a01, a13 = int(sys.argv[1]), sys.argv[2], sys.argv[3], sys.argv[4]
CTL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "emu1616ctl")


def fail(msg):
    print("FAIL control: " + msg)
    sys.exit(1)


def ctl(*args, expect_ok=True):
    r = subprocess.run([sys.executable, CTL, "-s", sock, *args], capture_output=True, text=True, timeout=20)
    if (r.returncode == 0) != expect_ok:
        fail(f"emu1616ctl {' '.join(args)}: status {r.returncode}: {r.stdout}{r.stderr}")
    return r.stdout + r.stderr


def status():
    st = ctl("status")
    return float(re.search(r"time: ([0-9.]+) s", st).group(1)), int(re.search(r"keys queued: (\d+)", st).group(1)), st


def wait_until(t):
    while status()[0] < t:
        time.sleep(0.05)


def wait_emulated(seconds):
    """Lets the OS's 2 s idle timer run out, so it re-reads the root block."""
    wait_until(status()[0] + seconds)


for _ in range(100):
    try:
        s = socket.create_connection(("127.0.0.1", port))
        break
    except OSError:
        time.sleep(0.1)
else:
    fail("no serial connection")
s.settimeout(0.2)


def run(cmd, done):
    """Type cmd with output and errors sent to serial A; read until regex done."""
    ctl("type", cmd + " >sa: }sa:\\n")
    data = b""
    t0 = time.time()
    while time.time() - t0 < 60:
        try:
            data += s.recv(4096)
        except socket.timeout:
            pass
        text = data.decode(errors="replace")
        if re.search(done, text):
            return text
    fail(f"{cmd}: no {done!r} on serial A; got {data[-300:]!r}")


LISTED = r"\d+ total"
ERROR = r"I/O error"

# The boot spends about 10 s retrying /h0 (empty) for mrdrivers; let it finish.
wait_until(25)
_, _, st = status()
if "fd0: empty" not in st or "hd0: empty" not in st:
    fail("status does not show empty units:\n" + st)

# Floppy inserted after boot: listed at once.
ctl("insert", "fd0", a01)
out = run("dir /f0", LISTED)
if "autoexec.shell" not in out:
    fail("A01 not listed after insert:\n" + out)

# Floppy swapped: the OS notices the new root block by itself.
ctl("insert", "fd0", a13)
wait_emulated(3)
out = run("dir /f0", LISTED)
if "epv1_7" not in out or "autoexec.shell" in out:
    fail("swap to A13 not seen:\n" + out)

# Ejected: the controller's "not ready" message.
ctl("eject", "fd0")
wait_emulated(3)
out = run("dir /f0", ERROR)
if "No /RDY" not in out:
    fail("eject not seen:\n" + out)

# Refusals.
ctl("insert", "fd0", "/nonexistent/disk.raw", expect_ok=False)
ctl("insert", "zz0", a01, expect_ok=False)
ctl("frobnicate", expect_ok=False)

# Hard disk: held until a cold reset, then installed as /h0 at start-up.
msg = ctl("insert", "hd0", a13)
if "next cold reset" not in msg:
    fail("hd0 change was not held: " + msg)
if "hd0: empty" not in status()[2]:
    fail("hd0 changed before the reset")
ctl("reset", "cold")
wait_emulated(20)
if "hd0: /" not in status()[2]:
    fail("hd0 not attached after the cold reset")
out = run("dir /h0", LISTED)
if "epv1_7" not in out:
    fail("A13 not listed as /h0 after the cold reset:\n" + out)

