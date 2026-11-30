#!/usr/bin/python3
"""gpio-ctl.py CHIP FIFO LINE=VALUE...: hold several GPIOs as outputs via the
v2 chardev uAPI (Ubuntu's libgpiod 1.6 tools need the v1 uAPI, which this
kernel lacks) and change them later by writing "LINE=VALUE ..." lines to FIFO;
"quit" releases them. Example:
    sudo gpio-ctl.py gpiochip0 /run/gpioctl 41=1 48=0 &
    echo "48=1" | sudo tee /run/gpioctl"""
import fcntl, os, struct, sys

chip, fifo, pairs = sys.argv[1], sys.argv[2], sys.argv[3:]
lines = [int(p.split("=")[0]) for p in pairs]
values = [int(p.split("=")[1]) for p in pairs]
assert 0 < len(lines) <= 64


def bits(vals):
    return sum((v & 1) << i for i, v in enumerate(vals))


offsets = struct.pack("64I", *(lines + [0] * (64 - len(lines))))
consumer = b"gpio-ctl".ljust(32, b"\0")
mask = (1 << len(lines)) - 1
attr = struct.pack("IIQQ", 2, 0, bits(values), mask)   # OUTPUT_VALUES
attrs = attr + b"\0" * (24 * 9)
config = struct.pack("QI5I", 1 << 3, 1, 0, 0, 0, 0, 0) + attrs   # FLAG_OUTPUT
req = bytearray(offsets + consumer + config +
                struct.pack("II5Ii", len(lines), 0, 0, 0, 0, 0, 0, 0))
GET_LINE = (3 << 30) | (len(req) << 16) | (0xB4 << 8) | 0x07
SET_VALUES = (3 << 30) | (16 << 16) | (0xB4 << 8) | 0x0F
cfd = os.open(f"/dev/{chip}", os.O_RDWR)
fcntl.ioctl(cfd, GET_LINE, req)
lfd = struct.unpack_from("i", req, len(req) - 4)[0]
print(f"{chip}: holding {dict(zip(lines, values))}", flush=True)

if os.path.exists(fifo):
    os.unlink(fifo)
os.mkfifo(fifo, 0o600)
try:
    while True:
        with open(fifo) as f:
            for cmd in f:
                cmd = cmd.strip()
                if cmd == "quit":
                    sys.exit(0)
                for p in cmd.split():
                    ln, v = (int(x) for x in p.split("="))
                    values[lines.index(ln)] = v
                fcntl.ioctl(lfd, SET_VALUES, struct.pack("QQ", bits(values), mask))
                print(f"set {dict(zip(lines, values))}", flush=True)
finally:
    os.unlink(fifo)
