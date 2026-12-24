#!/usr/bin/env python3
"""agent-bash-guard.py (AGT-04, AGT-08): the AGENTS.md hard rules that a command's text can decide, for agent shell
commands and edits.

  Claude Code PreToolUse hook (.claude/settings.json): reads the hook JSON on stdin; exit 2 blocks the call and its
  stderr goes back to the agent. Bash calls are checked with check(); Edit/Write/NotebookEdit calls with
  check_edit(). redfin27-mcp's run_shell calls check() too (tools/mcp/server.py).
  python3 tools/hooks/agent-bash-guard.py --test   runs the built-in cases.

Rules: never run ~/bin/pa or a bare `pa` (iOS 16 tool, tooling L8); never bypass or switch off the git hooks; the phone
only through pa27 (no raw fastboot that writes, no usbipd attach/bind, no scp to it); no git command that throws away
uncommitted work, unmerged branches or what GitHub holds (several sessions share ~/ios27-redfin and ~/wt27/*), no
deleting/moving the xnu base tag; no recursive delete in the workspace data, work or worktree folders (a named
scratch-* folder of the data folder is free: delete only your own); no writes to the guardrail files (the git/agent
hooks, .claude/settings*.json, secret-scan.py) unless the owner started the agent with REDFIN_GUARD_EDIT=1.

How it reads a command: like a shell, into simple commands and their words. Quoted text, comments and arithmetic are not
commands; $(...), `...`, <(...), bash -c '...', eval, ssh HOST ..., xargs and find -exec are looked into; if/do/!,
VAR=x, sudo, env, timeout, nice and the like in front of a command are skipped. The lines of a heredoc are commands
only when a shell gets them. It stops accidents, not intent: what a script or a python -c does inside is not seen.
"""
import json
import os
import re
import sys

ASK = 'ask the owner; they can run it themselves (a terminal, or `! CMD` at the Claude Code prompt)'
PA_WHY = '~/bin/pa (a bare `pa` too) is the iOS 16 tool (~/ios-redfin): use pa27'
HOOKS_WHY = 'never bypass or switch off the git hooks (AGENTS.md); core.hooksPath stays tools/hooks'
FASTBOOT_WHY = ('raw fastboot flash/erase/format/oem/lock is forbidden: the phone only through pa27 (the boot slot: pa27 '
                'flash-boot NAME after the owner runs pa27 approve flash-boot NAME)')
USBIPD_WHY = 'usbipd attach/bind only through pa27, which handles the USB link itself (AGENTS.md)'
SCP_WHY = 'no scp/sftp/rsync with the phone: pa27 put / pa27 get keep the locks and the journal (AGENTS.md)'
RM_WHY = ('recursive delete in the workspace data, work or worktree folders: name the files, use `pa27 tidy` (a dry run '
          'without --apply), or ' + ASK + '. Your own ~/ios27-redfin-data/scratch-NAME folder is allowed')
PUSH_WHY = 'a forced push or a deletion on GitHub cannot be undone from here: ' + ASK
BASE_TAG = 'xnu-12377.121.6-base'

# Guardrail files: an agent must not switch its own checks off. The owner unlocks them for one session by starting
# the agent with REDFIN_GUARD_EDIT=1 in its environment (an export inside an agent shell does not reach the hooks).
GUARDED = re.compile(r'(?:^|/)(?:tools/hooks/[^/\s]+|\.claude/settings(?:\.local)?\.json|tools/agent/secret-scan\.py'
                     r'|\.git/hooks/[^/\s]+)$')
GUARDED_DIR = re.compile(r'(?:^|/)(?:tools/hooks|\.git/hooks)$')
GUARD_WHY = ('guardrail file (git/agent hooks, .claude/settings*.json, secret-scan.py): edits need the owner, who '
             'starts the agent with REDFIN_GUARD_EDIT=1 for that session')

SHELLS = {'sh', 'bash', 'zsh', 'dash', 'ksh'}
RESERVED = {'if', 'then', 'elif', 'else', 'while', 'until', 'do', '!', '{', '}', 'fi', 'done', 'esac', 'coproc'}
# Commands that run the command after them: their options that take a value, and how many words come before it
PREFIX = {
    'sudo': ({'-u', '-g', '-h', '-p', '-C', '-T', '-U', '-r', '-t', '-D', '--user', '--group'}, 0),
    'doas': ({'-u', '-C'}, 0), 'env': ({'-u', '-C', '--unset', '--chdir'}, 0), 'nohup': (set(), 0), 'setsid': (set(), 0),
    'nice': ({'-n', '--adjustment'}, 0), 'ionice': ({'-c', '-n', '--class', '--classdata'}, 0),
    'timeout': ({'-k', '-s', '--kill-after', '--signal'}, 1), 'stdbuf': ({'-i', '-o', '-e'}, 0),
    'exec': ({'-a'}, 0), 'command': (set(), 0), 'builtin': (set(), 0), 'time': ({'-f', '-o'}, 0), 'chrt': (set(), 1),
    'taskset': ({'-c'}, 1), 'flock': ({'-w', '-E'}, 1), 'watch': ({'-n', '--interval'}, 0), 'unbuffer': (set(), 0),
    'xargs': ({'-I', '-n', '-P', '-d', '-L', '-s', '-a', '-E', '--max-args', '--max-procs', '--delimiter'}, 0),
    'parallel': ({'-j', '--jobs'}, 0),
}
SSH_VALUED = set('-i -o -p -l -F -J -L -R -D -E -b -c -m -S -W -w -Q -B -e -I -O'.split())
ASSIGN = re.compile(r'([A-Za-z_]\w*)\+?=(.*)', re.S)
UNKNOWN = '\0'      # in a word: the output of a command, not known here
DOLLAR = '\1'       # in a word: a $ that was quoted


# ---------------------------------------------------------------- reading a command
class Cmd:
    """One simple command: its words, the files it writes to by redirection, the texts a <<< gives it, and the command
    lists inside its words and heredocs."""
    __slots__ = ('words', 'outs', 'heres', 'subs')

    def __init__(self):
        self.words, self.outs, self.heres, self.subs = [], [], [], []

    def __bool__(self):
        return bool(self.words or self.outs or self.heres or self.subs)


class Reader:
    """parse() -> [Cmd | '(' | ')' ...] in the order of the text; functions the text defines go to .funcs"""

    def __init__(self, text, funcs=None):
        self.t, self.i, self.funcs = text, 0, funcs if funcs is not None else set()

    def parse(self, close=''):
        t, n = self.t, len(self.t)
        items, cur, line, pend, depth, cases = [], Cmd(), 0, [], 0, 0

        def flush():
            nonlocal cur, cases
            if cur:
                items.append(cur)
                first = cur.words[0] if cur.words else ''
                cases += (first == 'case') - (first == 'esac' and cases > 0)
            cur = Cmd()

        while self.i < n:
            c = t[self.i]
            if c in ' \t\r':
                self.i += 1
            elif t.startswith('\\\n', self.i):
                self.i += 2
            elif c == '\n':
                flush()
                self.i += 1
                if pend:
                    self._heredocs(pend, items[line:])
                    pend = []
                line = len(items)
            elif c == '#':
                self.i = self._find('\n', self.i)
            elif c == '(':
                rest = t[self.i + 1:self.i + 40].lstrip(' ')
                if len(cur.words) == 1 and rest.startswith(')'):        # name() { ...
                    self.funcs.add(cur.words[0])
                    cur, self.i = Cmd(), t.index(')', self.i) + 1
                elif not cur.words and t.startswith('((', self.i):
                    self._arithmetic(self.i + 2)
                else:
                    flush()
                    items.append('(')
                    depth += 1
                    self.i += 1
            elif c == ')':
                first = cur.words[0] if cur.words else ''
                self.i += 1
                if depth:
                    flush()
                    items.append(')')
                    depth -= 1
                elif first == 'case' or (cases and first != 'esac'):    # case X in PATTERN)
                    cases += first == 'case'
                    cur = Cmd()
                elif close == ')':
                    flush()
                    break
                else:
                    cur = Cmd()
            elif c in ';|' or (c == '&' and not t.startswith('&>', self.i)):
                flush()
                self.i += 1
            elif c in '<>&':
                self._redirect(cur, pend)
            else:
                w = self._word(cur)
                if self.i < n and t[self.i] in '<>' and w.isdigit():    # 2>file
                    continue
                if self.i < n and t[self.i] == '(' and ASSIGN.fullmatch(w) and w.endswith('='):     # a=(x y)
                    self.i += 1
                    for it in self.parse(')'):
                        if isinstance(it, Cmd):
                            cur.subs += it.subs
                    w += UNKNOWN
                cur.words.append(w)
        flush()
        if pend:
            self._heredocs(pend, items[line:])
        return items

    def _find(self, what, start):
        j = self.t.find(what, start)
        return len(self.t) if j < 0 else j

    def _arithmetic(self, start):
        """past the )) that closes a (( whose text begins at START"""
        depth, j = 2, start
        while j < len(self.t) and depth:
            depth += {'(': 1, ')': -1}.get(self.t[j], 0)
            j += 1
        self.i = j

    def _redirect(self, cur, pend):
        t = self.t
        if t.startswith(('<(', '>('), self.i):
            self.i += 2
            cur.subs.append(self.parse(')'))
            cur.words.append(UNKNOWN)
            return
        op = re.compile(r'&>>?|<<<|<<-?|<>|<&|>>|>\||>&|[<>]').match(t, self.i).group()
        self.i += len(op)
        while self.i < len(t) and t[self.i] in ' \t':
            self.i += 1
        if op in ('<<', '<<-'):
            m = re.compile(r'''(?:[^\s;&|()<>'"\\]|\\.|'[^'\n]*'|"[^"\n]*")*''').match(t, self.i)
            self.i = m.end()
            raw = m.group()
            pend.append((op == '<<-', re.sub(r'''['"\\]''', '', raw), bool(re.search(r'''['"\\]''', raw)), cur))
            return
        w = self._word(cur)
        if op == '<<<':
            cur.heres.append(w)
        elif '>' in op and not (op == '>&' and re.fullmatch(r'\d+|-', w)):
            cur.outs.append(w)

    def _heredocs(self, pend, line_items):
        shell = any(_gets_commands(c) for c in line_items if isinstance(c, Cmd))
        for dash, end, quoted, cur in pend:
            j, found, body = self.i, False, []
            while j < len(self.t):
                k = self._find('\n', j)
                ln = self.t[j:k]
                j = k + 1
                if (ln.lstrip('\t') if dash else ln) == end:
                    found = True
                    break
                body.append(ln)
            self.i = min(j, len(self.t))
            text = '\n'.join(body)
            if shell or not found:          # no end line: read it as commands, to be safe
                cur.subs.append(Reader(text, self.funcs).parse())
            elif not quoted:
                Reader(text, self.funcs)._quoted(cur, '')

    def _substitution(self, cur):
        """at $( or `: read it, put its commands in cur.subs; -> what stands for it in the word"""
        t = self.t
        if t.startswith('$((', self.i):
            self._arithmetic(self.i + 3)
        elif t[self.i] == '$':
            self.i += 2
            cur.subs.append(self.parse(')'))
        else:
            j = self.i + 1
            while j < len(t) and t[j] != '`':
                j += 2 if t[j] == '\\' else 1
            cur.subs.append(Reader(t[self.i + 1:j].replace('\\`', '`'), self.funcs).parse())
            self.i = j + 1
        return UNKNOWN

    def _quoted(self, cur, close='"'):
        """the inside of "..." (or, with close '', of an unquoted heredoc) from here; -> its text"""
        t, out = self.t, []
        while self.i < len(t):
            c = t[self.i]
            if close and c == close:
                self.i += 1
                break
            if c == '\\' and self.i + 1 < len(t):
                d = t[self.i + 1]
                out.append('' if d == '\n' else DOLLAR if d == '$' else d if d in '`"\\' else c + d)
                self.i += 2
            elif c == '`' or t.startswith('$(', self.i):
                out.append(self._substitution(cur))
            else:
                out.append(c)
                self.i += 1
        return ''.join(out)

    def _word(self, cur):
        t, n, out = self.t, len(self.t), []
        while self.i < n:
            c = t[self.i]
            if c in ' \t\r\n;&|()<>':
                break
            if c == '\\':
                d = t[self.i + 1:self.i + 2]
                out.append('' if d == '\n' else DOLLAR if d == '$' else d)
                self.i += 2
            elif c == "'":
                j = self._find("'", self.i + 1)
                out.append(t[self.i + 1:j].replace('$', DOLLAR))
                self.i = j + 1
            elif c == '"':
                self.i += 1
                out.append(self._quoted(cur))
            elif t.startswith("$'", self.i):
                j = self.i + 2
                while j < n and t[j] != "'":
                    j += 2 if t[j] == '\\' else 1
                out.append(t[self.i + 2:j].replace('$', DOLLAR))
                self.i = j + 1
            elif t.startswith('${', self.i):
                j = self._find('}', self.i)
                out.append(t[self.i:j + 1])
                self.i = j + 1
            elif c == '`' or t.startswith('$(', self.i):
                out.append(self._substitution(cur))
            else:
                out.append(c)
                self.i += 1
        return ''.join(out)


# ---------------------------------------------------------------- judging it
class State:
    """what earlier commands of the same text set: folder, variables, functions"""

    def __init__(self, cwd='', env=None, funcs=None):
        self.cwd, self.vars, self.funcs = cwd, dict(env or {}), funcs if funcs is not None else set()

    def copy(self):
        return State(self.cwd, self.vars, self.funcs)


HOME = os.path.expanduser('~')
DATA = HOME + '/ios27-redfin-data'
KNOWN = {'HOME': HOME, 'PF27': DATA, 'PF': DATA, 'P': DATA}


def _expand(word, st):
    if word == '~' or word.startswith('~/'):
        word = HOME + word[1:]

    def value(m):
        name = m.group(1) or m.group(2)
        return st.vars.get(name, KNOWN.get(name, st.cwd or m.group() if name == 'PWD' else m.group()))
    return re.sub(r'\$(?:(\w+)|\{(\w+)\})', value, word)


def _base(word):
    b = word.rsplit('/', 1)[-1].lower()
    return b[:-4] if b.endswith('.exe') else b


def _strip(words, st=None):
    """WORDS without what stands before the command (if, VAR=x, sudo -n, timeout 60, ...); assignments that stand alone
    are kept in ST. -> (words, [assignment texts])"""
    words, assigned = list(words), []
    while words:
        w = words[0]
        m = ASSIGN.fullmatch(w)
        b = _base(w)
        if m:
            assigned.append(w)
            words.pop(0)
        elif w in RESERVED:
            words.pop(0)
        elif b in PREFIX:
            valued, skip = PREFIX[b]
            words.pop(0)
            if b == 'command' and words and re.fullmatch(r'-[vV]+', words[0]):
                return [], assigned
            while words and words[0].startswith('-') and words[0] != '-':
                opt = words.pop(0)
                if opt == '--':
                    break
                if opt in valued and words:
                    words.pop(0)
            if b in ('env', 'sudo'):
                while words and ASSIGN.fullmatch(words[0]):
                    assigned.append(words.pop(0))
            del words[:skip]
        else:
            break
    if st is not None and not words:
        for a in assigned:
            name, val = ASSIGN.fullmatch(a).groups()
            st.vars[name] = HOME + val[1:] if val == '~' or val.startswith('~/') else val
    return words, assigned


def _gets_commands(cmd):
    """does this command run the text it is given on stdin?"""
    if any(_base(w) in ('xargs', 'parallel') for w in cmd.words):
        return True
    words, _ = _strip(cmd.words)
    return bool(words) and _base(words[0]) in SHELLS | {'ssh', 'eval', 'source', '.'}


def _letters(args, valued=''):
    """-> (single letters of the short options in ARGS, the long options, the other words). VALUED letters take a value."""
    letters, longs, rest, i = set(), [], [], 0
    while i < len(args):
        a = args[i]
        i += 1
        if a == '--':
            rest += args[i:]
            break
        if a.startswith('--'):
            longs.append(a)
        elif len(a) > 1 and a[0] == '-':
            for k, ch in enumerate(a[1:], 1):
                letters.add(ch)
                if ch in valued:
                    i += k == len(a) - 1        # -m MSG: the value is the next word; -mMSG: the rest of this one
                    break
        else:
            rest.append(a)
    return letters, longs, rest


def _guard_unlocked() -> bool:
    return os.environ.get('REDFIN_GUARD_EDIT') == '1'


def _guarded(path):
    p = os.path.normpath(path or '.')
    return not _guard_unlocked() and bool(GUARDED.search(p) or GUARDED_DIR.search(p))


def _protected(path, st, filtered=False):
    """may a recursive delete of PATH hit work that is not the caller's? FILTERED: a find with a condition"""
    typed_full = path.startswith('/')
    p = path if typed_full or not st.cwd else st.cwd + '/' + path
    p = os.path.normpath(p)
    if re.fullmatch(r'/(?:home(?:/[^/]+)?)?(?:/?\*)?', p):
        return True
    m = re.match(r'(?:/home/[^/]+/|(?:\.\./)+|)(ios27-redfin-data|redfin27-work|redfin-work|wt27|ios27-redfin|ios-redfin)'
                 r'(?:/(.*))?$', p, re.S)
    if not m:
        return False
    root, parts = m.group(1), [x for x in (m.group(2) or '').split('/') if x]
    if root == 'ios27-redfin-data':
        return not (parts and re.fullmatch(r'scratch-[\w.-]+', parts[0]))
    if root in ('wt27', 'ios27-redfin') and not typed_full:     # a folder inside the checkout one works in
        if filtered:
            return root == 'wt27' and not parts
        inner = parts[root == 'wt27':]
        return not inner or inner[0] in ('.git', '*')
    return True


def _git(args, assigned, st):
    if any('core.hookspath' in a.lower() for a in assigned if a.startswith('GIT_CONFIG')):
        return HOOKS_WHY
    while args and args[0].startswith('-'):
        opt = args.pop(0)
        if opt == '-c' and args:
            key, _, val = args.pop(0).partition('=')
            if key.lower() == 'core.hookspath' and not re.search(r'(?:^|/)tools/hooks/?$', val):
                return HOOKS_WHY
        elif opt in ('-C', '--git-dir', '--work-tree', '--namespace', '--exec-path', '--config-env') and args:
            args.pop(0)
    if not args:
        return ''
    sub, args = args[0], args[1:]
    valued = {'commit': 'mFcCtuS', 'merge': 'mFsXS', 'checkout': 'bB', 'switch': 'cC', 'push': 'o', 'tag': 'mFu',
              'clean': 'e', 'branch': 'u', 'restore': 's', 'stash': 'm', 'worktree': 'bB'}.get(sub, '')
    letters, longs, rest = _letters(args, valued)
    if any(re.match(r'--no-veri(?:f|fy)?$', x) for x in longs) or (sub == 'commit' and 'n' in letters):
        return HOOKS_WHY
    force = 'f' in letters or '--force' in longs
    if sub == 'config':
        keys = [i for i, a in enumerate(rest) if a.lower() == 'core.hookspath']
        if keys:
            val = rest[keys[0] + 1:]
            if any(x.startswith('--unset') for x in longs) or 'unset' in rest[:keys[0]] or \
                    (val and not re.search(r'(?:^|/)tools/hooks/?$', val[0])):
                return HOOKS_WHY
        if any(x in ('--remove-section', '--rename-section') for x in longs) and 'core' in rest:
            return HOOKS_WHY
    elif sub == 'reset' and {'--hard', '--merge', '--keep'} & set(longs):
        return 'git reset --hard/--merge/--keep discards uncommitted work: commit or stash it, or ' + ASK
    elif sub == 'checkout':
        new = letters & set('bBtd') or any(x.startswith(('--orphan', '--track', '--detach')) for x in longs)
        files = [r for r in rest if r == '.' or re.search(r'\.(?:c|h|cpp|hpp|m|mm|s|py|sh|md|toml|json|txt|conf)$', r, re.I)]
        ours = {'--ours', '--theirs'} & set(longs) and '.' not in rest      # one side of a merge conflict
        if not ours and (force or '--' in args or files or (len(rest) > 1 and not new)):
            return ('git checkout of files (-- PATH / COMMIT PATH / .) or with -f overwrites uncommitted changes: `git show '
                    'COMMIT:PATH > elsewhere` reads an old version; otherwise ' + ASK)
    elif sub == 'switch' and (force or '--discard-changes' in longs):
        return 'git switch -f/--discard-changes throws uncommitted changes away: ' + ASK
    elif sub == 'restore':
        if not ('S' in letters or '--staged' in longs) or 'W' in letters or '--worktree' in longs:
            return ('git restore (worktree) discards uncommitted changes: only `git restore --staged` is allowed; '
                    'otherwise ' + ASK)
    elif sub == 'clean' and not ('n' in letters or '--dry-run' in longs):
        return 'git clean deletes untracked files (other sessions\' too): `git clean -n` lists them; otherwise ' + ASK
    elif sub == 'stash' and rest[:1] in (['drop'], ['clear']):
        return 'git stash drop/clear cannot be undone: ' + ASK
    elif sub == 'worktree' and rest[:1] == ['remove'] and force:
        return ('git worktree remove --force deletes uncommitted work: plain `git worktree remove` refuses when the '
                'worktree is not clean; otherwise ' + ASK)
    elif sub == 'branch' and ('D' in letters or (force and ('d' in letters or '--delete' in longs))):
        return ('git branch -D deletes an unmerged branch: `git branch -d` refuses unless it is merged; otherwise ' + ASK)
    elif sub in ('tag', 'update-ref') and any(BASE_TAG in r for r in rest + args):
        if sub == 'update-ref' or force or 'd' in letters or '--delete' in longs:
            return f'the {BASE_TAG} tag must stay where it is (AGENTS.md "Kernel changes"): ' + ASK
    elif sub == 'push':
        if force or 'd' in letters or any(x.startswith(('--force', '--delete', '--mirror', '--prune')) for x in longs) or \
                any(r[0] in '+:' for r in rest if r):
            return PUSH_WHY
    elif sub in ('rm', 'mv') and any(_guarded(r) for r in rest):
        return GUARD_WHY
    return ''


def _find_cmd(args, st):
    i = 0
    while i < len(args) and args[i] in ('-H', '-L', '-P'):
        i += 1
    roots = []
    while i < len(args) and not args[i].startswith('-') and args[i] not in ('(', '!'):
        roots.append(args[i])
        i += 1
    tests, deletes, k = args[i:], '-delete' in args, 0
    while k < len(tests):
        if tests[k] in ('-exec', '-execdir', '-ok', '-okdir'):
            e = next((j for j in range(k + 1, len(tests)) if tests[j] in (';', '+')), len(tests))
            inner = tests[k + 1:e]
            why = _judge(inner, [], st.copy())
            if why:
                return why
            deletes |= bool(inner) and _base((_strip(inner)[0] or [''])[0]) in ('rm', 'shred', 'unlink')
            k = e
        k += 1
    filtered = any(re.match(r'-(?:i?name|i?path|i?regex|[acm](?:time|min)|newer|size|empty|user|inum)', x) for x in tests)
    if deletes and any(_protected(r, st, filtered) for r in roots or ['.']):
        return RM_WHY
    return ''


def _judge(words, heres, st):
    """'' or why this simple command (its words expanded) may not run"""
    words, assigned = _strip(words, st)
    if not words:
        return HOOKS_WHY if any(a.startswith('GIT_CONFIG') and 'core.hookspath' in a.lower() for a in assigned) else ''
    prog, args, b = words[0], words[1:], _base(words[0])
    if (prog == 'pa' and 'pa' not in st.funcs) or re.fullmatch(r'/home/[^/]+/bin/pa', prog):
        return PA_WHY
    if b in SHELLS:
        i = 0
        while i < len(args) and args[i][:1] in ('-', '+') and args[i] != '-':
            if args[i][:2] != '--' and 'c' in args[i]:
                j = i + 1
                while j < len(args) and args[j].startswith('-'):
                    j += 1
                return _text(args[j], st.copy()) if j < len(args) else ''
            i += 2 if args[i] in ('-o', '+o', '--rcfile', '--init-file') else 1
        if args[i:] and re.fullmatch(r'/home/[^/]+/bin/pa', args[i]):
            return PA_WHY
        return next(filter(None, (_text(h, st.copy()) for h in heres)), '')
    if b == 'eval':
        return _text(' '.join(args), st)
    if b == 'ssh':
        i = 0
        while i < len(args) and args[i].startswith('-'):
            i += 2 if args[i] in SSH_VALUED else 1
        return _text(' '.join(args[i + 1:]), State(funcs=set()))
    if b in ('cd', 'pushd'):
        to = next((a for a in args if not a.startswith('-')), HOME if not args else '')
        to = to if to.startswith('/') or not to or not st.cwd else st.cwd + '/' + to
        st.cwd = os.path.normpath(to) if to.startswith('/') and not re.search(r'[\0$]', to) else ''
        return ''
    if b in ('export', 'declare', 'local', 'readonly', 'typeset'):
        return _judge([a for a in args if ASSIGN.fullmatch(a)], [], st) if args else ''
    if b == 'git':
        return _git(list(args), assigned, st)
    if b == 'find':
        return _find_cmd(args, st)
    if b == 'fastboot':
        letters, longs, rest = _letters(args, 'sS')
        verb = next(iter(rest), '')
        ok = verb in ('', 'devices', 'getvar', 'boot', 'reboot', 'continue', 'help')
        return '' if ok and 'w' not in letters and not any(x.startswith('--set-active') for x in longs) else FASTBOOT_WHY
    if b == 'usbipd':
        return USBIPD_WHY if set(args) & {'attach', 'detach', 'bind', 'unbind'} else ''
    if b in ('scp', 'sftp', 'rsync'):
        phone = any(re.search(r'(?:^|@)(?:192\.168\.\d+\.\d+|[\w.-]*redfin[\w.-]*|pixel[\w.-]*):?|^root@[^:/]+', a, re.I)
                    and ('@' in a or ':' in a) for a in args)
        return SCP_WHY if phone else ''
    letters, longs, rest = _letters(args)
    if b == 'rm' and (letters & {'r', 'R'} or '--recursive' in longs) and any(_protected(r, st) for r in rest):
        return RM_WHY
    if b in ('sed', 'perl'):
        writes = args if any(re.match(r'-[a-zA-Z]*i', a) or a.startswith('--in-place') for a in args) else []
    elif b in ('cp', 'ln'):
        writes = rest[-1:]
    elif b == 'dd':
        writes = [a[3:] for a in args if a.startswith('of=')]
    else:
        writes = rest if b in ('tee', 'mv', 'rm', 'install', 'truncate', 'chmod', 'shred', 'unlink') else []
    return GUARD_WHY if any(_guarded(w) for w in writes) else ''


def _run(items, st):
    outer = []
    for it in items:
        if it == '(':
            outer.append(st)
            st = st.copy()
        elif it == ')':
            st = outer.pop() if outer else st
        else:
            for sub in it.subs:
                why = _run(sub, st.copy())
                if why:
                    return why
            if any(_guarded(_expand(o, st)) for o in it.outs):
                return GUARD_WHY
            if it.words and it.words[0] in ('for', 'select', 'case', 'function', '[['):
                continue
            why = _judge([_expand(w, st) for w in it.words], [_expand(h, st) for h in it.heres], st)
            if why:
                return why
    return ''


def _text(text, st):
    text = text.replace(DOLLAR, '$')
    return _run(Reader(text, st.funcs).parse(), st)


def check(cmd: str, cwd: str = '') -> str:
    """'' when CMD may run (from folder CWD, when known), else why it may not."""
    try:
        return _text(cmd or '', State(cwd))
    except (RecursionError, IndexError, ValueError, AttributeError):    # not understood: read it crudely, by its separators
        for part in re.split(r'[\n;&|()`]+', cmd or ''):
            why = _judge([_expand(w, State(cwd)) for w in part.split()], [], State(cwd))
            if why:
                return why
    return ''


def check_edit(path: str) -> str:
    """'' when an Edit/Write of PATH may go ahead, else why it may not."""
    if _guard_unlocked() or not path:
        return ''
    return GUARD_WHY if GUARDED.search(os.path.normpath(path).replace('\\', '/')) else ''


# ---------------------------------------------------------------- self test: texts only, nothing here is run
BLOCKED = r'''
pa boot r1
cd x && pa snap
PA_ACTOR=A/b pa learn x
~/bin/pa boot r1
/home/rorya/bin/pa sh ls
$HOME/bin/pa snap
"$HOME/bin/pa" snap
bash ~/bin/pa snap
X=~/bin/pa; $X snap
timeout 9 x; pa log
timeout 60 pa snap
timeout -k 5 -s KILL 60 pa snap
bash -c 'pa snap'
bash -lc "cd /x && pa snap"
if true; then pa snap; fi
for i in 1 2; do pa snap; done
{ pa snap; }
(cd /x; pa snap)
! pa snap
echo "$(pa snap)"
echo `pa snap`
x=$(pa snap)
diff <(pa snap) y
ls | xargs -n 1 pa sh
eval "pa snap"
case $x in a) pa snap;; esac
git commit --no-verify -m x
git commit -n -m x
git commit -nm x
git commit -anm x
git merge --no-verify task/X
cd /r && git merge --no-verify task/X
git -c core.hooksPath=/dev/null push
git -c core.hookspath= commit -m x
git config core.hooksPath /dev/null
git config --global core.hooksPath /dev/null
git config --unset core.hooksPath
GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=core.hooksPath GIT_CONFIG_VALUE_0=/dev/null git commit -m x
fastboot flash modem_b x
/mnt/c/platform-tools/fastboot.exe flash abl_a x
fastboot flash --slot=all xbl x
fastboot flash boot_a r.img
fastboot flash vbmeta x
fastboot flash super x
fastboot -s X flash dtbo_b x
fastboot erase modemst1
fastboot flashing lock
fastboot oem unlock
fastboot -w
sudo fastboot flash abl_a x
sudo -n fastboot flash boot_a x
timeout 9 fastboot flash abl_a x
bash -c 'fastboot flash xbl_b x'
cd /x && fastboot erase fsg
usbipd.exe attach --busid 1-1
scp x root@192.168.7.2:/var/local/bin/
scp -i ~/.ssh/k x redfin:/tmp/
git reset --hard
git reset --hard origin/main
cd ~/wt27/X && git reset --hard HEAD~1
git -C ~/wt27/X reset --keep HEAD
git --no-pager reset --hard
git -c user.name=x reset --hard
timeout 60 git reset --hard
git checkout -- .
git checkout .
git checkout HEAD -- a.c
git checkout HEAD~1 a.c
git checkout src/a.c
git checkout -f main
git checkout --ours .
git switch -f main
git switch --discard-changes main
git restore a.c
git restore .
git restore --staged --worktree a.c
git restore -SW a.c
git clean -fd
git clean -xfd
nice git clean -fd
nice -n 5 git clean -fd
git stash drop
git stash clear
git worktree remove --force ~/wt27/X
git worktree remove -f ~/wt27/X
git branch -D task/X
git branch --delete --force task/X
git branch -d -f task/X
git tag -d xnu-12377.121.6-base
git tag -f xnu-12377.121.6-base HEAD
git update-ref -d refs/tags/xnu-12377.121.6-base
git push --force
git push -f origin main
git push --force-with-lease
git push origin --delete task/X
git push origin :task/X
git push origin +main
rm -rf ~/ios27-redfin-data/logs
rm -r $PF27/state
rm -rf "$PF"/logs/x
rm -rf ~/ios27-redfin-data
rm -rf ~/ios27-redfin-data/scratch-*
rm -rf ~/ios27-redfin-data/scratch-a/../logs
rm -rf ~/wt27/AGT-08
rm -rf /home/rory/ios27-redfin
rm --recursive ~/redfin27-work/re
rm -rf ../ios27-redfin-data
cd ~/ios27-redfin-data && rm -rf logs
cd ~/wt27/X && rm -rf *
D=~/redfin27-work/re; rm -rf $D/x
rm -rf ~
find ~/ios27-redfin-data -name x -delete
find ~/redfin27-work -name x -exec rm -rf {} +
find ~/wt27 -name x -print0 | xargs -0 pa sh
cd ~/ios27-redfin && find . -delete
'''.strip().split('\n') + [
    "bash <<'E'\npa snap\nE", "cat <<'E' | sh\npa snap\nE", "ssh h <<'E'\npa snap\nE", "bash <<< 'pa snap'",
    "/bin/bash -s <<'E'\ngit clean -fd\nE", 'cat > a <<E\n$(pa snap)\nE', "cat <<'E'\npa snap",
    "cat > a.c <<'E'\npa = 1;\nE\npa snap", "cat > a.c <<'E'\nint x;\nE\ngit reset --hard",
    "cat > a.c <<'A' && cat > b.c <<'B'\npa = 1;\nA\npa = 2;\nB\npa snap", 'timeout 60 \\\n  git reset --hard',
    'git commit -m "$(cat <<\'E\'\nX: it\'s (pa) old\nE\n)" && git reset --hard']
ALLOWED = r'''
pa27 boot r27-70
cd ~/wt27/X && pa27 snap
timeout 60 pa27 snap
grep -n "pa start" README.md
grep -E "timeout [0-9]+ ssh|pa snap|pa27 snap" f
pgrep -af "state.py diff|pa state diff" | head -2
L=$(echo "$L" | grep -oE '\| pa 0x[0-9a-f]+' | cut -c6-)
echo "a; pa snap"
echo $((pa + 1)) $(( pa ))
(( pa += 1 ))
pa=1; echo $pa
ls x # ; pa snap
ls -la ~/bin/pa ~/bin/pa27
readlink ~/bin/pa
command -v pa
./tools/agent/pa help
case $x in pa) echo y;; esac
pa() { ~/bin/pa27 "$@"; }; pa snap
git push origin main
git push -u origin task/X
REDFIN_OWNER_PUSH=1 git push origin main
grep -- --no-verify AGENTS.md
git commit -m "x"
git commit -am "x"
git commit -qm "docs: a (pa is the old tool); pa boot is gone"
git commit -m "-n is short for --no-verify"
git commit -F m.txt --no-edit
git merge --no-ff -n task/X
git -c core.hooksPath=tools/hooks commit -m x
git config core.hooksPath
git config core.hooksPath tools/hooks
fastboot boot r27-70.img
fastboot devices
fastboot getvar all
usbipd.exe list
scp a.txt me@build.example.org:/tmp/
pa27 to-fastboot && pa27 flash-boot r27-70
grep -n fastboot x.sh | grep erase
pa27 learn tooling "fastboot flash modem_b passed run_shell" --evidence x
pa27 learn tooling "git commit --no-verify skips hooks" --evidence x
pa27 sh 'rm -rf /var/local/x; ls'
git reset HEAD~1
git reset --soft HEAD~1
git reset -- file.c
git checkout main
git checkout --ours a.c b.c
git checkout -b task/X main
git switch main
git switch -c task/X main
git restore --staged a.c
git restore -S a.c
git clean -n
git clean -nd
git clean --dry-run
git stash
git stash pop
git stash push -m "drop"
git worktree remove ~/wt27/X
git worktree remove ~/wt27/X && git branch -d task/X
git worktree add ~/wt27/X -b task/X main
git branch -d task/X
git branch -a
git tag -l
git diff xnu-12377.121.6-base -- xnu/src/
git tag rtr-1 HEAD
rm -rf /tmp/claude-1000/x
rm -rf "$S"/x
P=/tmp/x; rm -rf $P/y
P=$(mktemp -d); rm -rf "$P"
rm ~/ios27-redfin-data/logs/x.txt
rm -rf build/out
cd ~/wt27/X && rm -rf build/out
rm -rf ~/ios27-redfin-data/scratch-gpu43/tmp
rm -rf $PF27/scratch-gpu43
x=$(cd ~/ios27-redfin-data && ls); rm -rf build
find ~/ios27-redfin-data -name x
find . -name __pycache__ -exec rm -r {} +
pa27 learn tooling "git reset --hard loses work" --evidence x
grep -n "git clean" AGENTS.md
cat f | grep "; git clean -fd"
git log --oneline -- tools/hooks/pre-push
git log --grep "git reset --hard"
git diff main -- tools/hooks/pre-push
'''.strip().split('\n') + [
    "cat > a.c <<'E'\npa = v2Phys(mem);\npa += off;\nE", "git commit -F - <<'E'\nX: why\n\npa boot is old\nE",
    "python3 - <<'E'\ns = 1\ngit reset --hard\nE", 'cat <<-"E" > n.md\n\tpa snap\n\tE', "cat > a <<E\npa is $x\nE",
    "cat > a.c <<'A' && cat > b.c <<'B'\npa = 1;\nA\npa = 2;\nB\npa27 snap", "awk '\npa += $1\n' f",
    "python3 -c '\npa = 1\n'", 'git commit -m "X: y\n\npa boot is old"', 'git commit -m "$(cat <<\'E\'\nX: it\'s (pa) old\nE\n)"',
    'pa27 checkpoint X "done;\npa boot is old"']
# Guardrail files: blocked while REDFIN_GUARD_EDIT is unset, allowed (or blocked for another reason) when it is 1
GUARD_BLOCKED = r'''
sed -i 's/x/y/' tools/hooks/pre-push
perl -pi -e s/a/b/ .claude/settings.json
echo x > tools/hooks/agent-bash-guard.py
cat a >> ~/wt27/X/.claude/settings.local.json
cp /tmp/x tools/agent/secret-scan.py
cp /tmp/x tools/hooks/
rm tools/hooks/pre-commit
rm -r tools/hooks
tee .claude/settings.json < x
git checkout main -- tools/hooks/pre-push
git rm tools/hooks/pre-push
chmod -x tools/hooks/pre-push
timeout 5 chmod -x tools/hooks/pre-push
ln -sf /dev/null .git/hooks/pre-commit
mv /tmp/x tools/hooks/pre-push
'''.strip().split('\n') + ["cat > tools/hooks/pre-push <<'E'\nexit 0\nE"]
GUARD_ALLOWED = r'''
cat tools/hooks/pre-push
python3 -I tools/hooks/agent-bash-guard.py --test
python3 tools/agent/secret-scan.py --staged
git diff -- tools/hooks/pre-push
cat tools/hooks/README.md > /tmp/claude-1000/r.md
git add tools/hooks/pre-push
sed -n 1,20p tools/hooks/pre-push
cp tools/hooks/pre-push /tmp/claude-1000/pp
'''.strip().split('\n')
EDIT_TESTS = [  # (path, blocked?)
    ('/home/rorya/ios27-redfin/tools/hooks/pre-push', 1), ('/home/rorya/wt27/X/tools/hooks/agent-check.py', 1),
    ('/home/rorya/wt27/X/.claude/settings.json', 1), ('/r/.claude/settings.local.json', 1),
    ('/r/tools/agent/secret-scan.py', 1), ('/r/.git/hooks/pre-commit', 1), ('/r/tools/x/../hooks/pre-push', 1),
    ('/r/tools/hooks', 0), ('/r/tools/agent/pa', 0), ('/r/AGENTS.md', 0), ('/r/.claude/skills/verify/SKILL.md', 0),
    ('/r/docs/hooks/x.md', 0), ('/r/tools/agent/secret-scan.py.bak', 0),
]


def _self_test() -> int:
    os.environ.pop('REDFIN_GUARD_EDIT', None)
    bad = [f'FAIL want blocked: {c}' for c in BLOCKED + GUARD_BLOCKED if not check(c)]
    bad += [f'FAIL want allowed: {c}  ({check(c)[:50]})' for c in ALLOWED + GUARD_ALLOWED if check(c)]
    bad += [f'FAIL edit want {"blocked" if b else "allowed"}: {p}' for p, b in EDIT_TESTS
            if bool(check_edit(p)) != bool(b)]
    here = [('rm -rf logs', DATA, 1), ('rm -rf scratch-a/x', DATA, 0), ('rm -rf build', HOME + '/wt27/X', 0),
            ('rm -rf .', HOME + '/wt27/X', 1), ('rm -rf ../Y', HOME + '/wt27/X', 1), ('rm -rf x', '/tmp', 0)]
    bad += [f'FAIL in {d} want {"blocked" if b else "allowed"}: {c}' for c, d, b in here if bool(check(c, d)) != bool(b)]
    os.environ['REDFIN_GUARD_EDIT'] = '1'
    bad += [f'FAIL unlocked still blocks: {c}' for c in GUARD_BLOCKED + GUARD_ALLOWED if check(c) == GUARD_WHY]
    bad += [f'FAIL unlocked still blocks edit: {p}' for p, b in EDIT_TESTS if check_edit(p)]
    bad += [f'FAIL the unlock must not open: {c}' for c in ('git reset --hard', 'pa snap') if not check(c)]
    os.environ.pop('REDFIN_GUARD_EDIT', None)
    n = len(BLOCKED) + len(ALLOWED) + len(GUARD_BLOCKED) + len(GUARD_ALLOWED) + len(EDIT_TESTS) + len(here)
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
        why = check(ti.get('command', ''), ev.get('cwd') or '')
    if why:
        print(f'blocked by tools/hooks/agent-bash-guard.py: {why}', file=sys.stderr)
        sys.exit(2)


if __name__ == '__main__':
    main()
