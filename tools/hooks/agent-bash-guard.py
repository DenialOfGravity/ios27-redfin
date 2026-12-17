#!/usr/bin/env python3
"""agent-bash-guard.py (AGT-04): the AGENTS.md hard rules a regex can decide, for agent shell commands.

  Claude Code PreToolUse hook (.claude/settings.json): reads the hook JSON on stdin; exit 2 blocks the Bash call
  and its stderr goes back to the agent. redfin27-mcp's run_shell calls check() too (tools/mcp/server.py).
  python3 tools/hooks/agent-bash-guard.py --test   runs the built-in cases.

Rules: never run ~/bin/pa or a bare `pa` (iOS 16 tool, tooling L8); never bypass git hooks; never flash firmware,
the boot slot (only `pa27 flash-boot` after the owner's `pa27 approve`), erase/format, or relock with raw fastboot.
"""
import json
import re
import sys

FW = 'abl|xbl|tz|modem|devcfg|aop|qupfw|uefisecapp|keymaster|hyp|pmic|rpm|sbl1'
# Start of a simple command: line start, after ; & | ( ` or sudo/exec/env/..., or inside bash -c '...'; then optional
# VAR=value assignments. Words inside a quoted argument (a learning, a grep pattern) are not a command, so every rule
# is anchored here: an unanchored rule blocked `pa27 learn "... fastboot flash modem_b ..."` (AGT-04).
CMD = (r'(?:^|[;&|(`]\s*|\b(?:sudo|exec|env|xargs|nohup|time)\s+|\b(?:ba)?sh\s+-c\s+[\'"])'
       r'(?:[A-Za-z_]\w*=\S*\s+)*')
RULES = [
    (CMD + r'(?:~|\$HOME|\$\{HOME\}|/home/[^/\s]+)/bin/pa(?=$|[\s;&|)])',
     '~/bin/pa is the iOS 16 tool (~/ios-redfin): use pa27'),
    (CMD + r'pa(?=$|[\s;&|)])', 'a bare `pa` runs ~/bin/pa, the iOS 16 tool: use pa27'),
    (CMD + r'(?:\S*/)?git\b[^;&|\n]*\s(?:--no-verify\b|-c\s+core\.hooks[Pp]ath\b)',
     'never bypass the git hooks (AGENTS.md)'),
    (CMD + r'(?:\S*/)?fastboot(?:\.exe)?\s[^;&|\n]*?\b(?:flash\b[^;&|\n]*?\b(?:boot|' + FW + r')(?:_[ab])?\b'
     r'|flashing\s+lock\b|oem\s+lock\b|erase\b|format\b)',
     'raw fastboot flash/erase/lock is forbidden: the phone only through pa27 (the boot slot: pa27 flash-boot NAME '
     'after the owner runs pa27 approve flash-boot NAME)'),
]
_RULES = [(re.compile(p, re.I | re.M), why) for p, why in RULES]


def check(cmd: str) -> str:
    """'' when CMD may run, else why it may not."""
    for rx, why in _RULES:
        if rx.search(cmd or ''):
            return why
    return ''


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
]


def main():
    if sys.argv[1:] == ['--test']:
        bad = [(c, b) for c, b in TESTS if bool(check(c)) != bool(b)]
        for c, b in bad:
            print(f'FAIL want {"blocked" if b else "allowed"}: {c}')
        print(f'{len(TESTS) - len(bad)}/{len(TESTS)} ok')
        sys.exit(1 if bad else 0)
    try:
        cmd = (json.load(sys.stdin).get('tool_input') or {}).get('command', '')
    except ValueError:
        sys.exit(0)
    why = check(cmd)
    if why:
        print(f'blocked by tools/hooks/agent-bash-guard.py: {why}', file=sys.stderr)
        sys.exit(2)


if __name__ == '__main__':
    main()
