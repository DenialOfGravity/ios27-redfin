/*
 * Minimal no-op stall-detector stubs for KRN-02 core boot bring-up.
 * Full stall detector (osfmk/arm64/sweet_stall.c) is deferred to SYS-01.
 */
#ifndef SWEET_STALL_H
#define SWEET_STALL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum {
	SWEET_STALL_TS = 0,
	SWEET_STALL_GOV,
	SWEET_STALL_EDGE,
	SWEET_STALL_GPU,
	SWEET_STALL_SCAN,
	SWEET_STALL_USB,
	SWEET_STALL_WLAN,
	SWEET_STALL_FB,
	SWEET_STALL_TEST,
	SWEET_STALL_N = 16
};

static inline void sweet_stall_beat(unsigned id __unused, const char *where __unused) {}
static inline void sweet_stall_idle(unsigned id __unused, const char *where __unused) {}
#define SWEET_WHERE(id, tag)    do { (void)(id); (void)(tag); } while (0)
static inline void sweet_stall_wdt_setup(volatile uint32_t *wdt __unused) {}
static inline void sweet_mmio_enter(const char *tag __unused, uint64_t pa __unused) {}
static inline void sweet_mmio_exit(void) {}

#ifdef __cplusplus
}
#endif
#endif /* SWEET_STALL_H */
