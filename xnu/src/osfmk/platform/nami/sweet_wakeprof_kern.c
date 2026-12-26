/*
 * Standalone SWEET kernel_task wakeup & IRQ profiler (kern.sweet_wake_prof, default 0 = off;
 * sysctls live in bsd/dev/sweet_wakeprof.c). Ported from ios-redfin (redfin 1310) into a
 * SWEET-owned translation unit to keep stock Apple file diffs minimal.
 */
#include <pexpert/arm64/board_config.h>

#if defined(ARM64_BOARD_CONFIG_SWEET)

#include <kern/thread.h>
#include <kern/task.h>
#include <kern/clock.h>
#include <kern/backtrace.h>
#include <kern/misc_protos.h>
#include <string.h>
#include <os/atomic_private.h>
#include <vm/vm_kern.h>
#include <mach/vm_param.h>

extern vm_offset_t vm_kernel_slide;
extern uint32_t sweet_vtimer_intid;

#define SWEET_IRQ_N     1024u
#define SWP_N           256u
#define SWP_BT          5u

int sweet_wake_prof;
uint32_t sweet_irq_cnt[SWEET_IRQ_N];

struct swp_ent {
	uint64_t key;
	uint64_t ev, cont, tid;
	uintptr_t bt[SWP_BT];
	uint32_t n[3];          /* awakened, timed out, other */
	uint32_t ready;
};

static struct swp_ent swp_tab[SWP_N];
static uint32_t swp_overflow, swp_nokey, swp_gen = 1;
static uint64_t swp_t0;

void sweet_wake_prof_wait(thread_t thread, event64_t ev);
void sweet_wake_prof_go(thread_t thread, wait_result_t wr);
void sweet_wake_prof_reset(int on);
int sweet_wake_top_fmt(char *buf, size_t len);
int sweet_irq_top_fmt(char *buf, size_t len);

static inline uint64_t
swp_mix(uint64_t h, uint64_t v)
{
	h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
	return h * 0xff51afd7ed558ccdULL;
}

/* at waitq_assert_wait64_locked: thread (and waitq) locked, splsched */
void __attribute__((noinline))
sweet_wake_prof_wait(thread_t thread, event64_t ev)
{
	if (thread != current_thread() || get_threadtask(thread) != kernel_task) {
		return;
	}
	uintptr_t bt[SWP_BT + 2] = { 0 };
	(void)backtrace(bt, SWP_BT + 2, NULL, NULL);
	uint64_t h = swp_mix(0x5eed, (uint64_t)ev);
	for (unsigned i = 0; i < SWP_BT; i++) {
		thread->sweet_wake_bt[i] = bt[i + 2];
		h = swp_mix(h, bt[i + 2]);
	}
	thread->sweet_wake_ev = ev;
	thread->sweet_wake_gen = swp_gen;
	thread->sweet_wake_key = h ? h : 1;
}

/* at thread_go: thread locked, splsched */
void
sweet_wake_prof_go(thread_t thread, wait_result_t wr)
{
	uint64_t key = thread->sweet_wake_key;
	if (key == 0 || thread->sweet_wake_gen != swp_gen) {
		if (get_threadtask(thread) == kernel_task) {
			os_atomic_inc(&swp_nokey, relaxed);
		}
		return;
	}
	thread->sweet_wake_key = 0;
	uint64_t cont = (uint64_t)(uintptr_t)thread->continuation;
	key = swp_mix(key, cont);
	key = key ? key : 1;
	unsigned col = wr == THREAD_AWAKENED ? 0 : wr == THREAD_TIMED_OUT ? 1 : 2;
	for (unsigned i = 0; i < 32; i++) {
		struct swp_ent *e = &swp_tab[(key + i) & (SWP_N - 1)];
		uint64_t k = os_atomic_load(&e->key, relaxed);
		if (k == 0) {
			if (os_atomic_cmpxchg(&e->key, 0ULL, key, relaxed)) {
				e->ev = (uint64_t)thread->sweet_wake_ev;
				e->cont = cont;
				e->tid = thread->thread_id;
				for (unsigned j = 0; j < SWP_BT; j++) {
					e->bt[j] = thread->sweet_wake_bt[j];
				}
				os_atomic_store(&e->ready, 1u, release);
				os_atomic_inc(&e->n[col], relaxed);
				return;
			}
			k = os_atomic_load(&e->key, relaxed);
		}
		if (k == key) {
			os_atomic_inc(&e->n[col], relaxed);
			return;
		}
	}
	os_atomic_inc(&swp_overflow, relaxed);
}

void
sweet_wake_prof_reset(int on)
{
	os_atomic_store(&sweet_wake_prof, 0, relaxed);
	delay(2000);
	bzero(swp_tab, sizeof(swp_tab));
	bzero(sweet_irq_cnt, sizeof(sweet_irq_cnt));
	swp_overflow = swp_nokey = 0;
	os_atomic_inc(&swp_gen, relaxed);
	swp_t0 = mach_absolute_time();
	os_atomic_thread_fence(seq_cst);
	os_atomic_store(&sweet_wake_prof, on, relaxed);
}

static uint64_t
swp_ms(void)
{
	uint64_t ns = 0;
	if (swp_t0) {
		absolutetime_to_nanoseconds(mach_absolute_time() - swp_t0, &ns);
	}
	return ns / NSEC_PER_MSEC;
}

int
sweet_wake_top_fmt(char *buf, size_t len)
{
	uint8_t used[SWP_N];
	uint32_t tot[3] = { 0, 0, 0 }, entries = 0;
	int n, w;

	if (len == 0) {
		return 0;
	}
	bzero(used, sizeof(used));
	for (unsigned i = 0; i < SWP_N; i++) {
		struct swp_ent *e = &swp_tab[i];
		if (os_atomic_load(&e->ready, acquire) && os_atomic_load(&e->key, relaxed)) {
			entries++;
			for (unsigned c = 0; c < 3; c++) {
				tot[c] += os_atomic_load(&e->n[c], relaxed);
			}
		}
	}
	w = snprintf(buf, len, "prof %d ms %llu slide 0x%lx entries %u overflow %u nokey %u total awakened %u timedout %u other %u\n"
	    "# event cont awakened timedout other tid bt(5, caller-most last)\n",
	    sweet_wake_prof, swp_ms(), (unsigned long)vm_kernel_slide, entries, swp_overflow, swp_nokey, tot[0], tot[1], tot[2]);
	if (w < 0) {
		return 0;
	}
	if ((size_t)w >= len) {
		return (int)(len - 1);
	}
	n = w;
	for (unsigned r = 0; r < 32 && (size_t)n < len - 1; r++) {
		unsigned best = SWP_N;
		uint64_t bestn = 0;
		for (unsigned i = 0; i < SWP_N; i++) {
			struct swp_ent *e = &swp_tab[i];
			if (!used[i] && os_atomic_load(&e->ready, acquire) && os_atomic_load(&e->key, relaxed)) {
				uint64_t t = (uint64_t)os_atomic_load(&e->n[0], relaxed) +
				    os_atomic_load(&e->n[1], relaxed) + os_atomic_load(&e->n[2], relaxed);
				if (t > bestn) {
					best = i;
					bestn = t;
				}
			}
		}
		if (best == SWP_N) {
			break;
		}
		used[best] = 1;
		struct swp_ent *e = &swp_tab[best];
		if (len - (size_t)n < 200) {
			break;
		}
		w = snprintf(buf + n, len - (size_t)n, "0x%llx 0x%llx %u %u %u %llu 0x%lx,0x%lx,0x%lx,0x%lx,0x%lx\n", e->ev, e->cont,
		    os_atomic_load(&e->n[0], relaxed), os_atomic_load(&e->n[1], relaxed), os_atomic_load(&e->n[2], relaxed),
		    e->tid, (unsigned long)e->bt[0], (unsigned long)e->bt[1], (unsigned long)e->bt[2],
		    (unsigned long)e->bt[3], (unsigned long)e->bt[4]);
		if (w < 0) {
			break;
		}
		if ((size_t)n + (size_t)w >= len) {
			n = (int)(len - 1);
			break;
		}
		n += w;
	}
	return n;
}

int
sweet_irq_top_fmt(char *buf, size_t len)
{
	uint8_t used[SWEET_IRQ_N];
	uint64_t total = 0;
	int n, w;

	if (len == 0) {
		return 0;
	}
	bzero(used, sizeof(used));
	for (unsigned i = 0; i < SWEET_IRQ_N; i++) {
		total += os_atomic_load(&sweet_irq_cnt[i], relaxed);
	}
	w = snprintf(buf, len, "prof %d ms %llu total %llu (vtimer %u, IPIs: INTID < 16)\n# intid count\n", sweet_wake_prof,
	    swp_ms(), total, sweet_vtimer_intid);
	if (w < 0) {
		return 0;
	}
	if ((size_t)w >= len) {
		return (int)(len - 1);
	}
	n = w;
	for (unsigned r = 0; r < 24 && (size_t)n < len - 1; r++) {
		unsigned best = SWEET_IRQ_N;
		uint32_t bestn = 0;
		for (unsigned i = 0; i < SWEET_IRQ_N; i++) {
			uint32_t cnt = os_atomic_load(&sweet_irq_cnt[i], relaxed);
			if (!used[i] && cnt > bestn) {
				best = i;
				bestn = cnt;
			}
		}
		if (best == SWEET_IRQ_N) {
			break;
		}
		used[best] = 1;
		if (len - (size_t)n < 40) {
			break;
		}
		w = snprintf(buf + n, len - (size_t)n, "%u %u\n", best, bestn);
		if (w < 0) {
			break;
		}
		if ((size_t)n + (size_t)w >= len) {
			n = (int)(len - 1);
			break;
		}
		n += w;
	}
	return n;
}

#endif /* ARM64_BOARD_CONFIG_SWEET */
