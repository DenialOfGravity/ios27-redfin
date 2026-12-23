/*
 * Standalone SWEET Mach task & exception helpers (KRN-05).
 *
 * Ported from ios-redfin osfmk/kern/task.c and osfmk/kern/exception.c into a
 * SWEET-owned translation unit to keep stock Apple file diffs minimal:
 *   - sweet_current_task_main_macho(): current task's main Mach-O base (sweet_abp.c)
 *   - sweet_surf_ledger_adjust() / sweet_surf_resolve_owner() / sweet_surf_task_alive():
 *     IOSurface per-task ownership & jetsam footprint accounting (SweetSurface.cpp)
 *   - sweet_sample_task(): saved-user-state backtrace dump for hung daemons (sweet_sample.c)
 */
#include <pexpert/arm64/board_config.h>

#if defined(ARM64_BOARD_CONFIG_SWEET)

#include <mach/mach_types.h>
#include <mach/vm_statistics.h>
#include <kern/task.h>
#include <kern/task_ident.h>
#include <kern/ipc_tt.h>
#include <kern/thread.h>
#include <kern/ledger.h>
#include <kern/kalloc.h>
#include <kern/misc_protos.h>
#include <arm/thread.h>
#include <vm/vm_map_xnu.h>
#include <vm/vm_shared_region_xnu.h>
#include <string.h>

uint64_t sweet_current_task_main_macho(void);
void sweet_surf_ledger_adjust(task_t task, int ledger_tag, int no_footprint, int64_t delta_bytes);
kern_return_t sweet_surf_resolve_owner(mach_port_name_t port_name, int is_id_token, task_t *out_task);
int sweet_surf_task_alive(task_t t);
void sweet_sample_task(const char *name, int pid, task_t task);

uint64_t
sweet_current_task_main_macho(void)
{
	task_t t = current_task();
	return t ? (uint64_t)t->mach_header_vm_address : 0;
}

void
sweet_surf_ledger_adjust(task_t task, int ledger_tag, int no_footprint, int64_t delta_bytes)
{
	if (task == TASK_NULL || task == kernel_task || task->ledger == NULL || delta_bytes == 0) {
		return;
	}
	int idx = 0;
	bool do_fp = (no_footprint == 0);
	switch (ledger_tag) {
	case VM_LEDGER_TAG_NETWORK:
		idx = task_ledgers.network_nonvolatile;
		do_fp = false;
		break;
	case VM_LEDGER_TAG_MEDIA:
		idx = do_fp ? task_ledgers.media_footprint : task_ledgers.media_nofootprint;
		break;
	case VM_LEDGER_TAG_NEURAL:
		idx = do_fp ? task_ledgers.neural_footprint : task_ledgers.neural_nofootprint;
		break;
	case VM_LEDGER_TAG_DEFAULT:
		idx = do_fp ? task_ledgers.tagged_footprint : task_ledgers.tagged_nofootprint;
		break;
	case VM_LEDGER_TAG_GRAPHICS:
	default:
		idx = do_fp ? task_ledgers.graphics_footprint : task_ledgers.graphics_nofootprint;
		break;
	}
	if (delta_bytes > 0) {
		ledger_credit(task->ledger, idx, (ledger_amount_t)delta_bytes);
		if (do_fp) {
			ledger_credit(task->ledger, task_ledgers.phys_footprint, (ledger_amount_t)delta_bytes);
		}
	} else {
		ledger_amount_t amt = (ledger_amount_t)(-delta_bytes);
		ledger_debit(task->ledger, idx, amt);
		if (do_fp) {
			ledger_debit(task->ledger, task_ledgers.phys_footprint, amt);
		}
	}
}

kern_return_t
sweet_surf_resolve_owner(mach_port_name_t port_name, int is_id_token, task_t *out_task)
{
	if (out_task == NULL) {
		return KERN_INVALID_ARGUMENT;
	}
	*out_task = TASK_NULL;
	if (!MACH_PORT_VALID(port_name)) {
		return KERN_SUCCESS;
	}
	task_t t = TASK_NULL;
	if (is_id_token) {
		kern_return_t kr = task_id_token_port_name_to_task(port_name, &t);
		if (kr != KERN_SUCCESS || t == TASK_NULL) {
			return KERN_INVALID_ARGUMENT;
		}
	} else {
		t = port_name_to_task_name(port_name);
		if (t == TASK_NULL) {
			return KERN_INVALID_ARGUMENT;
		}
	}
	if (t == kernel_task || task_is_a_corpse(t) || !t->active || t->halting) {
		task_deallocate(t);
		return KERN_INVALID_ARGUMENT;
	}
	*out_task = t;
	return KERN_SUCCESS;
}

int
sweet_surf_task_alive(task_t t)
{
	return (t != TASK_NULL && t != kernel_task && t->active && !t->halting && !task_is_a_corpse(t)) ? 1 : 0;
}

struct sweet_sample_frame {
	uint64_t pc;
	uint64_t lr;
	uint64_t sp;
	uint64_t fp;
};

#define SWEET_SAMPLE_MAX_THREADS 128u

void
sweet_sample_task(const char *name, int pid, task_t task)
{
	vm_map_t map;
	uint64_t slide = 0;
	uint32_t count = 0;
	thread_t thread;
	vm_shared_region_t sr = vm_shared_region_get(task);
	struct sweet_sample_frame *frames;

	if (sr != NULL) {
		slide = sr->sr_slide;
		vm_shared_region_deallocate(sr);
	}
	printf("SMP %s[%d] slide 0x%llx mh 0x%llx\n", name, pid, slide, (uint64_t)task->mach_header_vm_address);

	frames = kalloc_type(struct sweet_sample_frame, SWEET_SAMPLE_MAX_THREADS, Z_WAITOK | Z_ZERO);
	if (frames == NULL) {
		return;
	}

	task_lock(task);
	map = get_task_map(task);
	if (map != VM_MAP_NULL) {
		vm_map_reference(map);
	}
	queue_iterate(&task->threads, thread, thread_t, task_threads) {
		arm_saved_state_t *ss = find_user_regs(thread);

		if (ss == NULL || !is_saved_state64(ss)) {
			continue;
		}
		if (count >= SWEET_SAMPLE_MAX_THREADS) {
			break;
		}
		frames[count].pc = get_saved_state_pc(ss);
		frames[count].lr = get_saved_state_lr(ss);
		frames[count].sp = get_saved_state_sp(ss);
		frames[count].fp = get_saved_state_fp(ss);
		count++;
	}
	task_unlock(task);

	for (uint32_t t = 0; t < count; t++) {
		char line[400];
		int n;
		uint64_t fp = frames[t].fp;

		n = snprintf(line, sizeof(line), "SMP %s t%u pc 0x%llx lr 0x%llx sp 0x%llx bt", name, t,
		    frames[t].pc, frames[t].lr, frames[t].sp);
		if (map != VM_MAP_NULL && n > 0) {
			for (int i = 0; i < 16 && fp != 0 && (fp & 7) == 0 && n < (int)sizeof(line) - 20; i++) {
				uint64_t frame[2];
				if (vm_map_read_user(map, fp, frame, sizeof(frame)) != KERN_SUCCESS) {
					break;
				}
				int w = snprintf(line + n, sizeof(line) - (size_t)n, " 0x%llx", frame[1]);
				if (w < 0 || (size_t)n + (size_t)w >= sizeof(line)) {
					break;
				}
				n += w;
				if (frame[0] <= fp) {
					break;
				}
				fp = frame[0];
			}
		}
		printf("%s\n", line);
	}
	if (map != VM_MAP_NULL) {
		vm_map_deallocate(map);
	}
	kfree_type(struct sweet_sample_frame, SWEET_SAMPLE_MAX_THREADS, frames);
}

/*
 * (DSP-05) the user pc/lr of a thread, for the EXIT line in kern_exit.c (no crash reports are written on
 * this port, so a crash-looping daemon's fault address is otherwise lost). 0 when there is no 64-bit user state.
 */
void
sweet_thread_user_pc(thread_t th, uint64_t *pc, uint64_t *lr)
{
	arm_saved_state_t *ss = th != THREAD_NULL ? find_user_regs(th) : NULL;

	*pc = *lr = 0;
	if (ss != NULL && is_saved_state64(ss)) {
		*pc = get_saved_state_pc(ss);
		*lr = get_saved_state_lr(ss);
	}
}

/*
 * (SYS-05) the dying thread's own call chain, after its EXIT line: "EXITBT name[pid] slide .. mh .. bt ..". Runs in
 * the thread that is exiting, so its map is the current one. Subtract slide for shared cache addresses.
 */
void
sweet_exit_backtrace(const char *name, int pid)
{
	task_t task = current_task();
	arm_saved_state_t *ss = find_user_regs(current_thread());
	vm_shared_region_t sr = vm_shared_region_get(task);
	uint64_t slide = 0, fp;
	char line[480];
	int n;

	if (sr != NULL) {
		slide = sr->sr_slide;
		vm_shared_region_deallocate(sr);
	}
	if (ss == NULL || !is_saved_state64(ss)) {
		return;
	}
	n = scnprintf(line, sizeof(line), "EXITBT %s[%d] slide 0x%llx mh 0x%llx bt", name, pid, slide,
	    (uint64_t)task->mach_header_vm_address);
	fp = get_saved_state_fp(ss);
	for (int i = 0; i < 20 && fp != 0 && (fp & 7) == 0 && n < (int)sizeof(line) - 20; i++) {
		uint64_t frame[2];
		if (copyin((user_addr_t)fp, frame, sizeof(frame)) != 0) {
			break;
		}
		n += scnprintf(line + n, sizeof(line) - (size_t)n, " 0x%llx", frame[1] & ((1ULL << 47) - 1));
		if (frame[0] <= fp) {
			break;
		}
		fp = frame[0];
	}
	printf("%s\n", line);
}

/* (SYS-05) what a task killed for its memory limit was charged for, in KB, after its EXIT line. */
void
sweet_exit_footprint(const char *name, int pid)
{
	ledger_t l = current_task()->ledger;
	const struct { const char *nm; int idx; } e[] = {
		{ "phys_footprint", task_ledgers.phys_footprint },
		{ "internal", task_ledgers.internal },
		{ "compressed", task_ledgers.internal_compressed },
		{ "iokit_mapped", task_ledgers.iokit_mapped },
		{ "alternate", task_ledgers.alternate_accounting },
		{ "page_table", task_ledgers.page_table },
		{ "tagged", task_ledgers.tagged_footprint },
		{ "graphics", task_ledgers.graphics_footprint },
		{ "purgeable_nv", task_ledgers.purgeable_nonvolatile },
	};
	char line[320];
	int n = scnprintf(line, sizeof(line), "EXITMEM %s[%d] KB:", name, pid);

	for (unsigned i = 0; i < sizeof(e) / sizeof(e[0]); i++) {
		ledger_amount_t bal = 0;
		if (ledger_get_balance(l, e[i].idx, LEO_SETTLE, &bal) == KERN_SUCCESS) {
			n += scnprintf(line + n, sizeof(line) - (size_t)n, " %s %lld", e[i].nm, (long long)bal >> 10);
		}
	}
	printf("%s\n", line);
}

#endif /* ARM64_BOARD_CONFIG_SWEET */
