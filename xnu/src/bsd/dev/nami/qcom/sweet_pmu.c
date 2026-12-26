/*
 * GPU-32: the cores' own performance counters (ARM PMUv3 on Cortex-A55 / A76), per CPU and per process.
 * Apple's kpc / kperf need Apple's PMU; SWEET had no CPU counters at all before this.
 *
 *   kern.sweet_pmu        RW int, default 0 (off: one predicted branch at a context switch and at idle entry).
 *                         SET (1..5) starts counting with that event set and clears the counts; | 0x100 also lets EL0
 *                         read the counters (PMUSERENR_EL0, for micro-benchmarks).
 *   kern.sweet_pmu_stats  RD string: "set N ms T ev E1..E6", then "cpu N cyc e1..e6" per CPU, then "pid P NAME big|little
 *                         cyc e1..e6" for the processes with the most cycles. tools/agent/pmu.py prints rates.
 * Sets (cycles are always counted, 64 bit; 31/30 = the filter bits that leave EL1 / EL0 out):
 *   1 where cycles go     INST_RETIRED STALL_FRONTEND STALL_BACKEND BR_MIS_PRED L2D_REFILL L3D_REFILL
 *   2 address translation INST_RETIRED L1D_TLB_REFILL L1I_TLB_REFILL DTLB_WALK ITLB_WALK L2D_TLB_REFILL
 *   3 kernel share        INST(EL1) CYCLES(EL1) EXC_TAKEN L1I_REFILL(EL1) L1D_REFILL(EL1) INST(EL0)
 *   4 caches              INST_RETIRED L1I_REFILL L1D_REFILL L2D_CACHE L2D_REFILL MEM_ACCESS
 *   5 bus                 INST_RETIRED L2D_REFILL L3D_REFILL BUS_ACCESS BUS_CYCLES L2D_WB
 * Counters are per core and 32 bit (events): each is folded into 64-bit sums at every context switch, before a power
 * collapse and at a read, far more often than they can wrap; a collapse loses the registers, the resume hook reprograms.
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <sys/sysctl.h>
#include "nami_sysctl.h"
#include <sys/proc.h>
#include <kern/kalloc.h>
#include <kern/clock.h>
#include <machine/machine_routines.h>
#include <arm/cpu_number.h>
#include <libkern/libkern.h>

#define PMU_NCPU        8u
#define PMU_NEV         6u
#define PMU_SLOTS       48u
#define PMU_NOEL1       (1u << 31)
#define PMU_NOEL0       (1u << 30)
#define PMU_EL0         0x100
#define PMU_BUF         8192u

static const uint32_t pmu_sets[][PMU_NEV] = {
	{ 0x08, 0x23, 0x24, 0x10, 0x17, 0x2a },
	{ 0x08, 0x05, 0x02, 0x34, 0x35, 0x2d },
	{ 0x08 | PMU_NOEL0, 0x11 | PMU_NOEL0, 0x09, 0x01 | PMU_NOEL0, 0x03 | PMU_NOEL0, 0x08 | PMU_NOEL1 },
	{ 0x08, 0x01, 0x03, 0x16, 0x17, 0x13 },
	{ 0x08, 0x17, 0x2a, 0x19, 0x1d, 0x18 },
};
#define PMU_NSETS       (sizeof(pmu_sets) / sizeof(pmu_sets[0]))

struct pmu_slot { int pid; uint64_t c[PMU_NEV + 1]; };
struct pmu_cpu {
	uint64_t last_cyc;
	uint32_t last_ev[PMU_NEV];
	bool live;                              /* this core's counters are programmed */
	uint64_t sum[PMU_NEV + 1];
	uint64_t lost;                          /* cycles of processes that found no slot */
	struct pmu_slot slot[PMU_SLOTS];
} __attribute__((aligned(128)));

volatile int sweet_pmu_on;                      /* 0, or SET | flags */
static struct pmu_cpu pmu[PMU_NCPU];            /* each written only by its own CPU, interrupts off */
static uint64_t pmu_t0;

extern unsigned int cpu_broadcast_xcall_simple(boolean_t self_xcall, void (*func)(void *), void *parm);
void sweet_pmu_switch(int old_pid);
void sweet_pmu_idle(void);
void sweet_pmu_resume(void);

#define PMU_RD(reg) ({ uint64_t v_; __asm__ volatile ("mrs %0, " reg : "=r"(v_)); v_; })
#define PMU_WR(reg, v) __asm__ volatile ("msr " reg ", %0" :: "r"((uint64_t)(v)))

static void
pmu_read(uint64_t *cyc, uint32_t ev[PMU_NEV])
{
	*cyc = PMU_RD("PMCCNTR_EL0");
	ev[0] = (uint32_t)PMU_RD("PMEVCNTR0_EL0");
	ev[1] = (uint32_t)PMU_RD("PMEVCNTR1_EL0");
	ev[2] = (uint32_t)PMU_RD("PMEVCNTR2_EL0");
	ev[3] = (uint32_t)PMU_RD("PMEVCNTR3_EL0");
	ev[4] = (uint32_t)PMU_RD("PMEVCNTR4_EL0");
	ev[5] = (uint32_t)PMU_RD("PMEVCNTR5_EL0");
}

static void
pmu_program(struct pmu_cpu *p, int on)
{
	PMU_WR("PMCNTENCLR_EL0", 0x8000003fu);
	PMU_WR("PMINTENCLR_EL1", 0x8000003fu);
	if (!on) {
		PMU_WR("PMUSERENR_EL0", 0);
		PMU_WR("PMCR_EL0", 0x40);
		p->live = false;
		return;
	}
	const uint32_t *e = pmu_sets[(on & 0xff) - 1];
	PMU_WR("PMEVTYPER0_EL0", e[0]);
	PMU_WR("PMEVTYPER1_EL0", e[1]);
	PMU_WR("PMEVTYPER2_EL0", e[2]);
	PMU_WR("PMEVTYPER3_EL0", e[3]);
	PMU_WR("PMEVTYPER4_EL0", e[4]);
	PMU_WR("PMEVTYPER5_EL0", e[5]);
	PMU_WR("PMCCFILTR_EL0", 0);
	PMU_WR("PMUSERENR_EL0", (on & PMU_EL0) ? 0xf : 0);
	PMU_WR("PMCR_EL0", 0x47);               /* LC, reset both, enable */
	PMU_WR("PMCNTENSET_EL0", 0x8000003fu);
	__builtin_arm_isb(15);
	pmu_read(&p->last_cyc, p->last_ev);
	p->live = true;
}

/* Interrupts off, on this CPU: what was counted since the last fold goes to pid. */
static void
pmu_fold(struct pmu_cpu *p, int pid)
{
	uint64_t cyc, d[PMU_NEV + 1];
	uint32_t ev[PMU_NEV];
	if (!p->live) {
		return;
	}
	pmu_read(&cyc, ev);
	d[0] = cyc - p->last_cyc;
	p->last_cyc = cyc;
	for (unsigned i = 0; i < PMU_NEV; i++) {
		d[i + 1] = (uint32_t)(ev[i] - p->last_ev[i]);
		if (d[i + 1] >> 31) {
			d[i + 1] = 0;   /* no quantum is that long: the counter began again (power collapse) */
		}
		p->last_ev[i] = ev[i];
	}
	struct pmu_slot *s = NULL;
	for (unsigned i = 0; i < PMU_SLOTS; i++) {
		struct pmu_slot *q = &p->slot[((unsigned)pid + i) % PMU_SLOTS];
		if (q->pid == pid) {
			s = q;
			break;
		}
		if (q->pid == -1) {
			q->pid = pid;
			s = q;
			break;
		}
	}
	for (unsigned i = 0; i <= PMU_NEV; i++) {
		p->sum[i] += d[i];
		if (s) {
			s->c[i] += d[i];
		}
	}
	if (!s) {
		p->lost += d[0];
	}
}

/* machine_switch_context(), interrupts off, only while sweet_pmu_on */
void
sweet_pmu_switch(int old_pid)
{
	unsigned c = (unsigned)cpu_number();
	if (c < PMU_NCPU) {
		pmu_fold(&pmu[c], old_pid);
	}
}

/* sweet_power.c, interrupts off: before a power collapse, and after one (the registers are gone) */
void
sweet_pmu_idle(void)
{
	sweet_pmu_switch(0);
}

void
sweet_pmu_resume(void)
{
	unsigned c = (unsigned)cpu_number();
	int on = sweet_pmu_on;
	if (c < PMU_NCPU && on) {
		pmu_program(&pmu[c], on);
	}
}

static void
pmu_xcall_set(void *arg)
{
	unsigned c = (unsigned)cpu_number();
	int on = (int)(intptr_t)arg;
	if (c >= PMU_NCPU) {
		return;
	}
	struct pmu_cpu *p = &pmu[c];
	pmu_program(p, 0);
	if (on) {
		bzero(p->sum, sizeof(p->sum));
		p->lost = 0;
		bzero(p->slot, sizeof(p->slot));
		for (unsigned i = 0; i < PMU_SLOTS; i++) {
			p->slot[i].pid = -1;
		}
		pmu_program(p, on);
	}
}

static int
sysctl_sweet_pmu SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = 0, changed = 0;
	int error = sysctl_io_number(req, sweet_pmu_on, sizeof(value), &value, &changed);
	if (error || !changed) {
		return error;
	}
	if (value != 0 && ((value & ~PMU_EL0) < 1 || (value & ~PMU_EL0) > (int)PMU_NSETS)) {
		return EINVAL;
	}
	sweet_pmu_on = 0;
	cpu_broadcast_xcall_simple(TRUE, pmu_xcall_set, NULL);
	if (value) {
		cpu_broadcast_xcall_simple(TRUE, pmu_xcall_set, (void *)(intptr_t)value);
		pmu_t0 = mach_absolute_time();
		sweet_pmu_on = value;
	}
	return 0;
}
SYSCTL_PROC(_nami_power, OID_AUTO, pmu, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, 0, 0, sysctl_sweet_pmu, "I",
    "GPU-32: CPU performance counters: 0 off, event set 1..5 (| 0x100 EL0 access)");

#define PMU_OUT(...) do { if (n < PMU_BUF) { n += (size_t)scnprintf(s + n, PMU_BUF - n, __VA_ARGS__); } } while (0)

static int
sysctl_sweet_pmu_stats SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int on = sweet_pmu_on;
	size_t n = 0;
	char *s = kalloc_data(PMU_BUF, Z_WAITOK | Z_ZERO);
	struct pmu_cpu *snap = kalloc_data(sizeof(pmu), Z_WAITOK | Z_ZERO);
	if (!s || !snap) {
		kfree_data(s, PMU_BUF);
		kfree_data(snap, sizeof(pmu));
		return ENOMEM;
	}
	uint64_t ns = 0;
	/* no cross-call: a running thread's share since its last switch is missing (<= one quantum per CPU) */
	absolutetime_to_nanoseconds(mach_absolute_time() - pmu_t0, &ns);
	memcpy(snap, pmu, sizeof(pmu));
	PMU_OUT("set %d ms %llu ev", on & 0xff, on ? ns / NSEC_PER_MSEC : 0);
	for (unsigned i = 0; on && i < PMU_NEV; i++) {
		PMU_OUT(" %x", pmu_sets[(on & 0xff) - 1][i]);
	}
	PMU_OUT("\n");
	for (unsigned c = 0; c < PMU_NCPU; c++) {
		PMU_OUT("cpu %u", c);
		for (unsigned i = 0; i <= PMU_NEV; i++) {
			PMU_OUT(" %llu", snap[c].sum[i]);
		}
		PMU_OUT(" lost %llu\n", snap[c].lost);
	}
	/* per process and core kind, merged into the first CPU of the kind, then the largest first */
	for (unsigned kind = 0; kind < 2; kind++) {
		unsigned c0 = kind ? 6 : 0, c1 = kind ? PMU_NCPU : 6;
		for (unsigned row = 0; row < 16; row++) {
			uint64_t t[PMU_NEV + 1], best = 0;
			int pid = -1;
			for (unsigned c = c0; c < c1; c++) {
				for (unsigned i = 0; i < PMU_SLOTS; i++) {
					uint64_t tot = 0;
					int q = snap[c].slot[i].pid;
					if (q < 0) {
						continue;
					}
					for (unsigned k = c0; k < c1; k++) {
						for (unsigned j = 0; j < PMU_SLOTS; j++) {
							if (snap[k].slot[j].pid == q) {
								tot += snap[k].slot[j].c[0];
							}
						}
					}
					if (tot > best) {
						best = tot;
						pid = q;
					}
				}
			}
			if (pid < 0 || best == 0) {
				break;
			}
			bzero(t, sizeof(t));
			for (unsigned k = c0; k < c1; k++) {
				for (unsigned j = 0; j < PMU_SLOTS; j++) {
					if (snap[k].slot[j].pid == pid) {
						for (unsigned i = 0; i <= PMU_NEV; i++) {
							t[i] += snap[k].slot[j].c[i];
						}
						snap[k].slot[j].pid = -2;
					}
				}
			}
			char name[MAXCOMLEN + 1] = "?";
			proc_name(pid, name, sizeof(name));
			for (char *q = name; *q; q++) {
				if (*q == ' ') {
					*q = '_';
				}
			}
			PMU_OUT("pid %d %s %s", pid, name[0] ? name : "?", kind ? "big" : "little");
			for (unsigned i = 0; i <= PMU_NEV; i++) {
				PMU_OUT(" %llu", t[i]);
			}
			PMU_OUT("\n");
		}
	}
	int error = SYSCTL_OUT(req, s, n < PMU_BUF ? n + 1 : PMU_BUF);
	kfree_data(s, PMU_BUF);
	kfree_data(snap, sizeof(pmu));
	return error;
}
SYSCTL_PROC(_nami_power, OID_AUTO, pmu_stats, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, 0, 0,
    sysctl_sweet_pmu_stats, "A", "GPU-32: counts per CPU and per process since kern.sweet_pmu was set");
