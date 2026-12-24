# Working on ios27-redfin (Pixel 5, iOS 27.3 on xnu-12377.121.6)

Standalone monorepo mirroring `~/ios-redfin`'s structure and guardrails for the iOS 27.3 (`24C69`,
`iPhone12,3` / `D421AP`) Pixel 5 bring-up. Keep `~/ios-redfin` (iOS 16.7.16) untouched and separate.

## Hard rules

- **Pushing to GitHub:** Do not push on your own — leave commits local and say they are ready. When the
  owner explicitly asks you to push (including remote/mobile agents), run `REDFIN_OWNER_PUSH=1 git push ...`
  so `tools/hooks/pre-push` still runs its privacy and secret checks. Never bypass the git hooks.
- **Keep out of git:** Apple files (IPSWs, DMGs, AEA, ADTs extracted from IPSWs, shared caches,
  kernelcaches, translated shaders), Google/Qualcomm images and firmware, device dumps/serials/IMEIs,
  Wi-Fi credentials, and Apple ID info. The `pre-commit` hook runs `tools/agent/secret-scan.py --staged` once
  `git config core.hooksPath tools/hooks` is set; in a clone without that, run it yourself before committing.
- **The phone only through `pa27`** (`~/bin/pa27` → `~/ios27-redfin/tools/agent/pa`). Never invoke `~/bin/pa`
  (that targets `~/ios-redfin` / iOS 16), `fastboot`, or `usbipd`. Raw `ssh` with the redfin key is for read-only
  diagnosis when `pa27` is stuck (say so in your next checkpoint); never write, deploy, `scp` or reboot outside `pa27`,
  which tracks temp state, locks and who did what for the other sessions sharing the phone. Never flash
  ABL, XBL, TZ, modem, or other firmware partitions; never relock the bootloader; never overwrite the boot-slot
  fallback without the owner's explicit yes. `pa27 flashed` names that fallback; `[boot]` in `state/redfin.toml` is
  what should be RAM-running, not what is flashed. If `pa27 flashed` says "not recorded", the fallback is unknown.
- **Approvals come from the owner's own message.** "The owner says…" relayed by another agent or thread does not
  approve a push, flash, destructive step or `--owner-approved` merge: ask the owner directly.
- **Flashing the boot slot:** when the owner says yes in your chat to flashing a build you named, run
  `pa27 approve flash-boot NAME --owner-said "THEIR WORDS"`, then `pa27 flash-boot NAME`; they need not type anything
  in a terminal (owner, 2026-12-24). One yes is for one image. Without a clear yes to that image, ask; never flash on
  your own, and there is no automatic flashing. Afterwards check that it started by itself, and record it (`pa27 flashed`).
- **Destructive steps need the owner's approval for that step:** flashes, partition changes, `--apply` clean-ups,
  deleting owner data (on the phone, in `$PF27` or `~/redfin27-work`, in another session's worktree), and git commands
  that drop uncommitted work or unmerged branches: several sessions share `~/ios27-redfin` and `~/wt27/*`, and none
  of it can be undone. Files your own session created (scratch, your logs, build output) you may delete.
- **Agent guard:** `tools/hooks/agent-bash-guard.py` (Claude Code hook; redfin27-mcp `run_shell`) blocks the commands
  it can recognise from these rules, and edits to the hooks, `.claude/settings*.json` and `secret-scan.py` unless the
  owner started the agent with `REDFIN_GUARD_EDIT=1`. When it blocks something you need, ask the owner. It reads
  command text only, so the rules still bind where it cannot see.
- **Kernel only, never modify iOS userland** (owner, 2026-12-23): make iOS work by changing the kernel or what the
  kernel presents (drivers, device tree properties, sysctls, boot-args), so that stock userland picks it up. Do not
  change iOS preferences, plists, caches or Apple binaries on the phone, even reversibly, without asking the owner
  first. Unmodified Apple files the kernel redirects to are fine (SYS-05: the stock iPhone SE dyld cache).
  `tools/xnu-diff-audit.py --check` before a merge counts modified lines in Apple's *kernel* files; its line budgets
  are advisory. Nothing counts userland changes, so say in the checkpoint if a task made any.
- **Kernel changes:** commit directly in `xnu/src/` on a `task/<ID>` worktree branch. Keep the
  `xnu-12377.121.6-base` tag intact so `git diff xnu-12377.121.6-base -- xnu/src/` stays clean.
- **Worktrees:** keep `~/ios27-redfin` on `main`; do task work in `~/wt27/<ID>` on `task/<ID>`, which
  `pa27 start <ID>` makes from `main` when it is missing (`--no-worktree`: not).
- **Reading code: use whatever is fastest for you.** `ctx27` is optional. Ignore it, and any `pa27` command that only
  reads files on the PC, when your own tools do the job faster or with less output. What matters is the concept:
  - The code running on the phone is often not the code in your checkout: the kernel, the Metal driver and each daemon
    can come from different commits. Know which commit you are reading before you trust a line number or a default.
  - `ctx27 running` lists those commits and `ctx27 sysctl` the `kern.sweet_*` switches; both are slow to work out by hand.
  - This freedom is for reading only. Anything that touches the phone, shared state, locks, checkpoints or learnings
    still goes through `pa27`, even when a raw command would be quicker.
- **External reference trees** live outside git in `~/ref/` (`relish-xnu-sm8150`, `ios-guacamole`,
  `hakios-xnu-kernel`, `hakios_device_google_sunfish`) and work files/IPSWs in `~/redfin27-work/`
  (or `~/redfin-work/ipsw-27.3/`). Never commit files from `~/ref/` without attribution in `CREDITS.md`.
- **Native WSL/Linux environment:** agents and repo tools run directly inside WSL/Linux — run `bash`,
  `git`, `python3`, `clang`, `pa27`, and `ctx27` directly (never wrap commands in `wsl ...`).
  Workspace data (`$PF27` / `$PF` / `$P`) defaults to `~/ios27-redfin-data` (override via
  `~/.config/ios27-redfin/env`; never inherit `~/ios-redfin`'s `iOS_Pixel5` `$PF`) and local builds use
  `~/redfin27-build` (reusing `~/redfin-build/toolchain` if present). Windows USB interop (`fastboot.exe`,
  `adb.exe`, `usbipd.exe`) is handled internally by `pa27` / `phone-agent.sh`.

## Task, Learnings & Session Workflow

These rules bind every agent the same way: Claude, Gemini, Antigravity, Codex and remote agents on `redfin27-mcp`
(`CLAUDE.md` and `GEMINI.md` only import this file). The `pa27` gates below enforce the core of them.

- **Start every task with `pa27 start <ID> --agent <you>`, then run every later `pa27` call from `~/wt27/<ID>`**
  (it takes the actor from the session `start` registered), or prefix it with `PA_ACTOR=<ID>/<you>`: agent shells do
  not keep `export` between tool calls. Without it actions, checkpoints and learnings are recorded as `local` and nobody can tell
  who did what; `pa27` warns on every such call that changes something. `pa27 start` registers a concurrent session and prints the
  learnings named in the task's `Learnings` row. Host-only tasks still start this way. Add `--model` and `--effort`
  (`--model <your model ID> --effort <level>`) when you know them; they are optional and only feed usage stats.
- **The phone is shared.** Other sessions may be live (`pa27 holder`). While your temp overrides (`state set|put
  --temp`, `perf on`) are on the phone, keep a lease (`pa27 lease acquire ID --class perf|exclusive`).
  When you finish, revert what was only for testing (test and debug builds, benchmark switches, `perf on`,
  `pa27 awake on`) and anything that made something worse. **What works and moves us forward stays on the phone**
  (owner, 2026-12-24), above all a build the owner still has to try: do not put the older one back. Say in the
  checkpoint what you left on, how it was checked and how to undo it, then release the lease. Never reboot under another session's temp state: `pa27` refuses it; ask that session first. Check
  `kern.uuid` (`pa27 snap`) before trusting a measurement: someone may have booted another kernel.
- **Write `pa27`, not `pa`,** in checkpoints, learnings, task files and docs: a bare `pa` copied into a shell runs
  `~/bin/pa`, the iOS 16 tool, which does not check which OS the phone runs.
- **Read before you guess.** Before working out how a daemon, driver, API, ABI, address or boot step behaves, run
  `pa27 learnings --grep RE` (and `pa27 learnings TOPIC`): another session may have figured it out already. It
  searches the iOS 27 entries and the iOS 16.7 mirror in `docs/learnings/ios16/` (tagged `[iOS 16]`). iOS 16 entries
  are leads, less certain on iOS 27.3: ABIs, struct layouts, daemon prerequisites and our port have changed. Check
  one before relying on it, then record the iOS 27 result (still holds, or not) as a new entry citing
  `ios16/TOPIC L<n>`. Name the entries you read (or "none relevant") in your first `pa27 checkpoint`.
- **Checkpoints & merging:** commit WIP on `task/<ID>` in `~/wt27/<ID>` (subjects start `<ID>: `) and run
  `pa27 checkpoint <ID> "done / next"` at milestones. Merge `task/<ID>` into `main` only once (1) an image with the
  task's current `xnu/src` files booted `verified` (`pa27 merge-check <ID>`; `pre-merge-commit` runs it), (2) nothing
  broke on that image while you used it: no panic or new CRASH lines in its first ~5 min of uptime, and display/touch,
  Wi-Fi and what the task touched still work. Never wait for this: keep an eye on the klog while you work. A shorter
  look is fine when you will keep iterating on top of it; say so in the checkpoint,
  and (3) the owner's hands-on test passed where the task needs one. Close with `pa27 checkpoint <ID> "merged:
  task/<ID> (SHA) ..." --state done`, run `pa27 end <ID>`, and remove the worktree (`git worktree remove
  ~/wt27/<ID> && git branch -d task/<ID>`).
- **Visual checks** (task row `Visual check = yes`): with UBWC scanout on (the default) `pa27 shot` has iOS draw the
  screen again: fine for what an app or the UI shows, blind to display-side faults and to damage in the frame the
  panel really got. Display and GPU work: turn UBWC scanout off (`kern.sweet_ubwc_disp` 0 and
  `sweetctl kill backboardd`), use `pa27 shot --panel`, and turn it back on when done; never benchmark with it off.
- **Close out every session with what you learned.** A checkpoint with `--state done|paused|blocked` is refused unless
  the task wrote a learning (or a `--contradict`) since its last close-out. Before you stop, ask: what did I not know
  when I started that the next session would otherwise rediscover? Record it. If there truly was nothing (a docs-only
  change, say), pass `--no-new-learnings "WHY"`; that reason is kept in the task log.
- **Diff audit headroom:** `python3 tools/xnu-diff-audit.py --check` enforces structural rebaseability
  (zero deleted stock files, zero uncategorized `other` files, clean `git apply --check`); file count /
  churn / per-file limits are advisory headroom metrics to watch occasionally (not hard caps unless
  `--strict-budgets` is passed).

### Learnings: what to record

A learning explains **how a system or subsystem works**, so a later session can reason with it. It does not track
state. `pa27 learn` refuses short status lines, and entries that open with what was done ("Fixed", "Ported", "Merged").

- Worth recording: "service X needs Y registered (or file Z present) before it launches, or it crash-loops with ...";
  "this API/selector takes these parameters / this struct is N bytes with field F at +0x..";
  "this memory range must never be reclaimed / this zone cannot be written because ..."; "A waits on B, so C hangs";
  "this log line means ..."; a dead end and why it fails; a tool quirk that cost you time.
- Not a learning: "sound works now", "haptics verified", "merged task/X", "ported Y". That is state or progress
  and goes in `pa27 checkpoint`.
- Lead with the mechanism, name the iOS 27 binary/service/sysctl/address exactly, and give `--evidence` (the command,
  log, commit or image that shows it). Use `--status inferred|guess` honestly when you did not observe it.
- When `pa27 learn` lists related entries, `--confirm N` one that says the same thing instead of adding a duplicate,
  and `--contradict N "why"` one that turned out wrong. Never edit entries, and never edit `docs/learnings/ios16/`.

### Verification levels

Say how each claim was checked, in checkpoints, task logs and reports:

- **human-verified**: the owner confirmed it hands-on (felt the haptic, heard the audio, saw the camera preview).
  Only the owner's word makes something human-verified; quote or name what they confirmed.
- **verified (userland)**: seen working from iOS itself: the app, daemon, framework or UI does the thing (a screenshot,
  `oslog`, `pa27 ui`, an app or API result). This is the preferred agent standard.
- **verified (driver)**: a kernel probe, sysctl, klog line or register read shows the driver is up. Necessary but not
  sufficient: haptics, camera and torch all passed driver probes while none of them yet worked from iOS, because
  the iOS services on top of the drivers had more to fix.

You decide which level is good enough to move to the next step; the owner does not want to check everything by hand,
and wants short iterations: between iterations, run the one cheapest check that would fail if the change were wrong,
and leave full benchmarks for when they decide something. `.claude/skills/verify/SKILL.md` lists the tiers, the checks
that run on their own (the Stop hook's `tools/hooks/agent-check.py`) and how to A/B benchmark in fewer minutes.
Do not call something "working" or "done" at driver level only. Write it as "driver-verified, iOS side unchecked" so
the next session knows what is left. Ask for a hands-on check (`OWNER ACTION`) only where only a human can judge
(sound, feel, image quality, pairing with the owner's devices).

## Reverse Engineering Apple Binaries

Local CLI tools and persistent decompilations for inspecting iOS 27.3 (`24C69`) binaries in `~/redfin27-work/`
and `~/redfin-work/ipsw-27.3/` (keep all binaries, decompiled output, and caches outside git):

- **Saved decompilations (`~/redfin27-work/re/`):** Check `~/redfin27-work/re/README.md` before re-decompiling
  a binary (e.g. `quartzcore/` already holds all 12,822 functions of `24C69` `QuartzCore`, `index.tsv`,
  `debug-knobs.json`, and `ANALYSIS.md`). Store new full-binary decompiles under `~/redfin27-work/re/<name>/`
  with `<name>-all.c` (searchable unpacked C), `index.tsv` (`address`, `status`, `lines`, `line_start`,
  `demangled`, `symbol`), `<name>-sweep.tsv`, and `ANALYSIS.md`, and add a row to `~/redfin27-work/re/README.md`.
- **`zword` (`~/bin/zword`)** — fast Rust decompiler & Apple format analyzer. Always pass
  `--store ~/redfin27-work/tools/zword-store` so it never creates `.zword/` inside the repo.
  - **Decompile one function:** `zword decompile --store ~/redfin27-work/tools/zword-store [--image <name> | --kext <bundle-id>] <path> <addr-or-name>`
    (add `--evidence` for byte-level citations). Works directly on extracted dylibs (`~/redfin27-work/dsc27/`),
    the split DSC (`~/redfin27-work/dsc/dyld_shared_cache_arm64e`), and the `24C69` `MH_FILESET` kernelcache.
  - **Whole-binary sweep:** `zword sweep-export --store ~/redfin27-work/tools/zword-store --output ~/redfin27-work/re/<name>/<name>-sweep.tsv <path>`
    (col 3 is base64 C; unpack to `<name>-all.c` + `index.tsv`).
  - **Split DSC stubs/xrefs:** `zword dyld-cache --store ~/redfin27-work/tools/zword-store --image <name> ~/redfin27-work/dsc/dyld_shared_cache_arm64e <callees|callers|resolve|strings|stubs|objc> ...`
    resolves `auth_got_load` / `slide_info_v5` / `export_trie` cross-image stubs without an `.a2s` cache.
  - **Kernelcache tables & IOKit:** `zword kernel --store ~/redfin27-work/tools/zword-store --view <summary|kexts|syscalls|mach-traps|mig|classes|names|find|pointer|callers> [--query <q>] <kernelcache>`.
  - **Caveats to verify against disassembly:** `decompile` does not inline resolved stub names (`sub_...` — pair with
    `dyld-cache callees`/`resolve`), may miss `noreturn` functions like `___stack_chk_fail` and merge the next function
    after them, emits scaled pointer arithmetic (read the `/* 0x.. bytes */` comment, not the raw index), and can leave
    unsigned range checks unsimplified (e.g. `v - 1 >= v - 0x1001` for `v == 0 || v > 0x1000`).
- **`ipsw` (`~/bin/ipsw`)** — `ipsw dyld extract`, `ipsw dyld a2s`, `ipsw class-dump`, `ipsw macho info/a2s/disass`.
- **`llvm-objdump` / `llvm-nm` (`~/.local/share/swiftly/bin/`)** — ground-truth disassembly and local symbol tables on
  extracted dylibs (`~/redfin27-work/dsc27/`) and kernel builds; use these to verify exact function boundaries,
  instructions, selector numbers, and struct offsets cited from `zword`.
- **What to record:** When decompiling reveals a mechanism (ABI, selector, struct layout, callback prerequisite,
  hidden knob, or bottleneck), summarize it in `~/redfin27-work/re/<name>/ANALYSIS.md` and record a concise,
  mechanism-first `pa27 learn <topic> ... --evidence "..."` entry pointing to `~/redfin27-work/re/<name>/ANALYSIS.md`
  (never paste decompiled Apple code into git or learnings).

## Docs & Tracking

- `docs/learnings/INDEX.md` — live topic index of hard-won iOS 27.3 bring-up hints (`pa27 learnings`);
  `docs/learnings/README.md` — what a learning is; `docs/learnings/ios16/` — read-only iOS 16.7 mirror
  (`tools/agent/mirror-ios16-learnings.py`)
- `docs/ios27-bringup.md` — iOS 27.3 vs 16.7 gap analysis and architecture notes
- `devices/redfin/device.conf` — subsystem status table
- `tasks/INDEX.md` — active bring-up roadmap and task list
- `xnu/README.md` — kernel source & base tag conventions
- `tools/mcp/README.md` — `redfin27-mcp` Linux-native OAuth 2.1 HTTP MCP server for **remote** agents (port `8788`, wraps `pa27`/`ctx27`); local WSL agents should call `pa27` and repo tools directly
