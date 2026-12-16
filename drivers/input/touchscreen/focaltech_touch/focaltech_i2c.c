// SPDX-License-Identifier: GPL-2.0
/*
 * FocalTech FT3681 / adaptive-touchscreen I2C bus transport.
 *
 * The core protocol engine lives in focaltech_core.c and is shared with the
 * SPI transport.  This file only implements the register based I2C transport
 * used by the FocalTech FT3681 panel controller found on the Itel S23+
 * (S681LN).
 */
#include "focaltech_core.h"

static int fts_i2c_transfer(struct i2c_client *client, struct i2c_msg *msgs,
			    int num)
{
	int ret;
	int retry = 0;

	if (!client || !client->adapter)
		return -ENODEV;

	mutex_lock(&fts_data->bus_lock);
	do {
		ret = i2c_transfer(client->adapter, msgs, num);
		if (ret == num)
			break;
		usleep_range(1000, 2000);
	} while (++retry < 3);
	mutex_unlock(&fts_data->bus_lock);

	if (ret != num) {
		FTS_ERROR("i2c_transfer fail, ret:%d, num:%d", ret, num);
		return -EIO;
	}
	return 0;
}

int fts_write(u8 *writebuf, u32 writelen)
{
	struct i2c_client *client = fts_data->client;
	struct i2c_msg msg;
	int ret;

	if (!writebuf || !writelen || writelen > FTS_MAX_BUS_BUF)
		return -EINVAL;

	msg.addr = client->addr;
	msg.flags = 0;
	msg.len = writelen;
	msg.buf = writebuf;
	ret = fts_i2c_transfer(client, &msg, 1);
	if (ret < 0)
		return ret;

	return 0;
}

int fts_write_reg(u8 addr, u8 value)
{
	u8 buf[2] = { addr, value };

	FTS_DEBUG("write reg:0x%02x, value:0x%02x", addr, value);
	return fts_write(buf, sizeof(buf));
}

int fts_read(u8 *cmd, u32 cmdlen, u8 *data, u32 datalen)
{
	struct i2c_client *client = fts_data->client;
	struct i2c_msg msgs[2];
	int num = 0;
	int ret;

	if (!data || !datalen || datalen > FTS_MAX_BUS_BUF)
		return -EINVAL;

	if (cmd && cmdlen) {
		msgs[num].addr = client->addr;
		msgs[num].flags = 0;
		msgs[num].len = cmdlen;
		msgs[num].buf = cmd;
		num++;
	}
	msgs[num].addr = client->addr;
	msgs[num].flags = I2C_M_RD;
	msgs[num].len = datalen;
	msgs[num].buf = data;
	num++;

	ret = fts_i2c_transfer(client, msgs, num);
	if (ret < 0)
		return ret;

	return 0;
}

int fts_read_reg(u8 addr, u8 *value)
{
	return fts_read(&addr, 1, value, 1);
}

int fts_bus_transfer_direct(u8 *writebuf, u32 writelen, u8 *readbuf,
			    u32 readlen)
{
	struct i2c_client *client = fts_data->client;
	struct i2c_msg msgs[2];
	int num = 0;

	if (writebuf && writelen) {
		msgs[num].addr = client->addr;
		msgs[num].flags = 0;
		msgs[num].len = writelen;
		msgs[num].buf = writebuf;
		num++;
	}
	if (readbuf && readlen) {
		msgs[num].addr = client->addr;
		msgs[num].flags = I2C_M_RD;
		msgs[num].len = readlen;
		msgs[num].buf = readbuf;
		num++;
	}
	if (!num)
		return 0;

	return fts_i2c_transfer(client, msgs, num);
}

int fts_bus_configure(struct fts_ts_data *ts_data, u8 *buf, u32 size)
{
	/* Nothing to configure for the register based I2C transport. */
	return 0;
}

static int fts_i2c_probe(struct i2c_client *client,
			 const struct i2c_device_id *id)
{
	struct fts_ts_data *ts_data;
	int ret;

	FTS_INFO("Touch Screen(I2C BUS) driver probe...");
	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C)) {
		FTS_ERROR("I2C function not supported");
		return -ENODEV;
	}

	ts_data = kzalloc(sizeof(*ts_data), GFP_KERNEL);
	if (!ts_data)
		return -ENOMEM;

	ts_data->client = client;
	ts_data->dev = &client->dev;
	ts_data->log_level = 1;
	ts_data->bus_type = BUS_TYPE_I2C;
	ts_data->bus_ver = BUS_VER_DEFAULT;
	ts_data->dummy_byte = 0;
	i2c_set_clientdata(client, ts_data);

	ret = fts_ts_probe_entry(ts_data);
	if (ret) {
		FTS_ERROR("Touch Screen(I2C BUS) driver probe fail");
		i2c_set_clientdata(client, NULL);
		kfree_safe(ts_data);
		return ret;
	}

	FTS_INFO("Touch Screen(I2C BUS) driver probe successfully");
	return 0;
}

static int fts_i2c_remove(struct i2c_client *client)
{
	struct fts_ts_data *ts_data = i2c_get_clientdata(client);

	if (ts_data) {
		fts_ts_remove_entry(ts_data);
		i2c_set_clientdata(client, NULL);
		kfree_safe(ts_data);
	}
	return 0;
}

static const struct i2c_device_id fts_i2c_id[] = {
	{ "adaptive-touchscreen", 0 },
	{ "fts_ts", 0 },
	{ },
};

static const struct of_device_id fts_i2c_dt_match[] = {
	{ .compatible = "adaptive-touchscreen" },
	{ .compatible = "focaltech,fts" },
	{ },
};
MODULE_DEVICE_TABLE(of, fts_i2c_dt_match);

static struct i2c_driver fts_i2c_driver = {
	.probe = fts_i2c_probe,
	.remove = fts_i2c_remove,
	.driver = {
		.name = "fts_ts_i2c",
		.owner = THIS_MODULE,
		.of_match_table = fts_i2c_dt_match,
	},
	.id_table = fts_i2c_id,
};

static int __init fts_i2c_init(void)
{
	return i2c_add_driver(&fts_i2c_driver);
}

static void __exit fts_i2c_exit(void)
{
	i2c_del_driver(&fts_i2c_driver);
}

module_init(fts_i2c_init);
module_exit(fts_i2c_exit);

MODULE_AUTHOR("FocalTech Driver Team");
MODULE_DESCRIPTION("FocalTech FT3681 I2C Touchscreen Driver");
MODULE_LICENSE("GPL v2");
