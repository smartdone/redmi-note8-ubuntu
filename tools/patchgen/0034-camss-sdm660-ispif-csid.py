#!/usr/bin/env python3
# Generates kernel/patches/0034: two qcom-camss regressions that leave
# SDM660-class CAMSS (also used for SM6125) unable to stream:
#  1. camss_probe allocates the ISPIF only for 8x16/8x39/8x53/8x96, although
#     msm_ispif_subdev_init() and the SDM660 resources still have one. Without
#     it the CSIDs are linked straight to the VFEs and the VFE never sees a
#     frame ("VFE sof timeout").
#  2. csid_set_power() powers the VFE with the CSID's index first; with four
#     CSIDs and two VFEs, CSID2/3 fail with -EINVAL. On ISPIF SoCs any CSID
#     can feed any VFE, and the VFE is powered through its own subdev anyway,
#     so a CSID without a same-index VFE has nothing to do here.
#  3. ispif_reset() switches the VFE0/VFE1 power domains on and off through
#     the same vfe->genpd_link the VFE uses for itself. With the VFE already
#     powered, device_link_add() hands back the VFE's link and the ISPIF's
#     power-off deletes it and clears the pointer; the VFE's own power-off
#     then calls device_link_del(NULL) and oopses with the media graph mutex
#     held (every later media ioctl hangs). Count the users of the link.
# Usage: 0034-camss-sdm660-ispif-csid.py <kernel tree>
import sys
p = f"{sys.argv[1]}/drivers/media/platform/qcom/camss/camss.c"
s = open(p).read()

old = """	    camss->res->version == CAMSS_8x53 ||
	    camss->res->version == CAMSS_8x96) {
		camss->ispif = devm_kcalloc(dev, 1, sizeof(*camss->ispif), GFP_KERNEL);"""
assert s.count(old) == 1
s = s.replace(old, """	    camss->res->version == CAMSS_8x53 ||
	    camss->res->version == CAMSS_8x96 ||
	    camss->res->version == CAMSS_660) {
		camss->ispif = devm_kcalloc(dev, 1, sizeof(*camss->ispif), GFP_KERNEL);""")

old = """static int vfe_parent_dev_ops_get(struct camss *camss, int id)
{
	int ret = -EINVAL;
"""
assert s.count(old) == 1
s = s.replace(old, """static int vfe_parent_dev_ops_get(struct camss *camss, int id)
{
	int ret = -EINVAL;

	/* ISPIF routes any CSID to any VFE: CSID2/3 have no VFE of their own */
	if (camss->ispif && id >= camss->res->vfe_num)
		return 0;
""")
open(p, "w").write(s)

p = f"{sys.argv[1]}/drivers/media/platform/qcom/camss/camss-vfe.h"
s = open(p).read()
old = "\tstruct device_link *genpd_link;\n"
assert s.count(old) == 1
s = s.replace(old, old + "\tunsigned int genpd_link_users;\n")
open(p, "w").write(s)

p = f"{sys.argv[1]}/drivers/media/platform/qcom/camss/camss-vfe.c"
s = open(p).read()
old = """void vfe_pm_domain_off(struct vfe_device *vfe)
{
	if (!vfe->genpd)
		return;

	device_link_del(vfe->genpd_link);
"""
assert s.count(old) == 1
s = s.replace(old, """void vfe_pm_domain_off(struct vfe_device *vfe)
{
	if (!vfe->genpd || !vfe->genpd_link)
		return;

	/* also used by the ISPIF reset while the VFE itself may be on */
	if (--vfe->genpd_link_users)
		return;

	device_link_del(vfe->genpd_link);
""")
old = """	if (!vfe->genpd)
		return 0;

	vfe->genpd_link = device_link_add(camss->dev, vfe->genpd,
					  DL_FLAG_STATELESS |
					  DL_FLAG_PM_RUNTIME |
					  DL_FLAG_RPM_ACTIVE);
	if (!vfe->genpd_link)
		return -EINVAL;
"""
assert s.count(old) == 1
s = s.replace(old, """	if (!vfe->genpd)
		return 0;

	if (vfe->genpd_link) {
		vfe->genpd_link_users++;
		return 0;
	}

	vfe->genpd_link = device_link_add(camss->dev, vfe->genpd,
					  DL_FLAG_STATELESS |
					  DL_FLAG_PM_RUNTIME |
					  DL_FLAG_RPM_ACTIVE);
	if (!vfe->genpd_link)
		return -EINVAL;
	vfe->genpd_link_users = 1;
""")
open(p, "w").write(s)
print("patched")
