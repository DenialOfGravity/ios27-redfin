/*
 * pimg PID [-a]: the images dyld has loaded into PID (load address + path), from the
 * task's dyld_all_image_infos. Default: only images outside the shared cache (plugins,
 * bundles, the main executable), which a2s cannot name; -a lists every image.
 * Needs task_for_pid (signed with task_for_pid-allow, like pstack).
 */
#include <mach/mach.h>
#include <mach-o/dyld_images.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int rd(task_t t, uint64_t a, void *out, size_t n)
{
	vm_size_t got = 0;
	return vm_read_overwrite(t, (vm_address_t)a, n, (vm_address_t)(uintptr_t)out, &got) == KERN_SUCCESS && got == n ? 0 : -1;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: pimg PID [-a]\n");
		return 2;
	}
	int all = argc > 2 && strcmp(argv[2], "-a") == 0;
	task_t t;
	kern_return_t kr = task_for_pid(mach_task_self(), atoi(argv[1]), &t);
	if (kr != KERN_SUCCESS) {
		fprintf(stderr, "task_for_pid: %s\n", mach_error_string(kr));
		return 1;
	}
	struct task_dyld_info di;
	mach_msg_type_number_t cnt = TASK_DYLD_INFO_COUNT;
	struct dyld_all_image_infos ai;
	if (task_info(t, TASK_DYLD_INFO, (task_info_t)&di, &cnt) != KERN_SUCCESS || rd(t, di.all_image_info_addr, &ai, sizeof(ai))) {
		fprintf(stderr, "no dyld info\n");
		return 1;
	}
	uint64_t cbase = ai.sharedCacheBaseAddress, cend = cbase + 0x400000000ULL; /* generous cache span */
	printf("shared cache base 0x%llx slide 0x%lx, %u images\n", (unsigned long long)cbase, (unsigned long)ai.sharedCacheSlide, ai.infoArrayCount);
	uint32_t n = ai.infoArrayCount;
	struct dyld_image_info *ii = calloc(n ? n : 1, sizeof(*ii));
	if (!ii || rd(t, (uint64_t)(uintptr_t)ai.infoArray, ii, (size_t)n * sizeof(*ii))) {
		fprintf(stderr, "cannot read infoArray\n");
		return 1;
	}
	for (uint32_t i = 0; i < n; i++) {
		uint64_t la = (uint64_t)(uintptr_t)ii[i].imageLoadAddress;
		int incache = cbase && la >= cbase && la < cend;
		if (incache && !all)
			continue;
		char path[1024] = "?";
		for (size_t k = 0; k < sizeof(path) - 1; k += 64) {	/* read in pieces: a page edge may follow the string */
			if (rd(t, (uint64_t)(uintptr_t)ii[i].imageFilePath + k, path + k, 64))
				break;
			if (memchr(path + k, 0, 64))
				break;
		}
		path[sizeof(path) - 1] = 0;
		printf("0x%llx %s%s\n", (unsigned long long)la, incache ? "" : "* ", path);
	}
	return 0;
}
