/* SPDX-License-Identifier: MIT */
#ifndef RTDEV_H
#define RTDEV_H

#include <linux/types.h>
#include <linux/printk.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/sched/task.h>
#include <linux/mm.h>
#include <linux/pid.h>
#include <linux/miscdevice.h>
#include <linux/delay.h>
#include <linux/workqueue.h>
#include <asm/ptrace.h>

#include "rtdev_abi.h"

#define RTDEV_NAME "rtdev"
#define RTDEV_CHUNK 4096
#define RTDEV_COPY_MAX (64u * 1024u * 1024u)
#define RTDEV_MAX_TASKS 64
#define RTDEV_STEALTH_DELAY_MS 300

/* Symbols that are NOT exported on this 4.19 build. All of them are resolved
 * once through kallsyms_lookup_name (exported on 4.19), so the .ko imports
 * none of them and modpost never leaves a dangling U entry for them.
 * init_mm is here only because pgd_offset_k() expands to &init_mm; the
 * page-table walk below uses pgd_offset(mm, addr) with this value instead.
 */
struct rtdev_ksyms {
	unsigned long sys_call_table;
	unsigned long init_mm;
	unsigned long modules;
	unsigned long module_mutex;
	unsigned long tainted_mask;
	unsigned long dmesg_restrict;
	unsigned long kptr_restrict;
	unsigned long last_unloaded_module;
	unsigned long do_syslog;
	unsigned long tasklist_lock;
	unsigned long init_task;
};
extern struct rtdev_ksyms rtdev_ks;
extern struct mutex rtdev_cmd_mutex;
extern const char *rtdev_node_name;

typedef void (*rtdev_syscall_fn)(const struct pt_regs *regs);
extern rtdev_syscall_fn rtdev_orig_ioctl;

int  rtdev_page_set_writable(unsigned long addr, bool writable);
long rtdev_dispatch_regs(const struct pt_regs *regs);
long rtdev_dispatch(unsigned int cmd, unsigned long arg);
extern long rtdev_entry(const struct pt_regs *regs);

/* mem */
struct task_struct *rtdev_task_get(s32 pid);
void rtdev_task_put(struct task_struct *t);
long rtdev_cmd_copy(bool write, bool safe, unsigned long uarg);
long rtdev_cmd_base(unsigned long uarg);
long rtdev_cmd_getpid(void);

/* stealth */
bool rtdev_stealth_on(void);
int  rtdev_stealth_enable(void);
int  rtdev_stealth_disable(void);

/* proc */
long rtdev_cmd_hide(void);
long rtdev_cmd_recover(void);
void rtdev_proc_exit(void);

/* touch */
long rtdev_cmd_touch_init(unsigned long uarg);
long rtdev_cmd_touch_event(unsigned long uarg);
long rtdev_cmd_touch_destroy(void);
void rtdev_touch_exit(void);

/* stub.c */
long rtdev_cmd_hook_status(unsigned long uarg);
long rtdev_cmd_tracking(unsigned long uarg);

#define RTDEV_LOG(fmt, ...)                                                  \
	do { if (!rtdev_stealth_on()) pr_info(fmt, ##__VA_ARGS__); } while (0)
#define RTDEV_WARN(fmt, ...)                                                 \
	do { if (!rtdev_stealth_on()) pr_warn(fmt, ##__VA_ARGS__); } while (0)
#define RTDEV_ERR(fmt, ...)                                                  \
	do { if (!rtdev_stealth_on()) pr_err(fmt, ##__VA_ARGS__); } while (0)

#endif /* RTDEV_H */
