#!/bin/bash
# Edit step for kernel/patches/0035 (run in the kernel tree): adds
# drivers/media/i2c/ov13855.c (tools/patchgen/files/ov13855.c) with its
# Kconfig and Makefile entries.
set -e
cp /src/tools/patchgen/files/ov13855.c drivers/media/i2c/ov13855.c
python3 - <<'PY'
p = "drivers/media/i2c/Kconfig"
s = open(p).read()
old = "config VIDEO_OV13B10\n"
assert s.count(old) == 1
s = s.replace(old, """config VIDEO_OV13855
	tristate "OmniVision OV13855 sensor support"
	select V4L2_CCI_I2C
	help
	  This is a Video4Linux2 sensor driver for the OmniVision
	  OV13855 camera.

	  To compile this driver as a module, choose M here: the
	  module will be called ov13855.

""" + old)
open(p, "w").write(s)
p = "drivers/media/i2c/Makefile"
s = open(p).read()
old = "obj-$(CONFIG_VIDEO_OV13B10) += ov13b10.o\n"
assert s.count(old) == 1
s = s.replace(old, "obj-$(CONFIG_VIDEO_OV13855) += ov13855.o\n" + old)
open(p, "w").write(s)
PY
