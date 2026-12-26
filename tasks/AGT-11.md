# AGT-11: Close agent guardrail holes (MCP fs/cwd, git --config-env, secret-scan --staged) and fix train bisect, state comments, pa27 guards, and validators

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/AGT-11` (worktree `~/wt27/AGT-11`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (closes Critical/High guardrail bypasses in `redfin27-mcp`, `agent-bash-guard.py`, and `secret-scan.py`, plus fixes `train.py` bisect leaving crashed/evicted images booted, `state.py` editing `#` comments, `pa27` dual-boot/quoting/trap bugs, retired `flame-files.py` callers, validator blind spots, and stale `docs/devices/redfin.md`) / 2/5 |
| Phone use | none (host-only: guardrails, MCP server, `pa27` scripts, validators, generated docs) |
| Owner needed | yes (applying `AGT-11-guardrails.patch` touches `tools/hooks/agent-bash-guard.py` and `tools/agent/secret-scan.py`, which require `REDFIN_GUARD_EDIT=1` or owner review) |
| Depends on | nothing |
| Related | AGT-04, AGT-08, INS-02 |
| Learnings | `tooling`, `state` |
| Visual check | no |
| Kernel changes | none |

## Problem

Host audit of `tools/mcp/`, `tools/hooks/`, `tools/agent/`, and `docs/` on `main` (`dfd12d0`) found security guardrail bypasses and tooling bugs:

1. **Critical — `redfin27-mcp` `fs_write`/`fs_edit`/`fs_manage` bypass guardrail-file & protected-dir checks (`tools/mcp/server.py`):** only `_check_writable_root()` ran; `_bash_guard().check_edit()` and protected-directory guards were never called, allowing remote MCP agents to overwrite hooks/settings/`secret-scan.py` or recursively delete `.git`, `$PF/{logs,state}`, or another worktree.
2. **High — `redfin27-mcp` `_check_safe_shell()` omits `cwd_path` (`tools/mcp/server.py`):** calls `_bash_guard().check(command)` without `str(cwd_path)`, letting relative recursive deletes (`run_shell(root='pf', command='rm -rf logs')`) bypass `_protected()`.
3. **High — `agent-bash-guard.py` bypasses (`tools/hooks/agent-bash-guard.py`):** misses `git --config-env=core.hooksPath=VAR` (and `--config-env core.hooksPath=VAR`) and alternate iOS 16 `pa` paths (`~/ios-redfin/tools/agent/pa`, `../ios-redfin/tools/agent/pa`, `./bin/pa`, `bin/pa`).
4. **High — `secret-scan.py --staged` scans working-tree files instead of staged index blobs (`tools/agent/secret-scan.py`):** misses secrets staged via `git add -p` or cleaned from the working tree, silently truncates files >2 MB, skips all NUL-containing binaries, and omits `.ipsw`, `.dmg`, `.aea`, `dyld_shared_cache*`, `kernelcache*`, and `MobileGestalt` caches from `FORBIDDEN_PATH_RE`.
5. **High — `train.py` bisect can leave phone on evicted/crashed image while returning `ok=True` (`tools/agent/train.py`, `tooling L9`):** after `first_half` succeeds and `second_half` runs (pairwise conflict or crash), `run_train_with_bisect()` returns `ok=True, booted=first_half` without re-booting `surviving` when `len(surviving) == 1` or budget is exhausted.
6. **Medium — `state.py`, `pa`, retired `flame-files.py`, validators, and docs drift:**
   - `tools/agent/state.py` `load_flag_with_temps()` edits `#`-commented lines (`state L6`).
   - `tools/agent/pa` `pa27_require_ios27` omits `awake`, `trace`, `session`, `fpsbench`, `handtrace`; `pa_oslog` passes `$proc` unquoted over SSH (`tooling L60`); `pa_framecap` traps only `RETURN` (leaking `/var/tmp/hm-framecap-go` and `gpuperf` on `SIGINT`/`SIGTERM`); key usage typo (`1 vol-` vs `2 vol-`).
   - Retired `tools/flame-files.py` still called unconditionally in `redfin-fpsbench.sh`, `klog-tail.py`, `klog-r9.py`, and `exp-run.py` (`tooling L3`).
   - `tools/hooks/agent-check.py` excludes `installer/`; `tools/validate-repo.py` skips `tools/{agent,hooks,mcp}/` and `installer/`; `tools/mcp/server.py` advertises removed doc keys `'tools'`, `'boot'`, `'build'`; `docs/devices/redfin.md` is stale vs `devices/redfin/device.conf` (`touchid`).

## Goal

Close every verified guardrail bypass, fix `train.py`/`state.py`/`pa`/retired `flame-files.py` bugs, extend `agent-check.py` and `validate-repo.py` to cover all `tools/` subdirs and `installer/`, and regenerate `docs/devices/redfin.md`.

## Steps

1. Apply staged guardrail patch `AGT-11-guardrails.patch` (under owner review / `REDFIN_GUARD_EDIT=1`):
   - `tools/hooks/agent-bash-guard.py`: block `--config-env=core.hooksPath=...` / `--config-env core.hooksPath=...` and alternate iOS 16 `pa` paths + add `--test` cases.
   - `tools/agent/secret-scan.py`: scan staged index blobs via `git show :path`, remove 2 MB truncation (stream >16 MiB files), scan printable strings in NUL-containing binaries, add Apple artifacts to `FORBIDDEN_PATH_RE`, and add `tools/agent/test_secret_scan.py`.
2. Apply staged tooling patch `AGT-11-tooling.patch`:
   - `tools/mcp/server.py`: enforce `_check_safe_edit()` and `_check_safe_manage_dir()` in `fs_write`/`fs_edit`/`fs_manage`, pass `str(cwd_path)` in `_check_safe_shell()`, and update doc key lists to match `config.DOCS_MAP`.
   - `tools/agent/train.py`: track last booted subset/status, reserve 1 bisect boot when `surviving` is non-empty, and re-boot `surviving` before returning `ok=True`.
   - `tools/agent/state.py`: skip `#` comment lines and inline `#` comments in `load_flag_with_temps()`.
   - `tools/agent/pa`: add `awake`/`trace`/`session`/`fpsbench`/`handtrace` to `pa27_require_ios27`, POSIX-quote `$proc` in `pa_oslog`, trap `RETURN`/`EXIT`/`INT`/`TERM` in `pa_framecap` while preserving `cap_done`, and fix key usage (`2 vol-`).
   - `tools/agent/{redfin-fpsbench.sh,klog-tail.py,klog-r9.py,exp-run.py}`: prefer SSH `/var/local/bin/pmem-dump` and guard legacy `tools/flame-files.py` behind existence checks.
   - `tools/hooks/agent-check.py` & `tools/validate-repo.py`: cover `tools/{agent,hooks,mcp}/` and `installer/` (syntax + `pytest installer/tests`).
   - Regenerate `docs/devices/redfin.md` via `python3 -I tools/docs-gen.py redfin`.
   - Add `tools/agent/test_agt11_tooling.py`.
3. Run the full host test and validator suite:
   - `python3 tools/hooks/agent-bash-guard.py --test`
   - `pytest tools/agent/test_*.py tools/test_soc_args.py tools/pacstrip/test_pacstrip.py`
   - `python3 tools/hooks/agent-check.py --test`
   - `python3 tools/validate-repo.py`
   - `python3 -I tools/docs-gen.py redfin --check`
   - `python3 tools/agent/secret-scan.py`

## Done when

- Both patches apply cleanly to `main`, all host test suites and validators pass with 0 failures, and `secret-scan.py` reports 0 findings.
- Owner reviews and approves the guardrail-file edits (`tools/hooks/agent-bash-guard.py`, `tools/agent/secret-scan.py`) before merging to `main`.

## Stop and report if

- Any new guardrail pattern causes a false positive on a legitimate `pa27` or repo workflow command.
- Any tracked file in `main` fails the expanded `secret-scan.py` or `validate-repo.py` checks.

## Result log
- 2026-12-26 staged (host-only, no phone access): prepared isolated patches `AGT-11-guardrails.patch` and `AGT-11-tooling.patch` against `main` (`dfd12d0`) in `~/redfin27-work/staged-2026-12-26/patches/`. Host-verified: `agent-bash-guard.py --test` 277/277, `pytest tools/agent/test_*.py` 47/47 (guardrails) and 61/61 (tooling + soc_args + pacstrip), `agent-check.py --test` ok, `validate-repo.py` 132 py + 47 sh OK, `docs-gen.py redfin --check` up to date, `secret-scan.py` 0 findings.
- 2026-12-26 12:27 AGT-11/antigravity [r27-staged-1 (F6541C6D)]: landed AGT-11-tooling on main (e6d3786, host-only): redfin27-mcp fs_write/fs_edit/fs_manage + run_shell cwd guards, train.py bisect reboot fix, state.py comment skip, pa27 OS guard/oslog quoting/framecap traps + exit-code preservation, retired flame-files.py fallbacks, agent-check + validate-repo coverage (61/61 pytest, agent-check ok, validate-repo 135 py + 47 sh OK). Remaining: apply staged AGT-11-guardrails.patch (agent-bash-guard.py + secret-scan.py) with owner REDFIN_GUARD_EDIT=1.
