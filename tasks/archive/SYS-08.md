# SYS-08: Cut keyboard and touch sound/haptic latency (ADSP queue, amp wake/fade-in, SE9 I2C, CLPC audio/InputUI placement)

| | |
|---|---|
| State | done |
| Owner | SYS-08/antigravity |
| Branch | `task/SYS-08` (worktree `~/wt27/SYS-08`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task SYS-08` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/SYS-08` in `xnu/src` |

## Problem

(what is wrong or missing, with the evidence)

## Goal

## Steps

1. 

## Done when

(say how each item is checked: human-verified = the owner confirmed it; verified (userland) = seen working from iOS;
verified (driver) = probe/sysctl/klog only. AGENTS.md "Verification levels")

## Stop and report if

## Result log
- 2026-12-26 13:08 SYS-08/antigravity [r27-staged-1 (F6541C6D)]: read learnings (audio L1, hid L1, display L24/L28, ios16/audio L1/L2/L4); diagnosed 160 ms ADSP queue + 682 ms idle_pause silence backlog + 98 ms cold amp wake/fade-in + 100 kHz shared SE9 I2C; committed initial kernel fixes on task/SYS-08; next: build and RAM-boot
- 2026-12-26 13:16 SYS-08/antigravity [r27-sys08-2 (651B7BE2)]: r27-sys08-2 (task/SYS-08 54537be) RAM-booted verified (panic 0, CRASH 0, merge-check ok) and left running for owner hands-on keyboard feel/sound/haptic check; driver+userland verified: 256x3 (16 ms) ADSP periods 0 underflows/0 short reads under 91-100% CPU, idle_pause silence backlog eliminated, Speaker::startIO pre-warm + CS35L41 HW soft-ramp cut amp ON 99->14 ms and OFF 29->9 ms, SE9 400 kHz + direct DRV2624 writes cut haptic drive 2-><0.5 ms, CLPC uitypes=0x9e places audiomxd Audio IO workgroups on P; undo: boot r27-staged-1 or revert via kern.sweet_snd_frames/periods/fade_ms/quiet_ms, kern.sweet_se9_khz, kern.sweet_clpc_uitypes
- 2026-12-26 13:37 SYS-08/antigravity [r27-sys08-3 (68E46860)]: done: committed 8db1ff7 on task/SYS-08 (SweetCLPC CLPC_M_SB/CLPC_M_FG_APP P-placement for SpringBoard/foreground apps + backboardd:CA_DISABLE_THROTTLE=1 in state/redfin.toml), deployed /var/local/hmetal/env (sha a792c9f2caa88c12), RAM-booted r27-sys08-3 (68E46860, panic 0, CRASH 0, merge-check ok). Verified (userland): backboardd applied CA_DISABLE_THROTTLE=1 (CASetDebugOption 216 -> 1, readback 1). Verified (driver): tg 10 SpringBoard marks 0x500000000 (on P from boot with ca-cl 0), WI2..WI6 audio workgroups marks 0x100000002, sound 256x3 (1974 periods, 0 underflows, 14 ms amp wake), SE9 400 kHz. Left on phone for owner hands-on Spotlight/keyboard test: r27-sys08-3 + temp override file:/var/local/hmetal/env (undo env via pa27 state revert /var/local/hmetal/env; undo kernel by rebooting prior image). next: await owner hands-on confirmation on Spotlight/keyboard before merging task/SYS-08 into main.
- 2026-12-26 14:15 SYS-08/antigravity [r27-sys08-4 (BA6E907C)]: done: committed befa29e4 on task/SYS-08 (CLPC_M_COMPILER promoting MTLCompilerService coalitions onto P, overriding THREAD_GROUP_FLAGS_EFFICIENT), RAM-booted r27-sys08-4 (panic 0, CRASH 0, merge-check ok). Verified (driver): tg 10 SpringBoard marks 0xd00000000, tg 47 backboardd marks 0x900040000, tg 283 iconservicesagent flags 0x1 marks 0x900000000, WI2..WI6 audio marks 0x100000002, sound 256x3, SE9 400 kHz. Verified (userland): backboardd CA_DISABLE_THROTTLE=1 (CASetDebugOption 216 -> 1). Left on phone: r27-sys08-4 + temp override file:/var/local/hmetal/env (undo env via pa27 state revert /var/local/hmetal/env). Diagnosed remaining cold-popup stall in Spotlight/Messages as QuartzCore newFunctionWithName:constantValues:error: -> MTLCompilerService AIR specialization (~40-92 ms each even on P; HakiosMetal cache-seed already has the stages) — belongs in a dedicated HakiosMetal/GPU task. next: ask owner whether to merge SYS-08 now or also tackle HakiosMetal function-constant caching.
- 2026-12-26 14:19 SYS-08/antigravity [r27-sys08-4 (BA6E907C)]: merged: task/SYS-08 (1da78165) into main. Human-verified (r27-sys08-2): owner confirmed 'the click and haptic felt good. we keep those' and (r27-sys08-3) 'search didn't hitch'. Driver/userland verified on r27-sys08-4 (BA6E907C, >5 min clean uptime, panic 0, CRASH 0, merge-check ok): 256x3 (16 ms) ADSP audio queue + Speaker::startIO pre-warm + silence-backlog fix + 400 kHz SE9 I2C + DRV2624 fast path + SweetCLPC audio WI/SpringBoard/FG-app/MTLCompilerService P-placement + backboardd:CA_DISABLE_THROTTLE=1 in state/redfin.toml. Left on phone: r27-sys08-4 + /var/local/hmetal/env (now matching state/redfin.toml on main). Userland changes: none (only our HakiosMetal env file).
