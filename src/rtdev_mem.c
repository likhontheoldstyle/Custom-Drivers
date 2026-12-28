/* SPDX-License-Identifier: MIT
 * Memory path: get_task_mm + access_process_vm. No text hooks involved.
 */
#include <linux/version.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/mm.h>
#include <linux/sched.h>
#include <linux/sched/mm.h>
#include <linux/pid.h>
#include <linux/string.h>
#include <linux/dcache.h>
#include <linux/fs.h>

#include "rtdev.h"

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 8, 0) && !defined(RTDEV_FORCE_MMAP_SEM)
#define RTDEV_MM_RLOCK(mm)   down_read(&(mm)->mmap_lock)
#define RTDEV_MM_RUNLOCK(mm) up_read(&(mm)->mmap_lock)
#else
#define RTDEV_MM_RLOCK(mm)   down_read(&(mm)->mmap_sem)
#define RTDEV_MM_RUNLOCK(mm) up_read(&(mm)->mmap_sem)
#endif

struct task_struct *rtdev_task_get(s32 pid)
{
	struct pid *p;
	struct task_struct *t;

	if (pid <= 0) return NULL;
	p = find_get_pid(pid);
	if (!p) return NULL;
	t = get_pid_task(p, PIDTYPE_PID);
	put_pid(p);
	return t;
}

void rtdev_task_put(struct task_struct *t)
{
	if (t) put_task_struct(t);
}

long rtdev_cmd_copy(bool write, bool safe, unsigned long uarg)
{
	COPY_MEMORY cm;
	struct task_struct *task;
	void *kbuf;
	u64 done = 0;
	long ret = 0;
	void __user *ubuf;
	unsigned int flags;

	if (!uarg) return -EINVAL;
	if (copy_from_user(&cm, (void __user *)uarg, sizeof(cm))) return -EFAULT;
	if (!cm.addr || !cm.buffer || !cm.size) return -EINVAL;
	if (cm.size > RTDEV_COPY_MAX) return -EINVAL;

	task = rtdev_task_get(cm.pid);
	if (!task) return -ESRCH;

	kbuf = kmalloc(RTDEV_CHUNK, GFP_KERNEL);
	if (!kbuf) { rtdev_task_put(task); return -ENOMEM; }

	ubuf = (void __user *)cm.buffer;
	flags = write ? (FOLL_WRITE | FOLL_FORCE) : 0;

	while (done < cm.size) {
		int chunk = min_t(u64, cm.size - done, RTDEV_CHUNK);
		int n;

		if (write) {
			if (copy_from_user(kbuf, ubuf + done, chunk)) {
				ret = -EFAULT;
				break;
			}
		}
		n = access_process_vm(task, (unsigned long)(cm.addr + done),
				      kbuf, chunk, flags);
		if (n > 0 && !write && copy_to_user(ubuf + done, kbuf, n)) {
			ret = -EFAULT;
			break;
		}
		if (n <= 0) {
			if (!safe) ret = -EFAULT;
			break;
		}
		done += n;
		if (n < chunk) break;
	}

	kfree(kbuf);
	rtdev_task_put(task);

	if (ret) return ret;
	if (!safe && done != cm.size) return -EFAULT;
	return 0;
}

static bool rtdev_name_match(const char *d, const char *want, const char *base)
{
	if (base && base[0] && !strcmp(d, base)) return true;
	return !strcmp(d, want);
}

long rtdev_cmd_base(unsigned long uarg)
{
	MODULE_BASE mb;
	struct task_struct *task;
	struct mm_struct *mm;
	struct vm_area_struct *vma;
	char wanted[256];
	const char *base_name;
	u64 found[64];
	int nfound = 0, i, j;
	long ret = 0;

	if (!uarg) return -EINVAL;
	if (copy_from_user(&mb, (void __user *)uarg, sizeof(mb))) return -EFAULT;
	if (!mb.name) return -EINVAL;

	memset(wanted, 0, sizeof(wanted));
	if (strncpy_from_user(wanted, (void __user *)mb.name,
			      sizeof(wanted) - 1) < 0)
		return -EFAULT;
	if (!wanted[0]) return -EINVAL;

	base_name = strrchr(wanted, '/');
	base_name = base_name ? base_name + 1 : wanted;

	task = rtdev_task_get(mb.pid);
	if (!task) return -ESRCH;
	mm = get_task_mm(task);
	if (!mm) { rtdev_task_put(task); return -ESRCH; }

	RTDEV_MM_RLOCK(mm);
	for (vma = mm->mmap; vma; vma = vma->vm_next) {
		const char *dn;
		u64 cand;

		if (!vma->vm_file) continue;
		dn = vma->vm_file->f_path.dentry->d_name.name;
		if (!rtdev_name_match(dn, wanted, base_name)) continue;

		cand = vma->vm_start;
		if (vma->vm_pgoff) {
			u64 off = (u64)vma->vm_pgoff << PAGE_SHIFT;
			if (off > vma->vm_start) continue;
			cand -= off;
		}
		for (i = 0; i < nfound; i++)
			if (found[i] == cand) break;
		if (i != nfound || nfound >= ARRAY_SIZE(found)) continue;
		found[nfound++] = cand;
	}
	RTDEV_MM_RUNLOCK(mm);
	mmput(mm);
	rtdev_task_put(task);

	if (!nfound) return -ENOENT;

	for (i = 1; i < nfound; i++) {
		u64 key = found[i];
		for (j = i - 1; j >= 0 && found[j] > key; j--)
			found[j + 1] = found[j];
		found[j + 1] = key;
	}
	if (mb.index < 0 || mb.index >= nfound) return -ENOENT;

	mb.base = found[mb.index];
	if (copy_to_user((void __user *)uarg, &mb, sizeof(mb))) return -EFAULT;
	return ret;
}

long rtdev_cmd_getpid(void)
{
	return (long)task_tgid_vnr(current);
}
