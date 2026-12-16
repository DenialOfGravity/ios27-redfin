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
SWEET_WEAK int sweet_defer_pbind = 0;
SWEET_WEAK int sweet_ui_pbind = 0;
SWEET_WEAK uint64_t sweet_xram_gpool_floor = 0;
SWEET_WEAK uint32_t sweet_pm_idle_flags = 0;
SWEET_WEAK void thread_bind_cluster_type(void *thread, char cluster_type, bool soft_bound) {
	(void)thread; (void)cluster_type; (void)soft_bound;
}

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
SWEET_WEAK int sweet_fb_early_retire = 0;
SWEET_WEAK int sweet_ubwc_disp = 0;
SWEET_WEAK int sweet_surf_coh_get(void) { return 0; }
SWEET_WEAK int sweet_gpu_pool_alloc(uint64_t bytes, uint64_t *pa) { (void)bytes; if (pa) *pa = 0; return -1; }
SWEET_WEAK bool sweet_gpu_fence_done(uint32_t fence) { (void)fence; return true; }
SWEET_WEAK int sweet_gpu_wait_fence_ns(uint32_t fence, uint64_t timeout_ns) { (void)fence; (void)timeout_ns; return 0; }
SWEET_WEAK void sweet_gpu_stats_flush(void) {}

/* Weak GPU / MDP / pacing / Phase-4 stubs overridden by GPU-01 and SYS-01. */
SWEET_WEAK int sweet_display_fit_x = 0, sweet_display_fit_y = 0, sweet_display_fit_w = 0, sweet_display_fit_h = 0;
SWEET_WEAK uint32_t sweet_vsync_idle_ms = 100, sweet_vsync_idle_pauses = 0, sweet_vsync_idle_resumes = 0, sweet_vsync_idle_held = 0;
SWEET_WEAK uint32_t sweet_fpc_tlmm_irq(void) { return 0; }
SWEET_WEAK void sweet_mesa_display(int on) { (void)on; }
SWEET_WEAK uint32_t sweet_motion_fake_holds(void) { return 0; }
SWEET_WEAK void sweet_pm_notify_display_changed(int on) { (void)on; }
SWEET_WEAK void sweet_sensors_wake(void) {}
SWEET_WEAK void sweet_surf_ledger_adjust(task_t task, int ledger_tag, int no_footprint, int64_t delta_bytes) {
	(void)task; (void)ledger_tag; (void)no_footprint; (void)delta_bytes;
}
SWEET_WEAK kern_return_t sweet_surf_resolve_owner(uint32_t port_name, int is_id_token, task_t *out_task) {
	(void)port_name; (void)is_id_token; if (out_task) *out_task = TASK_NULL; return KERN_FAILURE;
}
SWEET_WEAK int sweet_surf_task_alive(task_t t) { return t != TASK_NULL ? 1 : 0; }
SWEET_WEAK void sweet_pace_acc_read(uint64_t out[15]) { if (out) memset(out, 0, 15 * sizeof(uint64_t)); }
SWEET_WEAK uint64_t sweet_pace_cur_thread(void) { return 0; }
SWEET_WEAK void sweet_pace_sched(int on) { (void)on; }
SWEET_WEAK void sweet_pace_set_sb(int pid) { (void)pid; }
SWEET_WEAK void sweet_pace_tick_abs(uint64_t abs) { (void)abs; }
SWEET_WEAK void sweet_pace_wake_read(uint64_t out[8]) { if (out) memset(out, 0, 8 * sizeof(uint64_t)); }

SWEET_WEAK int sweet_gpu_ready(void) { return 0; }
SWEET_WEAK int sweet_gpu_cpu_flip(uint64_t pa) { (void)pa; return -1; }
SWEET_WEAK int sweet_gpu_cpu_target(uint64_t *pa, uint32_t *stride) { (void)pa; (void)stride; return -1; }
SWEET_WEAK void sweet_gpu_drop_surface(uint32_t id) { (void)id; }
SWEET_WEAK uint32_t sweet_gpu_fence_of(uint32_t id) { (void)id; return 0; }
SWEET_WEAK uint32_t sweet_gpu_fence_submitted(void) { return 0; }
SWEET_WEAK int sweet_gpu_fence_wait_soft(uint32_t fence, uint64_t ns) { (void)fence; (void)ns; return 0; }
SWEET_WEAK uint32_t sweet_gpu_flip_count(void) { return 0; }
SWEET_WEAK int sweet_gpu_flip_poll(void) { return 0; }
SWEET_WEAK int sweet_gpu_is_fb_pa(uint64_t pa) { (void)pa; return 0; }
SWEET_WEAK void sweet_gpu_layers_stats(char *buf, size_t len) { if (buf && len) buf[0] = '\0'; }
SWEET_WEAK uint64_t sweet_gpu_map_surface(uint32_t id, uint64_t pa, uint64_t len) { (void)id; (void)pa; (void)len; return 0; }
SWEET_WEAK void sweet_gpu_mdp_own(int own) { (void)own; }
SWEET_WEAK int sweet_gpu_panel_dma(uint64_t pa, uint32_t stride) { (void)pa; (void)stride; return -1; }
SWEET_WEAK void sweet_gpu_panel_reset_front(void) {}
SWEET_WEAK uint32_t sweet_gpu_panel_stride(void) { return 1080 * 4; }
SWEET_WEAK void sweet_gpu_pool_free(uint64_t pa, uint64_t bytes) { (void)pa; (void)bytes; }
SWEET_WEAK int sweet_gpu_present(uint64_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g) {
	(void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; return -1;
}
SWEET_WEAK int sweet_gpu_present_busy(void) { return 0; }
SWEET_WEAK int sweet_gpu_present_landed(void) { return 1; }
SWEET_WEAK int sweet_gpu_present_layers(const void *ls, uint32_t n) { (void)ls; (void)n; return -1; }
SWEET_WEAK int sweet_gpu_present_poll(void) { return 0; }
SWEET_WEAK uint32_t sweet_gpu_present_tag(void) { return 0; }
SWEET_WEAK int sweet_gpu_present_visible(void) { return 1; }
SWEET_WEAK uint64_t sweet_gpu_scan_pa(void) { return 0; }
SWEET_WEAK uint32_t sweet_gpu_scan_word(uint32_t off) { (void)off; return 0; }
SWEET_WEAK uint64_t sweet_gpu_scanout_front(void) { return 0; }
SWEET_WEAK int sweet_gpu_surface_slot(uint32_t id) { (void)id; return -1; }

SWEET_WEAK uint32_t sweet_mdp_rd(uint32_t off) { (void)off; return 0; }
SWEET_WEAK void sweet_mdp_wr(uint32_t off, uint32_t val) { (void)off; (void)val; }
SWEET_WEAK int sweet_mdpmmu_acquire(uint64_t pa, uint64_t len, uint32_t *iova) { (void)pa; (void)len; if (iova) *iova = 0; return -1; }
SWEET_WEAK int sweet_mdpmmu_acquire_rw(uint64_t pa, uint64_t len, uint32_t *iova) { (void)pa; (void)len; if (iova) *iova = 0; return -1; }
SWEET_WEAK int sweet_mdpmmu_active(void) { return 0; }
SWEET_WEAK void sweet_mdpmmu_disable(void) {}
SWEET_WEAK int sweet_mdpmmu_enable(void) { return -1; }
SWEET_WEAK uint32_t sweet_mdpmmu_faults(void) { return 0; }
SWEET_WEAK void sweet_mdpmmu_reap(void) {}
SWEET_WEAK void sweet_mdpmmu_release(uint32_t iova) { (void)iova; }
SWEET_WEAK void sweet_mdpmmu_status(char *buf, size_t len) { if (buf && len) buf[0] = '\0'; }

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
SWEET_WEAK int sweet_qmp_send(const char *msg) { (void)msg; return -1; }
SWEET_WEAK bool sbb_srv_lookup(uint32_t svc, uint32_t *node_out, uint32_t *port_out) {
	(void)svc; if (node_out) *node_out = 0; if (port_out) *port_out = 0; return false;
}
SWEET_WEAK int sbb_qrtr_send(uint32_t type, uint32_t src_port, uint32_t dst_node, uint32_t dst_port,
    const void *data, uint32_t len) {
	(void)type; (void)src_port; (void)dst_node; (void)dst_port; (void)data; (void)len; return -1;
}
SWEET_WEAK void sweet_ipcc_register_adsp(void (*wake_fn)(void)) { (void)wake_fn; }
SWEET_WEAK void sweet_ipcc_drain(void) {}
SWEET_WEAK bool sweet_ipcc_irq_live(void) { return false; }
SWEET_WEAK void sweet_ipcc_take_adsp(uint32_t *glink_cnt, uint32_t *smp2p_cnt) {
	if (glink_cnt) *glink_cnt = 0; if (smp2p_cnt) *smp2p_cnt = 0;
}
SWEET_WEAK bool sweet_nfc_tx_allowed(const uint8_t *tx, unsigned nt) { (void)tx; (void)nt; return true; }
SWEET_WEAK bool sweet_vproxy_prepare(int mode, uint32_t opts) { (void)mode; (void)opts; return false; }
SWEET_WEAK bool sweet_vproxy_run(void) { return false; }
SWEET_WEAK void sweet_vproxy_stop(const char *why) { (void)why; }
SWEET_WEAK void sweet_vproxy_dtmf(uint32_t low, uint32_t high) { (void)low; (void)high; }
SWEET_WEAK uint32_t sweet_vproxy_rate(void) { return 0; }
SWEET_WEAK int sweet_vproxy_muted(void) { return 0; }
SWEET_WEAK void sweet_qmux_vocoder_note(uint32_t rate_hz, int up) { (void)rate_hz; (void)up; }
SWEET_WEAK int SweetBBVPublish(bool on, const char *why) { (void)on; (void)why; return 0; }
SWEET_WEAK int SweetBBVPublished(void) { return 0; }
SWEET_WEAK int sweet_ssr_qrtr_in(uint32_t from_node, uint32_t from_port, uint32_t to_port,
    const uint8_t *data, uint32_t length) {
	(void)from_node; (void)from_port; (void)to_port; (void)data; (void)length; return 0;
}
SWEET_WEAK int sweet_dt_baseband = 0;
SWEET_WEAK uint64_t sweet_current_task_main_macho(void) { return 0; }
SWEET_WEAK void sweet_vproxy_ul_dtmf(uint32_t digit, int on) { (void)digit; (void)on; }

SWEET_WEAK void sweet_sample_task(const char *name, int pid, task_t task) {
	(void)name; (void)pid; (void)task;
}
#endif /* ARM64_BOARD_CONFIG_SWEET */
