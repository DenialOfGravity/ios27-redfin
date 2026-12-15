/*
 * SWEET big-core UI scheduling for Pixel 5 (SM7250, Kryo 475):
 * CPU0-5 silver (Cortex-A55, 1.8 GHz), CPU6 gold (Cortex-A76, 2.2 GHz), CPU7 prime (Cortex-A76, 2.4 GHz).
 *
 * Ported from ios-redfin (1041 / 1106 / 1121 / 1164) into a standalone SWEET-owned file so
 * stock Apple scheduler files carry only tiny guarded callouts.
 *
 * kern.sweet_ui_bigcore bitmask (default 127):
 *   1  com.apple.coreanimation.display* (class 1)
 *   2  com.apple.coreanimation.render-server* (class 2)
 *   4  split: display tries CPU6 first, render-server/appmain try CPU7 first
 *   8  no cross-preemption between tagged classes
 *  16  equal-priority preemption of untagged threads on CPU6/7
 *  32  hakios.metal.defer* tagged as display class
 *  64  SpringBoard & TASK_FOREGROUND_APPLICATION main thread (class 3, app main)
 */

#include <pexpert/arm64/board_config.h>

#if defined(ARM64_BOARD_CONFIG_SWEET)

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <kern/sched_prim.h>
#include <kern/processor.h>
#include <kern/thread.h>
#include <kern/task.h>
#include <kern/clock.h>
#include <kern/queue.h>
#include <kern/locks.h>
#include <kern/misc_protos.h>
#include <kern/policy_internal.h>
#include <os/atomic_private.h>

struct proc;
extern char *proc_name_address(struct proc *p);
extern int task_pid(task_t task);
extern lck_mtx_t tasks_threads_lock;
extern queue_head_t tasks;

int sweet_ui_bigcore = 127;
int sweet_defer_pbind = 1;
int sweet_ui_pbind = 0;

#ifndef MAX_SCHED_CPUS
#define MAX_SCHED_CPUS 64
#endif

volatile uint8_t sweet_ui_cpu_cls[MAX_SCHED_CPUS];

static uint32_t sweet_ui_tagged;
static uint32_t sweet_ui_st_idle, sweet_ui_st_preempt, sweet_ui_st_fallback;
static uint64_t sweet_ui_runs[2][2], sweet_ui_abs[2][2];
static uint32_t sweet_ui_st_cls[3][6];
static uint64_t sweet_ui_abs3[3][3];
static int sweet_ui_pri_lo[3] = { 255, 255, 255 }, sweet_ui_pri_hi[3];
static uint32_t sweet_ui_am_tag, sweet_ui_am_untag, sweet_ui_am_printed;

void sweet_ui_thread_named(void *uth, const char *name);
void
sweet_ui_thread_named(void *uth, const char *name)
{
	thread_t th = get_machthread((struct uthread *)uth);
	uint32_t f = 0;
	if (name == NULL || th == THREAD_NULL) {
		return;
	}
	if (strncmp(name, "com.apple.coreanimation.display", 31) == 0) {
		f = TH_SFLAG_SWEET_UI_DISPLAY;
	} else if (strncmp(name, "com.apple.coreanimation.render-server", 37) == 0) {
		f = TH_SFLAG_SWEET_UI_RS;
	} else if ((sweet_ui_bigcore & 32) && strncmp(name, "hakios.metal.defer", 18) == 0) {
		f = TH_SFLAG_SWEET_UI_DISPLAY;
	}
	if (f == 0 && !(th->sched_flags & TH_SFLAG_SWEET_UI_MASK)) {
		return;
	}
	spl_t s = splsched();
	thread_lock(th);
	th->sched_flags = (th->sched_flags & ~TH_SFLAG_SWEET_UI_MASK) | f;
	thread_unlock(th);
	splx(s);
	if (f != 0 && os_atomic_inc(&sweet_ui_tagged, relaxed) <= 16) {
		printf("SWEET UI: tagged thread %llu %s (class %d, kern.sweet_ui_bigcore %d)\n",
		    thread_tid(th), name, f == TH_SFLAG_SWEET_UI_DISPLAY ? 1 : 2, sweet_ui_bigcore);
	}
}

void sweet_ui_account(thread_t thread, processor_t processor);
void
sweet_ui_account(thread_t thread, processor_t processor)
{
	uint32_t sf = thread->sched_flags;
	int c = (sf & TH_SFLAG_SWEET_UI_DISPLAY) ? 0 : ((sf & TH_SFLAG_SWEET_UI_RS) ? 1 : 2);
	int b = processor->cpu_id >= 6 ? 0 : 1;
	uint64_t ran = processor->last_dispatch > thread->computation_epoch ?
	    processor->last_dispatch - thread->computation_epoch : 0;
	if (c < 2) {
		os_atomic_inc(&sweet_ui_runs[c][b], relaxed);
		os_atomic_add(&sweet_ui_abs[c][b], ran, relaxed);
	}
	os_atomic_add(&sweet_ui_abs3[c][processor->cpu_id == 6 ? 0 : (processor->cpu_id == 7 ? 1 : 2)], ran, relaxed);
}

/*
 * Called from choose_processor() with pset locked.
 * Updates *hint to an idle big core if one is available; returns a lower-priority
 * big core to preempt immediately, or PROCESSOR_NULL to continue normal selection.
 */
processor_t sweet_ui_choose_processor(processor_set_t pset, processor_t *hint, thread_t thread);
processor_t
sweet_ui_choose_processor(processor_set_t pset, processor_t *hint, thread_t thread)
{
	int ui = ((thread->sched_flags & TH_SFLAG_SWEET_UI_DISPLAY) ? 1 : 0) |
	    ((thread->sched_flags & TH_SFLAG_SWEET_UI_RS) ? 2 : 0);
	if (__improbable(thread->sched_flags & TH_SFLAG_SWEET_UI_APPMAIN)) {
		ui |= 64;
	}
	int mode = os_atomic_load(&sweet_ui_bigcore, relaxed);
	int uion = ui & mode;
	if (__probable(uion == 0)) {
		return PROCESSOR_NULL;
	}
	processor_t idle = PROCESSOR_NULL, low = PROCESSOR_NULL;
	int c = (uion & 1) ? 0 : ((uion & 2) ? 1 : 2);
	int other = c == 0 ? 1 : 2;
	bool tagged_busy = false;
	int pri = thread->sched_pri;
	if (pri < sweet_ui_pri_lo[c]) {
		sweet_ui_pri_lo[c] = pri;
	}
	if (pri > sweet_ui_pri_hi[c]) {
		sweet_ui_pri_hi[c] = pri;
	}
	for (int k = 0; k < 2; k++) {
		int i = (mode & 4) ? (c == 0 ? 6 + k : 7 - k) : (7 - k);
		processor_t bp = processor_array[i];
		if (bp == PROCESSOR_NULL || bp->processor_set != pset || !bp->is_recommended) {
			continue;
		}
		int running = sweet_ui_cpu_cls[i];
		if (bp->state == PROCESSOR_IDLE) {
			if (idle == PROCESSOR_NULL) {
				idle = bp;
			}
			continue;
		}
		if (running != 0) {
			tagged_busy = true;
		}
		if ((mode & 8) && running == other) {
			continue;
		}
		if (c == 2 && (running == 2 || ((mode & 8) && running == 1))) {
			continue;
		}
		if (c == 1 && running == 3 && (mode & 64)) {
			continue;
		}
		bool lower = bp->current_pri < pri || ((mode & 16) && running == 0 && bp->current_pri == pri);
		if (bp->state == PROCESSOR_RUNNING && lower &&
		    !bit_test(pset->pending_AST_URGENT_cpu_mask, bp->cpu_id) &&
		    (low == PROCESSOR_NULL || bp->current_pri < low->current_pri)) {
			low = bp;
		}
	}
	if (idle != PROCESSOR_NULL) {
		*hint = idle;
		sweet_ui_st_idle++;
		sweet_ui_st_cls[c][idle->cpu_id == 6 ? 0 : 1]++;
		return PROCESSOR_NULL;
	}
	if (low != PROCESSOR_NULL) {
		sweet_ui_st_preempt++;
		sweet_ui_st_cls[c][low->cpu_id == 6 ? 2 : 3]++;
		return low;
	}
	sweet_ui_st_fallback++;
	sweet_ui_st_cls[c][tagged_busy ? 4 : 5]++;
	return PROCESSOR_NULL;
}

static void
sweet_ui_appmain_task_locked(task_t task, const char *why, bool sweep)
{
	if (task == TASK_NULL || task == kernel_task) {
		return;
	}
	int mode = os_atomic_load(&sweet_ui_bigcore, relaxed);
	if (!(mode & 64) && !sweep) {
		return;
	}
	void *bp = get_bsdtask_info(task);
	const char *name = bp != NULL ? proc_name_address((struct proc *)bp) : "?";
	int role = task->effective_policy.tep_role;
	bool want = (mode & 64) && task->active && bp != NULL &&
	    (role == TASK_FOREGROUND_APPLICATION || strncmp(name, "SpringBoard", sizeof("SpringBoard")) == 0);
	bool first = true;
	thread_t t;
	queue_iterate(&task->threads, t, thread_t, task_threads) {
		bool w = want && first;
		bool has = (t->sched_flags & TH_SFLAG_SWEET_UI_APPMAIN) != 0;
		first = false;
		if (has == w) {
			continue;
		}
		spl_t s = splsched();
		thread_lock(t);
		if (w) {
			t->sched_flags |= TH_SFLAG_SWEET_UI_APPMAIN;
		} else {
			t->sched_flags &= ~TH_SFLAG_SWEET_UI_APPMAIN;
		}
		thread_unlock(t);
		splx(s);
		os_atomic_inc(w ? &sweet_ui_am_tag : &sweet_ui_am_untag, relaxed);
		if (os_atomic_inc(&sweet_ui_am_printed, relaxed) <= 8) {
			printf("SWEET UI: %s thread %llu %s (app main: %s, pid %d, role %d, kern.sweet_ui_bigcore %d)\n",
			    w ? "tagged" : "untagged", thread_tid(t), name, why, task_pid(task), role, mode);
		}
	}
}

void sweet_ui_appmain_role_locked(task_t task);
void
sweet_ui_appmain_role_locked(task_t task)
{
	sweet_ui_appmain_task_locked(task, "role", false);
}

void sweet_ui_appmain_task(task_t task, const char *why);
void
sweet_ui_appmain_task(task_t task, const char *why)
{
	task_lock(task);
	sweet_ui_appmain_task_locked(task, why, false);
	task_unlock(task);
}

void sweet_ui_appmain_sync(const char *why);
void
sweet_ui_appmain_sync(const char *why)
{
	task_t task;
	lck_mtx_lock(&tasks_threads_lock);
	queue_iterate(&tasks, task, task_t, tasks) {
		if (task == kernel_task) {
			continue;
		}
		task_lock(task);
		sweet_ui_appmain_task_locked(task, why, true);
		task_unlock(task);
	}
	lck_mtx_unlock(&tasks_threads_lock);
}

void sweet_ui_bigcore_log(void);
void
sweet_ui_bigcore_log(void)
{
	uint64_t r[2][2], ms[2][2];
	for (int c = 0; c < 2; c++) {
		for (int b = 0; b < 2; b++) {
			r[c][b] = os_atomic_xchg(&sweet_ui_runs[c][b], 0, relaxed);
			absolutetime_to_nanoseconds(os_atomic_xchg(&sweet_ui_abs[c][b], 0, relaxed), &ms[c][b]);
			ms[c][b] /= NSEC_PER_MSEC;
		}
	}
	uint32_t pi = sweet_ui_st_idle, pp = sweet_ui_st_preempt, pf = sweet_ui_st_fallback;
	sweet_ui_st_idle = sweet_ui_st_preempt = sweet_ui_st_fallback = 0;
	{
		uint64_t am[3], amt = 0;
		uint32_t ast[6];
		for (int k = 0; k < 3; k++) {
			absolutetime_to_nanoseconds(os_atomic_xchg(&sweet_ui_abs3[2][k], 0, relaxed), &am[k]);
			am[k] /= NSEC_PER_MSEC;
			amt += am[k];
		}
		for (int k = 0; k < 6; k++) {
			ast[k] = os_atomic_xchg(&sweet_ui_st_cls[2][k], 0, relaxed);
		}
		int alo = sweet_ui_pri_lo[2], ahi = sweet_ui_pri_hi[2];
		sweet_ui_pri_lo[2] = 255;
		sweet_ui_pri_hi[2] = 0;
		uint32_t tg = os_atomic_xchg(&sweet_ui_am_tag, 0, relaxed), ut = os_atomic_xchg(&sweet_ui_am_untag, 0, relaxed);
		os_atomic_store(&sweet_ui_am_printed, 0, relaxed);
		if (((sweet_ui_bigcore & 64) && amt + ast[0] + ast[1] + ast[2] + ast[3] + ast[4] + ast[5] != 0) || tg + ut != 0) {
			printf("SWEET UI: appmain 5s: ms gold/prime/little %llu/%llu/%llu | idle 6:%u 7:%u preempt 6:%u 7:%u fallback "
			    "tagged %u busy %u pri %d-%d | tagged %u untagged %u | mode %#x\n", am[0], am[1], am[2], ast[0], ast[1],
			    ast[2], ast[3], ast[4], ast[5], alo == 255 ? 0 : alo, ahi, tg, ut, sweet_ui_bigcore);
		}
	}
	if (r[0][0] + r[0][1] + r[1][0] + r[1][1] == 0) {
		return;
	}
	printf("SWEET UI: bigcore 5s: runs big/little, ms: display %llu/%llu, %llu/%llu | render-server %llu/%llu, %llu/%llu | "
	    "placed idle %u preempt %u fallback %u | mode %d tagged %u\n", r[0][0], r[0][1], ms[0][0], ms[0][1], r[1][0], r[1][1],
	    ms[1][0], ms[1][1], pi, pp, pf, sweet_ui_bigcore, sweet_ui_tagged);
	uint64_t m3[2][3];
	uint32_t st[2][6];
	int lo[2], hi[2];
	for (int c = 0; c < 2; c++) {
		for (int k = 0; k < 3; k++) {
			absolutetime_to_nanoseconds(os_atomic_xchg(&sweet_ui_abs3[c][k], 0, relaxed), &m3[c][k]);
			m3[c][k] /= NSEC_PER_MSEC;
		}
		for (int k = 0; k < 6; k++) {
			st[c][k] = os_atomic_xchg(&sweet_ui_st_cls[c][k], 0, relaxed);
		}
		lo[c] = sweet_ui_pri_lo[c];
		hi[c] = sweet_ui_pri_hi[c];
		sweet_ui_pri_lo[c] = 255;
		sweet_ui_pri_hi[c] = 0;
	}
	printf("SWEET UI: bigcore2 5s: ms gold/prime/little: display %llu/%llu/%llu render-server %llu/%llu/%llu | display: idle "
	    "6:%u 7:%u preempt 6:%u 7:%u fallback tagged %u busy %u pri %d-%d | render-server: idle 6:%u 7:%u preempt 6:%u 7:%u "
	    "fallback tagged %u busy %u pri %d-%d | mode %#x\n", m3[0][0], m3[0][1], m3[0][2], m3[1][0], m3[1][1], m3[1][2],
	    st[0][0], st[0][1], st[0][2], st[0][3], st[0][4], st[0][5], lo[0] == 255 ? 0 : lo[0], hi[0],
	    st[1][0], st[1][1], st[1][2], st[1][3], st[1][4], st[1][5], lo[1] == 255 ? 0 : lo[1], hi[1], sweet_ui_bigcore);
}

#endif /* ARM64_BOARD_CONFIG_SWEET */
