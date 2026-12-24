#pragma once
#include <stdint.h>

/*
 * Bulk memory primitives for a CPU that runs with the MMU off, where every
 * access is an aligned Device access: as few and as wide as possible.
 * dst and n are multiples of 16 (n is rounded up); src may have any alignment,
 * and up to 16 bytes past its end are read. Regions must not overlap.
 */
void copy_wide(uintptr_t dst, uintptr_t src, uint64_t n);
void fill_wide(uintptr_t dst, uint64_t v, uint64_t n);
