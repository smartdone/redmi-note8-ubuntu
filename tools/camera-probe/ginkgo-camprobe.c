// SPDX-License-Identifier: GPL-2.0
/*
 * Bring-up helper, not part of the image: switches on the ginkgo camera
 * master clocks (MCLK0-3, 24 MHz), their pins and the shared sensor supplies,
 * so the sensors can be identified from userspace: resets and GPIO-switched
 * LDOs with gpioset, chip IDs with i2ctransfer on the CCI buses.
 * Everything stays on while the module is bound; rmmod switches it off.
 */
#include <linux/clk.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>

#define MCLK_RATE 24000000

static const char *const mclk_names[] = { "mclk0", "mclk1", "mclk2", "mclk3" };
static const char *const supply_names[] = { "vio", "vana" };

struct camprobe {
	struct clk *mclk[ARRAY_SIZE(mclk_names)];
	struct regulator_bulk_data supplies[ARRAY_SIZE(supply_names)];
};

static int camprobe_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct camprobe *cp;
	int i, ret;

	cp = devm_kzalloc(dev, sizeof(*cp), GFP_KERNEL);
	if (!cp)
		return -ENOMEM;
	platform_set_drvdata(pdev, cp);

	/* keep camss_top_gdsc on: the MCLK branches sit behind it */
	devm_pm_runtime_enable(dev);
	ret = pm_runtime_resume_and_get(dev);
	if (ret)
		return dev_err_probe(dev, ret, "power domain\n");

	for (i = 0; i < ARRAY_SIZE(supply_names); i++)
		cp->supplies[i].supply = supply_names[i];
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(cp->supplies), cp->supplies);
	if (ret)
		goto err_pm;
	ret = regulator_bulk_enable(ARRAY_SIZE(cp->supplies), cp->supplies);
	if (ret)
		goto err_pm;

	for (i = 0; i < ARRAY_SIZE(mclk_names); i++) {
		struct clk *clk = devm_clk_get(dev, mclk_names[i]);

		if (IS_ERR(clk)) {
			ret = PTR_ERR(clk);
			goto err_clk;
		}
		ret = clk_set_rate(clk, MCLK_RATE);
		if (!ret)
			ret = clk_prepare_enable(clk);
		if (ret) {
			dev_err(dev, "%s: %d\n", mclk_names[i], ret);
			goto err_clk;
		}
		cp->mclk[i] = clk;
		dev_info(dev, "%s on at %lu Hz\n", mclk_names[i], clk_get_rate(clk));
	}
	dev_info(dev, "camera supplies and MCLKs on\n");
	return 0;

err_clk:
	while (--i >= 0)
		clk_disable_unprepare(cp->mclk[i]);
	regulator_bulk_disable(ARRAY_SIZE(cp->supplies), cp->supplies);
err_pm:
	pm_runtime_put(dev);
	return dev_err_probe(dev, ret, "power up failed\n");
}

static void camprobe_remove(struct platform_device *pdev)
{
	struct camprobe *cp = platform_get_drvdata(pdev);
	int i;

	for (i = 0; i < ARRAY_SIZE(mclk_names); i++)
		clk_disable_unprepare(cp->mclk[i]);
	regulator_bulk_disable(ARRAY_SIZE(cp->supplies), cp->supplies);
	pm_runtime_put(&pdev->dev);
}

static const struct of_device_id camprobe_of_match[] = {
	{ .compatible = "xiaomi,ginkgo-camera-probe" },
	{ }
};
MODULE_DEVICE_TABLE(of, camprobe_of_match);

static struct platform_driver camprobe_driver = {
	.probe = camprobe_probe,
	.remove = camprobe_remove,
	.driver = {
		.name = "ginkgo-camprobe",
		.of_match_table = camprobe_of_match,
	},
};
module_platform_driver(camprobe_driver);

MODULE_DESCRIPTION("ginkgo camera bring-up helper (MCLKs and supplies on)");
MODULE_LICENSE("GPL");
