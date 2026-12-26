#!/usr/bin/env python3
"""agent-check.py (AGT-08): the fast host checks, run for what changed, so an agent cannot stop with them failing.

  python3 tools/hooks/agent-check.py [DIR] [--all]   check the checkout holding DIR (default: here); --all runs
                                                     every check, not only those the changed paths call for
  python3 tools/hooks/agent-check.py --test          the built-in cases
  Claude Code hooks (.claude/settings.json):
    PostToolUse Edit|Write|NotebookEdit  --record: notes which checkout the edited file is in (per session)
    Stop                                 --stop:   checks every checkout this session edited; exit 2 + stderr sends
                                                   the failures back to the agent, which then fixes them

What runs, by the paths changed against main (committed on the branch, staged, unstaged or untracked):
  any .py under tools/, phone/ or installer/ -> compiles (syntax) | .sh -> bash -n | .json under .claude/ or state/ -> parses
  tools/hooks/agent-bash-guard.py or tools/mcp/ -> agent-bash-guard.py --test
  tools/agent/ or tools/mcp/ or tools/hooks/ -> tools/agent/test_*.py | installer/ -> pytest installer/tests
  xnu/src/ -> tools/xnu-diff-audit.py --check
  .claude/skills/*/SKILL.md -> name and description in the front matter | anything -> tools/validate-repo.py
All of it takes ~6 s; a tree whose state already passed is skipped (stamp in its git dir). After 3 failed Stop
attempts on the same tree the hook lets the agent stop and says so: the failure is still there, so say so in the
report. Phone checks are not here: .claude/skills/verify/SKILL.md.
"""
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile

PY = sys.executable or 'python3'
STATE = os.path.join(tempfile.gettempdir(), f'agent-check-{os.getuid()}')
MAX_TRIES = 3


def git(root, *args, check=False):
    r = subprocess.run(['git', '-C', root, *args], capture_output=True, text=True)
    if check and r.returncode:
        raise RuntimeError(r.stderr.strip())
    return r.stdout


def toplevel(path):
    d = path if os.path.isdir(path) else os.path.dirname(path) or '.'
    while d and not os.path.isdir(d):
        d = os.path.dirname(d)
    out = git(d, 'rev-parse', '--show-toplevel').strip() if d else ''
    # only checkouts of this repo (they all carry this file's checker); other repos are not ours to judge
    return out if out and os.path.isfile(os.path.join(out, 'tools/hooks/agent-check.py')) else ''


def changed(root):
    """Paths changed against main: the branch's commits since its merge-base, plus staged/unstaged/untracked."""
    paths = set()
    base = git(root, 'merge-base', 'HEAD', 'main').strip()
    if base:
        paths |= set(git(root, 'diff', '--name-only', base, 'HEAD').split('\n'))
    for line in git(root, 'status', '--porcelain=v1', '-uall').split('\n'):
        if line[3:]:
            paths.add(line[3:].split(' -> ')[-1].strip('"'))
    return sorted(p for p in paths if p)


def fingerprint(root):
    h = hashlib.sha256()
    for part in (git(root, 'rev-parse', 'HEAD'), git(root, 'status', '--porcelain=v1', '-uall'),
                 git(root, 'diff', 'HEAD')):
        h.update(part.encode())
    for line in git(root, 'ls-files', '--others', '--exclude-standard').split('\n'):
        f = os.path.join(root, line)
        if line and os.path.isfile(f) and os.path.getsize(f) < 4 << 20:
            with open(f, 'rb') as fh:
                h.update(line.encode() + fh.read())
    h.update(open(__file__, 'rb').read())
    return h.hexdigest()


def stamp_path(root):
    gd = git(root, 'rev-parse', '--absolute-git-dir').strip()
    return os.path.join(gd, 'agent-check.ok')


def plan(paths, everything=False):
    """[(label, argv or callable)] for these changed paths."""
    def has(rx):
        return everything or any(re.search(rx, p) for p in paths)
    steps = []
    py = [p for p in paths if p.endswith('.py') and re.match(r'(tools|phone|installer)/', p)]
    sh = [p for p in paths if p.endswith('.sh') or p in ('tools/agent/pa',)]
    js = [p for p in paths if p.endswith('.json') and re.match(r'(\.claude|state)/', p)]
    sk = [p for p in paths if re.fullmatch(r'\.claude/skills/[^/]+/SKILL\.md', p)]
    if py:
        steps.append(('python syntax', ('pysyntax', py)))
    if sh:
        steps.append(('bash -n', ('bashn', sh)))
    if js:
        steps.append(('json', ('json', js)))
    if sk:
        steps.append(('skill front matter', ('skill', sk)))
    if has(r'^tools/hooks/agent-bash-guard\.py$|^tools/mcp/'):
        steps.append(('agent-bash-guard --test', [PY, '-I', 'tools/hooks/agent-bash-guard.py', '--test']))
    if has(r'^tools/hooks/agent-check\.py$'):
        steps.append(('agent-check --test', [PY, '-I', 'tools/hooks/agent-check.py', '--test']))
    if has(r'^tools/(agent|mcp|hooks)/'):
        for t in sorted(os.listdir('tools/agent')) if os.path.isdir('tools/agent') else []:
            if re.fullmatch(r'test_\w+\.py', t):
                steps.append((t, [PY, '-I', f'tools/agent/{t}']))
    if has(r'^installer/') and os.path.isdir('installer/tests'):
        steps.append(('installer tests', [PY, '-m', 'pytest', '-q', 'installer/tests']))
    if has(r'^xnu/src/'):
        steps.append(('xnu-diff-audit --check', [PY, '-I', 'tools/xnu-diff-audit.py', '--check']))
    if (paths or everything) and os.path.isfile('tools/validate-repo.py'):
        steps.append(('validate-repo', [PY, '-I', 'tools/validate-repo.py']))
    return steps


def run_step(root, label, what):
    """'' on success, else a short failure text."""
    if isinstance(what, tuple):
        kind, files = what
        errs = []
        for f in files:
            full = os.path.join(root, f)
            if not os.path.isfile(full):
                continue          # deleted in the change
            try:
                if kind == 'pysyntax':
                    compile(open(full, 'rb').read(), f, 'exec')
                elif kind == 'json':
                    json.load(open(full))
                elif kind == 'bashn':
                    first = open(full, 'rb').readline()
                    if b'bash' in first or b'/sh' in first or f.endswith('.sh'):
                        r = subprocess.run(['bash', '-n', full], capture_output=True, text=True)
                        if r.returncode:
                            errs.append(r.stderr.strip())
                elif kind == 'skill':
                    head = open(full).read().split('\n---', 1)[0]
                    if not (head.startswith('---') and re.search(r'^name:\s*\S', head, re.M)
                            and re.search(r'^description:\s*\S', head, re.M)):
                        errs.append(f'{f}: front matter needs name: and description:')
            except (SyntaxError, ValueError, UnicodeDecodeError) as e:
                errs.append(f'{f}: {e}')
        return '\n'.join(errs)
    try:
        r = subprocess.run(what, cwd=root, capture_output=True, text=True, timeout=300,
                           env=dict(os.environ, PA_CAP_SKIP='1'))
    except subprocess.TimeoutExpired:
        return f'{label}: timed out after 300 s'
    if r.returncode == 0:
        return ''
    out = (r.stdout + r.stderr).strip().split('\n')
    return '\n'.join(out[-25:])


def check_root(root, everything=False):
    """(ok, report, skipped) for one checkout."""
    root = os.path.abspath(root)
    fp = fingerprint(root)
    sp = stamp_path(root)
    if not everything and os.path.isfile(sp) and open(sp).read().strip() == fp:
        return True, f'{root}: unchanged since the last pass', True
    paths = changed(root)
    cwd = os.getcwd()
    os.chdir(root)
    try:
        steps = plan(paths, everything)
    finally:
        os.chdir(cwd)
    fails = []
    for label, what in steps:
        err = run_step(root, label, what)
        if err:
            fails.append(f'--- {label} FAILED\n{err}')
    if fails:
        return False, f'{root}: {len(fails)} of {len(steps)} checks failed\n' + '\n'.join(fails), False
    with open(sp, 'w') as fh:
        fh.write(fp + '\n')
    return True, f'{root}: {len(steps)} checks passed ({", ".join(l for l, _ in steps) or "nothing changed"})', False


def session_file(sid):
    os.makedirs(STATE, mode=0o700, exist_ok=True)
    return os.path.join(STATE, re.sub(r'[^\w.-]', '_', sid or 'nosession') + '.roots')


def hook_record(ev):
    ti = ev.get('tool_input') or {}
    path = ti.get('file_path') or ti.get('notebook_path') or ''
    if not path:
        return 0
    root = toplevel(os.path.abspath(path))
    if root:
        f = session_file(ev.get('session_id'))
        roots = set(open(f).read().split('\n')) if os.path.isfile(f) else set()
        if root not in roots:
            with open(f, 'a') as fh:
                fh.write(root + '\n')
    return 0


def hook_stop(ev):
    f = session_file(ev.get('session_id'))
    roots = [r for r in (open(f).read().split('\n') if os.path.isfile(f) else []) if r and os.path.isdir(r)]
    bad = []
    for root in roots:
        ok, report, _ = check_root(root)
        if ok:
            continue
        tries_f = f'{f}.{hashlib.sha256(root.encode()).hexdigest()[:12]}.tries'
        fp = fingerprint(root)
        prev = open(tries_f).read().split() if os.path.isfile(tries_f) else []
        n = int(prev[1]) + 1 if len(prev) == 2 and prev[0] == fp else 1
        with open(tries_f, 'w') as fh:
            fh.write(f'{fp} {n}\n')
        if n > MAX_TRIES:
            print(f'agent-check: still failing after {MAX_TRIES} tries on an unchanged tree; letting you stop. '
                  f'Say in your report that these checks fail:\n{report}', file=sys.stderr)
            continue
        bad.append(report)
    if bad:
        print('agent-check (tools/hooks/agent-check.py): host checks fail for the files you changed. Fix them, '
              'or if a failure is not yours to fix, say so in your report.\n' + '\n'.join(bad), file=sys.stderr)
        return 2
    return 0


def self_test():
    """Builds a throwaway repo shaped like this one and runs the planner and the checks in it."""
    import shutil
    bad = []
    t = tempfile.mkdtemp(prefix='agent-check-test-')
    try:
        def sh(*a):
            subprocess.run(a, cwd=t, check=True, capture_output=True)
        sh('git', 'init', '-q', '-b', 'main')
        sh('git', 'config', 'user.email', 't@t'); sh('git', 'config', 'user.name', 't')
        sh('git', 'config', 'core.hooksPath', '/dev/null')
        os.makedirs(f'{t}/tools/hooks'); os.makedirs(f'{t}/tools/agent'); os.makedirs(f'{t}/.claude/skills/v')
        shutil.copy(__file__, f'{t}/tools/hooks/agent-check.py')
        open(f'{t}/tools/agent/ok.py', 'w').write('x = 1\n')
        sh('git', 'add', '-A'); sh('git', 'commit', '-qm', 'base')
        if toplevel(f'{t}/tools/agent/ok.py') != os.path.realpath(t) and toplevel(f'{t}/tools/agent/ok.py') != t:
            bad.append('toplevel did not find the checkout')
        ok, rep, _ = check_root(t)
        if not ok:
            bad.append('clean tree failed: ' + rep)
        open(f'{t}/tools/agent/bad.py', 'w').write('def (:\n')
        ok, rep, _ = check_root(t)
        if ok or 'python syntax' not in rep:
            bad.append('syntax error not caught: ' + rep)
        os.remove(f'{t}/tools/agent/bad.py')
        os.makedirs(f'{t}/installer', exist_ok=True)
        open(f'{t}/installer/bad.py', 'w').write('def (:\n')
        ok, rep, _ = check_root(t)
        if ok or 'python syntax' not in rep:
            bad.append('installer syntax error not caught: ' + rep)
        os.remove(f'{t}/installer/bad.py')
        open(f'{t}/.claude/skills/v/SKILL.md', 'w').write('---\nname: v\n---\nbody\n')
        ok, rep, _ = check_root(t)
        if ok or 'front matter' not in rep:
            bad.append('skill front matter not caught: ' + rep)
        open(f'{t}/.claude/skills/v/SKILL.md', 'w').write('---\nname: v\ndescription: d\n---\nbody\n')
        ok, rep, skipped = check_root(t)
        if not ok or skipped:
            bad.append('fixed tree did not pass: ' + rep)
        ok, rep, skipped = check_root(t)
        if not skipped:
            bad.append('unchanged tree was not skipped: ' + rep)
        sid = f'selftest-{os.getpid()}'
        hook_record({'session_id': sid, 'tool_input': {'file_path': f'{t}/tools/agent/x.py'}})
        open(f'{t}/tools/agent/x.py', 'w').write('def (:\n')
        codes = []
        for _ in range(MAX_TRIES + 1):
            import io, contextlib
            with contextlib.redirect_stderr(io.StringIO()):
                codes.append(hook_stop({'session_id': sid}))
        if codes != [2] * MAX_TRIES + [0]:
            bad.append(f'stop hook exit codes {codes}, want {[2] * MAX_TRIES + [0]}')
        for f in os.listdir(STATE):
            if f.startswith(sid):
                os.remove(os.path.join(STATE, f))
    finally:
        shutil.rmtree(t, ignore_errors=True)
    print('\n'.join(bad) if bad else 'agent-check self-test ok')
    return 1 if bad else 0


def main():
    args = sys.argv[1:]
    if args[:1] == ['--test']:
        return self_test()
    if args[:1] in (['--record'], ['--stop']):
        try:
            ev = json.load(sys.stdin)
        except ValueError:
            return 0
        try:
            return hook_record(ev) if args[0] == '--record' else hook_stop(ev)
        except Exception as e:          # a broken checker must not trap the agent; it reports and lets it stop
            print(f'agent-check: internal error, not checking: {e!r}', file=sys.stderr)
            return 0
    everything = '--all' in args
    dirs = [a for a in args if not a.startswith('--')] or ['.']
    rc = 0
    for d in dirs:
        root = toplevel(os.path.abspath(d))
        if not root:
            print(f'{d}: not a checkout of this repo')
            rc = 1
            continue
        ok, report, _ = check_root(root, everything)
        print(report)
        rc |= 0 if ok else 1
    return rc


if __name__ == '__main__':
    sys.exit(main())
