# Learnings: build

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn build --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
xnu-12377 makedefs/MakeInc.rule unconditionally passes -MJ $(@:o=o.json), causing ccache to reject 99.96% of compiles as uncacheable unless xnu-clang-ccache strips -MJ <arg>. Also interactive shells source ~/.config/ios-redfin/env (exporting PF=/mnt/d/ClaudeProjects/iOS_Pixel5), so ios27-redfin tools must isolate PF27/~/ios27-redfin-data from inherited iOS 16 PF.
Evidence: ccache -sv ~/redfin27-build/ccache (0/17454 hits); /proc/13429/environ (2026-12-15)
- confirmed 2026-12-16 14:51 by AGT-02/claude on r27-73 (002308F4)

### L2 · 2026-12-17 01:40 · GPU-09/claude · r27-84 (FFA23322) · observed
A weak stub in xnu/src/bsd/dev/sweet_krn04_stubs.c must keep the kind (function or variable) and the ABI of the real symbol. The linker resolves a name with no strong definition to the stub, whatever its type, and does not warn. On main-f0d1755 the stubs defined sweet_pace_sched and sweet_pace_tick_abs as void functions in __TEXT_EXEC, while sweet_fb_sysctl.c and SweetFramebuffer.cpp declare them as extern uint32_t/uint64_t and write them (adr x10,_sweet_pace_sched; str w9,[x10] in sysctl_sweet_pace_trace). Any write of kern.sweet_pace_trace, even 0, therefore stores into read-only kernel text and panics; that is why fpsbench v4 (perf L4) panicked. The pace stubs also had wrong parameters (sweet_pace_wake_read(out[8]) memset 64 bytes over the caller's 3 locals). The real definitions had never been ported from ios-redfin sched_prim.c 5183-5285. To check a stub, run 'llvm-nm -m' on the kernel: a name declared as a variable must show (__DATA,...), not (__TEXT_EXEC,__text) weak external. A regex pass over the 108 function stubs found no other name declared extern as a variable elsewhere.
Evidence: llvm-nm -m / llvm-objdump of builds/xnu/main-f0d1755bc6 kernel (_sweet_pace_sched fffffe0007702480 __TEXT_EXEC weak; str w9,[x10] at sysctl_sweet_pace_trace+0xe0); task/GPU-09 8d42d1c build task_GPU-09-8d42d1c357: _sweet_pace_sched/_sweet_pace_tick_abs now __DATA,__common

### L3 · 2026-12-17 18:40 · KRN-05/gemini · r27-93 (F3F52735) · observed
When tools/agent/localbuild/bin/xnu-clang-ccache strips -MJ <file>.o.json so ccache can cache xnu-12377 compiles (build L1), MakeInc.kernel:245 still runs sed over every <file>.o.json in *.filelist to build compile_commands.json and fails on any newly added translation unit unless the wrapper creates a stub .o.json on rc=0.
Evidence: builds/xnu/task_KRN-05-83b5daba0c/tail.txt (sed: can't read sweet_{task_helpers,emulate,vproxy}.o.json) vs builds/xnu/task_KRN-05-31bb8ca54b (result ok in 9 s); task/KRN-05 31bb8ca

### L4 · 2026-12-23 07:58 · GPU-32/claude · r27-gpu32-3 (AF98B793) · observed
Incremental xnu builds ignore a change of config/MASTER.arm64.sweet.MacOSX: the build reports ok but links objects compiled with the old options, or a mix that fails at link. A config change needs a clean build (XNU_CLEAN=1 in the systemd user environment before pa27 build, unset after).
Evidence: GPU-32: first lean build still called recount_enter_user; clean build dropped it and shrank the kernel 22.7 -> 20.5 MB

### L5 · 2026-12-26 16:47 · SYS-10/antigravity · r27-sys10-1 (5BE4EE67) · observed
xnu/src/bsd/sweet_hfs (options SWEET_HFS, 78 files) is unused on iOS 27.3 APFS roots and can be omitted cleanly via XNU_CLEAN=1 (build L4); removing it shrinks kernel.development.sweet.gz from 7.2 MB to 7.0 MB and brings bsd/conf/files from 128 down to 88 modified lines under xnu-diff-audit.py.
Evidence: task/SYS-10 62dc04f9; builds/xnu/task_SYS-10-3a8bcb725c booted verified as r27-sys10-1 (5BE4EE67, APFS root, panic 0, CRASH 0)

### L6 · 2026-12-26 17:00 · SYS-10/antigravity · r27-sys10-2 (CBA65576) · observed
options CONFIG_NAMI_BRINGUP_DEBUG (enabled in BSD_DEV/BSD_DEBUG, off in BSD_RELEASE) gates the bring-up debug servers sweet_files.c, sweet_poke.c, and sweet_pmem.c; sweet_mem.c must stay standard because it provides live GPU/IOSurface coherency switches (kern.sweet_surf_coh, sweet_ui90_on), not debug tools. Also pexpert/pexpert/arm64/nami_board_gen.h wraps C-only string and ULL macros in #ifndef ASSEMBLER because SWEET.h is included from assembly.
Evidence: task/SYS-10 4c55fdf5; XNU_CLEAN=1 build builds/xnu/task_SYS-10-4c55fdf5d1 ok in 145s; xnu-diff-audit.py --check PASS

### L7 · 2026-12-26 17:14 · SYS-10/antigravity · r27-sys10-3 (AE0905D9) · observed
MACHINE_CONFIG=NAMI (MASTER.arm64.nami.MacOSX, pexpert/arm64/NAMI.h, output kernel.<cfg>.nami) defines -DARM64_BOARD_CONFIG_NAMI -DARM64_BOARD_CONFIG_SWEET -DCONFIG_NAMI=1 in makedefs/MakeInc.def; libkern/conf/Makefile.template also checks CURRENT_MACHINE_CONFIG for BearSSL include paths. Custom XNU drivers now live under bsd/dev/nami/{core,qcom,periph}/, osfmk/platform/nami/, and iokit/Kernel/arm/nami/ with shared -I paths in {bsd,iokit,osfmk}/conf/Makefile.template.
Evidence: task/SYS-10 aa309d04..e7d1af8f; builds/xnu/task_SYS-10-e7d1af8f27/kernel.development.nami.gz (ISA check ok) booted verified as r27-sys10-3 (AE0905D9, panic 0, CRASH 0, minimal 8-flag cmdline); xnu-diff-audit.py --check PASS
