/*
 * Weak stubs for Phase 3/4 SWEET symbols referenced by KRN-04 modules
 * (sweet_cpufreq, sweet_thermal, sweet_poke, sweet_sample) before DSP-01,
 * GPU-01, and SYS-01 land their real implementations. Each strong symbol
 * overrides its stub automatically at link time with zero stock-Apple edits.
 */
#include <pexpert/arm64/board_config.h>

#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <sys/systm.h>
#include <kern/task.h>

#define SWEET_WEAK __attribute__((weak))

SWEET_WEAK volatile int sweet_display_off = 0;
SWEET_WEAK uint32_t sweet_wake_opt = 0;
SWEET_WEAK int sweet_ui_bigcore = 0;
SWEET_WEAK int sweet_ui_rebal = 0;
SWEET_WEAK uint32_t sweet_pm_idle_flags = 0;

SWEET_WEAK uint64_t sweet_cpu_idle_abs(int cpu) { (void)cpu; return 0; }
SWEET_WEAK void sweet_ui_appmain_sync(const char *why) { (void)why; }
SWEET_WEAK void sweet_ui_bigcore_log(void) {}
SWEET_WEAK int sweet_ui_rebal_set(int value, const char *why) { (void)value; (void)why; return 0; }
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
SWEET_WEAK bool sweet_spi_route_any(uint32_t intid) { (void)intid; return false; }

SWEET_WEAK void sweet_gpu_dcvs_boost(int why) { (void)why; }
SWEET_WEAK void sweet_gpu_bus_pm_tick(void) {}
SWEET_WEAK int sweet_gpu_level_cap(unsigned max_lvl) { (void)max_lvl; return 0; }
SWEET_WEAK void sweet_gpu_irq_cmd(const char *s, const char *end) { (void)s; (void)end; }

SWEET_WEAK void sweet_fb_cmd(const char *s, const char *end) { (void)s; (void)end; }
SWEET_WEAK void sweet_motion_cmd(const char *s, const char *end) { (void)s; (void)end; }
SWEET_WEAK void sweet_files_cmd(const char *s, const char *end) { (void)s; (void)end; }
SWEET_WEAK void sweet_power_cmd(const char *s, const char *end) { (void)s; (void)end; }
SWEET_WEAK int sweet_sound_cmd(const char *s, const char *end) { (void)s; (void)end; return 0; }
SWEET_WEAK int sweet_adsp_poke(unsigned what, uint64_t a, uint64_t b) { (void)what; (void)a; (void)b; return 0; }
SWEET_WEAK int sweet_haptic_buzz(unsigned ms, unsigned strength) { (void)ms; (void)strength; return 0; }
SWEET_WEAK int sweet_torch_set(unsigned ma, unsigned ms) { (void)ma; (void)ms; return 0; }
SWEET_WEAK int sweet_cam_cmd_args(unsigned what, uint64_t a, uint64_t b, uint64_t c) { (void)what; (void)a; (void)b; (void)c; return 0; }
SWEET_WEAK int sweet_geniuart_cmd(unsigned what) { (void)what; return 0; }

SWEET_WEAK void sweet_charger_tick(void) {}
SWEET_WEAK void sweet_charger_dump(void) {}
SWEET_WEAK void sweet_charger_apsd(void) {}

SWEET_WEAK void sweet_sample_task(const char *name, int pid, task_t task) {
	(void)name; (void)pid; (void)task;
}
#endif /* ARM64_BOARD_CONFIG_SWEET */
