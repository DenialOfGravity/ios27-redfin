#!/usr/bin/env python3
"""agent-bash-guard.py (AGT-04, AGT-08): the AGENTS.md hard rules a regex can decide, for agent shell commands and edits.

  Claude Code PreToolUse hook (.claude/settings.json): reads the hook JSON on stdin; exit 2 blocks the call and its
  stderr goes back to the agent. Bash calls are checked with check(); Edit/Write/NotebookEdit calls with
  check_edit(). redfin27-mcp's run_shell calls check() too (tools/mcp/server.py).
  python3 tools/hooks/agent-bash-guard.py --test   runs the built-in cases.

Rules: never run ~/bin/pa or a bare `pa` (iOS 16 tool, tooling L8); never bypass git hooks; never flash firmware,
the boot slot (only `pa27 flash-boot` after the owner's `pa27 approve`), erase/format, or relock with raw fastboot;
no git command that throws away uncommitted work or unmerged branches (several sessions share ~/ios27-redfin and
~/wt27/*), no deleting/moving the xnu base tag, no recursive rm in the workspace data, work or worktree folders;
no writes to the guardrail files (the git/agent hooks, .claude/settings*.json, secret-scan.py) unless the owner
started the agent with REDFIN_GUARD_EDIT=1.

These read only the text of a command: a script that runs one of these inside it is not caught.
"""
import json
import os
import re
import sys

FW = 'abl|xbl|tz|modem|devcfg|aop|qupfw|uefisecapp|keymaster|hyp|pmic|rpm|sbl1'
# Start of a simple command: line start, after ; & | ( ` or sudo/exec/env/..., or inside bash -c '...'; then optional
# VAR=value assignments. Words inside a quoted argument (a learning, a grep pattern) are not a command, so every rule
# is anchored here: an unanchored rule blocked `pa27 learn "... fastboot flash modem_b ..."` (AGT-04).
CMD = (r'(?:^|[;&|(`]\s*|\b(?:sudo|exec|env|xargs|nohup|time)\s+|\b(?:ba)?sh\s+-c\s+[\'"])'
       r'(?:[A-Za-z_]\w*=\S*\s+)*')
ARGS = r'[^;&|\n]*'          # the rest of one simple command
GIT = CMD + r'(?:\S*/)?git(?:\s+-C\s+\S+)?\s+'
ASK = 'ask the owner; they can run it themselves (a terminal, or `! CMD` at the Claude Code prompt)'
RULES = [
    (CMD + r'(?:~|\$HOME|\$\{HOME\}|/home/[^/\s]+)/bin/pa(?=$|[\s;&|)])',
     '~/bin/pa is the iOS 16 tool (~/ios-redfin): use pa27'),
    (CMD + r'pa(?=$|[\s;&|)])', 'a bare `pa` runs ~/bin/pa, the iOS 16 tool: use pa27'),
    (CMD + r'(?:\S*/)?git\b' + ARGS + r'\s(?:--no-verify\b|-c\s+core\.hooks[Pp]ath\b)',
     'never bypass the git hooks (AGENTS.md)'),
    (CMD + r'(?:\S*/)?fastboot(?:\.exe)?\s[^;&|\n]*?\b(?:flash\b[^;&|\n]*?\b(?:boot|' + FW + r')(?:_[ab])?\b'
     r'|flashing\s+lock\b|oem\s+lock\b|erase\b|format\b)',
     'raw fastboot flash/erase/lock is forbidden: the phone only through pa27 (the boot slot: pa27 flash-boot NAME '
     'after the owner runs pa27 approve flash-boot NAME)'),
    # Uncommitted work and unmerged branches: other sessions may own them, and none of these can be undone.
    (GIT + r'reset\b' + ARGS + r'\s--(?:hard|merge|keep)\b',
     'git reset --hard/--merge/--keep discards uncommitted work: commit or stash it, or ' + ASK),
    (GIT + r'checkout\b' + ARGS + r'(?:\s--(?=\s|$)|\s\.(?=$|[\s;&|)])|\s-f\b|\s--force\b)',
     'git checkout -- PATH / . / -f overwrites uncommitted changes: ' + ASK),
    (GIT + r'restore\b(?!' + ARGS + r'\s(?:--staged|-S)\b)',
     'git restore (worktree) discards uncommitted changes: only `git restore --staged` is allowed; otherwise ' + ASK),
    (GIT + r'restore\b' + ARGS + r'\s(?:--worktree|-W)\b',
     'git restore --worktree discards uncommitted changes: ' + ASK),
    (GIT + r'clean\b(?!' + ARGS + r'\s(?:-[a-z]*n[a-z]*|--dry-run)(?=\s|$))',
     'git clean deletes untracked files (other sessions\' too): `git clean -n` lists them; otherwise ' + ASK),
    (GIT + r'stash\s+(?:drop|clear)\b', 'git stash drop/clear cannot be undone: ' + ASK),
    (GIT + r'worktree\s+remove\b' + ARGS + r'\s(?:-f|--force)\b',
     'git worktree remove --force deletes uncommitted work: plain `git worktree remove` refuses when the worktree '
     'is not clean; otherwise ' + ASK),
    (GIT + r'branch\b' + ARGS + r'(?:\s-(?-i:[a-zA-Z]*D)\b|\s--delete\b' + ARGS + r'\s(?:-f|--force)\b'
     r'|\s(?:-f|--force)\b' + ARGS + r'\s(?:-d|--delete)\b)',
     'git branch -D deletes an unmerged branch: `git branch -d` refuses unless it is merged; otherwise ' + ASK),
    (GIT + r'(?:tag|update-ref)\b(?=' + ARGS + r'\bxnu-12377\.121\.6-base\b)(?=' + ARGS +
     r'\s(?:-[a-z]*[df]\b|--delete\b|--force\b))',
     'the xnu-12377.121.6-base tag must stay where it is (AGENTS.md "Kernel changes"): ' + ASK),
    (CMD + r'(?:\S*/)?rm\b(?=' + ARGS + r'\s-[a-zA-Z]*[rR])' + ARGS +
     r'(?:ios27-redfin-data|redfin27-work|redfin-work|/wt27\b|\$\{?PF27\b|\$\{?PF\b|\$\{?P\b|~/ios27-redfin\b)',
     'recursive rm in the workspace data, work or worktree folders: name the files, use `pa27 tidy` (a dry run '
     'without --apply), or ' + ASK),
]
# Guardrail files: an agent must not switch its own checks off. The owner unlocks them for one session by starting
# the agent with REDFIN_GUARD_EDIT=1 in its environment (an export inside an agent shell does not reach the hooks).
GUARDED = re.compile(r'(?:^|/)(?:tools/hooks/[^/\s]+|\.claude/settings(?:\.local)?\.json|tools/agent/secret-scan\.py'
                     r'|\.git/hooks/[^/\s]+)$')
GUARDED_TXT = (r'(?:\S*/)?(?:tools/hooks/[^\s;&|)\'"]+|\.claude/settings(?:\.local)?\.json'
               r'|tools/agent/secret-scan\.py|\.git/hooks/[^\s;&|)\'"]+)(?=$|[\s;&|)\'"])')
GUARD_WHY = ('guardrail file (git/agent hooks, .claude/settings*.json, secret-scan.py): edits need the owner, who '
             'starts the agent with REDFIN_GUARD_EDIT=1 for that session')
GUARD_RULES = [
    (CMD + r'(?:\S*/)?(?:sed|perl)\b(?=' + ARGS + r'\s-[a-zA-Z]*i)' + ARGS + GUARDED_TXT, GUARD_WHY),
    (CMD + r'(?:\S*/)?(?:tee|mv|rm|install|truncate|chmod)\s' + ARGS + GUARDED_TXT, GUARD_WHY),
    (CMD + r'(?:\S*/)?(?:cp|ln)\s' + ARGS + r'\s' + GUARDED_TXT + r'\s*(?=$|[;&|)])', GUARD_WHY),  # destination
    (r'>>?\s*' + GUARDED_TXT, GUARD_WHY),
    (GIT + r'(?:checkout|restore)\b' + ARGS + GUARDED_TXT, GUARD_WHY),
]
_RULES = [(re.compile(p, re.I | re.M), why) for p, why in RULES]
_GUARD_RULES = [(re.compile(p, re.M), why) for p, why in GUARD_RULES]


def _guard_unlocked() -> bool:
    return os.environ.get('REDFIN_GUARD_EDIT') == '1'


def check(cmd: str) -> str:
    """'' when CMD may run, else why it may not."""
    for rx, why in _RULES + ([] if _guard_unlocked() else _GUARD_RULES):
        if rx.search(cmd or ''):
            return why
    return ''


def check_edit(path: str) -> str:
    """'' when an Edit/Write of PATH may go ahead, else why it may not."""
    if _guard_unlocked() or not path:
        return ''
    return GUARD_WHY if GUARDED.search(os.path.normpath(path).replace('\\', '/')) else ''


TESTS = [  # (command, blocked?)
    ('pa27 boot r27-70', 0), ('cd ~/wt27/X && pa27 snap', 0), ('grep -n "pa start" README.md', 0),
    ('ls -la ~/bin/pa ~/bin/pa27', 0), ('readlink ~/bin/pa', 0), ('./tools/agent/pa help', 0),
    ('pa boot r1', 1), ('cd x && pa snap', 1), ('PA_ACTOR=A/b pa learn x', 1), ('~/bin/pa boot r1', 1),
    ('/home/rorya/bin/pa sh ls', 1), ('$HOME/bin/pa snap', 1), ('timeout 9 x; pa log', 1),
    ('git commit --no-verify -m x', 1), ('git -c core.hooksPath=/dev/null push', 1), ('git push origin main', 0),
    ('grep -- --no-verify AGENTS.md', 0), ('git commit -m "x"', 0),
    ('fastboot flash modem_b x', 1), ('/mnt/c/platform-tools/fastboot.exe flash abl_a x', 1),
    ('fastboot flash --slot=all xbl x', 1), ('fastboot flash boot_a r.img', 1), ('fastboot erase modemst1', 1),
    ('fastboot flashing lock', 1), ('fastboot boot r27-70.img', 0), ('fastboot devices', 0),
    ('pa27 to-fastboot && pa27 flash-boot r27-70', 0), ('grep -n fastboot x.sh | grep erase', 0),
    ('pa27 learn tooling "fastboot flash modem_b passed run_shell" --evidence x', 0),
    ('pa27 learn tooling "git commit --no-verify skips hooks" --evidence x', 0),
    ('sudo fastboot flash abl_a x', 1), ("bash -c 'fastboot flash xbl_b x'", 1), ('cd /x && fastboot erase fsg', 1),
    ("bash -c 'pa snap'", 1), ('cd /r && git merge --no-verify task/X', 1),
    # AGT-08: uncommitted work, branches, the base tag, data folders
    ('git reset --hard', 1), ('git reset --hard origin/main', 1), ('cd ~/wt27/X && git reset --hard HEAD~1', 1),
    ('git -C ~/wt27/X reset --keep HEAD', 1), ('git reset HEAD~1', 0), ('git reset --soft HEAD~1', 0),
    ('git reset -- file.c', 0), ('git checkout -- .', 1), ('git checkout .', 1), ('git checkout HEAD -- a.c', 1),
    ('git checkout -f main', 1), ('git checkout main', 0), ('git checkout -b task/X main', 0),
    ('git restore a.c', 1), ('git restore .', 1), ('git restore --staged a.c', 0), ('git restore -S a.c', 0),
    ('git restore --staged --worktree a.c', 1), ('git clean -fd', 1), ('git clean -xfd', 1), ('git clean -n', 0),
    ('git clean -nd', 0), ('git clean --dry-run', 0), ('git stash drop', 1), ('git stash clear', 1),
    ('git stash', 0), ('git stash pop', 0), ('git worktree remove ~/wt27/X', 0),
    ('git worktree remove --force ~/wt27/X', 1), ('git worktree remove -f ~/wt27/X', 1),
    ('git worktree remove ~/wt27/X && git branch -d task/X', 0), ('git branch -D task/X', 1),
    ('git branch --delete --force task/X', 1), ('git branch -d task/X', 0), ('git branch -a', 0),
    ('git tag -d xnu-12377.121.6-base', 1), ('git tag -f xnu-12377.121.6-base HEAD', 1),
    ('git update-ref -d refs/tags/xnu-12377.121.6-base', 1), ('git tag -l', 0),
    ('git diff xnu-12377.121.6-base -- xnu/src/', 0), ('git tag rtr-1 HEAD', 0),
    ('rm -rf ~/ios27-redfin-data/logs', 1), ('rm -r $PF27/state', 1), ('rm -rf "$PF"/logs/x', 1),
    ('rm -rf ~/wt27/AGT-08', 1), ('rm -rf /tmp/claude-1000/x', 0), ('rm ~/ios27-redfin-data/logs/x.txt', 0),
    ('rm -rf build/out', 0), ('pa27 learn tooling "git reset --hard loses work" --evidence x', 0),
    ('grep -n "git clean" AGENTS.md', 0), ('git log --oneline -- tools/hooks/pre-push', 0),
    ('git diff main -- tools/hooks/pre-push', 0),
    # AGT-08: guardrail files (REDFIN_GUARD_EDIT unset). Keep these last: _self_test re-checks them unlocked.
    ("sed -i 's/x/y/' tools/hooks/pre-push", 1), ('perl -pi -e s/a/b/ .claude/settings.json', 1),
    ('echo x > tools/hooks/agent-bash-guard.py', 1), ('cat a >> ~/wt27/X/.claude/settings.local.json', 1),
    ('cp /tmp/x tools/agent/secret-scan.py', 1), ('rm tools/hooks/pre-commit', 1),
    ('tee .claude/settings.json < x', 1), ('git checkout main -- tools/hooks/pre-push', 1),
    ('chmod -x tools/hooks/pre-push', 1), ('ln -sf /dev/null .git/hooks/pre-commit', 1),
    ('mv /tmp/x tools/hooks/pre-push', 1),
    ('cat tools/hooks/pre-push', 0), ('python3 -I tools/hooks/agent-bash-guard.py --test', 0),
    ('python3 tools/agent/secret-scan.py --staged', 0), ('git diff -- tools/hooks/pre-push', 0),
    ('cat tools/hooks/README.md > /tmp/claude-1000/r.md', 0), ('git add tools/hooks/pre-push', 0),
    ('sed -n 1,20p tools/hooks/pre-push', 0), ('cp tools/hooks/pre-push /tmp/claude-1000/pp', 0),
]
EDIT_TESTS = [  # (path, blocked?)
    ('/home/rorya/ios27-redfin/tools/hooks/pre-push', 1), ('/home/rorya/wt27/X/tools/hooks/agent-check.py', 1),
    ('/home/rorya/wt27/X/.claude/settings.json', 1), ('/r/.claude/settings.local.json', 1),
    ('/r/tools/agent/secret-scan.py', 1), ('/r/.git/hooks/pre-commit', 1), ('/r/tools/x/../hooks/pre-push', 1),
    ('/r/tools/hooks', 0), ('/r/tools/agent/pa', 0), ('/r/AGENTS.md', 0), ('/r/.claude/skills/verify/SKILL.md', 0),
    ('/r/docs/hooks/x.md', 0), ('/r/tools/agent/secret-scan.py.bak', 0),
]
N_GUARD_TESTS = 20   # the last N_GUARD_TESTS entries of TESTS


def _self_test() -> int:
    os.environ.pop('REDFIN_GUARD_EDIT', None)
    bad = [f'FAIL want {"blocked" if b else "allowed"}: {c}' for c, b in TESTS if bool(check(c)) != bool(b)]
    bad += [f'FAIL edit want {"blocked" if b else "allowed"}: {p}' for p, b in EDIT_TESTS
            if bool(check_edit(p)) != bool(b)]
    os.environ['REDFIN_GUARD_EDIT'] = '1'
    bad += [f'FAIL unlocked still blocks: {c}' for c, b in TESTS[-N_GUARD_TESTS:] if check(c) == GUARD_WHY]
    bad += [f'FAIL unlocked still blocks edit: {p}' for p, b in EDIT_TESTS if check_edit(p)]
    bad += [f'FAIL the unlock must not open: {c}' for c in ('git reset --hard', 'pa snap') if not check(c)]
    os.environ.pop('REDFIN_GUARD_EDIT', None)
    n = len(TESTS) + len(EDIT_TESTS)
    print('\n'.join(bad + [f'{len(bad)} failure(s)' if bad else f'{n}/{n} ok']))
    return 1 if bad else 0


def main():
    if sys.argv[1:] == ['--test']:
        sys.exit(_self_test())
    try:
        ev = json.load(sys.stdin)
    except ValueError:
        sys.exit(0)
    ti = ev.get('tool_input') or {}
    if ev.get('tool_name') in ('Edit', 'Write', 'MultiEdit', 'NotebookEdit'):
        why = check_edit(ti.get('file_path') or ti.get('notebook_path') or '')
    else:
        why = check(ti.get('command', ''))
    if why:
        print(f'blocked by tools/hooks/agent-bash-guard.py: {why}', file=sys.stderr)
        sys.exit(2)


if __name__ == '__main__':
    main()
