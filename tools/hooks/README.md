# tools/hooks

Git hooks for every checkout of this repo. Enable once per clone (worktrees share it):

    git config core.hooksPath tools/hooks

- `commit-msg`: strips `Co-Authored-By:` trailers from commit messages.
- `pre-push` (owner gate, HK-07): pushing is the owner's call. From a terminal it asks to type `yes`; from anything
  without one (agents, GUIs) it refuses unless `REDFIN_OWNER_PUSH=1` is set for that push. Agents set it only when the
  owner asked for that push.
- `pre-commit` (AGT-04): `tools/agent/secret-scan.py --staged` on every commit (secrets, PII, private paths, Qualcomm
  firmware and rmtfs/EFS images); nothing is committed while it reports findings.
- `pre-merge-commit` (+ `pre-commit` for a merge finished after conflicts): `git merge task/<ID>` into main runs
  `tools/agent/track.py merge-check <ID>`, which refuses a task whose `xnu/src` changes never booted `verified` with
  the files as they are now (AGENTS.md "Checkpoints & merging", rule 1). `pa27 checkpoint <ID> "merged: ..." --state done` runs it too.
- `pre-push` also refuses a push that would publish:
  1. `archive/*` tags, `refs/archive/*`, or `priv*` / `scratch/*` branches,
  2. private camera material (`xnu/patches/1257-*`, `sweet_cam_ife.h`, `sweet_icp_ipe.h`, `private/camera/`, and exact blobs under `$PF/private/camera/{kernel,tools,regs}/`),
  3. private FairPlay / AppleID / SweetStore / installd material (`SweetFairPlay*`, `redfin-extract-fairplay.py`, `phone/{appleid,sweetstore,installd}/`, `sweetfpdecrypt.c`, `sweetadhocsign.m`, `sweetipa.m`, `ipainstall*`, `tasks/STR-*.md`, and exact blobs under `$PF/private/store/`),
  4. Apple `launchd.plist` files or staged `state/files/` binaries (by path and exact blob hash against `$PF/state/files/*launchd.plist*`),
  5. secrets or PII detected by `tools/agent/secret-scan.py --range` across the commits being pushed (a new remote branch: from `<remote>/main`, AGT-04).

Private camera work lives in `$PF/private/camera` and private store/FairPlay work lives in `$PF/private/store`; staged phone binaries and `launchd.plist` copies live in `$PF/state/files/`. Configure `$PF` via environment or `~/.config/ios27-redfin/env`.

## Agent hooks (Claude Code, not git hooks)

Both run from `.claude/settings.json`; neither needs `core.hooksPath`.

- `agent-bash-guard.py` (AGT-04, AGT-08; PreToolUse on Bash/Edit/Write/NotebookEdit) blocks what an AGENTS.md hard rule
  forbids and a command's text shows. It reads the command like a shell does (quotes, heredocs, `$(...)`, `bash -c`,
  words in front such as `timeout 60` or `if`), so text inside quotes or for a file is not taken for a command. Blocked:
  `~/bin/pa` or a bare `pa` (the iOS 16 tool); `git --no-verify`, `commit -n`, another `core.hooksPath`; raw `fastboot`
  that writes, erases or (un)locks, `usbipd attach|bind`, `scp`/`rsync` with the phone; git commands that drop
  uncommitted work or unmerged branches (`reset --hard|--merge|--keep`, `checkout` of files or `-f`, `switch -f`,
  `restore` without `--staged`, `clean` without `-n`, `stash drop|clear`, `worktree remove --force`, `branch -D`),
  forced pushes and deletions on GitHub; deleting or moving the `xnu-12377.121.6-base` tag; recursive `rm` or
  `find -delete` in `~/ios27-redfin-data` (except your own `scratch-NAME`), `~/redfin27-work`, `~/wt27`, `~/ios27-redfin`;
  and writes to the guardrail files (`tools/hooks/*`, `.claude/settings*.json`, `tools/agent/secret-scan.py`,
  `.git/hooks/*`) by Edit/Write or by `sed -i`, redirection, `tee`, `cp`/`mv`/`rm`/`ln`/`chmod`, `git checkout`.
  The owner unlocks the guardrail files for one session by starting the agent with `REDFIN_GUARD_EDIT=1` (an `export`
  in an agent shell does not reach the hook). redfin27-mcp's `run_shell` calls its `check()`.
  `python3 tools/hooks/agent-bash-guard.py --test` runs its cases. It reads command text only: a script that runs one
  of these commands is not caught, and a heredoc or quoted text that contains one as a whole command line is (write
  such text with the Edit/Write tools).
- `agent-check.py` (AGT-08): PostToolUse on Edit/Write records which checkout each edited file is in (per session,
  under `$TMPDIR/agent-check-UID/`); Stop runs the host checks for what changed in those checkouts against `main`
  (syntax, the guard and `tools/agent/test_*.py` suites, `xnu-diff-audit.py --check`, `validate-repo.py`; ~6 s, skipped
  for an unchanged tree via `agent-check.ok` in the checkout's git dir). A failure exits 2 and goes back to the agent;
  after 3 tries on an unchanged tree it lets the agent stop and tells it to report the failure. By hand:
  `python3 -I tools/hooks/agent-check.py [DIR] [--all]`; `--test` runs its self-test.
