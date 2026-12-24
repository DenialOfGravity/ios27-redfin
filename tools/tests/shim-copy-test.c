/* Host test for shim/copy.c: cc -O2 -fsanitize=undefined -Ishim shim/copy.c tools/tests/shim-copy-test.c && ./a.out */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "copy.h"

int main(void)
{
	static _Alignas(16) uint8_t src[4096], dst[4096], want[4096];
	int runs = 0;

	for (unsigned i = 0; i < sizeof(src); i++)
		src[i] = (uint8_t)(rand() >> 7);
	for (unsigned off = 0; off < 16; off++)
		for (unsigned n = 0; n <= 1024; n += 16) {
			memset(dst, 0xaa, sizeof(dst));
			memset(want, 0xaa, sizeof(want));
			memcpy(want + 64, src + 32 + off, n);
			copy_wide((uintptr_t)dst + 64, (uintptr_t)src + 32 + off, n);
			if (memcmp(dst, want, sizeof(dst))) {
				printf("copy_wide FAILED: src offset %u, %u bytes\n", off, n);
				return 1;
			}
			memset(want + 64, 0x5b, n);
			fill_wide((uintptr_t)dst + 64, 0x5b5b5b5b5b5b5b5bULL, n);
			if (memcmp(dst, want, sizeof(dst))) {
				printf("fill_wide FAILED: %u bytes\n", n);
				return 1;
			}
			runs++;
		}
	printf("shim copy: %d cases ok\n", runs);
	return 0;
}
