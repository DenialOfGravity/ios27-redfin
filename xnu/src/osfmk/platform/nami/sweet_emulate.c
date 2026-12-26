/*
 * Standalone SWEET EL0 instruction & tb24 MRS trap emulation (KRN-05).
 *
 * Extracted verbatim from osfmk/arm64/sleh.c to keep stock Apple file churn minimal:
 *   - sweet_tb24_mrs(): EL0 MRS emulation for CNTFRQ_EL0 / CNTPCT(SS)_EL0 / CNTVCT(SS)_EL0
 *     in 24 MHz units when tb24=1 is active.
 *   - sweet_emulate_user(): EL0 trap-and-emulate fallback for arm64e / ARMv8.3+ instructions
 *     on SM7250 (ARMv8.2 Cortex-A76/A55): PAC, FEAT_LRCPC, FEAT_LRCPC2, FEAT_JSCVT, SB,
 *     FlagM/FlagM2, and DIT.
 */
#include <pexpert/arm64/board_config.h>

#if defined(ARM64_BOARD_CONFIG_SWEET)

#include <arm/misc_protos.h>
#include <arm/thread.h>
#include <arm/rtclock.h>
#include <arm64/proc_reg.h>
#include <arm64/machine_machdep.h>
#include <kern/clock.h>
#include <kern/exception.h>
#include <mach/vm_types.h>
#include <mach/machine/thread_status.h>
#include <pexpert/pexpert.h>

extern int sweet_tb24;  /* osfmk/arm64/machine_routines.c */

bool sweet_tb24_mrs(arm_saved_state_t *state, uint64_t esr);
bool sweet_emulate_user(arm_context_t *context);

static void __attribute__((noreturn))
sweet_emulate_bad_access(arm_saved_state_t *state, user_addr_t addr)
{
	mach_exception_data_type_t codes[2] = { KERN_INVALID_ADDRESS, (mach_exception_data_type_t)addr };
	saved_state64(state)->far = addr;
	exception_triage(EXC_BAD_ACCESS, codes, 2);
	__builtin_unreachable();
}

/*
 * Emulate EL0 MRS of CNTFRQ_EL0 / CNTPCT(SS)_EL0 / CNTVCT(SS)_EL0 in 24 MHz units
 * when tb24 is active (USER_TIMEBASE_NONE clears CNTKCTL_EL1 EL0 access bits).
 */
bool
sweet_tb24_mrs(arm_saved_state_t *state, uint64_t esr)
{
	uint32_t iss = (uint32_t)ESR_ISS(esr);
	unsigned op0 = (iss >> 20) & 3, op2 = (iss >> 17) & 7, op1 = (iss >> 14) & 7, crn = (iss >> 10) & 15;
	unsigned rt = (iss >> 5) & 31, crm = (iss >> 1) & 15;
	uint64_t v;

	if (!sweet_tb24 || !(iss & 1) || op0 != 3 || op1 != 3 || crn != 14 || crm != 0) {
		return false;
	}
	switch (op2) {
	case 0: /* CNTFRQ_EL0 */
		v = gPEClockFrequencyInfo.timebase_frequency_hz;
		break;
	case 1: /* CNTPCT_EL0 */
	case 2: /* CNTVCT_EL0 */
	case 5: /* CNTPCTSS_EL0 */
	case 6: /* CNTVCTSS_EL0 */
		v = mach_absolute_time();
		break;
	default:
		return false;
	}
	if (rt != 31) {
		saved_state64(state)->x[rt] = v;
	}
	add_saved_state_pc(state, 4);
	return true;
}

static inline uint64_t
sweet_xreg(arm_saved_state_t *state, unsigned n, bool sp)
{
	if (n == 31) {
		return sp ? saved_state64(state)->sp : 0;
	}
	return saved_state64(state)->x[n];
}

static inline void
sweet_set_xreg(arm_saved_state_t *state, unsigned n, uint64_t v, bool sp)
{
	if (n == 31) {
		if (sp) {
			saved_state64(state)->sp = v;
		}
		return;
	}
	saved_state64(state)->x[n] = v;
}

static int
sweet_user_load(user_addr_t addr, unsigned bytes, uint64_t *v)
{
	uint32_t w = 0;

	*v = 0;
	if (bytes == 8 && (addr & 7) == 0) {
		return copyin_atomic64(addr, v);
	}
	if (bytes == 4 && (addr & 3) == 0) {
		int err = copyin_atomic32(addr, &w);
		if (err == 0) {
			*v = w;
		}
		return err;
	}
	if (bytes == 2 && (addr & 1) == 0) {
		int err = copyin_atomic32(addr & ~(user_addr_t)3, &w);
		if (err == 0) {
			*v = (w >> ((addr & 2) * 8)) & 0xffffu;
		}
		return err;
	}
	/*
	 * Aligned 2/4/8-byte loads use single-copy atomic helpers above; 1-byte loads
	 * are single-copy atomic on ARM64, while unaligned 2/4/8-byte LDAPUR falls back
	 * to non-atomic copyin() (matching ARMv8 unaligned non-single-copy-atomic semantics).
	 */
	return copyin(addr, v, bytes);
}

static int
sweet_user_store(user_addr_t addr, unsigned bytes, uint64_t v)
{
	if (bytes == 8 && (addr & 7) == 0) {
		return copyout_atomic64(v, addr);
	}
	if (bytes == 4 && (addr & 3) == 0) {
		return copyout_atomic32((uint32_t)v, addr);
	}
	/* 1-byte, 2-byte, and unaligned 4/8-byte STLUR fall back to copyout(). */
	return copyout(&v, addr, bytes);
}

static uint32_t
sweet_js_int32(uint64_t bits, bool *exact)
{
	bool negative = (bits >> 63) != 0;
	int exponent = (int)((bits >> 52) & 0x7ff);
	uint64_t fraction = bits & ((1ULL << 52) - 1);
	uint64_t mantissa = fraction | (1ULL << 52), integer;
	uint32_t result;
	bool inexact, overflow;

	if (exponent == 0x7ff) {
		*exact = false;
		return 0;
	}
	if (exponent == 0) {
		*exact = (fraction == 0 && !negative);
		return 0;
	}
	int shift = exponent - 1075;
	if (shift >= 0) {
		result = shift < 32 ? (uint32_t)(mantissa << shift) : 0;
		*exact = false;
		return negative ? (uint32_t)-result : result;
	}
	if (-shift >= 64) {
		integer = 0;
		inexact = true;
	} else {
		integer = mantissa >> -shift;
		inexact = (mantissa & ((1ULL << -shift) - 1)) != 0;
	}
	overflow = integer > (negative ? 0x80000000ULL : 0x7fffffffULL);
	result = (uint32_t)integer;
	*exact = !inexact && !overflow && !(negative && integer == 0);
	return negative ? (uint32_t)-result : result;
}

bool
sweet_emulate_user(arm_context_t *context)
{
	arm_saved_state_t *state = &context->ss;
	if (!is_saved_state64(state)) {
		return false;
	}
	uint64_t pc = saved_state64(state)->pc;
	uint32_t instr = 0;
	if (copyin((user_addr_t)pc, &instr, sizeof(instr)) != 0) {
		return false;
	}

	uint32_t cpsr = saved_state64(state)->cpsr;
	unsigned rd = instr & 31, rn = (instr >> 5) & 31, rm = (instr >> 16) & 31;

	/* FEAT_PAuth: RETAA/RETAB */
	if ((instr & 0xfffffbffU) == 0xd65f0bffU) {
		saved_state64(state)->pc = sweet_xreg(state, 30, false);
		return true;
	}
	/* FEAT_PAuth: BRAA/BRAB/BRAAZ/BRABZ */
	if ((instr & 0xfffff800U) == 0xd71f0800U || (instr & 0xfffff81fU) == 0xd61f081fU) {
		saved_state64(state)->pc = sweet_xreg(state, rn, false);
		return true;
	}
	/* FEAT_PAuth: BLRAA/BLRAB/BLRAAZ/BLRABZ */
	if ((instr & 0xfffff800U) == 0xd73f0800U || (instr & 0xfffff81fU) == 0xd63f081fU) {
		uint64_t target = sweet_xreg(state, rn, false);
		saved_state64(state)->lr = pc + 4;
		saved_state64(state)->pc = target;
		return true;
	}
	/*
	 * FEAT_PAuth: PAC*, AUT*, XPACI/XPACD (register forms).
	 * Unsigned/non-PAC userland on SM7250 never inserts PAC bits, so PAC/AUT/XPAC are NOPs
	 * (TBI top-byte tags, if any, remain untouched).
	 */
	if (((instr & 0xffffc000U) == 0xdac10000U && ((instr & (1U << 13)) == 0 || rn == 31)) ||
	    (instr & 0xfffffbe0U) == 0xdac143e0U) {
		saved_state64(state)->pc = pc + 4;
		return true;
	}
	/* FEAT_PAuth: PACGA Xd, Xn, Xm|SP */
	if ((instr & 0xffe0fc00U) == 0x9ac03000U) {
		sweet_set_xreg(state, rd, sweet_xreg(state, rn, false) ^ sweet_xreg(state, rm, false), false);
		saved_state64(state)->pc = pc + 4;
		return true;
	}
	/* FEAT_PAuth: LDRAA/LDRAB Xt, [Xn|SP, #simm10*8]{!} */
	if ((instr & 0xff200400U) == 0xf8200400U) {
		int64_t offset = (int64_t)((uint64_t)(((instr >> 12) & 0x1ff) | ((instr >> 13) & 0x200)) << 54) >> 51;
		user_addr_t addr = (user_addr_t)(sweet_xreg(state, rn, true) + (uint64_t)offset);
		uint64_t v = 0;
		if (sweet_user_load(addr, 8, &v) != 0) {
			sweet_emulate_bad_access(state, addr);
		}
		if (instr & (1U << 11)) {
			sweet_set_xreg(state, rn, addr, true);
		}
		sweet_set_xreg(state, rd, v, false);
		saved_state64(state)->pc = pc + 4;
		return true;
	}
	/* FEAT_LRCPC: LDAPR{B,H,W,X} Rt, [Xn|SP] */
	if ((instr & 0x3ffffc00U) == 0x38bfc000U) {
		unsigned bytes = 1U << (instr >> 30);
		user_addr_t addr = (user_addr_t)sweet_xreg(state, rn, true);
		uint64_t v = 0;
		if (sweet_user_load(addr, bytes, &v) != 0) {
			sweet_emulate_bad_access(state, addr);
		}
		__builtin_arm_dmb(DMB_ISHLD);
		sweet_set_xreg(state, rd, v, false);
		saved_state64(state)->pc = pc + 4;
		return true;
	}
	/* FEAT_LRCPC2: LDAPUR*, LDAPURS*, STLUR* */
	if ((instr & 0x3f200c00U) == 0x19000000U) {
		unsigned size = instr >> 30, opc = (instr >> 22) & 3;
		unsigned bytes = 1U << size;
		int64_t offset = (int64_t)((int32_t)(instr << 11) >> 23);
		user_addr_t addr = (user_addr_t)(sweet_xreg(state, rn, true) + (uint64_t)offset);
		uint64_t v = 0;

		if (opc == 0) { /* STLUR */
			v = sweet_xreg(state, rd, false);
			__builtin_arm_dmb(DMB_ISH);
			if (sweet_user_store(addr, bytes, v) != 0) {
				sweet_emulate_bad_access(state, addr);
			}
		} else {
			if ((opc == 2 && size == 3) || (opc == 3 && size >= 2)) {
				return false;
			}
			if (sweet_user_load(addr, bytes, &v) != 0) {
				sweet_emulate_bad_access(state, addr);
			}
			__builtin_arm_dmb(DMB_ISHLD);
			if (opc >= 2 && bytes < 8) {
				unsigned bits = 8U * bytes;
				v = (uint64_t)(((int64_t)(v << (64 - bits))) >> (64 - bits));
				if (opc == 3) {
					v &= 0xffffffffULL;
				}
			}
			sweet_set_xreg(state, rd, v, false);
		}
		saved_state64(state)->pc = pc + 4;
		return true;
	}
	/* FEAT_JSCVT: FJCVTZS Wd, Dn */
	if ((instr & 0xfffffc00U) == 0x1e7e0000U) {
		uint64_t bits;
		bool exact;
		__builtin_memcpy(&bits, &context->ns.ns_64.v.q[rn], sizeof(bits));
		uint32_t res = sweet_js_int32(bits, &exact);
		sweet_set_xreg(state, rd, res, false);
		saved_state64(state)->cpsr = (cpsr & ~0xf0000000U) | (exact ? 0x40000000U : 0);
		saved_state64(state)->pc = pc + 4;
		return true;
	}
	/* SB */
	if (instr == 0xd50330ffU) {
		__builtin_arm_dsb(DSB_SY);
		__builtin_arm_isb(ISB_SY);
		saved_state64(state)->pc = pc + 4;
		return true;
	}
	/* FEAT_FlagM / FlagM2: CFINV, AXFLAG, XAFLAG, RMIF, SETF8/SETF16 */
	if (instr == 0xd500401fU) { /* CFINV */
		saved_state64(state)->cpsr = cpsr ^ (1U << 29);
		saved_state64(state)->pc = pc + 4;
		return true;
	}
	if (instr == 0xd500405fU || instr == 0xd500403fU) { /* AXFLAG / XAFLAG */
		bool z = (cpsr >> 30) & 1, c = (cpsr >> 29) & 1, v = (cpsr >> 28) & 1;
		bool nn, nz, nc, nv;
		if (instr == 0xd500405fU) {
			nn = false; nz = z || v; nc = c && !v; nv = false;
		} else {
			nn = !c && !z; nz = z && c; nc = c || z; nv = !c && z;
		}
		cpsr = (cpsr & ~0xf0000000U) | ((uint32_t)nn << 31) | ((uint32_t)nz << 30) |
		    ((uint32_t)nc << 29) | ((uint32_t)nv << 28);
		saved_state64(state)->cpsr = cpsr;
		saved_state64(state)->pc = pc + 4;
		return true;
	}
	if ((instr & 0xffe07c10U) == 0xba000400U) { /* RMIF */
		unsigned shift = (instr >> 15) & 63, mask = instr & 15;
		uint64_t x = sweet_xreg(state, rn, false);
		uint64_t t = shift ? ((x >> shift) | (x << (64 - shift))) : x;
		for (unsigned i = 0; i < 4; i++) {
			if (mask & (1U << i)) {
				uint32_t bit = 1U << (28 + i);
				cpsr = (t & (1ULL << i)) ? (cpsr | bit) : (cpsr & ~bit);
			}
		}
		saved_state64(state)->cpsr = cpsr;
		saved_state64(state)->pc = pc + 4;
		return true;
	}
	if ((instr & 0xffffbc1fU) == 0x3a00080dU) { /* SETF8 / SETF16 */
		unsigned msb = (instr & (1U << 14)) ? 15 : 7;
		uint64_t x = sweet_xreg(state, rn, false);
		bool n = (x >> msb) & 1;
		bool z = (x & ((1ULL << (msb + 1)) - 1)) == 0;
		bool v = (((x >> (msb + 1)) ^ (x >> msb)) & 1) != 0;
		cpsr = (cpsr & ~0xd0000000U) | ((uint32_t)n << 31) | ((uint32_t)z << 30) | ((uint32_t)v << 28);
		saved_state64(state)->cpsr = cpsr;
		saved_state64(state)->pc = pc + 4;
		return true;
	}
	/* FEAT_DIT: MSR/MRS DIT */
	if ((instr & 0xfffff0ffU) == 0xd503405fU || (instr & 0xffffffe0U) == 0xd51b42a0U) {
		saved_state64(state)->pc = pc + 4;
		return true;
	}
	if ((instr & 0xffffffe0U) == 0xd53b42a0U) {
		sweet_set_xreg(state, rd, 0, false);
		saved_state64(state)->pc = pc + 4;
		return true;
	}
	return false;
}

#endif /* ARM64_BOARD_CONFIG_SWEET */
