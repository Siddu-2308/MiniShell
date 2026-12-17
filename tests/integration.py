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

    def test_status(self):
        self.shell("exit 41\necho bad", 41)
        self.shell("false\nexit", 1)
        self.assertEqual(self.shell("no_such_command_42\necho $?").stdout, "127\n")
        self.shell("echo 'oops", 2)
        self.shell("/tmp", 126)


if __name__ == "__main__":
    unittest.main(verbosity=2)
