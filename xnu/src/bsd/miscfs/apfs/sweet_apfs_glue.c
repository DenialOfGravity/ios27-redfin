/*
 * SWEET VFS registration and non-destructive RAM-disk test helper for the
 * in-kernel HakiOS R/W APFS module (bsd/miscfs/apfs/).
 *
 * Registered via vfs_fsadd() right after sweet_hfs_register() so existing
 * HFS+ rootfs boots stay unchanged by default, while APFS volumes (or an
 * APFS rootfs) can be mounted natively. Set boot-arg sweetapfs=0 to disable.
 */
#include <sys/mount.h>
#include <sys/mount_internal.h>
#include <sys/sysctl.h>
#include "nami_sysctl.h"
#include <sys/errno.h>
#include <sys/systm.h>
#include <pexpert/pexpert.h>
#include <vm/vm_kern_xnu.h>

#include "apfs.h"
#include "apfs_rw.h"

extern dev_t mdevadd(int devid, uint64_t base, unsigned int size, int phys);

void sweet_apfs_register(void);

static vfstable_t sweet_apfs_vfs_handle;
static int sweet_apfs_registered;
static int sweet_apfs_md_mb;
static int sweet_apfs_md_id = -1;

static int
sysctl_sweet_apfs_md_mb SYSCTL_HANDLER_ARGS
{
	int val = sweet_apfs_md_mb;
	int err = sysctl_handle_int(oidp, &val, 0, req);
	if (err || !req->newptr) {
		return err;
	}
	if (sweet_apfs_md_id >= 0) {
		return EBUSY;
	}
	if (val < 1 || val > 64) {
		return EINVAL;
	}
	vm_size_t bytes = (vm_size_t)val * 1024U * 1024U;
	vm_offset_t va = 0;
	kern_return_t kr = kmem_alloc(kernel_map, &va, bytes,
	    KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_FILE);
	if (kr != KERN_SUCCESS || va == 0 || (va & 0xFFFULL) != 0) {
		return ENOMEM;
	}
	dev_t d = mdevadd(-1, (uint64_t)va >> 12, (unsigned int)(bytes >> 12), 0);
	if (d == (dev_t)-1) {
		kmem_free(kernel_map, va, bytes);
		return EIO;
	}
	sweet_apfs_md_mb = val;
	sweet_apfs_md_id = minor(d);
	printf("SWEET APFS: created %d MiB RAM disk /dev/md%d (/dev/rmd%d)\n",
	    val, sweet_apfs_md_id, sweet_apfs_md_id);
	return 0;
}

SYSCTL_PROC(_nami_ufs, OID_AUTO, apfs_md_mb,
    CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    0, 0, sysctl_sweet_apfs_md_mb, "I",
    "Allocate a 1..64 MiB RAM disk (/dev/mdN) for non-destructive APFS testing");

SYSCTL_INT(_nami_ufs, OID_AUTO, apfs_md_id,
    CTLFLAG_RD | CTLFLAG_LOCKED,
    &sweet_apfs_md_id, 0,
    "Minor number of the SWEET APFS test RAM disk (-1 if none)");

SYSCTL_INT(_nami_ufs, OID_AUTO, apfs_registered,
    CTLFLAG_RD | CTLFLAG_LOCKED,
    &sweet_apfs_registered, 0,
    "1 if SWEET in-kernel R/W APFS VFS registered cleanly");

void
sweet_apfs_register(void)
{
	int enable = 1;
	(void)PE_parse_boot_argn("sweetapfs", &enable, sizeof(enable));
	if (!enable) {
		printf("SWEET APFS: disabled via sweetapfs=0\n");
		return;
	}

	struct vnodeopv_desc *op_descs[] = {
		(struct vnodeopv_desc *)(uintptr_t)&apfs_vnodeop_opv_desc,
		(struct vnodeopv_desc *)(uintptr_t)&apfs_rw_vnodeop_opv_desc,
	};

	struct vfs_fsentry vfe = {
		.vfe_vfsops = &apfs_vfsops,
		.vfe_vopcnt = (int)(sizeof(op_descs) / sizeof(op_descs[0])),
		.vfe_opvdescs = op_descs,
		.vfe_fsname = "apfs",
		.vfe_flags = (VFS_TBLNOTYPENUM | VFS_TBLLOCALVOL
		    | VFS_TBLGENERICMNTARGS | VFS_TBL64BITREADY
		    | VFS_TBLTHREADSAFE | VFS_TBLNATIVEXATTR
		    | VFS_TBLCANMOUNTROOT)
	};

	int ret = vfs_fsadd(&vfe, &sweet_apfs_vfs_handle);
	if (ret != 0) {
		printf("SWEET APFS: vfs_fsadd failed: %d\n", ret);
		return;
	}
	sweet_apfs_registered = 1;
	printf("SWEET APFS: in-kernel R/W APFS VFS registered\n");
}
