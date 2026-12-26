/*
 * Animates the shim's boot fish while XNU and launchd start, in the framebuffer the shim drew it in. Quiet boots only.
 * AppleCLCD::present() calls sweet_bootfish_stop() before iOS's first frame; once that returns, nothing is drawn here
 * any more. The fish also stops for a panic, and after BOOTFISH_MAX frames: by then iOS is stuck, and so is the fish.
 */
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <stdatomic.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <kern/debug.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <pexpert/arm64/boot.h>
#include "sweet_bootfish_art.h"

#define BOOTFISH_MS     250
#define BOOTFISH_MAX    (90 * 1000 / BOOTFISH_MS)

extern int sweet_quiet;
extern vm_offset_t ml_io_map_wcomb(vm_offset_t phys_addr, vm_size_t size);
extern kern_return_t thread_terminate(thread_t thread);
void sweet_bootfish_stop(void);

static LCK_GRP_DECLARE(bootfish_grp, "sweet_bootfish");
static LCK_MTX_DECLARE(bootfish_mtx, &bootfish_grp);
static _Atomic int bootfish_stopped;
static uint32_t bootfish_drawn;

void
sweet_bootfish_stop(void)
{
	if (atomic_load_explicit(&bootfish_stopped, memory_order_acquire)) {
		return;
	}
	lck_mtx_lock(&bootfish_mtx);            /* waits for a frame being drawn */
	int was = atomic_exchange(&bootfish_stopped, 1);
	lck_mtx_unlock(&bootfish_mtx);
	if (!was && bootfish_drawn) {
		printf("SWEET FISH: stopped after %u frames, iOS draws now\n", bootfish_drawn);
	}
}

static void
bootfish_thread(void *arg, wait_result_t w)
{
#pragma unused(arg, w)
	const boot_args *ba = (const boot_args *)PE_state.bootArgs;
	vm_offset_t pa_fb = (vm_offset_t)ba->Video.v_baseAddr & ~(vm_offset_t)PAGE_MASK;
	uint32_t stride = (uint32_t)ba->Video.v_rowBytes;
	volatile uint32_t *fb = NULL;
	int at[BOOTFISH_CELLS] = { 0 };

	if (pa_fb != 0 && stride >= 1080 * 4 && ba->Video.v_height >= 2340) {
		fb = (volatile uint32_t *)ml_io_map_wcomb(pa_fb, round_page((vm_size_t)stride * 2340));
	}
	for (uint32_t n = 0; fb != NULL && n < BOOTFISH_MAX; n++) {
		lck_mtx_lock(&bootfish_mtx);
		bool stop = atomic_load(&bootfish_stopped) || panic_active();
		for (int i = 0; !stop && i < BOOTFISH_CELLS; i++) {
			int to = bootfish_dy[n % BOOTFISH_FRAMES][i];
			if (to != at[i]) {
				bootfish_cell(fb, stride / 4, i, at[i], to);
				at[i] = to;
			}
		}
		bootfish_drawn += !stop;
		lck_mtx_unlock(&bootfish_mtx);
		if (stop) {
			break;
		}
		assert_wait_timeout((event_t)&bootfish_drawn, THREAD_UNINT, BOOTFISH_MS, NSEC_PER_MSEC);
		thread_block(THREAD_CONTINUE_NULL);
	}
	thread_terminate(current_thread());
}

static void
bootfish_start(void)
{
	thread_t t;
	if (sweet_quiet && kernel_thread_start(bootfish_thread, NULL, &t) == KERN_SUCCESS) {
		thread_deallocate(t);
	}
}
STARTUP(EARLY_BOOT, STARTUP_RANK_MIDDLE, bootfish_start);
#endif /* ARM64_BOARD_CONFIG_SWEET */
