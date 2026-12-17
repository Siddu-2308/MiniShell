# MiniShell — A Custom Linux Shell in C++

![MiniShell terminal banner showing a Linux pipeline that counts three lines](docs/minishell-banner.svg)

A C++17 command interpreter for Linux with concurrent pipelines, terminal job control and a small line editor. The shell parses and executes commands itself using POSIX interfaces and the C++ standard library. Bash is used only in the test and benchmark harnesses.

[Quick demo](#quick-demo) · [Architecture](#architecture) · [Tests](#verification) · [Benchmarks](benchmarks/README.md) · [Interview guide](CODE_WALKTHROUGH.md) · [Roadmap](ROADMAP.md)

## Build and run

From a checkout on Ubuntu, install the toolchain if needed. Python 3.10 or newer, Bash and ordinary Linux utilities support the test and benchmark tools.

```sh
sudo apt update
sudo apt install build-essential git python3 bash coreutils grep
make -j4
./minishell
```

Run a one-liner, read commands from standard input, or pass a script file. A script has its own input descriptor, so the commands in it can still read standard input.

```sh
./minishell -c 'printf "%s\n" red blue red | sort | uniq -c'
printf 'pwd\necho hello\n' | ./minishell
./minishell examples/demo.msh
```

## Quick demo

Run **make demo** for a scripted tour. For an interview, try the following inside **./minishell** from the project root.

```console
mini ~/minishell $ export SUBJECT='process groups'
mini ~/minishell $ alias explain='echo Today we cover'
mini ~/minishell $ explain "$SUBJECT"
Today we cover process groups
mini ~/minishell $ printf '%s\n' red blue red | sort | uniq -c
      1 blue
      2 red
mini ~/minishell $ echo first > build/notes
mini ~/minishell $ echo second >> build/notes
mini ~/minishell $ cat < build/notes | tr a-z A-Z
FIRST
SECOND
mini ~/minishell $ false && echo skipped || echo "Recovered from $?"
Recovered from 1
mini ~/minishell $ echo include/*.hpp
include/fd.hpp include/history.hpp include/jobs.hpp include/parser.hpp include/shell.hpp
```

### Demonstrate job control

1. In a fresh session run **sleep 60 | cat**. Press **Ctrl+Z**. The terminal stops the pipeline and MiniShell prints a job number.
2. Run **jobs**, **bg %1**, then **fg %1**. Use the printed job number if it differs.
3. Press **Ctrl+C**. Run **echo $?** to see **130**, then **jobs** to confirm the job is gone.
4. Run **sleep 60 &**, then **kill %2**. The new job completes while the shell is at the prompt.
5. Run **time seq 1 200000 | wc -l**. The count goes to stdout and elapsed wall time goes to stderr.

## Command reference

| Area | Syntax and behavior |
| --- | --- |
| Built-ins | `help`, `pwd`, `cd [path]`, `cd -`, `echo [-n]`, `exit [code]`. A bare cd uses HOME. |
| Environment | `export KEY=value`, `unset KEY`, `$KEY`, `${KEY}`, `$$` for the shell PID, `$?` for the last status, `~/` for the home directory. |
| Arguments | Single quotes preserve literals. Double quotes allow parameter expansion. Backslash protects individual characters. Empty quoted arguments survive. |
| IPC | `a \| b \| c`, `< input`, `> output`, `>> log`. Redirections run left to right and can replace pipe endpoints. |
| Control flow | `a && b`, `a \|\| b`, `a ; b`, `pipeline &`. Logical operators have equal precedence and evaluate left to right. |
| Jobs | `jobs`, `fg [%n]`, `bg [%n]`, `wait [%n]`, `kill [-SIGNAL] %n` or `kill [-SIGNAL] PID`. An omitted fg/bg target selects the newest live job. |
| Signals | kill accepts TERM by default, HUP, INT, QUIT, KILL, CONT, STOP, TSTP or a positive signal number. The SIG prefix is optional. |
| Aliases | `alias ll='ls -la'`, `alias`, `alias ll`, `unalias ll`. Aliases are session-local command prefixes. |
| Paths | Unquoted `*`, `?` and bracket patterns expand to sorted matches. An unmatched pattern stays literal. |
| Timing | `time command` measures foreground execution after expansion, including time spent waiting for a pipeline. |
| Scripts | One command list per physical line. A hash at a word boundary begins a comment. An explicit exit ends the script. |

### Interactive controls

- **Tab** completes a command, alias, executable on PATH or a file path. A second Tab after common-prefix expansion lists matching names.
- **Up/Down** recall history. **Left/Right**, **Home/End**, **Ctrl+A/E**, **Backspace**, **Delete** and **Ctrl+U** edit the line. **Ctrl+D** exits on an empty line.
- **Ctrl+C** cancels the current input or interrupts a foreground job. **Ctrl+Z** suspends a foreground job.
- **history** lists up to 1,000 recent commands. Interactive sessions append to **~/.minishell_history**. A leading space omits a command from history. Set **MINISHELL_HISTORY** before startup to choose another file, or set it to an empty string to disable disk persistence. Stored commands are plain text.
- **prompt '%u %d [%?] $ '** shows the user, current directory and status. **%%** prints a percent sign. **prompt --reset** restores the default. Set **MINISHELL_PROMPT** before startup to persist a format in your environment. **NO_COLOR=1** disables default prompt colors.

## Architecture

```mermaid
flowchart TD
    A[Terminal editor] --> B[Shell control loop]
    H[History file] <--> A
    S[Script or command string] --> B
    B --> C[Lexer and parser]
    C --> D[Conditional lists and pipelines]
    D --> E[Expand aliases, parameters and globs]
    E --> F{Single foreground built-in?}
    F -->|Yes| G[Save streams, redirect, run and restore]
    F -->|No| I[Create pipes and fork each stage]
    I --> J[Set process group and terminal ownership]
    J --> K[Release children, dup2 and execvp or built-in]
    K --> L[Job table and waitpid]
    N[Signal handler and wake-up pipe] --> L
    L --> B
    G --> B
```

The parent retains only the previous pipe reader and the next pipe pair during launch. A separate startup pipe keeps children away from the terminal until their process group is ready. The signal handler wakes the main loop through a nonblocking pipe. The main loop owns all job state and reaps children even while waiting for keyboard input.

See [CODE_WALKTHROUGH.md](CODE_WALKTHROUGH.md) for a descriptor trace, complexity analysis, file guide, 50 interview answers and resume bullets.

## Verification

```sh
make test                         # C++ unit suite and 27 Python integration tests
make sanitize                     # AddressSanitizer and UndefinedBehaviorSanitizer
make sanitize DETECT_LEAKS=1      # also run LeakSanitizer where ptrace is allowed
make benchmark                    # 31 timed rounds per workload
make clean                        # remove generated build outputs
```

The tests use temporary directories and actual pseudoterminals. They exercise a 200,000-line pipeline, 24 background pipelines, idle reaping via /proc, signal delivery, terminal ownership, partial launch failure under a nine-descriptor limit, persistent history, completion and eight Bash comparisons. The [CI workflow](.github/workflows/ci.yml) runs tests, the demo, sanitizers with leak checks and a benchmark smoke test.

### Bash comparison and performance

The shared test cases compare stdout, stderr and exit status for quotes, environment updates, redirects, pipelines, chaining, wildcard expansion, directory changes and exit codes. MiniShell implements a deliberately small language. Bash offers additional syntax, expansion modes and interactive features.

The recorded run measured median startup at **0.994 ms** for MiniShell and **0.782 ms** for Bash. Ten three-stage pipelines took **27.697 ms** and **25.845 ms** respectively. See the [method, full results and raw samples](benchmarks/README.md) before drawing performance conclusions.

## Known limitations

- Linux-specific features include pipe2 and /proc-based tests. There is no full POSIX shell grammar, command substitution, subshell syntax, loops, functions, multiline quoting, here-documents, numbered descriptor redirection or pipefail.
- Unquoted variables keep embedded whitespace in one argument. Use export for assignments. Aliases accept words only. Background execution applies to a standalone pipeline. Conditional lists and timed pipelines cannot be backgrounded as a unit.
- The editor targets single-line, byte-oriented input on ANSI terminals. Wide characters, wrapped lines and completion within partially quoted or escaped paths have limited support.
- The history file grows by appending. The in-memory view is bounded. There is no startup file or history expansion language.
- Interactive completion notices retire finished jobs. In scripts use **wait** before exit when background work must finish. Running non-interactive jobs can outlive the shell. Interactive exit sends hangup and continue to remaining jobs.

## License

[MIT](LICENSE) · MiniShell Contributors
