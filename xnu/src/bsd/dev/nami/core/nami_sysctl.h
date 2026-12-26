/*
 * nami_sysctl.h — NamiOS top-level `nami.*` structured sysctl hierarchy declarations.
 */
#ifndef _NAMI_SYSCTL_H_
#define _NAMI_SYSCTL_H_

#include <sys/sysctl.h>

#ifdef __cplusplus
extern "C" {
#endif

SYSCTL_DECL(_nami);
SYSCTL_DECL(_nami_board);
SYSCTL_DECL(_nami_gpu);
SYSCTL_DECL(_nami_display);
SYSCTL_DECL(_nami_power);
SYSCTL_DECL(_nami_sched);
SYSCTL_DECL(_nami_ufs);
SYSCTL_DECL(_nami_usb);
SYSCTL_DECL(_nami_net);
SYSCTL_DECL(_nami_audio);
SYSCTL_DECL(_nami_cam);
SYSCTL_DECL(_nami_input);
SYSCTL_DECL(_nami_sec);
SYSCTL_DECL(_nami_debug);

extern int nami_legacy_sysctl_alias;

#ifdef __cplusplus
}
#endif

#endif /* !_NAMI_SYSCTL_H_ */
