#!/usr/bin/env python3
# Generates kernel/patches/0031 (applied after 0030): ginkgo camera power and
# CCI. Stock ginkgo dtbo (reference/stock-dt, fragments 12/45/46; the PM8008
# camera PMIC of the trinket reference board is disabled on ginkgo):
#   cam_avdd_fixed_regulator: 2.8 V switched by gpio131 (all sensors' AVDD)
#   CAM_VIO: PM6125 L12 1.8 V
# Usage: 0031-ginkgo-camera.py <kernel tree>
import sys
p = f"{sys.argv[1]}/arch/arm64/boot/dts/qcom/sm6125-xiaomi-ginkgo.dts"
s = open(p).read()
assert "cam_avdd" not in s
s += """
/* Cameras: CCI (camera I2C) and the common sensor AVDD switch */
/ {
\tcam_avdd_2p8: regulator-cam-avdd {
\t\tcompatible = "regulator-fixed";
\t\tregulator-name = "cam_avdd_2p8";
\t\tregulator-min-microvolt = <2800000>;
\t\tregulator-max-microvolt = <2800000>;
\t\tstartup-delay-us = <100>;
\t\tgpio = <&tlmm 131 GPIO_ACTIVE_HIGH>;
\t\tenable-active-high;
\t};
};

&cci {
\tstatus = "okay";
};
"""
open(p, "w").write(s)
print("patched")
