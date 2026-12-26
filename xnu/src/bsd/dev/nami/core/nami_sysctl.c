/*
 * nami_sysctl.c — NamiOS top-level `nami.*` structured sysctl tree.
 *
 * All NamiOS kernel controls live under `nami.<subsys>.*` rather than cluttering
 * Apple's flat `kern.*` namespace. During the SYS-10 transition, `kern_newsysctl.c`
 * also resolves legacy `kern.sweet_*` and `kern.nami_*` lookups via `name2oid`
 * while `nami.debug.legacy_sysctl_alias` is non-zero.
 */
#if defined(ARM64_BOARD_CONFIG_NAMI) || defined(ARM64_BOARD_CONFIG_SWEET)
#include <sys/param.h>
#include <sys/systm.h>
#include "nami_sysctl.h"

SYSCTL_NODE(, OID_AUTO, nami, CTLFLAG_RW | CTLFLAG_LOCKED, 0, "NamiOS subsystem controls");

SYSCTL_NODE(_nami, OID_AUTO, board,   CTLFLAG_RW | CTLFLAG_LOCKED, 0, "Board pack metadata and defaults");
SYSCTL_NODE(_nami, OID_AUTO, gpu,     CTLFLAG_RW | CTLFLAG_LOCKED, 0, "Adreno GPU, Metal transport, and coherency");
SYSCTL_NODE(_nami, OID_AUTO, display, CTLFLAG_RW | CTLFLAG_LOCKED, 0, "Display, framebuffer, scanout, and scaler");
SYSCTL_NODE(_nami, OID_AUTO, power,   CTLFLAG_RW | CTLFLAG_LOCKED, 0, "Battery, charger, thermal, RPMh, SPMI, and sleep");
SYSCTL_NODE(_nami, OID_AUTO, sched,   CTLFLAG_RW | CTLFLAG_LOCKED, 0, "AMP/CLPC scheduler, cpufreq, and stall control");
SYSCTL_NODE(_nami, OID_AUTO, ufs,     CTLFLAG_RW | CTLFLAG_LOCKED, 0, "UFS storage and APFS volume controls");
SYSCTL_NODE(_nami, OID_AUTO, usb,     CTLFLAG_RW | CTLFLAG_LOCKED, 0, "USB Ethernet gadget and transport");
SYSCTL_NODE(_nami, OID_AUTO, net,     CTLFLAG_RW | CTLFLAG_LOCKED, 0, "Wi-Fi, Bluetooth, cellular modem, IPA, and GNSS");
SYSCTL_NODE(_nami, OID_AUTO, audio,   CTLFLAG_RW | CTLFLAG_LOCKED, 0, "ADSP audio, speakers, voice, and haptics");
SYSCTL_NODE(_nami, OID_AUTO, cam,     CTLFLAG_RW | CTLFLAG_LOCKED, 0, "Camera, ICP, torch, and Venus video");
SYSCTL_NODE(_nami, OID_AUTO, input,   CTLFLAG_RW | CTLFLAG_LOCKED, 0, "Touch, keys, sensors, NFC, and Touch ID");
SYSCTL_NODE(_nami, OID_AUTO, sec,     CTLFLAG_RW | CTLFLAG_LOCKED, 0, "Passcode, QSEE, ACM, DSC, and exec inject");
SYSCTL_NODE(_nami, OID_AUTO, debug,   CTLFLAG_RW | CTLFLAG_LOCKED, 0, "Bring-up tracing and diagnostic controls");

int nami_legacy_sysctl_alias = 1;
SYSCTL_INT(_nami_debug, OID_AUTO, legacy_sysctl_alias, CTLFLAG_RW | CTLFLAG_LOCKED,
    &nami_legacy_sysctl_alias, 0, "Resolve legacy kern.sweet_* sysctlbyname lookups to nami.* (1=on, 0=off)");

#if !__ARM_RANGE_TLBI__
extern int sweet_pmap_refmod_range;
SYSCTL_INT(_nami_debug, OID_AUTO, pmap_refmod_range, CTLFLAG_RW | CTLFLAG_LOCKED,
    &sweet_pmap_refmod_range, 0, "Batch pmap_clear_refmod_range_options TLB flushes on SM7250");
#endif
#endif /* ARM64_BOARD_CONFIG_NAMI */
