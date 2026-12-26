# USR-06: Fix Safari com.apple.WebKit.GPU SIGABRT ('a problem occurred')

| | |
|---|---|
| State | done |
| Owner | USR-06/antigravity |
| Branch | `task/USR-06` (worktree `~/wt27/USR-06`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa learnings` lists them, `pa learnings --task USR-06` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/USR-06` in `xnu/src` |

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
- 2026-12-16 19:09 USR-06/antigravity [r27-80 (7F8B7903)]: read learnings (surface L1, hmetal L2, ios16/metal L5, ios16/display L21, ios16/gpu L26); root-caused Safari WebKit.GPU SIGABRT in CA::CG::IOSurfaceDrawable::copy_cgimage (assert IOSurfaceGetAllocSize >= data_size) to SweetSurface.cpp remapping '&w3r' to 'BGRA' instead of 'w30r'; committed fix on task/USR-06; next: build kernel and boot r27-79
- 2026-12-16 23:57 USR-06/antigravity [rtr-0007 (10A42217)]: merged (7d5afc1): remapped '&w3r'->'w30r' and defaulted sweetsurf10=0 in SweetSurface.cpp; verified (userland) on rtr-0007 (Safari reloads & scrolls dash.cloudflare.com with 0 WebKit.GPU SIGABRTs, PID 771 stable, ReportCrash CPU unchanged)
