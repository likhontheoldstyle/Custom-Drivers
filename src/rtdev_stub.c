/* SPDX-License-Identifier: MIT
 * HWBP (609..613), BRK (622..626), gyro (608) and inline hook (615..619)
 * are deliberate no-op stubs: return 0 so clients never see an error and
 * never trip a ban on a half-implemented path.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/uaccess.h>
#include <linux/string.h>

#include "rtdev.h"

long rtdev_cmd_hook_status(unsigned long uarg)
{
	HOOK_STATUS st;

	if (!uarg) return 0;
	memset(&st, 0, sizeof(st));
	copy_to_user((void __user *)uarg, &st, sizeof(st));
	return 0;
}

long rtdev_cmd_tracking(unsigned long uarg)
{
	TRACKING_DATA td;

	if (!uarg) return 0;
	if (copy_from_user(&td, (void __user *)uarg, sizeof(td))) return -EFAULT;
	return 0;
}
