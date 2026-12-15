// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2013-2016, Shenzhen Huiding Technology Co., Ltd.
 * All Rights Reserved.
 *
 * Goodix fingerprint sensor driver (TEE mode), adapted for
 * Unisoc UMS9230 / Itel S23+ (S681LN).
 */

#include <linux/device.h>
#include <linux/mutex.h>
#include <linux/io.h>
#include <linux/gpio.h>
#include <linux/of_gpio.h>
#include <linux/fb.h>
#include <linux/interrupt.h>
#include <linux/types.h>
#include <linux/module.h>
#include <linux/init.h>
#include <linux/timer.h>
#include <linux/notifier.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/delay.h>
#include <linux/uaccess.h>
#include <linux/slab.h>
#include <linux/fs.h>
#include <linux/poll.h>
#include <linux/cdev.h>
#ifdef CONFIG_COMPAT
#include <linux/compat.h>
#endif
#include <net/sock.h>
#include <net/netlink.h>
#include <linux/skbuff.h>

#include "gf_spi_tee.h"

#define GF_DEV_NAME "goodix_fp"
#define GF_DEV_MAJOR 0		/* assigned */

#define GF_CLASS_NAME "goodix_fp"
#define GF_INPUT_NAME "uinput-goodix"

#define GF_LINUX_VERSION "V1.01.04"

#define GF_NETLINK_ROUTE 29	/* for GF test temporary */
#define MAX_NL_MSG_LEN 16

#define WAKELOCK_HOLD_TIME 2000	/* in ms */

u8 g_debug_level;
bool goodix_fp_exist;
EXPORT_SYMBOL(goodix_fp_exist);

static LIST_HEAD(device_list);
static DEFINE_MUTEX(device_list_lock);

static const struct of_device_id gf_of_match[] = {
	{ .compatible = "goodix,goodix-fp", },
	{ .compatible = "tran_fp", },
	{ },
};
MODULE_DEVICE_TABLE(of, gf_of_match);

/* for netlink use */
static int pid;

static u8 g_vendor_id;

static ssize_t gf_debug_show(struct device *dev,
			     struct device_attribute *attr, char *buf);
static ssize_t gf_debug_store(struct device *dev,
			      struct device_attribute *attr, const char *buf,
			      size_t count);

static DEVICE_ATTR(debug, S_IRUGO | S_IWUSR, gf_debug_show, gf_debug_store);

static struct attribute *gf_debug_attrs[] = {
	&dev_attr_debug.attr,
	NULL
};

static const struct attribute_group gf_debug_attr_group = {
	.attrs = gf_debug_attrs,
	.name = "debug"
};

/* -------------------------------------------------------------------- */
/* fingerprint chip hardware configuration                              */
/* -------------------------------------------------------------------- */
static int gf_get_gpio_dts_info(struct gf_device *gf_dev)
{
	struct device_node *node = gf_dev->pdev->dev.of_node;
	int ret;

	gf_debug(DEBUG_LOG, "%s, from dts gpios\n", __func__);

	if (!node) {
		dev_err(&gf_dev->pdev->dev, "no device node\n");
		return -ENODEV;
	}

	ret = of_get_named_gpio(node, "fp-gpio-reset", 0);
	if (ret < 0) {
		dev_err(&gf_dev->pdev->dev, "RESET GPIO is invalid.\n");
		return ret;
	}
	gf_dev->reset_gpio = ret;

	ret = of_get_named_gpio(node, "fp-gpio-pwr", 0);
	if (ret < 0) {
		dev_err(&gf_dev->pdev->dev, "PWR GPIO is invalid.\n");
		return ret;
	}
	gf_dev->pwr_gpio = ret;

	ret = of_get_named_gpio(node, "fp-gpio-irq", 0);
	if (ret < 0) {
		dev_err(&gf_dev->pdev->dev, "IRQ GPIO is invalid.\n");
		return ret;
	}
	gf_dev->irq_gpio = ret;

	gf_debug(INFO_LOG, "%s, reset=%u pwr=%u irq=%u\n", __func__,
		 gf_dev->reset_gpio, gf_dev->pwr_gpio, gf_dev->irq_gpio);

	ret = gpio_request(gf_dev->irq_gpio, "goodix_fp_irq");
	if (ret) {
		dev_err(&gf_dev->pdev->dev,
			"Failed to request IRQ GPIO. rc = %d\n", ret);
		return ret;
	}
	ret = gpio_direction_input(gf_dev->irq_gpio);
	if (ret) {
		dev_err(&gf_dev->pdev->dev,
			"Failed to set IRQ GPIO input. rc = %d\n", ret);
		goto err_free_irq;
	}

	ret = gpio_request(gf_dev->pwr_gpio, "goodix_fp_pwr");
	if (ret) {
		dev_err(&gf_dev->pdev->dev,
			"Failed to request PWR GPIO. rc = %d\n", ret);
		goto err_free_irq;
	}
	ret = gpio_direction_output(gf_dev->pwr_gpio, 0);
	if (ret) {
		dev_err(&gf_dev->pdev->dev,
			"Failed to set PWR GPIO output. rc = %d\n", ret);
		goto err_free_pwr;
	}

	ret = gpio_request(gf_dev->reset_gpio, "goodix_fp_reset");
	if (ret) {
		dev_err(&gf_dev->pdev->dev,
			"Failed to request RESET GPIO. rc = %d\n", ret);
		goto err_free_pwr;
	}
	ret = gpio_direction_output(gf_dev->reset_gpio, 1);
	if (ret) {
		dev_err(&gf_dev->pdev->dev,
			"Failed to set RESET GPIO output. rc = %d\n", ret);
		goto err_free_reset;
	}

	gf_dev->irq_num = gpiod_to_irq(gpio_to_desc(gf_dev->irq_gpio));
	if (gf_dev->irq_num <= 0) {
		dev_err(&gf_dev->pdev->dev, "Failed to map IRQ GPIO\n");
		ret = -EINVAL;
		goto err_free_reset;
	}
	gf_dev->irq = gf_dev->irq_num;

	return 0;

err_free_reset:
	gpio_free(gf_dev->reset_gpio);
err_free_pwr:
	gpio_free(gf_dev->pwr_gpio);
err_free_irq:
	gpio_free(gf_dev->irq_gpio);
	return ret;
}

static void gf_free_gpios(struct gf_device *gf_dev)
{
	if (gpio_is_valid(gf_dev->reset_gpio))
		gpio_free(gf_dev->reset_gpio);
	if (gpio_is_valid(gf_dev->pwr_gpio))
		gpio_free(gf_dev->pwr_gpio);
	if (gpio_is_valid(gf_dev->irq_gpio))
		gpio_free(gf_dev->irq_gpio);
}

static int gf_hw_power_enable(struct gf_device *gf_dev)
{
	pr_info("Try to enable fp power\n");

	if (!gpio_is_valid(gf_dev->pwr_gpio)) {
		dev_err(&gf_dev->pdev->dev, "pwr gpio is invalid\n");
		return -EPERM;
	}
	gpio_direction_output(gf_dev->pwr_gpio, 1);
	msleep(15);
	if (gpio_is_valid(gf_dev->reset_gpio))
		gpio_direction_output(gf_dev->reset_gpio, 1);
	pr_info("%s, power enabled\n", __func__);
	return 0;
}

static int gf_hw_power_disable(struct gf_device *gf_dev)
{
	pr_info("Try to disable fp power\n");

	if (!gpio_is_valid(gf_dev->pwr_gpio)) {
		dev_err(&gf_dev->pdev->dev, "pwr gpio is invalid\n");
		return -EPERM;
	}
	if (gpio_is_valid(gf_dev->reset_gpio))
		gpio_direction_output(gf_dev->reset_gpio, 0);
	gpio_direction_output(gf_dev->pwr_gpio, 0);
	pr_info("%s, power disabled\n", __func__);
	return 0;
}

/* delay ms after reset */
static void gf_hw_reset(struct gf_device *gf_dev, u8 delay)
{
	if (gpio_is_valid(gf_dev->reset_gpio)) {
		gpio_direction_output(gf_dev->reset_gpio, 0);
		mdelay(5);
		gpio_direction_output(gf_dev->reset_gpio, 1);
	}
	if (delay)
		mdelay(delay);
}

static void gf_enable_irq(struct gf_device *gf_dev)
{
	if (gf_dev->irq_count == 1) {
		gf_debug(ERR_LOG, "%s, irq already enabled\n", __func__);
	} else if (gf_dev->irq) {
		enable_irq(gf_dev->irq);
		gf_dev->irq_count = 1;
		gf_debug(DEBUG_LOG, "%s enable interrupt!\n", __func__);
	}
}

static void gf_disable_irq(struct gf_device *gf_dev)
{
	if (gf_dev->irq_count == 0) {
		gf_debug(ERR_LOG, "%s, irq already disabled\n", __func__);
	} else if (gf_dev->irq) {
		disable_irq(gf_dev->irq);
		gf_dev->irq_count = 0;
		gf_debug(DEBUG_LOG, "%s disable interrupt!\n", __func__);
	}
}

/* -------------------------------------------------------------------- */
/* netlink functions                                                    */
/* -------------------------------------------------------------------- */
static void gf_netlink_send(struct gf_device *gf_dev, const int command)
{
	struct nlmsghdr *nlh = NULL;
	struct sk_buff *skb = NULL;
	int ret;

	if (gf_dev->nl_sk == NULL) {
		gf_debug(ERR_LOG, "[%s] : invalid socket\n", __func__);
		return;
	}
	if (pid == 0) {
		gf_debug(ERR_LOG, "[%s] : invalid native process pid\n",
			 __func__);
		return;
	}

	skb = alloc_skb(MAX_NL_MSG_LEN, GFP_ATOMIC);
	if (skb == NULL)
		return;

	nlh = nlmsg_put(skb, 0, 0, 0, MAX_NL_MSG_LEN, 0);
	if (!nlh) {
		gf_debug(ERR_LOG, "[%s] : nlmsg_put failed\n", __func__);
		kfree_skb(skb);
		return;
	}

	NETLINK_CB(skb).portid = 0;
	NETLINK_CB(skb).dst_group = 0;

	*(char *)NLMSG_DATA(nlh) = command;
	ret = netlink_unicast(gf_dev->nl_sk, skb, pid, MSG_DONTWAIT);
	if (ret == 0) {
		gf_debug(ERR_LOG, "[%s] : send failed\n", __func__);
		return;
	}
}

static void gf_netlink_recv(struct sk_buff *__skb)
{
	struct sk_buff *skb = NULL;
	struct nlmsghdr *nlh = NULL;
	char str[128];

	gf_debug(INFO_LOG, "[%s] : enter\n", __func__);

	skb = skb_get(__skb);
	if (skb == NULL) {
		gf_debug(ERR_LOG, "[%s] : skb_get return NULL\n", __func__);
		return;
	}

	if (skb->len >= NLMSG_SPACE(0)) {
		nlh = nlmsg_hdr(skb);
		memcpy(str, NLMSG_DATA(nlh), sizeof(str));
		pid = nlh->nlmsg_pid;
		gf_debug(INFO_LOG, "[%s] : pid: %d, msg: %s\n", __func__, pid,
			 str);
	} else {
		gf_debug(ERR_LOG, "[%s] : not enough data length\n", __func__);
	}

	kfree_skb(skb);
}

static int gf_netlink_init(struct gf_device *gf_dev)
{
	struct netlink_kernel_cfg cfg;

	memset(&cfg, 0, sizeof(struct netlink_kernel_cfg));
	cfg.input = gf_netlink_recv;

	gf_dev->nl_sk = netlink_kernel_create(&init_net, GF_NETLINK_ROUTE,
					      &cfg);
	if (gf_dev->nl_sk == NULL) {
		gf_debug(ERR_LOG, "[%s] : netlink create failed\n", __func__);
		return -1;
	}

	gf_debug(INFO_LOG, "[%s] : netlink create success\n", __func__);
	return 0;
}

static int gf_netlink_destroy(struct gf_device *gf_dev)
{
	if (gf_dev->nl_sk != NULL) {
		netlink_kernel_release(gf_dev->nl_sk);
		gf_dev->nl_sk = NULL;
		return 0;
	}

	gf_debug(ERR_LOG, "[%s] : no netlink socket yet\n", __func__);
	return -1;
}

/* -------------------------------------------------------------------- */
/* early suspend callback and suspend/resume functions                  */
/* -------------------------------------------------------------------- */
static int gf_fb_notifier_callback(struct notifier_block *self,
				   unsigned long event, void *data)
{
	struct gf_device *gf_dev = NULL;
	struct fb_event *evdata = data;
	int *blank;

	if (!evdata || !evdata->data)
		return NOTIFY_OK;
	if (event != FB_EVENT_BLANK)
		return NOTIFY_OK;

	blank = (int *)evdata->data;
	gf_dev = container_of(self, struct gf_device, notifier);

	if (*blank == FB_BLANK_UNBLANK) {
		gf_debug(INFO_LOG, "[%s] : lcd on notify\n", __func__);
		gf_netlink_send(gf_dev, GF_NETLINK_SCREEN_ON);
	} else if (*blank == FB_BLANK_POWERDOWN) {
		gf_debug(INFO_LOG, "[%s] : lcd off notify\n", __func__);
		gf_netlink_send(gf_dev, GF_NETLINK_SCREEN_OFF);
	}

	return NOTIFY_OK;
}

/* -------------------------------------------------------------------- */
/* file operation functions                                             */
/* -------------------------------------------------------------------- */
static ssize_t gf_read(struct file *filp, char __user *buf, size_t count,
		       loff_t *f_pos)
{
	FUNC_EXIT();
	return 0;
}

static ssize_t gf_write(struct file *filp, const char __user *buf,
			size_t count, loff_t *f_pos)
{
	gf_debug(ERR_LOG, "%s: Not support write opertion in TEE mode\n",
		 __func__);
	return -EFAULT;
}

static irqreturn_t gf_irq(int irq, void *handle)
{
	struct gf_device *gf_dev = (struct gf_device *)handle;

	gf_netlink_send(gf_dev, GF_NETLINK_IRQ);
	gf_dev->sig_count++;
	return IRQ_HANDLED;
}

static long gf_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct gf_device *gf_dev = NULL;
	struct gf_key gf_key;
	gf_nav_event_t nav_event = GF_NAV_NONE;
	uint32_t nav_input = 0;
	uint32_t key_input = 0;
	int retval = 0;
	u8 buf = 0;
	u8 netlink_route = GF_NETLINK_ROUTE;
	struct gf_ioc_chip_info info;

	FUNC_ENTRY();
	if (_IOC_TYPE(cmd) != GF_IOC_MAGIC)
		return -EINVAL;

	if (_IOC_DIR(cmd) & _IOC_READ)
		retval = !access_ok((void __user *)arg, _IOC_SIZE(cmd));

	if (retval == 0 && (_IOC_DIR(cmd) & _IOC_WRITE))
		retval = !access_ok((void __user *)arg, _IOC_SIZE(cmd));

	if (retval)
		return -EINVAL;

	gf_dev = (struct gf_device *)filp->private_data;
	if (!gf_dev) {
		gf_debug(ERR_LOG, "%s: gf_dev IS NULL ======\n", __func__);
		return -EINVAL;
	}

	switch (cmd) {
	case GF_IOC_INIT:
		gf_debug(INFO_LOG, "%s: GF_IOC_INIT gf init======\n",
			 __func__);
		gf_debug(INFO_LOG, "%s: Linux Version %s\n", __func__,
			 GF_LINUX_VERSION);

		if (copy_to_user((void __user *)arg, (void *)&netlink_route,
				 sizeof(u8))) {
			retval = -EFAULT;
			break;
		}

		if (gf_dev->system_status) {
			gf_debug(INFO_LOG, "%s: system re-started======\n",
				 __func__);
			break;
		}

		retval = request_threaded_irq(gf_dev->irq, NULL, gf_irq,
					      IRQF_TRIGGER_RISING |
					      IRQF_ONESHOT, "goodix_fp_irq",
					      gf_dev);
		if (!retval) {
			gf_debug(INFO_LOG, "%s irq thread request success!\n",
				 __func__);
			irq_set_irq_wake(gf_dev->irq, 1);
			gf_dev->irq_count = 1;
			gf_disable_irq(gf_dev);
		} else {
			gf_debug(ERR_LOG,
				 "%s irq thread request failed, retval=%d\n",
				 __func__, retval);
		}

		/* register screen on/off callback */
		gf_dev->notifier.notifier_call = gf_fb_notifier_callback;
		retval = fb_register_client(&gf_dev->notifier);
		if (retval)
			printk("gf_fb_register_client fail.\n");
		else
			printk("gf_fb_register_client success.\n");

		gf_dev->sig_count = 0;
		gf_dev->system_status = 1;
		gf_debug(INFO_LOG, "%s: gf init finished======\n", __func__);
		break;

	case GF_IOC_CHIP_INFO:
		if (copy_from_user(&info, (struct gf_ioc_chip_info *)arg,
				   sizeof(struct gf_ioc_chip_info))) {
			retval = -EFAULT;
			break;
		}
		g_vendor_id = info.vendor_id;
		gf_debug(INFO_LOG, "%s: vendor_id 0x%x\n", __func__,
			 g_vendor_id);
		gf_debug(INFO_LOG, "%s: mode 0x%x\n", __func__, info.mode);
		gf_debug(INFO_LOG, "%s: operation 0x%x\n", __func__,
			 info.operation);
		break;

	case GF_IOC_EXIT:
		gf_debug(INFO_LOG, "%s: GF_IOC_EXIT ======\n", __func__);
		gf_disable_irq(gf_dev);
		if (gf_dev->irq) {
			free_irq(gf_dev->irq, gf_dev);
			gf_dev->irq_count = 0;
		}
		fb_unregister_client(&gf_dev->notifier);
		gf_dev->system_status = 0;
		gf_debug(INFO_LOG, "%s: gf exit finished ======\n", __func__);
		break;

	case GF_IOC_RESET:
		printk("%s: chip reset command\n", __func__);
		gf_hw_reset(gf_dev, 60);
		break;

	case GF_IOC_ENABLE_IRQ:
		gf_debug(INFO_LOG, "%s: GF_IOC_ENABLE_IRQ ======\n",
			 __func__);
		gf_enable_irq(gf_dev);
		break;

	case GF_IOC_DISABLE_IRQ:
		gf_debug(INFO_LOG, "%s: GF_IOC_DISABLE_IRQ ======\n",
			 __func__);
		gf_disable_irq(gf_dev);
		break;

	case GF_IOC_ENABLE_SPI_CLK:
		printk("%s: GF_IOC_ENABLE_SPI_CLK ======\n", __func__);
		break;

	case GF_IOC_DISABLE_SPI_CLK:
		printk("%s: GF_IOC_DISABLE_SPI_CLK ======\n", __func__);
		break;

	case GF_IOC_ENABLE_POWER:
		gf_debug(INFO_LOG, "%s: GF_IOC_ENABLE_POWER ======\n",
			 __func__);
		gf_hw_power_enable(gf_dev);
		break;

	case GF_IOC_DISABLE_POWER:
		gf_debug(INFO_LOG, "%s: GF_IOC_DISABLE_POWER ======\n",
			 __func__);
		gf_hw_power_disable(gf_dev);
		break;

	case GF_IOC_INPUT_KEY_EVENT:
		if (copy_from_user(&gf_key, (struct gf_key *)arg,
				   sizeof(struct gf_key))) {
			gf_debug(ERR_LOG,
				 "Failed to copy input key event from user to kernel\n");
			retval = -EFAULT;
			break;
		}
		if (gf_key.key == GF_KEY_HOME_DOUBLE_CLICK) {
			key_input = GF_KEY_INPUT_DOUBLE;
		} else if (gf_key.key == GF_KEY_POWER) {
			key_input = GF_KEY_INPUT_POWER;
		} else if (gf_key.key == GF_KEY_CAMERA) {
			key_input = GF_KEY_INPUT_CAMERA;
		} else if (gf_key.key == GF_KEY_HOME) {
			key_input = GF_KEY_INPUT_HOME;
		} else {
			key_input = gf_key.key;
		}
		gf_debug(ERR_LOG,
			 "%s: received key event[%d], key=%d, value=%d\n",
			 __func__, key_input, gf_key.key, gf_key.value);
		if (gf_key.key == GF_KEY_HOME_DOUBLE_CLICK ||
		    gf_key.key == GF_KEY_HOME) {
			input_report_key(gf_dev->input, key_input,
					 gf_key.value);
			input_sync(gf_dev->input);
		}
		if ((gf_key.key == GF_KEY_POWER ||
		     gf_key.key == GF_KEY_CAMERA) && gf_key.value == 1) {
			input_report_key(gf_dev->input, key_input, 1);
			input_sync(gf_dev->input);
			input_report_key(gf_dev->input, key_input, 0);
			input_sync(gf_dev->input);
		}
		break;

	case GF_IOC_NAV_EVENT:
		gf_debug(ERR_LOG, "nav event");
		if (copy_from_user(&nav_event, (gf_nav_event_t *)arg,
				   sizeof(gf_nav_event_t))) {
			gf_debug(ERR_LOG,
				 "Failed to copy nav event from user to kernel\n");
			retval = -EFAULT;
			break;
		}
		switch (nav_event) {
		case GF_NAV_FINGER_DOWN:
		case GF_NAV_FINGER_UP:
			break;
		case GF_NAV_DOWN:
			nav_input = GF_NAV_INPUT_DOWN;
			break;
		case GF_NAV_UP:
			nav_input = GF_NAV_INPUT_UP;
			break;
		case GF_NAV_LEFT:
			nav_input = GF_NAV_INPUT_LEFT;
			break;
		case GF_NAV_RIGHT:
			nav_input = GF_NAV_INPUT_RIGHT;
			break;
		case GF_NAV_CLICK:
			nav_input = GF_NAV_INPUT_CLICK;
			break;
		case GF_NAV_HEAVY:
			nav_input = GF_NAV_INPUT_HEAVY;
			break;
		case GF_NAV_LONG_PRESS:
			nav_input = GF_NAV_INPUT_LONG_PRESS;
			break;
		case GF_NAV_DOUBLE_CLICK:
			nav_input = GF_NAV_INPUT_DOUBLE_CLICK;
			break;
		default:
			gf_debug(INFO_LOG,
				 "%s: not support nav event nav_event: %d ======\n",
				 __func__, nav_event);
			break;
		}
		if (nav_event != GF_NAV_FINGER_DOWN &&
		    nav_event != GF_NAV_FINGER_UP) {
			input_report_key(gf_dev->input, nav_input, 1);
			input_sync(gf_dev->input);
			input_report_key(gf_dev->input, nav_input, 0);
			input_sync(gf_dev->input);
		}
		break;

	case GF_IOC_ENTER_SLEEP_MODE:
		gf_debug(INFO_LOG, "%s: GF_IOC_ENTER_SLEEP_MODE ======\n",
			 __func__);
		break;

	case GF_IOC_GET_FW_INFO:
		gf_debug(INFO_LOG, "%s: GF_IOC_GET_FW_INFO ======\n",
			 __func__);
		buf = gf_dev->need_update;
		gf_debug(DEBUG_LOG, "%s: firmware info 0x%x\n", __func__, buf);
		if (copy_to_user((void __user *)arg, (void *)&buf,
				 sizeof(u8))) {
			gf_debug(ERR_LOG,
				 "Failed to copy data to user\n");
			retval = -EFAULT;
		}
		break;

	case GF_IOC_REMOVE:
		gf_debug(INFO_LOG, "%s: GF_IOC_REMOVE ======\n", __func__);
		gf_netlink_destroy(gf_dev);
		mutex_lock(&gf_dev->release_lock);
		if (gf_dev->input == NULL) {
			mutex_unlock(&gf_dev->release_lock);
			break;
		}
		input_unregister_device(gf_dev->input);
		gf_dev->input = NULL;
		mutex_unlock(&gf_dev->release_lock);

		cdev_del(&gf_dev->cdev);
		sysfs_remove_group(&gf_dev->pdev->dev.kobj,
				   &gf_debug_attr_group);
		device_destroy(gf_dev->class, gf_dev->devno);
		list_del(&gf_dev->device_entry);
		unregister_chrdev_region(gf_dev->devno, 1);
		class_destroy(gf_dev->class);
		gf_hw_power_disable(gf_dev);
		platform_set_drvdata(gf_dev->pdev, NULL);
		mutex_destroy(&gf_dev->buf_lock);
		mutex_destroy(&gf_dev->release_lock);
		break;

	default:
		gf_debug(ERR_LOG, "gf doesn't support this command(%x)\n",
			 cmd);
		break;
	}

	pr_err("%s: cmd=0x%x ret=%d\n", __func__, cmd, retval);
	FUNC_EXIT();
	return retval;
}

#ifdef CONFIG_COMPAT
static long gf_compat_ioctl(struct file *filp, unsigned int cmd,
			    unsigned long arg)
{
	int retval = 0;

	FUNC_ENTRY();
	retval = filp->f_op->unlocked_ioctl(filp, cmd, arg);
	FUNC_EXIT();
	return retval;
}
#endif

static unsigned int gf_poll(struct file *filp, struct poll_table_struct *wait)
{
	gf_debug(ERR_LOG, "Not support poll opertion in TEE version\n");
	return -EFAULT;
}

/* -------------------------------------------------------------------- */
/* devfs                                                                */
/* -------------------------------------------------------------------- */
static ssize_t gf_debug_show(struct device *dev,
			     struct device_attribute *attr, char *buf)
{
	return sprintf(buf, "vendor id 0x%x\n", g_vendor_id);
}

static ssize_t gf_debug_store(struct device *dev,
			      struct device_attribute *attr, const char *buf,
			      size_t count)
{
	struct gf_device *gf_dev = dev_get_drvdata(dev);
	int retval = 0;

	if (!gf_dev)
		return -ENODEV;

	if (!strncmp(buf, "-10", 3)) {
		gf_debug(INFO_LOG,
			 "%s: parameter is -10, gf init start===============\n",
			 __func__);
		retval = request_threaded_irq(gf_dev->irq, NULL, gf_irq,
					      IRQF_TRIGGER_RISING |
					      IRQF_ONESHOT,
					      dev_name(&gf_dev->pdev->dev),
					      gf_dev);
		if (!retval) {
			gf_debug(INFO_LOG, "%s irq thread request success!\n",
				 __func__);
			irq_set_irq_wake(gf_dev->irq, 1);
			gf_dev->irq_count = 1;
			gf_disable_irq(gf_dev);
		} else {
			gf_debug(ERR_LOG,
				 "%s irq thread request failed, retval=%d\n",
				 __func__, retval);
		}
		gf_dev->notifier.notifier_call = gf_fb_notifier_callback;
		fb_register_client(&gf_dev->notifier);
		gf_dev->sig_count = 0;
		gf_debug(INFO_LOG, "%s: gf init finished======\n", __func__);
	} else if (!strncmp(buf, "-11", 3)) {
		gf_debug(INFO_LOG,
			 "%s: parameter is -11, enable irq===============\n",
			 __func__);
		gf_enable_irq(gf_dev);
	} else if (!strncmp(buf, "-12", 3)) {
		gf_debug(INFO_LOG,
			 "%s: parameter is -12, GPIO test===============\n",
			 __func__);
		gf_hw_reset(gf_dev, 0);
	} else {
		gf_debug(ERR_LOG, "%s: wrong parameter!===============\n",
			 __func__);
	}

	return count;
}

/* -------------------------------------------------------------------- */
/* device function                                                      */
/* -------------------------------------------------------------------- */
static int gf_open(struct inode *inode, struct file *filp)
{
	struct gf_device *gf_dev = NULL;
	int status = -ENXIO;

	FUNC_ENTRY();
	mutex_lock(&device_list_lock);
	list_for_each_entry(gf_dev, &device_list, device_entry) {
		if (gf_dev->devno == inode->i_rdev) {
			gf_debug(INFO_LOG, "%s, Found\n", __func__);
			status = 0;
			break;
		}
	}
	mutex_unlock(&device_list_lock);

	if (status == 0) {
		filp->private_data = gf_dev;
		nonseekable_open(inode, filp);
		gf_debug(INFO_LOG, "%s, Success to open device. irq = %d\n",
			 __func__, gf_dev->irq);
	} else {
		gf_debug(ERR_LOG, "%s, No device for minor %d\n", __func__,
			 iminor(inode));
	}
	pr_err("%s: status=%d\n", __func__, status);
	FUNC_EXIT();
	return status;
}

static int gf_release(struct inode *inode, struct file *filp)
{
	struct gf_device *gf_dev = filp->private_data;

	FUNC_ENTRY();
	if (gf_dev->irq)
		gf_disable_irq(gf_dev);
	gf_dev->need_update = 0;
	FUNC_EXIT();
	return 0;
}

static const struct file_operations gf_fops = {
	.owner = THIS_MODULE,
	.write = gf_write,
	.read = gf_read,
	.unlocked_ioctl = gf_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = gf_compat_ioctl,
#endif
	.open = gf_open,
	.release = gf_release,
	.poll = gf_poll,
};

static int gf_probe(struct platform_device *pdev)
{
	struct gf_device *gf_dev = NULL;
	int status = -EINVAL;

	FUNC_ENTRY();
	printk("gf_probe enter.\n");

	gf_dev = kzalloc(sizeof(struct gf_device), GFP_KERNEL);
	if (!gf_dev) {
		status = -ENOMEM;
		goto err;
	}

	spin_lock_init(&gf_dev->spi_lock);
	mutex_init(&gf_dev->buf_lock);
	mutex_init(&gf_dev->release_lock);
	INIT_LIST_HEAD(&gf_dev->device_entry);

	gf_dev->device_count = 0;
	gf_dev->probe_finish = 0;
	gf_dev->system_status = 0;
	gf_dev->need_update = 0;
	gf_dev->fb_black = 0;
	gf_dev->pdev = pdev;

	status = gf_get_gpio_dts_info(gf_dev);
	if (status)
		goto err_buf;

	gf_hw_power_enable(gf_dev);
	mdelay(1);

	goodix_fp_exist = true;

	gf_dev->class = class_create(THIS_MODULE, GF_CLASS_NAME);
	if (IS_ERR(gf_dev->class)) {
		gf_debug(ERR_LOG, "%s, Failed to create class.\n", __func__);
		status = PTR_ERR(gf_dev->class);
		goto err_class;
	}

	if (GF_DEV_MAJOR > 0) {
		gf_dev->devno = MKDEV(GF_DEV_MAJOR, gf_dev->device_count++);
		status = register_chrdev_region(gf_dev->devno, 1,
						GF_DEV_NAME);
	} else {
		status = alloc_chrdev_region(&gf_dev->devno,
					     gf_dev->device_count++, 1,
					     GF_DEV_NAME);
	}
	if (status < 0) {
		gf_debug(ERR_LOG, "%s, Failed to alloc devno.\n", __func__);
		goto err_devno;
	}

	gf_dev->device = device_create(gf_dev->class, &pdev->dev,
				       gf_dev->devno, gf_dev, GF_DEV_NAME);
	if (IS_ERR(gf_dev->device)) {
		gf_debug(ERR_LOG, "%s, Failed to create device.\n", __func__);
		status = PTR_ERR(gf_dev->device);
		goto err_device;
	}
	mutex_lock(&device_list_lock);
	list_add(&gf_dev->device_entry, &device_list);
	mutex_unlock(&device_list_lock);

	status = sysfs_create_group(&pdev->dev.kobj, &gf_debug_attr_group);
	if (status) {
		gf_debug(ERR_LOG, "%s, Failed to create sysfs file.\n",
			 __func__);
		goto err_sysfs;
	}

	cdev_init(&gf_dev->cdev, &gf_fops);
	gf_dev->cdev.owner = THIS_MODULE;
	status = cdev_add(&gf_dev->cdev, gf_dev->devno, 1);
	if (status) {
		gf_debug(ERR_LOG, "%s, Failed to add cdev.\n", __func__);
		goto err_cdev;
	}

	gf_dev->input = input_allocate_device();
	if (gf_dev->input == NULL) {
		gf_debug(ERR_LOG, "%s, Failed to allocate input device.\n",
			 __func__);
		status = -ENOMEM;
		goto err_input;
	}

	__set_bit(EV_KEY, gf_dev->input->evbit);
	__set_bit(GF_KEY_INPUT_HOME, gf_dev->input->keybit);
	__set_bit(GF_KEY_INPUT_DOUBLE, gf_dev->input->keybit);
	__set_bit(GF_KEY_INPUT_MENU, gf_dev->input->keybit);
	__set_bit(GF_KEY_INPUT_BACK, gf_dev->input->keybit);
	__set_bit(GF_KEY_INPUT_POWER, gf_dev->input->keybit);
	__set_bit(GF_NAV_INPUT_UP, gf_dev->input->keybit);
	__set_bit(GF_NAV_INPUT_DOWN, gf_dev->input->keybit);
	__set_bit(GF_NAV_INPUT_RIGHT, gf_dev->input->keybit);
	__set_bit(GF_NAV_INPUT_LEFT, gf_dev->input->keybit);
	__set_bit(GF_KEY_INPUT_CAMERA, gf_dev->input->keybit);
	__set_bit(GF_NAV_INPUT_CLICK, gf_dev->input->keybit);
	__set_bit(GF_NAV_INPUT_DOUBLE_CLICK, gf_dev->input->keybit);
	__set_bit(GF_NAV_INPUT_LONG_PRESS, gf_dev->input->keybit);
	__set_bit(GF_NAV_INPUT_HEAVY, gf_dev->input->keybit);

	gf_dev->input->name = GF_INPUT_NAME;
	gf_dev->input->id.vendor = 0x0666;
	gf_dev->input->id.product = 0x0888;
	if (input_register_device(gf_dev->input)) {
		gf_debug(ERR_LOG, "%s, Failed to register input device.\n",
			 __func__);
		status = -ENODEV;
		goto err_input_2;
	}

	status = gf_netlink_init(gf_dev);
	if (status == -1) {
		mutex_lock(&gf_dev->release_lock);
		input_unregister_device(gf_dev->input);
		gf_dev->input = NULL;
		mutex_unlock(&gf_dev->release_lock);
		status = -ENOMEM;
		goto err_input;
	}

	platform_set_drvdata(pdev, gf_dev);

	gf_dev->probe_finish = 1;
	gf_dev->is_sleep_mode = 0;
	gf_debug(INFO_LOG, "%s probe finished\n", __func__);
	gf_debug(ERR_LOG, "[gf][goodix_test] %s, probe success\n", __func__);
	FUNC_EXIT();
	return 0;

err_input_2:
	mutex_lock(&gf_dev->release_lock);
	input_free_device(gf_dev->input);
	gf_dev->input = NULL;
	mutex_unlock(&gf_dev->release_lock);
err_input:
	cdev_del(&gf_dev->cdev);
err_cdev:
	sysfs_remove_group(&pdev->dev.kobj, &gf_debug_attr_group);
err_sysfs:
	device_destroy(gf_dev->class, gf_dev->devno);
	mutex_lock(&device_list_lock);
	list_del(&gf_dev->device_entry);
	mutex_unlock(&device_list_lock);
err_device:
	unregister_chrdev_region(gf_dev->devno, 1);
err_devno:
	class_destroy(gf_dev->class);
err_class:
	gf_hw_power_disable(gf_dev);
	gf_free_gpios(gf_dev);
err_buf:
	mutex_destroy(&gf_dev->buf_lock);
	mutex_destroy(&gf_dev->release_lock);
	kfree(gf_dev);
err:
	gf_debug(ERR_LOG, "[gf][goodix_test] %s, probe fail\n", __func__);
	FUNC_EXIT();
	return status;
}

static int gf_remove(struct platform_device *pdev)
{
	struct gf_device *gf_dev = platform_get_drvdata(pdev);

	FUNC_ENTRY();
	if (!gf_dev) {
		pr_err("%s: no drvdata, already removed by HAL\n", __func__);
		return 0;
	}

	if (gf_dev->irq) {
		free_irq(gf_dev->irq, gf_dev);
		gf_dev->irq_count = 0;
		gf_dev->irq = 0;
	}
	fb_unregister_client(&gf_dev->notifier);

	mutex_lock(&gf_dev->release_lock);
	if (gf_dev->input) {
		input_unregister_device(gf_dev->input);
		gf_dev->input = NULL;
	}
	mutex_unlock(&gf_dev->release_lock);

	gf_netlink_destroy(gf_dev);
	if (gf_dev->class) {
		cdev_del(&gf_dev->cdev);
		sysfs_remove_group(&pdev->dev.kobj, &gf_debug_attr_group);
		device_destroy(gf_dev->class, gf_dev->devno);
		unregister_chrdev_region(gf_dev->devno, 1);
		class_destroy(gf_dev->class);
	}
	mutex_lock(&device_list_lock);
	list_del(&gf_dev->device_entry);
	mutex_unlock(&device_list_lock);

	gf_hw_power_disable(gf_dev);
	gf_free_gpios(gf_dev);
	platform_set_drvdata(pdev, NULL);
	mutex_destroy(&gf_dev->buf_lock);
	mutex_destroy(&gf_dev->release_lock);
	kfree(gf_dev);
	FUNC_EXIT();
	return 0;
}

static struct platform_driver gf_platform_driver = {
	.driver = {
		.name = GF_DEV_NAME,
		.owner = THIS_MODULE,
		.of_match_table = gf_of_match,
	},
	.probe = gf_probe,
	.remove = gf_remove,
};

static int __init gf_init(void)
{
	int status;

	g_debug_level = DEBUG_LOG;
	FUNC_ENTRY();
	pr_err("%s %d\n", __func__, __LINE__);

	status = platform_driver_register(&gf_platform_driver);
	if (status < 0) {
		gf_debug(ERR_LOG, "%s, Failed to register platform driver.\n",
			 __func__);
		return -EINVAL;
	}

	FUNC_EXIT();
	return 0;
}

late_initcall(gf_init);

static void __exit gf_exit(void)
{
	FUNC_ENTRY();
	platform_driver_unregister(&gf_platform_driver);
	FUNC_EXIT();
}

module_exit(gf_exit);

MODULE_AUTHOR("goodix");
MODULE_DESCRIPTION
    ("Goodix Fingerprint chip GF316M/GF318M/GF3118M/GF518M/GF5118M/GF516M/GF816M/GF3208/GF5206/GF5216/GF5208 fingerprint driver");
MODULE_LICENSE("GPL");
