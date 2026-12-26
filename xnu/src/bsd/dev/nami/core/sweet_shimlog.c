/*
 * The boot shim's own log (shim/loader.c, shimlog_hand_over). The shim leaves it in the last 64 KB below
 * topOfKernelData, memory that belongs to the kernel image and is never given to the VM, so nothing has to be
 * reserved or copied. Counter values are cntpct, which starts at the reset, like the klog's time stamps.
 *   kern.sweet_shimlog        the text
 *   kern.sweet_shimlog_times  "enter_ms jump_ms": when ABL started the shim, when the shim started XNU
 */
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/sysctl.h>
#include "nami_sysctl.h"
#include <kern/startup.h>
#include <pexpert/pexpert.h>
#include <pexpert/arm64/boot.h>

extern vm_map_address_t phystokv(uint64_t pa);

#define SHIMLOG_SIZE            0x10000ULL
#define SHIMLOG_TICKS_MS        19200ULL

struct shimlog {
	char magic[8];                  /* "SWEETSHL" */
	uint32_t version, len;
	uint64_t t_enter, t_jump;
	char text[];
};

static const struct shimlog *
shimlog_get(void)
{
	const boot_args *ba = (const boot_args *)PE_state.bootArgs;
	if (ba == NULL || ba->topOfKernelData < ba->physBase + SHIMLOG_SIZE) {
		return NULL;
	}
	const struct shimlog *h = (const struct shimlog *)phystokv(ba->topOfKernelData - SHIMLOG_SIZE);
	if (memcmp(h->magic, "SWEETSHL", sizeof(h->magic)) != 0 || h->version != 1 ||
	    h->len > SHIMLOG_SIZE - sizeof(*h) - 1) {
		return NULL;                    /* booted by an older shim */
	}
	return h;
}

static int
sysctl_sweet_shimlog SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	const struct shimlog *h = shimlog_get();
	if (h == NULL) {
		return SYSCTL_OUT(req, "", 1);
	}
	int error = SYSCTL_OUT(req, h->text, h->len);
	return error ? error : SYSCTL_OUT(req, "", 1);
}
SYSCTL_PROC(_nami_debug, OID_AUTO, shimlog, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, 0, 0,
    sysctl_sweet_shimlog, "A", "KRN-16: the boot shim's log of this boot");

static int
sysctl_sweet_shimlog_times SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	const struct shimlog *h = shimlog_get();
	char buf[64] = "";
	if (h != NULL) {
		snprintf(buf, sizeof(buf), "%llu %llu", h->t_enter / SHIMLOG_TICKS_MS, h->t_jump / SHIMLOG_TICKS_MS);
	}
	return SYSCTL_OUT(req, buf, strlen(buf) + 1);
}
SYSCTL_PROC(_nami_debug, OID_AUTO, shimlog_times, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, 0, 0,
    sysctl_sweet_shimlog_times, "A", "KRN-16: shim entered, XNU started (ms since reset)");

static void
shimlog_announce(void)
{
	const struct shimlog *h = shimlog_get();
	if (h == NULL) {
		printf("SWEET SHIM: no log handed over (older shim)\n");
		return;
	}
	printf("SWEET SHIM: entered at %llu ms, started XNU at %llu ms (%llu ms), log %u bytes (kern.sweet_shimlog)\n",
	    h->t_enter / SHIMLOG_TICKS_MS, h->t_jump / SHIMLOG_TICKS_MS,
	    (h->t_jump - h->t_enter) / SHIMLOG_TICKS_MS, h->len);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_MIDDLE, shimlog_announce);
#endif /* ARM64_BOARD_CONFIG_SWEET */
