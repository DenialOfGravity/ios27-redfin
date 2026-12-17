/*
 * Remaining weak stubs for PWR-01 (SM7250 CPU idle / PSCI / AOSS system sleep).
 *
 * KRN-05 stripped all 101 overridden stubs and replaced the 13 non-power stubs with
 * real implementations (sweet_task_helpers.c, sweet_vproxy.c, pe_fiq.c) or clean
 * non-__AMP__ guards (sweet_gpool.c). Delete this file once PWR-01 lands real
 * implementations in cpu.c / IOPMrootDomain.cpp.
 */
#include <pexpert/arm64/board_config.h>

#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <stdint.h>
#include <stddef.h>

#define SWEET_WEAK __attribute__((weak))

SWEET_WEAK int sweet_idle_mode_get(void) { return 0; }
SWEET_WEAK int sweet_idle_mode_set(int mode) { (void)mode; return 0; }
SWEET_WEAK void sweet_idle_stats(char *buf, size_t len) { if (buf && len) buf[0] = '\0'; }
SWEET_WEAK int sweet_syssleep_mode_get(void) { return 0; }
SWEET_WEAK int sweet_syssleep_mode_set(int mode) { (void)mode; return 0; }
SWEET_WEAK uint32_t sweet_syssleep_wake_get(void) { return 0; }
SWEET_WEAK int sweet_syssleep_wake_set(uint32_t mask) { (void)mask; return 0; }
SWEET_WEAK int sweet_syssleep_poll_ms_get(void) { return 0; }
SWEET_WEAK int sweet_syssleep_poll_ms_set(int ms) { (void)ms; return 0; }
SWEET_WEAK uint32_t sweet_syssleep_alarm_rel_get(void) { return 0; }
SWEET_WEAK void sweet_syssleep_stats(char *buf, size_t len) { if (buf && len) buf[0] = '\0'; }
SWEET_WEAK int sweet_pm_request_sleep(void) { return 0; }
SWEET_WEAK void sweet_pm_notify_display_changed(int on) { (void)on; }

#endif /* ARM64_BOARD_CONFIG_SWEET */
