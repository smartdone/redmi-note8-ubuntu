#!/usr/bin/env python3
# Adds the camera-probe node (for ginkgo-camprobe.ko) to the ginkgo DT of a
# kernel tree that already has patches 0030/0031. Bring-up only: this is not
# a patch in kernel/patches/. Usage: add-probe-node.py <kernel tree>
import sys
p = f"{sys.argv[1]}/arch/arm64/boot/dts/qcom/sm6125-xiaomi-ginkgo.dts"
s = open(p).read()
if "ginkgo-camera-probe" in s:
    print("already there")
    sys.exit(0)
assert "cam_avdd_2p8" in s
s += """
/* bring-up only (tools/camera-probe) */
/ {
\tcamera-probe {
\t\tcompatible = "xiaomi,ginkgo-camera-probe";
\t\tclocks = <&gcc GCC_CAMSS_MCLK0_CLK>,
\t\t\t <&gcc GCC_CAMSS_MCLK1_CLK>,
\t\t\t <&gcc GCC_CAMSS_MCLK2_CLK>,
\t\t\t <&gcc GCC_CAMSS_MCLK3_CLK>;
\t\tclock-names = "mclk0", "mclk1", "mclk2", "mclk3";
\t\tpower-domains = <&gcc CAMSS_TOP_GDSC>;
\t\tvio-supply = <&vreg_l12a>;
\t\tvana-supply = <&cam_avdd_2p8>;
\t\tpinctrl-0 = <&cam_mclk0_default &cam_mclk1_default
\t\t\t     &cam_mclk2_default &cam_mclk3_default>;
\t\tpinctrl-names = "default";
\t};
};
"""
open(p, "w").write(s)
print("patched")
