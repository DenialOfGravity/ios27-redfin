# ctx: read the code in small, exact pieces (2026-11-26)

`ctx27` (`~/bin/ctx27` -> `~/ios27-redfin/tools/agent/ctx.py`, pure Python + git; no ctags/ripgrep needed) answers code questions in a few
lines instead of whole-file reads. It reads git refs of `~/ios27-redfin` directly (no checkout), so it shows the code
that was really built and installed.

Refs: `run` = the commit of the kernel running on the phone (`state/booted.json`); `hm` = the commit of the installed
HakiosMetal bundle (`state/redfin.toml` on main plus active overlays); `xnu` and `int` = `main`; any branch/sha;
`--dir PATH` for a folder. Default: run + hm + xnu; files under phone/hmetal are read from `hm` first. A file present in
several refs is reported once, from the first ref with a hit; `refs`/`grep` add a "differs in" line when another ref's
copy has a different number of hits. ctx reads commits: for uncommitted edits use `--dir ~/wt27/ID`, for a task branch
`--ref task/ID`.

Good for: what is really running (`running`, `run` ref), `sysctl`, `show`/`outline` of big files. For symbols in the
checkout you are editing, plain `git grep` is just as good.

| Command | Gives |
|---|---|
| `ctx running [RE]` | which commit every installed component was built from (kernel, Metal, each daemon) |
| `ctx map [PATH] [--depth N]` | folders with file counts + their README's first line |
| `ctx outline FILE` | functions/types/methods/headings with line numbers; for a .patch: files, hunk functions, added functions |
| `ctx find SYM` | definitions (C/C++/ObjC/Python/shell, macros, structs, sysctls) |
| `ctx refs SYM` / `ctx grep RE [-i]` | hits per file (top 15) + first 12 hits; `--path GLOB` to narrow |
| `ctx show FILE[:A-B|:SYM]` | a range or a whole function (brace/indent matched), max 150 lines |
| `ctx sysctl [RE]` | the kern.sweet_* registry: default, description, where (~10 s once per commit set, then cached) |

Output over CTX_MAX (200) lines is cut with the full text in logs/ctx-out/; CTX_FULL=1 turns that off.
Typical flow: `ctx find X` -> `ctx show FILE:X` (one function) instead of opening the file; `ctx outline FILE` before
reading any big file; `ctx sysctl RE` before grepping for a switch.

Deprecated, kept for remote MCP clients and old callers (they print a note on stderr): `patches`, `patch` (no `xnu/patches`
in this repo: the kernel is commits on `xnu-12377.121.6-base`), `notes` (the iOS 16 tree's documents), `fetch`.
