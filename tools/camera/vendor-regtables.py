#!/usr/bin/env python3
# Dumps register tables from a Qualcomm mm-camera sensor library
# (libmmcamera_<sensor>.so): runs of struct camera_i2c_reg_array
# { uint16_t reg_addr; uint16_t reg_data; uint32_t delay; } in the data.
# Usage: vendor-regtables.py [--samsung] <lib.so> [min run length]
#   --samsung: any register address (Samsung sensors use 0x0000 and 0xfxxx
#   too); tables are then delimited by the all-zero padding between them.
import struct, sys

args = sys.argv[1:]
samsung = "--samsung" in args
args = [a for a in args if a != "--samsung"]
data = open(args[0], "rb").read()
minrun = int(args[1]) if len(args) > 1 else 4

def ok(off):
    a, d, delay = struct.unpack_from("<HHI", data, off)
    if samsung:
        return (a or d) and delay <= 10000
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
