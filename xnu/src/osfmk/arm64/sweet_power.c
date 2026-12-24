/*
 * PWR-01: SM7250 (Pixel 5 / redfin) PSCI CPU idle and AOSS system sleep.
 *
 * Ported from ios-redfin (0965 / 1302 / 1621 / PWR-09 / PWR-11 / PWR-13 / PWR-14)
 * into a SWEET-owned module so Apple's osfmk/arm64/cpu.c stays cleanly rebaseable.
 *
 * CPU idle (kern.sweet_idle, boot-arg sweetidle, default 0 during bring-up; 0..5):
 *   0 = WFI only
 *   1 = PSCI core power collapse (0x40000003) on CPUs 1..7
 *   2 = PSCI rail power collapse (0x40000004) on CPUs 1..7
 *   3 = + CPU0 collapse
 *   4 = + cluster collapse (0x41002244) when all CPUs idle
 *   5 = + AOSS idle sleep (0x4100c244) + RPMh sleep-set switch
 *
 * System sleep (kern.sweet_syssleep, boot-arg sweetsyssleep, default 0; 0..3):
 *   0 = off (IOPMrootDomain refuses sleep)
 *   1 = WFI sleep on CPU0 (CPUs 1..7 PSCI CPU_OFF)
 *   2 = PSCI Cluster PC (0x41002244) on CPU0 (WFI fallback)
 *   3 = PSCI AOSS Sleep (0x4100c244) + RPMh SLEEP/WAKE TCS flush on CPU0 (WFI fallback)
 */
#include <pexpert/arm64/board_config.h>

#if defined(ARM64_BOARD_CONFIG_SWEET)

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <kern/clock.h>
#include <kern/cpu_number.h>
#include <kern/misc_protos.h>
#include <kern/processor.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <kern/timer_queue.h>
#include <mach/mach_time.h>
#include <machine/atomic.h>
#include <arm/caches_internal.h>
#include <arm/cpu_data.h>
#include <arm/cpu_data_internal.h>
#include <arm/cpu_internal.h>
#include <arm/cpu_topology.h>
#include <arm/machine_cpu.h>
#include <arm/machine_routines.h>
#include <arm/misc_protos.h>
#include <arm/rtclock.h>
#include <arm64/proc_reg.h>
#include <vm/pmap.h>
#include <pexpert/pexpert.h>

#define SWEET_IDLE_PC            0x40000003u
#define SWEET_IDLE_RAIL_PC       0x40000004u
#define SWEET_IDLE_CLUSTER_PC    0x41002244u
#define SWEET_IDLE_AOSS_SLEEP    0x4100c244u

#define SWEET_BC_CTL_PA          0x17c20000u    /* CNTCTLBase */
#define SWEET_BC_FRAME_PA        0x17c21000u    /* frame 0 CNTBase */
#define SWEET_BC_INTID           (32u + 8u)     /* frame 0 physical timer, SPI 8, level */
#define SWEET_BC_CVAL_LO         0x20u
#define SWEET_BC_CVAL_HI         0x24u
#define SWEET_BC_CTL             0x2cu          /* bit 0 enable, 1 mask, 2 status */

#define SWEET_SYSSLEEP_WAKE_PWRKEY  (1u << 0)
#define SWEET_SYSSLEEP_WAKE_ALARM   (1u << 1)
#define SWEET_SYSSLEEP_WAKE_MODEM   (1u << 2)
#define SWEET_SYSSLEEP_WAKE_USB     (1u << 3)
#define SWEET_SYSSLEEP_WAKE_WLAN    (1u << 4)
#define SWEET_SYSSLEEP_WAKE_ALL     0x1fu

#define SWEET_WAKE_NONE          0u
#define SWEET_WAKE_PWRKEY        1u
#define SWEET_WAKE_ALARM         2u
#define SWEET_WAKE_MODEM         3u
#define SWEET_WAKE_USB           4u
#define SWEET_WAKE_WLAN          5u
#define SWEET_WAKE_OTHER         6u
#define SWEET_WAKE_DATA          7u     /* PWR-22: cellular data (IPA GSI, INTID 464) */

#define SWEET_PMIC_INTID         513u    /* PWR-20: SPMI PMIC interrupt (PDC pin 1), sweet_keys.c */

#define SWEET_PSCI_CPU_OFF       0x84000002ULL
#define SWEET_PSCI_AFFINITY_INFO 0xC4000004ULL

extern uint64_t wake_abstime;
extern vm_address_t start_cpu_paddr;
extern void sweet_secondary_entry(void);
extern void sweet_syssleep_psci_resume_entry(void);
extern int64_t sweet_syssleep_psci_suspend(uint32_t state, uint64_t entry_pa,
    uint64_t context_id, uint64_t *ctx_buf);
extern void sweet_gic_cpu_resume(void);
extern void sweet_gic_syssleep_enter(uint32_t wake_mask);
extern void sweet_gic_syssleep_cpu0_reinit(void);
extern void sweet_gic_syssleep_exit(void);
extern bool sweet_gic_is_wlan_intid(uint32_t intid);
extern bool sweet_spi_attach(uint32_t intid, bool edge, void (*fn)(void *arg), void *arg);
extern void sweet_rpmh_sw_pre_collapse(void);
extern int sweet_rpmh_sw_syssleep_flush(void);
extern bool sweet_keys_power_pressed_nosleep(void);
extern void sweet_keys_mark_wake_pending(bool tap);
extern bool sweet_keys_syssleep_arm(void);              /* PWR-20 */
extern unsigned sweet_keys_syssleep_check(void);
extern bool sweet_keys_syssleep_late_press(void);
extern uint64_t sweet_keys_test_due(void);
extern void sweet_spi_mask(uint32_t intid, bool masked);
extern bool sweet_ipcc_pending_nosleep(void);
extern void sweet_ipcc_syssleep_enter(void);
extern void sweet_ipcc_syssleep_exit(void);
extern bool sweet_ipa_syssleep_enter(void);     /* PWR-22 (sweet_ipa.c) */
extern void sweet_ipa_syssleep_exit(void);
extern bool sweet_wdt_pet_nosleep(void);
extern void sweet_pm_notify_syssleep_changed(void);
extern uint32_t sweet_vtimer_intid;
extern int sweet_tb24;
extern volatile uint64_t sweet_sleep_on_ac_end;         /* PWR-20: sweet_cpufreq.c */

/* Saved callee-saved registers + SP + TPIDR_EL1 for PSCI resume in sweet_power_asm.s */
uint64_t sweet_syssleep_ctx[16] __attribute__((aligned(64)));
static uint8_t sweet_syssleep_tramp_stack[2048] __attribute__((aligned(64)));

static volatile int sweet_idle_on;
static int sweet_idle_err;
static uint64_t sweet_idle_entry_pa;
static uint64_t sweet_idle_min_abs[MAX_CPUS], sweet_idle_exit_abs[MAX_CPUS];
static uint64_t sweet_idle_rail_min_abs[MAX_CPUS], sweet_idle_rail_exit_abs[MAX_CPUS];
static vm_offset_t sweet_bc;
static uint64_t sweet_idle_deadline[MAX_CPUS];  /* abs: when a sleeping CPU must be woken; 0 = awake */
static uint64_t sweet_bc_armed;
static _Atomic uint32_t sweet_bc_lock;
static uint64_t sweet_idle_enters[MAX_CPUS], sweet_idle_rail[MAX_CPUS];
static uint64_t sweet_idle_resumes[MAX_CPUS], sweet_idle_early[MAX_CPUS];
static uint64_t sweet_bc_fires, sweet_bc_kicks;
static uint64_t sweet_idle_cl_min_abs, sweet_idle_aoss_min_abs, sweet_idle_cl_exit_abs;
static uint32_t sweet_idle_mask, sweet_idle_all_mask;
static uint64_t sweet_idle_cpu0_res, sweet_idle_cl_enters, sweet_idle_aoss_enters;
static uint64_t sweet_idle_cl_res, sweet_idle_aoss_res, sweet_idle_denied;
static uint64_t sweet_idle_all8, sweet_idle_max_cre_us;
static uint32_t sweet_idle_req_state[MAX_CPUS];
static int64_t sweet_psci_smode_feat, sweet_psci_smode_rc;

static volatile int sweet_syssleep_on;
static bool sweet_syssleep_inited;
static volatile uint32_t sweet_syssleep_wake_mask = SWEET_SYSSLEEP_WAKE_ALL;
static volatile int sweet_syssleep_poll_ms;     /* PWR-20: 0: the PMIC interrupt reports the key; 200 without it */
static volatile uint64_t sweet_syssleep_alarm_hw;    /* absolute CNTVCT_EL0 deadline, 0 = none */
static volatile uint32_t sweet_syssleep_rel_alarm_s; /* relative alarm from sleep entry, 0 = none */

static uint64_t syssleep_cnt, syssleep_total_ms, syssleep_last_ms;
static uint32_t syssleep_last_wake, syssleep_last_intid;
static uint64_t syssleep_w_pwr, syssleep_w_alm, syssleep_w_ipcc, syssleep_w_usb, syssleep_w_wlan, syssleep_w_other, syssleep_w_data;
static uint64_t syssleep_psci_aoss, syssleep_psci_cl, syssleep_wfi_iters, syssleep_psci_denied, syssleep_psci_err;
static uint64_t syssleep_psci_skip;        /* PWR-11: PSCI skipped, non-wake interrupt pending -> WFI */
static uint32_t syssleep_last_nonwake;     /* PWR-11: INTID of the last pending non-wake interrupt */
static uint64_t syssleep_wdt_off;          /* PWR-13: sleep-loop pets that found the watchdog disabled */
static int syssleep_last_psci_err;
static uint64_t syssleep_cpu_off_err, syssleep_cpu_on_err, syssleep_aff_to, syssleep_rpmh_flushes;

/*
 * PWR-20: the last sleeps, for kern.sweet_syssleep_log. All times are ml_get_hwclock() (keeps counting in sleep).
 * timer_us: how long the loop's own timer still had to run when CPU0 came back: > 0 = the interrupt itself ended
 * the sleep, <= 0 = it was found when the timer (key poll / watchdog pet) fired.
 */
#define SWEET_SLOG_N    16u
enum { SWEET_STAGE_ROOT, SWEET_STAGE_KEY, SWEET_STAGE_DISP, SWEET_STAGE_PANEL, SWEET_STAGE_COUNT };
static struct sweet_slog {
	uint64_t start, wake, due;
	int64_t  timer_us;
	uint32_t slept_ms, reason, intid, aoss, wfi;
	uint64_t stage[SWEET_STAGE_COUNT];
} sweet_slog[SWEET_SLOG_N];
static volatile uint32_t sweet_slog_next;       /* sleeps logged; the newest is [next - 1] */

/* First time each stage is reached after the newest wake: root domain, key event, display power on, panel lit. */
void sweet_wake_stage(int stage);
void
sweet_wake_stage(int stage)
{
	uint32_t n = sweet_slog_next;
	if (n == 0 || stage < 0 || stage >= SWEET_STAGE_COUNT) {
		return;
	}
	struct sweet_slog *e = &sweet_slog[(n - 1) % SWEET_SLOG_N];
	if (e->stage[stage] == 0) {
		e->stage[stage] = ml_get_hwclock();
	}
}

static int64_t
sweet_hw_us(uint64_t from, uint64_t to)
{
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(to >= from ? to - from : from - to, &ns);
	return to >= from ? (int64_t)(ns / NSEC_PER_USEC) : -(int64_t)(ns / NSEC_PER_USEC);
}

static int64_t
sweet_psci(uint64_t fn, uint64_t a1, uint64_t a2, uint64_t a3)
{
	register uint64_t x0 __asm__("x0") = fn;
	register uint64_t x1 __asm__("x1") = a1;
	register uint64_t x2 __asm__("x2") = a2;
	register uint64_t x3 __asm__("x3") = a3;
	__asm__ volatile ("smc #0"
	    : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
	    :
	    : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
	      "x12", "x13", "x14", "x15", "x16", "x17", "cc", "memory");
	return (int64_t)(int32_t)x0;
}

boolean_t sweet_cpu_signal_is_enabled(unsigned int cpu);
boolean_t
sweet_cpu_signal_is_enabled(unsigned int cpu)
{
	if (cpu >= MAX_CPUS) {
		return FALSE;
	}
	cpu_data_t *cdp = CpuDataEntries[cpu].cpu_data_vaddr;
	return cdp != NULL && !(os_atomic_load(&cdp->cpu_signal, acquire) & SIGPdisabled);
}

int32_t sweet_psci_affinity_info(uint64_t mpidr);
int32_t
sweet_psci_affinity_info(uint64_t mpidr)
{
	return (int32_t)sweet_psci(SWEET_PSCI_AFFINITY_INFO, mpidr, 0, 0);
}

static void
sweet_bc_lock_take(void)
{
	while (!os_atomic_cmpxchg(&sweet_bc_lock, 0, 1, acquire)) {
		while (os_atomic_load(&sweet_bc_lock, relaxed)) {
			;
		}
	}
}

static void
sweet_bc_lock_drop(void)
{
	os_atomic_store(&sweet_bc_lock, 0, release);
}

static void
sweet_bc_wr(uint32_t off, uint32_t v)
{
	__builtin_arm_dmb(DMB_OSHST);
	*(volatile uint32_t *)(sweet_bc + off) = v;
	__builtin_arm_dsb(DSB_OSH);
}

static uint64_t
sweet_bc_read_cnt(void)
{
	if (!sweet_bc) {
		return 0;
	}
	uint32_t hi1, lo, hi2;
	do {
		hi1 = *(volatile uint32_t *)(sweet_bc + 0x04);
		lo  = *(volatile uint32_t *)(sweet_bc + 0x00);
		hi2 = *(volatile uint32_t *)(sweet_bc + 0x04);
	} while (hi1 != hi2);
	return ((uint64_t)hi1 << 32) | lo;
}

static inline uint64_t
sweet_bc_abs_to_hw(uint64_t d_abs)
{
	if (!sweet_tb24) {
		return d_abs;
	}
	/* Convert 24 MHz delta to 19.2 MHz QTimer ticks (4/5, rounded up, overflow-free). */
	uint64_t q = d_abs / 5;
	uint64_t r = d_abs % 5;
	return q * 4 + (r * 4 + 4) / 5;
}

/* Lock held: arm the broadcast timer at the earliest sleeper deadline (or stop it). */
static void
sweet_bc_program_locked(void)
{
	uint64_t min = EndOfAllTime;
	for (unsigned i = 0; i < MAX_CPUS; i++) {
		if (sweet_idle_deadline[i] && sweet_idle_deadline[i] < min) {
			min = sweet_idle_deadline[i];
		}
	}
	if (min == sweet_bc_armed) {
		return;
	}
	sweet_bc_wr(SWEET_BC_CTL, 0);
	sweet_bc_armed = min;
	if (min == EndOfAllTime) {
		return;
	}
	uint64_t now_abs = mach_absolute_time();
	uint64_t cnt = sweet_bc_read_cnt();
	uint64_t hw = (min <= now_abs) ? cnt : cnt + sweet_bc_abs_to_hw(min - now_abs);
	sweet_bc_wr(SWEET_BC_CVAL_LO, (uint32_t)hw);
	sweet_bc_wr(SWEET_BC_CVAL_HI, (uint32_t)(hw >> 32));
	sweet_bc_wr(SWEET_BC_CTL, 1);
}

/* Reprogram any active broadcast timer deadline after cpu_timebase_init(FALSE) shifts rtclock_base_abstime. */
void sweet_bc_resync_offset(void);
void
sweet_bc_resync_offset(void)
{
	if (!sweet_bc) {
		return;
	}
	sweet_bc_lock_take();
	sweet_bc_armed = 1;     /* force a reprogram against current mach_absolute_time() / cnt */
	sweet_bc_program_locked();
	sweet_bc_lock_drop();
}

/* The broadcast timer's interrupt (CPU0): wake every sleeper whose deadline has come. */
static void
sweet_bc_fire(void *arg __unused)
{
	uint64_t now = mach_absolute_time() + sweet_idle_exit_abs[0] / 32;    /* ~30 us slack */
	uint32_t kick = 0;
	sweet_bc_lock_take();
	sweet_bc_wr(SWEET_BC_CTL, 0);   /* level interrupt: drop it */
	sweet_bc_armed = 0;
	sweet_bc_fires++;
	for (unsigned i = 0; i < MAX_CPUS; i++) {
		if (sweet_idle_deadline[i] && sweet_idle_deadline[i] <= now) {
			sweet_idle_deadline[i] = 0;
			kick |= 1u << i;
		}
	}
	sweet_bc_armed = 1;     /* force a reprogram */
	sweet_bc_program_locked();
	sweet_bc_lock_drop();
	unsigned me = (unsigned)cpu_number();
	for (unsigned i = 0; i < MAX_CPUS; i++) {
		if ((kick & (1u << i)) && i != me) {
			sweet_bc_kicks++;
			(void)cpu_signal(cpu_datap((int)i), SIGPnop, NULL, NULL);
		}
	}
}

/* From cpu_idle() with interrupts masked; true if the CPU idled (and woke) without WFI. */
extern volatile int sweet_pmu_on;       /* GPU-32: bsd/dev/sweet_pmu.c */
extern void sweet_pmu_idle(void);
extern void sweet_pmu_resume(void);
bool sweet_idle_enter(cpu_data_t *cdp);
bool
sweet_idle_enter(cpu_data_t *cdp)
{
	int mode = sweet_idle_on;
	unsigned cpu = cdp->cpu_number;
	if (!mode || (cpu == 0 && mode < 3) || cpu >= MAX_CPUS) {
		return false;
	}
	uint64_t now = mach_absolute_time(), pop = cdp->rtcPop;
	if (pop <= now) {
		return false;
	}
	uint64_t rem = pop - now, exit_abs;
	uint32_t state;
	if (mode >= 2 && rem >= sweet_idle_rail_min_abs[cpu]) {
		state = SWEET_IDLE_RAIL_PC;
		exit_abs = sweet_idle_rail_exit_abs[cpu];
		sweet_idle_rail[cpu]++;
	} else if (rem >= sweet_idle_min_abs[cpu]) {
		state = SWEET_IDLE_PC;
		exit_abs = sweet_idle_exit_abs[cpu];
		sweet_idle_enters[cpu]++;
	} else {
		return false;
	}
	sweet_bc_lock_take();
	sweet_idle_deadline[cpu] = pop - exit_abs;     /* wake early by the exit latency */
	sweet_idle_mask |= (1u << cpu);
	if (mode >= 3 && sweet_idle_all_mask && sweet_idle_mask == sweet_idle_all_mask) {
		sweet_idle_all8++;
		uint64_t earliest = EndOfAllTime;
		for (unsigned i = 0; i < MAX_CPUS; i++) {
			if (sweet_idle_deadline[i] && sweet_idle_deadline[i] < earliest) {
				earliest = sweet_idle_deadline[i];
			}
		}
		if (earliest > now) {
			uint64_t cre = earliest - now;
			uint64_t cre_ns = 0;
			absolutetime_to_nanoseconds(cre, &cre_ns);
			uint64_t cre_us = cre_ns / NSEC_PER_USEC;
			if (cre_us > sweet_idle_max_cre_us) {
				sweet_idle_max_cre_us = cre_us;
			}
			if (mode >= 5 && cre >= sweet_idle_aoss_min_abs) {
				state = SWEET_IDLE_AOSS_SLEEP;
				sweet_idle_aoss_enters++;
			} else if (mode >= 4 && cre >= sweet_idle_cl_min_abs) {
				state = SWEET_IDLE_CLUSTER_PC;
				sweet_idle_cl_enters++;
			}
		}
	}
	sweet_idle_req_state[cpu] = state;
	sweet_bc_program_locked();
	sweet_bc_lock_drop();
	if (state == SWEET_IDLE_AOSS_SLEEP) {
		sweet_rpmh_sw_pre_collapse();
	}
	if (__improbable(sweet_pmu_on)) {
		sweet_pmu_idle();       /* GPU-32: a collapse loses the counters */
	}
	__builtin_arm_dsb(DSB_SY);
	int64_t rc = sweet_psci(0xC4000001ULL, state, sweet_idle_entry_pa, cpu);
	/* Back here: the core did not power down (a wake-up was pending), or an error. */
	sweet_bc_lock_take();
	sweet_idle_req_state[cpu] = 0;
	sweet_idle_mask &= ~(1u << cpu);
	sweet_idle_deadline[cpu] = 0;
	sweet_bc_program_locked();
	sweet_bc_lock_drop();
	if (rc != 0) {
		if (rc == -3 && (state == SWEET_IDLE_CLUSTER_PC || state == SWEET_IDLE_AOSS_SLEEP)) {
			sweet_idle_denied++;
			return false;
		}
		sweet_idle_err = (int)rc;
		if (state == SWEET_IDLE_AOSS_SLEEP) {
			sweet_idle_on = 4;
		} else if (state == SWEET_IDLE_CLUSTER_PC) {
			sweet_idle_on = 3;
		} else {
			sweet_idle_on = 0;
		}
		return false;
	}
	sweet_idle_early[cpu]++;
	return true;
}

/* arm_init_idle_cpu() after a power collapse: the GIC CPU interface and the timer are per core. */
void sweet_idle_resume(cpu_data_t *cdp);
void
sweet_idle_resume(cpu_data_t *cdp)
{
	unsigned cpu = cdp->cpu_number;
	sweet_gic_cpu_resume();
	if (__improbable(sweet_pmu_on)) {
		sweet_pmu_resume();
	}
	if (cpu < MAX_CPUS && sweet_bc) {
		sweet_bc_lock_take();
		uint32_t req_st = sweet_idle_req_state[cpu];
		sweet_idle_req_state[cpu] = 0;
		sweet_idle_mask &= ~(1u << cpu);
		sweet_idle_deadline[cpu] = 0;
		sweet_bc_program_locked();
		sweet_bc_lock_drop();
		sweet_idle_resumes[cpu]++;
		if (cpu == 0) {
			sweet_idle_cpu0_res++;
		}
		if (req_st == SWEET_IDLE_CLUSTER_PC) {
			sweet_idle_cl_res++;
		} else if (req_st == SWEET_IDLE_AOSS_SLEEP) {
			sweet_idle_aoss_res++;
		}
	}
	cdp->rtcPop = EndOfAllTime;
	timer_resync_deadlines();
}

/* Called once from the SweetCPU startup thread when every CPU is up. */
void sweet_idle_setup(void);
void
sweet_idle_setup(void)
{
	unsigned want = 2;      /* PWR-01: default PSCI rail-PC on CPUs 1..7 (override via sweetidle=N or kern.sweet_idle) */
	PE_parse_boot_argn("sweetidle", &want, sizeof(want));
	if (want > 5) {
		want = 2;
	}
	int64_t feat = sweet_psci(0x8400000AULL, 0xC4000001ULL, 0, 0);  /* PSCI_FEATURES(CPU_SUSPEND) */
	sweet_psci_smode_feat = sweet_psci(0x8400000AULL, 0x8400000FULL, 0, 0); /* PSCI_FEATURES(SET_SUSPEND_MODE) */
	sweet_psci_smode_rc = (sweet_psci_smode_feat == 0) ? sweet_psci(0x8400000FULL, 1, 0, 0) : -1;
	printf("SWEET IDLE: PSCI_FEATURES(CPU_SUSPEND) = %lld, SET_SUSPEND_MODE feat=%lld rc=%lld\n",
	    feat, sweet_psci_smode_feat, sweet_psci_smode_rc);
	if (feat < 0) {
		return;
	}
	/* the broadcast timer's interrupt must reach CPU0 */
	thread_bind(master_processor);
	thread_block(THREAD_CONTINUE_NULL);
	vm_offset_t ctl = ml_io_map(SWEET_BC_CTL_PA, 0x1000);
	sweet_bc = ml_io_map(SWEET_BC_FRAME_PA, 0x1000);
	if (!ctl || !sweet_bc) {
		printf("SWEET IDLE: timer map failed\n");
		sweet_bc = 0;
		goto out;
	}
	uint32_t tidr = *(volatile uint32_t *)(ctl + 0x08), acr0 = *(volatile uint32_t *)(ctl + 0x40);
	*(volatile uint32_t *)(ctl + 0x40) = 0x3f;      /* CNTACR0: RPCT RVCT RFRQ RVOFF RWVT RWPT (as Linux) */
	__builtin_arm_dsb(DSB_OSH);
	uint32_t acr = *(volatile uint32_t *)(ctl + 0x40);
	*(volatile uint32_t *)(sweet_bc + SWEET_BC_CTL) = 0;
	uint32_t lo = *(volatile uint32_t *)(sweet_bc + 0x00), hi = *(volatile uint32_t *)(sweet_bc + 0x04);
	uint64_t cnt = ((uint64_t)hi << 32) | lo;
	printf("SWEET IDLE: timer-mem CNTTIDR %x CNTACR0 %x -> %x, frame0 CNTFRQ %u count %llx, tb24 %d, cpu%d\n",
	    tidr, acr0, acr, *(volatile uint32_t *)(sweet_bc + 0x10), cnt, sweet_tb24, cpu_number());
	if ((acr & 0x21) != 0x21 || cnt == 0 || cpu_number() != 0) {
		printf("SWEET IDLE: no usable broadcast timer: power collapse stays off\n");
		sweet_bc = 0;
		goto out;
	}
	if (!sweet_spi_attach(SWEET_BC_INTID, false, sweet_bc_fire, NULL)) {
		printf("SWEET IDLE: SPI %u attach failed\n", SWEET_BC_INTID);
		sweet_bc = 0;
		goto out;
	}
	for (unsigned i = 0; i < MAX_CPUS; i++) {
		/* lpm-levels "pc": min 1774 / 2207 us, exit 901 / 1244 us; "rail-pc": min 4001 / 5555 us, exit 915 / 1854 us */
		nanoseconds_to_absolutetime((i >= 6 ? 2207ULL : 1774ULL) * NSEC_PER_USEC, &sweet_idle_min_abs[i]);
		nanoseconds_to_absolutetime((i >= 6 ? 1244ULL : 901ULL) * NSEC_PER_USEC, &sweet_idle_exit_abs[i]);
		nanoseconds_to_absolutetime((i >= 6 ? 5555ULL : 4001ULL) * NSEC_PER_USEC, &sweet_idle_rail_min_abs[i]);
		nanoseconds_to_absolutetime((i >= 6 ? 1854ULL : 915ULL) * NSEC_PER_USEC, &sweet_idle_rail_exit_abs[i]);
	}
	nanoseconds_to_absolutetime(4000ULL * NSEC_PER_USEC, &sweet_idle_cl_min_abs);
	nanoseconds_to_absolutetime(6000ULL * NSEC_PER_USEC, &sweet_idle_aoss_min_abs);
	nanoseconds_to_absolutetime(3000ULL * NSEC_PER_USEC, &sweet_idle_cl_exit_abs);
	sweet_idle_all_mask = (real_ncpus > 0 && real_ncpus <= MAX_CPUS) ? ((1u << real_ncpus) - 1u) : 0xFFu;
	CleanPoC_DcacheRegion_Force((vm_offset_t)&BootCpuData, sizeof(cpu_data_t));
	__builtin_arm_dsb(DSB_SY);
	sweet_idle_entry_pa = ml_static_vtop((vm_offset_t)&sweet_secondary_entry);
	__builtin_arm_dmb(DMB_ISH);
	sweet_idle_on = (int)want;
	printf("SWEET IDLE: power collapse %s (mode %d, state %#x, entry %#llx)\n",
	    want ? "on" : "off", (int)want, want >= 2 ? SWEET_IDLE_RAIL_PC : SWEET_IDLE_PC, sweet_idle_entry_pa);
out:
	thread_bind(PROCESSOR_NULL);
	thread_block(THREAD_CONTINUE_NULL);
}

int sweet_idle_mode_get(void);
int
sweet_idle_mode_get(void)
{
	return sweet_idle_on;
}

int sweet_idle_mode_set(int mode);
int
sweet_idle_mode_set(int mode)
{
	if (mode < 0 || mode > 5) {
		return -1;
	}
	if (mode > 0 && (!sweet_bc || !sweet_idle_entry_pa)) {
		return -2;
	}
	__builtin_arm_dmb(DMB_ISH);
	sweet_idle_on = mode;
	printf("SWEET IDLE: mode=%d\n", mode);
	return 0;
}

/* For the 5 s "SWEET CPUFREQ:" line. */
void sweet_idle_stats(char *buf, size_t len);
void
sweet_idle_stats(char *buf, size_t len)
{
	uint64_t e = 0, rl = 0, r = 0, x = 0;
	for (unsigned i = 0; i < MAX_CPUS; i++) {
		e += sweet_idle_enters[i];
		rl += sweet_idle_rail[i];
		r += sweet_idle_resumes[i];
		x += sweet_idle_early[i];
	}
	snprintf(buf, len, "idle m%d: p%llu rl%llu res%llu bc%llu/%llu c0:%llu a8:%llu/%lluus cl:%llu/%llu ao:%llu/%llu d%llu e%llu sm%lld err%d",
	    sweet_idle_on, e, rl, r, sweet_bc_fires, sweet_bc_kicks, sweet_idle_cpu0_res, sweet_idle_all8, sweet_idle_max_cre_us,
	    sweet_idle_cl_res, sweet_idle_cl_enters, sweet_idle_aoss_res, sweet_idle_aoss_enters,
	    sweet_idle_denied, x, sweet_psci_smode_rc, sweet_idle_err);
}

void sweet_syssleep_note_cpu_on_err(void);
void
sweet_syssleep_note_cpu_on_err(void)
{
	os_atomic_inc(&syssleep_cpu_on_err, relaxed);
}

int sweet_syssleep_mode_get(void);
int
sweet_syssleep_mode_get(void)
{
	if (!sweet_syssleep_inited) {
		int want = 3;   /* PWR-01: default PSCI AOSS sleep (override via sweetsyssleep=N or kern.sweet_syssleep) */
		(void)PE_parse_boot_argn("sweetsyssleep", &want, sizeof(want));
		if (want < 0 || want > 3) {
			want = 0;
		}
		sweet_syssleep_on = want;
		sweet_syssleep_inited = true;
	}
	return sweet_syssleep_on;
}

int sweet_syssleep_mode_set(int mode);
int
sweet_syssleep_mode_set(int mode)
{
	if (mode < 0 || mode > 3) {
		return -1;
	}
	sweet_syssleep_inited = true;
	__builtin_arm_dmb(DMB_ISH);
	sweet_syssleep_on = mode;
	printf("SWEET SYSSLEEP: mode=%d (wake_mask=%#x poll_ms=%d)\n",
	    mode, sweet_syssleep_wake_mask, sweet_syssleep_poll_ms);
	sweet_pm_notify_syssleep_changed();
	return 0;
}

uint32_t sweet_syssleep_wake_get(void);
uint32_t
sweet_syssleep_wake_get(void)
{
	return sweet_syssleep_wake_mask;
}

int sweet_syssleep_wake_set(uint32_t mask);
int
sweet_syssleep_wake_set(uint32_t mask)
{
	if (mask > SWEET_SYSSLEEP_WAKE_ALL) {
		return -1;
	}
	sweet_syssleep_wake_mask = mask;
	return 0;
}

int sweet_syssleep_poll_ms_get(void);
int
sweet_syssleep_poll_ms_get(void)
{
	return sweet_syssleep_poll_ms;
}

int sweet_syssleep_poll_ms_set(int ms);
int
sweet_syssleep_poll_ms_set(int ms)
{
	if (ms < 0 || ms > 60000) {
		return -1;
	}
	sweet_syssleep_poll_ms = ms;
	return 0;
}

void sweet_syssleep_set_alarm_rel(uint32_t secs);
void
sweet_syssleep_set_alarm_rel(uint32_t secs)
{
	sweet_syssleep_rel_alarm_s = secs;
}

void sweet_syssleep_set_alarm_delta(uint32_t delta_s);
void
sweet_syssleep_set_alarm_delta(uint32_t delta_s)
{
	if (delta_s == 0) {
		delta_s = 1;
	}
	uint64_t ticks = 0;
	nanoseconds_to_absolutetime((uint64_t)delta_s * NSEC_PER_SEC, &ticks);
	uint64_t dl = ml_get_hwclock() + ticks;
	uint64_t cur = sweet_syssleep_alarm_hw;
	if (cur == 0 || dl < cur) {
		sweet_syssleep_alarm_hw = dl;
	}
}

void sweet_syssleep_clear_alarm(void);
void
sweet_syssleep_clear_alarm(void)
{
	sweet_syssleep_alarm_hw = 0;
	sweet_syssleep_rel_alarm_s = 0;
}

uint32_t sweet_syssleep_alarm_rel_get(void);
uint32_t
sweet_syssleep_alarm_rel_get(void)
{
	return sweet_syssleep_rel_alarm_s;
}

static const char *
sweet_wake_name(uint32_t w)
{
	switch (w) {
	case SWEET_WAKE_PWRKEY: return "pwrkey";
	case SWEET_WAKE_ALARM:  return "alarm";
	case SWEET_WAKE_MODEM:  return "modem";
	case SWEET_WAKE_USB:    return "usb";
	case SWEET_WAKE_WLAN:   return "wlan";
	case SWEET_WAKE_OTHER:  return "other";
	case SWEET_WAKE_DATA:   return "data";
	default:                return "none";
	}
}

void sweet_syssleep_log(char *buf, size_t len);
void
sweet_syssleep_log(char *buf, size_t len)
{
	uint32_t n = sweet_slog_next;
	uint64_t now = ml_get_hwclock();
	size_t at = 0;
	buf[0] = 0;
	for (uint32_t i = n > SWEET_SLOG_N ? n - SWEET_SLOG_N : 0; i < n && at + 1 < len; i++) {
		const struct sweet_slog *e = &sweet_slog[i % SWEET_SLOG_N];
		int64_t us[SWEET_STAGE_COUNT];
		for (int k = 0; k < SWEET_STAGE_COUNT; k++) {
			us[k] = e->stage[k] ? sweet_hw_us(e->wake, e->stage[k]) : -1;
		}
		at += (size_t)scnprintf(buf + at, len - at,
		    "#%u %llds ago slept %u ms (aoss %u wfi %u) %s/%u timer_left %lld us | after wake us: root %lld key %lld disp %lld panel %lld",
		    i + 1, sweet_hw_us(e->wake, now) / 1000000, e->slept_ms, e->aoss, e->wfi, sweet_wake_name(e->reason), e->intid,
		    e->timer_us, us[0], us[1], us[2], us[3]);
		if (e->due && at + 1 < len) {
			at += (size_t)scnprintf(buf + at, len - at, " | alarm->wake %lld us", sweet_hw_us(e->due, e->wake));
		}
		if (at + 1 < len) {
			at += (size_t)scnprintf(buf + at, len - at, "\n");
		}
	}
}

/* PWR-22: what ended the last sleep (GIC INTID, 0 = timer), and the number of that sleep in kern.sweet_syssleep_log */
uint32_t sweet_syssleep_last_wake(uint32_t *sleep_no);
uint32_t
sweet_syssleep_last_wake(uint32_t *sleep_no)
{
	*sleep_no = sweet_slog_next;
	return syssleep_last_intid;
}

void sweet_syssleep_stats(char *buf, size_t len);
void
sweet_syssleep_stats(char *buf, size_t len)
{
	uint64_t now_hw = ml_get_hwclock();
	uint64_t alm_s = 0;
	if (sweet_syssleep_alarm_hw > now_hw) {
		uint64_t ns = 0;
		absolutetime_to_nanoseconds(sweet_syssleep_alarm_hw - now_hw, &ns);
		alm_s = (ns + NSEC_PER_SEC - 1) / NSEC_PER_SEC;
	} else if (sweet_syssleep_rel_alarm_s) {
		alm_s = sweet_syssleep_rel_alarm_s;
	}
	snprintf(buf, len,
	    "mode=%d wake=%#x poll=%dms sleeps=%llu total_ms=%llu last_ms=%llu last_wake=%s intid=%u | "
	    "wakes pwr=%llu alm=%llu ipcc=%llu usb=%llu wlan=%llu oth=%llu data=%llu | "
	    "psci aoss=%llu cl=%llu wfi=%llu den=%llu err=%llu(%d) | "
	    "cpu off_e=%llu on_e=%llu aff_to=%llu | rpmh_fl=%llu alm_s=%llu | skip=%llu nwk=%u | wdt_off=%llu",
	    sweet_syssleep_mode_get(), sweet_syssleep_wake_mask, sweet_syssleep_poll_ms,
	    syssleep_cnt, syssleep_total_ms, syssleep_last_ms,
	    sweet_wake_name(syssleep_last_wake), syssleep_last_intid,
	    syssleep_w_pwr, syssleep_w_alm, syssleep_w_ipcc, syssleep_w_usb, syssleep_w_wlan, syssleep_w_other, syssleep_w_data,
	    syssleep_psci_aoss, syssleep_psci_cl, syssleep_wfi_iters, syssleep_psci_denied,
	    syssleep_psci_err, syssleep_last_psci_err,
	    syssleep_cpu_off_err, syssleep_cpu_on_err, syssleep_aff_to,
	    syssleep_rpmh_flushes, alm_s, syssleep_psci_skip, syssleep_last_nonwake, syssleep_wdt_off);
}

/* Called on secondary CPUs (1..7) from SweetCPU::quiesceCPU() with DAIF masked. */
void __attribute__((noreturn)) sweet_secondary_cpu_off(void);
void __attribute__((noreturn))
sweet_secondary_cpu_off(void)
{
	cpu_data_t *cdp = getCpuDatap();
	__builtin_arm_wsr64("CNTV_CTL_EL0", 0);
	__builtin_arm_isb(ISB_SY);
	cdp->cpu_sleep_token = ARM_CPU_ON_SLEEP_PATH;
	CleanPoC_DcacheRegion_Force((vm_offset_t)cdp, sizeof(cpu_data_t));
	__builtin_arm_dsb(DSB_SY);
	int64_t rc = sweet_psci(SWEET_PSCI_CPU_OFF, 0, 0, 0);
	/* PSCI_CPU_OFF does not return on success. */
	os_atomic_inc(&syssleep_cpu_off_err, relaxed);
	(void)rc;
	for (;;) {
		__builtin_arm_wfi();
	}
}

static void
sweet_syssleep_ack_timer_intid(uint32_t expected_intid)
{
	uint64_t hppir = __builtin_arm_rsr64("ICC_HPPIR1_EL1") & 0xFFFFFFULL;
	if ((uint32_t)hppir == expected_intid) {
		uint64_t iar = __builtin_arm_rsr64("ICC_IAR1_EL1");
		uint32_t id = (uint32_t)(iar & 0xFFFFFFULL);
		if (id < 1020) {
			__builtin_arm_wsr64("ICC_EOIR1_EL1", iar);
			__builtin_arm_isb(ISB_SY);
		}
	}
}

static uint32_t
sweet_syssleep_classify_intid(uint32_t intid, uint32_t wake_mask)
{
	if (intid == 261 && (wake_mask & SWEET_SYSSLEEP_WAKE_MODEM)) {
		return SWEET_WAKE_MODEM;
	}
	if (intid == 464 && (wake_mask & SWEET_SYSSLEEP_WAKE_MODEM)) {
		return SWEET_WAKE_DATA;
	}
	if (intid == 272 && (wake_mask & SWEET_SYSSLEEP_WAKE_USB)) {
		return SWEET_WAKE_USB;
	}
	if ((wake_mask & SWEET_SYSSLEEP_WAKE_WLAN) && sweet_gic_is_wlan_intid(intid)) {
		return SWEET_WAKE_WLAN;
	}
	return SWEET_WAKE_NONE;
}

/* PWR-20: did the PMIC latch a power press or a cable? hppir: the pending interrupt, or anything else. */
static uint32_t
sweet_syssleep_pmic_wake(uint32_t hppir, uint32_t wake_mask)
{
	unsigned got = sweet_keys_syssleep_check();
	if ((got & 1u) && (wake_mask & SWEET_SYSSLEEP_WAKE_PWRKEY)) {
		sweet_keys_mark_wake_pending(true);
		return SWEET_WAKE_PWRKEY;
	}
	if ((got & 2u) && (wake_mask & SWEET_SYSSLEEP_WAKE_USB)) {
		sweet_keys_mark_wake_pending(false);
		return SWEET_WAKE_USB;
	}
	if (hppir == SWEET_PMIC_INTID) {
		sweet_spi_mask(SWEET_PMIC_INTID, true); /* not a wake source: quiet until keys_thread sorts it out */
	}
	return SWEET_WAKE_NONE;
}

/* Called on boot CPU 0 from SweetCPU::quiesceCPU() with DAIF masked and CPUs 1..7 offline. */
void __attribute__((noreturn)) sweet_boot_cpu_sleep(void);
void __attribute__((noreturn))
sweet_boot_cpu_sleep(void)
{
	cpu_data_t *cdp = getCpuDatap();
	int max_cpu = ml_get_max_cpu_number();
	const ml_topology_info_t *topo = ml_get_topology_info();

	/* Wait for all secondary CPUs to mark sleep token and finish PSCI CPU_OFF. */
	for (int cpu = 0; cpu <= max_cpu; cpu++) {
		cpu_data_t *tcdp = (cpu_data_t *)CpuDataEntries[cpu].cpu_data_vaddr;
		if (tcdp == NULL || tcdp == cdp) {
			continue;
		}
		while (tcdp->cpu_sleep_token != ARM_CPU_ON_SLEEP_PATH) {
			__builtin_arm_yield();
		}
		if (topo && (unsigned)cpu < topo->num_cpus) {
			uint64_t mpidr = topo->cpus[cpu].phys_id;
			uint64_t lim = 0;
			nanoseconds_to_absolutetime(50ULL * NSEC_PER_MSEC, &lim);
			uint64_t dl = ml_get_hwclock() + lim;
			while (sweet_psci_affinity_info(mpidr) != 1) {
				if (ml_get_hwclock() >= dl) {
					syssleep_aff_to++;
					break;
				}
				__builtin_arm_yield();
			}
		}
	}

	/* Freeze mach_absolute_time across sleep; hwclock (CNTVCT_EL0) keeps ticking. */
	wake_abstime = ml_get_timebase();
	ml_set_reset_time(UINT64_MAX);
	cdp->cpu_sleep_token = ARM_CPU_ON_SLEEP_PATH;

	uint64_t sleep_start_hw = ml_get_hwclock();
	/* PWR-13: keep APSS watchdog armed through sleep; pet at least every 4 s. */
	bool wdt_armed = sweet_wdt_pet_nosleep();
	uint64_t wdt_pet_interval = 0;
	nanoseconds_to_absolutetime(4ULL * NSEC_PER_SEC, &wdt_pet_interval);
	int64_t timer_left_us = 0;
	uint64_t aoss0 = syssleep_psci_aoss, wfi0 = syssleep_wfi_iters;
	uint64_t test_end_hw = sweet_sleep_on_ac_end;   /* PWR-20: a timed sleep-on-cable test ends in sleep, too */

	/* Stop per-CPU idle broadcast timer and clear stale idle deadlines. */
	if (sweet_bc) {
		sweet_bc_wr(SWEET_BC_CTL, 0);
		sweet_bc_armed = EndOfAllTime;
	}
	sweet_idle_mask = 0;
	for (unsigned i = 0; i < MAX_CPUS; i++) {
		sweet_idle_deadline[i] = 0;
		sweet_idle_req_state[i] = 0;
	}
	__builtin_arm_wsr64("CNTV_CTL_EL0", 0);
	__builtin_arm_isb(ISB_SY);

	int mode = sweet_syssleep_mode_get();
	int poll_ms = sweet_syssleep_poll_ms;
	uint32_t wake_mask = sweet_syssleep_wake_mask;

	/* Resolve relative alarm once from this sleep entry. */
	uint64_t alarm_hw = sweet_syssleep_alarm_hw;
	if (sweet_syssleep_rel_alarm_s > 0) {
		uint64_t rel_ticks = 0;
		nanoseconds_to_absolutetime((uint64_t)sweet_syssleep_rel_alarm_s * NSEC_PER_SEC, &rel_ticks);
		uint64_t rel_dl = sleep_start_hw + rel_ticks;
		if (alarm_hw == 0 || rel_dl < alarm_hw) {
			alarm_hw = rel_dl;
		}
		sweet_syssleep_alarm_hw = alarm_hw;
		sweet_syssleep_rel_alarm_s = 0;
	}

	uint32_t wake_reason = SWEET_WAKE_NONE;
	uint32_t wake_intid = 0;

	/* PWR-14: mask ADSP (LPASS) on shared IPCC INTID 261 so only MPSS modem wakes AP sleep. */
	sweet_ipcc_syssleep_enter();

	/* Race checks right before entering sleep: pending modem IPCC or held power key. */
	if ((wake_mask & SWEET_SYSSLEEP_WAKE_MODEM) && sweet_ipcc_pending_nosleep()) {
		wake_reason = SWEET_WAKE_MODEM;
		wake_intid = 261;
	} else if ((wake_mask & SWEET_SYSSLEEP_WAKE_MODEM) && sweet_ipa_syssleep_enter()) {
		wake_reason = SWEET_WAKE_DATA;
		wake_intid = 464;
	} else if ((wake_mask & SWEET_SYSSLEEP_WAKE_PWRKEY) && sweet_keys_power_pressed_nosleep()) {
		sweet_keys_mark_wake_pending(true);
		wake_reason = SWEET_WAKE_PWRKEY;
	} else if ((wake_mask & SWEET_SYSSLEEP_WAKE_PWRKEY) && sweet_keys_syssleep_late_press()) {
		wake_reason = SWEET_WAKE_PWRKEY;
	}
	if (!sweet_keys_syssleep_arm() && poll_ms == 0) {
		poll_ms = 200;
	}
	uint64_t poll_ticks = 0;
	if (poll_ms > 0) {
		nanoseconds_to_absolutetime((uint64_t)poll_ms * NSEC_PER_MSEC, &poll_ticks);
	}

	sweet_gic_syssleep_enter(wake_mask);

	/* Drain any stale pre-sleep vtimer / broadcast timer interrupt. */
	sweet_syssleep_ack_timer_intid(sweet_vtimer_intid);
	sweet_syssleep_ack_timer_intid(SWEET_BC_INTID);

	uint64_t entry_pa = sweet_idle_entry_pa ? sweet_idle_entry_pa :
	    ml_static_vtop((vm_offset_t)&sweet_secondary_entry);
	vm_offset_t resume_paddr = ml_static_vtop((vm_offset_t)&sweet_syssleep_psci_resume_entry);
	vm_offset_t saved_intstack_top = cdp->intstack_top;

	if (wake_reason == SWEET_WAKE_NONE && mode >= 3) {
		if (sweet_rpmh_sw_syssleep_flush() == 0) {
			syssleep_rpmh_flushes++;
		}
	}

	unsigned psci_empty_streak = 0;
	while (wake_reason == SWEET_WAKE_NONE) {
		uint64_t now_hw = ml_get_hwclock();
		if (!sweet_wdt_pet_nosleep() && wdt_armed) {
			syssleep_wdt_off++;
		}

		if ((wake_mask & SWEET_SYSSLEEP_WAKE_ALARM) && alarm_hw != 0 && now_hw >= alarm_hw) {
			sweet_syssleep_alarm_hw = 0;
			sweet_syssleep_rel_alarm_s = 0;
			wake_reason = SWEET_WAKE_ALARM;
			break;
		}

		if (test_end_hw != 0 && now_hw >= test_end_hw) {
			wake_reason = SWEET_WAKE_ALARM;
			break;
		}

		/* Peek if a wake SPI is already pending (without acking it!). */
		uint32_t pre_hppir = (uint32_t)(__builtin_arm_rsr64("ICC_HPPIR1_EL1") & 0xFFFFFFULL);
		uint32_t pre_cls = sweet_syssleep_pmic_wake(pre_hppir, wake_mask);
		if (pre_cls != SWEET_WAKE_NONE) {
			wake_reason = pre_cls;
			wake_intid = SWEET_PMIC_INTID;
			break;
		}
		pre_cls = sweet_syssleep_classify_intid(pre_hppir, wake_mask);
		if (pre_cls != SWEET_WAKE_NONE) {
			wake_reason = pre_cls;
			wake_intid = pre_hppir;
			break;
		}

		uint64_t delta_ticks = 0;
		if ((wake_mask & SWEET_SYSSLEEP_WAKE_PWRKEY) && poll_ticks > 0) {
			delta_ticks = poll_ticks;
		}
		if ((wake_mask & SWEET_SYSSLEEP_WAKE_ALARM) && alarm_hw > now_hw) {
			uint64_t rem = alarm_hw - now_hw;
			if (delta_ticks == 0 || rem < delta_ticks) {
				delta_ticks = rem;
			}
		}
		if (test_end_hw > now_hw && (delta_ticks == 0 || test_end_hw - now_hw < delta_ticks)) {
			delta_ticks = test_end_hw - now_hw;
		}
		if (wdt_armed && (delta_ticks == 0 || delta_ticks > wdt_pet_interval)) {
			delta_ticks = wdt_pet_interval;
		}

		/* PWR-11: sleep in WFI if a non-wake SPI is pending so PSCI does not bounce. */
		bool nonwake_pending = (pre_hppir < 1020) && (pre_hppir != sweet_vtimer_intid) &&
		    (pre_hppir != SWEET_BC_INTID);
		if (nonwake_pending) {
			syssleep_last_nonwake = pre_hppir;
		}

		bool try_psci = (mode >= 2) && (sweet_bc != 0) && (entry_pa != 0) && (psci_empty_streak < 2) &&
		    !nonwake_pending;
		if ((mode >= 2) && nonwake_pending) {
			syssleep_psci_skip++;
		}
		bool used_psci_pd = false;
		uint64_t psci_dl_hw = 0;

		if (try_psci) {
			uint32_t pstate = (mode >= 3) ? SWEET_IDLE_AOSS_SLEEP : SWEET_IDLE_CLUSTER_PC;
			if (delta_ticks > 0) {
				psci_dl_hw = now_hw + delta_ticks;
				/* PWR-20: the frame counts 19.2 MHz; delta_ticks are 24 MHz with tb24 (the poll ran 5/4 long) */
				uint64_t bc_dl = sweet_bc_read_cnt() + sweet_bc_abs_to_hw(delta_ticks);
				sweet_bc_wr(SWEET_BC_CTL, 0);
				sweet_bc_wr(SWEET_BC_CVAL_LO, (uint32_t)bc_dl);
				sweet_bc_wr(SWEET_BC_CVAL_HI, (uint32_t)(bc_dl >> 32));
				sweet_bc_wr(SWEET_BC_CTL, 1);
			} else {
				sweet_bc_wr(SWEET_BC_CTL, 0);
			}
			cdp->cpu_reset_handler = (uintptr_t)resume_paddr;
			cdp->intstack_top = (vm_offset_t)(sweet_syssleep_tramp_stack + sizeof(sweet_syssleep_tramp_stack));
			CleanPoC_DcacheRegion_Force((vm_offset_t)cdp, sizeof(cpu_data_t));
			CleanPoC_DcacheRegion_Force((vm_offset_t)sweet_syssleep_ctx, sizeof(sweet_syssleep_ctx));
			__builtin_arm_dsb(DSB_SY);

			int64_t prc = sweet_syssleep_psci_suspend(pstate, entry_pa, 0, sweet_syssleep_ctx);

			cdp->intstack_top = saved_intstack_top;
			cdp->cpu_reset_handler = (uintptr_t)start_cpu_paddr;
			CleanPoC_DcacheRegion_Force((vm_offset_t)cdp, sizeof(cpu_data_t));
			__builtin_arm_dsb(DSB_SY);

			if (prc == 1) {
#if __ARM_PAN_AVAILABLE__
				__builtin_arm_wsr("pan", 1);
#endif
				pmap_clear_user_ttb();
				flush_mmu_tlb();
				sweet_gic_syssleep_cpu0_reinit();
				used_psci_pd = true;
				if (pstate == SWEET_IDLE_AOSS_SLEEP) {
					syssleep_psci_aoss++;
				} else {
					syssleep_psci_cl++;
				}
			} else if (prc == -3) {
				syssleep_psci_denied++;
			} else if (prc < 0) {
				syssleep_psci_err++;
				syssleep_last_psci_err = (int)prc;
			}
			if (sweet_bc) {
				sweet_bc_wr(SWEET_BC_CTL, 0);
			}
			sweet_syssleep_ack_timer_intid(SWEET_BC_INTID);
		}

		if (!used_psci_pd) {
			if (delta_ticks > 0) {
				/* PWR-20: CVAL compares with the raw counter; ml_get_hwclock() is 5/4 of it with tb24 (never fired) */
				__builtin_arm_wsr64("CNTV_CVAL_EL0",
				    __builtin_arm_rsr64("CNTVCT_EL0") + sweet_bc_abs_to_hw(delta_ticks));
				__builtin_arm_wsr64("CNTV_CTL_EL0", 1);
				__builtin_arm_isb(ISB_SY);
			} else {
				__builtin_arm_wsr64("CNTV_CTL_EL0", 0);
				__builtin_arm_isb(ISB_SY);
			}
			__builtin_arm_dsb(DSB_SY);
			__builtin_arm_wfi();
			syssleep_wfi_iters++;
			__builtin_arm_wsr64("CNTV_CTL_EL0", 0);
			__builtin_arm_isb(ISB_SY);
			sweet_syssleep_ack_timer_intid(sweet_vtimer_intid);
			psci_empty_streak = 0;
		}

		if (delta_ticks > 0) {
			timer_left_us = sweet_hw_us(ml_get_hwclock(), now_hw + delta_ticks);
		}
		uint32_t hppir = (uint32_t)(__builtin_arm_rsr64("ICC_HPPIR1_EL1") & 0xFFFFFFULL);
		uint32_t cls = sweet_syssleep_pmic_wake(hppir, wake_mask);
		if (cls != SWEET_WAKE_NONE) {
			wake_reason = cls;
			wake_intid = SWEET_PMIC_INTID;
			break;
		}
		cls = sweet_syssleep_classify_intid(hppir, wake_mask);
		if (cls != SWEET_WAKE_NONE) {
			wake_reason = cls;
			wake_intid = hppir;
			break;
		}
		if ((wake_mask & SWEET_SYSSLEEP_WAKE_PWRKEY) && sweet_keys_power_pressed_nosleep()) {
			sweet_keys_mark_wake_pending(true);
			wake_reason = SWEET_WAKE_PWRKEY;
			break;
		}
		if ((wake_mask & SWEET_SYSSLEEP_WAKE_ALARM) && alarm_hw != 0 && ml_get_hwclock() >= alarm_hw) {
			sweet_syssleep_alarm_hw = 0;
			sweet_syssleep_rel_alarm_s = 0;
			wake_reason = SWEET_WAKE_ALARM;
			break;
		}
		bool timer_wake = (psci_dl_hw != 0) && (ml_get_hwclock() >= psci_dl_hw);
		if (used_psci_pd && hppir >= 1020 && !timer_wake) {
			psci_empty_streak++;
		} else {
			psci_empty_streak = 0;
		}
	}

	__builtin_arm_wsr64("CNTV_CTL_EL0", 0);
	__builtin_arm_isb(ISB_SY);
	if (sweet_bc) {
		sweet_bc_wr(SWEET_BC_CTL, 0);
	}
	sweet_syssleep_ack_timer_intid(sweet_vtimer_intid);
	sweet_syssleep_ack_timer_intid(SWEET_BC_INTID);

	cdp->intstack_top = saved_intstack_top;
	cdp->cpu_reset_handler = (uintptr_t)start_cpu_paddr;

	uint64_t slept_hw = ml_get_hwclock() - sleep_start_hw;
	uint64_t slept_ns = 0;
	absolutetime_to_nanoseconds(slept_hw, &slept_ns);
	uint64_t slept_ms = slept_ns / NSEC_PER_MSEC;

	syssleep_cnt++;
	syssleep_total_ms += slept_ms;
	syssleep_last_ms = slept_ms;
	syssleep_last_wake = wake_reason;
	syssleep_last_intid = wake_intid;
	struct sweet_slog *e = &sweet_slog[sweet_slog_next % SWEET_SLOG_N];
	*e = (struct sweet_slog){
		.start = sleep_start_hw, .wake = sleep_start_hw + slept_hw, .timer_us = timer_left_us,
		.slept_ms = (uint32_t)slept_ms, .reason = wake_reason, .intid = wake_intid,
		.aoss = (uint32_t)(syssleep_psci_aoss - aoss0), .wfi = (uint32_t)(syssleep_wfi_iters - wfi0),
	};
	if (wake_reason == SWEET_WAKE_PWRKEY && sweet_keys_test_due() > sleep_start_hw) {
		e->due = sweet_keys_test_due();
	}
	sweet_slog_next++;
	switch (wake_reason) {
	case SWEET_WAKE_PWRKEY: syssleep_w_pwr++; break;
	case SWEET_WAKE_ALARM:  syssleep_w_alm++; break;
	case SWEET_WAKE_MODEM:  syssleep_w_ipcc++; break;
	case SWEET_WAKE_USB:    syssleep_w_usb++; break;
	case SWEET_WAKE_WLAN:   syssleep_w_wlan++; break;
	case SWEET_WAKE_DATA:   syssleep_w_data++; break;
	default:                syssleep_w_other++; break;
	}

	sweet_ipcc_syssleep_exit();
	sweet_ipa_syssleep_exit();
	sweet_gic_syssleep_exit();
	sweet_wdt_pet_nosleep();

	/* Return through XNU's standard S2R warm-wake path (updates timebase, GIC, timers, slave_main). */
	arm_init_cpu(cdp, 0);
	__builtin_unreachable();
}

#endif /* ARM64_BOARD_CONFIG_SWEET */
