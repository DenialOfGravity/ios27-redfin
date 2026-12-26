/*
 * Board config for NamiOS (ARMv8.2 non-Apple Qualcomm SoCs, 16K pages, GICv3, no PAC).
 * Per-device topology and early framebuffer geometry come from devices/<board>/device.toml
 * via <pexpert/arm64/nami_board_gen.h>.
 *
 * Generic ARM (no APPLE_ARM64_ARCH_FAMILY: none of Apple's implementation-defined
 * system registers exist), 16K pages and GICv3. The GIC has two security states
 * (GICD_TYPER SecurityExtn=1): Group 0 belongs to TrustZone, so every interrupt,
 * including the timer, is a Group 1 IRQ taken through sleh_irq().
 */

#ifndef _PEXPERT_ARM64_NAMI_H
#define _PEXPERT_ARM64_NAMI_H

#include <pexpert/arm64/nami_board_gen.h>

#define NO_MONITOR                1
#define NO_ECORE                  1

#define NAMI                      1
#define SWEET                     1 /* legacy alias while drivers finish Phase 3 migration */
#define CPMU_PMC_COUNT            10 /* placeholder; Apple KPC is disabled */

#define SWEET_SMP_MAX_CPUS        NAMI_SMP_MAX_CPUS
/*
 * KRN-07: asymmetric clusters for the Edge scheduler. Topology comes from devices/<board>/device.toml
 * via nami_board_gen.h (SM7250 redfin: CPU0-5 Cortex-A55 E, CPU6-7 Cortex-A76 P).
 * Boot-args: sweetamp=0 one SMP-typed cluster, sweetampp=N first P core.
 */
#define SWEET_AMP                 NAMI_AMP
#define SWEET_AMP_FIRST_P         NAMI_AMP_FIRST_P
#define __ARM_AMP__               1

#define ARM_ARCH_TIMER
#define __ARM_ARCH__              8
#define __ARM_VMSA__              8
#define __ARM_VFP__               4
#define __ARM_COHERENT_CACHE__    1
#define __ARM_DEBUG__             7
#define __ARM_ENABLE_SWAP__       1
#define __ARM_V8_CRYPTO_EXTENSIONS__ 1
#define __ARM_PAN_AVAILABLE__     1
#define __ARM_16K_PG__            1

#define HAS_GIC_V3                1
#define HAS_CONTINUOUS_HWCLOCK    1 /* SM7250 19.2 MHz QTimer ticks across AP sleep */

#ifndef ASSEMBLER
#define PLATFORM_PANIC_LOG_DISABLED
#endif /* ! ASSEMBLER */

/*
 * Qualcomm numbers the architected timer PPIs 1/2/3/0 (secure phys, phys,
 * virt, hyp) instead of the usual 13/14/11/10: the virtual timer XNU uses
 * (CNTV) is INTID 16 + 3 = 19.
 */
#define SWEET_VTIMER_INTID        NAMI_VTIMER_INTID
#define SWEET_IPI_SGI             NAMI_IPI_SGI       // SGI used for cross-CPU signals

/* Early boot framebuffer geometry from devices/<board>/device.toml (nami_board_gen.h). */
#define SWEET_EARLY_FB_PA         NAMI_EARLY_FB_PA
#define SWEET_EARLY_FB_BLOCK_PA   NAMI_EARLY_FB_BLOCK_PA
#define SWEET_EARLY_FB_WIDTH      NAMI_EARLY_FB_WIDTH
#define SWEET_EARLY_FB_HEIGHT     NAMI_EARLY_FB_HEIGHT
#define SWEET_EARLY_FB_STRIDE     NAMI_EARLY_FB_STRIDE

#define GIC_SPURIOUS_IRQ          1023    // IRQ no. for GIC spurious interrupt

#define GICR_PE_SIZE              0x20000 // Size of each redistributor region

/* GICv3 register definitions; see GICv3 spec (Arm IHI 0069G) */
#define GICD_CTLR                 0x0

/* Non-secure view of GICD_CTLR (DS=0) */
#define GICD_CTLR_ENABLEGRP0      0x1
#define GICD_CTLR_ENABLEGRP1      0x1
#define GICD_CTLR_ENABLEGRP1A     0x2
#define GICD_CTLR_ARE_NS          0x10
#define GICD_CTLR_RWP             0x80000000

#define GICR_TYPER                              0x08
#define GICR_WAKER                              0x14
#define GICR_IGROUPR0                           0x10080
#define GICR_ISENABLER0                         0x10100
#define GICR_IPRIORITYR0                        0x10400

#define GICR_TYPER_AFFINITY_VALUE_SHIFT         32
#define GICR_TYPER_LAST                         0x10

#define GICR_WAKER_PROCESSORSLEEP               0x2
#define GICR_WAKER_CHILDRENASLEEP               0x4

#define ICC_CTLR_EOIMODE                        0x2

#define ICC_SRE_SRE                             0x1
/* End of GICv3 register definitions */

/*
 * xnu-12377's apple_arm64_cpu.h reads MPIDR_CORETYPE_* macros normally defined
 * in Apple's apple_arm64_regs.h. Provide generic placeholders for SWEET.
 */
#define MPIDR_CORETYPE_SHIFT      (16)
#define MPIDR_CORETYPE_WIDTH      (3)
#define MPIDR_CORETYPE_MASK       ((1ULL << MPIDR_CORETYPE_WIDTH) - 1)
#define MPIDR_CORETYPE_ACC_E      (0ULL)
#define MPIDR_CORETYPE_ACC_P      (1ULL)
#define MPIDR_CORETYPE_ACC_M      (4ULL)

#endif /* ! _PEXPERT_ARM64_NAMI_H */
