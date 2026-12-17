"""Run MiniShell as a black box. Only the Python standard library is needed."""
import os
import pty
import resource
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

    def test_partial_pipeline_cleanup(self):
        # Standard fds, event pipe, launch gate and one data pipe fit. The
        # next pipe fails after the first fork. That child must be reaped.
        def limit_fds():
            resource.setrlimit(resource.RLIMIT_NOFILE, (9, 9))

        result = subprocess.run([SHELL, "-c", "sleep 30|cat|cat; echo $?; echo recovered"],
                                text=True, capture_output=True, input="", timeout=4,
                                cwd=self.home, env=self.env, preexec_fn=limit_fds)
        self.assertIn("Too many open files", result.stderr)
        self.assertEqual(result.stdout, "1\nrecovered\n")
        self.assertEqual(result.returncode, 0)

    def test_full_device(self):
        result = self.shell("echo broken >/dev/full; echo $?; echo ok")
        self.assertEqual(result.stdout, "1\nok\n")
        self.assertIn("write failed", result.stderr)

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


    def test_chain(self):
        code = ("false && echo wrong >never || echo recovered=$?; true || false && echo yes; "
                "export NAME=mini && echo $NAME; false && echo ${BAD!}; echo $?; "
                "exit 17; echo wrong")
        result = self.shell(code, 17, command=True)
        self.assertEqual(result.stdout, "recovered=1\nyes\nmini\n1\n")
        self.assertFalse((self.home / "never").exists())
        self.assertFalse(result.stderr)
        for bad in ["a &&", "true ||| false", "a; ; b", "echo x && c &", "&& echo"]:
            self.shell(bad, 2, command=True)

    def test_alias(self):
        result = self.shell("alias hi='echo hello'; alias say=hi; say world|tr a-z A-Z\n"
                            "alias echo='echo prefix'; echo now; unalias echo; echo plain\n"
                            "alias hi; unalias hi; hi", 127)
        self.assertEqual(result.stdout, "HELLO WORLD\nprefix now\nplain\nhi=echo hello\n")
        self.shell("alias a=b; alias b=a; a", 2)
        self.shell("alias bad='echo a | cat'", 2)

    def test_glob(self):
        for name in ["a.txt", "b.txt", "b.tmp", "c.txt", "space here", "*literal"]:
            (self.home / name).touch()
        result = self.shell(r"""echo [ab].txt ?.tmp *.none \* '*.txt' "*"*
printf '%s\n' s*
echo ~/a.txt
export X='*.txt'; echo "$X" $X""")
        self.assertEqual(result.stdout, "a.txt b.txt b.tmp *.none * *.txt *literal\n"
                         f"space here\n{self.home}/a.txt\n*.txt a.txt b.txt c.txt\n")
        self.shell("echo nope >*.txt", 2)
        self.assertFalse((self.home / "a.txt").read_text())

    def test_timing_status(self):
        result = self.shell("time echo a | grep z; echo $?")
        self.assertRegex(result.stderr, r"elapsed [0-9.e+-]+ ms")
        self.assertEqual(result.stdout, "1\n")
        self.shell("time", 2)
        self.shell("time sleep 1 &", 2)

    def test_script(self):
        script = self.home / "demo.msh"
        script.write_text("# script\nexport LABEL='test file'\necho \"$LABEL\"; cat\nexit 23\necho bad\n")
        result = subprocess.run([SHELL, script], cwd=self.home, env=self.env, input="stdin\n",
                                text=True, capture_output=True, timeout=5)
        self.assertEqual(result.returncode, 23, result)
        self.assertEqual(result.stdout, "test file\nstdin\n")
        self.assertFalse((self.home / ".minishell_history").exists())
        self.assertEqual(self.shell("echo a\necho b", command=True).stdout, "a\nb\n")
        self.assertEqual(self.shell("head -n1\ndata\n").stdout, "data\n")

    def test_bash_common_subset(self):
        cases = [
            r"""printf '<%s>\n' "two words" 'a|b' escaped\ space ''""",
            "export TEST=abc; echo $TEST; unset TEST; echo \"$TEST\"",
            "echo a>file; echo b>>file; cat <file | tr a-z A-Z | sort -r",
            "false && echo skip || echo ok; true || echo x && echo y",
            "false | true; echo $?; true | false",
            "touch one.c two.c; echo *.c '*.c' ??x",
            "cd /; pwd; echo $PWD",
            "exit 19",
        ]
        for source in cases:
            with self.subTest(source=source):
                bash = subprocess.run(["bash", "--noprofile", "--norc", "-c", source],
                                      capture_output=True, text=True, input="", env=self.env,
                                      cwd=self.home, timeout=5)
                ours = self.shell(source, bash.returncode, command=True)
                self.assertEqual((ours.stdout, ours.stderr), (bash.stdout, bash.stderr))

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

    def test_terminate_stopped_group(self):
        result = self.shell("sleep 30|cat & kill -STOP %1; wait %1; jobs; kill %1; wait %1", 143)
        self.assertIn("[1] Stopped", result.stdout)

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
            os.environ.pop("MINISHELL_PROMPT", None)
            os.environ.pop("MINISHELL_HISTORY", None)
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
            def exited():
                pid, status = os.waitpid(self.pid, os.WNOHANG)
                if pid:
                    if status != 0:
                        raise AssertionError(f"shell exited with wait status {status}")
                    return True
                return False
            eventually(exited)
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

    def test_editing_and_completion(self):
        (self.home / "unique file.txt").write_text("contents\n")
        tty = self.tty
        tty.send(b"cat uniq\t\n")
        tty.expect(b"\r\ncontents\r\n")
        tty.expect(b"$ ")
        tty.command(b"alias zzminitest='echo completed'")
        tty.send(b"zzmini\t\n")
        tty.expect(b"\r\ncompleted\r\n")
        tty.expect(b"$ ")
        tty.send(b"echo ac\x1b[Db\n")
        tty.expect(b"\r\nabc\r\n")
        tty.expect(b"$ ")
        tty.send(b"\x1b[A\n")
        tty.expect(b"\r\nabc\r\n")
        tty.expect(b"$ ")

    def test_history_sessions(self):
        self.tty.command(b"echo remembered")
        self.tty.command(b" echo private")
        history = self.home / ".minishell_history"
        self.assertEqual(history.stat().st_mode & 0o777, 0o600)
        self.assertEqual(history.read_text(), "echo remembered\n")
        other = Terminal(self.home)
        self.addCleanup(other.close)
        self.assertIn(b"1  echo remembered", other.command(b"history"))

    def test_prompt(self):
        tty = self.tty
        tty.send(b"prompt 'test %d [%?] > '\n")
        tty.expect(b"test ~ [0] > ")
        tty.send(b"false\n")
        tty.expect(b"test ~ [1] > ")
        tty.command(b"prompt --reset")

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
