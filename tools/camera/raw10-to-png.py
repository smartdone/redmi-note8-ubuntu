#!/usr/bin/env python3
"""raw10-to-png.py RAW WIDTH HEIGHT [BAYER] [OUT.png]

Quick look at a MIPI RAW10 (packed, 4 pixels in 5 bytes) frame as captured
from a CAMSS RDI video node (v4l2-ctl --stream-to). Half-resolution RGB from
each 2x2 Bayer cell, gray-world white balance, gamma 2.2. BAYER is the
pattern of the top-left 2x2 cell: RGGB, GRBG, GBRG or BGGR (default GRBG).
The line stride is taken from the file size (one frame per file).
Needs numpy and Pillow."""
import sys

import numpy as np
from PIL import Image

path, w, h = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
bayer = (sys.argv[4] if len(sys.argv) > 4 else "GRBG").upper()
out = sys.argv[5] if len(sys.argv) > 5 else path.rsplit(".", 1)[0] + ".png"

data = np.fromfile(path, dtype=np.uint8)
stride = len(data) // h
assert stride >= w * 5 // 4, f"file too small for {w}x{h} RAW10"
rows = data[: stride * h].reshape(h, stride)[:, : w * 5 // 4]
g = rows.reshape(h, w // 4, 5).astype(np.uint16)
px = np.empty((h, w // 4, 4), np.uint16)
for i in range(4):
    px[:, :, i] = (g[:, :, i] << 2) | ((g[:, :, 4] >> (2 * i)) & 3)
img = px.reshape(h, w).astype(np.float32)

pos = [(0, 0), (0, 1), (1, 0), (1, 1)]
cell = {bayer[i]: pos[i] for i in range(4) if bayer[i] != "G"}
r = img[cell["R"][0]::2, cell["R"][1]::2]
b = img[cell["B"][0]::2, cell["B"][1]::2]
gpos = [pos[i] for i in range(4) if bayer[i] == "G"]
gr = (img[gpos[0][0]::2, gpos[0][1]::2] + img[gpos[1][0]::2, gpos[1][1]::2]) / 2

black = 64.0  # 10-bit sensor black level
rgb = np.stack([r, gr, b], axis=-1) - black
rgb = np.clip(rgb, 0, None)
means = rgb.reshape(-1, 3).mean(axis=0)
print(f"mean raw R/G/B: {means.round(1)}  max: {img.max():.0f}")
rgb *= means[1] / np.maximum(means, 1e-3)          # gray world
rgb /= max(np.percentile(rgb, 99.5), 1e-3)          # exposure
rgb = np.clip(rgb, 0, 1) ** (1 / 2.2)
Image.fromarray((rgb * 255).astype(np.uint8)).save(out)
print(f"wrote {out} ({rgb.shape[1]}x{rgb.shape[0]})")
