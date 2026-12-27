/* SPDX-License-Identifier: MIT
 * Only 601..632 reach C; everything else tail-branches to the real
 * sys_ioctl with x0..x7 untouched, so no return address stays in module text.
 */
#include <linux/linkage.h>

#define RTDEV_CMD_LO 601
#define RTDEV_CMD_HI 632

	.text
ENTRY(rtdev_entry)
	ldr	x1, [x0, #8]
	sub	x1, x1, #RTDEV_CMD_LO
	cmp	x1, #(RTDEV_CMD_HI - RTDEV_CMD_LO)
	b.hi	1f
	b	rtdev_dispatch_regs
1:
	adrp	x16, rtdev_orig_ioctl
	ldr	x16, [x16, #:lo12:rtdev_orig_ioctl]
	br	x16
ENDPROC(rtdev_entry)
