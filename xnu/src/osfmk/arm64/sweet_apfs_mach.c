/*
 * Mach-layer helpers required by the in-kernel HakiOS APFS VFS module
 * (bsd/miscfs/apfs/). Kept isolated in a Sweet-owned file so stock Apple
 * osfmk/ files stay unmodified.
 *
 * Derived from hakios-xnu-kernel (MIT / APSL-2.0):
 *   - arch/arm64/kernel/vm_bsd.c (hakios_vm_privileged)
 *   - kernel/patches/0004-mach.patch (thread_runnable_and_run_self)
 */
#include <pexpert/arm64/board_config.h>
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <kern/thread.h>
#include <kern/recount.h>
#include <kern/clock.h>
#include <machine/machine_routines.h>

bool hakios_vm_privileged(void);
void thread_runnable_and_run_self(uint64_t *runnable, uint64_t *run);

bool
hakios_vm_privileged(void)
{
	return (current_thread()->options & TH_OPT_VMPRIV) != 0;
}

void
thread_runnable_and_run_self(uint64_t *runnable, uint64_t *run)
{
	thread_t thread = current_thread();
	boolean_t istate = ml_set_interrupts_enabled(FALSE);
	uint64_t now = mach_absolute_time();

	*runnable = thread->runnable_timer.all_bits + (now - thread->runnable_timer.tstamp);
	*run = recount_current_thread_time_mach();
	ml_set_interrupts_enabled(istate);
}
#endif /* ARM64_BOARD_CONFIG_SWEET */
