/*
 * memlat: load-to-use latency (random pointer chase, 64-byte lines) and one-thread read bandwidth per buffer size, with
 * the core each round ran on. Shows what a clock vote (L3 0x18321920, DDR MC0/SH0, CPU) is worth: L1/L2 rows move with
 * the core clock only, 128K-1M rows with L3, 4M+ rows with LLCC/DDR.
 *   memlat [-e] [-m MS] [KB...]     -e: background QoS (little cores), default user-interactive (big cores)
 *                                   -m: time per size (default 60 ms x 5 rounds, the median of the rounds that stayed
 *                                   on one core of the wanted kind); sizes default 16 .. 65536 KB
 *   memlat -l SECS                  loop getppid for SECS (a target for the kernel profiler, p prof start memlat)
 *   memlat -a                       costs of the instructions kernel entry/exit and locks are made of (LSE atomics,
 *                                   exclusives, barriers, timebase read), alone on a private cache line
 *   memlat -s                       syscall costs: getppid (BSD), mach_absolute_time, clock_gettime, mach_msg-free trap
 */
#include <pthread.h>
#include <pthread/qos.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <mach/mach.h>
#include <mach/mach_time.h>

extern int pthread_cpu_number_np(size_t *cpu);

#define ROUNDS 5
#define LINE 64
static uint64_t rng = 88172645463325252ull;
static mach_timebase_info_data_t tb;

static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }
static double ns(uint64_t t) { return (double)t * tb.numer / tb.denom; }
static int cpu(void) { size_t c = 99; pthread_cpu_number_np(&c); return (int)c; }
static int cmpd(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }

static volatile uintptr_t psink;
static volatile uint64_t usink;

static void
one_size(size_t kb, int little, unsigned ms)
{
	size_t bytes = kb << 10, n = bytes / LINE;
	char *buf = NULL;
	uint32_t *ord = malloc(n * sizeof(*ord));
	if (posix_memalign((void **)&buf, 16384, bytes) != 0 || !ord) {
		printf("%8zu KB: no memory\n", kb);
		free(ord);
		return;
	}
	for (size_t i = 0; i < n; i++)
		ord[i] = (uint32_t)i;
	for (size_t i = n - 1; i > 0; i--) {
		size_t j = rnd() % (i + 1);
		uint32_t t = ord[i]; ord[i] = ord[j]; ord[j] = t;
	}
	memset(buf, 1, bytes);
	for (size_t i = 0; i < n; i++)
		*(void **)(buf + (size_t)ord[i] * LINE) = buf + (size_t)ord[(i + 1) % n] * LINE;
	free(ord);

	double lat[ROUNDS], bw[ROUNDS];
	int good = 0, cpus = 0;
	void **p = (void **)buf;
	for (size_t i = 0; i < n; i++)          /* warm */
		p = *p;
	for (int r = 0, tries = 0; r < ROUNDS && tries < 4 * ROUNDS; tries++) {
		int c0 = cpu();
		uint64_t t0 = mach_absolute_time(), t1, steps = 0;
		do {
			for (int k = 0; k < 4096; k++)
				p = *p;
			steps += 4096;
			t1 = mach_absolute_time();
		} while (ns(t1 - t0) < ms * 1e6);
		uint64_t s = 0, by = 0, t2 = mach_absolute_time(), t3;
		do {
			const uint64_t *a = (const uint64_t *)buf;
			for (size_t i = 0; i < bytes / 8; i += 8)
				s += a[i] ^ a[i + 2] ^ a[i + 4] ^ a[i + 6];
			by += bytes;
			t3 = mach_absolute_time();
		} while (ns(t3 - t2) < ms * 0.5e6);
		usink += s;
		int c1 = cpu();
		if (c0 != c1 || (little ? c0 >= 6 : c0 < 6))
			continue;
		cpus |= 1 << c0;
		lat[good] = ns(t1 - t0) / (double)steps;
		bw[good++] = (double)by / ns(t3 - t2);
		r++;
	}
	psink = (uintptr_t)p;
	if (!good) {
		printf("%8zu KB: never stayed on a %s core\n", kb, little ? "little" : "big");
	} else {
		qsort(lat, (size_t)good, sizeof(double), cmpd);
		qsort(bw, (size_t)good, sizeof(double), cmpd);
		printf("%8zu KB: %7.2f ns (%.2f-%.2f)  read %6.2f GB/s  rounds %d cpus 0x%02x\n", kb, lat[good / 2], lat[0],
		    lat[good - 1], bw[good / 2], good, cpus);
	}
	fflush(stdout);
	free(buf);
}

#define COST(name, expr) do { \
	double b[9]; \
	for (int r = 0; r < 9; r++) { \
		uint64_t t0 = mach_absolute_time(); \
		for (int i = 0; i < 20000; i++) { usink += (uint64_t)(expr); } \
		b[r] = ns(mach_absolute_time() - t0) / 20000; \
	} \
	qsort(b, 9, sizeof(double), cmpd); \
	printf("%-28s %8.1f ns (min %.1f max %.1f) cpu %d\n", name, b[4], b[0], b[8], cpu()); \
} while (0)

static void *
work(void *arg)
{
	char **av = arg;
	int little = 0, sys = 0, loop = 0, ins = 0;
	unsigned ms = 60;
	while (*av && av[0][0] == '-') {
		if (av[0][1] == 'e') little = 1;
		else if (av[0][1] == 's') sys = 1;
		else if (av[0][1] == 'a') ins = 1;
		else if (av[0][1] == 'l' && av[1]) { loop = atoi(av[1]); av++; }
		else if (av[0][1] == 'm' && av[1]) { ms = (unsigned)atoi(av[1]); av++; }
		av++;
	}
	pthread_set_qos_class_self_np(little ? QOS_CLASS_BACKGROUND : QOS_CLASS_USER_INTERACTIVE, 0);
	/* let the governor and the placement settle on this thread */
	for (uint64_t t0 = mach_absolute_time(); ns(mach_absolute_time() - t0) < 200e6;)
		usink++;
	if (loop) {
		uint64_t n = 0, t0 = mach_absolute_time();
		while (ns(mach_absolute_time() - t0) < loop * 1e9)
			for (int i = 0; i < 1000; i++, n++)
				usink += (uint64_t)getppid();
		printf("getppid loop: %.1f ns each, cpu %d\n", ns(mach_absolute_time() - t0) / (double)n, cpu());
		return NULL;
	}
	if (ins) {
		static _Alignas(128) uint32_t w[32];
		uint32_t *q = w;
#define INS(name, text) COST(name, ({ uint64_t a_ = 1, b_ = 0, c_; __asm__ volatile(".arch armv8.2-a\n" text \
	: "+r"(a_), "+r"(b_), "=&r"(c_) : "r"(q) : "memory", "cc"); b_; }))
		INS("empty loop", "nop");
		INS("ldr+add+str", "ldr %w1,[%3]\nadd %w1,%w1,#1\nstr %w1,[%3]");
		INS("ldadd", "ldadd %w0,%w1,[%3]");
		INS("ldaddal", "ldaddal %w0,%w1,[%3]");
		INS("stadd", "stadd %w0,[%3]");
		INS("casal", "mov %w1,wzr\ncasal %w1,%w0,[%3]");
		INS("ldxr+stxr", "1: ldxr %w1,[%3]\nadd %w1,%w1,#1\nstxr %w2,%w1,[%3]\ncbnz %w2,1b");
		INS("ldaxr+stlxr", "1: ldaxr %w1,[%3]\nadd %w1,%w1,#1\nstlxr %w2,%w1,[%3]\ncbnz %w2,1b");
		INS("dmb ish", "dmb ish");
		INS("str+dmb ish", "str %w0,[%3]\ndmb ish");
		INS("ldadd+dmb ish+str+dmb+ldadd", "ldadd %w0,%w1,[%3]\ndmb ish\nstr %w0,[%3,#8]\ndmb ish\nldadd %w0,%w1,[%3]");
		INS("ldapr/ldar", "ldar %w1,[%3]");
		INS("isb", "isb");
		INS("mrs CNTVCT", "mrs %1,CNTVCT_EL0");
		INS("mrs FPCR", "mrs %1,FPCR");
		INS("mrs+msr FPCR", "mrs %1,FPCR\nmsr FPCR,%1");
		INS("mrs+msr FPSR", "mrs %1,FPSR\nmsr FPSR,%1");
		return NULL;
	}
	if (sys) {
		struct timespec ts;
		COST("getppid", getppid());
		COST("mach_absolute_time", mach_absolute_time());
		COST("clock_gettime(MONOTONIC)", clock_gettime(CLOCK_MONOTONIC, &ts));
		COST("clock_gettime(REALTIME)", clock_gettime(CLOCK_REALTIME, &ts));
		COST("mach_task_self port ref", mach_port_mod_refs(mach_task_self(), mach_task_self(), MACH_PORT_RIGHT_SEND, 0));
		return NULL;
	}
	if (*av) {
		for (; *av; av++)
			one_size((size_t)strtoul(*av, NULL, 0), little, ms);
		return NULL;
	}
	static const size_t kbs[] = { 16, 32, 128, 256, 512, 1024, 2048, 4096, 16384, 65536 };
	for (size_t i = 0; i < sizeof(kbs) / sizeof(kbs[0]); i++)
		one_size(kbs[i], little, ms);
	return NULL;
}

int
main(int argc, char **argv)
{
	(void)argc;
	mach_timebase_info(&tb);
	pthread_t t;
	pthread_create(&t, NULL, work, argv + 1);
	pthread_join(t, NULL);
	return 0;
}
