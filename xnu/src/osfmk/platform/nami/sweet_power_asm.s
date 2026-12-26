/*
 * PWR-01: Boot CPU PSCI CPU_SUSPEND C-context save/restore assembly for SM7250.
 *
 * Separated from osfmk/arm64/start.s into a SWEET-owned assembly file so
 * start.s stays within Apple-file diff headroom (start.s keeps only the
 * reset_vector whitelist check and sweet_syssleep_psci_resume_entry branch
 * to local label start_cpu).
 */
#include <arm64/asm.h>
#include <machine/asm.h>
#include <pexpert/arm64/board_config.h>

#if defined(ARM64_BOARD_CONFIG_SWEET)

/*
 * int64_t sweet_syssleep_psci_suspend(uint32_t state, uint64_t entry_pa,
 *                                     uint64_t context_id, uint64_t *ctx_buf);
 * Returns 1 if CPU powered down and resumed via sweet_syssleep_psci_resume_entry,
 * 0 if PSCI returned without power-down, or <0 on PSCI error.
 */
	.text
	.align 2
	.globl EXT(sweet_syssleep_psci_suspend)
LEXT(sweet_syssleep_psci_suspend)
	stp		x19, x20, [x3, #0]
	stp		x21, x22, [x3, #16]
	stp		x23, x24, [x3, #32]
	stp		x25, x26, [x3, #48]
	stp		x27, x28, [x3, #64]
	stp		x29, x30, [x3, #80]
	mov		x9, sp
	mrs		x10, TPIDR_EL1
	stp		x9, x10, [x3, #96]
	dc		cvac, x3
	add		x9, x3, #64
	dc		cvac, x9
	dsb		sy
	mov		x9, x0
	mov		x10, x1
	mov		x11, x2
	MOV64	x0, 0xC4000001
	mov		x1, x9
	mov		x2, x10
	mov		x3, x11
	smc		#0
	sxtw	x0, w0
	ret

	.text
	.align 2
	.globl EXT(sweet_syssleep_psci_resume_asm)
LEXT(sweet_syssleep_psci_resume_asm)
	adrp	x3, EXT(sweet_syssleep_ctx)@page
	add		x3, x3, EXT(sweet_syssleep_ctx)@pageoff
	ldp		x19, x20, [x3, #0]
	ldp		x21, x22, [x3, #16]
	ldp		x23, x24, [x3, #32]
	ldp		x25, x26, [x3, #48]
	ldp		x27, x28, [x3, #64]
	ldp		x29, x30, [x3, #80]
	ldp		x9, x10, [x3, #96]
	mov		sp, x9
	msr		TPIDR_EL1, x10
	isb
	mov		x0, #1
	ret

#endif /* ARM64_BOARD_CONFIG_SWEET */
