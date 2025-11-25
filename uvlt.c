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

struct uvlt_regulator {
	struct regulator *reg;
	struct uvlt_info info;
	bool disable_before_remove;
};

struct uvlt_device {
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

static long uvlt_get_regulator_voltages(struct regulator *reg,
					struct uvlt_info *info)
{
	int voltages = regulator_count_voltages(reg);
	int i, ret;
	unsigned int max_uV = 0;
	unsigned int min_uV = UINT_MAX;

	if (voltages <= 0)
		return -1;

	if (voltages > UVLT_VOLTAGES_MAX_SIZE) {
		voltages = UVLT_VOLTAGES_MAX_SIZE;
	}

	for (i = 0; i < voltages; i++) {
		ret = regulator_list_voltage(reg, i);
		if (ret < 0) {
			// regulator_list_voltage() fails for some regulators.
			// as a workaround, report current voltage as min/max
			ret = regulator_get_voltage(reg);
			if (ret >= 0) {
				info->min_uV = ret;
				info->max_uV = ret;
				info->step_uV = 0;
				info->voltages_count = 0;
				return 0;
			}
			return ret;
		}

		if (ret > max_uV)
			max_uV = ret;

		if (ret < min_uV)
			min_uV = ret;

		info->voltages[i] = ret;
	}

	info->min_uV = min_uV;
	info->max_uV = max_uV;
	info->step_uV = regulator_get_linear_step(reg);
	info->voltages_count = voltages;

	return 0;
}

static long uvlt_ioctl_get_regulator_info(struct uvlt_device *uvlt_dev,
					  struct uvlt_info __user *arg)
{
	struct uvlt_regulator *regulator;
	struct uvlt_info info;

	if (copy_from_user(&info, arg, sizeof(info)))
		return -EFAULT;

	if (info.id >= uvlt_dev->regulators_count)
		return -EINVAL;

	regulator = &uvlt_dev->regulators[info.id];

	strscpy_pad(info.name, regulator->info.name, sizeof(info.name));

	if (uvlt_get_regulator_voltages(regulator->reg, &info)) {
		// Return min max values retrived from device tree as fallback
		info.min_uV = regulator->info.min_uV;
		info.max_uV = regulator->info.max_uV;
		info.step_uV = regulator->info.step_uV;
	}

	if (copy_to_user(arg, &info, sizeof(info)))
		return -EFAULT;

	return 0;
}

static long uvlt_ioctl_get_regulator_state(struct uvlt_device *uvlt_dev,
					   struct uvlt_state __user *arg)
{
	struct uvlt_state state;
	int ret;

	if (copy_from_user(&state, arg, sizeof(state)))
		return -EFAULT;

	if (state.id >= uvlt_dev->regulators_count)
		return -EINVAL;

	ret = regulator_is_enabled(uvlt_dev->regulators[state.id].reg);

	if (ret == 1)
		state.state = UVLT_REGULATOR_STATE_ENABLED;
	else if (ret == 0)
		state.state = UVLT_REGULATOR_STATE_DISABLED;
	else
		return -EINVAL;

	if (copy_to_user(arg, &state, sizeof(state)))
		return -EFAULT;

	return 0;
}

static long uvlt_set_regulator_state(struct uvlt_device *uvlt_dev,
				     struct uvlt_state *state)
{
	struct device *dev = uvlt_dev->miscdev.this_device;
	struct uvlt_regulator *regulator;
	int ret;

	regulator = &uvlt_dev->regulators[state->id];

	ret = regulator_is_enabled(regulator->reg);

	if (ret < 0)
		return -EINVAL;

	if (ret == 0) {
		if (state->state == UVLT_REGULATOR_STATE_DISABLED) {
			dev_info(dev, "Regulator %u already disabled.\n",
				 state->id);
		} else {
			ret = regulator_enable(regulator->reg);
			regulator->disable_before_remove = true;
		}
	} else {
		if (state->state == UVLT_REGULATOR_STATE_DISABLED) {
			ret = regulator_disable(regulator->reg);
			regulator->disable_before_remove = false;
		} else {
			dev_info(dev, "Regulator %u already enabled.\n",
				 state->id);
			ret = 0;
		}
	}

	return ret;
}

static long uvlt_ioctl_set_regulator_state(struct uvlt_device *uvlt_dev,
					   struct uvlt_state __user *arg)
{
	struct uvlt_state state;

	if (copy_from_user(&state, arg, sizeof(state)))
		return -EFAULT;

	if (state.id >= uvlt_dev->regulators_count)
		return -EINVAL;

	return uvlt_set_regulator_state(uvlt_dev, &state);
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
					     struct uvlt_voltage *__user arg)
{
	struct uvlt_voltage voltage;

	if (copy_from_user(&voltage, arg, sizeof(voltage)))
		return -EFAULT;

	if (voltage.id >= uvlt_dev->regulators_count)
		return -EINVAL;

	return regulator_set_voltage(uvlt_dev->regulators[voltage.id].reg,
				     voltage.uV, voltage.uV);
}

static long uvlt_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct miscdevice *uvlt_miscdev = file->private_data;
	struct platform_device *pdev =
		container_of(uvlt_miscdev->parent, struct platform_device, dev);
	struct uvlt_device *uvlt_dev = platform_get_drvdata(pdev);

	switch (cmd) {
	case UVLT_IOCTL_GET_REGULATORS_COUNT:
		return uvlt_ioctl_get_regulators_count(uvlt_dev,
						       (__u32 __user *)arg);
	case UVLT_IOCTL_GET_REGULATOR_INFO:
		return uvlt_ioctl_get_regulator_info(
			uvlt_dev, (struct uvlt_info __user *)arg);
	case UVLT_IOCTL_GET_REGULATOR_STATE:
		return uvlt_ioctl_get_regulator_state(
			uvlt_dev, (struct uvlt_state __user *)arg);
	case UVLT_IOCTL_SET_REGULATOR_STATE:
		return uvlt_ioctl_set_regulator_state(
			uvlt_dev, (struct uvlt_state __user *)arg);
	case UVLT_IOCTL_GET_REGULATOR_VOLTAGE:
		return uvlt_ioctl_get_regulator_voltage(
			uvlt_dev, (struct uvlt_voltage __user *)arg);
	case UVLT_IOCTL_SET_REGULATOR_VOLTAGE:
		return uvlt_ioctl_set_regulator_voltage(
			uvlt_dev, (struct uvlt_voltage __user *)arg);
	default:
		break;
	}

	return -EINVAL;
}

/**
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

/**
 * of_get_regulator - get a regulator device node based on supply name
 * @dev:	Device pointer for the consumer (of regulator) device
 * @supply:	regulator supply name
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

/**
* uvlt_parse_regulator_dt - Parse device tree for regulator information
* @dev: 	regulator consumer device with configured regulators
* @index:	index of the regulator
* @info:	uvlt_info structure to store regulator information
*/
static int uvlt_parse_regulator_dt(struct device *dev, int index,
				   struct uvlt_info *info)
{
	struct device_node *consumer_node = dev->of_node;
	struct device_node *regulator_node;
	const char *name;
	u32 pval;

	of_property_read_string_index(consumer_node, "regulator-names", index,
				      &name);

	if (IS_ERR(name)) {
		dev_err(dev,
			"Could not obtain name of regulator controller at index %d.\n",
			index);
		return -1;
	}

	strncpy(info->name, name, sizeof(info->name) - 1);

	regulator_node = of_get_regulator(dev, info->name);
	if (!regulator_node) {
		dev_err(dev, "Could not get regulator node for %s\n",
			info->name);
		return -1;
	}

	if (!of_property_read_u32(regulator_node, "regulator-min-microvolt",
				  &pval)) {
		info->min_uV = pval;
	}

	if (!of_property_read_u32(regulator_node, "regulator-max-microvolt",
				  &pval)) {
		info->max_uV = pval;
	}
	return 0;
}

static const struct file_operations uvlt_fops = { .owner = THIS_MODULE,
						  .unlocked_ioctl =
							  uvlt_ioctl };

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

	uvlt_dev = devm_kzalloc(&pdev->dev, sizeof(*uvlt_dev), GFP_KERNEL);
	if (!uvlt_dev)
		return -ENOMEM;

	platform_set_drvdata(pdev, uvlt_dev);

	if (num_regulator_names > UVLT_MAX_REGULATORS)
		num_regulator_names = UVLT_MAX_REGULATORS;

	if (num_regulator_names == 0) {
		dev_info(&pdev->dev, "No voltage regulators configured.\n");
	} else {
		dev_info(&pdev->dev, "Registering voltage regulators :\n");

		for (i = 0; i < num_regulator_names; i++) {
			struct uvlt_regulator *regulator;

			regulator = &uvlt_dev->regulators[i];

			ret = uvlt_parse_regulator_dt(&pdev->dev, i,
						      &regulator->info);
			if (ret) {
				dev_err(&pdev->dev,
					"Could not parse regulator at index %d.\n",
					i);
				return ret;
			}

			regulator->disable_before_remove = false;

			/* try to get regulator */
			regulator->reg =
				regulator_get(&pdev->dev, regulator->info.name);

			if (IS_ERR(regulator->reg)) {
				dev_err(&pdev->dev,
					"Could not get regulator controller [%s] with index %d.\n",
					regulator->info.name, i);
				return PTR_ERR(regulator->reg);
			}

			regulator->info.step_uV =
				regulator_get_linear_step(regulator->reg);

			dev_info(&pdev->dev, "regulator[%d] = %s\n", i,
				 regulator->info.name);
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
static void __exit uvlt_remove(struct platform_device *pdev)
#endif
{
	struct uvlt_device *uvlt_dev = platform_get_drvdata(pdev);
	struct uvlt_state state;

	dev_info(&pdev->dev, "removing");

	misc_deregister(&uvlt_dev->miscdev);

	state.state = UVLT_REGULATOR_STATE_DISABLED;
	for (state.id = 0; state.id < uvlt_dev->regulators_count; state.id++) {
		struct uvlt_regulator *regulator;

		regulator = &uvlt_dev->regulators[state.id];
		if (regulator->disable_before_remove)
			uvlt_set_regulator_state(uvlt_dev, &state);
		regulator_put(regulator->reg);
	}

#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 11, 0)
	return 0;
#endif
}

static const struct of_device_id uvlt_dt_match[] = {
	{ .compatible = "coqos,uvlt" },
	{ .compatible = "opsy,uvlt" },
	{}
};

static struct platform_driver uvlt_driver = {
	.driver = {
		.name = "uvlt",
		.of_match_table = uvlt_dt_match,
	},
	.remove = __exit_p(uvlt_remove),
};

module_platform_driver_probe(uvlt_driver, uvlt_probe);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Qualcomm Innovation Center, Inc.");
MODULE_DESCRIPTION("Voltage controller access driver");
