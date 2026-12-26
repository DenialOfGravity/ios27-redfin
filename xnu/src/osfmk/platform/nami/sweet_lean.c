/*
 * GPU-32: SWEET is a DEVELOPMENT kernel (its sysctls, boot-args and drivers need that) without Apple's always-on checks:
 * config/MASTER.arm64.sweet.MacOSX leaves out mach_assert, sched_hygiene_debug, lock_stats, iotracking, xnupost, ...
 * Apple never builds that mix, so a few DEVELOPMENT-only references lose their definitions. They are here.
 */
#include <pexpert/arm64/board_config.h>
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <mach_assert.h>
#include <kern/debug.h>
#include <kern/assert.h>
#include <kern/startup.h>
#include <os/atomic_private.h>
#include <machine/static_if.h>

#if !MACH_ASSERT
/* IOKit/assert.h turns MACH_ASSERT on by itself in DEVELOPMENT builds, behind the same key: off here too. */
STATIC_IF_KEY_DECLARE_TRUE(mach_assert);
STATIC_IF_KEY_DEFINE_TRUE(mach_assert);

__static_if_init_func
static void
sweet_lean_asserts_off(const char *args __unused)
{
	static_if_key_disable(mach_assert);
}
STATIC_IF_INIT(sweet_lean_asserts_off);
#endif /* !MACH_ASSERT */

#if !CONFIG_XNUPOST
void __attribute__((noreturn)) xnu_vs_xnu_panic_test(void);
void
xnu_vs_xnu_panic_test(void)
{
	panic("xnu_vs_xnu_panic_test: no xnupost in this kernel");
}
void __attribute__((noreturn)) stack_overflow_panic_test(void);
void
stack_overflow_panic_test(void)
{
	panic("stack_overflow_panic_test: no xnupost in this kernel");
}
#endif /* !CONFIG_XNUPOST */

#if !IOTRACKING
/* zone_leaks() (kern.zleak* readers): no leak scanner without iotracking, so every element counts as referenced */
void
zone_leaks_scan(uintptr_t *instances __unused, uint32_t count __unused, uint32_t zoneSize __unused, uint32_t *found)
{
	*found = 0;
}
#endif /* !IOTRACKING */
#endif /* ARM64_BOARD_CONFIG_SWEET */
