/*
 * redfin 1061: AppleBasebandPCI stand-in, BSD half (the IOKit half is iokit/Kernel/arm/SweetABP.cpp).
 *
 * Boot-arg sweetabp (bitmask, default 0 = nothing at all):
 *   1  publish the stand-in services (baseband nub, AppleBaseband, AppleBasebandPCIControl, the
 *      AppleBasebandPCIInterface pipes qmux1/qmux2) and /dev/abpbridge;
 *   2  "fake boot": in every process named CommCenter, capabilities::bb::abm::shouldBoot() (dyld shared
 *      cache, libBasebandCapabilities) answers 0 instead of 1, so ABM takes its existing "Faking bootup"
 *      path instead of pushing modem firmware over Sahara. Also enabled by boot-arg sweetabmfake=1.
 *   4  IOKit trace (IOUserClient.cpp "IOK CommCenter: ..." lines) of CommCenter's matching/registry calls.
 *   8  (1063) deferred publish: /dev/abpbridge is made at boot, but the baseband services are published only when
 *      the bridge daemon (wland) has the device open and says ABPB_IOC_READY 1, so CommCenter/ABM never sees a
 *      baseband nobody answers for. ABPB_IOC_READY 0 or closing the device marks it not ready again (see 0x20).
 *   0x10 (1063) leave out AppleBasebandPCIPDPManagerBase (A/B for the 30 s "Start TIMEOUT: boot.mod" seen once in P1).
 *   0x20 (1063) with 8: when wland says not ready / closes the device, also un-publish (terminate) the services;
 *      without it they stay published (CommCenter keeps its sessions, frames queue in the ring until wland is back).
 * kern.sweet_abp can be written (root) to turn bits on at run time (never off).
 * kern.sweet_abp_publish (1063): reads 1 when the services are published; write 1 = publish now, 0 = un-publish now
 * (debugging; does not change the bits).
 *
 * /dev/abpbridge (root, 0600, one opener): wland reads every frame CommCenter writes to a pipe and writes
 * frames that complete CommCenter's reads on that pipe. Records, little-endian:
 *     u16 magic 0xAB51 | u8 pipe (0 qmux1, 1 qmux2) | u8 type | u32 session | u32 len | len bytes
 *     type 0 DATA, 1 OPEN, 2 CLOSE, 3 START, 4 ABORT (1-4 only kernel -> wland; data = the selector's scalar)
 *     session: one per user client that opened the pipe (ABM opens qmux2 from several QMux instances at
 *     once, each its own QMUX stream); wland answers a frame with the same pipe + session.
 * ioctl ABPB_IOC_READY (_IOW('B', 0x51, uint32_t)): 1 = wland can answer now, 0 = not any more (1063).
 * read() returns whole records only (as many as fit; EMSGSIZE if the first does not), blocks unless
 * O_NONBLOCK; select() works. write() takes one or more whole DATA records. The kernel -> wland queue is a
 * 256 KiB ring that also fills while nobody has the device open; when it is full, frames are dropped and
 * counted (CommCenter's write still succeeds, like a modem that loses a frame). Nothing here blocks the
 * kernel: CommCenter's writes never wait.
 *
 * The fake-boot patch (bit 2): from shared_region_check_np() (dyld asks for the shared cache address as
 * one of the first things a process does), for a process named "CommCenter": compute the cache slide from
 * the mapped cache header, read the 10 instructions of shouldBoot() at cache VA 0x1ae1df4a8 (iOS 16.7
 * 20H392 iPhone10,3 cache) and compare them with the expected bytes (refuse and log on any difference),
 * then do what a debugger does to set a breakpoint: cs_allow_invalid() (CS_DEBUGGED), a private
 * copy-on-write copy of that one page (vm_protect VM_PROT_COPY), write "mov w0,#0" over "mov w0,#1",
 * back to r-x, I-cache sync, read back. Only that process's map changes; no file is touched.
 * Log lines "SWEET ABP:".
 *
 * 1071 (P4 phase 2b): with boot-arg sweetbb & 0x40 (sweet_bb.h SBB_REALBOOT) the fake boot is OFF even when sweetabp & 2
 * (or sweetabmfake) asks for it: ABM runs its real performBootup (BBUpdater, Mav17 firmware from the Preboot personalized
 * folder) against the emulated BHI ("pbl") and Sahara ("sahara") pipes of SweetABP.cpp, which throw the images away.
 * sweetabp & 2 without sweetbb & 0x40 keeps the page patch (fallback). Knobs (sysctl, RW):
 *   kern.sweet_abm_upwait_ms  ms AppleBaseband "power on" waits for kern.sweet_mdm_up == 2 (default 60000; 0 = no wait)
 *   kern.sweet_abm_img        Sahara image id the target asks for in READ_DATA (default 0x17 = EUR10 item RPM)
 *   kern.sweet_abm_imglen     bytes asked for (default 0x40; the data is counted and dropped)
 *   kern.sweet_abm_chipid     chip id in the BHI MSM HW ID register (reg 3, u32 at +4)
 *   kern.sweet_abm_snum       serial number register (reg 0)
 *   kern.sweet_abm_stats      the emulation's state and counters
 * Log lines "SWEET ABM:".
 */
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/conf.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/vnode.h>
#include <sys/proc.h>
#include <sys/proc_internal.h>
#include <sys/uio.h>
#include <sys/select.h>
#include <sys/ioccom.h>
#include <sys/sysctl.h>
#include <sys/codesign.h>
#include <miscfs/devfs/devfs.h>
#include <kern/locks.h>
#include <kern/kalloc.h>
#include <pexpert/pexpert.h>
#include <mach/vm_param.h>
#include <mach/vm_attributes.h>
#include <vm/vm_map.h>
#include <vm/vm_map_xnu.h>
#include <libkern/libkern.h>
#include "sweet_bb.h"

void sweet_abp_init(void);
void sweet_bb_init(void);       /* 1067: sweet_bb.c */
void sweet_abp_c2w(unsigned pipe, uint32_t sess, unsigned type, const void *data, uint32_t len);
void sweet_abp_dyld_hook(void *p, uint64_t cache_start);
void sweet_cc_datacap_hook(void *p);    /* 1156: CommCenter data-capable (vf438) in the main executable */

/* SweetABP.cpp */
extern void SweetABPStart(void);
extern int SweetABPDeliver(unsigned pipe, uint32_t sess, const void *data, uint32_t len);
extern int SweetABPStats(char *buf, size_t len);
extern void SweetABPSetBootstage(uint32_t stage);
extern void SweetABPMessage(uint32_t code);
extern void SweetABPBasebandMessage(uint32_t code);
uint32_t sweet_abp_readyms;     /* 1064: ms the baseband stays "in reset" after ABM starts (0 = never; SweetABP.cpp) */
/* 1071: real-boot emulation knobs (SweetABP.cpp) */
uint32_t sweet_abm_upwait_ms = 60000;
uint32_t sweet_abm_img = 0x17;
uint32_t sweet_abm_imglen = 0x40;
uint32_t sweet_abm_chipid = 0x000940e1;
uint32_t sweet_abm_snum = 0x5eed0001;
extern int SweetABMStats(char *buf, size_t len);
extern int SweetABPPublish(bool on, const char *why);
extern int SweetABPPublished(void);
extern int SweetBBVPublish(bool on, const char *why);   /* 1092: SweetABP.cpp */
extern int SweetBBVPublished(void);

extern kern_return_t mach_vm_machine_attribute(vm_map_t map, mach_vm_address_t addr, mach_vm_size_t size,
    vm_machine_attribute_t attribute, vm_machine_attribute_val_t *value);
extern kern_return_t vm_map_protect(vm_map_t map, vm_map_offset_t start, vm_map_offset_t end,
    boolean_t set_max, vm_prot_t new_prot);
extern uint64_t sweet_current_task_main_macho(void);    /* 1156: current task's main Mach-O base (osfmk/kern/task.c) */

#define ABP_BIT_SERVICES        1u
#define ABP_BIT_FAKEBOOT        2u
#define ABP_BIT_TRACE           4u
#define ABP_BIT_DEFER           8u
#define ABP_BIT_NOPDP           0x10u
#define ABP_BIT_UNPUB_ON_CLOSE  0x20u
#define ABP_BITS_ALL            0x3fu
#define ABPB_IOC_READY          _IOW('B', 0x51, uint32_t)
#define ABPB_MAGIC              0xAB51
#define ABPB_RING               (256u * 1024u)
#define ABPB_MAXFRAME           65536u
#define ABP_NPIPES              2u

uint32_t sweet_abp_flags;
int sweet_cc_datacap = 0;               /* TEL-12: default 0 (off); 0x3cb48c is uncalled DataAPNSettings +0x460, not vf438 (0x100b3a82c). Opt-in via sweetccdatacap=1 / kern.sweet_cc_datacap=1 */
static int sweet_locd_noice = 1;        /* USR-07: default 1 (on); patch locationd isIceModem (0x1882e8) -> 0 */
static int sweet_locd_qmi = 0;          /* TEL-04: default 0 (opt-in); patch locationd isQmiModem (0x23d910) -> 1 */
uint32_t sweet_abp_bootstage = 2;       /* AppleBasebandPCIControl "bootstage": < 2 = "boot stage down" for ABM */

struct abpb_hdr {
	uint16_t magic;
	uint8_t pipe;
	uint8_t type;
	uint32_t sess;
	uint32_t len;
};

static LCK_GRP_DECLARE(abp_grp, "sweet-abp");
static LCK_MTX_DECLARE(abp_lock, &abp_grp);
static LCK_MTX_DECLARE(abp_pub_lock, &abp_grp);
static LCK_MTX_DECLARE(abp_rd_lock, &abp_grp);

static struct {
	uint8_t buf[ABPB_RING];
	uint32_t head, tail;            /* head - tail = bytes present */
	struct selinfo sel;
	bool open;
	bool node;
	bool ready;                     /* 1063: wland said ABPB_IOC_READY 1 (cleared on 0 / close) */
	uint32_t readies;
	uint32_t records, dropped, dropped_bytes;
	uint64_t to_wland, from_wland;
} ab;

/* ---- kernel -> wland ring ---- */

static uint32_t
ab_used(void)
{
	return ab.head - ab.tail;
}

static void
ab_put(const void *src, uint32_t len)
{
	const uint8_t *s = src;
	while (len) {
		uint32_t off = ab.head % ABPB_RING;
		uint32_t run = ABPB_RING - off;
		if (run > len) {
			run = len;
		}
		memcpy(ab.buf + off, s, run);
		ab.head += run;
		s += run;
		len -= run;
	}
}

static void
ab_peek(void *dst, uint32_t at, uint32_t len)
{
	uint8_t *d = dst;
	while (len) {
		uint32_t off = at % ABPB_RING;
		uint32_t run = ABPB_RING - off;
		if (run > len) {
			run = len;
		}
		memcpy(d, ab.buf + off, run);
		at += run;
		d += run;
		len -= run;
	}
}

/* CommCenter wrote a frame (or opened/closed/started/aborted a pipe): queue it for wland. Never blocks. */
void
sweet_abp_c2w(unsigned pipe, uint32_t sess, unsigned type, const void *data, uint32_t len)
{
	struct abpb_hdr h = { .magic = ABPB_MAGIC, .pipe = (uint8_t)pipe, .type = (uint8_t)type, .sess = sess, .len = len };
	if (len > ABPB_MAXFRAME) {
		return;
	}
	if (sweet_bb & SBB_QMUX) {      /* 1068: the kernel router answers (sweet_qmux.c), not wland */
		sweet_qmux_c2w(pipe, sess, type, data, len);
		return;
	}
	lck_mtx_lock(&abp_lock);
	if (ABPB_RING - ab_used() < sizeof(h) + len) {
		if (ab.dropped++ < 20) {
			printf("SWEET ABP: bridge queue full (%u bytes, wland %s): dropped a %u-byte frame of pipe %u\n",
			    ab_used(), ab.open ? "open" : "not open", len, pipe);
		}
		ab.dropped_bytes += len;
		lck_mtx_unlock(&abp_lock);
		return;
	}
	ab_put(&h, sizeof(h));
	if (len) {
		ab_put(data, len);
	}
	ab.records++;
	ab.to_wland += len;
	wakeup(&ab);
	selwakeup(&ab.sel);
	lck_mtx_unlock(&abp_lock);
}

static int
ab_open(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	if (sweet_bb & SBB_QMUX) {
		printf("SWEET ABP: /dev/abpbridge refused: the kernel router owns qmux1/qmux2 (sweetbb & 2)\n");
		return EBUSY;
	}
	lck_mtx_lock(&abp_lock);
	if (ab.open) {
		lck_mtx_unlock(&abp_lock);
		return EBUSY;
	}
	ab.open = true;
	printf("SWEET ABP: /dev/abpbridge opened (%u bytes / %u records waiting)\n", ab_used(), ab.records);
	lck_mtx_unlock(&abp_lock);
	return 0;
}

static void
abp_sync_publish(const char *why)
{
	if (!(sweet_abp_flags & ABP_BIT_DEFER)) {
		return;
	}
	lck_mtx_lock(&abp_pub_lock);
	lck_mtx_lock(&abp_lock);
	bool want = ab.ready;
	lck_mtx_unlock(&abp_lock);
	if (want) {
		SweetABPPublish(true, why);
	} else if (sweet_abp_flags & ABP_BIT_UNPUB_ON_CLOSE) {
		SweetABPPublish(false, why);
	}
	lck_mtx_unlock(&abp_pub_lock);
}

static int
ab_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	bool was_ready;
	lck_mtx_lock(&abp_lock);
	ab.open = false;
	was_ready = ab.ready;
	ab.ready = false;
	wakeup(&ab);
	selwakeup(&ab.sel);
	lck_mtx_unlock(&abp_lock);
	printf("SWEET ABP: /dev/abpbridge closed%s\n", was_ready ? " (was ready: now not ready)" : "");
	if (was_ready) {
		abp_sync_publish("bridge closed, sweetabp & 0x20");
	}
	return 0;
}

/* 1063: the bridge (wland, or 1068's kernel router) says it can (1) or cannot (0) answer for the modem now. */
void
sweet_abp_set_ready(bool v, const char *why)
{
	bool was;
	lck_mtx_lock(&abp_lock);
	was = ab.ready;
	ab.ready = v;
	if (ab.ready && !was) {
		ab.readies++;
	}
	lck_mtx_unlock(&abp_lock);
	printf("SWEET ABP: %s says %s (was %s)\n", why, v ? "READY" : "not ready", was ? "ready" : "not ready");
	abp_sync_publish(v ? why : "not ready, sweetabp & 0x20");
}

static int
ab_ioctl(__unused dev_t dev, u_long cmd, caddr_t data, __unused int fflag, __unused proc_t p)
{
	if (cmd != ABPB_IOC_READY) {
		return ENOTTY;
	}
	sweet_abp_set_ready(*(uint32_t *)(void *)data != 0, "wland");
	return 0;
}

static int
ab_read(__unused dev_t dev, struct uio *uio, int ioflag)
{
	int e = 0, moved = 0;
	uint8_t *tmp = NULL;
	lck_mtx_lock(&abp_rd_lock);
	lck_mtx_lock(&abp_lock);
	while (ab_used() == 0) {
		if (ioflag & IO_NDELAY) {
			lck_mtx_unlock(&abp_lock);
			lck_mtx_unlock(&abp_rd_lock);
			return EWOULDBLOCK;
		}
		e = msleep(&ab, &abp_lock, PZERO | PCATCH, "abpbrd", NULL);
		if (e) {
			lck_mtx_unlock(&abp_lock);
			lck_mtx_unlock(&abp_rd_lock);
			return e;
		}
	}
	while (ab_used() >= sizeof(struct abpb_hdr)) {
		struct abpb_hdr h;
		ab_peek(&h, ab.tail, sizeof(h));
		uint32_t rec = (uint32_t)sizeof(h) + h.len;
		if (rec > uio_resid(uio)) {
			if (moved == 0) {
				e = EMSGSIZE;
			}
			break;
		}
		if (tmp == NULL) {
			tmp = kalloc_data(sizeof(h) + ABPB_MAXFRAME, Z_WAITOK);
			if (tmp == NULL) {
				e = ENOMEM;
				break;
			}
		}
		ab_peek(tmp, ab.tail, rec);
		lck_mtx_unlock(&abp_lock);
		e = uiomove((caddr_t)tmp, (int)rec, uio);
		lck_mtx_lock(&abp_lock);
		if (e) {
			break;
		}
		ab.tail += rec;
		ab.records--;
		moved++;
	}
	lck_mtx_unlock(&abp_lock);
	lck_mtx_unlock(&abp_rd_lock);
	if (tmp) {
		kfree_data(tmp, sizeof(struct abpb_hdr) + ABPB_MAXFRAME);
	}
	return e;
}

static int
ab_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	user_ssize_t n = uio_resid(uio);
	if (n <= 0) {
		return 0;
	}
	if (n > (user_ssize_t)(sizeof(struct abpb_hdr) + ABPB_MAXFRAME)) {
		return EMSGSIZE;
	}
	uint32_t total = (uint32_t)n;
	uint8_t *buf = kalloc_data(total, Z_WAITOK);
	if (buf == NULL) {
		return ENOMEM;
	}
	int e = uiomove((caddr_t)buf, (int)total, uio);
	uint32_t off = 0;
	while (e == 0 && off + sizeof(struct abpb_hdr) <= total) {
		struct abpb_hdr h;
		memcpy(&h, buf + off, sizeof(h));
		if (h.magic != ABPB_MAGIC || h.len > total - off - sizeof(h) || h.pipe >= ABP_NPIPES) {
			e = EINVAL;
			break;
		}
		if (h.type == 0) {
			int d = SweetABPDeliver(h.pipe, h.sess, buf + off + sizeof(h), h.len);
			if (d) {
				e = d;
				break;
			}
			lck_mtx_lock(&abp_lock);
			ab.from_wland += h.len;
			lck_mtx_unlock(&abp_lock);
		}
		off += (uint32_t)sizeof(h) + h.len;
	}
	if (e == 0 && off != total) {
		e = EINVAL;
	}
	kfree_data(buf, total);
	return e;
}

static int
ab_select(__unused dev_t dev, int which, void *wql, proc_t p)
{
	int ready = 0;
	lck_mtx_lock(&abp_lock);
	if (which == FREAD) {
		if (ab_used()) {
			ready = 1;
		} else {
			selrecord(p, &ab.sel, wql);
		}
	} else if (which == FWRITE) {
		ready = 1;
	}
	lck_mtx_unlock(&abp_lock);
	return ready;
}

static const struct cdevsw ab_cdevsw = {
	.d_open       = ab_open,
	.d_close      = ab_close,
	.d_read       = ab_read,
	.d_write      = ab_write,
	.d_ioctl      = ab_ioctl,
	.d_stop       = eno_stop,
	.d_reset      = eno_reset,
	.d_ttys       = NULL,
	.d_select     = ab_select,
	.d_mmap       = eno_mmap,
	.d_strategy   = eno_strat,
	.d_reserved_1 = eno_getc,
	.d_reserved_2 = eno_putc,
	.d_type       = 0,
};

static void
sweet_abp_apply(uint32_t bits)
{
	bool do_init = false;
	lck_mtx_lock(&abp_lock);
	sweet_abp_flags |= bits;
	if ((sweet_abp_flags & ABP_BIT_SERVICES) && !ab.node) {
		ab.node = true;
		do_init = true;
	}
	lck_mtx_unlock(&abp_lock);
	if (!do_init) {
		return;
	}
	int major = cdevsw_add(-1, &ab_cdevsw);
	void *n = major < 0 ? NULL : devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0600, "abpbridge");
	printf("SWEET ABP: /dev/abpbridge %s (major %d)\n", n ? "made" : "FAILED", major);
	SweetABPStart();
	if (sweet_abp_flags & ABP_BIT_DEFER) {
		printf("SWEET ABP: deferred publish (sweetabp & 8): the services appear when wland says ready\n");
	} else {
		lck_mtx_lock(&abp_pub_lock);
		SweetABPPublish(true, "boot");
		lck_mtx_unlock(&abp_pub_lock);
	}
}

void
sweet_abp_init(void)
{
	uint32_t on = 0, fake = 0;
	sweet_bb_init();        /* 1067: boot-arg sweetbb (kernel modem link / QMI router), before the bridge is made */
	if ((sweet_bb & SBB_BOOT) && sweet_abp_readyms == 0) {
		/* Phase 1: MPSS & ABP start before sweet-sysctl.sh (~95s); arm ABM reset settle early for first CommCenter. */
		sweet_abp_readyms = 2000;
	}
	PE_parse_boot_argn("sweetabp", &on, sizeof(on));
	PE_parse_boot_argn("sweetabmfake", &fake, sizeof(fake));
	PE_parse_boot_argn("sweetabpstage", &sweet_abp_bootstage, sizeof(sweet_abp_bootstage));
	PE_parse_boot_argn("sweetccdatacap", &sweet_cc_datacap, sizeof(sweet_cc_datacap));       /* 1156 */
	PE_parse_boot_argn("sweetlocdnoice", &sweet_locd_noice, sizeof(sweet_locd_noice));       /* USR-07 */
	PE_parse_boot_argn("sweetlocdqmi", &sweet_locd_qmi, sizeof(sweet_locd_qmi));             /* TEL-04 */
	if (fake) {
		on |= ABP_BIT_FAKEBOOT;
	}
	if ((sweet_bb & SBB_REALBOOT) && (on & ABP_BIT_FAKEBOOT)) {
		printf("SWEET ABM: sweetbb & 0x40: the shouldBoot=0 page patch (sweetabp & 2 / sweetabmfake) is disabled, ABM boots for real\n");
	}
	if ((sweet_bb & SBB_REALBOOT) && !(on & ABP_BIT_SERVICES)) {
		printf("SWEET ABM: sweetbb & 0x40 without sweetabp & 1: no AppleBasebandPCI stand-in, nothing to boot against\n");
	}
	if (!on) {
		return;
	}
	printf("SWEET ABP: sweetabp=0x%x (services %s%s%s%s, fake boot %s), bootstage %u\n", on,
	    (on & ABP_BIT_SERVICES) ? "on" : "off", (on & ABP_BIT_DEFER) ? ", deferred to wland ready" : "",
	    (on & ABP_BIT_NOPDP) ? ", no PDPManagerBase" : "", (on & ABP_BIT_UNPUB_ON_CLOSE) ? ", un-publish on close" : "",
	    (on & ABP_BIT_FAKEBOOT) ? "on" : "off", sweet_abp_bootstage);
	sweet_abp_apply(on);
}

/* ---- SYS-02 / 1061 / TEL-01: iOS 27.3 (24C69 iPhone12,3) dyld shared cache baseband patches ----
 *
 * iPhone12,3 (D421AP) ships Intel ICE19 (ARI) in libTelephonyUtilDynamic's hardcoded model table,
 * while keeping full Qualcomm QMI support in libBasebandManager.dylib, libBasebandCommandDriversQMI.dylib,
 * and libCommCenterMCommandDrivers.dylib. For CommCenter, CommCenterMobileHelper, abm-helper
 * (PWR-25: without it, it waits for an Intel modem server for ever and CommCenter's trace property requests hang), and locationd:
 *   1. _TelephonyRadiosGetRadio       (0x1a7e84964) -> mov w0, #5; ret     (Mav17)
 *   2. _TelephonyRadiosGetRadioVendor (0x1a7e849ac) -> mov w0, #1; ret     (Qualcomm / Maverick)
 * Leave _TelephonyRadiosGetProduct unpatched (native D421AP): patching it to D22AP (0x40) makes iOS 27.3
 * libTelephonyCapabilities.dylib return false for sSupportsCellRadio/sSupportsCarrierSpace and Unknown for
 * sGetCarrierBundleBaseDir, which leaves CommCenter in wifiOnlyDevice mode without com.apple.commcenter.carrierspace.xpc
 * and deadlocks Settings -> Cellular in -[PSUICarrierSpaceManager capabilities].
 * And for CommCenter:
 *   3. capabilities::radio::QMuxPendingRequestLimitCount (0x1cfca3f00) -> mov w0, #0x32; ret (50; Mav17=5 returns 0!)
 *   4. capabilities::ct::supportsGemini (0x1cfc7cb74) -> mov w0, #0; ret (single physical SIM P1; prevents D421AP Dual-SIM
 *      MSIM reconfiguration from forcing DMS SetOperatingMode=1/Airplane Mode + 16 NAS clients on Mav17)
 *   5. capabilities::ct::supportsDataSubscriptionController (0x1cfc7d7ac) -> mov w0, #0; ret (matches single-SIM Mav17)
 *   6. capabilities::abs::shouldBoot  (0x1cfc873b0) -> mov w0, #0; ret     (skip .bbfw download when sweetabp & 2)
 */

#define DSC27_GETRADIO_VA       0x1a7e84964ULL
#define DSC27_GETVENDOR_VA      0x1a7e849acULL
#define DSC27_QMUXLIMIT_VA      0x1cfca3f00ULL
#define DSC27_SUPPORTS_GEMINI_VA  0x1cfc7cb74ULL
#define DSC27_SUPPORTS_DATASUB_VA 0x1cfc7d7acULL
#define DSC27_SHOULDBOOT_VA     0x1cfc873b0ULL

static const uint32_t dsc27_getradio_expect[6] = {
	0x9021f3e8, 0xf9451108, 0xb100051f, 0x54000081, 0x9021f3e8, 0xb9480500
};
static const uint32_t dsc27_getradio_patch[2] = { 0x528000a0u, 0xd65f03c0u };   /* mov w0, #5; ret (Mav17) */

static const uint32_t dsc27_getvendor_expect[6] = {
	0x9021f3e8, 0xf9451108, 0xb100051f, 0x54000081, 0x9021f3e8, 0xb9480d00
};
static const uint32_t dsc27_getvendor_patch[2] = { 0x52800020u, 0xd65f03c0u };  /* mov w0, #1; ret */

static const uint32_t dsc27_qmuxlimit_expect[6] = {
	0xd503237f, 0xa9be4ff4, 0xa9017bfd, 0x910043fd, 0x900f23c8, 0x912a2108
};
static const uint32_t dsc27_qmuxlimit_patch[2] = { 0x52800640u, 0xd65f03c0u };  /* mov w0, #50; ret */

static const uint32_t dsc27_gemini_expect[6] = {
	0xd503237f, 0xa9be4ff4, 0xa9017bfd, 0x910043fd, 0xf00f24e8, 0x91114108
};
static const uint32_t dsc27_datasub_expect[6] = {
	0xd503237f, 0xa9be4ff4, 0xa9017bfd, 0x910043fd, 0xd00f24e8, 0x9103a108
};
static const uint32_t dsc27_ret0_patch[2] = { 0x52800000u, 0xd65f03c0u };       /* mov w0, #0; ret */

static int
sysctl_abp_bool(struct sysctl_req *req, int *var)
{
	int v = os_atomic_load(var, relaxed), changed = 0;
	int e = sysctl_io_number(req, v, sizeof(v), &v, &changed);
	if (e == 0 && changed) {
		if (proc_suser(req->p) != 0) {
			return EPERM;
		}
		if (v != 0 && v != 1) {
			return EINVAL;
		}
		os_atomic_store(var, v, relaxed);
	}
	return e;
}

static int sweet_abp_single_sim = 1;
static int
sysctl_abp_single_sim SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	return sysctl_abp_bool(req, &sweet_abp_single_sim);
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_abp_single_sim, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    sysctl_abp_single_sim, "I",
    "TEL-02: 1 (default) = patch CommCenter supportsGemini/supportsDataSubscriptionController=0 for single physical SIM P1 on Mav17");

/* USR-07: locationd (24C69 D421AP) chooses Intel ICE/ARI vs Qualcomm QMI via its own
 * MGIsDeviceOfType() product-enum helper sub_1001882e8 (isIceModem), not libTelephonyUtilDynamic.
 * With CommCenter on Mav17/QMI, nobody serves com.apple.commcenter.ari.rt.xpc, so
 * ice::Client::start -> AriHost::RegisterClient -> AriClientXpc::registerClient blocks forever
 * on a semaphore, deadlocking locationd's main/XPC queues (hanging Settings -> Date & Time in
 * CLClientIsLocationServicesEnabled) and occasionally triggering a 99% _pthread_yield_to_enqueuer spin.
 * Patching sub_1001882e8 -> mov w0, #0; ret makes locationd construct CLGnssUnknownDevice cleanly
 * (isQmiModem sub_10023d910 is already 0 on D421AP) without touching CommCenter.
 */
#define LOCD27_IS_ICE_OFF       0x1882e8ULL
static const uint32_t locd27_is_ice_expect[6] = {
	0xd503237f, 0xa9bf7bfd, 0x910003fd, 0x97fb2dd8, 0x370000e0, 0x97fb2d1d
};
static int
sysctl_locd_noice SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	return sysctl_abp_bool(req, &sweet_locd_noice);
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_locd_noice, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    sysctl_locd_noice, "I",
    "USR-07: 1 (default) = patch locationd isIceModem (0x1882e8) -> 0 so it skips dead com.apple.commcenter.ari.rt.xpc");

/*
 * TEL-04: With isIceModem=0, patching locationd isQmiModem (0x23d910) -> 1 makes GNSS factory
 * (0x1017b2808) instantiate CLEurekaController (CLGnssQmiDevice), which talks QMI_PDS (0x06)
 * over com.apple.commcenter.atcs.xpc -> CommCenter -> qmux1 -> sweet_qmux.c -> sweet_loc.c.
 */
#define LOCD27_IS_QMI_OFF       0x23d910ULL
static const uint32_t locd27_is_qmi_expect[6] = {
	0xd503237f, 0xa9bf7bfd, 0x910003fd, 0x97f8572d, 0x34000060, 0x97f857c8
};
static int
sysctl_locd_qmi SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	return sysctl_abp_bool(req, &sweet_locd_qmi);
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_locd_qmi, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    sysctl_locd_qmi, "I",
    "TEL-04: 1 = patch locationd isQmiModem (0x23d910) -> 1 to instantiate CLEurekaController (CLGnssQmiDevice)");

static const uint32_t dsc27_shouldboot_expect[6] = {
	0xf00f2488, 0x91142108, 0x08dffd08, 0x36000088, 0xf00f2488, 0x39514900 /* pacstrip: ldaprb -> ldarb */
};
static const uint32_t dsc27_shouldboot_patch[2] = { 0x52800000u, 0xd65f03c0u }; /* mov w0, #0; ret */

/*
 * SYS-05: the same six functions in the iPhone14,6 cache of 24C69 (boot-arg sweetdsc=1, bsd/dev/sweet_dsc.c), found by
 * symbol. Same code, other addresses and ADRP pages; which set applies is decided by the mapped cache's UUID.
 */
struct dsc27_site {
	uint64_t va;
	const uint32_t *expect;
};
enum { DSC27_GETRADIO, DSC27_GETVENDOR, DSC27_QMUXLIMIT, DSC27_GEMINI, DSC27_DATASUB, DSC27_SHOULDBOOT, DSC27_NSITES };

static const uint8_t dsc27_se_uuid[16] = {
	0x36, 0x3a, 0x4f, 0x31, 0x4b, 0xed, 0x3c, 0x92, 0x85, 0x01, 0x4b, 0x70, 0xb4, 0xbb, 0x37, 0x75
};
static const uint32_t dsc27_se_expect[DSC27_NSITES][6] = {
	[DSC27_GETRADIO] = { 0xf0218a68, 0xf9429d08, 0xb100051f, 0x54000081, 0xf0218a68, 0xb9431d00 },
	[DSC27_GETVENDOR] = { 0xf0218a68, 0xf9429d08, 0xb100051f, 0x54000081, 0xf0218a68, 0xb9432500 },
	[DSC27_QMUXLIMIT] = { 0xd503237f, 0xa9be4ff4, 0xa9017bfd, 0x910043fd, 0x900f4ca8, 0x91042108 },
	[DSC27_GEMINI] = { 0xd503237f, 0xa9be4ff4, 0xa9017bfd, 0x910043fd, 0xd00f4dc8, 0x912b4108 },
	[DSC27_DATASUB] = { 0xd503237f, 0xa9be4ff4, 0xa9017bfd, 0x910043fd, 0xb00f4dc8, 0x911da108 },
	[DSC27_SHOULDBOOT] = { 0xd00f4d68, 0x912e2108, 0x08dffd08, 0x36000088, 0xd00f4d68, 0x396b4900 },
};
static const struct dsc27_site dsc27_se_sites[DSC27_NSITES] = {
	[DSC27_GETRADIO] = { 0x1a8c94964ULL, dsc27_se_expect[DSC27_GETRADIO] },
	[DSC27_GETVENDOR] = { 0x1a8c949acULL, dsc27_se_expect[DSC27_GETVENDOR] },
	[DSC27_QMUXLIMIT] = { 0x1cf851f00ULL, dsc27_se_expect[DSC27_QMUXLIMIT] },
	[DSC27_GEMINI] = { 0x1cf82ab74ULL, dsc27_se_expect[DSC27_GEMINI] },
	[DSC27_DATASUB] = { 0x1cf82b7acULL, dsc27_se_expect[DSC27_DATASUB] },
	[DSC27_SHOULDBOOT] = { 0x1cf8353b0ULL, dsc27_se_expect[DSC27_SHOULDBOOT] },
};
static const struct dsc27_site dsc27_d421_sites[DSC27_NSITES] = {
	[DSC27_GETRADIO] = { DSC27_GETRADIO_VA, dsc27_getradio_expect },
	[DSC27_GETVENDOR] = { DSC27_GETVENDOR_VA, dsc27_getvendor_expect },
	[DSC27_QMUXLIMIT] = { DSC27_QMUXLIMIT_VA, dsc27_qmuxlimit_expect },
	[DSC27_GEMINI] = { DSC27_SUPPORTS_GEMINI_VA, dsc27_gemini_expect },
	[DSC27_DATASUB] = { DSC27_SUPPORTS_DATASUB_VA, dsc27_datasub_expect },
	[DSC27_SHOULDBOOT] = { DSC27_SHOULDBOOT_VA, dsc27_shouldboot_expect },
};

/*
 * PWR-25: this phone's battery has no authentication chip. MobileGestalt DeviceSupportsBatteryModuleAuthentication
 * (D6/BMDrlb8V3WSiqL8gL+w) is computed from the device class alone, so it says yes for every iPhone; powerd and Settings
 * then wait for ever for an authentication service and show no battery health. In those two processes the answer is no:
 * they take iOS's own path for devices without it (health from the pack service, nothing said about a genuine battery).
 */
TUNABLE_WRITEABLE(int, sweet_batt_noauth, "sweetbattnoauth", 1);
SYSCTL_INT(_kern, OID_AUTO, sweet_batt_noauth, CTLFLAG_RW | CTLFLAG_LOCKED, &sweet_batt_noauth, 0,
    "PWR-25: powerd and Settings are told that the device has no battery authentication (read at their start)");
static const uint32_t mg27_battauth_d421[6] = { 0xd503237f, 0xd10383ff, 0xa90d7bfd, 0x910343fd, 0xf0181568, 0xf9464108 };
static const uint32_t mg27_battauth_se[6] = { 0xd503237f, 0xd10383ff, 0xa90d7bfd, 0x910343fd, 0xf0180f28, 0xf944b508 };
#define MG27_BATTAUTH_D421      0x1afe95cb8ULL
#define MG27_BATTAUTH_SE        0x1aff71cb8ULL
/*
 * The same key's row in libMobileGestalt's table (__AUTH_CONST, 0x48 bytes): +0x08 the function above, +0x38 flags (u16),
 * +0x3a slot in com.apple.MobileGestalt.plist CacheData (s16, 185), +0x3c type (u32, 11 = bool). A valid slot is answered
 * from the file and the function is never called; slot -1 is "not cached" (sub_1aff3ccdc refuses > 0x2cf).
 */
#define MG27_BATTAUTH_ROW_D421  0x1e5469738ULL
#define MG27_BATTAUTH_ROW_SE    0x1e5537bc0ULL
/*
 * Settings shows no battery health at all, only a spinner, while its "performance management state" is 0. On this model
 * that state is +[CPMSAgent isCPMSSupported] (ApplePPM, which this phone does not have); thermalmonitord posts none. In
 * Settings alone the answer is yes. It is used there for this gate and for which help page the links open; the text it
 * would add under Peak Performance does not show, because powerd says it cannot rate this pack (service state 5: no
 * WeightedRa, and we do not make one up).
 */
/*
 * powerd (24C69, main Mach-O): "is this a model whose battery Apple recalibrates" (the iPhone 11 programme, by model
 * alone). While that runs, powerd hides the capacity it computed behind the value from the start of the programme; here
 * there is none and Settings shows 0 %. It never ends without data only Apple's gauge has. A Pixel 5 is not in it.
 */
#define POWERD27_RECALIBRATES   0xd0e0ULL
static const uint32_t powerd27_recalibrates[6] = { 0xd503237f, 0xa9be6ffc, 0xa9017bfd, 0x910043fd, 0xd11183ff, 0xd0000528 };
#define CPMS27_SUPPORTED_D421   0x25fccbe70ULL
#define CPMS27_SUPPORTED_SE     0x25fe77e70ULL
static const uint32_t cpms27_supported_d421[6] = { 0xd2800002, 0x140fd257, 0xd503237f, 0xa9be4ff4, 0xa9017bfd, 0x910043fd };
static const uint32_t cpms27_supported_se[6] = { 0xd2800002, 0x14091c4b, 0xd503237f, 0xa9be4ff4, 0xa9017bfd, 0x910043fd };
static const uint32_t dsc27_ret1_words[2] = { 0x52800020, 0xd65f03c0 }; /* mov w0, #1; ret */

static int abm_state;                   /* 0 never tried, 1 patched, 2 already patched, 3 skipped (1071 real boot), < 0 failed step */
static uint32_t abm_skipped;
static int abm_pid;
static uint32_t abm_count;

static int
abp_patch_dsc2(proc_t p, const char *who, uint64_t slide, uint64_t unslid_va,
    const uint32_t expect[6], const uint32_t patch[2], const char *label)
{
	int pid = proc_selfpid();
	uint64_t fn = unslid_va + slide;
	uint32_t w[6], back[2] = { 0, 0 };

	if (copyin((user_addr_t)fn, w, sizeof(w))) {
		printf("SWEET ABP: %s pid %d: cannot read %s at 0x%llx: refused\n", who, pid, label, fn);
		return -3;
	}
	bool already = (w[0] == patch[0] && w[1] == patch[1]);
	bool matched = true;
	for (int i = 0; i < 6; i++) {
		if (w[i] != expect[i] && !(i < 2 && already)) {
			matched = false;
		}
	}
	if (!matched) {
		printf("SWEET ABP: %s pid %d: %s at 0x%llx differs (%08x %08x %08x %08x): refused\n",
		    who, pid, label, fn, w[0], w[1], w[2], w[3]);
		return -4;
	}
	if (already) {
		return 2;
	}
	if (!cs_allow_invalid(p)) {
		printf("SWEET ABP: %s pid %d: %s cs_allow_invalid refused\n", who, pid, label);
		return -5;
	}
	vm_map_t map = current_map();
	uint64_t pmask = (uint64_t)vm_map_page_mask(map);
	uint64_t pg = fn & ~pmask;
	uint64_t pend = ((fn + 8 - 1) & ~pmask) + pmask + 1;
	kern_return_t kr = vm_map_protect(map, pg, pend, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY);
	if (kr != KERN_SUCCESS) {
		printf("SWEET ABP: %s pid %d: %s vm_protect(COPY|rw) 0x%llx failed (%d)\n", who, pid, label, pg, kr);
		return -6;
	}
	int ce = copyout(patch, (user_addr_t)fn, 8);
	kr = vm_map_protect(map, pg, pend, FALSE, VM_PROT_READ | VM_PROT_EXECUTE);
	if (kr != KERN_SUCCESS) {
		kr = vm_map_protect(map, pg, pend, FALSE, VM_PROT_READ | VM_PROT_EXECUTE);
	}
	if (kr != KERN_SUCCESS) {
		kern_return_t kr_ro = vm_map_protect(map, pg, pend, FALSE, VM_PROT_READ);
		printf("SWEET ABP: CRITICAL %s pid %d: %s W^X restore r-x failed (%d, ro fallback %d) at 0x%llx\n",
		    who, pid, label, kr, kr_ro, pg);
		return -7;
	}
	if (ce) {
		printf("SWEET ABP: %s pid %d: %s write %d failed\n", who, pid, label, ce);
		return -7;
	}
	vm_machine_attribute_val_t v = MATTR_VAL_CACHE_SYNC;
	kr = mach_vm_machine_attribute(map, fn, 8, MATTR_CACHE, &v);
	if (copyin((user_addr_t)fn, back, sizeof(back)) || back[0] != patch[0] || back[1] != patch[1]) {
		printf("SWEET ABP: %s pid %d: %s read-back %08x %08x mismatch\n", who, pid, label, back[0], back[1]);
		return -8;
	}
	printf("SWEET ABP: %s pid %d: patched %s at 0x%llx (%08x %08x, cache sync %d)\n",
	    who, pid, label, fn, back[0], back[1], kr);
	return 1;
}

/* This process only: take the key's cache slot away, so that the (patched) function answers. */
static void
sweet_batt_noauth_uncache(const char *name, uint64_t row)
{
	static const uint32_t expect[2] = { 0x00b90019, 0x0000000b };
	const uint32_t uncached = 0xffff0019;
	uint64_t at = row + 0x38;
	uint32_t w[2] = { 0, 0 };
	int pid = proc_selfpid();

	if (copyin((user_addr_t)at, w, sizeof(w)) || w[0] != expect[0] || w[1] != expect[1]) {
		if (w[0] != uncached) {
			printf("SWEET ABP: %s pid %d: battery authentication row differs (%08x %08x): refused\n", name, pid, w[0], w[1]);
		}
		return;
	}
	vm_map_t map = current_map();
	uint64_t pmask = (uint64_t)vm_map_page_mask(map);
	uint64_t pg = at & ~pmask;
	kern_return_t kr = vm_map_protect(map, pg, pg + pmask + 1, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY);
	if (kr != KERN_SUCCESS) {
		printf("SWEET ABP: %s pid %d: battery authentication row not writable (%d)\n", name, pid, kr);
		return;
	}
	int ce = copyout(&uncached, (user_addr_t)at, sizeof(uncached));
	kr = vm_map_protect(map, pg, pg + pmask + 1, FALSE, VM_PROT_READ);
	printf("SWEET ABP: %s pid %d: battery authentication slot off (write %d, protect %d)\n", name, pid, ce, kr);
}

static void
sweet_batt_noauth_apply(proc_t p, const char *name, uint64_t cache_start)
{
	uint8_t hdr[0x68];      /* dyld_cache_header up to the uuid (0x58) */
	uint64_t map0 = 0;
	uint32_t moff;

	if (cache_start == 0 || copyin((user_addr_t)cache_start, hdr, sizeof(hdr)) || memcmp(hdr, "dyld_v1", 7) != 0) {
		return;
	}
	memcpy(&moff, hdr + 0x10, sizeof(moff));
	if (moff < 0x18 || moff > 0x1000 || copyin((user_addr_t)(cache_start + moff), &map0, sizeof(map0)) || cache_start < map0) {
		return;
	}
	bool se = memcmp(hdr + 0x58, dsc27_se_uuid, sizeof(dsc27_se_uuid)) == 0;
	if (abp_patch_dsc2(p, name, cache_start - map0, se ? MG27_BATTAUTH_SE : MG27_BATTAUTH_D421,
	    se ? mg27_battauth_se : mg27_battauth_d421, dsc27_ret0_patch, "battery authentication=no") > 0) {
		sweet_batt_noauth_uncache(name, cache_start - map0 + (se ? MG27_BATTAUTH_ROW_SE : MG27_BATTAUTH_ROW_D421));
	}
	if (strcmp(name, "Preferences") == 0) {
		abp_patch_dsc2(p, name, cache_start - map0, se ? CPMS27_SUPPORTED_SE : CPMS27_SUPPORTED_D421,
		    se ? cpms27_supported_se : cpms27_supported_d421, dsc27_ret1_words, "battery page on");
	} else {
		uint64_t mh = sweet_current_task_main_macho();
		if (mh != 0) {
			abp_patch_dsc2(p, name, mh, POWERD27_RECALIBRATES, powerd27_recalibrates, dsc27_ret0_patch, "recalibration=no");
		}
	}
}

void
sweet_abp_dyld_hook(void *pv, uint64_t cache_start)
{
	proc_t p = (proc_t)pv;
	char name[32];
	proc_selfname(name, (int)sizeof(name));
	if (sweet_batt_noauth && (strcmp(name, "powerd") == 0 || strcmp(name, "Preferences") == 0)) {
		sweet_batt_noauth_apply(p, name, cache_start);
		return;
	}
	bool is_cc = (strcmp(name, "CommCenter") == 0);
	bool is_locd = (strcmp(name, "locationd") == 0);
	bool is_telephony = is_cc || (strcmp(name, "CommCenterMobileHelper") == 0) || is_locd ||
	    (strcmp(name, "abm-helper") == 0);
	if (!is_telephony) {
		return;
	}
	if (is_locd && sweet_locd_noice) {
		uint64_t mh = sweet_current_task_main_macho();
		if (mh != 0) {
			abp_patch_dsc2(p, name, mh, LOCD27_IS_ICE_OFF, locd27_is_ice_expect, dsc27_ret0_patch, "isIceModem=0");
			if (sweet_locd_qmi && (sweet_abp_flags & ABP_BIT_SERVICES)) {
				abp_patch_dsc2(p, name, mh, LOCD27_IS_QMI_OFF, locd27_is_qmi_expect, dsc27_ret1_words, "isQmiModem=1");
			}
		} else {
			printf("SWEET ABP: locationd pid %d: no main Mach-O base for isIceModem=0: refused\n", proc_selfpid());
		}
	}
	if (!(sweet_abp_flags & (ABP_BIT_SERVICES | ABP_BIT_FAKEBOOT)) || cache_start == 0) {
		return;
	}
	int pid = proc_selfpid();
	uint8_t hdr[0x20];
	uint64_t map0 = 0;
	if (copyin((user_addr_t)cache_start, hdr, sizeof(hdr)) || memcmp(hdr, "dyld_v1", 7) != 0) {
		printf("SWEET ABP: %s pid %d: no dyld cache header at 0x%llx: refused\n", name, pid, cache_start);
		if (is_cc) {
			abm_state = -1;
			abm_pid = pid;
		}
		return;
	}
	uint32_t moff;
	memcpy(&moff, hdr + 0x10, sizeof(moff));
	if (moff < 0x18 || moff > 0x1000 || copyin((user_addr_t)(cache_start + moff), &map0, sizeof(map0))) {
		printf("SWEET ABP: %s pid %d: bad mapping offset 0x%x: refused\n", name, pid, moff);
		if (is_cc) {
			abm_state = -2;
			abm_pid = pid;
		}
		return;
	}
	if (cache_start < map0) {
		printf("SWEET ABP: %s pid %d: cache_start 0x%llx < map0 0x%llx: refused\n", name, pid, cache_start, map0);
		return;
	}
	uint64_t slide = cache_start - map0;
	const struct dsc27_site *site = dsc27_d421_sites;
	uint8_t uuid[16];       /* dyld_cache_header.uuid */
	if (copyin((user_addr_t)(cache_start + 0x58), uuid, sizeof(uuid)) == 0 &&
	    memcmp(uuid, dsc27_se_uuid, sizeof(uuid)) == 0) {
		site = dsc27_se_sites;
	}

	/* Select Qualcomm Mav17 (radio=5, vendor=1) while keeping native D421AP product capabilities. */
	abp_patch_dsc2(p, name, slide, site[DSC27_GETRADIO].va, site[DSC27_GETRADIO].expect, dsc27_getradio_patch, "GetRadio=Mav17");
	abp_patch_dsc2(p, name, slide, site[DSC27_GETVENDOR].va, site[DSC27_GETVENDOR].expect, dsc27_getvendor_patch, "GetVendor=QMI");

	if (!is_cc) {
		return;
	}
	abp_patch_dsc2(p, name, slide, site[DSC27_QMUXLIMIT].va, site[DSC27_QMUXLIMIT].expect, dsc27_qmuxlimit_patch, "QMuxLimit=50");
	if (sweet_abp_single_sim) {
		abp_patch_dsc2(p, name, slide, site[DSC27_GEMINI].va, site[DSC27_GEMINI].expect, dsc27_ret0_patch, "supportsGemini=0");
		abp_patch_dsc2(p, name, slide, site[DSC27_DATASUB].va, site[DSC27_DATASUB].expect, dsc27_ret0_patch, "supportsDataSub=0");
	}
	if (!(sweet_abp_flags & ABP_BIT_FAKEBOOT)) {
		return;
	}
	abm_count++;
	if (sweet_bb & SBB_REALBOOT) {
		if (abm_skipped++ < 4) {
			printf("SWEET ABM: CommCenter pid %d: shouldBoot() left alone (sweetbb & 0x40, real boot)\n", pid);
		}
		abm_state = 3;
		abm_pid = pid;
		return;
	}
	abm_state = abp_patch_dsc2(p, name, slide, site[DSC27_SHOULDBOOT].va, site[DSC27_SHOULDBOOT].expect, dsc27_shouldboot_patch, "shouldBoot=0");
	abm_pid = pid;
}

/* ---- 1156: CommCenter data-capable (vf438) in the MAIN executable ---- */

#define CC_DATACAP_OFF          0x3cb48cULL     /* file off == unslid VA 0x1003cb48c - 0x100000000 */
#define CC_INSN_MOVW0_0         0x52800000u     /* mov w0, #0  -> not data-capable */
#define CC_INSN_MOVW0_1         0x52800020u     /* mov w0, #1  -> data-capable */

void
sweet_cc_datacap_hook(void *pv)
{
	proc_t p = (proc_t)pv;
	char name[32];
	if (!sweet_cc_datacap) {
		return;
	}
	proc_selfname(name, (int)sizeof(name));
	if (strcmp(name, "CommCenter") != 0) {
		return;
	}
	int pid = proc_selfpid();
	uint64_t mh = sweet_current_task_main_macho();
	if (mh == 0) {
		printf("SWEET CC: data-capable: pid %d: no main Mach-O base: refused\n", pid);
		return;
	}
	uint64_t fn = mh + CC_DATACAP_OFF;
	uint32_t cur = 0, back = 0;
	kern_return_t kr;
	if (copyin((user_addr_t)fn, &cur, sizeof(cur))) {
		printf("SWEET CC: data-capable: pid %d: cannot read vf438 at 0x%llx (mh 0x%llx): refused\n", pid, fn, mh);
		return;
	}
	if (cur == CC_INSN_MOVW0_1) {
		printf("SWEET CC: data-capable: pid %d: vf438 at 0x%llx already mov w0,#1\n", pid, fn);
		return;
	}
	if (cur != CC_INSN_MOVW0_0) {
		printf("SWEET CC: data-capable: pid %d: vf438 at 0x%llx is 0x%08x (expected 0x%08x): refused\n",
		    pid, fn, cur, CC_INSN_MOVW0_0);
		return;
	}
	if (!cs_allow_invalid(p)) {
		printf("SWEET CC: data-capable: pid %d: cs_allow_invalid refused: refused\n", pid);
		return;
	}
	vm_map_t map = current_map();
	uint64_t pmask = (uint64_t)vm_map_page_mask(map);
	uint64_t pg = fn & ~pmask;
	uint64_t pend = (fn + 4 + pmask) & ~pmask;
	kr = vm_map_protect(map, pg, pend, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY);
	if (kr != KERN_SUCCESS) {
		printf("SWEET CC: data-capable: pid %d: vm_protect(COPY|rw) of 0x%llx failed (%d)\n", pid, pg, kr);
		return;
	}
	uint32_t v = CC_INSN_MOVW0_1;
	int ce = copyout(&v, (user_addr_t)fn, sizeof(v));
	kr = vm_map_protect(map, pg, pend, FALSE, VM_PROT_READ | VM_PROT_EXECUTE);
	if (kr != KERN_SUCCESS) {
		kr = vm_map_protect(map, pg, pend, FALSE, VM_PROT_READ | VM_PROT_EXECUTE);
	}
	if (kr != KERN_SUCCESS) {
		kern_return_t kr_ro = vm_map_protect(map, pg, pend, FALSE, VM_PROT_READ);
		printf("SWEET CC: CRITICAL data-capable pid %d: W^X restore r-x failed (%d, ro fallback %d) at 0x%llx\n",
		    pid, kr, kr_ro, pg);
		return;
	}
	if (ce) {
		printf("SWEET CC: data-capable: pid %d: write %d failed\n", pid, ce);
		return;
	}
	vm_machine_attribute_val_t mv = MATTR_VAL_CACHE_SYNC;
	mach_vm_machine_attribute(map, fn, 4, MATTR_CACHE, &mv);
	if (copyin((user_addr_t)fn, &back, sizeof(back)) || back != CC_INSN_MOVW0_1) {
		printf("SWEET CC: data-capable: pid %d: read-back 0x%08x: patch not in place\n", pid, back);
		return;
	}
	printf("SWEET CC: data-capable: pid %d CommCenter vf438 at 0x%llx now mov w0,#1 (mh 0x%llx)\n", pid, fn, mh);
}

/* ---- sysctls ---- */

static int
sysctl_abp(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int v = (int)sweet_abp_flags, changed = 0;
	int e = sysctl_io_number(req, v, sizeof(v), &v, &changed);
	if (e == 0 && changed) {
		if (proc_suser(req->p) != 0) {
			return EPERM;
		}
		printf("SWEET ABP: kern.sweet_abp 0x%x -> adds 0x%x\n", sweet_abp_flags, (uint32_t)v);
		sweet_abp_apply((uint32_t)v & ABP_BITS_ALL);
	}
	return e;
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_abp, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_abp, "I",
    "redfin 1061/1063: AppleBasebandPCI stand-in (1 services + /dev/abpbridge, 2 fake ABM boot, 4 trace, 8 publish on wland ready, "
    "0x10 no PDPManagerBase, 0x20 un-publish on bridge close); only adds bits");

static int
sysctl_cc_datacap(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int v = sweet_cc_datacap, changed = 0;
	int e = sysctl_io_number(req, v, sizeof(v), &v, &changed);
	if (e == 0 && changed) {
		if (proc_suser(req->p) != 0) {
			return EPERM;
		}
		printf("SWEET CC: kern.sweet_cc_datacap %d -> %d\n", sweet_cc_datacap, v ? 1 : 0);
		sweet_cc_datacap = v ? 1 : 0;
	}
	return e;
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_cc_datacap, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_cc_datacap, "I",
    "redfin 1156: CommCenter data-capable gate (vf438 mov w0,#1 in the main executable); 0 off (default), 1 on");

static int
sysctl_abp_publish(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int v = SweetABPPublished(), changed = 0;
	int e = sysctl_io_number(req, v, sizeof(v), &v, &changed);
	if (e == 0 && changed) {
		if (proc_suser(req->p) != 0) {
			return EPERM;
		}
		lck_mtx_lock(&abp_lock);
		bool has_node = ab.node;
		lck_mtx_unlock(&abp_lock);
		if (!has_node) {
			return ENXIO;
		}
		lck_mtx_lock(&abp_pub_lock);
		e = SweetABPPublish(v != 0, v ? "kern.sweet_abp_publish=1" : "kern.sweet_abp_publish=0");
		lck_mtx_unlock(&abp_pub_lock);
		if (e == EALREADY) {
			e = 0;
		}
	}
	return e;
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_abp_publish, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_abp_publish, "I",
    "redfin 1063: 1 = baseband stand-ins published; write 1/0 to publish/un-publish now (debugging)");

/* 1092: the "Baseband Voice" IOService (SweetABP.cpp); needs the sweetabp services (SweetABPStart) */
static int
sysctl_bbv_service(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int v = SweetBBVPublished(), changed = 0;
	int e = sysctl_io_number(req, v, sizeof(v), &v, &changed);
	if (e == 0 && changed) {
		if (proc_suser(req->p) != 0) {
			return EPERM;
		}
		e = SweetBBVPublish(v != 0, v ? "kern.sweet_bbv_service=1" : "kern.sweet_bbv_service=0");
		if (e == EALREADY) {
			e = 0;
		}
	}
	return e;
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_bbv_service, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_bbv_service, "I",
    "redfin 1092: 1 = IOService \"Baseband Voice\" published (BasebandVoice.driver stands down at mediaserverd start); "
    "write 1/0 to publish/terminate (default 0, boot-arg sweetbbv=1)");

static int
sysctl_abp_stage(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int v = (int)sweet_abp_bootstage, changed = 0;
	int e = sysctl_io_number(req, v, sizeof(v), &v, &changed);
	if (e == 0 && changed) {
		sweet_abp_bootstage = (uint32_t)v;
		SweetABPSetBootstage((uint32_t)v);
	}
	return e;
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_abp_bootstage, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_abp_stage, "I",
    "redfin 1061: AppleBasebandPCIControl bootstage property (ABM: < 2 = down)");

static int
sysctl_abp_msg(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int v = 0, changed = 0;
	int e = sysctl_io_number(req, v, sizeof(v), &v, &changed);
	if (e == 0 && changed) {
		SweetABPMessage((uint32_t)v);
	}
	return e;
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_abp_msg, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_abp_msg, "I",
    "redfin 1061: write N = general-interest message N to AppleBasebandPCIControl's clients (experiments)");

/* 1064 */
static int
sysctl_abp_readyms(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int v = (int)sweet_abp_readyms, changed = 0;
	int e = sysctl_io_number(req, v, sizeof(v), &v, &changed);
	if (e == 0 && changed) {
		sweet_abp_readyms = v < 0 ? 0 : (uint32_t)v;
		printf("SWEET ABP: readyms = %u\n", sweet_abp_readyms);
	}
	return e;
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_abp_readyms, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_abp_readyms, "I",
    "redfin 1064: ms AppleBaseband reads as in reset after ABM starts, then 'alive' (0 = never in reset, the 1061 behaviour)");

static int
sysctl_abp_bbmsg(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int v = 0, changed = 0;
	int e = sysctl_io_number(req, v, sizeof(v), &v, &changed);
	if (e == 0 && changed) {
		uint32_t code = (uint32_t)v;
		if (v == 1) {
			code = 0xe3ff8000u;     /* reset detected */
		} else if (v == 2) {
			code = 0xe3ff8001u;     /* alive */
		}
		SweetABPBasebandMessage(code);
	}
	return e;
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_abp_bbmsg, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_abp_bbmsg, "I",
    "redfin 1064: write 1 = 'reset detected' (0xe3ff8000), 2 = 'alive' (0xe3ff8001), other N = message N to AppleBaseband's clients");

static int
sysctl_abp_stats(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	char *s = kalloc_data(2048, Z_WAITOK | Z_ZERO);
	if (s == NULL) {
		return ENOMEM;
	}
	int n = SweetABPStats(s, 2048);
	if (n < 0) {
		n = 0;
	} else if ((size_t)n >= 2048) {
		n = 2047;
	}
	lck_mtx_lock(&abp_lock);
	snprintf(s + n, 2048 - (size_t)n, " | bridge %s %s (ready %u x) queued %u B/%u rec, dropped %u (%u B), to wland %llu B, from wland %llu B"
	    " | fakeboot state %d pid %d calls %u", ab.open ? "open" : "closed", ab.ready ? "READY" : "not ready", ab.readies, ab_used(), ab.records, ab.dropped,
	    ab.dropped_bytes, ab.to_wland, ab.from_wland, abm_state, abm_pid, abm_count);
	lck_mtx_unlock(&abp_lock);
	int e = SYSCTL_OUT(req, s, strlen(s) + 1);
	kfree_data(s, 2048);
	return e;
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_abp_stats, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_abp_stats, "A",
    "redfin 1061: AppleBasebandPCI stand-in counters");
/* ---- 1071: real ABM boot (sweetbb & 0x40) knobs ---- */

static int
sysctl_abm_imglen SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	uint32_t v = os_atomic_load(&sweet_abm_imglen, relaxed);
	int e = sysctl_handle_int(oidp, &v, 0, req);
	if (e == 0 && req->newptr != USER_ADDR_NULL) {
		if (proc_suser(req->p) != 0) {
			return EPERM;
		}
		if (v < 1u || v > 0x1000u) {
			return EINVAL;
		}
		os_atomic_store(&sweet_abm_imglen, v, relaxed);
	}
	return e;
}

SYSCTL_UINT(_kern, OID_AUTO, sweet_abm_upwait_ms, CTLFLAG_RW | CTLFLAG_LOCKED, &sweet_abm_upwait_ms, 0,
    "redfin 1071: ms AppleBaseband power-on waits for kern.sweet_mdm_up == 2 under sweetbb & 0x40 (0 = no wait)");
SYSCTL_UINT(_kern, OID_AUTO, sweet_abm_img, CTLFLAG_RW | CTLFLAG_LOCKED, &sweet_abm_img, 0,
    "redfin 1071: Sahara image id the emulated target asks for (default 0x17 = RPM)");
SYSCTL_PROC(_kern, OID_AUTO, sweet_abm_imglen, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_abm_imglen, "IU",
    "redfin 1071: bytes the emulated Sahara target asks for (counted, dropped; 1..0x1000)");
SYSCTL_UINT(_kern, OID_AUTO, sweet_abm_chipid, CTLFLAG_RW | CTLFLAG_LOCKED, &sweet_abm_chipid, 0,
    "redfin 1071: chip id in the emulated BHI MSM HW ID register");
SYSCTL_UINT(_kern, OID_AUTO, sweet_abm_snum, CTLFLAG_RW | CTLFLAG_LOCKED, &sweet_abm_snum, 0,
    "redfin 1071: emulated BHI serial number register");

static int
sysctl_abm_stats(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	char *s = kalloc_data(1024, Z_WAITOK | Z_ZERO);
	if (s == NULL) {
		return ENOMEM;
	}
	int n = SweetABMStats(s, 1024);
	if (n < 0) {
		n = 0;
	} else if ((size_t)n >= 1024) {
		n = 1023;
	}
	snprintf(s + n, 1024 - (size_t)n, " | shouldBoot patch state %d (3 = skipped for real boot)", abm_state);
	int e = SYSCTL_OUT(req, s, strlen(s) + 1);
	kfree_data(s, 1024);
	return e;
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_abm_stats, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_abm_stats, "A",
    "redfin 1071: real ABM boot emulation (BHI/Sahara) state and counters");

extern int sweet_dt_baseband;
SYSCTL_INT(_kern, OID_AUTO, sweet_dt_baseband, CTLFLAG_RD | CTLFLAG_LOCKED, &sweet_dt_baseband, 0,
    "redfin 1440: 1 = IODeviceTree:/baseband node synthesized at boot (boot-arg sweetdtbb=0 to disable)");
#endif /* ARM64_BOARD_CONFIG_SWEET */
