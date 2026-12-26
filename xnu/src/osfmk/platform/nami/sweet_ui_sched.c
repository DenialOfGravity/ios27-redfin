/*
 * SWEET big-core UI scheduling for Pixel 5 (SM7250, Kryo 475):
 * CPU0-5 silver (Cortex-A55, 1.8 GHz), CPU6 gold (Cortex-A76, 2.2 GHz), CPU7 prime (Cortex-A76, 2.4 GHz).
 *
 * Ported from ios-redfin (1041 / 1106 / 1121 / 1164) into a standalone SWEET-owned file so
 * stock Apple scheduler files carry only tiny guarded callouts.
 *
 * kern.sweet_ui_bigcore bitmask (default 63; GPU-09: bit 64 off, see below and kern.sweet_ui_rebal):
 *   1  com.apple.coreanimation.display* (class 1)
 *   2  com.apple.coreanimation.render-server* (class 2)
 *   4  split: display tries CPU6 first, render-server/appmain try CPU7 first
 *   8  no cross-preemption between tagged classes
 *  16  equal-priority preemption of untagged threads on CPU6/7
 *  32  hakios.metal.defer* tagged as display class
 *  64  SpringBoard & TASK_FOREGROUND_APPLICATION main thread (class 3, app main)
 * 128  (GPU-09, with 64) app main = SpringBoard's main thread only. On iOS 27.3 RunningBoard gives darwin role
 *      TASK_FOREGROUND_APPLICATION to many UI-hosting extensions and daemons too (MercuryPosterExtension and the other
 *      poster extensions, WidgetRenderer, InputUI, AccessibilityUIServer, kbd, systemstatusd, ...), so bit 64 alone
 *      puts their main threads on CPU6/7 next to backboardd's display / render-server threads.
 * 256  (DSP-04, with 64) idle-only app main: place app main on an idle CPU6/7 only (no preempt, no A55 pull), and
 *      allow render-server (prio 55) to preempt app main (prio 47) on CPU6/7.
 * 512  (DSP-06, with 64) subordinate app main: place on idle CPU6/7, may preempt untagged (running==0) threads on
 *      CPU6/7, always yields to display/render-server (both may preempt app main), and eligible for Tier-2 A55->big
 *      pull only when no display/render-server thread is on an A55 and runtime >= kern.sweet_ui_app_pull_us.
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
#include <kern/recount.h>
#include <os/atomic_private.h>

struct proc;
extern char *proc_name_address(struct proc *p);
extern int task_pid(task_t task);
extern lck_mtx_t tasks_threads_lock;
extern queue_head_t tasks;

/*
 * DSP-06: default 767 (63 | 64 | 128 | 512) with sweet_ui_rebal=7 and sweet_ui_app_pull_us=2000:
 * SpringBoard main thread runs subordinate to backboardd display/render-server on CPU6/7 (idle + untagged
 * preempt + Tier-2 A55->big pull after 2 ms, always yielding to display/render-server). On r27-125 A/B:
 * fast Home flicks active 1v 61.6% -> 73.7%, 4+v 8.8% -> 3.4%, SpringBoard >11.1 ms bursts 88 -> 35 (-60%);
 * touch-active 3-round transition-bench 4+v 167 (6.5%) -> 119 (4.4%, -29%), display 2% / rs 13% little.
 */
/* KRN-07: on the AMP kernel SweetCLPC (sweet_clpc.c clpc_start) sets this and kern.sweet_ui_rebal to 0 at boot */
int sweet_ui_bigcore = 767;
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
	} else if (strncmp(name, "hakios.metal.defer", 18) == 0) {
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
	for (int old = os_atomic_load(&sweet_ui_pri_lo[c], relaxed); pri < old; ) {
		if (os_atomic_cmpxchg(&sweet_ui_pri_lo[c], old, pri, relaxed)) {
			break;
		}
		old = os_atomic_load(&sweet_ui_pri_lo[c], relaxed);
	}
	for (int old = os_atomic_load(&sweet_ui_pri_hi[c], relaxed); pri > old; ) {
		if (os_atomic_cmpxchg(&sweet_ui_pri_hi[c], old, pri, relaxed)) {
			break;
		}
		old = os_atomic_load(&sweet_ui_pri_hi[c], relaxed);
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
		if (c == 2 && (mode & 256)) {
			continue;
		}
		if (c == 2 && (mode & 512) && running != 0) {
			continue;
		}
		if ((mode & 8) && running == other) {
			continue;
		}
		if (c == 2 && (running == 2 || ((mode & 8) && running == 1))) {
			continue;
		}
		if (c == 1 && running == 3 && (mode & 64) && !(mode & (256 | 512))) {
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
		os_atomic_inc(&sweet_ui_st_idle, relaxed);
		os_atomic_inc(&sweet_ui_st_cls[c][idle->cpu_id == 6 ? 0 : 1], relaxed);
		return PROCESSOR_NULL;
	}
	if (low != PROCESSOR_NULL) {
		os_atomic_inc(&sweet_ui_st_preempt, relaxed);
		os_atomic_inc(&sweet_ui_st_cls[c][low->cpu_id == 6 ? 2 : 3], relaxed);
		return low;
	}
	os_atomic_inc(&sweet_ui_st_fallback, relaxed);
	os_atomic_inc(&sweet_ui_st_cls[c][tagged_busy ? 4 : 5], relaxed);
	return PROCESSOR_NULL;
}

extern int sweet_edge_p_pin;
#if defined(SWEET_AMP) && SWEET_AMP
extern void sweet_clpc_task_fg(task_t task, bool fg, int kind);
#else
static inline void sweet_clpc_task_fg(task_t task __unused, bool fg __unused, int kind __unused) {}
#endif

static bool
sweet_ui_is_non_app_fg(const char *name)
{
	if (name == NULL) {
		return true;
	}
	if (strncmp(name, "systemstatusd", sizeof("systemstatusd")) == 0 ||
	    strncmp(name, "kbd", sizeof("kbd")) == 0 ||
	    strncmp(name, "InputUI", sizeof("InputUI")) == 0 ||
	    strncmp(name, "backboardd", sizeof("backboardd")) == 0 ||
	    strncmp(name, "AccessibilityUI", 15) == 0) {
		return true;
	}
	return strnstr(name, "Poster", 32) != NULL ||
	    strnstr(name, "Widget", 32) != NULL ||
	    strnstr(name, "Extension", 32) != NULL ||
	    strnstr(name, "Service", 32) != NULL ||
	    strnstr(name, "UIServ", 32) != NULL;
}

static void
sweet_ui_appmain_task_locked(task_t task, const char *why, bool sweep)
{
	if (task == TASK_NULL || task == kernel_task) {
		return;
	}
	void *bp = get_bsdtask_info(task);
	const char *name = bp != NULL ? proc_name_address((struct proc *)bp) : "?";
	int role = task->effective_policy.tep_role;
	bool is_sb = bp != NULL && strncmp(name, "SpringBoard", sizeof("SpringBoard")) == 0;
	bool is_inputui = bp != NULL && strncmp(name, "InputUI", sizeof("InputUI")) == 0;
	bool is_fg_app = task->active && bp != NULL &&
	    (is_sb || (role == TASK_FOREGROUND_APPLICATION && !sweet_ui_is_non_app_fg(name)));
	sweet_clpc_task_fg(task, is_fg_app, is_sb ? 1 : 0);
	int mode = os_atomic_load(&sweet_ui_bigcore, relaxed);
	int ppin = __atomic_load_n(&sweet_edge_p_pin, __ATOMIC_RELAXED);
	bool ppin_am = (ppin & 4) != 0;
	bool ppin_kb = (ppin & 8) != 0;
	if (!(mode & 64) && !ppin_am && !ppin_kb && !sweep) {
		return;
	}
	bool want_bc = (mode & 64) &&
	    ((role == TASK_FOREGROUND_APPLICATION && !(mode & 128)) ||
	    strncmp(name, "SpringBoard", sizeof("SpringBoard")) == 0);
	bool want_ppin = (ppin_am && is_fg_app) || (ppin_kb && is_inputui);
	bool want = task->active && bp != NULL && (want_bc || want_ppin);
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

/*
 * GPU-09: kern.sweet_ui_rebal MASK (ios-redfin 1163; sysctl in bsd/dev/sweet_cpufreq.c, boot-arg sweetuirebal=N;
 * default 3, 0 = off). Interim until a native AMP/Edge topology (KRN-02 keeps one homogeneous SMP pset).
 *
 * This kernel runs Clutch with one pset for all 8 CPUs, so sweet_ui_choose_processor()'s idle CPU6/7 is only an
 * IPI target: the thread waits in the pset-shared clutch hierarchy, and an A55 already in thread_select takes it
 * before the A76 leaves WFI. A burst that started on an A55 then stays there after a big core goes idle.
 * GPU-07 r27-70: display threads were placed on an idle big core ~4700 times in 5 s yet ran 555 ms on A55s vs
 * 397 ms on CPU6/7 (few, long A55 runs).
 *
 *   1 hold: thread_setrun, unbound case: when choose_processor gave a tagged thread (class on in
 *     kern.sweet_ui_bigcore, below RT) an idle, recommended CPU6/7, bind it to that CPU for this one enqueue
 *     (bound_processor + TH_SFLAG_SWEET_SOFTBIND): it waits on that CPU's bound run queue, which no other CPU
 *     dequeues, and the wakeup IPI is immediate (SCHED_REBALANCE). The bind is set and cleared only while the thread
 *     is on no run queue: cleared when it is dispatched (thread_invoke, any CPU), when it is queued again before it
 *     ran (thread_setrun entry) and, as a safety net, when it goes off core (thread_dispatch). Clutch does not count
 *     bound threads in their clutch bucket group (SCHED_CLUTCH_THREAD_ELIGIBLE), so the hold takes the runnable
 *     thread's count out and the unbind puts it back if it is still runnable. RT threads are never held.
 *   2 pull: CPU6/7 about to WFI (processor_idle): the longest-running A55 running a tagged thread (>= 200 us, below
 *     RT) gets a pull bit (sweet_rebal_pull_mask, pset lock) and a REBALANCE IPI; csw_check_locked preempts it and
 *     thread_select treats it as avoid_processor, so the thread goes back through thread_setrun -> choose_processor
 *     (idle big core, held there with bit 1). One pull in flight per big core and per A55; expires after 2 ms.
 *     Only A55 -> big moves, never back: no ping-pong.
 * With the mask 0 every hook is one flag/word test. Line every 5 s while the mask is not 0:
 *   SWEET UI: rebal 5s: hold set N ran-on-target N ran-elsewhere N cleared-on-block N | pull sent N landed-big N |
 *   mode M | requeued N expired N
 */
extern uint32_t sched_clutch_thread_run_bucket_incr(thread_t, sched_bucket_t);
extern uint32_t sched_clutch_thread_run_bucket_decr(thread_t, sched_bucket_t);

int sweet_ui_rebal = 7;          /* DSP-04: default hold + pull + preempt-target hold (r27-114/115: display little 6% -> 2%) */
int sweet_ui_app_pull_us = 2000; /* DSP-06: min A55 runtime (us) before Tier-2 pull of subordinate appmain (bit 512; 0 off) */
uint64_t sweet_rebal_pull_mask;                 /* A55s with a pull pending (pset lock) */
static uint8_t sweet_rebal_pull_tgt[2];         /* per big core (CPU6, CPU7): A55 cpu + 1 of its pull in flight */
static uint64_t sweet_rebal_pull_at[2];
static uint64_t sweet_rebal_abs_200us, sweet_rebal_abs_2ms;
/* 0 hold set, 1 ran-on-target, 2 ran-elsewhere, 3 cleared-on-block, 4 requeued, 5 pull sent, 6 landed-big, 7 expired, 8 preempt-hold, 9 app pull sent */
static uint32_t sweet_rebal_st[10];

/* sweet_ui_cpu_cls value -> its kern.sweet_ui_bigcore class bit (1 render-server 2, 2 display 1, 3 app main 64) */
static inline int
sweet_ui_cls_bit(uint8_t cls)
{
	return cls == 1 ? 2 : (cls == 2 ? 1 : (cls == 3 ? 64 : 0));
}

static inline bool
sweet_rebal_cls_on(uint32_t sflags)
{
	int ui = ((sflags & TH_SFLAG_SWEET_UI_DISPLAY) ? 1 : 0) | ((sflags & TH_SFLAG_SWEET_UI_RS) ? 2 : 0) |
	    ((sflags & TH_SFLAG_SWEET_UI_APPMAIN) ? 64 : 0);
	return (ui & os_atomic_load(&sweet_ui_bigcore, relaxed)) != 0;
}

static inline bool
sweet_rebal_pull_cls_on(uint32_t sflags)
{
	int mode = os_atomic_load(&sweet_ui_bigcore, relaxed);
	bool app_ok = (sflags & TH_SFLAG_SWEET_UI_APPMAIN) && !(mode & 256) &&
	    (!(mode & 512) || os_atomic_load(&sweet_ui_app_pull_us, relaxed) > 0);
	int ui = ((sflags & TH_SFLAG_SWEET_UI_DISPLAY) ? 1 : 0) | ((sflags & TH_SFLAG_SWEET_UI_RS) ? 2 : 0) |
	    (app_ok ? 64 : 0);
	return (ui & mode) != 0;
}

static inline bool
sweet_rebal_pull_bit_on(uint8_t cls, int mode)
{
	if (cls == 0) {
		return false;
	}
	if (cls == 3) {
		if (mode & 256) {
			return false;
		}
		if ((mode & 512) && os_atomic_load(&sweet_ui_app_pull_us, relaxed) <= 0) {
			return false;
		}
	}
	return (sweet_ui_cls_bit(cls) & mode) != 0;
}

int sweet_ui_rebal_set(int value, const char *why);
int
sweet_ui_rebal_set(int value, const char *why)
{
	if (value < 0 || value > 7) {
		return -1;
	}
	os_atomic_store(&sweet_ui_rebal, value, relaxed);
	printf("SWEET UI: rebal %d (%s; 1 hold on idle big core, 2 pull off A55 when CPU6/7 idles, "
	    "4 hold on preempt-target running big core; 0 off)\n", value, why);
	return 0;
}

/* thread locked, on no run queue: end a hold (why: sweet_rebal_st index) */
void sweet_rebal_unbind(thread_t thread, int why);
void
sweet_rebal_unbind(thread_t thread, int why)
{
	thread->sched_flags &= ~TH_SFLAG_SWEET_SOFTBIND;
	thread->bound_processor = PROCESSOR_NULL;
	if ((thread->state & (TH_RUN | TH_IDLE)) == TH_RUN) {
		sched_clutch_thread_run_bucket_incr(thread, thread->th_sched_bucket);   /* counted again */
	}
	os_atomic_inc(&sweet_rebal_st[why], relaxed);
}

/* thread_setrun, unbound case, after choose_processor: thread and the processor's pset locked, on no run queue */
void sweet_rebal_hold(thread_t thread, processor_t processor, sched_options_t *options);
void
sweet_rebal_hold(thread_t thread, processor_t processor, sched_options_t *options)
{
	int rebal = os_atomic_load(&sweet_ui_rebal, relaxed);
	if (processor->cpu_id < 6 || !processor->is_recommended ||
	    thread->bound_processor != PROCESSOR_NULL || thread->sched_pri >= BASEPRI_RTQUEUES ||
	    (thread->state & (TH_RUN | TH_IDLE)) != TH_RUN || !sweet_rebal_cls_on(thread->sched_flags)) {
		return;
	}
	bool preempt_hold = false;
	if (processor->state == PROCESSOR_IDLE) {
		if (!(rebal & 1)) {
			return;
		}
	} else if (processor->state == PROCESSOR_RUNNING && (rebal & 4)) {
		/*
		 * DSP-04: soft-bind preempt placements onto CPU6/7's bound_runq so an A55
		 * cannot steal the woken UI thread before CPU6/7 services its AST_URGENT IPI.
		 * Guard against starvation/stacking: empty bound_runq, non-RT target, no urgent
		 * preempt already in flight, and strictly eligible to preempt active_thread
		 * (matching sweet_ui_choose_processor + unbound active_thread on equal pri so
		 * sched_clutch_processor_highest_thread() unconditionally dequeues bound_runq).
		 */
		processor_set_t pset = processor->processor_set;
		if (processor->runq.count != 0 || processor->current_pri >= BASEPRI_RTQUEUES ||
		    bit_test(pset->pending_AST_URGENT_cpu_mask, processor->cpu_id)) {
			return;
		}
		int mode = os_atomic_load(&sweet_ui_bigcore, relaxed);
		int running = sweet_ui_cpu_cls[processor->cpu_id];
		uint32_t sf = thread->sched_flags;
		int c = (sf & TH_SFLAG_SWEET_UI_DISPLAY) ? 0 : ((sf & TH_SFLAG_SWEET_UI_RS) ? 1 : 2);
		int other = c == 0 ? 1 : 2;
		if ((c == 2 && (mode & 256)) ||
		    (c == 2 && (mode & 512) && running != 0) ||
		    ((mode & 8) && running == other) ||
		    (c == 2 && (running == 2 || ((mode & 8) && running == 1))) ||
		    (c == 1 && running == 3 && (mode & 64) && !(mode & (256 | 512)))) {
			return;
		}
		bool strictly_higher = processor->current_pri < thread->sched_pri;
		bool equal_ok = (mode & 16) && running == 0 && processor->current_pri == thread->sched_pri &&
		    (processor->active_thread == THREAD_NULL || processor->active_thread->bound_processor == PROCESSOR_NULL);
		if (!strictly_higher && !equal_ok) {
			return;
		}
		preempt_hold = true;
	} else {
		return;
	}
	sched_clutch_thread_run_bucket_decr(thread, thread->th_sched_bucket);   /* bound threads are not counted */
	thread->bound_processor = processor;
	thread->sched_flags |= TH_SFLAG_SWEET_SOFTBIND;
	*options |= preempt_hold ? (SCHED_PREEMPT | SCHED_REBALANCE) : SCHED_REBALANCE;
	os_atomic_inc(&sweet_rebal_st[0], relaxed);
	if (preempt_hold) {
		os_atomic_inc(&sweet_rebal_st[8], relaxed);
	}
}

/* thread_invoke: the thread is about to run on processor (thread locked, on no run queue) */
void sweet_rebal_dispatched(thread_t thread, processor_t processor);
void
sweet_rebal_dispatched(thread_t thread, processor_t processor)
{
	if (thread->sched_flags & TH_SFLAG_SWEET_SOFTBIND) {
		sweet_rebal_unbind(thread, thread->bound_processor == processor ? 1 : 2);
	}
	if (thread->sched_flags & TH_SFLAG_SWEET_PULLED) {
		thread->sched_flags &= ~TH_SFLAG_SWEET_PULLED;
		if (processor->cpu_id >= 6) {
			os_atomic_inc(&sweet_rebal_st[6], relaxed);
		}
	}
}

/* csw_check_locked (pset locked): a pull is pending for this CPU and the running thread may take it */
bool sweet_rebal_pull_pending(processor_t processor, thread_t thread);
bool
sweet_rebal_pull_pending(processor_t processor, thread_t thread)
{
	return processor->cpu_id < 64 && bit_test(sweet_rebal_pull_mask, processor->cpu_id) &&
	       thread->sched_pri < BASEPRI_RTQUEUES && sweet_rebal_pull_cls_on(thread->sched_flags);
}

/* thread_select (pset and thread locked): take this CPU's pending pull; true = the current thread leaves */
bool sweet_rebal_pull_take(processor_t processor, thread_t thread, bool still_running);
bool
sweet_rebal_pull_take(processor_t processor, thread_t thread, bool still_running)
{
	int cpu = processor->cpu_id;
	if (cpu >= 64 || !bit_test(sweet_rebal_pull_mask, cpu)) {
		return false;
	}
	bit_clear(sweet_rebal_pull_mask, cpu);
	for (int b = 0; b < 2; b++) {
		if (sweet_rebal_pull_tgt[b] == cpu + 1) {
			sweet_rebal_pull_tgt[b] = 0;            /* the big core may pull again */
		}
	}
	if (!still_running || thread->sched_pri >= BASEPRI_RTQUEUES || !sweet_rebal_pull_cls_on(thread->sched_flags)) {
		return false;
	}
	thread->sched_flags |= TH_SFLAG_SWEET_PULLED;
	return true;
}

/* processor_idle on CPU6/7 before WFI: splsched, no locks held */
void sweet_rebal_idle_pull(processor_t processor);
void
sweet_rebal_idle_pull(processor_t processor)
{
	int b = processor->cpu_id - 6;
	if (b < 0 || b > 1) {
		return;
	}
	uint64_t abs_2ms = os_atomic_load(&sweet_rebal_abs_2ms, acquire);
	if (abs_2ms == 0) {
		uint64_t t200, t2m;
		nanoseconds_to_absolutetime(200 * NSEC_PER_USEC, &t200);
		nanoseconds_to_absolutetime(2 * NSEC_PER_MSEC, &t2m);
		os_atomic_store(&sweet_rebal_abs_200us, t200, relaxed);
		os_atomic_store(&sweet_rebal_abs_2ms, t2m, release);
		abs_2ms = t2m;
	}
	uint64_t abs_200us = os_atomic_load(&sweet_rebal_abs_200us, relaxed);
	uint64_t now = mach_absolute_time();
	if (sweet_rebal_pull_tgt[b] != 0 && now - sweet_rebal_pull_at[b] < abs_2ms) {
		return;                                 /* one pull in flight per big core (unlocked peek) */
	}
	int mode = os_atomic_load(&sweet_ui_bigcore, relaxed);
	bool any = false;
	for (int i = 0; i < 6; i++) {
		if (sweet_rebal_pull_bit_on(sweet_ui_cpu_cls[i], mode)) {
			any = true;
			break;
		}
	}
	if (!any) {
		return;
	}
	processor_set_t pset = processor->processor_set;
	processor_t q = PROCESSOR_NULL, q_ui = PROCESSOR_NULL, q_app = PROCESSOR_NULL;
	sched_ipi_type_t ipi = SCHED_IPI_NONE;
	uint64_t app_thresh = abs_200us;
	if (mode & 512) {
		int app_us = os_atomic_load(&sweet_ui_app_pull_us, relaxed);
		if (app_us > 0) {
			nanoseconds_to_absolutetime((uint64_t)app_us * NSEC_PER_USEC, &app_thresh);
		}
	}
	pset_lock(pset);
	if (processor->state == PROCESSOR_IDLE && processor->is_recommended) {
		if (sweet_rebal_pull_tgt[b] != 0) {
			if (now - sweet_rebal_pull_at[b] < abs_2ms) {
				goto out;
			}
			bit_clear(sweet_rebal_pull_mask, sweet_rebal_pull_tgt[b] - 1);  /* expired: never taken */
			sweet_rebal_pull_tgt[b] = 0;
			os_atomic_inc(&sweet_rebal_st[7], relaxed);
		}
		for (int i = 0; i < 6; i++) {
			processor_t p = processor_array[i];
			uint8_t cls = sweet_ui_cpu_cls[i];
			if (p == PROCESSOR_NULL || p->processor_set != pset || p->state != PROCESSOR_RUNNING ||
			    !sweet_rebal_pull_bit_on(cls, mode) || p->current_pri >= BASEPRI_RTQUEUES ||
			    bit_test(sweet_rebal_pull_mask, i) || p->last_dispatch > now) {
				continue;
			}
			uint64_t thresh = (cls == 3) ? app_thresh : abs_200us;
			if (now - p->last_dispatch < thresh) {
				continue;
			}
			if (cls == 3 && (mode & 512)) {
				if (q_app == PROCESSOR_NULL || p->last_dispatch < q_app->last_dispatch) {
					q_app = p;      /* Tier-2: subordinate appmain */
				}
			} else {
				if (q_ui == PROCESSOR_NULL || p->last_dispatch < q_ui->last_dispatch) {
					q_ui = p;       /* Tier-1: compositor display / render-server */
				}
			}
		}
		q = (q_ui != PROCESSOR_NULL) ? q_ui : q_app;
		if (q != PROCESSOR_NULL) {
			bit_set(sweet_rebal_pull_mask, q->cpu_id);
			sweet_rebal_pull_tgt[b] = (uint8_t)(q->cpu_id + 1);
			sweet_rebal_pull_at[b] = now;
			ipi = sched_ipi_action(q, THREAD_NULL, SCHED_IPI_EVENT_REBALANCE);
			os_atomic_inc(&sweet_rebal_st[5], relaxed);
			if (q == q_app) {
				os_atomic_inc(&sweet_rebal_st[9], relaxed);
			}
		}
	}
out:
	pset_unlock(pset);
	if (q != PROCESSOR_NULL) {
		sched_ipi_perform(q, ipi);
	}
}

static void
sweet_ui_rebal_log(void)
{
	uint32_t s[10];
	for (int k = 0; k < 10; k++) {
		s[k] = os_atomic_xchg(&sweet_rebal_st[k], 0, relaxed);
	}
	if (os_atomic_load(&sweet_ui_rebal, relaxed) == 0) {
		return;
	}
	printf("SWEET UI: rebal 5s: hold set %u ran-on-target %u ran-elsewhere %u cleared-on-block %u | pull sent %u "
	    "(app %u) landed-big %u | mode %d | requeued %u expired %u phold %u\n", s[0], s[1], s[2], s[3], s[5], s[9], s[6], sweet_ui_rebal, s[4], s[7], s[8]);
}

/*
 * GPU-09 (ios-redfin 0961): idle time of one CPU (mach absolute time) for the SWEET CPUFREQ busy % and the DVFS
 * governor (bsd/dev/sweet_cpufreq.c); 0 if the CPU does not exist. Until GPU-09 only sweet_krn04_stubs.c's weak
 * stub existed (always 0), so every "SWEET CPUFREQ: busy" line read 0 and cf_gov_tick saw no load.
 */
uint64_t sweet_cpu_idle_abs(int cpu);
uint64_t
sweet_cpu_idle_abs(int cpu)
{
	if (cpu < 0 || cpu >= MAX_CPUS || processor_array[cpu] == PROCESSOR_NULL) {
		return 0;
	}
	struct recount_usage usage = { 0 };
	uint64_t idle = 0;
	recount_processor_usage(&processor_array[cpu]->pr_recount, &usage, &idle);
	return idle;
}

void sweet_ui_bigcore_log(void);
void
sweet_ui_bigcore_log(void)
{
	sweet_ui_rebal_log();
	uint64_t r[2][2], ms[2][2];
	for (int c = 0; c < 2; c++) {
		for (int b = 0; b < 2; b++) {
			r[c][b] = os_atomic_xchg(&sweet_ui_runs[c][b], 0, relaxed);
			absolutetime_to_nanoseconds(os_atomic_xchg(&sweet_ui_abs[c][b], 0, relaxed), &ms[c][b]);
			ms[c][b] /= NSEC_PER_MSEC;
		}
	}
	uint32_t pi = os_atomic_xchg(&sweet_ui_st_idle, 0, relaxed);
	uint32_t pp = os_atomic_xchg(&sweet_ui_st_preempt, 0, relaxed);
	uint32_t pf = os_atomic_xchg(&sweet_ui_st_fallback, 0, relaxed);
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
		int alo = os_atomic_xchg(&sweet_ui_pri_lo[2], 255, relaxed);
		int ahi = os_atomic_xchg(&sweet_ui_pri_hi[2], 0, relaxed);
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
		lo[c] = os_atomic_xchg(&sweet_ui_pri_lo[c], 255, relaxed);
		hi[c] = os_atomic_xchg(&sweet_ui_pri_hi[c], 0, relaxed);
	}
	printf("SWEET UI: bigcore2 5s: ms gold/prime/little: display %llu/%llu/%llu render-server %llu/%llu/%llu | display: idle "
	    "6:%u 7:%u preempt 6:%u 7:%u fallback tagged %u busy %u pri %d-%d | render-server: idle 6:%u 7:%u preempt 6:%u 7:%u "
	    "fallback tagged %u busy %u pri %d-%d | mode %#x\n", m3[0][0], m3[0][1], m3[0][2], m3[1][0], m3[1][1], m3[1][2],
	    st[0][0], st[0][1], st[0][2], st[0][3], st[0][4], st[0][5], lo[0] == 255 ? 0 : lo[0], hi[0],
	    st[1][0], st[1][1], st[1][2], st[1][3], st[1][4], st[1][5], lo[1] == 255 ? 0 : lo[1], hi[1], sweet_ui_bigcore);
}

/*
 * 1114 (ported from ios-redfin osfmk/kern/sched_prim.c for GPU-09): kern.sweet_pace_trace & 4 sets sweet_pace_sched
 * (bsd/dev/sweet_fb_sysctl.c). Per class (0 CA display threads, 1 CA render-server threads, 2 SpringBoard's main thread,
 * found by kern.sweet_pace_trace / kern.sweet_pace_dump writes): cumulative on-CPU and runnable-but-not-running time on
 * big (CPU6/7) and little cores, counted when a run ends (thread_dispatch: run = last_dispatch - computation_epoch,
 * wait = computation_epoch - last_made_runnable_time), and the first CA display-thread run that starts after each vsync
 * tick (SweetFramebuffer.cpp writes sweet_pace_tick_abs). Read by SweetFramebuffer.cpp's SWEET PACE lines. Off: one load
 * per context switch.
 *
 * Until this port, bsd/dev/sweet_krn04_stubs.c held weak *function* stubs named sweet_pace_sched and
 * sweet_pace_tick_abs: the sysctl's "sweet_pace_sched = ..." and sweet_pt_tick's "sweet_pace_tick_abs = now" stored
 * into __TEXT_EXEC, so any write of kern.sweet_pace_trace panicked (fpsbench v4).
 */
uint32_t sweet_pace_sched;
thread_t sweet_pace_sb_thread;
volatile uint64_t sweet_pace_tick_abs;
static uint64_t sweet_pace_acc[3][5];           /* run big, run little, wait big, wait little, runs */
static volatile uint64_t sweet_pace_wake_tick, sweet_pace_wake_on;
static volatile uint32_t sweet_pace_wake_cpu;
static uint32_t _Atomic sweet_pace_wake_seq;

void sweet_pace_account(thread_t thread, processor_t processor);
void
sweet_pace_account(thread_t thread, processor_t processor)
{
	int c;
	if (thread->sched_flags & TH_SFLAG_SWEET_UI_DISPLAY) {
		c = 0;
	} else if (thread->sched_flags & TH_SFLAG_SWEET_UI_RS) {
		c = 1;
	} else if (thread == os_atomic_load(&sweet_pace_sb_thread, relaxed)) {
		c = 2;
	} else {
		return;
	}
	uint64_t ep = thread->computation_epoch, end = processor->last_dispatch, mr = thread->last_made_runnable_time;
	int l = processor->cpu_id >= 6 ? 0 : 1;
	os_atomic_add(&sweet_pace_acc[c][l], end > ep ? end - ep : 0, relaxed);
	if (mr != THREAD_NOT_RUNNABLE && mr != 0 && ep > mr) {
		os_atomic_add(&sweet_pace_acc[c][2 + l], ep - mr, relaxed);
	}
	os_atomic_inc(&sweet_pace_acc[c][4], relaxed);
	if (c == 0) {
		uint64_t tk = os_atomic_load(&sweet_pace_tick_abs, relaxed);
		if (tk != 0 && ep >= tk && os_atomic_load(&sweet_pace_wake_tick, relaxed) != tk) {
			uint32_t seq = os_atomic_load(&sweet_pace_wake_seq, relaxed);
			if ((seq & 1u) == 0 && os_atomic_cmpxchg(&sweet_pace_wake_seq, seq, seq + 1u, acquire)) {
				if (os_atomic_load(&sweet_pace_wake_tick, relaxed) != tk) {
					sweet_pace_wake_on = ep;
					sweet_pace_wake_cpu = processor->cpu_id;
					sweet_pace_wake_tick = tk;
				}
				os_atomic_store(&sweet_pace_wake_seq, seq + 2u, release);
			}
		}
	}
}

/* the current thread: its run's start, when it was made runnable, its CPU, its class (1 CA display, 2 render-server) */
void sweet_pace_cur_thread(uint64_t *epoch, uint64_t *made, uint32_t *cpu, uint32_t *cls);
void
sweet_pace_cur_thread(uint64_t *epoch, uint64_t *made, uint32_t *cpu, uint32_t *cls)
{
	thread_t th = current_thread();
	*epoch = th->computation_epoch;
	*made = th->last_made_runnable_time;
	*cpu = (uint32_t)cpu_number();
	*cls = (th->sched_flags & TH_SFLAG_SWEET_UI_DISPLAY) ? 1 : ((th->sched_flags & TH_SFLAG_SWEET_UI_RS) ? 2 : 0);
}

void sweet_pace_acc_read(uint64_t out[15]);
void
sweet_pace_acc_read(uint64_t out[15])
{
	for (int c = 0; c < 3; c++) {
		for (int j = 0; j < 5; j++) {
			out[c * 5 + j] = os_atomic_load(&sweet_pace_acc[c][j], relaxed);
		}
	}
}

void sweet_pace_wake_read(uint64_t *tick, uint64_t *on, uint32_t *cpu);
void
sweet_pace_wake_read(uint64_t *tick, uint64_t *on, uint32_t *cpu)
{
	uint64_t tk = 0, w_on = 0;
	uint32_t w_cpu = 0;
	for (int tries = 0; tries < 16; tries++) {
		uint32_t s1 = os_atomic_load(&sweet_pace_wake_seq, acquire);
		if (s1 & 1u) {
			__builtin_arm_yield();
			continue;
		}
		w_on = sweet_pace_wake_on;
		w_cpu = sweet_pace_wake_cpu;
		tk = sweet_pace_wake_tick;
		os_atomic_thread_fence(acquire);
		if (os_atomic_load(&sweet_pace_wake_seq, relaxed) == s1) {
			break;
		}
	}
	*on = w_on;
	*cpu = w_cpu;
	*tick = tk;
}

/* SpringBoard's main thread (the task's first thread); consumes the task reference; returns its tid (0 = none) */
uint64_t sweet_pace_set_sb(task_t task);
uint64_t
sweet_pace_set_sb(task_t task)
{
	thread_t th = THREAD_NULL, t, old;
	uint64_t tid = 0;
	if (task != TASK_NULL) {
		task_lock(task);
		queue_iterate(&task->threads, t, thread_t, task_threads) {
			th = t;
			break;
		}
		if (th != THREAD_NULL) {
			thread_reference(th);
			tid = thread_tid(th);
		}
		task_unlock(task);
		task_deallocate(task);
	}
	old = os_atomic_xchg(&sweet_pace_sb_thread, th, relaxed);
	if (old != THREAD_NULL) {
		thread_deallocate(old);
	}
	return tid;
}

#endif /* ARM64_BOARD_CONFIG_SWEET */
