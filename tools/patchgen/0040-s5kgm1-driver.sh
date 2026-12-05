#!/bin/bash
# Edit step for kernel/patches/0040 (run in the kernel tree): adds
# drivers/media/i2c/s5kgm1.c (tools/patchgen/files/s5kgm1.c) with its
# Kconfig and Makefile entries.
set -e
cp /src/tools/patchgen/files/s5kgm1.c drivers/media/i2c/s5kgm1.c
python3 - <<'PY'
p = "drivers/media/i2c/Kconfig"
s = open(p).read()
old = "config VIDEO_S5K5BAF\n"
assert s.count(old) == 1
s = s.replace(old, """config VIDEO_S5KGM1
	tristate "Samsung S5KGM1 sensor support"
	select V4L2_CCI_I2C
	help
	  This is a V4L2 sensor driver for the Samsung S5KGM1 (ISOCELL GM1)
	  48 MP camera sensor.

	  To compile this driver as a module, choose M here: the
	  module will be called s5kgm1.

""" + old)
open(p, "w").write(s)
p = "drivers/media/i2c/Makefile"
s = open(p).read()
old = "obj-$(CONFIG_VIDEO_S5K5BAF) += s5k5baf.o\n"
assert s.count(old) == 1
s = s.replace(old, old + "obj-$(CONFIG_VIDEO_S5KGM1) += s5kgm1.o\n")
open(p, "w").write(s)
PY
