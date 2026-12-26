/*
 * KRN-07: SweetCLPC for iOS 27 (port of ios-redfin 1181/1182, osfmk/kern/sched_clutch.c there).
 *
 * Apple's CLPC kext is what tells the Edge scheduler, per thread group and QoS bucket, which cluster to prefer
 * (sched_perfcontrol_thread_group_preferred_psets_set). SWEET has none, so without this every group would sit on
 * the boot (E) cluster or on the static kern.sweet_edge_p_buckets default (sched_clutch.c sweet_edge_default_pset).
 * SweetCLPC registers the perfcontrol callbacks (thread group init / flags update, work interval notify) and
 * places groups from native signals:
 *
 *   UI group   THREAD_GROUP_FLAGS_UI_APP (the coalition holds a focal task: the foreground app, SpringBoard) or
 *              holding a work interval of a type in kern.sweet_clpc_uitypes (default CA render server, HID
 *              delivery, frame compositor; CA client is bit 3) as its own group or as its home group.
 *              FIXPRI / FG / IN / DF (and UT with kern.sweet_clpc_ut) prefer P.
 *   kernel     id <= THREAD_GROUP_CELLULAR, or THREAD_GROUP_FLAGS_EFFICIENT: every bucket E.
 *   other      the buckets in kern.sweet_clpc_other (bit = TH_BUCKET_*; default FIXPRI) prefer P, the rest E.
 *
 * Every group is placed when it is made (thread_group_init callback, before it has threads) and re-placed by a
 * thread call when a UI signal changes, through sched_edge_tg_preferred_pset_change() (running and runnable
 * threads migrate). Edge's spill / steal edges stay as sched_edge_cpu_init_completed() set them (E -> P weighted
 * spill on SWEET), so an overloaded E cluster still hands work up.
 *
 * kern.sweet_clpc mask (boot-arg sweetclpc, default 3 since GPU-24; PWR-02 tried 7):
 *   1 DIAG    count, one klog line per new (process, work interval type), "SWEET CLPC: 5s ..." line.
 *   2 PLACE   the placement above. Off: groups keep (or return to) the sweet_edge_default_pset rule.
 *   4 FREQ    frame signals (work_interval_notify start/finish/deadline of UI-type work intervals) floor
 *             sweet_cpufreq's domain frequency; replaces its touch boost / frame hold only once real
 *             work_interval_notify frames have arrived (iOS 27.3 CA uses work_interval_ctl ops 6/7/8).
 * kern.sweet_clpc_dump 1 prints the work interval table and the UI groups.
 * With PLACE on two psets, the sweet_ui_sched.c binding / pull rules start off (kern.sweet_ui_bigcore and
 * kern.sweet_ui_rebal 0; see clpc_start).
 */
#include <pexpert/arm64/board_config.h>
#include <kern/sched.h>         /* CONFIG_SCHED_EDGE (from __AMP__) */
#include <kern/thread_group.h>

#if defined(SWEET_AMP) && SWEET_AMP && CONFIG_SCHED_EDGE && CONFIG_THREAD_GROUPS

#include <sys/work_interval.h>
#include <kern/thread.h>
#include <kern/thread_group.h>
#include <kern/thread_call.h>
#include <kern/sched_prim.h>
#include <kern/sched_clutch.h>
#include <kern/processor.h>
#include <kern/cpu_number.h>
#include <kern/locks.h>
#include <kern/misc_protos.h>
#include <kern/kalloc.h>
#include <kern/clock.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <os/atomic_private.h>

extern void sweet_thread_group_foreach(void (*fn)(struct thread_group *, void *), void *arg);    /* thread_group.c */
extern struct thread_group *sweet_thread_group_from_machine_data(void *machine_data);           /* thread_group.c */
extern struct thread_group *task_coalition_get_thread_group(task_t task);                       /* coalition.c */
extern uint32_t task_coalition_focal_count(task_t task);                                        /* coalition.c */
extern uint32_t sweet_cpufreq_cur_khz(unsigned dom);    /* bsd/dev/sweet_cpufreq.c */
extern void sweet_cpufreq_kick(void);
extern void proc_selfname(char *buf, int size);
extern pset_id_t sweet_edge_default_pset_for(struct thread_group *tg, sched_bucket_t bucket);  /* sched_clutch.c */

#define CLPC_DIAG       0x1
#define CLPC_PLACE      0x2
#define CLPC_FREQ       0x4
#define CLPC_ALL        0x7

#define CLPC_WIT(f)             (((uint32_t)(f) & WORK_INTERVAL_TYPE_MASK) >> 28)
/* marks in the first 8 bytes of a group's perfcontrol machine data (zeroed at creation, unused otherwise) */
#define CLPC_M_OWN(t)           (1ULL << (t))           /* the work interval's own group (WORK_INTERVAL_FLAG_GROUP) */
#define CLPC_M_HOME(t)          (1ULL << (16 + (t)))    /* home group of a work interval without its own group */
#define CLPC_M_UI               (1ULL << 32)            /* placed as a UI group (last apply) */
#define CLPC_M_FG_APP           (1ULL << 33)            /* SYS-08: foreground app (TASK_FOREGROUND_APPLICATION) */
#define CLPC_M_SB               (1ULL << 34)            /* SYS-08: SpringBoard (always P even without role 1 or ca-cl WI) */
#define CLPC_M_COMPILER         (1ULL << 35)            /* SYS-08: MTLCompilerService (backboardd/app sync shader compile on P) */
#define CLPC_M_FG_MASK          (CLPC_M_FG_APP | CLPC_M_SB | CLPC_M_COMPILER)

static int clpc_mask = -1;              /* -1 until late init read the boot-arg */
static int clpc_other = (1 << TH_BUCKET_FIXPRI);
static int clpc_uitypes = (1 << 1) | (1 << 2) | (1 << 3) | (1 << 4) | (1 << 7); /* GPU-24: ca-cl; SYS-08: audio IO workgroups on P */
static int clpc_ut;
static int clpc_target = 75;            /* % of the frame budget a frame should use (FREQ) */
static int clpc_hold_ms = 100;
static bool clpc_registered;
static thread_call_t clpc_tcall, clpc_tick_call;
static LCK_GRP_DECLARE(clpc_lck_grp, "sweet_clpc");
static LCK_MTX_DECLARE(clpc_mtx, &clpc_lck_grp);
static LCK_SPIN_DECLARE(clpc_slk, &clpc_lck_grp);

static const char *const clpc_tname[16] = {
	"default", "audio", "ca-rs", "ca-cl", "hid", "media", "arkit", "fc",
	"t8", "t9", "t10", "t11", "t12", "t13", "t14", "t15",
};

static struct {
	uint32_t wi_new[16];                    /* since boot */
	uint32_t inst[16];                      /* work_interval_ctl ops 6/7/8 seen, by type (5 s window) */
	uint32_t notifies, frames, miss, bad, pct_max;
	uint64_t pct_sum;
	uint32_t ui_flag_chg, walks, applies, moved, gov_req, gov_kick;
} clpc_c;
static int32_t clpc_tg_live;
static volatile uint32_t clpc_have_frames;      /* GPU-24: set once a UI work_interval_notify actually arrives */
static volatile uint32_t clpc_need[3];
static volatile uint64_t clpc_until[3];

#define CLPC_SLOTS      64
static struct clpc_slot {
	int pid;
	uint32_t type, flags;
	char name[20];
	uint32_t creates;
} clpc_slots[CLPC_SLOTS];
static uint32_t clpc_nslots, clpc_slot_full;

static uint64_t clpc_nomarks;
static inline uint64_t *
clpc_marks(struct thread_group *tg)
{
	if (thread_group_machine_data_size() < sizeof(uint64_t)) {
		return &clpc_nomarks;
	}
	return (uint64_t *)thread_group_get_machine_data(tg);
}

static inline bool
clpc_is_compiler(struct thread_group *tg)
{
	const char *n = thread_group_get_name(tg);
	return n != NULL && strncmp(n, "MTLCompilerServ", 15) == 0;
}

static inline bool
clpc_kernel_group(struct thread_group *tg)
{
	if (thread_group_get_id(tg) <= THREAD_GROUP_CELLULAR) {
		return true;
	}
	if (clpc_is_compiler(tg) || (os_atomic_load(clpc_marks(tg), relaxed) & CLPC_M_COMPILER)) {
		return false;
	}
	return (thread_group_get_flags(tg) & THREAD_GROUP_FLAGS_EFFICIENT) != 0;
}

static bool
clpc_ui_group(struct thread_group *tg)
{
	uint64_t ui = (uint64_t)(uint32_t)clpc_uitypes;
	uint64_t mv = os_atomic_load(clpc_marks(tg), relaxed);
	return (thread_group_get_flags(tg) & THREAD_GROUP_FLAGS_UI_APP) ||
	       (mv & (ui | (ui << 16) | CLPC_M_FG_MASK)) || clpc_is_compiler(tg);
}

static pset_id_t
clpc_p_pset(void)
{
	pset_node_t node = pset_node_for_pset_type(PSET_AMP_P);
	int id = node ? bitmap_first(&node->pset_map, MAX_PSETS) : -1;
	return id >= 0 ? (pset_id_t)id : sched_boot_pset->pset_id;
}

/* The policy: want[bucket] for tg. PLACE off: sched_clutch.c's static rule (kern.sweet_edge_p_buckets). */
static bool
clpc_policy(struct thread_group *tg, pset_id_t want[TH_BUCKET_SCHED_MAX])
{
	int m = os_atomic_load(&clpc_mask, relaxed);
	pset_id_t e = sched_boot_pset->pset_id, p = clpc_p_pset();
	bool ui = false;
	for (sched_bucket_t b = TH_BUCKET_FIXPRI; b < TH_BUCKET_SCHED_MAX; b++) {
		want[b] = e;
	}
	if (m <= 0 || !(m & CLPC_PLACE)) {
		for (sched_bucket_t b = TH_BUCKET_FIXPRI; b < TH_BUCKET_SCHED_MAX; b++) {
			want[b] = sweet_edge_default_pset_for(tg, b);
		}
		return false;
	}
	if (clpc_kernel_group(tg)) {
		return false;
	}
	ui = clpc_ui_group(tg);
	for (sched_bucket_t b = TH_BUCKET_FIXPRI; b < TH_BUCKET_SCHED_MAX; b++) {
		bool pb;
		if (ui) {
			pb = b <= TH_BUCKET_SHARE_DF || (b == TH_BUCKET_SHARE_UT && clpc_ut);
		} else {
			pb = (clpc_other & (1 << b)) != 0;
		}
		if (pb) {
			want[b] = p;
		}
	}
	return ui;
}

/* tg_lock may be held (thread group init / foreach); takes pset locks. Thread context. */
static void
clpc_apply(struct thread_group *tg)
{
	pset_id_t want[TH_BUCKET_SCHED_MAX];
	bool ui = clpc_policy(tg, want);
	uint64_t *mk = clpc_marks(tg);
	bool was = (os_atomic_load(mk, relaxed) & CLPC_M_UI) != 0;
	if (ui != was) {
		if (ui) {
			os_atomic_or(mk, CLPC_M_UI, relaxed);
		} else {
			os_atomic_andnot(mk, CLPC_M_UI, relaxed);
		}
		os_atomic_inc(&clpc_c.moved, relaxed);
	}
	os_atomic_inc(&clpc_c.applies, relaxed);
	sched_edge_tg_preferred_pset_change(tg, want,
	    SCHED_PERFCONTROL_PREFERRED_PSET_MIGRATE_RUNNING | SCHED_PERFCONTROL_PREFERRED_PSET_MIGRATE_RUNNABLE);
}

static void
clpc_apply_one(struct thread_group *tg, __unused void *arg)
{
	clpc_apply(tg);
}

static void
clpc_tcall_fn(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
	lck_mtx_lock(&clpc_mtx);
	os_atomic_inc(&clpc_c.walks, relaxed);
	sweet_thread_group_foreach(clpc_apply_one, NULL);
	lck_mtx_unlock(&clpc_mtx);
}

static void
clpc_kick(void)
{
	if (clpc_tcall != NULL) {
		thread_call_enter(clpc_tcall);
	}
}

/* ---- frame signals (FREQ) ---- */
static void
clpc_frame(uint32_t t, uint64_t start, uint64_t finish, uint64_t deadline)
{
	if (finish <= start || deadline <= start) {
		os_atomic_inc(&clpc_c.bad, relaxed);
		return;
	}
	uint64_t run = finish - start, budget = deadline - start;
	uint32_t pct = run >= budget * 10 ? 1000 : (uint32_t)(run * 100 / budget);
	os_atomic_inc(&clpc_c.frames, relaxed);
	os_atomic_add(&clpc_c.pct_sum, (uint64_t)pct, relaxed);
	if (pct > clpc_c.pct_max) {
		clpc_c.pct_max = pct;           /* racy max: statistics only */
	}
	if (finish > deadline) {
		os_atomic_inc(&clpc_c.miss, relaxed);
	}
	int m = os_atomic_load(&clpc_mask, relaxed);
	if (m <= 0 || !(m & CLPC_FREQ) || !((1u << t) & (uint32_t)clpc_uitypes)) {
		return;
	}
	/* SM7250 frequency domains: silver CPU0-5, gold CPU6, prime CPU7 */
	int cpu = cpu_number();
	unsigned dom = cpu >= 7 ? 2 : (cpu >= 6 ? 1 : 0);
	uint32_t cur = sweet_cpufreq_cur_khz(dom);
	if (cur == 0) {
		return;
	}
	unsigned tgt = (unsigned)clpc_target;
	uint64_t need = (uint64_t)cur * pct / (tgt ? tgt : 75);
	if (need > 4000000) {
		need = 4000000;
	}
	uint64_t now = mach_absolute_time(), hold;
	nanoseconds_to_absolutetime((uint64_t)clpc_hold_ms * NSEC_PER_MSEC, &hold);
	lck_spin_lock(&clpc_slk);
	for (unsigned d = dom ? 1 : 0; d <= (dom ? 2u : 0u); d++) {
		uint32_t old = now < clpc_until[d] ? clpc_need[d] : 0;
		uint32_t nw = need >= old ? (uint32_t)need : old - (old - (uint32_t)need) / 4;
		clpc_need[d] = nw;
		clpc_until[d] = now + hold;
	}
	lck_spin_unlock(&clpc_slk);
	os_atomic_store(&clpc_have_frames, 1, relaxed);
	os_atomic_inc(&clpc_c.gov_req, relaxed);
	if (need > cur) {
		os_atomic_inc(&clpc_c.gov_kick, relaxed);
		sweet_cpufreq_kick();
	}
}

/* sweet_cpufreq's governor: the frame floor for a domain, 0 = none. */
uint32_t sweet_clpc_need_khz(unsigned dom, uint64_t now);
uint32_t
sweet_clpc_need_khz(unsigned dom, uint64_t now)
{
	int m = os_atomic_load(&clpc_mask, relaxed);
	if (dom >= 3 || m <= 0 || !(m & CLPC_FREQ)) {
		return 0;
	}
	uint32_t need = 0;
	lck_spin_lock(&clpc_slk);
	if (now < clpc_until[dom]) {
		need = clpc_need[dom];
	}
	lck_spin_unlock(&clpc_slk);
	return need;
}

int sweet_clpc_freq_active(void);
int
sweet_clpc_freq_active(void)
{
	int m = os_atomic_load(&clpc_mask, relaxed);
	return m > 0 && (m & CLPC_FREQ) && os_atomic_load(&clpc_have_frames, relaxed) != 0;
}

/* Edge's load average of the P pset (0 = no thread waits there). */
uint32_t sweet_clpc_p_load(void);
uint32_t
sweet_clpc_p_load(void)
{
	pset_id_t p = clpc_p_pset();
	if (p == sched_boot_pset->pset_id) {
		return 0;
	}
	processor_set_t ps = pset_array[p];
	uint32_t load = 0;
	for (sched_bucket_t b = TH_BUCKET_FIXPRI; b <= TH_BUCKET_SHARE_DF; b++) {
		uint32_t l = os_atomic_load(&ps->pset_load_average[b], relaxed);
		load = l > load ? l : load;
	}
	return load;
}

/* ---- perfcontrol callbacks ---- */
static void
clpc_cb_tg_init(thread_group_data_t d)
{
	os_atomic_inc(&clpc_tg_live, relaxed);
	/* thread group creation (tg_lock held, no threads yet) or the registration resync */
	int m = os_atomic_load(&clpc_mask, acquire);
	if (m > 0 && (m & CLPC_PLACE) && d->thread_group_data != NULL) {
		struct thread_group *tg = sweet_thread_group_from_machine_data(d->thread_group_data);
		if (tg != NULL) {
			clpc_apply(tg);
		}
	}
}

static void
clpc_cb_tg_deinit(__unused thread_group_data_t d)
{
	os_atomic_dec(&clpc_tg_live, relaxed);
}

static void
clpc_cb_tg_flags(thread_group_data_t d)
{
	/* flags update lock held: only note it, the thread call re-places */
	int m = os_atomic_load(&clpc_mask, acquire);
	if (m <= 0 || d->thread_group_data == NULL || d->thread_group_size < sizeof(uint64_t)) {
		return;
	}
	bool ui = (d->thread_group_flags & THREAD_GROUP_FLAGS_UI_APP) != 0;
	bool was = (os_atomic_load((uint64_t *)d->thread_group_data, relaxed) & CLPC_M_UI) != 0;
	if (ui != was) {
		os_atomic_inc(&clpc_c.ui_flag_chg, relaxed);
		if (m & CLPC_PLACE) {
			clpc_kick();
		}
	}
}

static void
clpc_cb_wi_notify(__unused perfcontrol_state_t s, perfcontrol_work_interval_t wi)
{
	if (os_atomic_load(&clpc_mask, acquire) <= 0) {
		return;
	}
	os_atomic_inc(&clpc_c.notifies, relaxed);
	clpc_frame(CLPC_WIT(wi->create_flags), wi->start, wi->finish, wi->deadline);
}

static struct sched_perfcontrol_callbacks clpc_callbacks = {
	.version = SCHED_PERFCONTROL_CALLBACKS_VERSION_7,
	.work_interval_notify = clpc_cb_wi_notify,
	.thread_group_init = clpc_cb_tg_init,
	.thread_group_deinit = clpc_cb_tg_deinit,
	.thread_group_flags_update = clpc_cb_tg_flags,
};

/* ---- work interval hooks (osfmk/kern/work_interval.c, bsd/kern/sys_work_interval.c; thread context) ---- */
void sweet_clpc_wi_create(uint32_t create_flags, int pid, struct thread_group *tg);
void
sweet_clpc_wi_create(uint32_t create_flags, int pid, struct thread_group *tg)
{
	int m = os_atomic_load(&clpc_mask, relaxed);
	if (m <= 0) {
		return;
	}
	uint32_t t = CLPC_WIT(create_flags);
	os_atomic_inc(&clpc_c.wi_new[t], relaxed);
	if (tg != NULL && !clpc_kernel_group(tg)) {
		os_atomic_or(clpc_marks(tg),
		    (create_flags & WORK_INTERVAL_FLAG_GROUP) ? CLPC_M_OWN(t) : CLPC_M_HOME(t), relaxed);
	}
	char name[20];
	proc_selfname(name, sizeof(name));
	bool fresh = false;
	uint32_t i;
	lck_spin_lock(&clpc_slk);
	for (i = 0; i < clpc_nslots; i++) {
		if (clpc_slots[i].pid == pid && clpc_slots[i].type == t) {
			break;
		}
	}
	if (i == clpc_nslots && clpc_nslots < CLPC_SLOTS) {
		clpc_slots[i].pid = pid;
		clpc_slots[i].type = t;
		clpc_slots[i].flags = create_flags;
		strlcpy(clpc_slots[i].name, name, sizeof(clpc_slots[i].name));
		clpc_nslots++;
		fresh = true;
	} else if (i == clpc_nslots) {
		clpc_slot_full++;
	}
	if (i < clpc_nslots) {
		clpc_slots[i].creates++;
	}
	lck_spin_unlock(&clpc_slk);
	if (fresh && (m & CLPC_DIAG)) {
		printf("SWEET CLPC: wi new pid %d %s type %s flags 0x%x tg %llu%s tgflags 0x%x\n",
		    pid, name, clpc_tname[t], create_flags, tg ? thread_group_get_id(tg) : 0ULL,
		    tg ? "" : " (deferred)", tg ? thread_group_get_flags(tg) : 0);
	}
	if ((m & CLPC_PLACE) && ((1u << t) & (uint32_t)clpc_uitypes) && tg != NULL) {
		clpc_kick();
	}
}

void sweet_clpc_wi_instance(uint32_t create_flags);
void
sweet_clpc_wi_instance(uint32_t create_flags)
{
	if (os_atomic_load(&clpc_mask, relaxed) > 0) {
		os_atomic_inc(&clpc_c.inst[CLPC_WIT(create_flags)], relaxed);
	}
}

/*
 * SYS-08: called from sweet_ui_sched.c when SpringBoard, MTLCompilerService, or a non-daemon
 * app task execs or enters/leaves TASK_FOREGROUND_APPLICATION. Keeps SpringBoard on P from boot
 * (even when another app holds role 1 or before ca-cl WI exists), keeps MTLCompilerService on P
 * even when launchd marks its coalition THREAD_GROUP_FLAGS_EFFICIENT (sync shader compiles from
 * backboardd/apps run at IN/DF QoS on P while idle/UT stays off P), and guards foreground apps;
 * safe under task_lock and safe for multi-task coalitions.
 * kind: 0 = foreground app (CLPC_M_FG_APP), 1 = SpringBoard (CLPC_M_SB), 2 = MTLCompilerService (CLPC_M_COMPILER).
 */
void sweet_clpc_task_fg(task_t task, bool fg, int kind);
void
sweet_clpc_task_fg(task_t task, bool fg, int kind)
{
	if (task == TASK_NULL || task == kernel_task) {
		return;
	}
	struct thread_group *tg = task_coalition_get_thread_group(task);
	if (tg == NULL || thread_group_get_id(tg) <= THREAD_GROUP_CELLULAR) {
		return;
	}
	if (kind != 2 && (thread_group_get_flags(tg) & THREAD_GROUP_FLAGS_EFFICIENT)) {
		return;
	}
	uint64_t bit = kind == 2 ? CLPC_M_COMPILER : (kind == 1 ? CLPC_M_SB : CLPC_M_FG_APP);
	uint64_t *mk = clpc_marks(tg);
	uint64_t old;
	if (fg) {
		old = os_atomic_or_orig(mk, bit, relaxed);
		if (old & bit) {
			return;
		}
	} else {
		if (kind == 0 && task_coalition_focal_count(task) != 0) {
			return;
		}
		old = os_atomic_andnot_orig(mk, bit, relaxed);
		if (!(old & bit)) {
			return;
		}
	}
	int m = os_atomic_load(&clpc_mask, relaxed);
	if (m > 0 && (m & CLPC_PLACE)) {
		clpc_kick();
	}
}

/* ---- dump / 5 s line ---- */
#define CLPC_LISTN      24
struct clpc_ent {
	uint64_t id;
	uint32_t flags;
	uint64_t marks;
	char name[THREAD_GROUP_MAXNAME];
};
struct clpc_walk {
	uint32_t n, more, ui_app, wi_ui, ui, kern, other;
	struct clpc_ent *e;     /* dump only: CLPC_LISTN entries */
};

static void
clpc_count_one(struct thread_group *tg, void *arg)
{
	struct clpc_walk *w = arg;
	if (clpc_kernel_group(tg)) {
		w->kern++;
		return;
	}
	uint64_t mv = os_atomic_load(clpc_marks(tg), relaxed);
	uint64_t uim = (uint64_t)(uint32_t)clpc_uitypes;
	bool app = (thread_group_get_flags(tg) & THREAD_GROUP_FLAGS_UI_APP) != 0 ||
	           (mv & CLPC_M_FG_MASK) != 0 || clpc_is_compiler(tg);
	bool wi = (mv & (uim | (uim << 16))) != 0;
	w->ui_app += app;
	w->wi_ui += wi;
	if (app || wi) {
		w->ui++;
	} else {
		w->other++;
	}
	if (w->e != NULL && (app || (mv & (0xffffffffULL | CLPC_M_FG_MASK)))) {
		if (w->n < CLPC_LISTN) {
			w->e[w->n].id = thread_group_get_id(tg);
			w->e[w->n].flags = thread_group_get_flags(tg);
			w->e[w->n].marks = mv;
			strlcpy(w->e[w->n].name, thread_group_get_name(tg), sizeof(w->e[w->n].name));
			w->n++;
		} else {
			w->more++;
		}
	}
}

static void
clpc_dump(void)
{
	for (uint32_t i = 0; i < CLPC_SLOTS; i++) {
		struct clpc_slot s;
		lck_spin_lock(&clpc_slk);
		bool ok = i < clpc_nslots;
		if (ok) {
			s = clpc_slots[i];
		}
		lck_spin_unlock(&clpc_slk);
		if (!ok) {
			break;
		}
		printf("SWEET CLPC: dump wi pid %d %s type %s flags 0x%x creates %u\n",
		    s.pid, s.name, clpc_tname[s.type & 15], s.flags, s.creates);
	}
	struct clpc_walk w;
	bzero(&w, sizeof(w));
	w.e = kalloc_type(struct clpc_ent, CLPC_LISTN, Z_WAITOK | Z_ZERO | Z_NOFAIL);
	lck_mtx_lock(&clpc_mtx);
	sweet_thread_group_foreach(clpc_count_one, &w);
	lck_mtx_unlock(&clpc_mtx);
	for (uint32_t i = 0; i < w.n; i++) {
		printf("SWEET CLPC: dump tg %llu %s flags 0x%x marks 0x%llx\n", w.e[i].id, w.e[i].name, w.e[i].flags,
		    w.e[i].marks);
	}
	printf("SWEET CLPC: dump end: slots %u (full %u), tgs ui %u (ui_app %u wi %u) other %u kernel %u (+%u not listed), live %d, mask %d\n",
	    clpc_nslots, clpc_slot_full, w.ui, w.ui_app, w.wi_ui, w.other, w.kern, w.more, clpc_tg_live, clpc_mask);
	kfree_type(struct clpc_ent, CLPC_LISTN, w.e);
}

int sweet_clpc_report(char *buf, size_t len);
int
sweet_clpc_report(char *buf, size_t len)
{
	struct clpc_walk w;
	bzero(&w, sizeof(w));
	lck_mtx_lock(&clpc_mtx);
	sweet_thread_group_foreach(clpc_count_one, &w);
	lck_mtx_unlock(&clpc_mtx);
	uint32_t *n = clpc_c.wi_new;
	return snprintf(buf, len, "mask %d other 0x%x uitypes 0x%x ut %d | tgs ui %u (ui_app %u wi %u) other %u kernel %u live %d | "
	           "wi made ca-rs %u ca-cl %u hid %u fc %u audio %u | walks %u applies %u moved %u ui_flag_chg %u | notify %u frames %u",
	           clpc_mask, clpc_other, clpc_uitypes, clpc_ut, w.ui, w.ui_app, w.wi_ui, w.other, w.kern, clpc_tg_live,
	           n[2], n[3], n[4], n[7], n[1], clpc_c.walks, clpc_c.applies, clpc_c.moved, clpc_c.ui_flag_chg,
	           clpc_c.notifies, clpc_c.frames);
}

static void
clpc_tick(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
	int m = os_atomic_load(&clpc_mask, relaxed);
	if (m > 0 && (m & CLPC_DIAG)) {
		struct clpc_walk w;
		bzero(&w, sizeof(w));
		lck_mtx_lock(&clpc_mtx);
		sweet_thread_group_foreach(clpc_count_one, &w);
		lck_mtx_unlock(&clpc_mtx);
		uint32_t fr = os_atomic_xchg(&clpc_c.frames, 0, relaxed);
		uint64_t ps = os_atomic_xchg(&clpc_c.pct_sum, 0, relaxed);
		uint32_t in[16];
		for (int t = 0; t < 16; t++) {
			in[t] = os_atomic_xchg(&clpc_c.inst[t], 0, relaxed);
		}
		uint64_t now = mach_absolute_time();
		printf("SWEET CLPC: 5s mask %d | tgs ui %u (ui_app %u wi %u) other %u kernel %u | walks %u moved %u | "
		    "notify %u frames %u miss %u bad %u avg %llu%% max %u%% | inst ops ca-rs %u ca-cl %u hid %u fc %u audio %u | "
		    "need gold %u prime %u silver %u MHz req %u kick %u\n",
		    m, w.ui, w.ui_app, w.wi_ui, w.other, w.kern,
		    os_atomic_xchg(&clpc_c.walks, 0, relaxed), os_atomic_xchg(&clpc_c.moved, 0, relaxed),
		    os_atomic_xchg(&clpc_c.notifies, 0, relaxed), fr, os_atomic_xchg(&clpc_c.miss, 0, relaxed),
		    os_atomic_xchg(&clpc_c.bad, 0, relaxed), fr ? ps / fr : 0ULL, os_atomic_xchg(&clpc_c.pct_max, 0, relaxed),
		    in[2], in[3], in[4], in[7], in[1],
		    sweet_clpc_need_khz(1, now) / 1000, sweet_clpc_need_khz(2, now) / 1000, sweet_clpc_need_khz(0, now) / 1000,
		    os_atomic_xchg(&clpc_c.gov_req, 0, relaxed), os_atomic_xchg(&clpc_c.gov_kick, 0, relaxed));
	}
	uint64_t deadline;
	clock_interval_to_deadline(5, NSEC_PER_SEC, &deadline);
	thread_call_enter_delayed(clpc_tick_call, deadline);
}

/* ---- sysctls (bsd/dev/sweet_cpufreq.c): 0 mask, 1 other, 2 uitypes, 3 ut, 4 target, 5 hold ms, 6 dump ---- */
int sweet_clpc_get(int which);
int
sweet_clpc_get(int which)
{
	switch (which) {
	case 0: {
		int m = os_atomic_load(&clpc_mask, relaxed);
		return m < 0 ? 0 : m;
	}
	case 1: return clpc_other;
	case 2: return clpc_uitypes;
	case 3: return clpc_ut;
	case 4: return clpc_target;
	case 5: return clpc_hold_ms;
	default: return 0;
	}
}

int sweet_clpc_set(int which, int v);
int
sweet_clpc_set(int which, int v)
{
	switch (which) {
	case 0:
		break;
	case 1:
		if (v < 0 || v > 0x3f) {
			return -1;
		}
		clpc_other = v;
		clpc_kick();
		return 0;
	case 2:
		if (v < 0 || v > 0xffff) {
			return -1;
		}
		clpc_uitypes = v;
		clpc_kick();
		return 0;
	case 3:
		if (v < 0 || v > 1) {
			return -1;
		}
		clpc_ut = v;
		clpc_kick();
		return 0;
	case 4:
		if (v < 20 || v > 100) {
			return -1;
		}
		clpc_target = v;
		return 0;
	case 5:
		if (v < 0 || v > 2000) {
			return -1;
		}
		clpc_hold_ms = v;
		return 0;
	case 6:
		clpc_dump();
		return 0;
	default:
		return -1;
	}
	if (v < 0 || v > CLPC_ALL) {
		return -1;
	}
	if (clpc_tcall == NULL) {
		return -1;      /* before late init */
	}
	int cur = os_atomic_load(&clpc_mask, acquire);
	int old = cur < 0 ? 0 : cur;
	bool reg = false;
	if (v && !clpc_registered) {
		/* Register callbacks before publishing non-zero clpc_mask; clpc_kick() places existing groups. */
		clpc_registered = true;
		reg = true;
		sched_perfcontrol_register_callbacks(&clpc_callbacks, 0);
	}
	os_atomic_store(&clpc_mask, v, release);
	if (!(v & CLPC_FREQ)) {
		lck_spin_lock(&clpc_slk);
		for (unsigned d = 0; d < 3; d++) {
			clpc_until[d] = 0;
			clpc_need[d] = 0;
		}
		lck_spin_unlock(&clpc_slk);
	}
	clpc_kick();    /* re-place every group for the new mask (including initial resync) */
	printf("SWEET CLPC: mask %d -> %d (KRN-07: diag %d place %d freq %d)%s; other 0x%x uitypes 0x%x\n",
	    old, v, !!(v & CLPC_DIAG), !!(v & CLPC_PLACE), !!(v & CLPC_FREQ),
	    reg ? ", perfcontrol callbacks registered" : "", clpc_other, clpc_uitypes);
	return 0;
}

static void
clpc_start(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
	int v = CLPC_DIAG | CLPC_PLACE; /* GPU-24: default 3 so sweetgov touch boost + framehold stay active */
	PE_parse_boot_argn("sweetclpc", &v, sizeof(v));
	PE_parse_boot_argn("sweetclpcother", &clpc_other, sizeof(clpc_other));
	PE_parse_boot_argn("sweetclpcui", &clpc_uitypes, sizeof(clpc_uitypes));
	os_atomic_store(&clpc_mask, 0, release);
	if (v) {
		(void)sweet_clpc_set(0, v);
	}
	/*
	 * Native placement replaces the hand-tagged UI rules (osfmk/kern/sweet_ui_sched.c): their binds / pulls only
	 * reach CPUs of the thread's own pset, so under two psets they fight Edge instead of helping. On ice, not
	 * removed: the code, kern.sweet_ui_bigcore / kern.sweet_ui_rebal and the per-class CPU counters stay, and with
	 * one pset (boot-arg sweetamp=0) or kern.sweet_clpc without PLACE they keep their defaults. Set by hand to
	 * bring them back. Runs before userland, so no thread holds a rule bind yet.
	 */
	if ((v & CLPC_PLACE) && clpc_p_pset() != sched_boot_pset->pset_id) {
		extern int sweet_ui_bigcore;
		extern int sweet_ui_rebal_set(int value, const char *why);
		extern void sweet_ui_appmain_sync(const char *why);
		sweet_ui_bigcore = 0;
		(void)sweet_ui_rebal_set(0, "KRN-07: native AMP placement (SweetCLPC) replaces it");
		sweet_ui_appmain_sync("clpc");
		printf("SWEET CLPC: sweet_ui rules on ice (kern.sweet_ui_bigcore 0, kern.sweet_ui_rebal 0)\n");
	}
	clpc_tick(NULL, NULL);
}

/* sched_edge_cpu_init_completed(): psets exist; callbacks are registered from a thread call (thread context). */
void sweet_clpc_late_init(void);
void
sweet_clpc_late_init(void)
{
	if (clpc_tcall != NULL) {
		return;
	}
	clpc_tcall = thread_call_allocate_with_options(clpc_tcall_fn, NULL, THREAD_CALL_PRIORITY_KERNEL, 0);
	clpc_tick_call = thread_call_allocate_with_options(clpc_tick, NULL, THREAD_CALL_PRIORITY_KERNEL, 0);
	thread_call_t start = thread_call_allocate_with_options(clpc_start, NULL, THREAD_CALL_PRIORITY_KERNEL,
	    THREAD_CALL_OPTIONS_ONCE);
	uint64_t deadline;
	clock_interval_to_deadline(1, NSEC_PER_SEC, &deadline);
	thread_call_enter_delayed(start, deadline);
}

#elif defined(SWEET_AMP) && SWEET_AMP
/* no Edge / thread groups: inactive, so sweet_cpufreq keeps its touch boost / frame hold */
#include <stdint.h>
uint32_t sweet_clpc_need_khz(unsigned dom, uint64_t now);
uint32_t
sweet_clpc_need_khz(__unused unsigned dom, __unused uint64_t now)
{
	return 0;
}
int sweet_clpc_freq_active(void);
int
sweet_clpc_freq_active(void)
{
	return 0;
}
uint32_t sweet_clpc_p_load(void);
uint32_t
sweet_clpc_p_load(void)
{
	return 0;
}
void sweet_clpc_task_fg(task_t task, bool fg, int kind);
void
sweet_clpc_task_fg(__unused task_t task, __unused bool fg, __unused int kind)
{
}
#endif
