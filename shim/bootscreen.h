#pragma once
#include <stdint.h>

/* The boot screen: "ios27-redfin is booting" and a redfin that eats its way to the kernel. */
void bs_start(void);
void bs_status(const char *what);			/* one line under the fish */
void bs_progress(uint64_t done, uint64_t total);	/* fish position and percentage */
void bs_error(const char *why);				/* dead fish, the reason, the end of the log */
