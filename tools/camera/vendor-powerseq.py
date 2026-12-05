#!/usr/bin/env python3
# Dumps power-up/down sequences from a 32-bit Qualcomm mm-camera sensor
# library: runs of struct camera_power_setting
# { enum seq_type; uint16_t seq_val; long config_val; uint16_t delay; }
# (16 bytes each). Usage: vendor-powerseq.py <lib.so>
import struct, sys

TYPES = ["CLK", "GPIO", "VREG", "I2C_MUX", "I2C"]
GPIOS = ["RESET", "STANDBY", "AF_PWDM", "VIO", "VANA", "VDIG", "VAF",
         "FL_EN", "FL_NOW", "FL_RESET", "CUSTOM1", "CUSTOM2", "CUSTOM3"]
VREGS = ["VDIG", "VIO", "VANA", "VAF", "V_CUSTOM1", "V_CUSTOM2"]
data = open(sys.argv[1], "rb").read()

def rec(o):
    t, v, c, d = struct.unpack_from("<IH2xiH2x", data, o)
    if t == v == c == d == 0:
        return None
    if t > 4 or v > 12 or d > 1000 or not (-1 <= c <= 100000000):
        return None
    return t, v, c, d

o = 0
while o + 16 <= len(data):
    run = []
    p = o
    while p + 16 <= len(data) and (r := rec(p)) is not None:
        run.append(r)
        p += 16
    # a real sequence has a clock and a GPIO step in it
    if len(run) >= 4 and {0, 1, 2} <= {r[0] for r in run}:
        print(f"# sequence at 0x{o:x}")
        for t, v, c, d in run:
            name = (GPIOS[v] if t == 1 else VREGS[v] if t == 2 and v < 6 else str(v))
            val = {0: "LOW", 2: "HIGH"}.get(c, c) if t == 1 else c
            print(f"  {TYPES[t]:6} {name:9} {val!s:>10} delay {d}")
        o = p
        continue
    o += 4
