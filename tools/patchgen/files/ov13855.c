// SPDX-License-Identifier: GPL-2.0
/*
 * OmniVision OV13855 13 MP image sensor driver
 *
 * Structure after the mainline s5k3m5 driver (Linaro). Register settings as
 * used by the Xiaomi Redmi Note 8 (ginkgo) front camera module: 24 MHz
 * XVCLK, 4 MIPI CSI-2 lanes at 1102 Mbit/s (full size) or 551 Mbit/s
 * (2x2 binned); register meaning after the Rockchip ov13855 driver.
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/units.h>
#include <media/v4l2-cci.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-fwnode.h>

#define OV13855_LINK_FREQ_551MHZ	(551000ULL * HZ_PER_KHZ)
#define OV13855_LINK_FREQ_275MHZ	(275500ULL * HZ_PER_KHZ)
#define OV13855_MCLK_FREQ_24MHZ		(24 * HZ_PER_MHZ)
#define OV13855_DATA_LANES		4

#define OV13855_REG_SOFT_RESET		CCI_REG8(0x0103)
#define OV13855_REG_CTRL_MODE		CCI_REG8(0x0100)
#define OV13855_MODE_STREAMING		BIT(0)

#define OV13855_REG_CHIP_ID		CCI_REG24(0x300a)
#define OV13855_CHIP_ID			0x00d855

/* in lines, the 4 least significant bits are a fraction */
#define OV13855_REG_EXPOSURE		CCI_REG24(0x3500)
#define OV13855_EXPOSURE_MIN		4
#define OV13855_EXPOSURE_STEP		1
#define OV13855_EXPOSURE_MARGIN		8

/* 0x80 is 1x, 5.7 fixed point */
#define OV13855_REG_AGAIN		CCI_REG16(0x3508)
#define OV13855_AGAIN_MIN		0x80
#define OV13855_AGAIN_MAX		0x7c0
#define OV13855_AGAIN_STEP		1
#define OV13855_AGAIN_DEFAULT		0x80

#define OV13855_REG_VTS			CCI_REG16(0x380e)
#define OV13855_VTS_MAX			0x7fff

#define OV13855_REG_TEST_PATTERN	CCI_REG8(0x5e00)
#define OV13855_TEST_PATTERN_ENABLE	BIT(7)

#define to_ov13855(_sd)			container_of(_sd, struct ov13855, sd)

static const s64 ov13855_link_freq_menu[] = {
	OV13855_LINK_FREQ_551MHZ,
	OV13855_LINK_FREQ_275MHZ,
};

struct ov13855_mode {
	u32 width;
	u32 height;
	u32 hts;			/* line length in pixel clock cycles */
	u32 vts;			/* default frame length in lines */
	u32 exposure;			/* default exposure in lines */
	unsigned int link_freq_index;
	const struct cci_reg_sequence *regs;
	unsigned int num_regs;
};

static const char * const ov13855_test_pattern_menu[] = {
	"Disabled",
	"Vertical Color Bar Type 1",
	"Vertical Color Bar Type 2",
	"Vertical Color Bar Type 3",
	"Vertical Color Bar Type 4",
};

static const char * const ov13855_supply_names[] = {
	"avdd",		/* Analog power */
	"dovdd",	/* Digital I/O power */
	"dvdd",		/* Digital core power */
};

#define OV13855_NUM_SUPPLIES	ARRAY_SIZE(ov13855_supply_names)

struct ov13855 {
	struct device *dev;
	struct regmap *regmap;
	struct clk *mclk;
	struct gpio_desc *reset_gpio;
	struct regulator_bulk_data supplies[OV13855_NUM_SUPPLIES];

	struct v4l2_subdev sd;
	struct media_pad pad;

	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *link_freq;
	struct v4l2_ctrl *pixel_rate;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *exposure;

	const struct ov13855_mode *mode;
};

static const struct cci_reg_sequence ov13855_init_regs[] = {
	{ CCI_REG8(0x0300), 0x02 },
	{ CCI_REG8(0x0301), 0x00 },
	{ CCI_REG8(0x0302), 0x5a },
	{ CCI_REG8(0x0303), 0x00 },
	{ CCI_REG8(0x0304), 0x00 },
	{ CCI_REG8(0x0305), 0x01 },
	{ CCI_REG8(0x030b), 0x06 },
	{ CCI_REG8(0x030c), 0x02 },
	{ CCI_REG8(0x030d), 0x88 },
	{ CCI_REG8(0x0312), 0x11 },
	{ CCI_REG8(0x3022), 0x01 },
	{ CCI_REG8(0x3012), 0x40 },
	{ CCI_REG8(0x3013), 0x72 },
	{ CCI_REG8(0x3016), 0x72 },
	{ CCI_REG8(0x301b), 0xf0 },
	{ CCI_REG8(0x301f), 0xd0 },
	{ CCI_REG8(0x3106), 0x15 },
	{ CCI_REG8(0x3107), 0x23 },
	{ CCI_REG8(0x3500), 0x00 },
	{ CCI_REG8(0x3501), 0x80 },
	{ CCI_REG8(0x3502), 0x00 },
	{ CCI_REG8(0x3508), 0x02 },
	{ CCI_REG8(0x3509), 0x00 },
	{ CCI_REG8(0x350a), 0x00 },
	{ CCI_REG8(0x350e), 0x00 },
	{ CCI_REG8(0x3510), 0x00 },
	{ CCI_REG8(0x3511), 0x02 },
	{ CCI_REG8(0x3512), 0x00 },
	{ CCI_REG8(0x3600), 0x2b },
	{ CCI_REG8(0x3601), 0x52 },
	{ CCI_REG8(0x3602), 0x60 },
	{ CCI_REG8(0x3612), 0x05 },
	{ CCI_REG8(0x3613), 0xa4 },
	{ CCI_REG8(0x3620), 0x80 },
	{ CCI_REG8(0x3621), 0x10 },
	{ CCI_REG8(0x3622), 0x30 },
	{ CCI_REG8(0x3624), 0x1c },
	{ CCI_REG8(0x3640), 0x10 },
	{ CCI_REG8(0x3641), 0x70 },
	{ CCI_REG8(0x3660), 0x04 },
	{ CCI_REG8(0x3661), 0x80 },
	{ CCI_REG8(0x3662), 0x12 },
	{ CCI_REG8(0x3664), 0x73 },
	{ CCI_REG8(0x3665), 0xa7 },
	{ CCI_REG8(0x366e), 0xff },
	{ CCI_REG8(0x366f), 0xf4 },
	{ CCI_REG8(0x3674), 0x00 },
	{ CCI_REG8(0x3679), 0x0c },
	{ CCI_REG8(0x367f), 0x01 },
	{ CCI_REG8(0x3680), 0x0c },
	{ CCI_REG8(0x3681), 0x50 },
	{ CCI_REG8(0x3682), 0x50 },
	{ CCI_REG8(0x3683), 0xa9 },
	{ CCI_REG8(0x3684), 0xa9 },
	{ CCI_REG8(0x3706), 0x40 },
	{ CCI_REG8(0x3709), 0x5f },
	{ CCI_REG8(0x3714), 0x24 },
	{ CCI_REG8(0x371a), 0x3e },
	{ CCI_REG8(0x3737), 0x04 },
	{ CCI_REG8(0x3738), 0xcc },
	{ CCI_REG8(0x3739), 0x12 },
	{ CCI_REG8(0x373d), 0x26 },
	{ CCI_REG8(0x3764), 0x20 },
	{ CCI_REG8(0x3765), 0x20 },
	{ CCI_REG8(0x37a1), 0x36 },
	{ CCI_REG8(0x37a8), 0x3b },
	{ CCI_REG8(0x37ab), 0x31 },
	{ CCI_REG8(0x37c2), 0x04 },
	{ CCI_REG8(0x37c3), 0xf1 },
	{ CCI_REG8(0x37c5), 0x00 },
	{ CCI_REG8(0x37d8), 0x03 },
	{ CCI_REG8(0x37d9), 0x0c },
	{ CCI_REG8(0x37da), 0xc2 },
	{ CCI_REG8(0x37dc), 0x02 },
	{ CCI_REG8(0x37e0), 0x00 },
	{ CCI_REG8(0x37e1), 0x0a },
	{ CCI_REG8(0x37e2), 0x14 },
	{ CCI_REG8(0x37e3), 0x04 },
	{ CCI_REG8(0x37e4), 0x2a },
	{ CCI_REG8(0x37e5), 0x03 },
	{ CCI_REG8(0x37e6), 0x04 },
	{ CCI_REG8(0x3800), 0x00 },
	{ CCI_REG8(0x3801), 0x00 },
	{ CCI_REG8(0x3802), 0x00 },
	{ CCI_REG8(0x3803), 0x08 },
	{ CCI_REG8(0x3804), 0x10 },
	{ CCI_REG8(0x3805), 0x9f },
	{ CCI_REG8(0x3806), 0x0c },
	{ CCI_REG8(0x3807), 0x57 },
	{ CCI_REG8(0x3808), 0x10 },
	{ CCI_REG8(0x3809), 0x80 },
	{ CCI_REG8(0x380a), 0x0c },
	{ CCI_REG8(0x380b), 0x40 },
	{ CCI_REG8(0x380c), 0x04 },
	{ CCI_REG8(0x380d), 0x62 },
	{ CCI_REG8(0x380e), 0x0c },
	{ CCI_REG8(0x380f), 0x8e },
	{ CCI_REG8(0x3811), 0x10 },
	{ CCI_REG8(0x3813), 0x08 },
	{ CCI_REG8(0x3814), 0x01 },
	{ CCI_REG8(0x3815), 0x01 },
	{ CCI_REG8(0x3816), 0x01 },
	{ CCI_REG8(0x3817), 0x01 },
	{ CCI_REG8(0x3820), 0xa8 },
	{ CCI_REG8(0x3821), 0x00 },
	{ CCI_REG8(0x3822), 0xd2 },
	{ CCI_REG8(0x3823), 0x18 },
	{ CCI_REG8(0x3826), 0x11 },
	{ CCI_REG8(0x3827), 0x1c },
	{ CCI_REG8(0x3829), 0x03 },
	{ CCI_REG8(0x3832), 0x00 },
	{ CCI_REG8(0x3c80), 0x00 },
	{ CCI_REG8(0x3c87), 0x01 },
	{ CCI_REG8(0x3c8c), 0x19 },
	{ CCI_REG8(0x3c8d), 0x1c },
	{ CCI_REG8(0x3c90), 0x00 },
	{ CCI_REG8(0x3c91), 0x00 },
	{ CCI_REG8(0x3c92), 0x00 },
	{ CCI_REG8(0x3c93), 0x00 },
	{ CCI_REG8(0x3c94), 0x40 },
	{ CCI_REG8(0x3c95), 0x54 },
	{ CCI_REG8(0x3c96), 0x34 },
	{ CCI_REG8(0x3c97), 0x04 },
	{ CCI_REG8(0x3c98), 0x00 },
	{ CCI_REG8(0x3d8c), 0x73 },
	{ CCI_REG8(0x3d8d), 0xc0 },
	{ CCI_REG8(0x3f00), 0x0b },
	{ CCI_REG8(0x3f03), 0x00 },
	{ CCI_REG8(0x4001), 0xe0 },
	{ CCI_REG8(0x4008), 0x00 },
	{ CCI_REG8(0x4009), 0x0f },
	{ CCI_REG8(0x4011), 0xf0 },
	{ CCI_REG8(0x4017), 0x08 },
	{ CCI_REG8(0x4050), 0x04 },
	{ CCI_REG8(0x4051), 0x0b },
	{ CCI_REG8(0x4052), 0x00 },
	{ CCI_REG8(0x4053), 0x80 },
	{ CCI_REG8(0x4054), 0x00 },
	{ CCI_REG8(0x4055), 0x80 },
	{ CCI_REG8(0x4056), 0x00 },
	{ CCI_REG8(0x4057), 0x80 },
	{ CCI_REG8(0x4058), 0x00 },
	{ CCI_REG8(0x4059), 0x80 },
	{ CCI_REG8(0x405e), 0x00 },
	{ CCI_REG8(0x4500), 0x07 },
	{ CCI_REG8(0x4503), 0x00 },
	{ CCI_REG8(0x450a), 0x04 },
	{ CCI_REG8(0x4800), 0x60 },
	{ CCI_REG8(0x4809), 0x04 },
	{ CCI_REG8(0x480c), 0x12 },
	{ CCI_REG8(0x481f), 0x30 },
	{ CCI_REG8(0x4833), 0x10 },
	{ CCI_REG8(0x4837), 0x0e },
	{ CCI_REG8(0x4902), 0x01 },
	{ CCI_REG8(0x4d00), 0x03 },
	{ CCI_REG8(0x4d01), 0xc9 },
	{ CCI_REG8(0x4d02), 0xbc },
	{ CCI_REG8(0x4d03), 0xd7 },
	{ CCI_REG8(0x4d04), 0xf0 },
	{ CCI_REG8(0x4d05), 0xa2 },
	{ CCI_REG8(0x5000), 0xff },
	{ CCI_REG8(0x5001), 0x07 },
	{ CCI_REG8(0x5040), 0x39 },
	{ CCI_REG8(0x5041), 0x10 },
	{ CCI_REG8(0x5042), 0x10 },
	{ CCI_REG8(0x5043), 0x84 },
	{ CCI_REG8(0x5044), 0x62 },
	{ CCI_REG8(0x5180), 0x00 },
	{ CCI_REG8(0x5181), 0x10 },
	{ CCI_REG8(0x5182), 0x02 },
	{ CCI_REG8(0x5183), 0x0f },
	{ CCI_REG8(0x5200), 0x1b },
	{ CCI_REG8(0x5204), 0x22 },
	{ CCI_REG8(0x520b), 0x07 },
	{ CCI_REG8(0x520c), 0x0f },
	{ CCI_REG8(0x5300), 0x04 },
	{ CCI_REG8(0x5301), 0x0c },
	{ CCI_REG8(0x5302), 0x0c },
	{ CCI_REG8(0x5303), 0x0f },
	{ CCI_REG8(0x5304), 0x00 },
	{ CCI_REG8(0x5305), 0x70 },
	{ CCI_REG8(0x5306), 0x00 },
	{ CCI_REG8(0x5307), 0x80 },
	{ CCI_REG8(0x5308), 0x00 },
	{ CCI_REG8(0x5309), 0xa5 },
	{ CCI_REG8(0x530a), 0x00 },
	{ CCI_REG8(0x530b), 0xd3 },
	{ CCI_REG8(0x530c), 0x00 },
	{ CCI_REG8(0x530d), 0xf0 },
	{ CCI_REG8(0x530e), 0x01 },
	{ CCI_REG8(0x530f), 0x10 },
	{ CCI_REG8(0x5310), 0x01 },
	{ CCI_REG8(0x5311), 0x20 },
	{ CCI_REG8(0x5312), 0x01 },
	{ CCI_REG8(0x5313), 0x20 },
	{ CCI_REG8(0x5314), 0x01 },
	{ CCI_REG8(0x5315), 0x20 },
	{ CCI_REG8(0x5316), 0x08 },
	{ CCI_REG8(0x5317), 0x08 },
	{ CCI_REG8(0x5318), 0x10 },
	{ CCI_REG8(0x5319), 0x88 },
	{ CCI_REG8(0x531a), 0x88 },
	{ CCI_REG8(0x531b), 0xa9 },
	{ CCI_REG8(0x531c), 0xaa },
	{ CCI_REG8(0x531d), 0x0a },
	{ CCI_REG8(0x5405), 0x02 },
	{ CCI_REG8(0x5406), 0x67 },
	{ CCI_REG8(0x5407), 0x01 },
	{ CCI_REG8(0x5408), 0x4a },
};

static const struct cci_reg_sequence ov13855_4224x3136_regs[] = {
	{ CCI_REG8(0x0300), 0x06 },
	{ CCI_REG8(0x0301), 0x02 },
	{ CCI_REG8(0x0302), 0x27 },
	{ CCI_REG8(0x0303), 0x00 },
	{ CCI_REG8(0x0304), 0x00 },
	{ CCI_REG8(0x0305), 0x01 },
	{ CCI_REG8(0x0307), 0x01 },
	{ CCI_REG8(0x0309), 0x03 },
	{ CCI_REG8(0x3022), 0x01 },
	{ CCI_REG8(0x3013), 0x72 },
	{ CCI_REG8(0x3016), 0x72 },
	{ CCI_REG8(0x301b), 0xf0 },
	{ CCI_REG8(0x301f), 0xd0 },
	{ CCI_REG8(0x3106), 0x15 },
	{ CCI_REG8(0x3107), 0x23 },
	{ CCI_REG8(0x3500), 0x00 },
	{ CCI_REG8(0x3501), 0xc8 },
	{ CCI_REG8(0x3502), 0x60 },
	{ CCI_REG8(0x3622), 0x30 },
	{ CCI_REG8(0x3624), 0x1c },
	{ CCI_REG8(0x3662), 0x12 },
	{ CCI_REG8(0x3709), 0x5f },
	{ CCI_REG8(0x3714), 0x24 },
	{ CCI_REG8(0x3737), 0x04 },
	{ CCI_REG8(0x3739), 0x12 },
	{ CCI_REG8(0x37a1), 0x36 },
	{ CCI_REG8(0x37a8), 0x3b },
	{ CCI_REG8(0x37ab), 0x31 },
	{ CCI_REG8(0x37c2), 0x04 },
	{ CCI_REG8(0x37d9), 0x0c },
	{ CCI_REG8(0x37e1), 0x0a },
	{ CCI_REG8(0x37e2), 0x14 },
	{ CCI_REG8(0x37e3), 0x04 },
	{ CCI_REG8(0x37e4), 0x2a },
	{ CCI_REG8(0x37e5), 0x03 },
	{ CCI_REG8(0x37e6), 0x04 },
	{ CCI_REG8(0x3800), 0x00 },
	{ CCI_REG8(0x3801), 0x00 },
	{ CCI_REG8(0x3802), 0x00 },
	{ CCI_REG8(0x3803), 0x08 },
	{ CCI_REG8(0x3804), 0x10 },
	{ CCI_REG8(0x3805), 0x9f },
	{ CCI_REG8(0x3806), 0x0c },
	{ CCI_REG8(0x3807), 0x57 },
	{ CCI_REG8(0x3808), 0x10 },
	{ CCI_REG8(0x3809), 0x80 },
	{ CCI_REG8(0x380a), 0x0c },
	{ CCI_REG8(0x380b), 0x40 },
	{ CCI_REG8(0x380c), 0x04 },
	{ CCI_REG8(0x380d), 0x62 },
	{ CCI_REG8(0x380e), 0x0c },
	{ CCI_REG8(0x380f), 0x8e },
	{ CCI_REG8(0x3811), 0x10 },
	{ CCI_REG8(0x3812), 0x00 },
	{ CCI_REG8(0x3813), 0x08 },
	{ CCI_REG8(0x3814), 0x01 },
	{ CCI_REG8(0x3815), 0x01 },
	{ CCI_REG8(0x3816), 0x01 },
	{ CCI_REG8(0x3817), 0x01 },
	{ CCI_REG8(0x3820), 0xa8 },
	{ CCI_REG8(0x3821), 0x00 },
	{ CCI_REG8(0x3826), 0x11 },
	{ CCI_REG8(0x3827), 0x1c },
	{ CCI_REG8(0x3829), 0x03 },
	{ CCI_REG8(0x3f03), 0x00 },
	{ CCI_REG8(0x4009), 0x0f },
	{ CCI_REG8(0x4011), 0xf0 },
	{ CCI_REG8(0x4050), 0x04 },
	{ CCI_REG8(0x4051), 0x0b },
	{ CCI_REG8(0x4500), 0x07 },
	{ CCI_REG8(0x4501), 0x00 },
	{ CCI_REG8(0x4837), 0x0f },
	{ CCI_REG8(0x4902), 0x01 },
	{ CCI_REG8(0x4d00), 0x03 },
	{ CCI_REG8(0x4d01), 0xc9 },
	{ CCI_REG8(0x4d02), 0xbc },
	{ CCI_REG8(0x4d03), 0xd7 },
	{ CCI_REG8(0x4d04), 0xf0 },
	{ CCI_REG8(0x4d05), 0xa2 },
	{ CCI_REG8(0x5000), 0xff },
	{ CCI_REG8(0x5041), 0x10 },
	{ CCI_REG8(0x5042), 0x10 },
	{ CCI_REG8(0x5043), 0x84 },
	{ CCI_REG8(0x5044), 0x62 },
	{ CCI_REG8(0x5300), 0x04 },
	{ CCI_REG8(0x5301), 0x0c },
	{ CCI_REG8(0x5302), 0x0c },
	{ CCI_REG8(0x5303), 0x0f },
	{ CCI_REG8(0x5305), 0x70 },
	{ CCI_REG8(0x5307), 0x80 },
	{ CCI_REG8(0x5309), 0xa5 },
	{ CCI_REG8(0x530b), 0xd3 },
	{ CCI_REG8(0x5319), 0x88 },
	{ CCI_REG8(0x531a), 0x88 },
	{ CCI_REG8(0x531b), 0xa9 },
	{ CCI_REG8(0x531c), 0xaa },
	{ CCI_REG8(0x531d), 0x0a },
	{ CCI_REG8(0x5405), 0x02 },
	{ CCI_REG8(0x5406), 0x67 },
	{ CCI_REG8(0x5407), 0x01 },
	{ CCI_REG8(0x5408), 0x4a },
};

static const struct cci_reg_sequence ov13855_2112x1568_regs[] = {
	{ CCI_REG8(0x0300), 0x06 },
	{ CCI_REG8(0x0301), 0x02 },
	{ CCI_REG8(0x0302), 0x27 },
	{ CCI_REG8(0x0303), 0x01 },
	{ CCI_REG8(0x0304), 0x00 },
	{ CCI_REG8(0x0305), 0x01 },
	{ CCI_REG8(0x0307), 0x01 },
	{ CCI_REG8(0x0309), 0x03 },
	{ CCI_REG8(0x3022), 0x01 },
	{ CCI_REG8(0x3013), 0x72 },
	{ CCI_REG8(0x3016), 0x72 },
	{ CCI_REG8(0x301b), 0xf0 },
	{ CCI_REG8(0x301f), 0xd0 },
	{ CCI_REG8(0x3106), 0x15 },
	{ CCI_REG8(0x3107), 0x23 },
	{ CCI_REG8(0x3500), 0x00 },
	{ CCI_REG8(0x3501), 0x64 },
	{ CCI_REG8(0x3502), 0x00 },
	{ CCI_REG8(0x3622), 0x30 },
	{ CCI_REG8(0x3624), 0x1c },
	{ CCI_REG8(0x3662), 0x10 },
	{ CCI_REG8(0x3709), 0x5f },
	{ CCI_REG8(0x3714), 0x28 },
	{ CCI_REG8(0x3737), 0x08 },
	{ CCI_REG8(0x3739), 0x20 },
	{ CCI_REG8(0x37a1), 0x36 },
	{ CCI_REG8(0x37a8), 0x3b },
	{ CCI_REG8(0x37ab), 0x31 },
	{ CCI_REG8(0x37c2), 0x14 },
	{ CCI_REG8(0x37d9), 0x0c },
	{ CCI_REG8(0x37e1), 0x0a },
	{ CCI_REG8(0x37e2), 0x14 },
	{ CCI_REG8(0x37e3), 0x08 },
	{ CCI_REG8(0x37e4), 0x38 },
	{ CCI_REG8(0x37e5), 0x03 },
	{ CCI_REG8(0x37e6), 0x08 },
	{ CCI_REG8(0x3800), 0x00 },
	{ CCI_REG8(0x3801), 0x00 },
	{ CCI_REG8(0x3802), 0x00 },
	{ CCI_REG8(0x3803), 0x08 },
	{ CCI_REG8(0x3804), 0x10 },
	{ CCI_REG8(0x3805), 0x9f },
	{ CCI_REG8(0x3806), 0x0c },
	{ CCI_REG8(0x3807), 0x4f },
	{ CCI_REG8(0x3808), 0x08 },
	{ CCI_REG8(0x3809), 0x40 },
	{ CCI_REG8(0x380a), 0x06 },
	{ CCI_REG8(0x380b), 0x20 },
	{ CCI_REG8(0x380c), 0x04 },
	{ CCI_REG8(0x380d), 0x62 },
	{ CCI_REG8(0x380e), 0x0c },
	{ CCI_REG8(0x380f), 0x8e },
	{ CCI_REG8(0x3811), 0x08 },
	{ CCI_REG8(0x3812), 0x00 },
	{ CCI_REG8(0x3813), 0x02 },
	{ CCI_REG8(0x3814), 0x03 },
	{ CCI_REG8(0x3815), 0x01 },
	{ CCI_REG8(0x3816), 0x03 },
	{ CCI_REG8(0x3817), 0x01 },
	{ CCI_REG8(0x3820), 0xab },
	{ CCI_REG8(0x3821), 0x00 },
	{ CCI_REG8(0x3826), 0x04 },
	{ CCI_REG8(0x3827), 0x90 },
	{ CCI_REG8(0x3829), 0x07 },
	{ CCI_REG8(0x3f03), 0x00 },
	{ CCI_REG8(0x4009), 0x0d },
	{ CCI_REG8(0x4011), 0xf0 },
	{ CCI_REG8(0x4050), 0x04 },
	{ CCI_REG8(0x4051), 0x0b },
	{ CCI_REG8(0x4500), 0x07 },
	{ CCI_REG8(0x4501), 0x0c },
	{ CCI_REG8(0x4837), 0x1d },
	{ CCI_REG8(0x4902), 0x01 },
	{ CCI_REG8(0x4d00), 0x03 },
	{ CCI_REG8(0x4d01), 0xc9 },
	{ CCI_REG8(0x4d02), 0xbc },
	{ CCI_REG8(0x4d03), 0xd7 },
	{ CCI_REG8(0x4d04), 0xf0 },
	{ CCI_REG8(0x4d05), 0xa2 },
	{ CCI_REG8(0x5000), 0xfd },
	{ CCI_REG8(0x5041), 0x10 },
	{ CCI_REG8(0x5042), 0x10 },
	{ CCI_REG8(0x5043), 0x84 },
	{ CCI_REG8(0x5044), 0x62 },
	{ CCI_REG8(0x5300), 0x04 },
	{ CCI_REG8(0x5301), 0x0c },
	{ CCI_REG8(0x5302), 0x0c },
	{ CCI_REG8(0x5303), 0x0f },
	{ CCI_REG8(0x5305), 0x70 },
	{ CCI_REG8(0x5307), 0x80 },
	{ CCI_REG8(0x5309), 0xa5 },
	{ CCI_REG8(0x530b), 0xd3 },
	{ CCI_REG8(0x5319), 0x88 },
	{ CCI_REG8(0x531a), 0x88 },
	{ CCI_REG8(0x531b), 0xa9 },
	{ CCI_REG8(0x531c), 0xaa },
	{ CCI_REG8(0x531d), 0x0a },
	{ CCI_REG8(0x5405), 0x02 },
	{ CCI_REG8(0x5406), 0x67 },
	{ CCI_REG8(0x5407), 0x01 },
	{ CCI_REG8(0x5408), 0x4a },
};

static const struct ov13855_mode ov13855_supported_modes[] = {
	{
		.width = 4224,
		.height = 3136,
		.hts = 4488,
		.vts = 3214,
		.exposure = 0x600,
		.link_freq_index = 0,
		.regs = ov13855_4224x3136_regs,
		.num_regs = ARRAY_SIZE(ov13855_4224x3136_regs),
	},
	{
		.width = 2112,
		.height = 1568,
		.hts = 2244,
		.vts = 3214,
		.exposure = 0x600,
		.link_freq_index = 1,
		.regs = ov13855_2112x1568_regs,
		.num_regs = ARRAY_SIZE(ov13855_2112x1568_regs),
	},
};

static inline u64 ov13855_pixel_rate(const struct ov13855_mode *mode)
{
	return div_u64(ov13855_link_freq_menu[mode->link_freq_index] * 2 *
		       OV13855_DATA_LANES, 10);
}

static int ov13855_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct ov13855 *ov13855 = container_of(ctrl->handler, struct ov13855,
					       ctrl_handler);
	const struct ov13855_mode *mode = ov13855->mode;
	s64 exposure_max;
	int ret;

	if (ctrl->id == V4L2_CID_VBLANK) {
		/* Update max exposure while meeting expected vblanking */
		exposure_max = mode->height + ctrl->val - OV13855_EXPOSURE_MARGIN;
		__v4l2_ctrl_modify_range(ov13855->exposure,
					 ov13855->exposure->minimum,
					 exposure_max,
					 ov13855->exposure->step,
					 ov13855->exposure->default_value);
	}

	/* V4L2 controls are applied, when sensor is powered up for streaming */
	if (!pm_runtime_get_if_active(ov13855->dev))
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_ANALOGUE_GAIN:
		ret = cci_write(ov13855->regmap, OV13855_REG_AGAIN,
				ctrl->val, NULL);
		break;
	case V4L2_CID_EXPOSURE:
		ret = cci_write(ov13855->regmap, OV13855_REG_EXPOSURE,
				ctrl->val << 4, NULL);
		break;
	case V4L2_CID_VBLANK:
		ret = cci_write(ov13855->regmap, OV13855_REG_VTS,
				ctrl->val + mode->height, NULL);
		break;
	case V4L2_CID_TEST_PATTERN:
		ret = cci_write(ov13855->regmap, OV13855_REG_TEST_PATTERN,
				ctrl->val ? (ctrl->val - 1) |
					    OV13855_TEST_PATTERN_ENABLE : 0,
				NULL);
		break;
	default:
		ret = -EINVAL;
		break;
	}

	pm_runtime_put(ov13855->dev);

	return ret;
}

static const struct v4l2_ctrl_ops ov13855_ctrl_ops = {
	.s_ctrl = ov13855_set_ctrl,
};

static int ov13855_init_controls(struct ov13855 *ov13855)
{
	struct v4l2_ctrl_handler *ctrl_hdlr = &ov13855->ctrl_handler;
	const struct ov13855_mode *mode = ov13855->mode;
	s64 pixel_rate, hblank, vblank, exposure_max;
	struct v4l2_fwnode_device_properties props;
	int ret;

	v4l2_ctrl_handler_init(ctrl_hdlr, 9);

	ov13855->link_freq = v4l2_ctrl_new_int_menu(ctrl_hdlr, &ov13855_ctrl_ops,
					V4L2_CID_LINK_FREQ,
					ARRAY_SIZE(ov13855_link_freq_menu) - 1,
					mode->link_freq_index,
					ov13855_link_freq_menu);
	if (ov13855->link_freq)
		ov13855->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	pixel_rate = ov13855_pixel_rate(mode);
	ov13855->pixel_rate = v4l2_ctrl_new_std(ctrl_hdlr, &ov13855_ctrl_ops,
						V4L2_CID_PIXEL_RATE,
						ov13855_pixel_rate(&ov13855_supported_modes[1]),
						pixel_rate, 1, pixel_rate);
	if (ov13855->pixel_rate)
		ov13855->pixel_rate->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	hblank = mode->hts - mode->width;
	ov13855->hblank = v4l2_ctrl_new_std(ctrl_hdlr, &ov13855_ctrl_ops,
					    V4L2_CID_HBLANK, hblank,
					    hblank, 1, hblank);
	if (ov13855->hblank)
		ov13855->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	vblank = mode->vts - mode->height;
	ov13855->vblank = v4l2_ctrl_new_std(ctrl_hdlr, &ov13855_ctrl_ops,
					    V4L2_CID_VBLANK, vblank,
					    OV13855_VTS_MAX - mode->height, 1,
					    vblank);

	v4l2_ctrl_new_std(ctrl_hdlr, &ov13855_ctrl_ops, V4L2_CID_ANALOGUE_GAIN,
			  OV13855_AGAIN_MIN, OV13855_AGAIN_MAX,
			  OV13855_AGAIN_STEP, OV13855_AGAIN_DEFAULT);

	exposure_max = mode->vts - OV13855_EXPOSURE_MARGIN;
	ov13855->exposure = v4l2_ctrl_new_std(ctrl_hdlr, &ov13855_ctrl_ops,
					      V4L2_CID_EXPOSURE,
					      OV13855_EXPOSURE_MIN,
					      exposure_max,
					      OV13855_EXPOSURE_STEP,
					      mode->exposure);

	v4l2_ctrl_new_std_menu_items(ctrl_hdlr, &ov13855_ctrl_ops,
				     V4L2_CID_TEST_PATTERN,
				     ARRAY_SIZE(ov13855_test_pattern_menu) - 1,
				     0, 0, ov13855_test_pattern_menu);

	ret = v4l2_fwnode_device_parse(ov13855->dev, &props);
	if (ret)
		goto error_free_hdlr;

	ret = v4l2_ctrl_new_fwnode_properties(ctrl_hdlr, &ov13855_ctrl_ops,
					      &props);
	if (ret)
		goto error_free_hdlr;

	if (ctrl_hdlr->error) {
		ret = ctrl_hdlr->error;
		goto error_free_hdlr;
	}

	ov13855->sd.ctrl_handler = ctrl_hdlr;

	return 0;

error_free_hdlr:
	v4l2_ctrl_handler_free(ctrl_hdlr);

	return ret;
}

static int ov13855_enable_streams(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state, u32 pad,
				  u64 streams_mask)
{
	struct ov13855 *ov13855 = to_ov13855(sd);
	const struct ov13855_mode *mode = ov13855->mode;
	int ret;

	ret = pm_runtime_resume_and_get(ov13855->dev);
	if (ret)
		return ret;

	ret = cci_write(ov13855->regmap, OV13855_REG_SOFT_RESET, 0x01, NULL);
	if (ret)
		goto error;
	usleep_range(5 * USEC_PER_MSEC, 6 * USEC_PER_MSEC);

	cci_multi_reg_write(ov13855->regmap, ov13855_init_regs,
			    ARRAY_SIZE(ov13855_init_regs), &ret);
	cci_multi_reg_write(ov13855->regmap, mode->regs, mode->num_regs, &ret);
	if (ret)
		goto error;

	ret = __v4l2_ctrl_handler_setup(ov13855->sd.ctrl_handler);
	if (ret)
		goto error;

	ret = cci_write(ov13855->regmap, OV13855_REG_CTRL_MODE,
			OV13855_MODE_STREAMING, NULL);
	if (ret)
		goto error;

	return 0;

error:
	dev_err(ov13855->dev, "failed to start streaming: %d\n", ret);
	pm_runtime_put_autosuspend(ov13855->dev);

	return ret;
}

static int ov13855_disable_streams(struct v4l2_subdev *sd,
				   struct v4l2_subdev_state *state, u32 pad,
				   u64 streams_mask)
{
	struct ov13855 *ov13855 = to_ov13855(sd);
	int ret;

	ret = cci_write(ov13855->regmap, OV13855_REG_CTRL_MODE, 0, NULL);
	if (ret)
		dev_err(ov13855->dev, "failed to stop streaming: %d\n", ret);

	pm_runtime_put_autosuspend(ov13855->dev);

	return ret;
}

static void ov13855_update_pad_format(const struct ov13855_mode *mode,
				      struct v4l2_mbus_framefmt *fmt)
{
	fmt->code = MEDIA_BUS_FMT_SBGGR10_1X10;
	fmt->width = mode->width;
	fmt->height = mode->height;
	fmt->field = V4L2_FIELD_NONE;
	fmt->colorspace = V4L2_COLORSPACE_RAW;
	fmt->ycbcr_enc = V4L2_YCBCR_ENC_DEFAULT;
	fmt->quantization = V4L2_QUANTIZATION_FULL_RANGE;
	fmt->xfer_func = V4L2_XFER_FUNC_NONE;
}

static int ov13855_set_pad_format(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state,
				  struct v4l2_subdev_format *fmt)
{
	struct ov13855 *ov13855 = to_ov13855(sd);
	s64 hblank, vblank, exposure_max, pixel_rate;
	const struct ov13855_mode *mode;

	mode = v4l2_find_nearest_size(ov13855_supported_modes,
				      ARRAY_SIZE(ov13855_supported_modes),
				      width, height,
				      fmt->format.width, fmt->format.height);

	ov13855_update_pad_format(mode, &fmt->format);

	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY || ov13855->mode == mode)
		goto set_format;

	__v4l2_ctrl_s_ctrl(ov13855->link_freq, mode->link_freq_index);

	pixel_rate = ov13855_pixel_rate(mode);
	__v4l2_ctrl_s_ctrl_int64(ov13855->pixel_rate, pixel_rate);

	/* Update limits and set FPS and exposure to default values */
	hblank = mode->hts - mode->width;
	__v4l2_ctrl_modify_range(ov13855->hblank, hblank, hblank, 1, hblank);

	vblank = mode->vts - mode->height;
	__v4l2_ctrl_modify_range(ov13855->vblank, vblank,
				 OV13855_VTS_MAX - mode->height, 1, vblank);
	__v4l2_ctrl_s_ctrl(ov13855->vblank, vblank);

	exposure_max = mode->vts - OV13855_EXPOSURE_MARGIN;
	__v4l2_ctrl_modify_range(ov13855->exposure, OV13855_EXPOSURE_MIN,
				 exposure_max, OV13855_EXPOSURE_STEP,
				 mode->exposure);
	__v4l2_ctrl_s_ctrl(ov13855->exposure, mode->exposure);

	if (ov13855->sd.ctrl_handler->error)
		return ov13855->sd.ctrl_handler->error;

	ov13855->mode = mode;

set_format:
	*v4l2_subdev_state_get_format(state, 0) = fmt->format;

	return 0;
}

static int ov13855_enum_mbus_code(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *sd_state,
				  struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index > 0)
		return -EINVAL;

	code->code = MEDIA_BUS_FMT_SBGGR10_1X10;

	return 0;
}

static int ov13855_enum_frame_size(struct v4l2_subdev *sd,
				   struct v4l2_subdev_state *sd_state,
				   struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index >= ARRAY_SIZE(ov13855_supported_modes))
		return -EINVAL;

	if (fse->code != MEDIA_BUS_FMT_SBGGR10_1X10)
		return -EINVAL;

	fse->min_width = ov13855_supported_modes[fse->index].width;
	fse->max_width = fse->min_width;
	fse->min_height = ov13855_supported_modes[fse->index].height;
	fse->max_height = fse->min_height;

	return 0;
}

static int ov13855_get_selection(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				 struct v4l2_subdev_selection *sel)
{
	switch (sel->target) {
	case V4L2_SEL_TGT_CROP:
	case V4L2_SEL_TGT_CROP_DEFAULT:
	case V4L2_SEL_TGT_CROP_BOUNDS:
	case V4L2_SEL_TGT_NATIVE_SIZE:
		sel->r.left = 0;
		sel->r.top = 0;
		sel->r.width = 4224;
		sel->r.height = 3136;
		return 0;
	default:
		return -EINVAL;
	}
}

static int ov13855_init_state(struct v4l2_subdev *sd,
			      struct v4l2_subdev_state *state)
{
	struct ov13855 *ov13855 = to_ov13855(sd);
	struct v4l2_subdev_format fmt = {
		.which = V4L2_SUBDEV_FORMAT_TRY,
		.pad = 0,
		.format = {
			.width = ov13855->mode->width,
			.height = ov13855->mode->height,
		},
	};

	ov13855_set_pad_format(sd, state, &fmt);

	return 0;
}

static const struct v4l2_subdev_video_ops ov13855_video_ops = {
	.s_stream = v4l2_subdev_s_stream_helper,
};

static const struct v4l2_subdev_pad_ops ov13855_pad_ops = {
	.set_fmt = ov13855_set_pad_format,
	.get_fmt = v4l2_subdev_get_fmt,
	.get_selection = ov13855_get_selection,
	.enum_mbus_code = ov13855_enum_mbus_code,
	.enum_frame_size = ov13855_enum_frame_size,
	.enable_streams = ov13855_enable_streams,
	.disable_streams = ov13855_disable_streams,
};

static const struct v4l2_subdev_ops ov13855_subdev_ops = {
	.video = &ov13855_video_ops,
	.pad = &ov13855_pad_ops,
};

static const struct v4l2_subdev_internal_ops ov13855_internal_ops = {
	.init_state = ov13855_init_state,
};

static const struct media_entity_operations ov13855_subdev_entity_ops = {
	.link_validate = v4l2_subdev_link_validate,
};

static int ov13855_identify_sensor(struct ov13855 *ov13855)
{
	u64 val;
	int ret;

	ret = cci_read(ov13855->regmap, OV13855_REG_CHIP_ID, &val, NULL);
	if (ret) {
		dev_err(ov13855->dev, "failed to read chip id: %d\n", ret);
		return ret;
	}

	if (val != OV13855_CHIP_ID) {
		dev_err(ov13855->dev, "chip id mismatch: %x!=%llx\n",
			OV13855_CHIP_ID, val);
		return -ENODEV;
	}

	return 0;
}

static int ov13855_check_hwcfg(struct ov13855 *ov13855)
{
	struct fwnode_handle *fwnode = dev_fwnode(ov13855->dev), *ep;
	struct v4l2_fwnode_endpoint bus_cfg = {
		.bus_type = V4L2_MBUS_CSI2_DPHY,
	};
	unsigned long freq_bitmap;
	int ret;

	if (!fwnode)
		return -ENODEV;

	ep = fwnode_graph_get_next_endpoint(fwnode, NULL);
	if (!ep)
		return -EINVAL;

	ret = v4l2_fwnode_endpoint_alloc_parse(ep, &bus_cfg);
	fwnode_handle_put(ep);
	if (ret)
		return ret;

	if (bus_cfg.bus.mipi_csi2.num_data_lanes != OV13855_DATA_LANES) {
		dev_err(ov13855->dev, "Invalid number of data lanes: %u\n",
			bus_cfg.bus.mipi_csi2.num_data_lanes);
		ret = -EINVAL;
		goto endpoint_free;
	}

	ret = v4l2_link_freq_to_bitmap(ov13855->dev, bus_cfg.link_frequencies,
				       bus_cfg.nr_of_link_frequencies,
				       ov13855_link_freq_menu,
				       ARRAY_SIZE(ov13855_link_freq_menu),
				       &freq_bitmap);
	if (!ret && freq_bitmap != GENMASK(ARRAY_SIZE(ov13855_link_freq_menu) - 1, 0)) {
		dev_err(ov13855->dev, "all link frequencies are needed\n");
		ret = -EINVAL;
	}

endpoint_free:
	v4l2_fwnode_endpoint_free(&bus_cfg);

	return ret;
}

static int ov13855_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct ov13855 *ov13855 = to_ov13855(sd);
	int ret;

	ret = regulator_bulk_enable(OV13855_NUM_SUPPLIES, ov13855->supplies);
	if (ret)
		return ret;

	ret = clk_prepare_enable(ov13855->mclk);
	if (ret)
		goto disable_regulators;

	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(ov13855->reset_gpio, 0);
	/* 8192 XVCLK cycles before the first SCCB transaction, and margin */
	usleep_range(5 * USEC_PER_MSEC, 6 * USEC_PER_MSEC);

	return 0;

disable_regulators:
	regulator_bulk_disable(OV13855_NUM_SUPPLIES, ov13855->supplies);

	return ret;
}

static int ov13855_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct ov13855 *ov13855 = to_ov13855(sd);

	gpiod_set_value_cansleep(ov13855->reset_gpio, 1);

	clk_disable_unprepare(ov13855->mclk);

	regulator_bulk_disable(OV13855_NUM_SUPPLIES, ov13855->supplies);

	return 0;
}

static int ov13855_probe(struct i2c_client *client)
{
	struct ov13855 *ov13855;
	unsigned long freq;
	unsigned int i;
	int ret;

	ov13855 = devm_kzalloc(&client->dev, sizeof(*ov13855), GFP_KERNEL);
	if (!ov13855)
		return -ENOMEM;

	ov13855->dev = &client->dev;
	v4l2_i2c_subdev_init(&ov13855->sd, client, &ov13855_subdev_ops);

	ov13855->regmap = devm_cci_regmap_init_i2c(client, 16);
	if (IS_ERR(ov13855->regmap))
		return dev_err_probe(ov13855->dev, PTR_ERR(ov13855->regmap),
				     "failed to init CCI\n");

	ov13855->mclk = devm_v4l2_sensor_clk_get(ov13855->dev, NULL);
	if (IS_ERR(ov13855->mclk))
		return dev_err_probe(ov13855->dev, PTR_ERR(ov13855->mclk),
				     "failed to get MCLK clock\n");

	freq = clk_get_rate(ov13855->mclk);
	if (freq != OV13855_MCLK_FREQ_24MHZ)
		return dev_err_probe(ov13855->dev, -EINVAL,
				     "MCLK clock frequency %lu is not supported\n",
				     freq);

	ret = ov13855_check_hwcfg(ov13855);
	if (ret)
		return dev_err_probe(ov13855->dev, ret,
				     "failed to check HW configuration\n");

	ov13855->reset_gpio = devm_gpiod_get_optional(ov13855->dev, "reset",
						      GPIOD_OUT_HIGH);
	if (IS_ERR(ov13855->reset_gpio))
		return dev_err_probe(ov13855->dev, PTR_ERR(ov13855->reset_gpio),
				     "cannot get reset GPIO\n");

	for (i = 0; i < OV13855_NUM_SUPPLIES; i++)
		ov13855->supplies[i].supply = ov13855_supply_names[i];

	ret = devm_regulator_bulk_get(ov13855->dev, OV13855_NUM_SUPPLIES,
				      ov13855->supplies);
	if (ret)
		return dev_err_probe(ov13855->dev, ret,
				     "failed to get supply regulators\n");

	/* The sensor must be powered on to read the CHIP_ID register */
	ret = ov13855_power_on(ov13855->dev);
	if (ret)
		return ret;

	ret = ov13855_identify_sensor(ov13855);
	if (ret) {
		dev_err_probe(ov13855->dev, ret, "failed to find sensor\n");
		goto power_off;
	}

	ov13855->mode = &ov13855_supported_modes[0];
	ret = ov13855_init_controls(ov13855);
	if (ret) {
		dev_err_probe(ov13855->dev, ret, "failed to init controls\n");
		goto power_off;
	}

	ov13855->sd.state_lock = ov13855->ctrl_handler.lock;
	ov13855->sd.internal_ops = &ov13855_internal_ops;
	ov13855->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	ov13855->sd.entity.ops = &ov13855_subdev_entity_ops;
	ov13855->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	ov13855->pad.flags = MEDIA_PAD_FL_SOURCE;

	ret = media_entity_pads_init(&ov13855->sd.entity, 1, &ov13855->pad);
	if (ret) {
		dev_err_probe(ov13855->dev, ret,
			      "failed to init media entity pads\n");
		goto v4l2_ctrl_handler_free;
	}

	ret = v4l2_subdev_init_finalize(&ov13855->sd);
	if (ret < 0) {
		dev_err_probe(ov13855->dev, ret,
			      "failed to init media entity pads\n");
		goto media_entity_cleanup;
	}

	pm_runtime_set_active(ov13855->dev);
	pm_runtime_enable(ov13855->dev);

	ret = v4l2_async_register_subdev_sensor(&ov13855->sd);
	if (ret < 0) {
		dev_err_probe(ov13855->dev, ret,
			      "failed to register V4L2 subdev\n");
		goto subdev_cleanup;
	}

	pm_runtime_set_autosuspend_delay(ov13855->dev, 1000);
	pm_runtime_use_autosuspend(ov13855->dev);
	pm_runtime_idle(ov13855->dev);

	return 0;

subdev_cleanup:
	v4l2_subdev_cleanup(&ov13855->sd);
	pm_runtime_disable(ov13855->dev);
	pm_runtime_set_suspended(ov13855->dev);

media_entity_cleanup:
	media_entity_cleanup(&ov13855->sd.entity);

v4l2_ctrl_handler_free:
	v4l2_ctrl_handler_free(ov13855->sd.ctrl_handler);

power_off:
	ov13855_power_off(ov13855->dev);

	return ret;
}

static void ov13855_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct ov13855 *ov13855 = to_ov13855(sd);

	v4l2_async_unregister_subdev(sd);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(sd->ctrl_handler);
	pm_runtime_disable(ov13855->dev);

	if (!pm_runtime_status_suspended(ov13855->dev)) {
		ov13855_power_off(ov13855->dev);
		pm_runtime_set_suspended(ov13855->dev);
	}
}

static const struct dev_pm_ops ov13855_pm_ops = {
	SET_RUNTIME_PM_OPS(ov13855_power_off, ov13855_power_on, NULL)
};

static const struct of_device_id ov13855_of_match[] = {
	{ .compatible = "ovti,ov13855" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, ov13855_of_match);

static struct i2c_driver ov13855_i2c_driver = {
	.driver = {
		.name = "ov13855",
		.pm = &ov13855_pm_ops,
		.of_match_table = ov13855_of_match,
	},
	.probe = ov13855_probe,
	.remove = ov13855_remove,
};

module_i2c_driver(ov13855_i2c_driver);

MODULE_DESCRIPTION("OmniVision OV13855 image sensor driver");
MODULE_LICENSE("GPL");
