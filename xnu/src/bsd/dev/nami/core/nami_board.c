/*
 * nami_board.c — NamiOS declarative board metadata & default boot-arg visibility.
 *
 * All constants originate from devices/<codename>/device.toml via tools/gen-board.py
 * into <pexpert/arm64/nami_board_gen.h>.
 */
#if defined(ARM64_BOARD_CONFIG_NAMI) || defined(ARM64_BOARD_CONFIG_SWEET)
#include <sys/param.h>
#include <sys/systm.h>
#include <pexpert/pexpert.h>
#include <pexpert/arm64/nami_board_gen.h>
#include "nami_sysctl.h"

static char nami_board_codename[] = NAMI_BOARD_CODENAME;
static char nami_board_model[] = NAMI_BOARD_MODEL;
static char nami_board_soc[] = NAMI_SOC_NAME;
static char nami_board_defaults[] = NAMI_BOARD_DEFAULT_BOOTARGS;

SYSCTL_STRING(_nami_board, OID_AUTO, codename, CTLFLAG_RD | CTLFLAG_LOCKED,
    nami_board_codename, 0, "NamiOS compiled board pack codename");
SYSCTL_STRING(_nami_board, OID_AUTO, model, CTLFLAG_RD | CTLFLAG_LOCKED,
    nami_board_model, 0, "NamiOS compiled board model name");
SYSCTL_STRING(_nami_board, OID_AUTO, soc, CTLFLAG_RD | CTLFLAG_LOCKED,
    nami_board_soc, 0, "NamiOS compiled SoC name");
SYSCTL_STRING(_nami_board, OID_AUTO, defaults, CTLFLAG_RD | CTLFLAG_LOCKED,
    nami_board_defaults, 0, "NamiOS compiled board-default boot-args");
#endif /* ARM64_BOARD_CONFIG_NAMI */
