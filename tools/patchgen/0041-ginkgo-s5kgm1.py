#!/usr/bin/env python3
# Generates kernel/patches/0041 (after 0039): the main camera, Samsung
# S5KGM1 48 MP (CCI0 0x2d, chip ID 0x08d1). Stock ginkgo (dtbo camera@0,
# libmmcamera_ginkgo_s5kgm1_*.so power-up):
#   reset gpio48, VANA gpio41 (2.8 V switch fed from cam_avdd_2p8), VDIG
#   gpio119 (1.1 V), DOVDD L12A, VAF gpio86 (2.8 V, also the macro camera's
#   AF supply), MCLK0 24 MHz, CSIPHY0 / CSID0 4 lanes, mount angle 90
#   (rotation 270).
# Usage: 0041-ginkgo-s5kgm1.py <kernel tree>
import sys
p = f"{sys.argv[1]}/arch/arm64/boot/dts/qcom/sm6125-xiaomi-ginkgo.dts"
s = open(p).read()
assert "ovti,ov02a10" in s and "samsung,s5kgm1" not in s

def rep(old, new):
    global s
    assert s.count(old) == 1, old
    s = s.replace(old, new)

rep("""\tports {
\t\tport@1 {""", """\tports {
\t\tport@0 {
\t\t\treg = <0>;

\t\t\tcamss_csiphy0_ep: endpoint {
\t\t\t\tclock-lanes = <7>;
\t\t\t\tdata-lanes = <0 1 2 3>;
\t\t\t\tremote-endpoint = <&s5kgm1_ep>;
\t\t\t};
\t\t};

\t\tport@1 {""")

s += """
/ {
\tcam_main_vana: regulator-cam-main-vana {
\t\tcompatible = "regulator-fixed";
\t\tregulator-name = "cam_main_vana";
\t\tregulator-min-microvolt = <2800000>;
\t\tregulator-max-microvolt = <2800000>;
\t\tgpio = <&tlmm 41 GPIO_ACTIVE_HIGH>;
\t\tenable-active-high;
\t\tvin-supply = <&cam_avdd_2p8>;
\t};

\tcam_main_vdig: regulator-cam-main-vdig {
\t\tcompatible = "regulator-fixed";
\t\tregulator-name = "cam_main_vdig";
\t\tregulator-min-microvolt = <1100000>;
\t\tregulator-max-microvolt = <1100000>;
\t\tgpio = <&tlmm 119 GPIO_ACTIVE_HIGH>;
\t\tenable-active-high;
\t};

\tcam_vaf_2p8: regulator-cam-vaf {
\t\tcompatible = "regulator-fixed";
\t\tregulator-name = "cam_vaf_2p8";
\t\tregulator-min-microvolt = <2800000>;
\t\tregulator-max-microvolt = <2800000>;
\t\tgpio = <&tlmm 86 GPIO_ACTIVE_HIGH>;
\t\tenable-active-high;
\t};
};

&cci_i2c0 {
\t/* main, 48 MP */
\tcamera@2d {
\t\tcompatible = "samsung,s5kgm1";
\t\treg = <0x2d>;

\t\tclocks = <&gcc GCC_CAMSS_MCLK0_CLK>;
\t\tassigned-clocks = <&gcc GCC_CAMSS_MCLK0_CLK>;
\t\tassigned-clock-rates = <24000000>;

\t\treset-gpios = <&tlmm 48 GPIO_ACTIVE_LOW>;
\t\tpinctrl-0 = <&cam_mclk0_default>;
\t\tpinctrl-names = "default";

\t\tvddio-supply = <&vreg_l12a>;
\t\tvdda-supply = <&cam_main_vana>;
\t\tvddd-supply = <&cam_main_vdig>;
\t\tafvdd-supply = <&cam_vaf_2p8>;

\t\torientation = <1>;
\t\trotation = <270>;

\t\tport {
\t\t\ts5kgm1_ep: endpoint {
\t\t\t\tdata-lanes = <1 2 3 4>;
\t\t\t\tlink-frequencies = /bits/ 64 <576000000>;
\t\t\t\tremote-endpoint = <&camss_csiphy0_ep>;
\t\t\t};
\t\t};
\t};
};
"""
open(p, "w").write(s)
print("patched")
