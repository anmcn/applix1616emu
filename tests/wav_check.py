"""Check the boot beep in a stereo WAV file from --wav: audible, expected pitch.

Usage: wav_check.py FILE EXPECTED_HZ

The OS beep selects analogue output 0, which the schematics show as the right
audio channel, so the right channel carries the tone and the left is silent.
The beep table holds 16 sine cycles in 128 entries and is played at
E clock / (2 * (32 + 2)) samples/s. The E clock is 750 kHz at 7.5 MHz, so the
pitch is about 1378 Hz. The start-up beep is also what the OS times to find the
CPU speed, and it still assumes 7.5 MHz when it plays it, so on a 15 MHz
machine (E clock 1.5 MHz) it sounds twice as high, about 2756 Hz.
"""
import struct
import sys
import wave

want = float(sys.argv[2])
w = wave.open(sys.argv[1])
if w.getnchannels() != 2:
    sys.exit("expected stereo, got %d channels" % w.getnchannels())
rate = w.getframerate()
n = w.getnframes()
d = struct.unpack("<%dh" % (2 * n), w.readframes(n))
left, right = d[0::2], d[1::2]

if max(abs(x) for x in left) > 100:
    sys.exit("left channel is not silent (peak %d)" % max(abs(x) for x in left))

loud = [i for i, x in enumerate(right) if abs(x) > 100]
if len(loud) < 1000:
    sys.exit("no beep on the right channel: %d loud samples" % len(loud))
seg = right[loud[0]:loud[-1] + 1]

rises, state = [], False
for i, x in enumerate(seg):
    if not state and x > 40:
        state = True
        rises.append(i)
    elif state and x < -40:
        state = False
if len(rises) < 20:
    sys.exit("too few cycles: %d" % len(rises))
freq = (len(rises) - 1) / ((rises[-1] - rises[0]) / rate)
dur = len(seg) / rate
print("right channel %.0f Hz, %.2f s" % (freq, dur))
if not 0.95 * want <= freq <= 1.05 * want:
    sys.exit("pitch %.0f Hz, expected about %.0f Hz" % (freq, want))
if not 0.05 <= dur <= 0.3:
    sys.exit("duration %.2f s outside 0.05..0.3" % dur)
