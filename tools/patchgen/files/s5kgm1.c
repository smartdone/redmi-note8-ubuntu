// SPDX-License-Identifier: GPL-2.0
/*
 * Samsung S5KGM1 (ISOCELL GM1) 48 MP image sensor driver
 *
 * Structure after the mainline s5k3m5 driver (Linaro), the Samsung register
 * map is the same family. Settings as used by the Xiaomi Redmi Note 8
 * (ginkgo) main camera module: 24 MHz MCLK, 4 MIPI CSI-2 lanes at
 * 1152 Mbit/s, 2x2 binned 4000x3000 and 4x4 binned 2000x1500 output.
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

#define S5KGM1_LINK_FREQ_576MHZ		(576 * HZ_PER_MHZ)
#define S5KGM1_PIXEL_RATE		(460800 * HZ_PER_KHZ)
#define S5KGM1_MCLK_FREQ_24MHZ		(24 * HZ_PER_MHZ)
#define S5KGM1_DATA_LANES		4

#define S5KGM1_REG_CHIP_ID		CCI_REG16(0x0000)
#define S5KGM1_CHIP_ID			0x08d1

#define S5KGM1_REG_PAGE			CCI_REG16(0x6028)
#define S5KGM1_REG_SOFT_RESET		CCI_REG16(0x6010)

#define S5KGM1_REG_CTRL_MODE		CCI_REG16(0x0100)
#define S5KGM1_MODE_STREAMING		BIT(8)

#define S5KGM1_REG_EXPOSURE		CCI_REG16(0x0202)
#define S5KGM1_EXPOSURE_MIN		4
#define S5KGM1_EXPOSURE_STEP		1
#define S5KGM1_EXPOSURE_MARGIN		8

/* 0x20 is 1x */
#define S5KGM1_REG_AGAIN		CCI_REG16(0x0204)
#define S5KGM1_AGAIN_MIN		0x20
#define S5KGM1_AGAIN_MAX		0x200
#define S5KGM1_AGAIN_STEP		1
#define S5KGM1_AGAIN_DEFAULT		0x20

#define S5KGM1_REG_VTS			CCI_REG16(0x0340)
#define S5KGM1_VTS_MAX			0xffff

#define S5KGM1_REG_TEST_PATTERN		CCI_REG16(0x0600)

#define to_s5kgm1(_sd)			container_of(_sd, struct s5kgm1, sd)

static const s64 s5kgm1_link_freq_menu[] = {
	S5KGM1_LINK_FREQ_576MHZ,
};

struct s5kgm1_mode {
	u32 width;
	u32 height;
	u32 hts;			/* line length in pixel clock cycles */
	u32 vts;			/* default frame length in lines */
	u32 exposure;			/* default exposure in lines */
	const struct cci_reg_sequence *regs;
	unsigned int num_regs;
};

static const char * const s5kgm1_test_pattern_menu[] = {
	"Disabled",
	"Solid colour",
	"Colour bars",
	"Fade to grey colour bars",
	"PN9",
};

static const char * const s5kgm1_supply_names[] = {
	"vddio",	/* Digital I/O power */
	"vdda",		/* Analog power */
	"vddd",		/* Digital core power */
	"afvdd",	/* Autofocus power */
};

#define S5KGM1_NUM_SUPPLIES	ARRAY_SIZE(s5kgm1_supply_names)

struct s5kgm1 {
	struct device *dev;
	struct regmap *regmap;
	struct clk *mclk;
	struct gpio_desc *reset_gpio;
	struct regulator_bulk_data supplies[S5KGM1_NUM_SUPPLIES];

	struct v4l2_subdev sd;
	struct media_pad pad;

	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *link_freq;
	struct v4l2_ctrl *pixel_rate;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *exposure;

	const struct s5kgm1_mode *mode;
};

/* after the soft reset: patch upload and global settings */
static const struct cci_reg_sequence s5kgm1_init_regs[] = {
	{ CCI_REG16(0x6214), 0x7971 },
	{ CCI_REG16(0x6218), 0x7150 },
	{ CCI_REG16(0x0a02), 0x0074 },
	{ CCI_REG16(0x6028), 0x2000 },
	{ CCI_REG16(0x602a), 0x3f5c },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0549 },
	{ CCI_REG16(0x6f12), 0x0448 },
	{ CCI_REG16(0x6f12), 0x054a },
	{ CCI_REG16(0x6f12), 0xc1f8 },
	{ CCI_REG16(0x6f12), 0x5005 },
	{ CCI_REG16(0x6f12), 0x101a },
	{ CCI_REG16(0x6f12), 0xa1f8 },
	{ CCI_REG16(0x6f12), 0x5405 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xcfb9 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x4470 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x2e30 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x6e00 },
	{ CCI_REG16(0x6f12), 0x2de9 },
	{ CCI_REG16(0x6f12), 0xff5f },
	{ CCI_REG16(0x6f12), 0xf848 },
	{ CCI_REG16(0x6f12), 0x8b46 },
	{ CCI_REG16(0x6f12), 0x1746 },
	{ CCI_REG16(0x6f12), 0x0068 },
	{ CCI_REG16(0x6f12), 0x9a46 },
	{ CCI_REG16(0x6f12), 0x4fea },
	{ CCI_REG16(0x6f12), 0x1049 },
	{ CCI_REG16(0x6f12), 0x80b2 },
	{ CCI_REG16(0x6f12), 0x8046 },
	{ CCI_REG16(0x6f12), 0x0146 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0x4846 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x02fa },
	{ CCI_REG16(0x6f12), 0xf24d },
	{ CCI_REG16(0x6f12), 0x95f8 },
	{ CCI_REG16(0x6f12), 0x6d00 },
	{ CCI_REG16(0x6f12), 0x0228 },
	{ CCI_REG16(0x6f12), 0x35d0 },
	{ CCI_REG16(0x6f12), 0x0224 },
	{ CCI_REG16(0x6f12), 0xf04e },
	{ CCI_REG16(0x6f12), 0x5346 },
	{ CCI_REG16(0x6f12), 0xb6f8 },
	{ CCI_REG16(0x6f12), 0xb802 },
	{ CCI_REG16(0x6f12), 0xb0fb },
	{ CCI_REG16(0x6f12), 0xf4f0 },
	{ CCI_REG16(0x6f12), 0xa6f8 },
	{ CCI_REG16(0x6f12), 0xb802 },
	{ CCI_REG16(0x6f12), 0xd5f8 },
	{ CCI_REG16(0x6f12), 0x1411 },
	{ CCI_REG16(0x6f12), 0x06f5 },
	{ CCI_REG16(0x6f12), 0x2e76 },
	{ CCI_REG16(0x6f12), 0x6143 },
	{ CCI_REG16(0x6f12), 0xc5f8 },
	{ CCI_REG16(0x6f12), 0x1411 },
	{ CCI_REG16(0x6f12), 0xb5f8 },
	{ CCI_REG16(0x6f12), 0x8c11 },
	{ CCI_REG16(0x6f12), 0x411a },
	{ CCI_REG16(0x6f12), 0x89b2 },
	{ CCI_REG16(0x6f12), 0x25f8 },
	{ CCI_REG16(0x6f12), 0x981b },
	{ CCI_REG16(0x6f12), 0x35f8 },
	{ CCI_REG16(0x6f12), 0x142c },
	{ CCI_REG16(0x6f12), 0x6243 },
	{ CCI_REG16(0x6f12), 0x521e },
	{ CCI_REG16(0x6f12), 0x00fb },
	{ CCI_REG16(0x6f12), 0x0210 },
	{ CCI_REG16(0x6f12), 0xb5f8 },
	{ CCI_REG16(0x6f12), 0xf210 },
	{ CCI_REG16(0x6f12), 0x07fb },
	{ CCI_REG16(0x6f12), 0x04f2 },
	{ CCI_REG16(0x6f12), 0x0844 },
	{ CCI_REG16(0x6f12), 0xc5f8 },
	{ CCI_REG16(0x6f12), 0xf800 },
	{ CCI_REG16(0x6f12), 0x5946 },
	{ CCI_REG16(0x6f12), 0x0098 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xdbf9 },
	{ CCI_REG16(0x6f12), 0x3088 },
	{ CCI_REG16(0x6f12), 0x4146 },
	{ CCI_REG16(0x6f12), 0x6043 },
	{ CCI_REG16(0x6f12), 0x3080 },
	{ CCI_REG16(0x6f12), 0xe86f },
	{ CCI_REG16(0x6f12), 0x0122 },
	{ CCI_REG16(0x6f12), 0xb0fb },
	{ CCI_REG16(0x6f12), 0xf4f0 },
	{ CCI_REG16(0x6f12), 0xe867 },
	{ CCI_REG16(0x6f12), 0x04b0 },
	{ CCI_REG16(0x6f12), 0x4846 },
	{ CCI_REG16(0x6f12), 0xbde8 },
	{ CCI_REG16(0x6f12), 0xf05f },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xc7b9 },
	{ CCI_REG16(0x6f12), 0x0124 },
	{ CCI_REG16(0x6f12), 0xc8e7 },
	{ CCI_REG16(0x6f12), 0x2de9 },
	{ CCI_REG16(0x6f12), 0xf041 },
	{ CCI_REG16(0x6f12), 0x8046 },
	{ CCI_REG16(0x6f12), 0xd148 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0x4168 },
	{ CCI_REG16(0x6f12), 0x0d0c },
	{ CCI_REG16(0x6f12), 0x8eb2 },
	{ CCI_REG16(0x6f12), 0x3146 },
	{ CCI_REG16(0x6f12), 0x2846 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xb9f9 },
	{ CCI_REG16(0x6f12), 0xd04c },
	{ CCI_REG16(0x6f12), 0xce4f },
	{ CCI_REG16(0x6f12), 0x2078 },
	{ CCI_REG16(0x6f12), 0x97f8 },
	{ CCI_REG16(0x6f12), 0x8b12 },
	{ CCI_REG16(0x6f12), 0x10fb },
	{ CCI_REG16(0x6f12), 0x01f0 },
	{ CCI_REG16(0x6f12), 0x2070 },
	{ CCI_REG16(0x6f12), 0x4046 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xb8f9 },
	{ CCI_REG16(0x6f12), 0x2078 },
	{ CCI_REG16(0x6f12), 0x97f8 },
	{ CCI_REG16(0x6f12), 0x8b12 },
	{ CCI_REG16(0x6f12), 0x0122 },
	{ CCI_REG16(0x6f12), 0xb0fb },
	{ CCI_REG16(0x6f12), 0xf1f0 },
	{ CCI_REG16(0x6f12), 0x2070 },
	{ CCI_REG16(0x6f12), 0x3146 },
	{ CCI_REG16(0x6f12), 0x2846 },
	{ CCI_REG16(0x6f12), 0xbde8 },
	{ CCI_REG16(0x6f12), 0xf041 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xa1b9 },
	{ CCI_REG16(0x6f12), 0x2de9 },
	{ CCI_REG16(0x6f12), 0xff47 },
	{ CCI_REG16(0x6f12), 0x8146 },
	{ CCI_REG16(0x6f12), 0xbf48 },
	{ CCI_REG16(0x6f12), 0x1746 },
	{ CCI_REG16(0x6f12), 0x8846 },
	{ CCI_REG16(0x6f12), 0x8068 },
	{ CCI_REG16(0x6f12), 0x1c46 },
	{ CCI_REG16(0x6f12), 0x85b2 },
	{ CCI_REG16(0x6f12), 0x060c },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0x2946 },
	{ CCI_REG16(0x6f12), 0x3046 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x92f9 },
	{ CCI_REG16(0x6f12), 0x2346 },
	{ CCI_REG16(0x6f12), 0x3a46 },
	{ CCI_REG16(0x6f12), 0x4146 },
	{ CCI_REG16(0x6f12), 0x4846 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x9bf9 },
	{ CCI_REG16(0x6f12), 0xba4a },
	{ CCI_REG16(0x6f12), 0x9088 },
	{ CCI_REG16(0x6f12), 0xf0b3 },
	{ CCI_REG16(0x6f12), 0xb748 },
	{ CCI_REG16(0x6f12), 0x90f8 },
	{ CCI_REG16(0x6f12), 0xba10 },
	{ CCI_REG16(0x6f12), 0xd1b3 },
	{ CCI_REG16(0x6f12), 0xd0f8 },
	{ CCI_REG16(0x6f12), 0x2801 },
	{ CCI_REG16(0x6f12), 0x1168 },
	{ CCI_REG16(0x6f12), 0x8842 },
	{ CCI_REG16(0x6f12), 0x00d3 },
	{ CCI_REG16(0x6f12), 0x0846 },
	{ CCI_REG16(0x6f12), 0x010a },
	{ CCI_REG16(0x6f12), 0xb1fa },
	{ CCI_REG16(0x6f12), 0x81f0 },
	{ CCI_REG16(0x6f12), 0xc0f1 },
	{ CCI_REG16(0x6f12), 0x1700 },
	{ CCI_REG16(0x6f12), 0xc140 },
	{ CCI_REG16(0x6f12), 0x02eb },
	{ CCI_REG16(0x6f12), 0x4000 },
	{ CCI_REG16(0x6f12), 0xc9b2 },
	{ CCI_REG16(0x6f12), 0x0389 },
	{ CCI_REG16(0x6f12), 0xc288 },
	{ CCI_REG16(0x6f12), 0x9b1a },
	{ CCI_REG16(0x6f12), 0x4b43 },
	{ CCI_REG16(0x6f12), 0x8033 },
	{ CCI_REG16(0x6f12), 0x02eb },
	{ CCI_REG16(0x6f12), 0x2322 },
	{ CCI_REG16(0x6f12), 0x0092 },
	{ CCI_REG16(0x6f12), 0x438a },
	{ CCI_REG16(0x6f12), 0x028a },
	{ CCI_REG16(0x6f12), 0x9b1a },
	{ CCI_REG16(0x6f12), 0x4b43 },
	{ CCI_REG16(0x6f12), 0x8033 },
	{ CCI_REG16(0x6f12), 0x02eb },
	{ CCI_REG16(0x6f12), 0x2322 },
	{ CCI_REG16(0x6f12), 0x0192 },
	{ CCI_REG16(0x6f12), 0x838b },
	{ CCI_REG16(0x6f12), 0x428b },
	{ CCI_REG16(0x6f12), 0x9b1a },
	{ CCI_REG16(0x6f12), 0x4b43 },
	{ CCI_REG16(0x6f12), 0x8033 },
	{ CCI_REG16(0x6f12), 0x02eb },
	{ CCI_REG16(0x6f12), 0x2322 },
	{ CCI_REG16(0x6f12), 0x0292 },
	{ CCI_REG16(0x6f12), 0xc28c },
	{ CCI_REG16(0x6f12), 0x808c },
	{ CCI_REG16(0x6f12), 0x121a },
	{ CCI_REG16(0x6f12), 0x4a43 },
	{ CCI_REG16(0x6f12), 0x8032 },
	{ CCI_REG16(0x6f12), 0x00eb },
	{ CCI_REG16(0x6f12), 0x2220 },
	{ CCI_REG16(0x6f12), 0x0390 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0x6846 },
	{ CCI_REG16(0x6f12), 0x54f8 },
	{ CCI_REG16(0x6f12), 0x2210 },
	{ CCI_REG16(0x6f12), 0x50f8 },
	{ CCI_REG16(0x6f12), 0x2230 },
	{ CCI_REG16(0x6f12), 0x5943 },
	{ CCI_REG16(0x6f12), 0x090b },
	{ CCI_REG16(0x6f12), 0x44f8 },
	{ CCI_REG16(0x6f12), 0x2210 },
	{ CCI_REG16(0x6f12), 0x521c },
	{ CCI_REG16(0x6f12), 0x00e0 },
	{ CCI_REG16(0x6f12), 0x01e0 },
	{ CCI_REG16(0x6f12), 0x042a },
	{ CCI_REG16(0x6f12), 0xf2d3 },
	{ CCI_REG16(0x6f12), 0x04b0 },
	{ CCI_REG16(0x6f12), 0x2946 },
	{ CCI_REG16(0x6f12), 0x3046 },
	{ CCI_REG16(0x6f12), 0xbde8 },
	{ CCI_REG16(0x6f12), 0xf047 },
	{ CCI_REG16(0x6f12), 0x0122 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x3fb9 },
	{ CCI_REG16(0x6f12), 0x2de9 },
	{ CCI_REG16(0x6f12), 0xf041 },
	{ CCI_REG16(0x6f12), 0x954c },
	{ CCI_REG16(0x6f12), 0x9349 },
	{ CCI_REG16(0x6f12), 0x0646 },
	{ CCI_REG16(0x6f12), 0x94f8 },
	{ CCI_REG16(0x6f12), 0x6970 },
	{ CCI_REG16(0x6f12), 0x8988 },
	{ CCI_REG16(0x6f12), 0x94f8 },
	{ CCI_REG16(0x6f12), 0x8120 },
	{ CCI_REG16(0x6f12), 0x0020 },
	{ CCI_REG16(0x6f12), 0xc1b1 },
	{ CCI_REG16(0x6f12), 0x2146 },
	{ CCI_REG16(0x6f12), 0xd1f8 },
	{ CCI_REG16(0x6f12), 0x9410 },
	{ CCI_REG16(0x6f12), 0x72b1 },
	{ CCI_REG16(0x6f12), 0x8fb1 },
	{ CCI_REG16(0x6f12), 0x0846 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x3ff9 },
	{ CCI_REG16(0x6f12), 0x0546 },
	{ CCI_REG16(0x6f12), 0xe06f },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x3bf9 },
	{ CCI_REG16(0x6f12), 0x8542 },
	{ CCI_REG16(0x6f12), 0x02d2 },
	{ CCI_REG16(0x6f12), 0xd4f8 },
	{ CCI_REG16(0x6f12), 0x9400 },
	{ CCI_REG16(0x6f12), 0x26e0 },
	{ CCI_REG16(0x6f12), 0xe06f },
	{ CCI_REG16(0x6f12), 0x24e0 },
	{ CCI_REG16(0x6f12), 0x002f },
	{ CCI_REG16(0x6f12), 0xfbd1 },
	{ CCI_REG16(0x6f12), 0x002a },
	{ CCI_REG16(0x6f12), 0x24d0 },
	{ CCI_REG16(0x6f12), 0x0846 },
	{ CCI_REG16(0x6f12), 0x1ee0 },
	{ CCI_REG16(0x6f12), 0x8149 },
	{ CCI_REG16(0x6f12), 0x0d8e },
	{ CCI_REG16(0x6f12), 0x496b },
	{ CCI_REG16(0x6f12), 0x4b42 },
	{ CCI_REG16(0x6f12), 0x77b1 },
	{ CCI_REG16(0x6f12), 0x8148 },
	{ CCI_REG16(0x6f12), 0x806f },
	{ CCI_REG16(0x6f12), 0x10e0 },
	{ CCI_REG16(0x6f12), 0x4242 },
	{ CCI_REG16(0x6f12), 0x00e0 },
	{ CCI_REG16(0x6f12), 0x0246 },
	{ CCI_REG16(0x6f12), 0x0029 },
	{ CCI_REG16(0x6f12), 0x0fdb },
	{ CCI_REG16(0x6f12), 0x8a42 },
	{ CCI_REG16(0x6f12), 0x0fdd },
	{ CCI_REG16(0x6f12), 0x3046 },
	{ CCI_REG16(0x6f12), 0xbde8 },
	{ CCI_REG16(0x6f12), 0xf041 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x1fb9 },
	{ CCI_REG16(0x6f12), 0x002a },
	{ CCI_REG16(0x6f12), 0x0cd0 },
	{ CCI_REG16(0x6f12), 0x7848 },
	{ CCI_REG16(0x6f12), 0xd0f8 },
	{ CCI_REG16(0x6f12), 0x8c00 },
	{ CCI_REG16(0x6f12), 0x25b1 },
	{ CCI_REG16(0x6f12), 0x0028 },
	{ CCI_REG16(0x6f12), 0xedda },
	{ CCI_REG16(0x6f12), 0xeae7 },
	{ CCI_REG16(0x6f12), 0x1946 },
	{ CCI_REG16(0x6f12), 0xede7 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x17f9 },
	{ CCI_REG16(0x6f12), 0xe060 },
	{ CCI_REG16(0x6f12), 0x0120 },
	{ CCI_REG16(0x6f12), 0xbde8 },
	{ CCI_REG16(0x6f12), 0xf081 },
	{ CCI_REG16(0x6f12), 0x2de9 },
	{ CCI_REG16(0x6f12), 0xf35f },
	{ CCI_REG16(0x6f12), 0xdff8 },
	{ CCI_REG16(0x6f12), 0xb0a1 },
	{ CCI_REG16(0x6f12), 0x0c46 },
	{ CCI_REG16(0x6f12), 0xbaf8 },
	{ CCI_REG16(0x6f12), 0xbe04 },
	{ CCI_REG16(0x6f12), 0x08b1 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x0ef9 },
	{ CCI_REG16(0x6f12), 0x6c4e },
	{ CCI_REG16(0x6f12), 0x3088 },
	{ CCI_REG16(0x6f12), 0x0128 },
	{ CCI_REG16(0x6f12), 0x06d1 },
	{ CCI_REG16(0x6f12), 0x002c },
	{ CCI_REG16(0x6f12), 0x04d1 },
	{ CCI_REG16(0x6f12), 0x684d },
	{ CCI_REG16(0x6f12), 0x2889 },
	{ CCI_REG16(0x6f12), 0x18b1 },
	{ CCI_REG16(0x6f12), 0x401e },
	{ CCI_REG16(0x6f12), 0x2881 },
	{ CCI_REG16(0x6f12), 0xbde8 },
	{ CCI_REG16(0x6f12), 0xfc9f },
	{ CCI_REG16(0x6f12), 0xdff8 },
	{ CCI_REG16(0x6f12), 0x9891 },
	{ CCI_REG16(0x6f12), 0xd9f8 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0xb0f8 },
	{ CCI_REG16(0x6f12), 0xd602 },
	{ CCI_REG16(0x6f12), 0x38b1 },
	{ CCI_REG16(0x6f12), 0x3089 },
	{ CCI_REG16(0x6f12), 0x401c },
	{ CCI_REG16(0x6f12), 0x80b2 },
	{ CCI_REG16(0x6f12), 0x3081 },
	{ CCI_REG16(0x6f12), 0xff28 },
	{ CCI_REG16(0x6f12), 0x01d9 },
	{ CCI_REG16(0x6f12), 0xe889 },
	{ CCI_REG16(0x6f12), 0x3081 },
	{ CCI_REG16(0x6f12), 0x6048 },
	{ CCI_REG16(0x6f12), 0x4ff0 },
	{ CCI_REG16(0x6f12), 0x0008 },
	{ CCI_REG16(0x6f12), 0xc6f8 },
	{ CCI_REG16(0x6f12), 0x0c80 },
	{ CCI_REG16(0x6f12), 0xb0f8 },
	{ CCI_REG16(0x6f12), 0x5eb0 },
	{ CCI_REG16(0x6f12), 0x40f2 },
	{ CCI_REG16(0x6f12), 0xff31 },
	{ CCI_REG16(0x6f12), 0x0b20 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xebf8 },
	{ CCI_REG16(0x6f12), 0xd9f8 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0027 },
	{ CCI_REG16(0x6f12), 0x3c46 },
	{ CCI_REG16(0x6f12), 0xb0f8 },
	{ CCI_REG16(0x6f12), 0xd412 },
	{ CCI_REG16(0x6f12), 0x21b1 },
	{ CCI_REG16(0x6f12), 0x0098 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xd2f8 },
	{ CCI_REG16(0x6f12), 0x0746 },
	{ CCI_REG16(0x6f12), 0x0be0 },
	{ CCI_REG16(0x6f12), 0xb0f8 },
	{ CCI_REG16(0x6f12), 0xd602 },
	{ CCI_REG16(0x6f12), 0x40b1 },
	{ CCI_REG16(0x6f12), 0x3089 },
	{ CCI_REG16(0x6f12), 0xe989 },
	{ CCI_REG16(0x6f12), 0x8842 },
	{ CCI_REG16(0x6f12), 0x04d3 },
	{ CCI_REG16(0x6f12), 0x0098 },
	{ CCI_REG16(0x6f12), 0xfff7 },
	{ CCI_REG16(0x6f12), 0x6eff },
	{ CCI_REG16(0x6f12), 0x0746 },
	{ CCI_REG16(0x6f12), 0x0124 },
	{ CCI_REG16(0x6f12), 0x3846 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xd5f8 },
	{ CCI_REG16(0x6f12), 0xd9f8 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0xb0f8 },
	{ CCI_REG16(0x6f12), 0xd602 },
	{ CCI_REG16(0x6f12), 0x08b9 },
	{ CCI_REG16(0x6f12), 0xa6f8 },
	{ CCI_REG16(0x6f12), 0x0280 },
	{ CCI_REG16(0x6f12), 0xc7b3 },
	{ CCI_REG16(0x6f12), 0x4746 },
	{ CCI_REG16(0x6f12), 0xa6f8 },
	{ CCI_REG16(0x6f12), 0x0880 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xcdf8 },
	{ CCI_REG16(0x6f12), 0xf068 },
	{ CCI_REG16(0x6f12), 0x3061 },
	{ CCI_REG16(0x6f12), 0x688d },
	{ CCI_REG16(0x6f12), 0x50b3 },
	{ CCI_REG16(0x6f12), 0xa88d },
	{ CCI_REG16(0x6f12), 0x50bb },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0xcaf8 },
	{ CCI_REG16(0x6f12), 0xa889 },
	{ CCI_REG16(0x6f12), 0x20b3 },
	{ CCI_REG16(0x6f12), 0x1cb3 },
	{ CCI_REG16(0x6f12), 0x706b },
	{ CCI_REG16(0x6f12), 0xaa88 },
	{ CCI_REG16(0x6f12), 0xdaf8 },
	{ CCI_REG16(0x6f12), 0x0815 },
	{ CCI_REG16(0x6f12), 0xcab1 },
	{ CCI_REG16(0x6f12), 0x8842 },
	{ CCI_REG16(0x6f12), 0x0cdb },
	{ CCI_REG16(0x6f12), 0x90fb },
	{ CCI_REG16(0x6f12), 0xf1f3 },
	{ CCI_REG16(0x6f12), 0x90fb },
	{ CCI_REG16(0x6f12), 0xf1f2 },
	{ CCI_REG16(0x6f12), 0x01fb },
	{ CCI_REG16(0x6f12), 0x1303 },
	{ CCI_REG16(0x6f12), 0xb3eb },
	{ CCI_REG16(0x6f12), 0x610f },
	{ CCI_REG16(0x6f12), 0x00dd },
	{ CCI_REG16(0x6f12), 0x521c },
	{ CCI_REG16(0x6f12), 0x01fb },
	{ CCI_REG16(0x6f12), 0x1200 },
	{ CCI_REG16(0x6f12), 0x0be0 },
	{ CCI_REG16(0x6f12), 0x91fb },
	{ CCI_REG16(0x6f12), 0xf0f3 },
	{ CCI_REG16(0x6f12), 0x91fb },
	{ CCI_REG16(0x6f12), 0xf0f2 },
	{ CCI_REG16(0x6f12), 0x00fb },
	{ CCI_REG16(0x6f12), 0x1313 },
	{ CCI_REG16(0x6f12), 0xb3eb },
	{ CCI_REG16(0x6f12), 0x600f },
	{ CCI_REG16(0x6f12), 0x00dd },
	{ CCI_REG16(0x6f12), 0x521c },
	{ CCI_REG16(0x6f12), 0x5043 },
	{ CCI_REG16(0x6f12), 0x401a },
	{ CCI_REG16(0x6f12), 0xf168 },
	{ CCI_REG16(0x6f12), 0x01eb },
	{ CCI_REG16(0x6f12), 0x4000 },
	{ CCI_REG16(0x6f12), 0xf060 },
	{ CCI_REG16(0x6f12), 0xa88d },
	{ CCI_REG16(0x6f12), 0x10b1 },
	{ CCI_REG16(0x6f12), 0xf089 },
	{ CCI_REG16(0x6f12), 0x3087 },
	{ CCI_REG16(0x6f12), 0xaf85 },
	{ CCI_REG16(0x6f12), 0x5846 },
	{ CCI_REG16(0x6f12), 0xbde8 },
	{ CCI_REG16(0x6f12), 0xfc5f },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x9eb8 },
	{ CCI_REG16(0x6f12), 0x70b5 },
	{ CCI_REG16(0x6f12), 0x2349 },
	{ CCI_REG16(0x6f12), 0x0446 },
	{ CCI_REG16(0x6f12), 0x0020 },
	{ CCI_REG16(0x6f12), 0xc1f8 },
	{ CCI_REG16(0x6f12), 0x3005 },
	{ CCI_REG16(0x6f12), 0x1e48 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0xc168 },
	{ CCI_REG16(0x6f12), 0x0d0c },
	{ CCI_REG16(0x6f12), 0x8eb2 },
	{ CCI_REG16(0x6f12), 0x3146 },
	{ CCI_REG16(0x6f12), 0x2846 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x53f8 },
	{ CCI_REG16(0x6f12), 0x2046 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x91f8 },
	{ CCI_REG16(0x6f12), 0x3146 },
	{ CCI_REG16(0x6f12), 0x2846 },
	{ CCI_REG16(0x6f12), 0xbde8 },
	{ CCI_REG16(0x6f12), 0x7040 },
	{ CCI_REG16(0x6f12), 0x0122 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x49b8 },
	{ CCI_REG16(0x6f12), 0x10b5 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0xaff2 },
	{ CCI_REG16(0x6f12), 0x9731 },
	{ CCI_REG16(0x6f12), 0x1c48 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x88f8 },
	{ CCI_REG16(0x6f12), 0x114c },
	{ CCI_REG16(0x6f12), 0x0122 },
	{ CCI_REG16(0x6f12), 0xaff2 },
	{ CCI_REG16(0x6f12), 0x0d31 },
	{ CCI_REG16(0x6f12), 0x2060 },
	{ CCI_REG16(0x6f12), 0x1948 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x80f8 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0xaff2 },
	{ CCI_REG16(0x6f12), 0xd121 },
	{ CCI_REG16(0x6f12), 0x6060 },
	{ CCI_REG16(0x6f12), 0x1648 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x79f8 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0xaff2 },
	{ CCI_REG16(0x6f12), 0x1d21 },
	{ CCI_REG16(0x6f12), 0xa060 },
	{ CCI_REG16(0x6f12), 0x1448 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x72f8 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0xaff2 },
	{ CCI_REG16(0x6f12), 0x9511 },
	{ CCI_REG16(0x6f12), 0x1248 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x6cf8 },
	{ CCI_REG16(0x6f12), 0x0022 },
	{ CCI_REG16(0x6f12), 0xaff2 },
	{ CCI_REG16(0x6f12), 0x7b01 },
	{ CCI_REG16(0x6f12), 0x1048 },
	{ CCI_REG16(0x6f12), 0x00f0 },
	{ CCI_REG16(0x6f12), 0x66f8 },
	{ CCI_REG16(0x6f12), 0xe060 },
	{ CCI_REG16(0x6f12), 0x10bd },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x4460 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x2c30 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x2e30 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x2580 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x6000 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x2ba0 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x3600 },
	{ CCI_REG16(0x6f12), 0x2000 },
	{ CCI_REG16(0x6f12), 0x0890 },
	{ CCI_REG16(0x6f12), 0x4000 },
	{ CCI_REG16(0x6f12), 0x7000 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x24a7 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x6f12), 0x1af3 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x6f12), 0x09bd },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x576b },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x57ed },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0xbf8d },
	{ CCI_REG16(0x6f12), 0x4af6 },
	{ CCI_REG16(0x6f12), 0x293c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x42f2 },
	{ CCI_REG16(0x6f12), 0xa74c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x41f6 },
	{ CCI_REG16(0x6f12), 0xf32c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x010c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x40f6 },
	{ CCI_REG16(0x6f12), 0xbd1c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x010c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x4af6 },
	{ CCI_REG16(0x6f12), 0x532c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x45f2 },
	{ CCI_REG16(0x6f12), 0x377c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x45f2 },
	{ CCI_REG16(0x6f12), 0xd56c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x45f2 },
	{ CCI_REG16(0x6f12), 0xc91c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x40f2 },
	{ CCI_REG16(0x6f12), 0xab2c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x44f6 },
	{ CCI_REG16(0x6f12), 0x897c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x45f2 },
	{ CCI_REG16(0x6f12), 0xa56c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x45f2 },
	{ CCI_REG16(0x6f12), 0xef6c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x40f2 },
	{ CCI_REG16(0x6f12), 0x6d7c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x4bf6 },
	{ CCI_REG16(0x6f12), 0x8d7c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x4bf2 },
	{ CCI_REG16(0x6f12), 0xab4c },
	{ CCI_REG16(0x6f12), 0xc0f2 },
	{ CCI_REG16(0x6f12), 0x000c },
	{ CCI_REG16(0x6f12), 0x6047 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x08d1 },
	{ CCI_REG16(0x6f12), 0x008b },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x6f12), 0x0067 },
};

/* 4000x3000 (2x2 binned), line 5024, frame 3194: 28.7 fps */
static const struct cci_reg_sequence s5kgm1_4000x3000_regs[] = {
	{ CCI_REG16(0x6028), 0x4000 },
	{ CCI_REG16(0x6214), 0x7971 },
	{ CCI_REG16(0x6218), 0x7150 },
	{ CCI_REG16(0x0344), 0x0008 },
	{ CCI_REG16(0x0346), 0x0008 },
	{ CCI_REG16(0x0348), 0x0fa7 },
	{ CCI_REG16(0x034a), 0x0bbf },
	{ CCI_REG16(0x034c), 0x0fa0 },
	{ CCI_REG16(0x034e), 0x0bb8 },
	{ CCI_REG16(0x0350), 0x0000 },
	{ CCI_REG16(0x0352), 0x0000 },
	{ CCI_REG16(0x0340), 0x0c7a },
	{ CCI_REG16(0x0342), 0x13a0 },
	{ CCI_REG16(0x0900), 0x0111 },
	{ CCI_REG16(0x0380), 0x0001 },
	{ CCI_REG16(0x0382), 0x0001 },
	{ CCI_REG16(0x0384), 0x0001 },
	{ CCI_REG16(0x0386), 0x0001 },
	{ CCI_REG16(0x0404), 0x1000 },
	{ CCI_REG16(0x0402), 0x1010 },
	{ CCI_REG16(0x0136), 0x1800 },
	{ CCI_REG16(0x0304), 0x0006 },
	{ CCI_REG16(0x030c), 0x0000 },
	{ CCI_REG16(0x0306), 0x00f1 },
	{ CCI_REG16(0x0302), 0x0001 },
	{ CCI_REG16(0x0300), 0x0008 },
	{ CCI_REG16(0x030e), 0x0003 },
	{ CCI_REG16(0x0312), 0x0001 },
	{ CCI_REG16(0x0310), 0x0090 },
	{ CCI_REG16(0x6028), 0x2000 },
	{ CCI_REG16(0x602a), 0x1492 },
	{ CCI_REG16(0x6f12), 0x0078 },
	{ CCI_REG16(0x602a), 0x0e4e },
	{ CCI_REG16(0x6f12), 0x007a },
	{ CCI_REG16(0x6028), 0x4000 },
	{ CCI_REG16(0x0118), 0x0004 },
	{ CCI_REG16(0x021e), 0x0000 },
	{ CCI_REG16(0x6028), 0x2000 },
	{ CCI_REG16(0x602a), 0x2126 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x602a), 0x1168 },
	{ CCI_REG16(0x6f12), 0x0020 },
	{ CCI_REG16(0x602a), 0x2db6 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x602a), 0x1668 },
	{ CCI_REG16(0x6f12), 0xf0f0 },
	{ CCI_REG16(0x602a), 0x166a },
	{ CCI_REG16(0x6f12), 0xf0f0 },
	{ CCI_REG16(0x602a), 0x118a },
	{ CCI_REG16(0x6f12), 0x0802 },
	{ CCI_REG16(0x602a), 0x151e },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x602a), 0x217e },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x602a), 0x1520 },
	{ CCI_REG16(0x6f12), 0x0008 },
	{ CCI_REG16(0x602a), 0x2522 },
	{ CCI_REG16(0x6f12), 0x0804 },
	{ CCI_REG16(0x602a), 0x2524 },
	{ CCI_REG16(0x6f12), 0x0400 },
	{ CCI_REG16(0x602a), 0x2568 },
	{ CCI_REG16(0x6f12), 0x5500 },
	{ CCI_REG16(0x602a), 0x2588 },
	{ CCI_REG16(0x6f12), 0x1111 },
	{ CCI_REG16(0x602a), 0x258c },
	{ CCI_REG16(0x6f12), 0x1111 },
	{ CCI_REG16(0x602a), 0x25a6 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x252c },
	{ CCI_REG16(0x6f12), 0x0601 },
	{ CCI_REG16(0x602a), 0x252e },
	{ CCI_REG16(0x6f12), 0x0605 },
	{ CCI_REG16(0x602a), 0x25a8 },
	{ CCI_REG16(0x6f12), 0x1100 },
	{ CCI_REG16(0x602a), 0x25ac },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x602a), 0x25b0 },
	{ CCI_REG16(0x6f12), 0x1100 },
	{ CCI_REG16(0x602a), 0x25b4 },
	{ CCI_REG16(0x6f12), 0x0011 },
	{ CCI_REG16(0x602a), 0x15a4 },
	{ CCI_REG16(0x6f12), 0x0141 },
	{ CCI_REG16(0x602a), 0x15a6 },
	{ CCI_REG16(0x6f12), 0x0545 },
	{ CCI_REG16(0x602a), 0x15a8 },
	{ CCI_REG16(0x6f12), 0x0649 },
	{ CCI_REG16(0x602a), 0x15aa },
	{ CCI_REG16(0x6f12), 0x024d },
	{ CCI_REG16(0x602a), 0x15ac },
	{ CCI_REG16(0x6f12), 0x0151 },
	{ CCI_REG16(0x602a), 0x15ae },
	{ CCI_REG16(0x6f12), 0x0555 },
	{ CCI_REG16(0x602a), 0x15b0 },
	{ CCI_REG16(0x6f12), 0x0659 },
	{ CCI_REG16(0x602a), 0x15b2 },
	{ CCI_REG16(0x6f12), 0x025d },
	{ CCI_REG16(0x602a), 0x15b4 },
	{ CCI_REG16(0x6f12), 0x0161 },
	{ CCI_REG16(0x602a), 0x15b6 },
	{ CCI_REG16(0x6f12), 0x0565 },
	{ CCI_REG16(0x602a), 0x15b8 },
	{ CCI_REG16(0x6f12), 0x0669 },
	{ CCI_REG16(0x602a), 0x15ba },
	{ CCI_REG16(0x6f12), 0x026d },
	{ CCI_REG16(0x602a), 0x15bc },
	{ CCI_REG16(0x6f12), 0x0171 },
	{ CCI_REG16(0x602a), 0x15be },
	{ CCI_REG16(0x6f12), 0x0575 },
	{ CCI_REG16(0x602a), 0x15c0 },
	{ CCI_REG16(0x6f12), 0x0679 },
	{ CCI_REG16(0x602a), 0x15c2 },
	{ CCI_REG16(0x6f12), 0x027d },
	{ CCI_REG16(0x602a), 0x15c4 },
	{ CCI_REG16(0x6f12), 0x0141 },
	{ CCI_REG16(0x602a), 0x15c6 },
	{ CCI_REG16(0x6f12), 0x0545 },
	{ CCI_REG16(0x602a), 0x15c8 },
	{ CCI_REG16(0x6f12), 0x0649 },
	{ CCI_REG16(0x602a), 0x15ca },
	{ CCI_REG16(0x6f12), 0x024d },
	{ CCI_REG16(0x602a), 0x15cc },
	{ CCI_REG16(0x6f12), 0x0151 },
	{ CCI_REG16(0x602a), 0x15ce },
	{ CCI_REG16(0x6f12), 0x0555 },
	{ CCI_REG16(0x602a), 0x15d0 },
	{ CCI_REG16(0x6f12), 0x0659 },
	{ CCI_REG16(0x602a), 0x15d2 },
	{ CCI_REG16(0x6f12), 0x025d },
	{ CCI_REG16(0x602a), 0x15d4 },
	{ CCI_REG16(0x6f12), 0x0161 },
	{ CCI_REG16(0x602a), 0x15d6 },
	{ CCI_REG16(0x6f12), 0x0565 },
	{ CCI_REG16(0x602a), 0x15d8 },
	{ CCI_REG16(0x6f12), 0x0669 },
	{ CCI_REG16(0x602a), 0x15da },
	{ CCI_REG16(0x6f12), 0x026d },
	{ CCI_REG16(0x602a), 0x15dc },
	{ CCI_REG16(0x6f12), 0x0171 },
	{ CCI_REG16(0x602a), 0x15de },
	{ CCI_REG16(0x6f12), 0x0575 },
	{ CCI_REG16(0x602a), 0x15e0 },
	{ CCI_REG16(0x6f12), 0x0679 },
	{ CCI_REG16(0x602a), 0x15e2 },
	{ CCI_REG16(0x6f12), 0x027d },
	{ CCI_REG16(0x602a), 0x1a50 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x602a), 0x1a54 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x6028), 0x4000 },
	{ CCI_REG16(0x0d00), 0x0101 },
	{ CCI_REG16(0x0d02), 0x0101 },
	{ CCI_REG16(0x0114), 0x0301 },
	{ CCI_REG16(0xf486), 0x0000 },
	{ CCI_REG16(0xf488), 0x0000 },
	{ CCI_REG16(0xf48a), 0x0000 },
	{ CCI_REG16(0xf48c), 0x0000 },
	{ CCI_REG16(0xf48e), 0x0000 },
	{ CCI_REG16(0xf490), 0x0000 },
	{ CCI_REG16(0xf492), 0x0000 },
	{ CCI_REG16(0xf494), 0x0000 },
	{ CCI_REG16(0xf496), 0x0000 },
	{ CCI_REG16(0xf498), 0x0000 },
	{ CCI_REG16(0xf49a), 0x0000 },
	{ CCI_REG16(0xf49c), 0x0000 },
	{ CCI_REG16(0xf49e), 0x0000 },
	{ CCI_REG16(0xf4a0), 0x0000 },
	{ CCI_REG16(0xf4a2), 0x0000 },
	{ CCI_REG16(0xf4a4), 0x0000 },
	{ CCI_REG16(0xf4a6), 0x0000 },
	{ CCI_REG16(0xf4a8), 0x0000 },
	{ CCI_REG16(0xf4aa), 0x0000 },
	{ CCI_REG16(0xf4ac), 0x0000 },
	{ CCI_REG16(0xf4ae), 0x0000 },
	{ CCI_REG16(0xf4b0), 0x0000 },
	{ CCI_REG16(0xf4b2), 0x0000 },
	{ CCI_REG16(0xf4b4), 0x0000 },
	{ CCI_REG16(0xf4b6), 0x0000 },
	{ CCI_REG16(0xf4b8), 0x0000 },
	{ CCI_REG16(0xf4ba), 0x0000 },
	{ CCI_REG16(0xf4bc), 0x0000 },
	{ CCI_REG16(0xf4be), 0x0000 },
	{ CCI_REG16(0xf4c0), 0x0000 },
	{ CCI_REG16(0xf4c2), 0x0000 },
	{ CCI_REG16(0xf4c4), 0x0000 },
	{ CCI_REG16(0x0202), 0x0010 },
	{ CCI_REG16(0x0226), 0x0010 },
	{ CCI_REG16(0x0204), 0x0020 },
	{ CCI_REG16(0x0b06), 0x0101 },
	{ CCI_REG16(0x6028), 0x2000 },
	{ CCI_REG16(0x602a), 0x107a },
	{ CCI_REG16(0x6f12), 0x1d00 },
	{ CCI_REG16(0x602a), 0x1074 },
	{ CCI_REG16(0x6f12), 0x1d00 },
	{ CCI_REG16(0x602a), 0x0e7c },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1120 },
	{ CCI_REG16(0x6f12), 0x0200 },
	{ CCI_REG16(0x602a), 0x1122 },
	{ CCI_REG16(0x6f12), 0x0028 },
	{ CCI_REG16(0x602a), 0x1128 },
	{ CCI_REG16(0x6f12), 0x0604 },
	{ CCI_REG16(0x602a), 0x1ac0 },
	{ CCI_REG16(0x6f12), 0x0200 },
	{ CCI_REG16(0x602a), 0x1ac2 },
	{ CCI_REG16(0x6f12), 0x0002 },
	{ CCI_REG16(0x602a), 0x1494 },
	{ CCI_REG16(0x6f12), 0x3d68 },
	{ CCI_REG16(0x602a), 0x1498 },
	{ CCI_REG16(0x6f12), 0xf10d },
	{ CCI_REG16(0x602a), 0x1488 },
	{ CCI_REG16(0x6f12), 0x0f04 },
	{ CCI_REG16(0x602a), 0x148a },
	{ CCI_REG16(0x6f12), 0x170b },
	{ CCI_REG16(0x602a), 0x150e },
	{ CCI_REG16(0x6f12), 0x00c2 },
	{ CCI_REG16(0x602a), 0x1510 },
	{ CCI_REG16(0x6f12), 0xc0af },
	{ CCI_REG16(0x602a), 0x1512 },
	{ CCI_REG16(0x6f12), 0x00a0 },
	{ CCI_REG16(0x602a), 0x1486 },
	{ CCI_REG16(0x6f12), 0x1430 },
	{ CCI_REG16(0x602a), 0x1490 },
	{ CCI_REG16(0x6f12), 0x4d09 },
	{ CCI_REG16(0x602a), 0x149e },
	{ CCI_REG16(0x6f12), 0x01c4 },
	{ CCI_REG16(0x602a), 0x11cc },
	{ CCI_REG16(0x6f12), 0x0008 },
	{ CCI_REG16(0x602a), 0x11ce },
	{ CCI_REG16(0x6f12), 0x000b },
	{ CCI_REG16(0x602a), 0x11d0 },
	{ CCI_REG16(0x6f12), 0x0003 },
	{ CCI_REG16(0x602a), 0x11da },
	{ CCI_REG16(0x6f12), 0x0012 },
	{ CCI_REG16(0x602a), 0x11e6 },
	{ CCI_REG16(0x6f12), 0x002a },
	{ CCI_REG16(0x602a), 0x125e },
	{ CCI_REG16(0x6f12), 0x0048 },
	{ CCI_REG16(0x602a), 0x11f4 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x11f8 },
	{ CCI_REG16(0x6f12), 0x0016 },
	{ CCI_REG16(0x6028), 0x4000 },
	{ CCI_REG16(0xf444), 0x05bf },
	{ CCI_REG16(0xf44a), 0x0008 },
	{ CCI_REG16(0xf44e), 0x0012 },
	{ CCI_REG16(0xf46e), 0x40c0 },
	{ CCI_REG16(0xf470), 0x7809 },
	{ CCI_REG16(0x6028), 0x2000 },
	{ CCI_REG16(0x602a), 0x1caa },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cac },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cae },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cb0 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cb2 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cb4 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cb6 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cb8 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cba },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cbc },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cbe },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cc0 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cc2 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cc4 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cc6 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cc8 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x6000 },
	{ CCI_REG16(0x6f12), 0x000f },
	{ CCI_REG16(0x602a), 0x6002 },
	{ CCI_REG16(0x6f12), 0xffff },
	{ CCI_REG16(0x602a), 0x6004 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x6006 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6008 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x600a },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x600c },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x600e },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6010 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6012 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6014 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6016 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6018 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x601a },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x601c },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x601e },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6020 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6022 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6024 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6026 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6028 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x602a },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x602c },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x1144 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x602a), 0x1146 },
	{ CCI_REG16(0x6f12), 0x1b00 },
	{ CCI_REG16(0x602a), 0x1080 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x602a), 0x1084 },
	{ CCI_REG16(0x6f12), 0x00c0 },
	{ CCI_REG16(0x602a), 0x108a },
	{ CCI_REG16(0x6f12), 0x00c0 },
	{ CCI_REG16(0x602a), 0x1090 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x602a), 0x1092 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1094 },
	{ CCI_REG16(0x6f12), 0xa32e },
};

/* 2000x1500 (4x4 binned), line 5024, frame 1573: 58 fps */
static const struct cci_reg_sequence s5kgm1_2000x1500_regs[] = {
	{ CCI_REG16(0x6028), 0x4000 },
	{ CCI_REG16(0x6214), 0x7971 },
	{ CCI_REG16(0x6218), 0x7150 },
	{ CCI_REG16(0x0344), 0x0008 },
	{ CCI_REG16(0x0346), 0x0008 },
	{ CCI_REG16(0x0348), 0x0fa7 },
	{ CCI_REG16(0x034a), 0x0bbf },
	{ CCI_REG16(0x034c), 0x07d0 },
	{ CCI_REG16(0x034e), 0x05dc },
	{ CCI_REG16(0x0350), 0x0000 },
	{ CCI_REG16(0x0352), 0x0000 },
	{ CCI_REG16(0x0340), 0x0625 },
	{ CCI_REG16(0x0342), 0x13a0 },
	{ CCI_REG16(0x0900), 0x0112 },
	{ CCI_REG16(0x0380), 0x0001 },
	{ CCI_REG16(0x0382), 0x0001 },
	{ CCI_REG16(0x0384), 0x0001 },
	{ CCI_REG16(0x0386), 0x0003 },
	{ CCI_REG16(0x0404), 0x2000 },
	{ CCI_REG16(0x0402), 0x1010 },
	{ CCI_REG16(0x0136), 0x1800 },
	{ CCI_REG16(0x0304), 0x0006 },
	{ CCI_REG16(0x030c), 0x0000 },
	{ CCI_REG16(0x0306), 0x00f1 },
	{ CCI_REG16(0x0302), 0x0001 },
	{ CCI_REG16(0x0300), 0x0008 },
	{ CCI_REG16(0x030e), 0x0003 },
	{ CCI_REG16(0x0312), 0x0001 },
	{ CCI_REG16(0x0310), 0x0090 },
	{ CCI_REG16(0x6028), 0x2000 },
	{ CCI_REG16(0x602a), 0x1492 },
	{ CCI_REG16(0x6f12), 0x0078 },
	{ CCI_REG16(0x602a), 0x0e4e },
	{ CCI_REG16(0x6f12), 0x0066 },
	{ CCI_REG16(0x6028), 0x4000 },
	{ CCI_REG16(0x0118), 0x0004 },
	{ CCI_REG16(0x021e), 0x0000 },
	{ CCI_REG16(0x6028), 0x2000 },
	{ CCI_REG16(0x602a), 0x2126 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x602a), 0x1168 },
	{ CCI_REG16(0x6f12), 0x0020 },
	{ CCI_REG16(0x602a), 0x2db6 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x602a), 0x1668 },
	{ CCI_REG16(0x6f12), 0xff00 },
	{ CCI_REG16(0x602a), 0x166a },
	{ CCI_REG16(0x6f12), 0xff00 },
	{ CCI_REG16(0x602a), 0x118a },
	{ CCI_REG16(0x6f12), 0x0802 },
	{ CCI_REG16(0x602a), 0x151e },
	{ CCI_REG16(0x6f12), 0x0002 },
	{ CCI_REG16(0x602a), 0x217e },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x602a), 0x1520 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x2522 },
	{ CCI_REG16(0x6f12), 0x1004 },
	{ CCI_REG16(0x602a), 0x2524 },
	{ CCI_REG16(0x6f12), 0x0200 },
	{ CCI_REG16(0x602a), 0x2568 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x2588 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x258c },
	{ CCI_REG16(0x6f12), 0x1111 },
	{ CCI_REG16(0x602a), 0x25a6 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x602a), 0x252c },
	{ CCI_REG16(0x6f12), 0x7801 },
	{ CCI_REG16(0x602a), 0x252e },
	{ CCI_REG16(0x6f12), 0x7805 },
	{ CCI_REG16(0x602a), 0x25a8 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x25ac },
	{ CCI_REG16(0x6f12), 0x1111 },
	{ CCI_REG16(0x602a), 0x25b0 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x25b4 },
	{ CCI_REG16(0x6f12), 0x1111 },
	{ CCI_REG16(0x602a), 0x15a4 },
	{ CCI_REG16(0x6f12), 0x0641 },
	{ CCI_REG16(0x602a), 0x15a6 },
	{ CCI_REG16(0x6f12), 0x0145 },
	{ CCI_REG16(0x602a), 0x15a8 },
	{ CCI_REG16(0x6f12), 0x0149 },
	{ CCI_REG16(0x602a), 0x15aa },
	{ CCI_REG16(0x6f12), 0x064d },
	{ CCI_REG16(0x602a), 0x15ac },
	{ CCI_REG16(0x6f12), 0x0651 },
	{ CCI_REG16(0x602a), 0x15ae },
	{ CCI_REG16(0x6f12), 0x0155 },
	{ CCI_REG16(0x602a), 0x15b0 },
	{ CCI_REG16(0x6f12), 0x0159 },
	{ CCI_REG16(0x602a), 0x15b2 },
	{ CCI_REG16(0x6f12), 0x065d },
	{ CCI_REG16(0x602a), 0x15b4 },
	{ CCI_REG16(0x6f12), 0x0661 },
	{ CCI_REG16(0x602a), 0x15b6 },
	{ CCI_REG16(0x6f12), 0x0165 },
	{ CCI_REG16(0x602a), 0x15b8 },
	{ CCI_REG16(0x6f12), 0x0169 },
	{ CCI_REG16(0x602a), 0x15ba },
	{ CCI_REG16(0x6f12), 0x066d },
	{ CCI_REG16(0x602a), 0x15bc },
	{ CCI_REG16(0x6f12), 0x0671 },
	{ CCI_REG16(0x602a), 0x15be },
	{ CCI_REG16(0x6f12), 0x0175 },
	{ CCI_REG16(0x602a), 0x15c0 },
	{ CCI_REG16(0x6f12), 0x0179 },
	{ CCI_REG16(0x602a), 0x15c2 },
	{ CCI_REG16(0x6f12), 0x067d },
	{ CCI_REG16(0x602a), 0x15c4 },
	{ CCI_REG16(0x6f12), 0x0641 },
	{ CCI_REG16(0x602a), 0x15c6 },
	{ CCI_REG16(0x6f12), 0x0145 },
	{ CCI_REG16(0x602a), 0x15c8 },
	{ CCI_REG16(0x6f12), 0x0149 },
	{ CCI_REG16(0x602a), 0x15ca },
	{ CCI_REG16(0x6f12), 0x064d },
	{ CCI_REG16(0x602a), 0x15cc },
	{ CCI_REG16(0x6f12), 0x0651 },
	{ CCI_REG16(0x602a), 0x15ce },
	{ CCI_REG16(0x6f12), 0x0155 },
	{ CCI_REG16(0x602a), 0x15d0 },
	{ CCI_REG16(0x6f12), 0x0159 },
	{ CCI_REG16(0x602a), 0x15d2 },
	{ CCI_REG16(0x6f12), 0x065d },
	{ CCI_REG16(0x602a), 0x15d4 },
	{ CCI_REG16(0x6f12), 0x0661 },
	{ CCI_REG16(0x602a), 0x15d6 },
	{ CCI_REG16(0x6f12), 0x0165 },
	{ CCI_REG16(0x602a), 0x15d8 },
	{ CCI_REG16(0x6f12), 0x0169 },
	{ CCI_REG16(0x602a), 0x15da },
	{ CCI_REG16(0x6f12), 0x066d },
	{ CCI_REG16(0x602a), 0x15dc },
	{ CCI_REG16(0x6f12), 0x0671 },
	{ CCI_REG16(0x602a), 0x15de },
	{ CCI_REG16(0x6f12), 0x0175 },
	{ CCI_REG16(0x602a), 0x15e0 },
	{ CCI_REG16(0x6f12), 0x0179 },
	{ CCI_REG16(0x602a), 0x15e2 },
	{ CCI_REG16(0x6f12), 0x067d },
	{ CCI_REG16(0x602a), 0x1a50 },
	{ CCI_REG16(0x6f12), 0x0004 },
	{ CCI_REG16(0x602a), 0x1a54 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x6028), 0x4000 },
	{ CCI_REG16(0x0d00), 0x0101 },
	{ CCI_REG16(0x0d02), 0x0101 },
	{ CCI_REG16(0x0114), 0x0301 },
	{ CCI_REG16(0xf486), 0x0000 },
	{ CCI_REG16(0xf488), 0x0000 },
	{ CCI_REG16(0xf48a), 0x0000 },
	{ CCI_REG16(0xf48c), 0x0000 },
	{ CCI_REG16(0xf48e), 0x0000 },
	{ CCI_REG16(0xf490), 0x0000 },
	{ CCI_REG16(0xf492), 0x0000 },
	{ CCI_REG16(0xf494), 0x0000 },
	{ CCI_REG16(0xf496), 0x0000 },
	{ CCI_REG16(0xf498), 0x0000 },
	{ CCI_REG16(0xf49a), 0x0000 },
	{ CCI_REG16(0xf49c), 0x0000 },
	{ CCI_REG16(0xf49e), 0x0000 },
	{ CCI_REG16(0xf4a0), 0x0000 },
	{ CCI_REG16(0xf4a2), 0x0000 },
	{ CCI_REG16(0xf4a4), 0x0000 },
	{ CCI_REG16(0xf4a6), 0x0000 },
	{ CCI_REG16(0xf4a8), 0x0000 },
	{ CCI_REG16(0xf4aa), 0x0000 },
	{ CCI_REG16(0xf4ac), 0x0000 },
	{ CCI_REG16(0xf4ae), 0x0000 },
	{ CCI_REG16(0xf4b0), 0x0000 },
	{ CCI_REG16(0xf4b2), 0x0000 },
	{ CCI_REG16(0xf4b4), 0x0000 },
	{ CCI_REG16(0xf4b6), 0x0000 },
	{ CCI_REG16(0xf4b8), 0x0000 },
	{ CCI_REG16(0xf4ba), 0x0000 },
	{ CCI_REG16(0xf4bc), 0x0000 },
	{ CCI_REG16(0xf4be), 0x0000 },
	{ CCI_REG16(0xf4c0), 0x0000 },
	{ CCI_REG16(0xf4c2), 0x0000 },
	{ CCI_REG16(0xf4c4), 0x0000 },
	{ CCI_REG16(0x0202), 0x0010 },
	{ CCI_REG16(0x0226), 0x0010 },
	{ CCI_REG16(0x0204), 0x0020 },
	{ CCI_REG16(0x0b06), 0x0101 },
	{ CCI_REG16(0x6028), 0x2000 },
	{ CCI_REG16(0x602a), 0x107a },
	{ CCI_REG16(0x6f12), 0x1d00 },
	{ CCI_REG16(0x602a), 0x1074 },
	{ CCI_REG16(0x6f12), 0x1d00 },
	{ CCI_REG16(0x602a), 0x0e7c },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1120 },
	{ CCI_REG16(0x6f12), 0x0200 },
	{ CCI_REG16(0x602a), 0x1122 },
	{ CCI_REG16(0x6f12), 0x0028 },
	{ CCI_REG16(0x602a), 0x1128 },
	{ CCI_REG16(0x6f12), 0x0604 },
	{ CCI_REG16(0x602a), 0x1ac0 },
	{ CCI_REG16(0x6f12), 0x0200 },
	{ CCI_REG16(0x602a), 0x1ac2 },
	{ CCI_REG16(0x6f12), 0x0002 },
	{ CCI_REG16(0x602a), 0x1494 },
	{ CCI_REG16(0x6f12), 0x3d68 },
	{ CCI_REG16(0x602a), 0x1498 },
	{ CCI_REG16(0x6f12), 0xf10d },
	{ CCI_REG16(0x602a), 0x1488 },
	{ CCI_REG16(0x6f12), 0x0f04 },
	{ CCI_REG16(0x602a), 0x148a },
	{ CCI_REG16(0x6f12), 0x0f0b },
	{ CCI_REG16(0x602a), 0x150e },
	{ CCI_REG16(0x6f12), 0x00c2 },
	{ CCI_REG16(0x602a), 0x1510 },
	{ CCI_REG16(0x6f12), 0xc0af },
	{ CCI_REG16(0x602a), 0x1512 },
	{ CCI_REG16(0x6f12), 0x0080 },
	{ CCI_REG16(0x602a), 0x1486 },
	{ CCI_REG16(0x6f12), 0x1430 },
	{ CCI_REG16(0x602a), 0x1490 },
	{ CCI_REG16(0x6f12), 0x4d09 },
	{ CCI_REG16(0x602a), 0x149e },
	{ CCI_REG16(0x6f12), 0x01c4 },
	{ CCI_REG16(0x602a), 0x11cc },
	{ CCI_REG16(0x6f12), 0x0008 },
	{ CCI_REG16(0x602a), 0x11ce },
	{ CCI_REG16(0x6f12), 0x000b },
	{ CCI_REG16(0x602a), 0x11d0 },
	{ CCI_REG16(0x6f12), 0x0003 },
	{ CCI_REG16(0x602a), 0x11da },
	{ CCI_REG16(0x6f12), 0x0012 },
	{ CCI_REG16(0x602a), 0x11e6 },
	{ CCI_REG16(0x6f12), 0x002a },
	{ CCI_REG16(0x602a), 0x125e },
	{ CCI_REG16(0x6f12), 0x0048 },
	{ CCI_REG16(0x602a), 0x11f4 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x11f8 },
	{ CCI_REG16(0x6f12), 0x0016 },
	{ CCI_REG16(0x6028), 0x4000 },
	{ CCI_REG16(0xf444), 0x05bf },
	{ CCI_REG16(0xf44a), 0x0008 },
	{ CCI_REG16(0xf44e), 0x0012 },
	{ CCI_REG16(0xf46e), 0x74c0 },
	{ CCI_REG16(0xf470), 0x2809 },
	{ CCI_REG16(0x6028), 0x2000 },
	{ CCI_REG16(0x602a), 0x1caa },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cac },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cae },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cb0 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cb2 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cb4 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cb6 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cb8 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cba },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cbc },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cbe },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cc0 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cc2 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cc4 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cc6 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1cc8 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x6000 },
	{ CCI_REG16(0x6f12), 0x000f },
	{ CCI_REG16(0x602a), 0x6002 },
	{ CCI_REG16(0x6f12), 0xffff },
	{ CCI_REG16(0x602a), 0x6004 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x6006 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6008 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x600a },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x600c },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x600e },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6010 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6012 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6014 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6016 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6018 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x601a },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x601c },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x601e },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6020 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6022 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6024 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6026 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x6028 },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x602a },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x602c },
	{ CCI_REG16(0x6f12), 0x1000 },
	{ CCI_REG16(0x602a), 0x1144 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x602a), 0x1146 },
	{ CCI_REG16(0x6f12), 0x1b00 },
	{ CCI_REG16(0x602a), 0x1080 },
	{ CCI_REG16(0x6f12), 0x0100 },
	{ CCI_REG16(0x602a), 0x1084 },
	{ CCI_REG16(0x6f12), 0x00c0 },
	{ CCI_REG16(0x602a), 0x108a },
	{ CCI_REG16(0x6f12), 0x00c0 },
	{ CCI_REG16(0x602a), 0x1090 },
	{ CCI_REG16(0x6f12), 0x0001 },
	{ CCI_REG16(0x602a), 0x1092 },
	{ CCI_REG16(0x6f12), 0x0000 },
	{ CCI_REG16(0x602a), 0x1094 },
	{ CCI_REG16(0x6f12), 0xa32e },
};

static const struct s5kgm1_mode s5kgm1_supported_modes[] = {
	{
		.width = 4000,
		.height = 3000,
		.hts = 5024,
		.vts = 3194,
		.exposure = 0x600,
		.regs = s5kgm1_4000x3000_regs,
		.num_regs = ARRAY_SIZE(s5kgm1_4000x3000_regs),
	},
	{
		.width = 2000,
		.height = 1500,
		.hts = 5024,
		.vts = 1573,
		.exposure = 0x400,
		.regs = s5kgm1_2000x1500_regs,
		.num_regs = ARRAY_SIZE(s5kgm1_2000x1500_regs),
	},
};

static int s5kgm1_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct s5kgm1 *s5kgm1 = container_of(ctrl->handler, struct s5kgm1,
					       ctrl_handler);
	const struct s5kgm1_mode *mode = s5kgm1->mode;
	s64 exposure_max;
	int ret;

	if (ctrl->id == V4L2_CID_VBLANK) {
		/* Update max exposure while meeting expected vblanking */
		exposure_max = mode->height + ctrl->val - S5KGM1_EXPOSURE_MARGIN;
		__v4l2_ctrl_modify_range(s5kgm1->exposure,
					 s5kgm1->exposure->minimum,
					 exposure_max,
					 s5kgm1->exposure->step,
					 s5kgm1->exposure->default_value);
	}

	/* V4L2 controls are applied, when sensor is powered up for streaming */
	if (!pm_runtime_get_if_active(s5kgm1->dev))
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_ANALOGUE_GAIN:
		ret = cci_write(s5kgm1->regmap, S5KGM1_REG_AGAIN,
				ctrl->val, NULL);
		break;
	case V4L2_CID_EXPOSURE:
		ret = cci_write(s5kgm1->regmap, S5KGM1_REG_EXPOSURE,
				ctrl->val, NULL);
		break;
	case V4L2_CID_VBLANK:
		ret = cci_write(s5kgm1->regmap, S5KGM1_REG_VTS,
				ctrl->val + mode->height, NULL);
		break;
	case V4L2_CID_TEST_PATTERN:
		ret = cci_write(s5kgm1->regmap, S5KGM1_REG_TEST_PATTERN,
				ctrl->val, NULL);
		break;
	default:
		ret = -EINVAL;
		break;
	}

	pm_runtime_put(s5kgm1->dev);

	return ret;
}

static const struct v4l2_ctrl_ops s5kgm1_ctrl_ops = {
	.s_ctrl = s5kgm1_set_ctrl,
};

static int s5kgm1_init_controls(struct s5kgm1 *s5kgm1)
{
	struct v4l2_ctrl_handler *ctrl_hdlr = &s5kgm1->ctrl_handler;
	const struct s5kgm1_mode *mode = s5kgm1->mode;
	s64 pixel_rate, hblank, vblank, exposure_max;
	struct v4l2_fwnode_device_properties props;
	int ret;

	v4l2_ctrl_handler_init(ctrl_hdlr, 9);

	s5kgm1->link_freq = v4l2_ctrl_new_int_menu(ctrl_hdlr, &s5kgm1_ctrl_ops,
					V4L2_CID_LINK_FREQ,
					ARRAY_SIZE(s5kgm1_link_freq_menu) - 1,
					0, s5kgm1_link_freq_menu);
	if (s5kgm1->link_freq)
		s5kgm1->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	pixel_rate = S5KGM1_PIXEL_RATE;
	s5kgm1->pixel_rate = v4l2_ctrl_new_std(ctrl_hdlr, &s5kgm1_ctrl_ops,
						V4L2_CID_PIXEL_RATE,
						pixel_rate, pixel_rate, 1,
						pixel_rate);
	if (s5kgm1->pixel_rate)
		s5kgm1->pixel_rate->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	hblank = mode->hts - mode->width;
	s5kgm1->hblank = v4l2_ctrl_new_std(ctrl_hdlr, &s5kgm1_ctrl_ops,
					    V4L2_CID_HBLANK, hblank,
					    hblank, 1, hblank);
	if (s5kgm1->hblank)
		s5kgm1->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	vblank = mode->vts - mode->height;
	s5kgm1->vblank = v4l2_ctrl_new_std(ctrl_hdlr, &s5kgm1_ctrl_ops,
					    V4L2_CID_VBLANK, vblank,
					    S5KGM1_VTS_MAX - mode->height, 1,
					    vblank);

	v4l2_ctrl_new_std(ctrl_hdlr, &s5kgm1_ctrl_ops, V4L2_CID_ANALOGUE_GAIN,
			  S5KGM1_AGAIN_MIN, S5KGM1_AGAIN_MAX,
			  S5KGM1_AGAIN_STEP, S5KGM1_AGAIN_DEFAULT);

	exposure_max = mode->vts - S5KGM1_EXPOSURE_MARGIN;
	s5kgm1->exposure = v4l2_ctrl_new_std(ctrl_hdlr, &s5kgm1_ctrl_ops,
					      V4L2_CID_EXPOSURE,
					      S5KGM1_EXPOSURE_MIN,
					      exposure_max,
					      S5KGM1_EXPOSURE_STEP,
					      mode->exposure);

	v4l2_ctrl_new_std_menu_items(ctrl_hdlr, &s5kgm1_ctrl_ops,
				     V4L2_CID_TEST_PATTERN,
				     ARRAY_SIZE(s5kgm1_test_pattern_menu) - 1,
				     0, 0, s5kgm1_test_pattern_menu);

	ret = v4l2_fwnode_device_parse(s5kgm1->dev, &props);
	if (ret)
		goto error_free_hdlr;

	ret = v4l2_ctrl_new_fwnode_properties(ctrl_hdlr, &s5kgm1_ctrl_ops,
					      &props);
	if (ret)
		goto error_free_hdlr;

	if (ctrl_hdlr->error) {
		ret = ctrl_hdlr->error;
		goto error_free_hdlr;
	}

	s5kgm1->sd.ctrl_handler = ctrl_hdlr;

	return 0;

error_free_hdlr:
	v4l2_ctrl_handler_free(ctrl_hdlr);

	return ret;
}

static int s5kgm1_enable_streams(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state, u32 pad,
				  u64 streams_mask)
{
	struct s5kgm1 *s5kgm1 = to_s5kgm1(sd);
	const struct s5kgm1_mode *mode = s5kgm1->mode;
	int ret;

	ret = pm_runtime_resume_and_get(s5kgm1->dev);
	if (ret)
		return ret;

	/* Page 0x4000, set version, soft reset */
	cci_write(s5kgm1->regmap, S5KGM1_REG_PAGE, 0x4000, &ret);
	cci_write(s5kgm1->regmap, CCI_REG16(0x0000), 0x0009, &ret);
	cci_write(s5kgm1->regmap, CCI_REG16(0x0000), S5KGM1_CHIP_ID, &ret);
	cci_write(s5kgm1->regmap, S5KGM1_REG_SOFT_RESET, 0x0001, &ret);
	if (ret)
		goto error;
	usleep_range(5 * USEC_PER_MSEC, 6 * USEC_PER_MSEC);

	cci_multi_reg_write(s5kgm1->regmap, s5kgm1_init_regs,
			    ARRAY_SIZE(s5kgm1_init_regs), &ret);
	cci_multi_reg_write(s5kgm1->regmap, mode->regs, mode->num_regs, &ret);
	if (ret)
		goto error;

	ret = __v4l2_ctrl_handler_setup(s5kgm1->sd.ctrl_handler);
	if (ret)
		goto error;

	ret = cci_write(s5kgm1->regmap, S5KGM1_REG_CTRL_MODE,
			S5KGM1_MODE_STREAMING, NULL);
	if (ret)
		goto error;

	return 0;

error:
	dev_err(s5kgm1->dev, "failed to start streaming: %d\n", ret);
	pm_runtime_put_autosuspend(s5kgm1->dev);

	return ret;
}

static int s5kgm1_disable_streams(struct v4l2_subdev *sd,
				   struct v4l2_subdev_state *state, u32 pad,
				   u64 streams_mask)
{
	struct s5kgm1 *s5kgm1 = to_s5kgm1(sd);
	int ret;

	ret = cci_write(s5kgm1->regmap, S5KGM1_REG_CTRL_MODE, 0, NULL);
	if (ret)
		dev_err(s5kgm1->dev, "failed to stop streaming: %d\n", ret);

	pm_runtime_put_autosuspend(s5kgm1->dev);

	return ret;
}

static void s5kgm1_update_pad_format(const struct s5kgm1_mode *mode,
				      struct v4l2_mbus_framefmt *fmt)
{
	fmt->code = MEDIA_BUS_FMT_SGRBG10_1X10;
	fmt->width = mode->width;
	fmt->height = mode->height;
	fmt->field = V4L2_FIELD_NONE;
	fmt->colorspace = V4L2_COLORSPACE_RAW;
	fmt->ycbcr_enc = V4L2_YCBCR_ENC_DEFAULT;
	fmt->quantization = V4L2_QUANTIZATION_FULL_RANGE;
	fmt->xfer_func = V4L2_XFER_FUNC_NONE;
}

static int s5kgm1_set_pad_format(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state,
				  struct v4l2_subdev_format *fmt)
{
	struct s5kgm1 *s5kgm1 = to_s5kgm1(sd);
	s64 hblank, vblank, exposure_max;
	const struct s5kgm1_mode *mode;

	mode = v4l2_find_nearest_size(s5kgm1_supported_modes,
				      ARRAY_SIZE(s5kgm1_supported_modes),
				      width, height,
				      fmt->format.width, fmt->format.height);

	s5kgm1_update_pad_format(mode, &fmt->format);

	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY || s5kgm1->mode == mode)
		goto set_format;

	/* Update limits and set FPS and exposure to default values */
	hblank = mode->hts - mode->width;
	__v4l2_ctrl_modify_range(s5kgm1->hblank, hblank, hblank, 1, hblank);

	vblank = mode->vts - mode->height;
	__v4l2_ctrl_modify_range(s5kgm1->vblank, vblank,
				 S5KGM1_VTS_MAX - mode->height, 1, vblank);
	__v4l2_ctrl_s_ctrl(s5kgm1->vblank, vblank);

	exposure_max = mode->vts - S5KGM1_EXPOSURE_MARGIN;
	__v4l2_ctrl_modify_range(s5kgm1->exposure, S5KGM1_EXPOSURE_MIN,
				 exposure_max, S5KGM1_EXPOSURE_STEP,
				 mode->exposure);
	__v4l2_ctrl_s_ctrl(s5kgm1->exposure, mode->exposure);

	if (s5kgm1->sd.ctrl_handler->error)
		return s5kgm1->sd.ctrl_handler->error;

	s5kgm1->mode = mode;

set_format:
	*v4l2_subdev_state_get_format(state, 0) = fmt->format;

	return 0;
}

static int s5kgm1_enum_mbus_code(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *sd_state,
				  struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index > 0)
		return -EINVAL;

	code->code = MEDIA_BUS_FMT_SGRBG10_1X10;

	return 0;
}

static int s5kgm1_enum_frame_size(struct v4l2_subdev *sd,
				   struct v4l2_subdev_state *sd_state,
				   struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index >= ARRAY_SIZE(s5kgm1_supported_modes))
		return -EINVAL;

	if (fse->code != MEDIA_BUS_FMT_SGRBG10_1X10)
		return -EINVAL;

	fse->min_width = s5kgm1_supported_modes[fse->index].width;
	fse->max_width = fse->min_width;
	fse->min_height = s5kgm1_supported_modes[fse->index].height;
	fse->max_height = fse->min_height;

	return 0;
}

static int s5kgm1_get_selection(struct v4l2_subdev *sd,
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
		sel->r.width = 4000;
		sel->r.height = 3000;
		return 0;
	default:
		return -EINVAL;
	}
}

static int s5kgm1_init_state(struct v4l2_subdev *sd,
			      struct v4l2_subdev_state *state)
{
	struct s5kgm1 *s5kgm1 = to_s5kgm1(sd);
	struct v4l2_subdev_format fmt = {
		.which = V4L2_SUBDEV_FORMAT_TRY,
		.pad = 0,
		.format = {
			.width = s5kgm1->mode->width,
			.height = s5kgm1->mode->height,
		},
	};

	s5kgm1_set_pad_format(sd, state, &fmt);

	return 0;
}

static const struct v4l2_subdev_video_ops s5kgm1_video_ops = {
	.s_stream = v4l2_subdev_s_stream_helper,
};

static const struct v4l2_subdev_pad_ops s5kgm1_pad_ops = {
	.set_fmt = s5kgm1_set_pad_format,
	.get_fmt = v4l2_subdev_get_fmt,
	.get_selection = s5kgm1_get_selection,
	.enum_mbus_code = s5kgm1_enum_mbus_code,
	.enum_frame_size = s5kgm1_enum_frame_size,
	.enable_streams = s5kgm1_enable_streams,
	.disable_streams = s5kgm1_disable_streams,
};

static const struct v4l2_subdev_ops s5kgm1_subdev_ops = {
	.video = &s5kgm1_video_ops,
	.pad = &s5kgm1_pad_ops,
};

static const struct v4l2_subdev_internal_ops s5kgm1_internal_ops = {
	.init_state = s5kgm1_init_state,
};

static const struct media_entity_operations s5kgm1_subdev_entity_ops = {
	.link_validate = v4l2_subdev_link_validate,
};

static int s5kgm1_identify_sensor(struct s5kgm1 *s5kgm1)
{
	u64 val;
	int ret;

	ret = cci_read(s5kgm1->regmap, S5KGM1_REG_CHIP_ID, &val, NULL);
	if (ret) {
		dev_err(s5kgm1->dev, "failed to read chip id: %d\n", ret);
		return ret;
	}

	if (val != S5KGM1_CHIP_ID) {
		dev_err(s5kgm1->dev, "chip id mismatch: %x!=%llx\n",
			S5KGM1_CHIP_ID, val);
		return -ENODEV;
	}

	return 0;
}

static int s5kgm1_check_hwcfg(struct s5kgm1 *s5kgm1)
{
	struct fwnode_handle *fwnode = dev_fwnode(s5kgm1->dev), *ep;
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

	if (bus_cfg.bus.mipi_csi2.num_data_lanes != S5KGM1_DATA_LANES) {
		dev_err(s5kgm1->dev, "Invalid number of data lanes: %u\n",
			bus_cfg.bus.mipi_csi2.num_data_lanes);
		ret = -EINVAL;
		goto endpoint_free;
	}

	ret = v4l2_link_freq_to_bitmap(s5kgm1->dev, bus_cfg.link_frequencies,
				       bus_cfg.nr_of_link_frequencies,
				       s5kgm1_link_freq_menu,
				       ARRAY_SIZE(s5kgm1_link_freq_menu),
				       &freq_bitmap);

endpoint_free:
	v4l2_fwnode_endpoint_free(&bus_cfg);

	return ret;
}

static int s5kgm1_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct s5kgm1 *s5kgm1 = to_s5kgm1(sd);
	int ret;

	ret = regulator_bulk_enable(S5KGM1_NUM_SUPPLIES, s5kgm1->supplies);
	if (ret)
		return ret;

	ret = clk_prepare_enable(s5kgm1->mclk);
	if (ret)
		goto disable_regulators;

	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(s5kgm1->reset_gpio, 0);
	usleep_range(10 * USEC_PER_MSEC, 11 * USEC_PER_MSEC);

	return 0;

disable_regulators:
	regulator_bulk_disable(S5KGM1_NUM_SUPPLIES, s5kgm1->supplies);

	return ret;
}

static int s5kgm1_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct s5kgm1 *s5kgm1 = to_s5kgm1(sd);

	gpiod_set_value_cansleep(s5kgm1->reset_gpio, 1);

	clk_disable_unprepare(s5kgm1->mclk);

	regulator_bulk_disable(S5KGM1_NUM_SUPPLIES, s5kgm1->supplies);

	return 0;
}

static int s5kgm1_probe(struct i2c_client *client)
{
	struct s5kgm1 *s5kgm1;
	unsigned long freq;
	unsigned int i;
	int ret;

	s5kgm1 = devm_kzalloc(&client->dev, sizeof(*s5kgm1), GFP_KERNEL);
	if (!s5kgm1)
		return -ENOMEM;

	s5kgm1->dev = &client->dev;
	v4l2_i2c_subdev_init(&s5kgm1->sd, client, &s5kgm1_subdev_ops);

	s5kgm1->regmap = devm_cci_regmap_init_i2c(client, 16);
	if (IS_ERR(s5kgm1->regmap))
		return dev_err_probe(s5kgm1->dev, PTR_ERR(s5kgm1->regmap),
				     "failed to init CCI\n");

	s5kgm1->mclk = devm_v4l2_sensor_clk_get(s5kgm1->dev, NULL);
	if (IS_ERR(s5kgm1->mclk))
		return dev_err_probe(s5kgm1->dev, PTR_ERR(s5kgm1->mclk),
				     "failed to get MCLK clock\n");

	freq = clk_get_rate(s5kgm1->mclk);
	if (freq != S5KGM1_MCLK_FREQ_24MHZ)
		return dev_err_probe(s5kgm1->dev, -EINVAL,
				     "MCLK clock frequency %lu is not supported\n",
				     freq);

	ret = s5kgm1_check_hwcfg(s5kgm1);
	if (ret)
		return dev_err_probe(s5kgm1->dev, ret,
				     "failed to check HW configuration\n");

	s5kgm1->reset_gpio = devm_gpiod_get_optional(s5kgm1->dev, "reset",
						      GPIOD_OUT_HIGH);
	if (IS_ERR(s5kgm1->reset_gpio))
		return dev_err_probe(s5kgm1->dev, PTR_ERR(s5kgm1->reset_gpio),
				     "cannot get reset GPIO\n");

	for (i = 0; i < S5KGM1_NUM_SUPPLIES; i++)
		s5kgm1->supplies[i].supply = s5kgm1_supply_names[i];

	ret = devm_regulator_bulk_get(s5kgm1->dev, S5KGM1_NUM_SUPPLIES,
				      s5kgm1->supplies);
	if (ret)
		return dev_err_probe(s5kgm1->dev, ret,
				     "failed to get supply regulators\n");

	/* The sensor must be powered on to read the CHIP_ID register */
	ret = s5kgm1_power_on(s5kgm1->dev);
	if (ret)
		return ret;

	ret = s5kgm1_identify_sensor(s5kgm1);
	if (ret) {
		dev_err_probe(s5kgm1->dev, ret, "failed to find sensor\n");
		goto power_off;
	}

	s5kgm1->mode = &s5kgm1_supported_modes[0];
	ret = s5kgm1_init_controls(s5kgm1);
	if (ret) {
		dev_err_probe(s5kgm1->dev, ret, "failed to init controls\n");
		goto power_off;
	}

	s5kgm1->sd.state_lock = s5kgm1->ctrl_handler.lock;
	s5kgm1->sd.internal_ops = &s5kgm1_internal_ops;
	s5kgm1->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	s5kgm1->sd.entity.ops = &s5kgm1_subdev_entity_ops;
	s5kgm1->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	s5kgm1->pad.flags = MEDIA_PAD_FL_SOURCE;

	ret = media_entity_pads_init(&s5kgm1->sd.entity, 1, &s5kgm1->pad);
	if (ret) {
		dev_err_probe(s5kgm1->dev, ret,
			      "failed to init media entity pads\n");
		goto v4l2_ctrl_handler_free;
	}

	ret = v4l2_subdev_init_finalize(&s5kgm1->sd);
	if (ret < 0) {
		dev_err_probe(s5kgm1->dev, ret,
			      "failed to init media entity pads\n");
		goto media_entity_cleanup;
	}

	pm_runtime_set_active(s5kgm1->dev);
	pm_runtime_enable(s5kgm1->dev);

	ret = v4l2_async_register_subdev_sensor(&s5kgm1->sd);
	if (ret < 0) {
		dev_err_probe(s5kgm1->dev, ret,
			      "failed to register V4L2 subdev\n");
		goto subdev_cleanup;
	}

	pm_runtime_set_autosuspend_delay(s5kgm1->dev, 1000);
	pm_runtime_use_autosuspend(s5kgm1->dev);
	pm_runtime_idle(s5kgm1->dev);

	return 0;

subdev_cleanup:
	v4l2_subdev_cleanup(&s5kgm1->sd);
	pm_runtime_disable(s5kgm1->dev);
	pm_runtime_set_suspended(s5kgm1->dev);

media_entity_cleanup:
	media_entity_cleanup(&s5kgm1->sd.entity);

v4l2_ctrl_handler_free:
	v4l2_ctrl_handler_free(s5kgm1->sd.ctrl_handler);

power_off:
	s5kgm1_power_off(s5kgm1->dev);

	return ret;
}

static void s5kgm1_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct s5kgm1 *s5kgm1 = to_s5kgm1(sd);

	v4l2_async_unregister_subdev(sd);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(sd->ctrl_handler);
	pm_runtime_disable(s5kgm1->dev);

	if (!pm_runtime_status_suspended(s5kgm1->dev)) {
		s5kgm1_power_off(s5kgm1->dev);
		pm_runtime_set_suspended(s5kgm1->dev);
	}
}

static const struct dev_pm_ops s5kgm1_pm_ops = {
	SET_RUNTIME_PM_OPS(s5kgm1_power_off, s5kgm1_power_on, NULL)
};

static const struct of_device_id s5kgm1_of_match[] = {
	{ .compatible = "samsung,s5kgm1" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, s5kgm1_of_match);

static struct i2c_driver s5kgm1_i2c_driver = {
	.driver = {
		.name = "s5kgm1",
		.pm = &s5kgm1_pm_ops,
		.of_match_table = s5kgm1_of_match,
	},
	.probe = s5kgm1_probe,
	.remove = s5kgm1_remove,
};

module_i2c_driver(s5kgm1_i2c_driver);

MODULE_DESCRIPTION("Samsung S5KGM1 image sensor driver");
MODULE_LICENSE("GPL");
