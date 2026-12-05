#!/usr/bin/env python3
# Generates kernel/patches/0039 (after 0037): the depth camera, OmniVision
# OV02A10 (CCI0 0x3d, chip ID 0x2509). Stock ginkgo (camera_config.xml
# CameraId 1 "BACK_AUX", libmmcamera_ginkgo_ov02a10_*.so power-up):
#   DOVDD L12A, AVDD cam_avdd_2p8, power-down gpio46 (high = off; stock's
#   "CAM_RESET1"), MCLK2 24 MHz routed with CUSTOM1 gpio100 low / CUSTOM2
#   gpio101 high (see 0037), CSIPHY1 / CSID1, mount angle 90 (rotation 270).
# The mainline driver runs the sensor with 1 data lane at 390 MHz.
# Usage: 0039-ginkgo-ov02a10.py <kernel tree>
import sys
p = f"{sys.argv[1]}/arch/arm64/boot/dts/qcom/sm6125-xiaomi-ginkgo.dts"
s = open(p).read()
assert "cam_mclk2_front" in s and "ovti,ov02a10" not in s

def rep(old, new):
    global s
    assert s.count(old) == 1, old
    s = s.replace(old, new)

rep("""\t/* CSIPHY2 lanes:""", """\t/* MCLK2 routed to the depth camera (gpio101) */
\tcam_mclk2_depth: clock-cam-mclk2-depth {
\t\tcompatible = "gpio-gate-clock";
\t\tclocks = <&gcc GCC_CAMSS_MCLK2_CLK>;
\t\t#clock-cells = <0>;
\t\tenable-gpios = <&tlmm 101 GPIO_ACTIVE_HIGH>;
\t};

\t/* CSIPHY2 lanes:""")
rep("""\tports {
\t\tport@2 {""", """\tports {
\t\tport@1 {
\t\t\treg = <1>;

\t\t\tcamss_csiphy1_ep: endpoint {
\t\t\t\tclock-lanes = <7>;
\t\t\t\tdata-lanes = <0>;
\t\t\t\tremote-endpoint = <&ov02a10_ep>;
\t\t\t};
\t\t};

\t\tport@2 {""")
s += """
&cci_i2c0 {
\t/* depth, 2 MP */
\tcamera@3d {
\t\tcompatible = "ovti,ov02a10";
\t\treg = <0x3d>;

\t\tclocks = <&cam_mclk2_depth>;
\t\tclock-names = "eclk";
\t\tassigned-clocks = <&gcc GCC_CAMSS_MCLK2_CLK>;
\t\tassigned-clock-rates = <24000000>;

\t\tpowerdown-gpios = <&tlmm 46 GPIO_ACTIVE_HIGH>;

\t\tdovdd-supply = <&vreg_l12a>;
\t\tavdd-supply = <&cam_avdd_2p8>;

\t\torientation = <1>;
\t\trotation = <270>;

\t\tport {
\t\t\tov02a10_ep: endpoint {
\t\t\t\tdata-lanes = <1>;
\t\t\t\tlink-frequencies = /bits/ 64 <390000000>;
\t\t\t\tremote-endpoint = <&camss_csiphy1_ep>;
\t\t\t};
\t\t};
\t};
};
"""
open(p, "w").write(s)
print("patched")
