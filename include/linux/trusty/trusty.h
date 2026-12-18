/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_TRUSTY_CALL_H
#define _LINUX_TRUSTY_CALL_H

#include <linux/arm-smccc.h>
#include <linux/device.h>
#include <linux/types.h>

/* The display drivers use Trusty fast calls without the Trusty device state. */
static inline s32 trusty_fast_call32(struct device *dev, u32 smcnr,
				u32 a0, u32 a1, u32 a2)
{
	struct arm_smccc_res res;

	arm_smccc_smc(smcnr, a0, a1, a2, 0, 0, 0, 0, &res);
	return (s32)res.a0;
}

#endif
