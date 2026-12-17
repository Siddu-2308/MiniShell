"""Run MiniShell as a black box. Only the Python standard library is needed."""
import os
import pty
import select
import signal
import time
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


    def test_background(self):
        script = "".join(f"echo {i} | cat >part{i} &\n" for i in range(24))
        result = self.shell(script + "wait\njobs\n")
        self.assertEqual(result.stdout, "")
        for i in range(24):
            self.assertEqual((self.home / f"part{i}").read_text(), f"{i}\n")
        self.shell("false & wait %1", 1)
        self.assertEqual(self.shell("cat & wait\necho alive").stdout, "alive\n")

    def test_job_signals(self):
        result = self.shell("sleep 30|cat & jobs\nkill -TERM %1\nwait %1", 143)
        self.assertIn("[1] Running", result.stdout)
        for command in ["fg", "bg %2", "kill %404", "wait %9"]:
            self.shell(command, 1)
        for command in ["kill -1", "kill 0", "kill -BAD %1"]:
            self.shell(command, 2)

    def test_idle_reaping(self):
        with subprocess.Popen([SHELL], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, text=True, cwd=self.home,
                              env=self.env) as process:
            try:
                process.stdin.write("true & " * 32 + "echo launched\n")
                process.stdin.flush()
                self.assertTrue(select.select([process.stdout], [], [], 4)[0])
                self.assertEqual(process.stdout.readline(), "launched\n")
                children = Path(f"/proc/{process.pid}/task/{process.pid}/children")
                eventually(lambda: children.read_text().strip() == "")
                self.assertIsNone(process.poll())
            finally:
                process.communicate("exit\n", timeout=4)
        self.assertEqual(process.returncode, 0)


def eventually(predicate, timeout=4):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(0.01)
    raise AssertionError(f"timed out waiting for {predicate}")


class Terminal:
    """Run a session leader with a real controlling terminal and line discipline."""
    def __init__(self, home):
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            os.chdir(home)
            os.environ.update(HOME=str(home), LC_ALL="C", TERM="dumb", NO_COLOR="1")
            os.execv(SHELL, [SHELL])
        self.pending = b""
        self.expect(b"$ ")

    def send(self, data):
        os.write(self.fd, data)

    def expect(self, marker, timeout=5):
        deadline = time.monotonic() + timeout
        while marker not in self.pending:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([self.fd], [], [], remaining)[0]:
                raise AssertionError(f"expected {marker!r}, saw {self.pending!r}")
            data = os.read(self.fd, 4096)
            if not data:
                raise AssertionError("terminal closed")
            self.pending += data
        end = self.pending.index(marker) + len(marker)
        result, self.pending = self.pending[:end], self.pending[end:]
        return result

    def command(self, line):
        self.send(line + b"\n")
        return self.expect(b"$ ")

    def close(self):
        try:
            self.send(b"\x03")
            time.sleep(0.03)
            self.send(b"exit 0\n")
            eventually(lambda: os.waitpid(self.pid, os.WNOHANG)[0] == self.pid)
        except (OSError, AssertionError):
            try:
                os.kill(self.pid, signal.SIGKILL)
                os.waitpid(self.pid, 0)
            except ProcessLookupError:
                pass
            raise
        finally:
            os.close(self.fd)


class TerminalTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.home = Path(temp.name)
        self.tty = Terminal(self.home)
        self.addCleanup(self.tty.close)

    def test_stop_resume_interrupt_pipeline(self):
        tty = self.tty
        tty.send(b"sleep 30 | cat\n")
        eventually(lambda: os.tcgetpgrp(tty.fd) != tty.pid)
        group = os.tcgetpgrp(tty.fd)
        tty.send(b"\x1a")
        self.assertIn(b"[1] Stopped", tty.expect(b"$ "))
        self.assertEqual(os.tcgetpgrp(tty.fd), tty.pid)
        self.assertIn(b"Stopped", tty.command(b"jobs"))
        self.assertIn(b"Running", tty.command(b"bg %1"))
        tty.send(b"fg %1\n")
        eventually(lambda: os.tcgetpgrp(tty.fd) == group)
        tty.send(b"\x03")
        tty.expect(b"$ ")
        self.assertEqual(os.tcgetpgrp(tty.fd), tty.pid)
        self.assertIn(b"\r\n130\r\n", tty.command(b"echo $?"))
        self.assertNotIn(b"[1]", tty.command(b"jobs"))

    def test_background_tty_read(self):
        tty = self.tty
        tty.command(b"cat &")
        tty.expect(b"Stopped")
        tty.expect(b"$ ")
        tty.send(b"fg\n")
        eventually(lambda: os.tcgetpgrp(tty.fd) != tty.pid)
        tty.send(b"terminal data\n")
        tty.expect(b"terminal data\r\nterminal data\r\n")
        tty.send(b"\x04")
        tty.expect(b"$ ")

    def test_idle_signals_and_notification(self):
        tty = self.tty
        tty.send(b"echo wrong")
        time.sleep(0.03)
        tty.send(b"\x03")
        tty.expect(b"$ ")
        self.assertIn(b"\r\n130\r\n", tty.command(b"echo $?"))
        tty.command(b"sleep 0.1 &")
        tty.expect(b"Done")
        tty.expect(b"$ ")
        self.assertIn(b"\r\nok\r\n", tty.command(b"echo ok"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
