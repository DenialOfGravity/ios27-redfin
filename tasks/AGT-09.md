# AGT-09: Fix pa27 snap and ctx27 rough edges, deprecate unused ctx27 commands

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/AGT-09` (worktree `~/wt27/AGT-09`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | light (snap; `mon install`) |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | `tooling` |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | none |

## Problem

1. `pa27 snap --short` printed `None` for uptime, temperature, CPU and crashes: the sweetmon collector was refused by the
   phone (`bad token`), because the workspace was recreated on 2026-12-23 and `mon_start` made a new `agent/sweetmon.key`.
2. `ctx27 refs`/`grep` counted a file once per default ref (3 hits shown as 9), `find` took 4-5 s, the first `sysctl` 11-28 s,
   and `show`/`outline` refused the `run:PATH` form that ctx itself prints.
3. `ctx27 patches|patch|notes|fetch` came from the iOS 16 tree and find nothing here.
4. `test_hk05.py` and `test_agt03.py` set `PF` but not `PF27`; with `PF27` in `~/.config/ios27-redfin/env` they wrote fake
   sessions, boots and overrides into the real workspace and queued a USB `attach`.

## Goal

Fix 1, 2 and 4; deprecate 3 but keep it working, because remote MCP clients may call it.

## Done when

`tools/agent/test_agt09.py` and the other host tests pass without changing the real workspace, and `pa27 snap --short`
shows live values from the phone.

## Result log

