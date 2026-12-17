"""Run MiniShell as a black box. Only the Python standard library is needed."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SHELL = str(Path(sys.argv.pop(1)).resolve())


class ShellTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.home = Path(temp.name)
        self.env = dict(os.environ, HOME=temp.name, LC_ALL="C", PWD=temp.name)

    def shell(self, source, code=0, command=False):
        result = subprocess.run([SHELL] + (["-c", source] if command else []),
                                input="" if command else source, text=True,
                                capture_output=True, cwd=self.home, env=self.env, timeout=8)
        self.assertEqual(result.returncode, code, result)
        return result

    def test_basic(self):
        self.assertEqual(self.shell("echo hello\n/usr/bin/printf ok").stdout, "hello\nok")
        self.assertIn("cd", self.shell("help", command=True).stdout)

    def test_cd(self):
        result = self.shell("mkdir d\ncd d\npwd\ncd -\necho $PWD\ncd nowhere\necho $?")
        self.assertEqual(result.stdout, f"{self.home}/d\n{self.home}\n{self.home}\n1\n")
        self.assertIn("nowhere", result.stderr)

    def test_env(self):
        result = self.shell("export MSG='a b'\nprintenv MSG\necho ${MSG}!\nunset MSG\necho x$MSG")
        self.assertEqual(result.stdout, "a b\na b!\nx\n")
        self.shell("export 9bad=x", 2)

    def test_quotes(self):
        result = self.shell(r"""printf '[%s]\n' "a | b" '' c\ d '>' "a"b \$HOME a\|b""")
        self.assertEqual(result.stdout, "[a | b]\n[]\n[c d]\n[>]\n[ab]\n[$HOME]\n[a|b]\n")

    def test_pipes(self):
        self.assertEqual(self.shell("seq 1 200000|cat|cat|wc -l").stdout.strip(), "200000")
        self.assertEqual(self.shell("yes|head -n 1").stdout, "y\n")
        self.assertEqual(self.shell("echo hello|tr a-z A-Z").stdout, "HELLO\n")
        self.shell("false|true")
        self.shell("true|false", 1)
        self.assertEqual(self.shell("cd /|cat\npwd").stdout, f"{self.home}\n")

    def test_redirect(self):
        result = self.shell("echo one>'a b'\necho two>>'a b'\ncat<'a b'|tr a-z A-Z>out\n"
                            "echo three>empty>last\ncat out last\necho restored")
        self.assertEqual(result.stdout, "ONE\nTWO\nthree\nrestored\n")
        self.assertEqual((self.home / 'empty').read_text(), "")
        self.assertEqual(self.shell("echo hidden>out|wc -c").stdout.strip(), "0")

    def test_bad_redirect_and_recovery(self):
        result = self.shell("echo oops>out<missing\necho $?\necho ok")
        self.assertIn("missing", result.stderr)
        self.assertEqual(result.stdout, "1\nok\n")
        self.shell("cat <missing", 1)
        for line in ["cat |", "echo > >file", "echo | | cat", "| pwd"]:
            self.shell(line, 2)

    def test_descriptor_reuse(self):
        result = self.shell("echo x >out\n" * 400 + "cat <out|cat")
        self.assertEqual(result.stdout, "x\n")
        self.assertFalse(result.stderr)

    def test_status(self):
        self.shell("exit 41\necho bad", 41)
        self.shell("false\nexit", 1)
        self.assertEqual(self.shell("no_such_command_42\necho $?").stdout, "127\n")
        self.shell("echo 'oops", 2)
        self.shell("/tmp", 126)


if __name__ == "__main__":
    unittest.main(verbosity=2)
