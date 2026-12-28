/* SPDX-License-Identifier: MIT
 * Transport, device node, sys_call_table data hook, lifecycle.
 * Imports nothing unexported: sys_call_table and init_mm come from
 * rtdev_ks (kallsyms at init time).
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/random.h>
#include <linux/atomic.h>
#include <linux/jiffies.h>
#include <linux/kallsyms.h>
#include <linux/compat.h>
#include <asm/syscall.h>
#include <asm/unistd.h>
#include <asm/pgtable.h>
#include <asm/tlbflush.h>

#include "rtdev.h"

struct rtdev_ksyms rtdev_ks;
struct mutex rtdev_cmd_mutex;
const char *rtdev_node_name;
rtdev_syscall_fn rtdev_orig_ioctl;

static char rtdev_node_buf[8];
static char rtdev_param_node[8];
static bool rtdev_installed;
static atomic_t rtdev_active = ATOMIC_INIT(0);
static struct miscdevice rtdev_misc;
static struct delayed_work rtdev_stealth_work;

static u64 rtdev_saved_entry;
static bool rtdev_saved_is_pmd;
static unsigned long rtdev_saved_addr;
static bool rtdev_saved_valid;

/* Resolved at init; never imported. */
static inline rtdev_syscall_fn *rtdev_sct(void)
{
	return (rtdev_syscall_fn *)rtdev_ks.sys_call_table;
}

static inline struct mm_struct *rtdev_init_mm(void)
{
	return (struct mm_struct *)rtdev_ks.init_mm;
}

/* ---- sys_call_table slot protection ------------------------------- */
int rtdev_page_set_writable(unsigned long addr, bool writable)
{
	pgd_t *pgd; p4d_t *p4d; pud_t *pud; pmd_t *pmd;

	/* pgd_offset(mm, addr) instead of pgd_offset_k(addr): the latter
	 * expands to &init_mm and would leave an unexported U import. */
	pgd = pgd_offset(rtdev_init_mm(), addr);
	if (pgd_none(*pgd) || pgd_bad(*pgd)) return -EFAULT;
	p4d = p4d_offset(pgd, addr);
	if (p4d_none(*p4d) || p4d_bad(*p4d)) return -EFAULT;
	pud = pud_offset(p4d, addr);
	if (pud_none(*pud)) return -EFAULT;
	pmd = pmd_offset(pud, addr);
	if (pmd_none(*pmd)) return -EFAULT;

	if (pmd_sect(*pmd)) {
		pmd_t p = READ_ONCE(*pmd);
		if (writable) {
			if (!rtdev_saved_valid || rtdev_saved_addr != addr) {
				rtdev_saved_entry = pmd_val(p);
				rtdev_saved_is_pmd = true;
				rtdev_saved_addr = addr;
				rtdev_saved_valid = true;
			}
			p = pmd_mkwrite(p);
		} else if (rtdev_saved_valid && rtdev_saved_is_pmd &&
			   rtdev_saved_addr == addr) {
			p = __pmd(rtdev_saved_entry);
		} else {
			p = pmd_wrprotect(p);
		}
		set_pmd(pmd, p);
	} else {
		pte_t *pte; pte_t p;
		pte = pte_offset_kernel(pmd, addr);
		if (pte_none(*pte) || !pte_present(*pte)) return -EFAULT;
		p = READ_ONCE(*pte);
		if (writable) {
			if (!rtdev_saved_valid || rtdev_saved_addr != addr) {
				rtdev_saved_entry = pte_val(p);
				rtdev_saved_is_pmd = false;
				rtdev_saved_addr = addr;
				rtdev_saved_valid = true;
			}
			p = pte_mkwrite(p);
		} else if (rtdev_saved_valid && !rtdev_saved_is_pmd &&
			   rtdev_saved_addr == addr) {
			p = __pte(rtdev_saved_entry);
		} else {
			p = pte_wrprotect(p);
		}
		set_pte(pte, p);
	}
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 2, 0)
	__flush_tlb_kernel_pgtable(addr);
#else
	flush_tlb_kernel_page(addr);
#endif
	return 0;
}

static int rtdev_install_hook(void)
{
	unsigned long slot = (unsigned long)&rtdev_sct()[__NR_ioctl];
	int ret;

	rtdev_orig_ioctl = READ_ONCE(rtdev_sct()[__NR_ioctl]);
	if (!rtdev_orig_ioctl) return -EINVAL;

	ret = rtdev_page_set_writable(slot, true);
	if (ret) return ret;

	WRITE_ONCE(*(rtdev_syscall_fn *)slot, rtdev_entry);

	if (rtdev_page_set_writable(slot, false))
		RTDEV_ERR(RTDEV_NAME ": .rodata left writable\n");
	rtdev_installed = true;
	return 0;
}

static void rtdev_uninstall_hook(void)
{
	unsigned long slot = (unsigned long)&rtdev_sct()[__NR_ioctl];

	if (!rtdev_installed) return;
	if (rtdev_page_set_writable(slot, true) == 0) {
		WRITE_ONCE(*(rtdev_syscall_fn *)slot, rtdev_orig_ioctl);
		rtdev_page_set_writable(slot, false);
	}
	rtdev_installed = false;
}

/* ---- dispatch ----------------------------------------------------- */
long rtdev_dispatch(unsigned int cmd, unsigned long arg)
{
	switch (cmd) {
	case OP_CMD_READ:        return rtdev_cmd_copy(false, false, arg);
	case OP_CMD_WRITE:       return rtdev_cmd_copy(true,  false, arg);
	case OP_CMD_READ_SAFE:   return rtdev_cmd_copy(false, true,  arg);
	case OP_CMD_WRITE_SAFE:  return rtdev_cmd_copy(true,  true,  arg);
	case OP_CMD_BASE:        return rtdev_cmd_base(arg);
	case OP_CMD_GETPID:      return rtdev_cmd_getpid();
	case OP_CMD_HIDE_PROCESS:    return rtdev_cmd_hide();
	case OP_CMD_RECOVER_PROCESS: return rtdev_cmd_recover();
	case OP_CMD_UN_HOOK:
		rtdev_touch_exit();
		rtdev_uninstall_hook();
		return 0;
	case OP_CMD_TOUCH_INIT:    return rtdev_cmd_touch_init(arg);
	case OP_CMD_TOUCH_EVENT:   return rtdev_cmd_touch_event(arg);
	case OP_CMD_TOUCH_DESTROY: return rtdev_cmd_touch_destroy();
	case OP_CMD_HOOK_STATUS:   return rtdev_cmd_hook_status(arg);
	case OP_CMD_UPDATE_TRACKING:
	case OP_CMD_BRK_UPDATE_TRACKING: return rtdev_cmd_tracking(arg);
	case OP_CMD_BYPASS:        return rtdev_stealth_enable();
	case OP_CMD_STEALTH_OFF:   return rtdev_stealth_disable();
	/* no-op stubs: HWBP 609..613, BRK 622..626, gyro 608, inline hook 615..619 */
	default:
		if (cmd >= 601 && cmd <= 632) return 0;
		return -ENOSYS;
	}
}

long rtdev_dispatch_regs(const struct pt_regs *regs)
{
	long ret;
	atomic_inc(&rtdev_active);
	mutex_lock(&rtdev_cmd_mutex);
	ret = rtdev_dispatch((unsigned int)regs->regs[1], (unsigned long)regs->regs[2]);
	mutex_unlock(&rtdev_cmd_mutex);
	atomic_dec(&rtdev_active);
	return ret;
}

static long rtdev_fop_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	(void)f;
	return rtdev_dispatch(cmd, arg);
}

static const struct file_operations rtdev_fops = {
	.owner          = THIS_MODULE,
	.unlocked_ioctl = rtdev_fop_ioctl,
	.compat_ioctl   = rtdev_fop_ioctl,
};

static void rtdev_stealth_work_fn(struct work_struct *w)
{
	(void)w;
	rtdev_stealth_enable();
}

/* ---- init / exit -------------------------------------------------- */
static void rtdev_pick_node_name(void)
{
	static const char cs[] = "abcdefghijklmnopqrstuvwxyz0123456789";
	u8 r[6];
	int i;

	if (strlen(rtdev_param_node) == 6) {
		memcpy(rtdev_node_buf, rtdev_param_node, 6);
		rtdev_node_buf[6] = '\0';
		rtdev_node_name = rtdev_node_buf;
		return;
	}
	get_random_bytes(r, sizeof(r));
	for (i = 0; i < 6; i++)
		rtdev_node_buf[i] = cs[r[i] % (sizeof(cs) - 1)];
	rtdev_node_buf[6] = '\0';
	rtdev_node_name = rtdev_node_buf;
}

static void rtdev_resolve_ksyms(void)
{
	rtdev_ks.sys_call_table       = kallsyms_lookup_name("sys_call_table");
	rtdev_ks.init_mm              = kallsyms_lookup_name("init_mm");
	rtdev_ks.modules              = kallsyms_lookup_name("modules");
	rtdev_ks.module_mutex         = kallsyms_lookup_name("module_mutex");
	rtdev_ks.tainted_mask         = kallsyms_lookup_name("tainted_mask");
	rtdev_ks.dmesg_restrict       = kallsyms_lookup_name("dmesg_restrict");
	rtdev_ks.kptr_restrict        = kallsyms_lookup_name("kptr_restrict");
	rtdev_ks.last_unloaded_module = kallsyms_lookup_name("last_unloaded_module");
	rtdev_ks.do_syslog            = kallsyms_lookup_name("do_syslog");
	rtdev_ks.tasklist_lock        = kallsyms_lookup_name("tasklist_lock");
	rtdev_ks.init_task            = kallsyms_lookup_name("init_task");
}

static int __init rtdev_init(void)
{
	int ret;

	RTDEV_ABI_CHECKS();
	BUILD_BUG_ON(OP_CMD_BYPASS != 631);
	BUILD_BUG_ON(OP_CMD_STEALTH_OFF != 632);

	mutex_init(&rtdev_cmd_mutex);
	rtdev_resolve_ksyms();

	if (!rtdev_ks.sys_call_table || !rtdev_ks.init_mm ||
	    !rtdev_ks.modules || !rtdev_ks.module_mutex ||
	    !rtdev_ks.tainted_mask || !rtdev_ks.dmesg_restrict ||
	    !rtdev_ks.kptr_restrict || !rtdev_ks.last_unloaded_module ||
	    !rtdev_ks.do_syslog || !rtdev_ks.tasklist_lock ||
	    !rtdev_ks.init_task) {
		pr_err(RTDEV_NAME ": unresolved kernel symbols\n");
		return -ENOENT;
	}

	rtdev_pick_node_name();

	rtdev_misc.minor = MISC_DYNAMIC_MINOR;
	rtdev_misc.name  = rtdev_node_name;
	rtdev_misc.fops  = &rtdev_fops;
	rtdev_misc.mode  = 0600;
	ret = misc_register(&rtdev_misc);
	if (ret) {
		pr_err(RTDEV_NAME ": misc_register: %d\n", ret);
		return ret;
	}

	ret = rtdev_install_hook();
	if (ret) {
		pr_err(RTDEV_NAME ": cannot hook sys_ioctl: %d\n", ret);
		misc_deregister(&rtdev_misc);
		return ret;
	}

	INIT_DELAYED_WORK(&rtdev_stealth_work, rtdev_stealth_work_fn);
	schedule_delayed_work(&rtdev_stealth_work,
			      msecs_to_jiffies(RTDEV_STEALTH_DELAY_MS));

	RTDEV_LOG(RTDEV_NAME ": ready, node /dev/%s\n", rtdev_node_name);
	return 0;
}

static void __exit rtdev_exit(void)
{
	unsigned long deadline = jiffies + msecs_to_jiffies(30000);

	cancel_delayed_work_sync(&rtdev_stealth_work);

	rtdev_uninstall_hook();
	synchronize_sched();
	msleep(100);
	while (atomic_read(&rtdev_active) && time_before(jiffies, deadline))
		msleep(20);
	synchronize_sched();

	rtdev_stealth_disable();
	rtdev_touch_exit();
	rtdev_proc_exit();
	misc_deregister(&rtdev_misc);
	RTDEV_LOG(RTDEV_NAME ": unloaded\n");
}

module_init(rtdev_init);
module_exit(rtdev_exit);

module_param_string(rtdev_node, rtdev_param_node, sizeof(rtdev_param_node), 0444);
MODULE_PARM_DESC(rtdev_node, "6-char [a-z0-9] device node name");

MODULE_LICENSE("Dual MIT/GPL");
MODULE_DESCRIPTION("RT-Dev 601..632 ioctl ABI, hook-free memory path");
MODULE_VERSION("1.0.0");
