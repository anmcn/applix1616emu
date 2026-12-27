"""Keep the changes to a compressed image: emu1616ctl save-image.

usage: save_image_test.py EMU TMPDIR BOOT_ZIP SCSI_GZ VOLUME

1. A zipped boot floppy (BOOT_ZIP, unpacked into memory): write a file, save
   the image to a plain file, write a second file. The saved file must hold
   both (the unit switched to it), the zip must be unchanged, a second save
   to the same name must be refused without -f, and the settings must name
   the new file.
2. A gzipped SCSI drive (SCSI_GZ, two partitions): the same with scsi0, and
   a drive built from volume files (VOLUME, on ID 1) must be refused.

Commands are typed through the control socket; the emulator runs headless
at full speed, and emulated time is read from "status".
"""
import hashlib
import os
import re
import subprocess
import sys
import time

emu, tmp, boot_zip, scsi_gz, volume = sys.argv[1:6]
HERE = os.path.dirname(os.path.abspath(__file__))
CTL = os.path.join(HERE, "..", "tools", "emu1616ctl")
DL = os.path.join(HERE, "..", "tools", "disklib.py")
sock = os.path.join(tmp, "si.ctl")


def fail(msg):
    print("FAIL save-image: " + msg)
    sys.exit(1)


def ctl(*args, expect_ok=True):
    r = subprocess.run([sys.executable, CTL, "-s", sock, *args], capture_output=True, text=True, timeout=30)
    if (r.returncode == 0) != expect_ok:
        fail(f"emu1616ctl {' '.join(args)}: status {r.returncode}: {r.stdout}{r.stderr}")
    return r.stdout + r.stderr


def now():
    return float(re.search(r"time: ([0-9.]+) s", ctl("status")).group(1))


def wait_emulated(seconds):
    end = now() + seconds
    while now() < end:
        time.sleep(0.05)


def run(args):
    p = subprocess.Popen([emu, "--headless", "--control", sock, "--seconds", "100000", *args],
                         stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    for _ in range(200):
        if os.path.exists(sock):
            return p
        time.sleep(0.05)
    p.kill()
    fail("no control socket")


def stop(p):
    p.terminate()  # the emulator removes its socket on SIGTERM
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()


def ls(image):
    return subprocess.run([sys.executable, DL, "ls", image, "/"], capture_output=True, text=True).stdout


def md5(path):
    return hashlib.md5(open(path, "rb").read()).hexdigest()


# 1. Floppy
before = md5(boot_zip)
saved = os.path.join(tmp, "saved fd0.raw")  # a space in the name
p = run(["--fd0", boot_zip])
try:
    wait_emulated(25)
    ctl("type", "copy /f0/mrdrivers /f0/one\\n")
    wait_emulated(10)
    out = ctl("save-image", "fd0", saved)
    if "uses from now on" not in out:
        fail("fd0: " + out)
    ctl("save-image", "fd0", saved, expect_ok=False)
    if os.path.abspath(saved) not in ctl("get", "fd0"):
        fail("the settings do not name the saved file")
    ctl("type", "copy /f0/mrdrivers /f0/two\\n")
    wait_emulated(10)
finally:
    stop(p)
names = ls(saved)
if "/one" not in names or "/two" not in names:
    fail("the saved floppy does not hold both files:\n" + names)
if md5(boot_zip) != before:
    fail("the zip changed")

# 2. SCSI
saved = os.path.join(tmp, "saved-sd.img")
p = run(["--scsi", "0=" + scsi_gz, "--scsi", "1=parts:" + volume])
try:
    wait_emulated(15)
    ctl("type", "copy /s1/grep.xrel /s0/g1.xrel\\n")
    wait_emulated(8)
    out = ctl("save-image", "scsi0", saved)
    if "uses from now on" not in out:
        fail("scsi0: " + out)
    if "volume files" not in ctl("save-image", "scsi1", os.path.join(tmp, "no.img"), expect_ok=False):
        fail("parts: drive not refused")
    ctl("type", "copy /s0/g1.xrel /s0/g2.xrel\\n")
    wait_emulated(8)
finally:
    stop(p)
names = ls(saved + "@0")
if "/g1.xrel" not in names or "/g2.xrel" not in names:
    fail("the saved drive does not hold both files:\n" + names)
print("ok")
