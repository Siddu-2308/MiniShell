# MiniShell development roadmap

Each phase builds on the previous one. Run the cumulative test suite after each milestone. Keep the shell single-threaded so that process ownership, descriptor lifetime and signal delivery can be reasoned about together.

| Phase | Deliverable | Verification gate |
| --- | --- | --- |
| 1 · Basic shell | C++17 build, prompt and non-interactive input, lexer and parser, environment, parent built-ins, fork/exec/wait | Parser unit tests and black-box checks for arguments, exit status, directory changes and errors |
| 2 · IPC | Quoting and escaping, arbitrary pipelines, ordered file redirection, descriptor ownership | Quoted strings, empty arguments, large producers, EOF, redirection precedence, failure recovery and descriptor reuse |
| 3 · Process management | Process groups, terminal handoff, asynchronous reaping, jobs, fg, bg, kill and wait | Concurrent jobs, process states under /proc, real pseudoterminal signals, stop/resume and terminal recovery |
| 4 · Interactive tools and scripts | History, completion, aliases, globbing, conditionals, scripts, prompt, timing and status | Isolated interactive sessions, script fixtures, expansion and comparison with Bash |

## Release checks

- Exercise the full suite in optimized and sanitizer builds.
- Record reproducible timing samples against Bash with matching workloads.
- Document the architecture, failure modes, scope and interview questions.
- Run the advertised commands from a clean Git checkout and check the CI recipe.
