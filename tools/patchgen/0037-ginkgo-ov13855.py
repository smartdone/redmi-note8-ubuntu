#!/usr/bin/env python3
# Generates kernel/patches/0037 (after 0033): the front camera, OmniVision
# OV13855 (CCI1 0x36, chip ID 0xd855), sharing CSIPHY2 with the ultra-wide.
# Stock ginkgo (dtbo camera@2, libmmcamera_ginkgo_ov13855_*.so power-up):
#   reset gpio42, VDIG gpio49 (shared 1.2 V switch), AVDD cam_avdd_2p8,
#   DOVDD L12A, MCLK2 24 MHz, then CUSTOM1 gpio100 high / CUSTOM2 gpio101
#   low; mount angle 270 (rotation 90). The depth camera uses MCLK2 too and
#   sets gpio100 low / gpio101 high: the two GPIOs route MCLK2 to one of
#   them, modelled as gpio-gate clocks in front of GCC_CAMSS_MCLK2_CLK.
# gpio123 switches the CSIPHY2 lanes: low = front, high = ultra-wide (stock
# drives it high in the ultra-wide power-up). 0033 hogged it high; now it is
# a gpio-mux under a video-mux between the two sensors and CSIPHY2, so the
# camera chosen in libcamera selects it (link setup).
# Usage: 0037-ginkgo-ov13855.py <kernel tree>
import sys
p = f"{sys.argv[1]}/arch/arm64/boot/dts/qcom/sm6125-xiaomi-ginkgo.dts"
s = open(p).read()
assert "ovti,ov8856" in s and "ovti,ov13855" not in s

def rep(old, new):
    global s
    assert s.count(old) == 1, old
    s = s.replace(old, new)

# CSIPHY2 now connects to the video-mux output
rep("\t\t\t\tremote-endpoint = <&ov8856_ep>;\n",
    "\t\t\t\tremote-endpoint = <&cam_mux_out>;\n")
rep("\t\t\t\tremote-endpoint = <&camss_csiphy2_ep>;\n",
    "\t\t\t\tremote-endpoint = <&cam_mux_in_uw>;\n")
rep("""&tlmm {
\tcam-mipi-switch-hog {
\t\tgpio-hog;
\t\tgpios = <123 GPIO_ACTIVE_HIGH>;
\t\toutput-high;
\t\tline-name = "cam-mipi-sw-ultrawide";
\t};
};

""", "")

s += """
/ {
\t/* MCLK2 routed to the front camera (gpio100) */
\tcam_mclk2_front: clock-cam-mclk2-front {
\t\tcompatible = "gpio-gate-clock";
\t\tclocks = <&gcc GCC_CAMSS_MCLK2_CLK>;
\t\t#clock-cells = <0>;
\t\tenable-gpios = <&tlmm 100 GPIO_ACTIVE_HIGH>;
\t\t/* the MCLK2 pin, for both cameras on it */
\t\tpinctrl-0 = <&cam_mclk2_default>;
\t\tpinctrl-names = "default";
\t};

\t/* CSIPHY2 lanes: 0 = front camera, 1 = ultra-wide */
\tcam_mipi_mux: mux-controller-cam-mipi {
\t\tcompatible = "gpio-mux";
\t\t#mux-control-cells = <0>;
\t\tmux-gpios = <&tlmm 123 GPIO_ACTIVE_HIGH>;
\t};

\tvideo-mux-csiphy2 {
\t\tcompatible = "video-mux";
\t\tmux-controls = <&cam_mipi_mux>;
\t\t#address-cells = <1>;
\t\t#size-cells = <0>;

\t\tport@0 {
\t\t\treg = <0>;

\t\t\tcam_mux_in_front: endpoint {
\t\t\t\tremote-endpoint = <&ov13855_ep>;
\t\t\t};
\t\t};

\t\tport@1 {
\t\t\treg = <1>;

\t\t\tcam_mux_in_uw: endpoint {
\t\t\t\tremote-endpoint = <&ov8856_ep>;
\t\t\t};
\t\t};

\t\tport@2 {
\t\t\treg = <2>;

\t\t\tcam_mux_out: endpoint {
\t\t\t\tremote-endpoint = <&camss_csiphy2_ep>;
\t\t\t};
\t\t};
\t};
};

&cci_i2c1 {
\t/* front, 13 MP */
\tcamera@36 {
\t\tcompatible = "ovti,ov13855";
\t\treg = <0x36>;

\t\tclocks = <&cam_mclk2_front>;
\t\tassigned-clocks = <&gcc GCC_CAMSS_MCLK2_CLK>;
\t\tassigned-clock-rates = <24000000>;

\t\treset-gpios = <&tlmm 42 GPIO_ACTIVE_LOW>;

\t\tdovdd-supply = <&vreg_l12a>;
\t\tavdd-supply = <&cam_avdd_2p8>;
\t\tdvdd-supply = <&cam_vdig_1p2>;

\t\torientation = <0>;
\t\trotation = <90>;

\t\tport {
\t\t\tov13855_ep: endpoint {
\t\t\t\tdata-lanes = <1 2 3 4>;
\t\t\t\tlink-frequencies = /bits/ 64 <551000000 275500000>;
\t\t\t\tremote-endpoint = <&cam_mux_in_front>;
\t\t\t};
\t\t};
\t};
};
"""
open(p, "w").write(s)
print("patched")
