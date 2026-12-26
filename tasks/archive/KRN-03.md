# KRN-03: Enforce minimal Apple-file XNU diff hygiene and automated rebase audit

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/KRN-03` (worktree `~/wt27/KRN-03`) |
| Priority | tier 1 of 4 |
| Value / complexity | 4/5 (keeps `xnu/src` cleanly rebaseable to future Apple XNU / iOS 28 releases) / 2/5 |
| Phone use | none (desk-only tooling + git diff audit; light boot smoke test only if code is refactored) |
| Owner needed | no |
| Depends on | KRN-01, KRN-02 |
| Related | FS-01, DSP-01, SYS-01 |
| Learnings | `xnu`, `rebase`, `build` |
| Visual check | no |
| Kernel changes | tooling in `tools/` + docs in `xnu/README.md` (optional cleanup commits in `xnu/src` if refactoring inline edits) |

## Problem

On `task/KRN-02`, our delta against stock Apple `xnu-12377.121.6-base` is remarkably clean: only **69 modified Apple files (`+2,173 / -67` lines)**, with 196 added files (`Sweet*`/`sweet_*`, BearSSL, `sweet_libpthread`) cleanly isolated — smaller in Apple-file churn than HakiOS's 7-patch series (~230 KB).

However, `DSP-01`, `GPU-01`, `FS-01`, and `SYS-01` are about to port 30k+ LOC of Pixel 5 drivers from `ios-redfin`. Without explicit guardrails and an automated diff audit, inline edits will creep into stock Apple files and turn `xnu/src/` back into a hard-to-rebase monolithic fork when Apple releases the next XNU (iOS 27.x / iOS 28).

## Goal

Establish and automate Apple-file diff hygiene against `xnu-12377.121.6-base` so stock Apple XNU edits stay minimal, categorized by topic, and mechanically rebaseable while all SM7250 hardware/driver code lives in isolated `Sweet*`/`sweet_*` files.

## Steps

1. **Baseline & categorize modified Apple files** once `KRN-01` and `KRN-02` are merged to `main`:
   - Inspect `git diff --diff-filter=M --stat xnu-12377.121.6-base -- xnu/src/`.
   - Bucket every modified Apple file into clear topics (mirroring HakiOS's clean separation: `build`, `arm64-platform`, `iokit-hooks`, `mach`, `vm-shared-region`, `bsd-process`, `vfs-amfi-sandbox`).
2. **Build `tools/xnu-diff-audit.py`:**
   - Report (a) added files vs modified Apple files (`--diff-filter=A` vs `M`), (b) insertions/deletions per topic and per modified Apple file, (c) top largest stock-file edits (flagging any modified Apple file exceeding a configurable threshold, e.g., >100 added lines), and (d) whether edits are cleanly guarded (`CONFIG_SWEET` / `SWEET`).
   - Support `--export-patches DIR` to test-export the modified-Apple-file diff by topic cleanly against `xnu-12377.121.6-base` (dry-run rebaseability check) and `--check` for catching accidental churn before merging task branches.
3. **Optional surgical cleanup (only if warranted):**
   - If any modified Apple file in `KRN-01`/`KRN-02` carries large inline blocks (>100 lines of custom logic), extract them into `sweet_*.c`/`.h` helpers with a 1–5 line hook in the Apple file, and verify via a `pa27` boot.
4. **Document conventions in `xnu/README.md`:**
   - Record the Apple-file hygiene rule, topic buckets, baseline numbers, and how to run `python3 tools/xnu-diff-audit.py` before merging any kernel task branch.

## Done when

- `tools/xnu-diff-audit.py` runs cleanly on `main` and task branches, reports exact modified-vs-added counts and per-topic breakdown against `xnu-12377.121.6-base`, and passes `--check`.
- `xnu/README.md` documents the baseline budget and isolation rules for `DSP-01`/`FS-01`/`SYS-01`.
- Any refactored `xnu/src` cleanup (if made) is verified with a clean build and live boot.

## Stop and report if

- A `KRN-01`/`KRN-02` refactor risks destabilizing an already-working boot path (prefer documenting and keeping the working boot intact; defer risky refactors until after `USR-01` reaches SSH).

## Result log

- **2026-12-15 (`task/KRN-03`, desk-only; `xnu/src/` left untouched to preserve working boot path):**
  - Audited `xnu/src/` against `xnu-12377.121.6-base` on `main` (`c6bd35c`):
    - **Added (`A`):** 196 files, `+125,786 / -0` lines (`Sweet*`/`sweet_*`, `sweet_hfs`, `sweet_libpthread`, BearSSL, external headers, `MASTER.arm64.sweet.MacOSX`).
    - **Modified (`M`):** 69 stock Apple files, `+2,170 / -68` lines (2,238 total churn; 126,952 B / ~124 KB across 8 topic patches).
    - **Deleted (`D`):** 0 files.
  - Bucketed all 69 modified stock Apple files into 8 topics (0 in `other`):
    - `01-build`: 16 files (`+185 / -27`, 21,986 B)
    - `02-arm64-platform`: 19 files (`+1,132 / -13`, 55,326 B)
    - `03-iokit-hooks`: 5 files (`+64 / -2`, 5,195 B)
    - `04-crypto`: 6 files (`+432 / -9`, 18,258 B)
    - `05-mach`: 3 files (`+34 / -6`, 2,755 B)
    - `06-vm-shared-region`: 4 files (`+53 / -4`, 5,164 B)
    - `07-bsd-process`: 10 files (`+139 / -6`, 9,981 B)
    - `08-vfs-amfi-sandbox`: 6 files (`+131 / -1`, 8,287 B)
  - Guard breakdown across 69 modified Apple files: 36 `sweet-guarded`, 6 `arch-guarded`, 14 `build/table`, 13 `unguarded` (mostly iOS 27 ABI / Linux-host compat).
  - Pinned the 6 grandfathered files over 100 changed lines in `tools/xnu-diff-audit.py`'s built-in allowlist (`sleh.c <= 387`, `prng_random.c <= 148`, `pe_serial.c <= 146`, `pe_fiq.c <= 144`, `cpu.c <= 102`, `start.s <= 101`); deferred inline refactor until after `USR-01` per stop-and-report guardrail.
  - Added executable stdlib-only `tools/xnu-diff-audit.py` supporting topic classification, guard hygiene reporting, top-N largest edits, `--check` budgets (files `<= 85`, churn `<= 3000`, per-file `<= 100` + allowlist, zero `other`/deletes), `--export-patches DIR` with `series` + `manifest.json`, `--verify-rebase` (`git apply --check` both isolated and sequential against `xnu-12377.121.6-base`), and `--json`.
  - Documented baseline numbers, topic buckets, Apple-file hygiene rules, and pre-merge audit commands in `xnu/README.md`.
  - **Verification:**
    - `python3 tools/xnu-diff-audit.py` -> exit 0
    - `python3 tools/xnu-diff-audit.py --check` -> exit 0 (`[PASS]`, 69/85 files, 2238/3000 churn, all 8 topic patches `iso:OK | seq:OK`)
    - `python3 tools/xnu-diff-audit.py --export-patches /tmp/krn03-patches` -> exit 0 (8 patches + `series` + `manifest.json`, all `iso:OK | seq:OK`; `/tmp/krn03-patches` cleaned up)
    - Negative budget checks (`--max-files 60`, `--max-total-lines 1500`, `--no-default-allowlist`) -> exit 1 as expected
    - `python3 tools/validate-repo.py` -> PASS (17 Python tools, 4 Shell scripts)
    - `python3 tools/agent/secret-scan.py --staged` -> PASS


