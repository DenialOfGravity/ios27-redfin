/*
 * GPU-32: apfs_w_alloc_run / the freeing of blocks on a synthetic, fragmented container, on the build host.
 *   cc -O2 -ffunction-sections -Wl,--gc-sections,--unresolved-symbols=ignore-all -I xnu/src/bsd/miscfs/apfs -o T tools/tests/apfs-alloc-test.c && ./T [CHUNKS] [FREE_PERCENT] [OPS]
 * Prints a hash of every address handed out (the same before and after a change that must not change the policy) and
 * the time an allocation takes, halving as apfs_fsw.c does; checks the runs' bounds against the bitmaps at the end.
 */
#include <stdio.h>
#include <stdlib.h>
#include <sys/param.h>
#include "apfs_w.c"

static uint64_t rs = 88172645463325252ull;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }

int
main(int argc, char **argv)
{
	uint64_t chunks = argc > 1 ? strtoull(argv[1], 0, 0) : 288, pct = argc > 2 ? strtoull(argv[2], 0, 0) : 3;
	uint64_t ops = argc > 3 ? strtoull(argv[3], 0, 0) : 3000, h = 14695981039346656037ull, tries = 0, got = 0, per;
	struct apfs_w w;
	struct timespec a, b;

	memset(&w, 0, sizeof(w));
	w.bs = 4096;
	w.xid = 9;
	w.sm = calloc(1, w.sm_size = 65536);
	w.nxsb = calloc(1, w.bs);
	SM(&w)->sm_blocks_per_chunk = 32768;
	SM(&w)->sm_chunks_per_cib = per = 100;
	w.chunk_count = chunks;
	w.cib_count = (uint32_t)((chunks + per - 1) / per);
	w.cib = calloc(w.cib_count, sizeof(*w.cib));
	w.chunk_bm = calloc(chunks, sizeof(*w.chunk_bm));
#ifndef OLD
	w.run_max = calloc(chunks, sizeof(*w.run_max));
#endif
	for (uint32_t c = 0; c < w.cib_count; c++) {
		w.cib[c].data = calloc(1, w.bs);
		((struct apfs_chunk_info_block *)(void *)w.cib[c].data)->cib_chunk_info_count = (uint32_t)per;
	}
	for (uint64_t c = 0; c < chunks; c++) {
		struct apfs_chunk_info *ci = chunk_info(&w, c, NULL);
		struct apfs_wblk *bm = calloc(1, sizeof(*bm));

		ci->ci_addr = c * 32768;
		ci->ci_block_count = c == chunks - 1 ? 20000 : 32768;
		bm->data = malloc(w.bs);
		memset(bm->data, 0xff, w.bs);
		w.chunk_bm[c] = bm;
		while (ci->ci_free_count < ci->ci_block_count * pct / 100) {
			uint64_t s = rnd() % ci->ci_block_count, n = 1 + rnd() % 12;
			for (; n && s < ci->ci_block_count; n--, s++) {
				if (bit_get(bm->data, s)) { bit_set(bm->data, s, false); ci->ci_free_count++; }
			}
		}
		MAIN(&w)->sm_free_count += ci->ci_free_count;
	}
	struct { uint64_t p, n; } *held = calloc(ops, sizeof(*held));
	uint64_t nh = 0;
	clock_gettime(CLOCK_MONOTONIC, &a);
	for (uint64_t i = 0; i < ops; i++) {
		uint64_t n = 1 + rnd() % (rnd() % 4 ? 16 : 1024), p = 0;
		int err;
		while (tries++, (err = apfs_w_alloc_run(&w, n, &p)) == ENOSPC && n > 1) n = (n + 1) / 2;
		if (err == 0) { held[nh].p = p; held[nh++].n = n; got += n; }
		h = (h ^ p) * 1099511628211ull; h = (h ^ n) * 1099511628211ull;
		while (nh > 200 || (nh && rnd() % 3 == 0)) {
			uint64_t k = rnd() % nh;
			if (mark_main(&w, held[k].p, held[k].n, false, NULL)) { puts("free failed"); return 1; }
			held[k] = held[--nh];
		}
	}
	clock_gettime(CLOCK_MONOTONIC, &b);
#ifndef OLD
	for (uint64_t c = 0; c < chunks; c++) {
		uint64_t run = 0, best = 0;
		for (uint64_t i = 0; i < chunk_info(&w, c, NULL)->ci_block_count; i++) {
			run = bit_get(w.chunk_bm[c]->data, i) ? 0 : run + 1;
			if (run > best) best = run;
		}
		if (w.run_max[c] != 0 && w.run_max[c] - 1 < best) { printf("chunk %llu: bound too low\n", (unsigned long long)c); return 1; }
		if (bm_longest_run(w.chunk_bm[c]->data, chunk_info(&w, c, NULL)->ci_block_count) != best) { puts("longest run wrong"); return 1; }
	}
#endif
	printf("hash %016llx  %llu writes, %llu tries, %llu blocks\n", (unsigned long long)h, (unsigned long long)ops,
	    (unsigned long long)tries, (unsigned long long)got);
	fprintf(stderr, "%.1f us a write\n", ((double)(b.tv_sec - a.tv_sec) * 1e9 + (double)(b.tv_nsec - a.tv_nsec)) / 1e3 / (double)ops);
	return 0;
}
