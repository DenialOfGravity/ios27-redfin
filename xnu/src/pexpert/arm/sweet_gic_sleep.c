/*
 * PWR-01: System-sleep GICv3 wake-SPI priority/routing helpers for SM7250 (redfin).
 *
 * Ported from ios-redfin PWR-09 (pe_fiq.c) into a SWEET-owned file so
 * pexpert/arm/pe_fiq.c stays cleanly rebaseable.
 *
 * Never disables driver SPIs in GICD_ICENABLER (disabling shared interrupts
 * breaks peripherals on wake). Instead, raises wake-enabled SPIs and the
 * local/broadcast timers to priority 0x40, routes wake SPIs to CPU 0 (MPIDR 0),
 * and sets ICC_PMR_EL1 = 0x80 so normal-priority (0xA0) SPIs stay enabled yet masked.
 */
#include <stdint.h>
#include <stdbool.h>
#include <pexpert/arm64/board_config.h>

#if defined(ARM64_BOARD_CONFIG_SWEET) && HAS_GIC_V3

#include <mach/vm_types.h>
#include <arm64/proc_reg.h>
#include <machine/atomic.h>
#include <machine/machine_routines.h>

#define GICD_ISENABLER(n)       (0x0100 + 4 * (n))
#define GICD_IPRIORITYR(n)      (0x0400 + (n))
#define GICD_IROUTER(n)         (0x6000 + 8 * (n))

#define SWEET_SYSSLEEP_WAKE_PWRKEY  (1u << 0)
#define SWEET_SYSSLEEP_WAKE_MODEM   (1u << 2)
#define SWEET_SYSSLEEP_WAKE_USB     (1u << 3)
#define SWEET_SYSSLEEP_WAKE_WLAN    (1u << 4)

extern uint32_t sweet_vtimer_intid;
extern vm_offset_t sweet_gic_gicd_base(void);
extern vm_offset_t sweet_gic_pe_base(void);
extern void sweet_gicd_rwp_wait(void);
extern void sweet_spi_mask(uint32_t intid, bool masked);
extern void sweet_gic_cpu_resume(void);

static const uint32_t sweet_syssleep_wlan_intids[] = {
	164, 113, 447, 448, 449, 118, 126, 128, 114, 151, 152, 119,
};
static const uint32_t sweet_syssleep_spis[] = {
	40,  /* broadcast timer (SPI 8) */
	261, /* IPCC (modem / ADSP) */
	272, /* USB DWC3 */
	464, /* IPA GSI: cellular data (unmasked only while sweet_ipa.c armed it for the sleep) */
	513, /* PMIC (SPMI arbiter through PDC pin 1): power key, cable plugged in */
	164, 113, 447, 448, 449, 118, 126, 128, 114, 151, 152, 119, /* WCN3990 CE */
};
#define SWEET_SYSSLEEP_SPI_COUNT (sizeof(sweet_syssleep_spis) / sizeof(sweet_syssleep_spis[0]))
static uint8_t  sweet_syssleep_saved_prio[SWEET_SYSSLEEP_SPI_COUNT];
static uint64_t sweet_syssleep_saved_route[SWEET_SYSSLEEP_SPI_COUNT];
static bool     sweet_syssleep_gic_saved;
static bool     sweet_syssleep_usb_off;

bool sweet_gic_is_wlan_intid(uint32_t intid);
bool
sweet_gic_is_wlan_intid(uint32_t intid)
{
	for (unsigned i = 0; i < sizeof(sweet_syssleep_wlan_intids) / sizeof(sweet_syssleep_wlan_intids[0]); i++) {
		if (sweet_syssleep_wlan_intids[i] == intid) {
			return true;
		}
	}
	return false;
}

static void
sweet_gicr_set_ppi_prio(uint32_t intid, uint8_t prio)
{
	vm_offset_t gicr_pe_base = sweet_gic_pe_base();
	if (!gicr_pe_base || intid >= 32) {
		return;
	}
	*(volatile uint8_t *)(gicr_pe_base + GICR_IPRIORITYR0 + intid) = prio;
	__builtin_arm_dsb(DSB_SY);
}

void sweet_gic_syssleep_enter(uint32_t wake_mask);
void
sweet_gic_syssleep_enter(uint32_t wake_mask)
{
	vm_offset_t gicd_base = sweet_gic_gicd_base();
	if (gicd_base) {
		for (unsigned i = 0; i < SWEET_SYSSLEEP_SPI_COUNT; i++) {
			uint32_t id = sweet_syssleep_spis[i];
			sweet_syssleep_saved_prio[i] = *(volatile uint8_t *)(gicd_base + GICD_IPRIORITYR(id));
			sweet_syssleep_saved_route[i] = *(volatile uint64_t *)(gicd_base + GICD_IROUTER(id));
			bool arm = false;
			if (id == 40) {
				arm = true;
			} else if (id == 261 || id == 464) {
				arm = (wake_mask & SWEET_SYSSLEEP_WAKE_MODEM) != 0;
			} else if (id == 513) {
				arm = (wake_mask & (SWEET_SYSSLEEP_WAKE_PWRKEY | SWEET_SYSSLEEP_WAKE_USB)) != 0;
			} else if (id == 272) {
				arm = (wake_mask & SWEET_SYSSLEEP_WAKE_USB) != 0;
				/*
				 * PWR-20: a cabled phone always has a USB event pending, and a pending SPI keeps CPU0 out of
				 * AOSS sleep. When USB is not a wake source, off until the wake (level: nothing is lost).
				 */
				if (!arm && (*(volatile uint32_t *)(gicd_base + GICD_ISENABLER(id / 32)) & (1u << (id % 32)))) {
					sweet_spi_mask(id, true);
					sweet_syssleep_usb_off = true;
				}
			} else {
				arm = (wake_mask & SWEET_SYSSLEEP_WAKE_WLAN) != 0;
			}
			if (arm) {
				*(volatile uint8_t *)(gicd_base + GICD_IPRIORITYR(id)) = 0x40;
				*(volatile uint64_t *)(gicd_base + GICD_IROUTER(id)) = 0ULL; /* CPU 0 (MPIDR 0) */
			}
		}
		sweet_gicd_rwp_wait();
		sweet_syssleep_gic_saved = true;
	}
	sweet_gicr_set_ppi_prio(sweet_vtimer_intid, 0x40);
	__builtin_arm_wsr64("ICC_PMR_EL1", 0x80);
	__builtin_arm_isb(ISB_SY);
}

void sweet_gic_syssleep_cpu0_reinit(void);
void
sweet_gic_syssleep_cpu0_reinit(void)
{
	sweet_gic_cpu_resume();
	sweet_gicr_set_ppi_prio(sweet_vtimer_intid, 0x40);
	__builtin_arm_wsr64("ICC_PMR_EL1", 0x80);
	__builtin_arm_isb(ISB_SY);
}

void sweet_gic_syssleep_exit(void);
void
sweet_gic_syssleep_exit(void)
{
	vm_offset_t gicd_base = sweet_gic_gicd_base();
	if (gicd_base && sweet_syssleep_gic_saved) {
		for (unsigned i = 0; i < SWEET_SYSSLEEP_SPI_COUNT; i++) {
			uint32_t id = sweet_syssleep_spis[i];
			*(volatile uint8_t *)(gicd_base + GICD_IPRIORITYR(id)) = sweet_syssleep_saved_prio[i];
			*(volatile uint64_t *)(gicd_base + GICD_IROUTER(id)) = sweet_syssleep_saved_route[i];
		}
		if (sweet_syssleep_usb_off) {
			sweet_syssleep_usb_off = false;
			sweet_spi_mask(272, false);
		}
		sweet_gicd_rwp_wait();
		sweet_syssleep_gic_saved = false;
	}
	sweet_gicr_set_ppi_prio(sweet_vtimer_intid, 0xA0);
	__builtin_arm_wsr64("ICC_PMR_EL1", 0xFF);
	__builtin_arm_isb(ISB_SY);
}

#endif /* ARM64_BOARD_CONFIG_SWEET && HAS_GIC_V3 */
