/*
 * membw: CPU memory bandwidth (reads and copies of buffers far larger than the caches), to see where the DDR
 * clock sits (RPMh BCM MC0/SH0 votes).
 *   membw [THREADS] [MB]     default 8 threads, 32 MB each; best of 6 rounds, all threads at once
 */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <mach/mach_time.h>

static int parse_range(const char *s, long lo, long hi, long *out)
{
	char *e = NULL;
	errno = 0;
	long v = strtol(s, &e, 10);
	if (errno != 0 || e == s || *e != 0 || v < lo || v > hi)
		return -1;
	*out = v;
	return 0;
}

static size_t n;
static volatile uint64_t sink;

static double now_s(void)
{
	static mach_timebase_info_data_t tb;
	if (!tb.denom)
		mach_timebase_info(&tb);
	return (double)mach_absolute_time() * tb.numer / tb.denom / 1e9;
}

struct job { uint64_t *a, *b; double rd, cp; };

static void *worker(void *arg)
{
	struct job *j = arg;
	for (int r = 0; r < 6; r++) {
		double t0 = now_s();
		uint64_t s = 0;
		for (size_t i = 0; i < n / 8; i += 8)
			s += j->a[i] + j->a[i + 1] + j->a[i + 2] + j->a[i + 3] + j->a[i + 4] + j->a[i + 5] + j->a[i + 6] + j->a[i + 7];
		double t1 = now_s();
		memcpy(j->b, j->a, n);
		__asm__ volatile("" ::: "memory");
		double t2 = now_s();
		sink += s + j->b[r];
		if (r && t1 > t0 && (double)n / (t1 - t0) > j->rd)
			j->rd = (double)n / (t1 - t0);
		if (r && t2 > t1 && 2.0 * n / (t2 - t1) > j->cp)
			j->cp = 2.0 * n / (t2 - t1);
	}
	return NULL;
}

int main(int argc, char **argv)
{
	long threads_l = 8, mb_l = 32;
	if (argc > 1 && parse_range(argv[1], 1, 64, &threads_l) < 0) {
		fprintf(stderr, "membw: THREADS must be 1..64\n");
		return 2;
	}
	if (argc > 2 && parse_range(argv[2], 1, 4096, &mb_l) < 0) {
		fprintf(stderr, "membw: MB must be 1..4096\n");
		return 2;
	}
	int threads = (int)threads_l;
	n = (size_t)mb_l << 20;
	pthread_t t[64];
	struct job j[64];
	memset(j, 0, sizeof(j));
	for (int i = 0; i < threads; i++) {
		j[i].a = malloc(n);
		j[i].b = malloc(n);
		if (j[i].a == NULL || j[i].b == NULL) {
			fprintf(stderr, "membw: malloc(%zu) failed for thread %d\n", n, i);
			for (int k = 0; k <= i; k++) {
				free(j[k].a);
				free(j[k].b);
			}
			return 1;
		}
		memset(j[i].a, i + 1, n);
		memset(j[i].b, 0, n);
		j[i].rd = j[i].cp = 0;
	}
	double t0 = now_s();
	int started = 0;
	for (int i = 0; i < threads; i++) {
		if (pthread_create(&t[i], NULL, worker, &j[i]) != 0) {
			perror("membw: pthread_create");
			for (int k = 0; k < started; k++)
				pthread_join(t[k], NULL);
			for (int k = 0; k < threads; k++) {
				free(j[k].a);
				free(j[k].b);
			}
			return 1;
		}
		started++;
	}
	double rd = 0, cp = 0;
	for (int i = 0; i < threads; i++) {
		pthread_join(t[i], NULL);
		rd += j[i].rd;
		cp += j[i].cp;
		free(j[i].a);
		free(j[i].b);
	}
	double dt = now_s() - t0;
	double total = dt > 0 ? 6.0 * threads * 3.0 * n / dt / 1e9 : 0.0;
	printf("membw: %d threads x %zu MB: read %.2f GB/s, memcpy %.2f GB/s (sum of per-thread bests), overall %.2f GB/s\n",
	       threads, n >> 20, rd / 1e9, cp / 1e9, total);
	return 0;
}
