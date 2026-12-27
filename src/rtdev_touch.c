/* SPDX-License-Identifier: MIT
 * 628..630 — multi-touch injection into the real panel input device.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/uaccess.h>
#include <linux/device.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/string.h>

#include "rtdev.h"

static struct input_dev *rtdev_touch_dev;
static s32 rtdev_touch_max_x, rtdev_touch_max_y;
static DEFINE_MUTEX(rtdev_touch_lock);

static bool rtdev_is_touch_name(const char *n)
{
	static const char *needles[] = {
		"touch", "ts", "synaptics", "goodix", "focal", "novatek",
		"ft5", "ft6", "gt9", "nt3", "ili", "himax", "tddi",
	};
	int i;

	if (!n) return false;
	for (i = 0; i < ARRAY_SIZE(needles); i++)
		if (strstr(n, needles[i])) return true;
	return false;
}

struct rtdev_pick { struct input_dev *best; int score; };

static int rtdev_pick_cb(struct device *dev, void *data)
{
	struct input_dev *idev = to_input_dev(dev);
	struct rtdev_pick *p = data;
	int score = 0;

	if (!idev) return 0;
	if (!test_bit(EV_ABS, idev->evbit)) return 0;
	if (!test_bit(ABS_MT_POSITION_X, idev->absbit) ||
	    !test_bit(ABS_MT_POSITION_Y, idev->absbit)) return 0;

	score = 1;
	if (test_bit(ABS_MT_SLOT, idev->absbit)) score += 2;
	if (test_bit(EV_KEY, idev->evbit) && test_bit(BTN_TOUCH, idev->keybit))
		score += 2;
	if (rtdev_is_touch_name(idev->name)) score += 10;

	if (score > p->score) {
		input_put_device(p->best);
		p->best = input_get_device(idev);
		p->score = score;
	}
	return 0;
}

static void rtdev_touch_drop(void)
{
	input_put_device(rtdev_touch_dev);
	rtdev_touch_dev = NULL;
}

static u32 rtdev_scale(u32 v, s32 in_max, s32 dev_max)
{
	u64 r;
	if (in_max <= 0 || dev_max <= 0) return v;
	r = (u64)v * (u64)dev_max;
	do_div(r, (u64)in_max);
	return (u32)r;
}

long rtdev_cmd_touch_init(unsigned long uarg)
{
	struct touch_init ti;
	struct rtdev_pick pick = { NULL, 0 };

	if (!uarg) return -EINVAL;
	if (copy_from_user(&ti, (void __user *)uarg, sizeof(ti))) return -EFAULT;

	mutex_lock(&rtdev_touch_lock);
	rtdev_touch_drop();
	class_for_each_device(&input_class, NULL, &pick, rtdev_pick_cb);
	if (!pick.best) {
		mutex_unlock(&rtdev_touch_lock);
		return -ENODEV;
	}
	rtdev_touch_dev = pick.best;
	rtdev_touch_max_x = ti.max_x;
	rtdev_touch_max_y = ti.max_y;
	mutex_unlock(&rtdev_touch_lock);
	return 0;
}

long rtdev_cmd_touch_event(unsigned long uarg)
{
	struct touch_event ev;
	struct input_dev *dev;
	u32 x, y;
	int slot;

	if (!uarg) return -EINVAL;
	if (copy_from_user(&ev, (void __user *)uarg, sizeof(ev))) return -EFAULT;
	if (ev.command < TOUCH_DOWN || ev.command > TOUCH_UP) return -EINVAL;
	if (!ev.slot_mask || (ev.slot_mask & ~RTDEV_TOUCH_MASK)) return -EINVAL;

	mutex_lock(&rtdev_touch_lock);
	dev = rtdev_touch_dev;
	if (!dev) { mutex_unlock(&rtdev_touch_lock); return -ENODEV; }

	x = rtdev_scale(ev.x, rtdev_touch_max_x,
			dev->absinfo[ABS_MT_POSITION_X].maximum);
	y = rtdev_scale(ev.y, rtdev_touch_max_y,
			dev->absinfo[ABS_MT_POSITION_Y].maximum);

	for (slot = 0; slot < RTDEV_TOUCH_SLOTS; slot++) {
		if (!(ev.slot_mask & (1u << slot))) continue;
		input_event(dev, EV_ABS, ABS_MT_SLOT, slot);
		if (ev.command == TOUCH_UP) {
			input_event(dev, EV_ABS, ABS_MT_TRACKING_ID, -1);
			continue;
		}
		if (ev.command == TOUCH_DOWN)
			input_event(dev, EV_ABS, ABS_MT_TRACKING_ID, slot + 1);
		input_event(dev, EV_ABS, ABS_MT_POSITION_X, x);
		input_event(dev, EV_ABS, ABS_MT_POSITION_Y, y);
		if (test_bit(ABS_MT_PRESSURE, dev->absbit))
			input_event(dev, EV_ABS, ABS_MT_PRESSURE,
				    dev->absinfo[ABS_MT_PRESSURE].maximum);
		if (test_bit(ABS_MT_TOUCH_MAJOR, dev->absbit))
			input_event(dev, EV_ABS, ABS_MT_TOUCH_MAJOR, 1);
	}
	input_event(dev, EV_SYN, SYN_REPORT, 0);
	mutex_unlock(&rtdev_touch_lock);
	return 0;
}

long rtdev_cmd_touch_destroy(void)
{
	mutex_lock(&rtdev_touch_lock);
	rtdev_touch_drop();
	mutex_unlock(&rtdev_touch_lock);
	return 0;
}

void rtdev_touch_exit(void)
{
	mutex_lock(&rtdev_touch_lock);
	rtdev_touch_drop();
	mutex_unlock(&rtdev_touch_lock);
}
