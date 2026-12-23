#!/usr/bin/env python3
"""AGT-09: ctx.py reports each file once, takes the refs it prints, and keeps the deprecated commands working."""
import os, subprocess, sys, tempfile, unittest

CTX = os.path.join(os.path.dirname(os.path.realpath(__file__)), 'ctx.py')
SRC = '''static int sweet_t_on = %d;
SYSCTL_INT(_kern, OID_AUTO, sweet_t_on, CTLFLAG_RW, &sweet_t_on, 0, "TEST: a switch");
int
sweet_t_fn(int a)
{
	return a;
}
%s'''


class Ctx(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.repo = os.path.join(cls.tmp.name, 'repo')
        cls.f = 'xnu/src/bsd/dev/sweet_t.c'
        os.makedirs(os.path.join(cls.repo, os.path.dirname(cls.f)))
        cls.git('init', '-q', '-b', 'main')
        for branch, val, extra in (('old', 1, ''), ('main', 2, 'int sweet_t_two(void)\n{\n\treturn sweet_t_fn(2);\n}\n')):
            with open(os.path.join(cls.repo, cls.f), 'w') as f: f.write(SRC % (val, extra))
            cls.git('add', '-A'); cls.git('commit', '-q', '-m', branch)
            if branch == 'old': cls.git('branch', 'old')

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    @classmethod
    def git(cls, *a):
        subprocess.run(['git', '-C', cls.repo, '-c', 'user.name=t', '-c', 'user.email=t@t', '-c', 'core.hooksPath=/dev/null', *a],
                       check=True, capture_output=True)

    def ctx(self, *a):
        env = {**os.environ, 'CTX_REPO': self.repo, 'HOME': self.tmp.name, 'PF': self.tmp.name, 'PF27': self.tmp.name}
        return subprocess.run([sys.executable, CTX, *a], env=env, capture_output=True, text=True)

    def test_refs_counts_a_file_once(self):
        o = self.ctx('refs', 'sweet_t_fn', '--ref', 'old', '--ref', 'main').stdout
        self.assertIn('1 hits in 1 files', o)
        self.assertIn('differs in: int (1 file)', o.replace('main (', 'int ('))

    def test_symbol_only_on_a_later_ref_is_found(self):
        o = self.ctx('find', 'sweet_t_two', '--ref', 'old', '--ref', 'main').stdout
        self.assertIn('1 definition line(s)', o)

    def test_find_missing(self):
        self.assertIn('no definition', self.ctx('find', 'sweet_nope', '--ref', 'main').stdout)

    def test_ref_prefix(self):
        self.assertIn('return a;', self.ctx('show', f'old:{self.f}:sweet_t_fn').stdout)
        self.assertIn('sweet_t_two', self.ctx('outline', f'main:{self.f}').stdout)
        self.assertIn('lines 3-4 of', self.ctx('show', f'{self.f}:3-4', '--ref', 'main').stdout)

    def test_sysctl_first_ref_wins(self):
        for refs, val in ((('old', 'main'), '1'), (('main', 'old'), '2')):
            o = self.ctx('sysctl', 'sweet_t_on', '--ref', refs[0], '--ref', refs[1]).stdout
            self.assertRegex(o, rf'kern\.sweet_t_on\s+{val}\s+TEST')

    def test_deprecated_still_run(self):
        for c in ('patches', 'notes'):
            r = self.ctx(c, '--ref', 'main')
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn('deprecated', r.stderr)
            self.assertNotIn('deprecated', r.stdout)


if __name__ == '__main__':
    unittest.main()
