/* Host-tested by tools/tests/shim-copy-test.c. */
#include "copy.h"

static inline void load2(uintptr_t a, uint64_t *x, uint64_t *y)
{
#ifdef __aarch64__
	__asm__ volatile("ldp %0, %1, [%2]" : "=r"(*x), "=r"(*y) : "r"(a) : "memory");
#else
	*x = ((volatile const uint64_t *)a)[0];
	*y = ((volatile const uint64_t *)a)[1];
#endif
}

static inline void store2(uintptr_t a, uint64_t x, uint64_t y)
{
#ifdef __aarch64__
	__asm__ volatile("stp %0, %1, [%2]" : : "r"(x), "r"(y), "r"(a) : "memory");
#else
	((volatile uint64_t *)a)[0] = x;
	((volatile uint64_t *)a)[1] = y;
#endif
}

void copy_wide(uintptr_t dst, uintptr_t src, uint64_t n)
{
	uintptr_t end = dst + ((n + 15) & ~15UL);
	unsigned sh = (src & 7) * 8;
	uint64_t x, y;

	if (!sh) {
		for (; dst < end; dst += 16, src += 16) {
			load2(src, &x, &y);
			store2(dst, x, y);
		}
		return;
	}
	/* Off an 8-byte boundary: read aligned words and merge neighbours. */
	src &= ~7UL;
	if (dst >= end)
		return;
	uint64_t prev = *(volatile const uint64_t *)src;
	for (src += 8; dst < end; dst += 16, src += 16) {
		load2(src, &x, &y);
		store2(dst, prev >> sh | x << (64 - sh), x >> sh | y << (64 - sh));
		prev = y;
	}
}

void fill_wide(uintptr_t dst, uint64_t v, uint64_t n)
{
	for (uintptr_t end = dst + ((n + 15) & ~15UL); dst < end; dst += 16)
		store2(dst, v, v);
}
