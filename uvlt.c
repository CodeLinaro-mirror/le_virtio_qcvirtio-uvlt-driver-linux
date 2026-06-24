/*
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 *
 * Copyright 2007, 2008 Wolfson Microelectronics PLC.
 * Copyright 2008 SlimLogic Ltd.
 *
 * Author: Liam Girdwood <lrg@slimlogic.co.uk>
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <linux/version.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/fs.h>
#include <linux/of.h>
#include <linux/miscdevice.h>
#include <linux/uaccess.h>
#include <linux/string.h>

#include <uapi/linux/uvlt_ioctl.h>

#define UVLT_MAX_REGULATORS 64

struct uvlt_dt_info {
	unsigned int min_uV;
	unsigned int max_uV;
};

struct uvlt_voltage_info {
	unsigned int voltages_count;
	unsigned int voltages[UVLT_VOLTAGES_MAX_SIZE];
};

struct uvlt_regulator {
	const char *name;
	struct regulator *reg;
	struct uvlt_dt_info dt_info;
	struct uvlt_voltage_info voltage_info;
	u32 state;
};

struct uvlt_device {
	struct mutex lock;
	unsigned int regulators_count;
	struct miscdevice miscdev;
	struct uvlt_regulator regulators[UVLT_MAX_REGULATORS];
};

static long uvlt_ioctl_get_regulators_count(struct uvlt_device *uvlt_dev,
					    unsigned int __user *arg)
{
	if (copy_to_user(arg, &uvlt_dev->regulators_count, sizeof(*arg)))
		return -EFAULT;

	return 0;
}

static long uvlt_get_min_max_voltage(struct platform_device *pdev,
				     struct uvlt_regulator *uvlt_reg)
{
	int i, ret;
	int voltages = regulator_count_voltages(uvlt_reg->reg);

	dev_dbg(&pdev->dev, "%s(): voltages = %d\n", __func__, voltages);

	if (voltages <= 0) {
		/* Success. 0 or -EINVAL is not a problem here */
		return 0;
	}

	if (voltages > UVLT_VOLTAGES_MAX_SIZE) {
		/*
		 * Observed with a 2 voltage controller able to provide
		 * 1.8V and 5.0V 3.2E6 steps. Most probably this is a problem
		 * with the step size being set to 1 microvolt in the used
		 * voltage controller. The step size there should be set to
		 * 5.0E6 - 1.8E6 = 3.2E6 so that we have 1 step between the
		 * voltages which can be provided.
		 */
		dev_warn(&pdev->dev, "Too many voltages (%d > limit %u)\n",
			 voltages, UVLT_VOLTAGES_MAX_SIZE);
		/* Success. Should become an error return in the future */
		return 0;
	}

	for (i = 0; i < voltages; i++) {
		ret = regulator_list_voltage(uvlt_reg->reg, i);

		if (ret < 0) {
			dev_err(&pdev->dev, "regulator_list_voltage() < 0\n");
			/* Success. May become an error return in the future */
			return 0;
		}

		uvlt_reg->voltage_info.voltages[i] = ret;
	}

	uvlt_reg->voltage_info.voltages_count = voltages;
	return 0; /* Success */
}

static long uvlt_ioctl_get_regulator_info(struct uvlt_device *uvlt_dev,
					  struct uvlt_info __user *arg)
{
	struct uvlt_regulator *regulator;
	struct uvlt_info info;
	unsigned int id;

	if (copy_from_user(&info, arg, sizeof(info)))
		return -EFAULT;

	if (info.id >= uvlt_dev->regulators_count)
		return -EINVAL;

	id = info.id;

	memset(&info, 0, sizeof(info));
	info.id = id;

	regulator = &uvlt_dev->regulators[info.id];
	strscpy(info.name, regulator->name, sizeof(info.name));

	if (regulator->voltage_info.voltages_count > 0) {
		info.voltages_count = regulator->voltage_info.voltages_count;
		memcpy(info.voltages, regulator->voltage_info.voltages,
		       sizeof(info.voltages));
	} else if ((regulator->dt_info.min_uV != 0) &&
		   (regulator->dt_info.max_uV != 0)) {
		info.min_uV = regulator->dt_info.min_uV;
		info.max_uV = regulator->dt_info.max_uV;

		if (info.min_uV != info.max_uV)
			info.step_uV = 1;
	}

	if (copy_to_user(arg, &info, sizeof(info)))
		return -EFAULT;

	return 0;
}

static long uvlt_ioctl_get_regulator_state(struct uvlt_device *uvlt_dev,
					   struct uvlt_state __user *arg)
{
	struct uvlt_state state;

	if (copy_from_user(&state, arg, sizeof(state)))
		return -EFAULT;

	if (state.id >= uvlt_dev->regulators_count)
		return -EINVAL;

	state.state = uvlt_dev->regulators[state.id].state;

	if (copy_to_user(arg, &state, sizeof(state)))
		return -EFAULT;

	return 0;
}

static long uvlt_ioctl_set_regulator_state(struct uvlt_device *uvlt_dev,
					   struct uvlt_state __user *arg)
{
	struct uvlt_regulator *uvlt_reg;
	struct uvlt_state new_state;
	int ret = 0;

	if (copy_from_user(&new_state, arg, sizeof(new_state)))
		return -EFAULT;

	if (new_state.id >= uvlt_dev->regulators_count)
		return -EINVAL;

	uvlt_reg = &uvlt_dev->regulators[new_state.id];
	if (uvlt_reg->state == UVLT_REGULATOR_STATE_DISABLED) {
		if (new_state.state == UVLT_REGULATOR_STATE_DISABLED) {
			pr_info("Regulator %u already disabled.\n",
				new_state.id);
		} else {
			ret = regulator_enable(uvlt_reg->reg);
			if (!ret) {
				uvlt_reg->state = UVLT_REGULATOR_STATE_ENABLED;
			} else {
				pr_err("Regulator %u enable err %d\n",
				       new_state.id, ret);
			}
		}
	} else {
		if (new_state.state == UVLT_REGULATOR_STATE_DISABLED) {
			ret = regulator_disable(uvlt_reg->reg);
			if (!ret) {
				uvlt_reg->state = UVLT_REGULATOR_STATE_DISABLED;
			} else {
				pr_err("Regulator %u disable err %d\n",
				       new_state.id, ret);
			}
		} else {
			pr_info("Regulator %u already enabled.\n",
				new_state.id);
		}
	}

	return ret;
}

static long uvlt_ioctl_get_regulator_voltage(struct uvlt_device *uvlt_dev,
					     struct uvlt_voltage __user *arg)
{
	struct uvlt_voltage voltage;
	int ret;

	if (copy_from_user(&voltage, arg, sizeof(voltage)))
		return -EFAULT;

	if (voltage.id >= uvlt_dev->regulators_count)
		return -EINVAL;

	ret = regulator_get_voltage(uvlt_dev->regulators[voltage.id].reg);

	if (ret < 0)
		return ret;

	voltage.uV = ret;

	if (copy_to_user(arg, &voltage, sizeof(voltage)))
		return -EFAULT;

	return 0;
}

static long uvlt_ioctl_set_regulator_voltage(struct uvlt_device *uvlt_dev,
					     struct uvlt_voltage __user *arg)
{
	struct uvlt_regulator *regulator;
	struct uvlt_voltage voltage;
	int min_uV, max_uV;

	if (copy_from_user(&voltage, arg, sizeof(voltage)))
		return -EFAULT;

	if (voltage.id >= uvlt_dev->regulators_count)
		return -EINVAL;

	regulator = &uvlt_dev->regulators[voltage.id];
	min_uV = (int)voltage.uV;
	max_uV = (int)voltage.uV;

	if (regulator->voltage_info.voltages_count > 0) {
		max_uV = regulator->voltage_info.voltages
				 [regulator->voltage_info.voltages_count - 1];
	} else if (regulator->dt_info.max_uV != 0) {
		max_uV = regulator->dt_info.max_uV;
	}

	return regulator_set_voltage(regulator->reg, min_uV, max_uV);
}

static long uvlt_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct miscdevice *uvlt_miscdev = file->private_data;
	struct platform_device *pdev =
		container_of(uvlt_miscdev->parent, struct platform_device, dev);
	struct uvlt_device *uvlt_dev = platform_get_drvdata(pdev);
	long ret = -EINVAL;

	mutex_lock(&uvlt_dev->lock);
	switch (cmd) {
	case UVLT_IOCTL_GET_REGULATORS_COUNT:
		ret = uvlt_ioctl_get_regulators_count(uvlt_dev,
						      (__u32 __user *)arg);
		break;
	case UVLT_IOCTL_GET_REGULATOR_INFO:
		ret = uvlt_ioctl_get_regulator_info(
			uvlt_dev, (struct uvlt_info __user *)arg);
		break;
	case UVLT_IOCTL_GET_REGULATOR_STATE:
		ret = uvlt_ioctl_get_regulator_state(
			uvlt_dev, (struct uvlt_state __user *)arg);
		break;
	case UVLT_IOCTL_SET_REGULATOR_STATE:
		ret = uvlt_ioctl_set_regulator_state(
			uvlt_dev, (struct uvlt_state __user *)arg);
		break;
	case UVLT_IOCTL_GET_REGULATOR_VOLTAGE:
		ret = uvlt_ioctl_get_regulator_voltage(
			uvlt_dev, (struct uvlt_voltage __user *)arg);
		break;
	case UVLT_IOCTL_SET_REGULATOR_VOLTAGE:
		ret = uvlt_ioctl_set_regulator_voltage(
			uvlt_dev, (struct uvlt_voltage __user *)arg);
		break;
	default:
		break;
	}
	mutex_unlock(&uvlt_dev->lock);

	return ret;
}

/*
 * of_get_child_regulator - get a child regulator device node
 * based on supply name
 * @parent: Parent device node
 * @prop_name: Combination regulator supply name and "-supply"
 *
 * Traverse all child nodes.
 * Extract the child regulator device node corresponding to the supply name.
 * returns the device node corresponding to the regulator if found, else
 * returns NULL.
 */
static struct device_node *of_get_child_regulator(struct device_node *parent,
						  const char *prop_name)
{
	struct device_node *regnode = NULL;
	struct device_node *child = NULL;

	for_each_child_of_node(parent, child) {
		regnode = of_parse_phandle(child, prop_name, 0);

		if (!regnode) {
			regnode = of_get_child_regulator(child, prop_name);
			if (regnode)
				goto err_node_put;
		} else {
			goto err_node_put;
		}
	}

	return NULL;

err_node_put:
	of_node_put(child);
	return regnode;
}

/*
 * of_get_regulator - get a regulator device node based on supply name
 * @dev:  Device pointer for the consumer (of regulator) device
 * @supply: regulator supply name
 *
 * Extract the regulator device node corresponding to the supply name.
 * returns the device node corresponding to the regulator if found, else
 * returns NULL.
 */
static struct device_node *of_get_regulator(struct device *dev,
					    const char *supply)
{
	struct device_node *regnode = NULL;
	char prop_name[32]; /* 32 is max size of property name */

	dev_dbg(dev, "Looking up %s-supply from device tree\n", supply);

	snprintf(prop_name, 32, "%s-supply", supply);
	regnode = of_parse_phandle(dev->of_node, prop_name, 0);

	if (!regnode) {
		regnode = of_get_child_regulator(dev->of_node, prop_name);
		if (regnode)
			return regnode;

		dev_dbg(dev, "Looking up %s property in node %pOF failed\n",
			prop_name, dev->of_node);
		return NULL;
	}

	return regnode;
}

/*
 * uvlt_parse_regulator_dt - Parse device tree for regulator information
 * @dev:   regulator consumer device with configured regulators
 * @index: index of the regulator
 * @info:  uvlt_info structure to store regulator information
 */
static int uvlt_parse_regulator_dt(struct device *dev, int index,
				   struct uvlt_dt_info *info)
{
	struct device_node *consumer_node = dev->of_node;
	struct device_node *regulator_node;
	const char *name;
	u32 pval;
	int rc;

	rc = of_property_read_string_index(consumer_node, "regulator-names",
					   index, &name);
	if (rc) {
		dev_err(dev,
			"Could not get name from regulator-names at index %d, code = %d\n",
			index, rc);
		return -1;
	}

	regulator_node = of_get_regulator(dev, name);
	if (!regulator_node) {
		dev_err(dev, "Could not get regulator node for %s\n", name);
		return -1;
	}

	if (!of_property_read_u32(regulator_node, "regulator-min-microvolt",
				  &pval)) {
		info->min_uV = pval;
	} else {
		dev_warn(dev, "Could not read regulator-min-microvolt.\n");
	}

	if (!of_property_read_u32(regulator_node, "regulator-max-microvolt",
				  &pval)) {
		info->max_uV = pval;
	} else {
		dev_warn(dev, "Could not read regulator-max-microvolt.\n");
	}

	return 0;
}

// clang-format off
static const struct file_operations uvlt_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = uvlt_ioctl
};
// clang-format on

static int __init uvlt_probe(struct platform_device *pdev)
{
	int ret = 0;
	struct uvlt_device *uvlt_dev;
	struct device_node *of_node = pdev->dev.of_node;
	struct property *property;
	int num_regulator_names, i;

	/* parse device tree for regulator-names */
	property = of_find_property(of_node, "regulator-names", NULL);
	if (!property) {
		dev_err(&pdev->dev, "%s has no 'regulator-names' property.\n",
			of_node->name);
		return -EINVAL;
	}

	num_regulator_names =
		of_property_count_strings(of_node, "regulator-names");
	if (num_regulator_names < 0) {
		dev_err(&pdev->dev,
			"No valid strings in regulator-names (%d)\n",
			num_regulator_names);
	}

	uvlt_dev = devm_kzalloc(&pdev->dev, sizeof(*uvlt_dev), GFP_KERNEL);
	if (!uvlt_dev) {
		dev_err(&pdev->dev, "Memory allocation error.\n");
		return -ENOMEM;
	}

	mutex_init(&uvlt_dev->lock);

	platform_set_drvdata(pdev, uvlt_dev);

	if (num_regulator_names > UVLT_MAX_REGULATORS)
		num_regulator_names = UVLT_MAX_REGULATORS;

	if (num_regulator_names == 0) {
		dev_info(&pdev->dev, "No voltage regulators configured.\n");
	} else {
		dev_info(&pdev->dev, "Registering voltage regulators :\n");

		for (i = 0; i < num_regulator_names; i++) {
			struct uvlt_regulator *uvlt_reg;
			int rc;

			uvlt_reg = &uvlt_dev->regulators[i];

			/* get regulator name from device tree */
			rc = of_property_read_string_index(
				of_node, "regulator-names", i, &uvlt_reg->name);

			if (rc) {
				dev_err(&pdev->dev,
					"Could not obtain name of regulator controller at index %d.\n",
					i);
				return rc;
			}

			/* obtain voltage info from device tree node */
			if (uvlt_parse_regulator_dt(&pdev->dev, i,
						    &uvlt_reg->dt_info)) {
				dev_err(&pdev->dev,
					"Could not obtain regulator voltages from DT at index %d.\n",
					i);
				return -EINVAL;
			}

			uvlt_reg->reg =
				devm_regulator_get(&pdev->dev, uvlt_reg->name);

			if (IS_ERR(uvlt_reg->reg)) {
				dev_err(&pdev->dev,
					"Could not get regulator controller [%s] with index %d.\n",
					uvlt_reg->name, i);
				return PTR_ERR(uvlt_reg->reg);
			}

			/* obtain voltage info from regulator API */
			if (uvlt_get_min_max_voltage(pdev, uvlt_reg))
				return -EINVAL; /* Already traced */

			dev_info(&pdev->dev, "regulator[%d] = %s\n", i,
				 uvlt_reg->name);
		}
	}

	uvlt_dev->regulators_count = num_regulator_names;
	uvlt_dev->miscdev.minor = MISC_DYNAMIC_MINOR;
	uvlt_dev->miscdev.name = "uvlt";
	uvlt_dev->miscdev.fops = &uvlt_fops;
	uvlt_dev->miscdev.parent = &pdev->dev;
	ret = misc_register(&uvlt_dev->miscdev);
	if (ret) {
		dev_err(uvlt_dev->miscdev.this_device,
			"failed to register misc device %d\n", ret);
		return ret;
	}

	dev_info(&pdev->dev, "registered '%s' %d:%d\n", uvlt_dev->miscdev.name,
		 MISC_MAJOR, uvlt_dev->miscdev.minor);

	return ret;
}

#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 11, 0)
static int __exit uvlt_remove(struct platform_device *pdev)
#else
static void uvlt_remove(struct platform_device *pdev)
#endif
{
	struct uvlt_device *uvlt_dev = platform_get_drvdata(pdev);
	unsigned int i;

	for (i = 0; i < uvlt_dev->regulators_count; i++)
		devm_regulator_put(uvlt_dev->regulators[i].reg);

	dev_info(&pdev->dev, "removing");
	misc_deregister(&uvlt_dev->miscdev);
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 11, 0)
	return 0;
#endif
}

// clang-format off
static const struct of_device_id uvlt_dt_match[] = {
	{ .compatible = "coqos,uvlt" },
	{ .compatible = "opsy,uvlt" },
	{}
};
// clang-format on

static struct platform_driver uvlt_driver = {
	.driver = {
		.name = "uvlt",
		.of_match_table = uvlt_dt_match,
	},
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 11, 0)
	.remove = __exit_p(uvlt_remove),
#else
	.remove = uvlt_remove,
#endif
};

module_platform_driver_probe(uvlt_driver, uvlt_probe);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Voltage controller access driver");
