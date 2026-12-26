/*
 * sweet_vfs_compat.c — HFS+ / iOS 27 VFS compatibility helpers for SWEET (Pixel 5 SM7250).
 *
 * Adapted from Project Relish / ios-guacamole (coreycusick, APSL-2.0):
 *   - sweet_rename_swap(): 3-step RENAME_EXCL fallback when a filesystem (sweet_hfs)
 *     returns ENOTSUP for RENAME_SWAP (needed by usermanagerd persona.kb/usersession.kb
 *     atomic writes, dirs_cleaner, containermanagerd, and PosterFoundation/PosterKit).
 *   - sweet_cp_emul_*(): non-root MNT_CPROTECT + per-file data protection class emulation
 *     (stored in xattr com.apple.sweet.cpclass, default class D = NSFileProtectionNone)
 *     so non-root iOS 27 daemons (PosterBoard, SpringBoard) see NSURLFileProtectionNone
 *     while root (keybagd MKB_INIT) continues to see an unencrypted volume.
 */

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/vnode_internal.h>
#include <sys/mount_internal.h>
#include <sys/proc_internal.h>
#include <sys/kauth.h>
#include <sys/uio_internal.h>
#include <sys/xattr.h>
#include <sys/fcntl.h>
#include <sys/stdio.h>
#include <kern/kalloc.h>
#include <libkern/OSAtomic.h>
#include <pexpert/pexpert.h>

#if CONFIG_PROTECT
#include <sys/cprotect.h>
#include <sys/content_protection.h>
#endif

extern int sweet_renameat_internal(vfs_context_t ctx, int fromfd, user_addr_t from,
    int tofd, user_addr_t to, enum uio_seg segflg, u_int flags);

int sweet_rename_swap(vfs_context_t ctx, int fromfd, user_addr_t from,
    int tofd, user_addr_t to, u_int flags);

int
sweet_rename_swap(vfs_context_t ctx, int fromfd, user_addr_t from,
    int tofd, user_addr_t to, u_int flags)
{
	uint32_t on = 1;
	(void)PE_parse_boot_argn("sweetswap", &on, sizeof(on));
	if (!on) {
		return ENOTSUP;
	}

	static volatile SInt32 seq;
	char *buf = kalloc_data(3 * MAXPATHLEN, Z_WAITOK | Z_ZERO);
	if (buf == NULL) {
		return ENOMEM;
	}
	char *f = buf;
	char *t = buf + MAXPATHLEN;
	char *tmp = buf + 2 * MAXPATHLEN;
	size_t n = 0;

	int error = copyinstr(from, f, MAXPATHLEN, &n);
	if (error == 0) {
		error = copyinstr(to, t, MAXPATHLEN, &n);
	}
	if (error == 0) {
		size_t tl = strlen(t);
		while (tl > 1 && t[tl - 1] == '/') {
			t[--tl] = 0;
		}
		if (snprintf(tmp, MAXPATHLEN, "%s.sweetswap-%d-%u", t,
		    proc_selfpid(), (unsigned)OSIncrementAtomic(&seq)) >= MAXPATHLEN) {
			error = ENAMETOOLONG;
		}
	}

	u_int ex = flags | RENAME_EXCL;
	if (error == 0) {
		error = sweet_renameat_internal(ctx, tofd, CAST_USER_ADDR_T(t),
		    tofd, CAST_USER_ADDR_T(tmp), UIO_SYSSPACE, ex);
	}
	if (error == 0) {
		error = sweet_renameat_internal(ctx, fromfd, CAST_USER_ADDR_T(f),
		    tofd, CAST_USER_ADDR_T(t), UIO_SYSSPACE, ex);
		if (error != 0) {
			(void)sweet_renameat_internal(ctx, tofd, CAST_USER_ADDR_T(tmp),
			    tofd, CAST_USER_ADDR_T(t), UIO_SYSSPACE, ex);
		} else {
			error = sweet_renameat_internal(ctx, tofd, CAST_USER_ADDR_T(tmp),
			    fromfd, CAST_USER_ADDR_T(f), UIO_SYSSPACE, ex);
			if (error != 0) {
				(void)sweet_renameat_internal(ctx, tofd, CAST_USER_ADDR_T(t),
				    fromfd, CAST_USER_ADDR_T(f), UIO_SYSSPACE, ex);
				(void)sweet_renameat_internal(ctx, tofd, CAST_USER_ADDR_T(tmp),
				    tofd, CAST_USER_ADDR_T(t), UIO_SYSSPACE, ex);
			}
		}
	}
	kfree_data(buf, 3 * MAXPATHLEN);
	return error;
}

#if CONFIG_PROTECT
#define SWEET_CP_XATTR "com.apple.sweet.cpclass"

uint32_t sweet_cp_emul_visflags(mount_t mp);
void sweet_cp_emul_getattr(vnode_t vp, struct vnode_attr *vap, vfs_context_t ctx);
int sweet_cp_emul_setattr(vnode_t vp, struct vnode_attr *vap, vfs_context_t ctx);
void sweet_cp_emul_setattr_done(struct vnode_attr *vap);

uint32_t
sweet_cp_emul_visflags(mount_t mp)
{
	if (mp == NULL || (mp->mnt_flag & MNT_CPROTECT) != 0) {
		return 0;
	}
	uint32_t on = 1;
	(void)PE_parse_boot_argn("sweetcpemul", &on, sizeof(on));
	if (!on) {
		return 0;
	}
	/* Root (keybagd MKB_INIT, etc.) must keep seeing an unencrypted volume. */
	kauth_cred_t cred = kauth_cred_get();
	if (cred == NULL || kauth_cred_getuid(cred) == 0) {
		return 0;
	}
	char name[MFSNAMELEN];
	vfs_name(mp, name);
	if (strncmp(name, "hfs", MFSNAMELEN) == 0 || strncmp(name, "apfs", MFSNAMELEN) == 0) {
		return MNT_CPROTECT;
	}
	return 0;
}

static int
sweet_cp_emul_vnode(vnode_t vp)
{
	if (vp == NULL || !(vnode_isreg(vp) || vnode_isdir(vp))) {
		return 0;
	}
	mount_t mp = vnode_mount(vp);
	if (sweet_cp_emul_visflags(mp) == 0) {
		return 0;
	}
	/* APFS (sweet_apfs) stores protection class natively in its inode; only emulate via xattr on HFS+. */
	char name[MFSNAMELEN];
	vfs_name(mp, name);
	return strncmp(name, "hfs", MFSNAMELEN) == 0;
}

void
sweet_cp_emul_getattr(vnode_t vp, struct vnode_attr *vap, vfs_context_t ctx)
{
	if (!VATTR_IS_ACTIVE(vap, va_dataprotect_class) ||
	    VATTR_IS_SUPPORTED(vap, va_dataprotect_class) ||
	    !sweet_cp_emul_vnode(vp)) {
		return;
	}
	uint8_t b = 0;
	size_t got = 0;
	uint32_t cls = PROTECTION_CLASS_D;
	uio_t uio = uio_create(1, 0, UIO_SYSSPACE, UIO_READ);
	if (uio != NULL) {
		uio_addiov(uio, CAST_USER_ADDR_T(&b), sizeof(b));
		if (vn_getxattr(vp, SWEET_CP_XATTR, uio, &got, XATTR_NOSECURITY, ctx) == 0 &&
		    got == 1 && cp_is_valid_class(vnode_isdir(vp), b)) {
			cls = b;
		}
		uio_free(uio);
	}
	vap->va_dataprotect_class = cls;
	VATTR_SET_SUPPORTED(vap, va_dataprotect_class);
}

int
sweet_cp_emul_setattr(vnode_t vp, struct vnode_attr *vap, vfs_context_t ctx)
{
	if (!VATTR_IS_ACTIVE(vap, va_dataprotect_class) || !sweet_cp_emul_vnode(vp)) {
		return 0;
	}
	uint8_t b = (uint8_t)(vap->va_dataprotect_class & 0x1f);
	VATTR_CLEAR_ACTIVE(vap, va_dataprotect_class);
	if (cp_is_valid_class(vnode_isdir(vp), b)) {
		uio_t uio = uio_create(1, 0, UIO_SYSSPACE, UIO_WRITE);
		if (uio != NULL) {
			uio_addiov(uio, CAST_USER_ADDR_T(&b), sizeof(b));
			(void)vn_setxattr(vp, SWEET_CP_XATTR, uio, XATTR_NOSECURITY, ctx);
			uio_free(uio);
		}
	}
	return 1;
}

void
sweet_cp_emul_setattr_done(struct vnode_attr *vap)
{
	VATTR_SET_ACTIVE(vap, va_dataprotect_class);
	VATTR_SET_SUPPORTED(vap, va_dataprotect_class);
}
#endif /* CONFIG_PROTECT */
