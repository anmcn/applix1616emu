"""Host serial port backend (--serial-a tty:DEVICE) and swapping serial devices.

usage: tty_test.py EMULATOR SCRATCH_DIR

A pty pair stands in for a serial port: the emulator opens the slave side as a
tty, and this script holds the master side as the far end of the cable. While
the emulator runs, the test checks that:

- the line settings the 1616 programs into the SCC (1616/OS "serial a .1200
  7 7 2 2") reach the device: speed and stop bits in its termios (a pty forces
  8 data bits and no parity, so those are checked in the backend's --log-io
  line);
- bytes pass both ways;
- "serial a unplug" on the control socket drops DCD and CTS as the 1616 sees
  them in RR0, and plugging the device back in ("serial a tty:...") restores
  the settings and lets output through again;
- the device's settings are put back when the emulator exits.

A pty has no modem lines, so while plugged in DCD and CTS read as on; those
are checked by hand on a real port (docs/emulator-design.md).
"""
import os
import re
import select
import subprocess
import sys
import termios
import time

emu, tmp = sys.argv[1], sys.argv[2]
CTL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "emu1616ctl")
sock, log = os.path.join(tmp, "tty.sock"), os.path.join(tmp, "tty.log")


def fail(msg):
    print("FAIL tty: " + msg)
    if p.poll() is None:
        p.kill()
    sys.exit(1)


def ctl(*args):
    r = subprocess.run([sys.executable, CTL, "-s", sock, *args], capture_output=True, text=True, timeout=20)
    if r.returncode:
        fail(f"emu1616ctl {' '.join(args)}: {r.stdout}{r.stderr}")
    return r.stdout


def expect(word, timeout=40):
    got = b""
    deadline = time.time() + timeout
    while word not in got and time.time() < deadline and p.poll() is None:
        r, _, _ = select.select([master], [], [], 0.2)
        if r:
            got += os.read(master, 256)
    if word not in got:
        fail(f"no {word.decode()} from the 1616 (got {got!r})")


master, slave = os.openpty()
name = os.ttyname(slave)
before = termios.tcgetattr(slave)
keys = r"serial a .1200 7 7 2 2\necho HELLO >sa:\n"
with open(log, "w") as f:
    p = subprocess.Popen([emu, "--headless", "--realtime", "--serial-a", "tty:" + name, "--log-io",
                          "--control", sock, "--seconds", "30", "--keys-at", "8", "--keys", keys],
                         stdout=f, stderr=f)
expect(b"HELLO")

iflag, oflag, cflag, lflag, ispeed, ospeed, cc = termios.tcgetattr(slave)
if ispeed != termios.B1200 or ospeed != termios.B1200:
    fail(f"speed {ispeed}/{ospeed}, want B1200")
if not cflag & termios.CSTOPB:
    fail("not 2 stop bits")
os.write(master, b"Z")  # the OS's receive interrupt reads it from the SCC
time.sleep(0.5)

# Pull the cable, then plug the same port back in.
if "serial A: unplugged" not in ctl("serial", "a", "unplug"):
    fail("unplug not reported")
ctl("type", r"echo AGAIN >sa:\n")  # held: no CTS while unplugged
time.sleep(1.5)
with open(log) as f:
    mark = len(f.read())
if "serial A: tty " + name not in ctl("serial", "a", "tty:" + name):
    fail("plugging the tty back in not reported")
expect(b"AGAIN")
if termios.tcgetattr(slave)[4] != termios.B1200:
    fail("settings not applied to the device plugged back in")

p.wait(timeout=60)
with open(log) as f:
    text = f.read()
if not re.search(r": 1200 baud \(SCC 1195\), 7E2$", text, re.M):
    fail("the backend was not set to 1200 baud, 7 data bits, even parity, 2 stop bits")
if not re.search(r"SCCA data r = 5a", text):
    fail("the 1616 did not read the byte sent to it")
rr0 = [int(v, 16) for v in re.findall(r"SCCA RR0 = ([0-9a-f]{2})", text[:mark])]
if not any(v & 0x28 == 0 for v in rr0):
    fail("RR0 never showed DCD and CTS off while unplugged")
if termios.tcgetattr(slave)[4] != before[4]:
    fail("the device's speed was not restored at exit")
print("ok")
