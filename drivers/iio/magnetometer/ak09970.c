// SPDX-License-Identifier: GPL-2.0-only
/*
 * AK09970 3-axis magnetic sensor driver
 *
 * The AK09970N is a Hall based 3D magnetic sensor with a 16-bit output per
 * axis.  In the default (high sensitivity) setting one LSB corresponds to
 * 1.1 uT and the measurement range is +-36 mT.
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/iio/iio.h>

#define AK09970_REG_WIA		0x00
#define AK09970_REG_ST		0x17
#define AK09970_REG_CNTL2	0x21

#define AK09970_WIA1		0x48
#define AK09970_WIA2		0xc0

#define AK09970_MODE_POWERDOWN	0x00
#define AK09970_MODE_CONT_100HZ	0x0e

#define AK09970_ST_DRDY		BIT(0)

/* ST[15:0], HX[15:0], HY[15:0], HZ[15:0] */
#define AK09970_BUF_SIZE	8
#define AK09970_DATA_OFFSET	2

#define AK09970_DRDY_TIMEOUT_US	(100 * USEC_PER_MSEC)
#define AK09970_DRDY_POLL_US	1000

/* 1.1 uT/LSB expressed in Gauss */
#define AK09970_SCALE_GAUSS	11000

struct ak09970_data {
	struct regmap *regmap;
	struct regulator *vdd;
	struct gpio_desc *reset;
	struct mutex lock;
	bool powered;
};

static int ak09970_power_up(struct ak09970_data *data)
{
	int ret;

	if (data->powered)
		return 0;

	ret = regulator_enable(data->vdd);
	if (ret)
		return ret;

	usleep_range(1000, 2000);

	if (data->reset) {
		/* Reset is active low */
		gpiod_set_value_cansleep(data->reset, 1);
		udelay(50);
		gpiod_set_value_cansleep(data->reset, 0);
	}

	usleep_range(100, 200);

	ret = regmap_write(data->regmap, AK09970_REG_CNTL2,
			   AK09970_MODE_CONT_100HZ);
	if (ret) {
		regulator_disable(data->vdd);
		return ret;
	}

	data->powered = true;

	return 0;
}

static void ak09970_power_down(struct ak09970_data *data)
{
	if (!data->powered)
		return;

	regmap_write(data->regmap, AK09970_REG_CNTL2, AK09970_MODE_POWERDOWN);
	regulator_disable(data->vdd);
	data->powered = false;
}

static void ak09970_power_down_action(void *priv)
{
	ak09970_power_down(priv);
}

static int ak09970_wait_drdy(struct ak09970_data *data)
{
	u8 st[2];
	int i, ret;

	for (i = 0; i < AK09970_DRDY_TIMEOUT_US / AK09970_DRDY_POLL_US; i++) {
		ret = regmap_bulk_read(data->regmap, AK09970_REG_ST, st,
				       sizeof(st));
		if (ret)
			return ret;

		if (st[0] & AK09970_ST_DRDY)
			return 0;

		usleep_range(AK09970_DRDY_POLL_US, 2 * AK09970_DRDY_POLL_US);
	}

	return -ETIMEDOUT;
}

static int ak09970_read_xyz(struct ak09970_data *data, int *axis)
{
	u8 buf[AK09970_BUF_SIZE];
	int ret;

	ret = ak09970_power_up(data);
	if (ret)
		return ret;

	ret = ak09970_wait_drdy(data);
	if (ret)
		return ret;

	ret = regmap_bulk_read(data->regmap, AK09970_REG_ST, buf, sizeof(buf));
	if (ret)
		return ret;

	for (int i = 0; i < 3; i++) {
		int off = AK09970_DATA_OFFSET + 2 * i;

		axis[i] = (s16)(buf[off] | buf[off + 1] << 8);
	}

	return 0;
}

static int ak09970_read_raw(struct iio_dev *indio_dev,
			    struct iio_chan_spec const *chan,
			    int *val, int *val2, long mask)
{
	struct ak09970_data *data = iio_priv(indio_dev);
	int axis[3];
	int ret;

	switch (mask) {
	case IIO_CHAN_INFO_RAW:
		mutex_lock(&data->lock);
		ret = ak09970_read_xyz(data, axis);
		mutex_unlock(&data->lock);
		if (ret)
			return ret;

		*val = axis[chan->address];

		return IIO_VAL_INT;
	case IIO_CHAN_INFO_SCALE:
		*val = 0;
		*val2 = AK09970_SCALE_GAUSS;

		return IIO_VAL_INT_PLUS_MICRO;
	default:
		return -EINVAL;
	}
}

#define AK09970_CHANNEL(_axis) {					\
	.type = IIO_MAGN,						\
	.indexed = 1,							\
	.channel = (_axis),						\
	.address = (_axis),						\
	.info_mask_separate = BIT(IIO_CHAN_INFO_RAW),			\
	.info_mask_shared_by_type = BIT(IIO_CHAN_INFO_SCALE),		\
}

static const struct iio_chan_spec ak09970_channels[] = {
	AK09970_CHANNEL(0),
	AK09970_CHANNEL(1),
	AK09970_CHANNEL(2),
};

static const struct iio_info ak09970_info = {
	.read_raw = ak09970_read_raw,
};

static const struct regmap_config ak09970_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0x30,
};

static const struct of_device_id ak09970_of_match[] = {
	{ .compatible = "akm,ak09970" },
	{ }
};
MODULE_DEVICE_TABLE(of, ak09970_of_match);

static int ak09970_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct ak09970_data *data;
	struct iio_dev *indio_dev;
	u8 wia[2];
	int ret;

	indio_dev = devm_iio_device_alloc(dev, sizeof(*data));
	if (!indio_dev)
		return -ENOMEM;

	data = iio_priv(indio_dev);
	mutex_init(&data->lock);

	data->regmap = devm_regmap_init_i2c(client, &ak09970_regmap_config);
	if (IS_ERR(data->regmap))
		return dev_err_probe(dev, PTR_ERR(data->regmap),
				     "failed to init regmap\n");

	data->vdd = devm_regulator_get(dev, "vdd");
	if (IS_ERR(data->vdd))
		return dev_err_probe(dev, PTR_ERR(data->vdd),
				     "failed to get vdd supply\n");

	/*
	 * With GPIO_ACTIVE_LOW a logical low keeps the reset line released,
	 * ak09970_power_up() asserts it before the first measurement.
	 */
	data->reset = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(data->reset))
		return dev_err_probe(dev, PTR_ERR(data->reset),
				     "failed to get reset gpio\n");

	ret = ak09970_power_up(data);
	if (ret)
		return dev_err_probe(dev, ret, "failed to power up the sensor\n");

	ret = regmap_bulk_read(data->regmap, AK09970_REG_WIA, wia, sizeof(wia));
	if (ret)
		goto err_power_down;

	if (wia[0] != AK09970_WIA1 || wia[1] != AK09970_WIA2) {
		ret = -ENODEV;
		dev_err(dev, "unexpected device id %02x:%02x\n", wia[0], wia[1]);
		goto err_power_down;
	}

	indio_dev->name = "ak09970";
	indio_dev->info = &ak09970_info;
	indio_dev->modes = INDIO_DIRECT_MODE;
	indio_dev->channels = ak09970_channels;
	indio_dev->num_channels = ARRAY_SIZE(ak09970_channels);

	ret = devm_add_action_or_reset(dev, ak09970_power_down_action, data);
	if (ret)
		goto err_power_down;

	return devm_iio_device_register(dev, indio_dev);

err_power_down:
	ak09970_power_down(data);

	return ret;
}

static const struct i2c_device_id ak09970_id[] = {
	{ "ak09970" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, ak09970_id);

static struct i2c_driver ak09970_driver = {
	.driver = {
		.name = "ak09970",
		.of_match_table = ak09970_of_match,
	},
	.probe = ak09970_probe,
	.id_table = ak09970_id,
};
module_i2c_driver(ak09970_driver);

MODULE_DESCRIPTION("AK09970 3-axis magnetic sensor driver");
MODULE_LICENSE("GPL");
