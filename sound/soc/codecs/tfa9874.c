// SPDX-License-Identifier: GPL-2.0-only
/*
 * NXP TFA9874 smart amplifier
 *
 * The register level bring-up follows the vendor tfa98xx driver
 * (techpack/audio/asoc/codecs/tfa98xx): the "optimal settings" tables for
 * each silicon revision are copied verbatim from tfa9874_specific() in
 * tfa_init.c, together with the KEY1/KEY2 unlock dance that the vendor
 * driver performs before writing them.
 *
 * Like tfa989x.c this driver bypasses the CoolFlux DSP: the proprietary
 * "container" firmware that the vendor stack loads into it (and that would
 * normally provide speaker protection and volume steps) is not available
 * to us, so the amplifier is used as a plain I2S DAC + class-D stage.
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/string.h>
#include <sound/soc.h>

#define TFA9874_SYS_CTRL		0x00
#define TFA9874_SYS_CTRL_PWDN		0
#define TFA9874_SYS_CTRL_I2CR		1
#define TFA9874_SYS_CTRL_AMPE		3
#define TFA9874_SYS_CTRL_DCA		4

#define TFA9874_AUDIO_CTR		0x02
#define TFA9874_AUDIO_CTR_AUDFS		0	/* sample rate, 4 bits */

#define TFA9874_REVISION		0x03

#define TFA9874_UNLOCK_KEY1		0x0f	/* holds 0x5a6b while unlocked */
#define TFA9874_KEY1_MAGIC		0x5a6b
#define TFA9874_UNLOCK_KEY2		0xa0
#define TFA9874_DIE_ID			0xfb
#define TFA9874_KEY2_MAGIC		0x5a

struct tfa9874_rev {
	unsigned int rev;
	const struct reg_sequence *init;
	int init_len;
};

struct tfa9874 {
	struct device *dev;
	struct regmap *regmap;
	struct gpio_desc *reset_gpio;
	struct regulator *vddd_supply;
};

static bool tfa9874_writeable_reg(struct device *dev, unsigned int reg)
{
	return reg > TFA9874_REVISION;
}

static bool tfa9874_volatile_reg(struct device *dev, unsigned int reg)
{
	return reg <= TFA9874_REVISION;
}

static const struct regmap_config tfa9874_regmap = {
	.reg_bits = 8,
	.val_bits = 16,
	.writeable_reg = tfa9874_writeable_reg,
	.volatile_reg = tfa9874_volatile_reg,
	.cache_type = REGCACHE_RBTREE,
};

/*
 * The register dumps below are the vendor's per-revision "optimal
 * settings"; the value after each comment is the power-on default they
 * replace.
 */
static const struct reg_sequence tfa9874_rev_a_init[] = {
	{ 0x02, 0x22a8 },	/* POR=0x25c8 */
	{ 0x51, 0x0020 },	/* POR=0x0000 */
	{ 0x52, 0x57dc },	/* POR=0x56dc */
	{ 0x58, 0x16a4 },	/* POR=0x1614 */
	{ 0x61, 0x0110 },	/* POR=0x0198 */
	{ 0x66, 0x0701 },	/* POR=0x0700 */
	{ 0x6f, 0x00a3 },	/* POR=0x01a3 */
	{ 0x70, 0x07f8 },	/* POR=0x06f8 */
	{ 0x73, 0x0007 },	/* POR=0x0005 */
	{ 0x74, 0x5068 },	/* POR=0xcc80 */
	{ 0x75, 0x0d28 },	/* POR=0x1138 */
	{ 0x83, 0x0594 },	/* POR=0x061a */
	{ 0x84, 0x0001 },	/* POR=0x0021 */
	{ 0x85, 0x0001 },	/* POR=0x0003 */
	{ 0x88, 0x0000 },	/* POR=0x0002 */
	{ 0xc4, 0x2001 },	/* POR=0x0001 */
};

static const struct reg_sequence tfa9874_rev_b_init[] = {
	{ 0x02, 0x22a8 },	/* POR=0x25c8 */
	{ 0x51, 0x0020 },	/* POR=0x0000 */
	{ 0x52, 0x57dc },	/* POR=0x56dc */
	{ 0x58, 0x16a4 },	/* POR=0x1614 */
	{ 0x61, 0x0110 },	/* POR=0x0198 */
	{ 0x66, 0x0701 },	/* POR=0x0700 */
	{ 0x6f, 0x00a3 },	/* POR=0x01a3 */
	{ 0x70, 0x07f8 },	/* POR=0x06f8 */
	{ 0x73, 0x0047 },	/* POR=0x0045 */
	{ 0x74, 0x5068 },	/* POR=0xcc80 */
	{ 0x75, 0x0d28 },	/* POR=0x1138 */
	{ 0x83, 0x0595 },	/* POR=0x061a */
	{ 0x84, 0x0001 },	/* POR=0x0021 */
	{ 0x85, 0x0001 },	/* POR=0x0003 */
	{ 0x88, 0x0000 },	/* POR=0x0002 */
	{ 0xc4, 0x2001 },	/* POR=0x0001 */
};

static const struct reg_sequence tfa9874_rev_c_init[] = {
	{ 0x02, 0x22c8 },	/* POR=0x25c8 */
	{ 0x52, 0x57dc },	/* POR=0x56dc */
	{ 0x53, 0x003e },	/* POR=0x001e */
	{ 0x56, 0x0400 },	/* POR=0x0600 */
	{ 0x61, 0x0110 },	/* POR=0x0198 */
	{ 0x6f, 0x00a5 },	/* POR=0x01a3 */
	{ 0x70, 0x07f8 },	/* POR=0x06f8 */
	{ 0x73, 0x0047 },	/* POR=0x0045 */
	{ 0x74, 0x5098 },	/* POR=0xcc80 */
	{ 0x75, 0x8d28 },	/* POR=0x1138 */
	{ 0x80, 0x0000 },	/* POR=0x0003 */
	{ 0x83, 0x0799 },	/* POR=0x061a */
	{ 0x84, 0x0081 },	/* POR=0x0021 */
};

#define TFA9874_REV_ENTRY(_rev, _init)				\
	{							\
		.rev = (_rev),					\
		.init = (_init),				\
		.init_len = ARRAY_SIZE(_init),			\
	}

static const struct tfa9874_rev tfa9874_revisions[] = {
	TFA9874_REV_ENTRY(0x0a74, tfa9874_rev_a_init),
	TFA9874_REV_ENTRY(0x0b74, tfa9874_rev_b_init),
	TFA9874_REV_ENTRY(0x0c74, tfa9874_rev_c_init),
};

static const struct snd_soc_dapm_widget tfa9874_dapm_widgets[] = {
	SND_SOC_DAPM_OUTPUT("OUT"),
	SND_SOC_DAPM_SUPPLY("POWER", TFA9874_SYS_CTRL, TFA9874_SYS_CTRL_PWDN,
			    1, NULL, 0),
	SND_SOC_DAPM_OUT_DRV("AMPE", TFA9874_SYS_CTRL, TFA9874_SYS_CTRL_AMPE,
			     0, NULL, 0),
	SND_SOC_DAPM_AIF_IN("AIFINL", "HiFi Playback", 0, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_AIF_IN("AIFINR", "HiFi Playback", 1, SND_SOC_NOPM, 0, 0),
};

static const struct snd_soc_dapm_route tfa9874_dapm_routes[] = {
	{ "OUT", NULL, "AMPE" },
	{ "AMPE", NULL, "POWER" },
	{ "AMPE", NULL, "AIFINL" },
	{ "AMPE", NULL, "AIFINR" },
};

static int tfa9874_component_probe(struct snd_soc_component *component)
{
	struct tfa9874 *tfa9874 = snd_soc_component_get_drvdata(component);

	/* Start in power-down with the amplifier and DC-DC stage off. */
	return regmap_update_bits(tfa9874->regmap, TFA9874_SYS_CTRL,
				  BIT(TFA9874_SYS_CTRL_PWDN) |
				  BIT(TFA9874_SYS_CTRL_AMPE) |
				  BIT(TFA9874_SYS_CTRL_DCA),
				  BIT(TFA9874_SYS_CTRL_PWDN));
}

static const struct snd_soc_component_driver tfa9874_component = {
	.probe			= tfa9874_component_probe,
	.dapm_widgets		= tfa9874_dapm_widgets,
	.num_dapm_widgets	= ARRAY_SIZE(tfa9874_dapm_widgets),
	.dapm_routes		= tfa9874_dapm_routes,
	.num_dapm_routes	= ARRAY_SIZE(tfa9874_dapm_routes),
	.use_pmdown_time	= 1,
	.endianness		= 1,
};

static const unsigned int tfa9874_rates[] = {
	8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000
};

static int tfa9874_hw_params(struct snd_pcm_substream *substream,
			     struct snd_pcm_hw_params *params,
			     struct snd_soc_dai *dai)
{
	struct snd_soc_component *component = dai->component;
	unsigned int rate = params_rate(params);
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(tfa9874_rates); i++)
		if (tfa9874_rates[i] == rate)
			return snd_soc_component_update_bits(component,
					TFA9874_AUDIO_CTR,
					GENMASK(3, TFA9874_AUDIO_CTR_AUDFS),
					i << TFA9874_AUDIO_CTR_AUDFS);

	return -EINVAL;
}

static const struct snd_soc_dai_ops tfa9874_dai_ops = {
	.hw_params = tfa9874_hw_params,
};

static struct snd_soc_dai_driver tfa9874_dai = {
	.name = "tfa9874-hifi",
	.playback = {
		.stream_name	= "HiFi Playback",
		.formats	= SNDRV_PCM_FMTBIT_S16_LE,
		.rates		= SNDRV_PCM_RATE_8000_48000,
		.rate_min	= 8000,
		.rate_max	= 48000,
		.channels_min	= 1,
		.channels_max	= 2,
	},
	.ops = &tfa9874_dai_ops,
};

/*
 * KEY1 hides the KEY2-protected registers, KEY2 unlocks the MTP interface.
 * The vendor driver additionally derives a per-device value from the die
 * ID register and writes it to KEY2 before unlocking; that is required on
 * this silicon too, so it is reproduced here.
 */
static int tfa9874_unlock(struct regmap *regmap)
{
	unsigned int die_id;
	int ret;

	ret = regmap_write(regmap, TFA9874_UNLOCK_KEY1, TFA9874_KEY1_MAGIC);
	if (ret)
		return ret;

	ret = regmap_read(regmap, TFA9874_DIE_ID, &die_id);
	if (ret)
		return ret;

	ret = regmap_write(regmap, TFA9874_UNLOCK_KEY2, die_id ^ 0x005a);
	if (ret)
		return ret;

	/* Unlock KEY2 itself, then hide the key registers again. */
	ret = regmap_write(regmap, TFA9874_UNLOCK_KEY1, TFA9874_KEY1_MAGIC);
	if (ret)
		return ret;

	ret = regmap_write(regmap, TFA9874_UNLOCK_KEY2, TFA9874_KEY2_MAGIC);
	if (ret)
		return ret;

	return regmap_write(regmap, TFA9874_UNLOCK_KEY1, 0x0000);
}

static void tfa9874_reset(struct tfa9874 *tfa9874)
{
	if (!tfa9874->reset_gpio)
		return;

	/* The reset line is active high and needs 10 ms on either side. */
	gpiod_set_value_cansleep(tfa9874->reset_gpio, 1);
	msleep(10);
	gpiod_set_value_cansleep(tfa9874->reset_gpio, 0);
	msleep(10);
}

static const struct tfa9874_rev *tfa9874_match_rev(unsigned int rev)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(tfa9874_revisions); i++)
		if (tfa9874_revisions[i].rev == rev)
			return &tfa9874_revisions[i];

	return NULL;
}

static int tfa9874_i2c_probe(struct i2c_client *i2c)
{
	struct device *dev = &i2c->dev;
	const struct tfa9874_rev *rev;
	struct tfa9874 *tfa9874;
	unsigned int val;
	int ret, i;

	tfa9874 = devm_kzalloc(dev, sizeof(*tfa9874), GFP_KERNEL);
	if (!tfa9874)
		return -ENOMEM;

	tfa9874->dev = dev;
	i2c_set_clientdata(i2c, tfa9874);

	tfa9874->vddd_supply = devm_regulator_get_optional(dev, "vddd");
	if (IS_ERR(tfa9874->vddd_supply)) {
		if (PTR_ERR(tfa9874->vddd_supply) != -ENODEV)
			return dev_err_probe(dev, PTR_ERR(tfa9874->vddd_supply),
					     "failed to get vddd supply\n");
		tfa9874->vddd_supply = NULL;
	}

	tfa9874->reset_gpio = devm_gpiod_get_optional(dev, "reset",
						      GPIOD_OUT_LOW);
	if (IS_ERR(tfa9874->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(tfa9874->reset_gpio),
				     "failed to get reset GPIO\n");

	tfa9874->regmap = devm_regmap_init_i2c(i2c, &tfa9874_regmap);
	if (IS_ERR(tfa9874->regmap))
		return PTR_ERR(tfa9874->regmap);

	if (tfa9874->vddd_supply) {
		ret = regulator_enable(tfa9874->vddd_supply);
		if (ret)
			return dev_err_probe(dev, ret, "failed to enable vddd\n");
	}

	regcache_cache_bypass(tfa9874->regmap, true);
	tfa9874_reset(tfa9874);

	/*
	 * The device needs a moment after reset before it answers; retry the
	 * revision read a few times instead of failing the probe on the very
	 * first NAK.
	 */
	for (i = 0; i < 5; i++) {
		ret = regmap_read(tfa9874->regmap, TFA9874_REVISION, &val);
		if (!ret)
			break;
		msleep(20);
	}
	if (ret) {
		dev_err(dev, "failed to read revision: %d\n", ret);
		goto err_disable_supply;
	}

	/*
	 * An unknown revision must not take the sound card down with it: the
	 * earpiece, headphones and microphones hang off the WCD9340 and are
	 * unrelated to this amplifier.  Leave the device in power-down and
	 * keep going, so only the loudspeaker stays silent.
	 */
	rev = tfa9874_match_rev(val);
	if (!rev) {
		dev_warn(dev, "unsupported revision %#06x, leaving the amplifier powered down\n",
			 val);
		regcache_cache_bypass(tfa9874->regmap, false);
		return devm_snd_soc_register_component(dev, &tfa9874_component,
						       &tfa9874_dai, 1);
	}

	ret = regmap_write(tfa9874->regmap, TFA9874_SYS_CTRL,
			   BIT(TFA9874_SYS_CTRL_I2CR));
	if (ret) {
		dev_err(dev, "failed to reset I2C registers: %d\n", ret);
		goto err_disable_supply;
	}

	ret = tfa9874_unlock(tfa9874->regmap);
	if (ret) {
		dev_err(dev, "failed to unlock the device: %d\n", ret);
		goto err_disable_supply;
	}

	ret = regmap_multi_reg_write(tfa9874->regmap, rev->init, rev->init_len);
	if (ret) {
		dev_err(dev, "failed to apply revision %#06x settings: %d\n",
			rev->rev, ret);
		goto err_disable_supply;
	}

	regcache_cache_bypass(tfa9874->regmap, false);

	dev_info(dev, "TFA9874 revision %#06x\n", rev->rev);

	return devm_snd_soc_register_component(dev, &tfa9874_component,
					       &tfa9874_dai, 1);

err_disable_supply:
	regcache_cache_bypass(tfa9874->regmap, false);
	if (tfa9874->vddd_supply)
		regulator_disable(tfa9874->vddd_supply);
	return ret;
}

static const struct of_device_id tfa9874_of_match[] = {
	{ .compatible = "nxp,tfa9874" },
	{ }
};
MODULE_DEVICE_TABLE(of, tfa9874_of_match);

static const struct i2c_device_id tfa9874_i2c_id[] = {
	{ "tfa9874", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, tfa9874_i2c_id);

static struct i2c_driver tfa9874_i2c_driver = {
	.driver = {
		.name = "tfa9874",
		.of_match_table = tfa9874_of_match,
	},
	.probe = tfa9874_i2c_probe,
	.id_table = tfa9874_i2c_id,
};
module_i2c_driver(tfa9874_i2c_driver);

MODULE_DESCRIPTION("NXP TFA9874 smart amplifier");
MODULE_AUTHOR("raphael mainline bring-up");
MODULE_LICENSE("GPL");
