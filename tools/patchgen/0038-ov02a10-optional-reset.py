#!/usr/bin/env python3
# Generates kernel/patches/0038: OV02A10 on ginkgo (depth camera) has only
# its power-down pin wired (gpio46; stock calls it CAM_RESET1), so make
# reset-gpios optional. Also expose orientation/rotation from the firmware
# as controls (libcamera reads them from there).
# Usage: 0038-ov02a10-optional-reset.py <kernel tree>
import sys
p = f"{sys.argv[1]}/drivers/media/i2c/ov02a10.c"
s = open(p).read()

def rep(old, new):
    global s
    assert s.count(old) == 1, old
    s = s.replace(old, new)

rep('ov02a10->rst_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);',
    'ov02a10->rst_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);')
rep("""static int ov02a10_initialize_controls(struct ov02a10 *ov02a10)
{
	const struct ov02a10_mode *mode;
""", """static int ov02a10_initialize_controls(struct ov02a10 *ov02a10)
{
	struct v4l2_fwnode_device_properties props;
	const struct ov02a10_mode *mode;
""")
rep("ret = v4l2_ctrl_handler_init(handler, 7);",
    "ret = v4l2_ctrl_handler_init(handler, 9);")
rep("""				     0, 0, ov02a10_test_pattern_menu);

	if (handler->error) {""", """				     0, 0, ov02a10_test_pattern_menu);

	ret = v4l2_fwnode_device_parse(ov02a10->dev, &props);
	if (ret)
		goto err_free_handler;

	v4l2_ctrl_new_fwnode_properties(handler, &ov02a10_ctrl_ops, &props);

	if (handler->error) {""")
open(p, "w").write(s)
print("patched")
