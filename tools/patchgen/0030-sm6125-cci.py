#!/usr/bin/env python3
# Generates kernel/patches/0030: SM6125 camera control interface (CCI, the
# camera I2C controller) and the camera pin states (CCI0/1, MCLK0-3).
# Stock trinket DT (reference/stock-dt): qcom,cci@5c0c000, SPI 207, clocks
# camss_top_ahb / cci_ahb / cci (37.5 MHz), power domain camss_top_gdsc,
# pins gpio37/38 (CCI0), gpio39/40 (CCI1) with pull-up, MCLK0-3 on
# gpio34/35/36/44. The camera block is the SDM660 one at another base
# address; node layout as in sdm630.dtsi (qcom,msm8996-cci).
# Usage: 0030-sm6125-cci.py <kernel tree>
import sys
p = f"{sys.argv[1]}/arch/arm64/boot/dts/qcom/sm6125.dtsi"
s = open(p).read()

anchor = "\t\t\tqup_i2c0_default: qup-i2c0-default-state {\n"
assert s.count(anchor) == 1
pins = ""
for n, gpios in ((0, '"gpio37", "gpio38"'), (1, '"gpio39", "gpio40"')):
    pins += f"""\t\t\tcci{n}_default: cci{n}-default-state {{
\t\t\t\tpins = {gpios};
\t\t\t\tfunction = "cci_i2c";
\t\t\t\tdrive-strength = <2>;
\t\t\t\tbias-pull-up;
\t\t\t}};

"""
for n, gpio in enumerate((34, 35, 36, 44)):
    pins += f"""\t\t\tcam_mclk{n}_default: cam-mclk{n}-default-state {{
\t\t\t\tpins = "gpio{gpio}";
\t\t\t\tfunction = "cam_mclk";
\t\t\t\tdrive-strength = <2>;
\t\t\t\tbias-disable;
\t\t\t}};

"""
s = s.replace(anchor, pins + anchor)

anchor = "\t\tmdss: display-subsystem@5e00000 {\n"
assert s.count(anchor) == 1
s = s.replace(anchor, """\t\tcci: cci@5c0c000 {
\t\t\tcompatible = "qcom,msm8996-cci";
\t\t\treg = <0x0 0x05c0c000 0x0 0x1000>;
\t\t\tinterrupts = <GIC_SPI 207 IRQ_TYPE_EDGE_RISING>;

\t\t\tclocks = <&gcc GCC_CAMSS_TOP_AHB_CLK>,
\t\t\t\t <&gcc GCC_CAMSS_CCI_AHB_CLK>,
\t\t\t\t <&gcc GCC_CAMSS_CCI_CLK>;
\t\t\tclock-names = "camss_top_ahb",
\t\t\t\t      "cci_ahb",
\t\t\t\t      "cci";
\t\t\tassigned-clocks = <&gcc GCC_CAMSS_CCI_CLK>;
\t\t\tassigned-clock-rates = <37500000>;

\t\t\tpower-domains = <&gcc CAMSS_TOP_GDSC>;

\t\t\tpinctrl-0 = <&cci0_default &cci1_default>;
\t\t\tpinctrl-names = "default";

\t\t\t#address-cells = <1>;
\t\t\t#size-cells = <0>;

\t\t\tstatus = "disabled";

\t\t\tcci_i2c0: i2c-bus@0 {
\t\t\t\treg = <0>;
\t\t\t\tclock-frequency = <400000>;
\t\t\t\t#address-cells = <1>;
\t\t\t\t#size-cells = <0>;
\t\t\t};

\t\t\tcci_i2c1: i2c-bus@1 {
\t\t\t\treg = <1>;
\t\t\t\tclock-frequency = <400000>;
\t\t\t\t#address-cells = <1>;
\t\t\t\t#size-cells = <0>;
\t\t\t};
\t\t};

""" + anchor)
open(p, "w").write(s)
print("patched")
