#!/usr/bin/env python3
# Generates kernel/patches/0033 (applied after 0031/0032): ginkgo CAMSS and the
# ultra-wide camera, OmniVision OV8856 (identified on the phone: CCI1 0x10,
# chip ID 0x00885a). Stock ginkgo (dtbo fragment 46 camera@3,
# vendor camera_config.xml CameraId 3 "G_AUX"):
#   MCLK1 (gpio35), reset gpio45 (active low), VDIG gpio49 (1.2 V switch,
#   shared with the front camera), AVDD cam_avdd_2p8, DOVDD L12A,
#   CSIPHY2 / CSID2, 4 data lanes, mount angle 90.
# Android's mount angle is the clockwise correction for the image, DT/libcamera
# "rotation" the counter-clockwise rotation of the camera: 90 -> 270 (with
# 90 the preview in GNOME Snapshot is upside down).
# The mainline OV8856 register tables are for a 19.2 MHz clock, which MCLK1
# can produce from the crystal (stock ran it at 24 MHz with its own tables).
# CSID supplies (vdda, vdd_sec): L18A 1.2 V as on stock.
# gpio123 ("CAM_CUSTOM1" of camera@3) switches the CSIPHY2 MIPI lanes between
# the front camera (low) and the ultra-wide (high): with it low the VFE gets
# no frames. Hogged high until the front camera is added (then a video-mux).
# Usage: 0033-ginkgo-ov8856.py <kernel tree>
import sys
p = f"{sys.argv[1]}/arch/arm64/boot/dts/qcom/sm6125-xiaomi-ginkgo.dts"
s = open(p).read()
assert "cam_avdd_2p8" in s and "ovti,ov8856" not in s
s += """
/ {
\tcam_vdig_1p2: regulator-cam-vdig {
\t\tcompatible = "regulator-fixed";
\t\tregulator-name = "cam_vdig_1p2";
\t\tregulator-min-microvolt = <1200000>;
\t\tregulator-max-microvolt = <1200000>;
\t\tstartup-delay-us = <100>;
\t\tgpio = <&tlmm 49 GPIO_ACTIVE_HIGH>;
\t\tenable-active-high;
\t};
};

&camss {
\tvdda-supply = <&vreg_l18a>;
\tvdd_sec-supply = <&vreg_l18a>;
\tstatus = "okay";

\tports {
\t\tport@2 {
\t\t\treg = <2>;

\t\t\tcamss_csiphy2_ep: endpoint {
\t\t\t\tclock-lanes = <7>;
\t\t\t\tdata-lanes = <0 1 2 3>;
\t\t\t\tremote-endpoint = <&ov8856_ep>;
\t\t\t};
\t\t};
\t};
};

&tlmm {
\tcam-mipi-switch-hog {
\t\tgpio-hog;
\t\tgpios = <123 GPIO_ACTIVE_HIGH>;
\t\toutput-high;
\t\tline-name = "cam-mipi-sw-ultrawide";
\t};
};

&cci_i2c1 {
\t/* ultra-wide, 8 MP */
\tcamera@10 {
\t\tcompatible = "ovti,ov8856";
\t\treg = <0x10>;

\t\tclocks = <&gcc GCC_CAMSS_MCLK1_CLK>;
\t\tclock-names = "xvclk";
\t\tassigned-clocks = <&gcc GCC_CAMSS_MCLK1_CLK>;
\t\tassigned-clock-rates = <19200000>;

\t\treset-gpios = <&tlmm 45 GPIO_ACTIVE_LOW>;
\t\tpinctrl-0 = <&cam_mclk1_default>;
\t\tpinctrl-names = "default";

\t\tdovdd-supply = <&vreg_l12a>;
\t\tavdd-supply = <&cam_avdd_2p8>;
\t\tdvdd-supply = <&cam_vdig_1p2>;

\t\torientation = <1>;
\t\trotation = <270>;

\t\tport {
\t\t\tov8856_ep: endpoint {
\t\t\t\tdata-lanes = <1 2 3 4>;
\t\t\t\tlink-frequencies = /bits/ 64 <360000000 180000000>;
\t\t\t\tremote-endpoint = <&camss_csiphy2_ep>;
\t\t\t};
\t\t};
\t};
};
"""
open(p, "w").write(s)
print("patched")
