#!/usr/bin/env python3
# Dumps register tables from a Qualcomm mm-camera sensor library
# (libmmcamera_<sensor>.so): runs of struct camera_i2c_reg_array
# { uint16_t reg_addr; uint16_t reg_data; uint32_t delay; } in the data.
# Usage: vendor-regtables.py <lib.so> [min run length]
import struct, sys

data = open(sys.argv[1], "rb").read()
minrun = int(sys.argv[2]) if len(sys.argv) > 2 else 4

def ok(off):
    a, d, delay = struct.unpack_from("<HHI", data, off)
    return 0x0100 <= a <= 0x7fff and d <= 0xffff and delay <= 1000

off = 0
while off + 8 <= len(data):
    if off % 4 == 0 and ok(off):
        run = []
        o = off
        while o + 8 <= len(data) and ok(o):
            run.append(struct.unpack_from("<HHI", data, o))
            o += 8
        if len(run) >= minrun:
            print(f"# table at 0x{off:x}, {len(run)} entries")
            for a, d, delay in run:
                print(f"0x{a:04x} 0x{d:02x}" + (f" delay {delay}" if delay else ""))
            off = o
            continue
    off += 4
