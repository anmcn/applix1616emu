"""Connect to the emulator's TCP serial channel, wait for the prompt, type 'help'."""
import socket
import sys
import time

port = int(sys.argv[1])
for _ in range(50):
    try:
        s = socket.create_connection(("127.0.0.1", port))
        break
    except OSError:
        time.sleep(0.1)
else:
    sys.exit(1)

s.settimeout(0.2)
data = b""
sent = False
t0 = time.time()
while time.time() - t0 < 60:
    try:
        data += s.recv(4096)
    except socket.timeout:
        pass
    if not sent and b"/rd>" in data:
        s.sendall(b"help\r")
        sent = True
    if sent and b"Inbuilt commands" in data:
        sys.exit(0)
sys.exit(1)
