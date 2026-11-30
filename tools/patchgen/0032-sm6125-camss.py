#!/usr/bin/env python3
# Generates kernel/patches/0032 (applied after 0030): SM6125 camera subsystem
# (CAMSS: 3 CSIPHY, 4 CSID, ISPIF, 2 VFE).
# The block is the SDM660 one (stock trinket DT: csiphy-v3.5, csid-v5.0,
# ispif-v3.0, vfe48, same register offsets from base 0x5c00000 instead of
# 0xca00000), so the node uses the existing qcom,sdm660-camss driver data;
# only the clocks differ: SM6125 has them in GCC, not in an MMCC.
#   SDM660 clock name -> SM6125 GCC clock
#   ahb                   -> GCC_CAMERA_AHB_CLK
#   csiphy_ahb2crif       -> GCC_AHB2PHY_CSI_CLK: the AHB bridge to the
#                            CSIPHY registers (0x1628000, outside the CAMSS
#                            block); with it off the first CSIPHY access
#                            hangs the whole SoC. (Downstream index 0x10,
#                            the downstream GCC list is alphabetical.)
#   csiN_phy              -> GCC_CAMSS_CSIPHYn_CLK (the PHY core clock; there
#                            is no CSIPHY3, csi3_phy -> GCC_CAMSS_CPHY_CSID3_CLK)
#   throttle_axi          -> GCC_CAMSS_THROTTLE_RT_AXI_CLK
#   vfe_ahb / vfe_axi     -> GCC_CAMSS_VFE_VBIF_AHB_CLK / _AXI_CLK
# Interrupts (stock): CSID0-3 SPI 208-211, CSIPHY0-2 SPI 72-74, ISPIF 212,
# VFE0/1 214/215. SMMU: VFE stream IDs 0x420 and 0x421 (mask 0x2).
# Power domains: VFE0, VFE1 and, last, CAMSS_TOP (camss_configure_pd() takes
# a power domain beyond the VFE ones as the whole-block domain).
# The CSIPHY core clock is 200 MHz on stock (csiphy_clk_src).
# Usage: 0032-sm6125-camss.py <kernel tree>
import sys
p = f"{sys.argv[1]}/arch/arm64/boot/dts/qcom/sm6125.dtsi"
s = open(p).read()

regs = [("csi_clk_mux", 0x05c00020, 0x10)]
regs += [(f"csid{i}", 0x05c30000 + 0x400 * i, 0x100) for i in range(4)]
for i in range(3):
    regs += [(f"csiphy{i}", 0x01628000 + 0x1000 * i, 0x1000),
             (f"csiphy{i}_clk_mux", 0x05c00120 + 4 * i, 0x4)]
regs += [("ispif", 0x05c31000, 0x500),
         ("vfe0", 0x05c10000, 0x1000),
         ("vfe1", 0x05c14000, 0x1000)]
irqs = [(f"csid{i}", 208 + i) for i in range(4)]
irqs += [(f"csiphy{i}", 72 + i) for i in range(3)]
irqs += [("ispif", 212), ("vfe0", 214), ("vfe1", 215)]
clks = [("ahb", "GCC_CAMERA_AHB_CLK")]
clks += [(f"cphy_csid{i}", f"GCC_CAMSS_CPHY_CSID{i}_CLK") for i in range(4)]
for i in range(4):
    clks += [(f"csi{i}_ahb", f"GCC_CAMSS_CSI{i}_AHB_CLK"),
             (f"csi{i}", f"GCC_CAMSS_CSI{i}_CLK"),
             (f"csi{i}_phy", f"GCC_CAMSS_CSIPHY{i}_CLK" if i < 3
              else "GCC_CAMSS_CPHY_CSID3_CLK"),
             (f"csi{i}_pix", f"GCC_CAMSS_CSI{i}PIX_CLK"),
             (f"csi{i}_rdi", f"GCC_CAMSS_CSI{i}RDI_CLK")]
clks += [(f"csiphy{i}_timer", f"GCC_CAMSS_CSI{i}PHYTIMER_CLK") for i in range(3)]
clks += [("csiphy_ahb2crif", "GCC_AHB2PHY_CSI_CLK"),
         ("csi_vfe0", "GCC_CAMSS_CSI_VFE0_CLK"),
         ("csi_vfe1", "GCC_CAMSS_CSI_VFE1_CLK"),
         ("ispif_ahb", "GCC_CAMSS_ISPIF_AHB_CLK"),
         ("throttle_axi", "GCC_CAMSS_THROTTLE_RT_AXI_CLK"),
         ("top_ahb", "GCC_CAMSS_TOP_AHB_CLK"),
         ("vfe0_ahb", "GCC_CAMSS_VFE0_AHB_CLK"),
         ("vfe0", "GCC_CAMSS_VFE0_CLK"),
         ("vfe0_stream", "GCC_CAMSS_VFE0_STREAM_CLK"),
         ("vfe1_ahb", "GCC_CAMSS_VFE1_AHB_CLK"),
         ("vfe1", "GCC_CAMSS_VFE1_CLK"),
         ("vfe1_stream", "GCC_CAMSS_VFE1_STREAM_CLK"),
         ("vfe_ahb", "GCC_CAMSS_VFE_VBIF_AHB_CLK"),
         ("vfe_axi", "GCC_CAMSS_VFE_VBIF_AXI_CLK")]


def lst(prop, items, indent="\t\t\t"):
    pad = indent + " " * (len(prop) + 4)
    return f"{indent}{prop} = " + f",\n{pad}".join(items) + ";\n"


node = "\t\tcamss: camss@5c00020 {\n"
node += "\t\t\tcompatible = \"qcom,sdm660-camss\";\n"
node += lst("reg", [f"<0x0 0x{a:08x} 0x0 0x{n:x}>" for _, a, n in regs])
node += lst("reg-names", [f'"{r}"' for r, _, _ in regs])
node += "\n"
node += lst("interrupts", [f"<GIC_SPI {n} IRQ_TYPE_EDGE_RISING>" for _, n in irqs])
node += lst("interrupt-names", [f'"{r}"' for r, _ in irqs])
node += "\n"
node += lst("clocks", [f"<&gcc {c}>" for _, c in clks])
node += lst("clock-names", [f'"{n}"' for n, _ in clks])
node += """\t\t\tassigned-clocks = <&gcc GCC_CAMSS_CSIPHY_CLK_SRC>;
\t\t\tassigned-clock-rates = <200000000>;

\t\t\tiommus = <&apps_smmu 0x420 0x0>,
\t\t\t\t <&apps_smmu 0x421 0x2>;

\t\t\tpower-domains = <&gcc CAMSS_VFE0_GDSC>,
\t\t\t\t\t<&gcc CAMSS_VFE1_GDSC>,
\t\t\t\t\t<&gcc CAMSS_TOP_GDSC>;

\t\t\tstatus = "disabled";

\t\t\tports {
\t\t\t\t#address-cells = <1>;
\t\t\t\t#size-cells = <0>;
\t\t\t};
\t\t};

"""
anchor = "\t\tcci: cci@5c0c000 {\n"
assert s.count(anchor) == 1 and "camss@" not in s
s = s.replace(anchor, node + anchor)
open(p, "w").write(s)
print("patched")
