/*
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 * SPDX-License-Identifier: GPL-2.0-only with Linux-syscall-note
 */

#ifndef UVLT_IOCTL_H
#define UVLT_IOCTL_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define UVLT_NAME_MAX_SIZE 64
#define UVLT_VOLTAGES_MAX_SIZE 32

/*
 * struct uvlt_info - ioctl parameter for UVLT_IOCTL_GET_REGULATOR_INFO.
 * @id: Identifier for the voltage domain (domain_id)
 * @name: Null-terminated ASCII string describing the voltage domain name.
 * @min_uV: lowest voltage level that the domain supports (in uV).
 * @max_uV: highest voltage level that the domain supports (in uV).
 * @step_uV: step size between two successive voltage levels (in uV).
 * @voltages_count: Number of fixed voltages
 * @voltages: fixed voltage values
 *
 * if (return == 0) {
 *   if (voltages_count > 0)
 *     supported voltage levels are determined by discrete values in voltages
 *     min_uV and max_uV are set to minimum and maximum of the voltages array
 *   else
       supported voltage levels are determined by min_uV, max_uV and step_uV
 * } else {
 *   no voltage info is available
 * }
 */
struct uvlt_info {
	__u32 id; /* IN: */
	char name[UVLT_NAME_MAX_SIZE]; /* OUT: */
	__u32 min_uV; /* OUT: */
	__u32 max_uV; /* OUT: */
	__u32 step_uV; /* OUT: */
	__u32 voltages_count; /* OUT: */
	__u32 voltages[UVLT_VOLTAGES_MAX_SIZE]; /* OUT: */
};

/*
 * struct uvlt_state - ioctl parameter for UVLT_IOCTL_GET_REGULATOR_STATE and
 *   UVLT_IOCTL_SET_REGULATOR_STATE.
 * @id: Identifier for the voltage domain (domain_id)
 * @state: Voltage regulator state, UVLT_REGULATOR_STATE_DISABLED or _ENABLED.
 */
struct uvlt_state {
	__u32 id; /* IN: */
#define UVLT_REGULATOR_STATE_DISABLED 0
#define UVLT_REGULATOR_STATE_ENABLED 1
	__u32 state; /* IN: or OUT: */
};

/*
 * struct uvlt_voltage - ioctl parameter for UVLT_IOCTL_GET_REGULATOR_VOLTAGE
 *   and UVLT_IOCTL_SET_REGULATOR_VOLTAGE.
 * @id: Identifier for the voltage domain (domain_id)
 * @uV: Voltage level (in uV).
 */
struct uvlt_voltage {
	__u32 id; /* IN: */
	__u32 uV; /* IN: or OUT: */
};

#define UVLTIO 'V'
#define UVLT_IOCTL_GET_REGULATORS_COUNT _IOR(UVLTIO, 0x00, __u32)
#define UVLT_IOCTL_GET_REGULATOR_INFO _IOWR(UVLTIO, 0x01, struct uvlt_info)
#define UVLT_IOCTL_GET_REGULATOR_STATE _IOWR(UVLTIO, 0x02, struct uvlt_state)
#define UVLT_IOCTL_SET_REGULATOR_STATE _IOW(UVLTIO, 0x03, struct uvlt_state)
#define UVLT_IOCTL_GET_REGULATOR_VOLTAGE \
	_IOWR(UVLTIO, 0x04, struct uvlt_voltage)
#define UVLT_IOCTL_SET_REGULATOR_VOLTAGE _IOW(UVLTIO, 0x05, struct uvlt_voltage)

#endif /* UVLT_IOCTL_H */
