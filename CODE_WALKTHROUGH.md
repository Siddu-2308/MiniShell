# MiniShell code walkthrough

[Architecture](#architecture) · [File guide](#file-guide) · [POSIX interfaces](#posix-interfaces) · [Complexity](#complexity) · [Failure analysis](#failure-analysis) · [50 questions](#50-interview-questions) · [Resume](#resume-bullets)

## Architecture

MiniShell is a single-threaded command interpreter. A **Shell** owns the environment-facing built-ins, last status, command history, alias map and a **JobControl** instance. The main loop reads a line, parses the entire line, tests each conditional, expands only the selected pipelines and dispatches them. A foreground job temporarily owns the terminal. Background jobs remain in a table while the shell accepts more input.

The [architecture diagram](README.md#architecture) shows the component boundaries. Start reading at **main** and follow **Shell::runLine** into **Shell::execute**. Then read **JobControl::foreground** and **JobControl::waitFor** together.

### From input to execution

```text
line       = pipeline { separator pipeline } [ ";" | "&" ]
separator  = ";" | "&" | "&&" | "||"
pipeline   = [ "time" ] command { "|" command }
command    = one or more words and optional redirections, in source order
redirect   = ( "<" | ">" | ">>" ) word
```

Every command needs at least one non-redirection word. A timed pipeline or the final operand of a conditional cannot end with **&**. A standalone **&** ends the current pipeline and starts the next statement unconditionally. Empty lines and comment-only lines preserve the previous status.

Consider the following line.

```sh
export KIND=linux && printf '%s\n' "$KIND" 'a|b' | grep linux > matches || echo "failed $?"
```

1. **lex** recognizes operators outside quotes and escapes. It preserves raw spellings, including quotes on empty strings. The vertical bar inside **'a|b'** belongs to a word.
2. **parse** constructs three statements with conditions Always, Success and Failure. The middle statement has two commands. The output redirect belongs to grep. Malformed syntax rejects the line before any command runs.
3. **runLine** executes export in the parent. If successful, **expand** resolves aliases, then expands the middle pipeline with the new environment. The expanded text cannot introduce a new operator because lexing has finished.
4. The two external stages run in a common process group. grep's output goes to the file. When both stages finish, grep's exit code becomes the pipeline status.
5. The last echo runs only if the previous status is nonzero. The status in its argument is resolved just before dispatch. A skipped statement leaves the status unchanged, which gives **&&** and **||** their left-to-right behavior.

### Expansion and error boundaries

**expandWord** maintains the literal value and a second pattern for globbing. Quoted wildcard characters are escaped in the pattern. A mixed word such as `"*"*` starts with a literal asterisk followed by a wildcard. Single quotes suppress parameter substitution. Double quotes expand parameters while protecting wildcards. Unquoted variables can contribute wildcard characters. MiniShell deliberately keeps whitespace inside each variable value in the same argument.

A wildcard can produce multiple arguments. A redirection must produce exactly one path. An unmatched pattern keeps its original value. Aliases are parsed as argument prefixes, with quoted words preserved. Recursive expansion uses a visited set, a depth limit of 32 and a special case for a direct prefix such as **alias ls='ls -F'**.

A syntax error rejects the line. An expansion error sets status 2 on the selected pipeline and allows a following failure branch. Errors opening files or launching programs produce diagnostics on stderr. Scripts continue with the next line unless they reach **exit** or encounter an input error.

### Process and memory model

A standalone foreground built-in runs in the parent. **cd** must change the shell's directory, **export** must change its environment and **exit** must set its exit flag. A piped or background built-in runs in a child. Changes to that child's copy disappear on exit.

Linux normally implements fork with copy-on-write memory. Initially parent and child can share physical pages. A write creates a private copy when required. Open file descriptors are copied into a new descriptor table but refer to the same underlying open file descriptions. File offsets and some status flags can therefore be shared. Closing a descriptor decrements a reference count in the kernel.

For an external command the child builds a vector of pointers into stable argument strings and appends a null pointer. No string is resized while the pointers are used. A successful exec replaces the process image and retains its PID and process group. The kernel closes descriptors marked close-on-exec. If exec fails, the child prints an error and calls **_exit**, so the child cannot fall through to another shell loop or flush inherited C++ buffers twice.

The shell uses strings, vectors, maps and a deque for automatic storage management. Move-only **Fd** objects own descriptors. **SavedStreams** restores the parent's descriptors even after an early return. **EditMode** restores the original terminal settings when input ends. A local owner calls **globfree** even if constructing a result vector throws. Child paths that terminate via **_exit** rely on kernel descriptor cleanup and explicitly flush built-in output before exit.

### Descriptor trace

```sh
cat < input | tr a-z A-Z | wc -l >> counts
```

Let P and Q denote data pipes. Each has a read end and a write end. The startup pipe and the signal wake-up pipe are separate from these data paths.

| Process | Descriptor 0 | Descriptor 1 | Descriptor 2 |
| --- | --- | --- | --- |
| cat | input, opened read-only | P writer | inherited stderr |
| tr | P reader | Q writer | inherited stderr |
| wc | Q reader | counts, append mode | inherited stderr |
| Parent after launch | original stdin | original stdout | original stderr |

The parent creates P, forks cat, drops its copy of P's writer and keeps P's reader. It then creates Q, forks tr and drops P's reader and Q's writer. Finally it forks wc and drops Q's reader. Each child maps the necessary endpoints with **dup2**, closes the originals, then applies explicit redirection. This order lets **echo x >file | wc -c** write to the file while wc receives EOF.

A pipe is a bounded kernel buffer. A writer can block when it fills. The parent launches every stage before waiting. A reader receives EOF after the buffer drains and **all** copies of the write end close. An extra writer in the parent can make a pipeline hang. If all readers disappear, a writer normally receives SIGPIPE. MiniShell restores default SIGPIPE handling in children so **yes | head -n 1** finishes cleanly.

For a parent built-in, **SavedStreams::save** duplicates only the streams affected by redirection. Redirection files open left to right. **echo x >a >b** creates or truncates both files and writes to b. **finishOutput** flushes before descriptors are restored. File side effects already performed survive an error in a later redirect.

### Launch and job control

```mermaid
sequenceDiagram
    participant S as Shell
    participant T as Terminal
    participant P as Pipeline group
    S->>S: Create startup pipe and data pipes as needed
    S->>P: Fork each stage
    P->>P: Reset handlers and join group
    P->>P: Close startup writer and wait for EOF
    S->>S: Set each child's group and record PIDs
    S->>T: Set foreground process group
    S->>P: Close last startup writer
    P->>P: Connect streams and run commands
    T->>P: Deliver Ctrl+Z to foreground group
    P-->>S: Child stop notifications
    S->>S: Collect statuses using waitpid
    S->>T: Reclaim terminal and restore modes
    S->>S: Retain stopped job for fg or bg
```

- **Grouping.** The first PID becomes the process group ID, or PGID. Parent and child both set group membership to avoid depending on scheduling order. Terminal signals are masked across fork while the child inherits the parent's handlers.
- **Startup.** Each child drops its startup writer and waits for EOF on the reader. The parent closes its writer after grouping and foreground handoff, or after registering a background job. A fast reader therefore cannot race ahead of its own terminal handoff. On a partial launch failure the parent kills and reaps every PID it actually created.
- **State.** Each stage records Running, Stopped or Done. A job is Running if any stage runs, Stopped if every live stage has stopped, and Done when all stages finish. A completed pipeline uses the last stage's exit code. A stopped pipeline reports a stop-derived status.
- **Foreground.** The terminal routes generated signals to its foreground process group. On stop or completion the shell reclaims the terminal, saves the stopped job's terminal modes when applicable and restores shell modes. **fg** hands the terminal back before sending SIGCONT. **bg** sends SIGCONT while leaving terminal ownership with the shell.
- **Background.** An interactive background reader normally receives SIGTTIN. A non-interactive background pipeline starts with /dev/null as stdin unless redirected. Its launch status is zero after successful registration. **wait %n** obtains a recorded result. Plain **wait** waits for running jobs and returns zero on normal completion.
- **Exit.** Interactive shutdown sends SIGHUP and SIGCONT to live job groups. Non-interactive shutdown also signals stopped jobs. Scripts should explicitly wait for running work that must finish.

### Signal delivery and reaping

A signal handler can interrupt the shell halfway through a container operation. Calling iostreams or changing the job map there could corrupt state. **onSignal** saves errno and writes a byte to a nonblocking pipe for SIGCHLD or a prompt interrupt. For externally directed terminal signals with an active foreground group, it forwards the signal using **kill**. It restores errno before returning.

**poll** waits for input and the event pipe together. A byte means that state may have changed. Standard signals may coalesce and a full pipe is already readable. **reap** therefore loops with WNOHANG until no child status is available. During a foreground wait, **waitFor** waits for any child and routes unrelated events to the background table. These paths run serially. A handler never consumes a status needed by a waiter.

A zombie is an exited process with status still held by the kernel for its parent. A completed table entry is different. Its status has already been collected. Interactive notifications retire completed jobs. Scripts retain recent results for **wait**, evicting an old completed entry during registration when the table exceeds 128 entries. Live jobs are never evicted by that policy.

### Exit codes

| Status | Meaning in this project |
| --- | --- |
| 0 | Success or successful background launch |
| 1 | Typical built-in, redirection or launch failure |
| 2 | Syntax error, bad expansion or invalid built-in usage |
| 126 | An external exec failed for a reason other than ENOENT |
| 127 | ENOENT from exec or an unavailable input script |
| 128 + signal | Signal termination or a recorded stop, including 130 for SIGINT |
| Other | Exit code returned by the program or requested by exit, reduced to one byte |

## File guide

| File | What to inspect |
| --- | --- |
| [src/main.cpp](src/main.cpp) | Fills missing standard descriptors from /dev/null, selects terminal, stdin, -c or script execution, and returns the final status. |
| [include/shell.hpp](include/shell.hpp) | Defines shell ownership, built-in dispatch, interactive methods and input entry points. |
| [src/shell.cpp](src/shell.cpp) | `init`, `run`, `runText`, `runScript`, `runLine` and `expand` connect all components. `currentDirectory` grows a buffer if getcwd needs more space. `systemError` snapshots errno. |
| [include/parser.hpp](include/parser.hpp) | Defines statements, conditional guards, command vectors, and ordered redirections. |
| [src/parser.cpp](src/parser.cpp) | `lex` preserves raw words, `parse` validates operator placement, `aliasWords` restricts aliases, `parameter` reads variables, `expandWord` performs quote removal and globbing. |
| [include/fd.hpp](include/fd.hpp) | `Fd::reset` owns the close operation. `Pipe::create` creates two close-on-exec endpoints. |
| [src/executor.cpp](src/executor.cpp) | `execute` selects the parent or child path. `duplicate`, `redirect`, `SavedStreams` and `finishOutput` implement stream handling. |
| [src/builtins.cpp](src/builtins.cpp) | `builtins_` provides names to dispatch and completion. `builtin` handles local state, environment and output. `alias` lists, validates and removes definitions. |
| [include/jobs.hpp](include/jobs.hpp) | Defines the Process, Job and JobControl data model. Terminal modes belong to the appropriate job. |
| [src/jobs.cpp](src/jobs.cpp) | `init` installs handlers. `prepareChild` restores defaults. `start`, `remember`, `foreground`, `waitFor`, `reap` and `dispatch` manage lifetimes. `lookup`, `sendSignal` and `builtin` implement user operations. |
| [src/editor.cpp](src/editor.cpp) | `EditMode` scopes noncanonical input. `prompt` formats a label. `complete` builds sorted candidates. `readInteractive` handles key sequences, cursor movement, history navigation and redraw after job notifications. |
| [include/history.hpp](include/history.hpp) | Encapsulates an ordered, bounded view of previous interactive commands and a storage path. |
| [src/history.cpp](src/history.cpp) | `load` reads the configured history once. `remember` filters and evicts. `add` appends a record, retries interrupted writes and disables disk output after errors. |
| [tests/unit.cpp](tests/unit.cpp) | Direct parser, expansion, conditional, alias and malformed-input assertions. |
| [tests/integration.py](tests/integration.py) | Black-box shell sessions, Bash comparisons, descriptor pressure, process inspection and PTY tests. `Terminal` owns the pseudoterminal test session. |
| [Makefile](Makefile) | Dependency generation, optimized and sanitizer build trees, tests, demo, benchmark and clean targets. |
| [.github/workflows/ci.yml](.github/workflows/ci.yml) | Runs the Linux verification path on pushes and pull requests. |
| [examples/demo.msh](examples/demo.msh) | Runs a repeatable feature tour using MiniShell syntax. |
| [benchmarks/benchmark.py](benchmarks/benchmark.py) | `measure` checks output then times alternating shell launches. `report` computes medians and nearest-rank p95. |
| [benchmarks/samples.json](benchmarks/samples.json) and [benchmark notes](benchmarks/README.md) | Captured timings, environment, interpretation and reproduction instructions. |
| [README](README.md), [roadmap](ROADMAP.md), [license](LICENSE) and [.gitignore](.gitignore) | User guide, implementation gates, MIT terms and generated-file exclusions. |

## POSIX interfaces

This inventory covers the interfaces called directly by the C++ shell. Some are C library functions or macros, and pipe2 is a Linux extension. Their names need not match the underlying kernel entry points. For example, execvp implements PATH search in libc. The C++ streams and filesystem library also perform internal I/O.

### Process and environment

| Interface | Use and important return behavior |
| --- | --- |
| `fork` | Creates a child. Returns zero in the child, the child PID in the parent and -1 on failure. Both processes resume at the call site. |
| `execvp` | Searches PATH for a name without a slash or uses an explicit path. Inherits the environment and replaces the image. Returns -1 only on failure. |
| `_exit` | Terminates the child without running parent cleanup or ordinary buffered stream finalization. |
| `waitpid` | Collects child status. A PID of -1 accepts any direct child. WUNTRACED reports stops, WCONTINUED reports restarts, WNOHANG permits a zero result when nothing is ready. EINTR generally requires retrying. |
| `WIFEXITED`, `WEXITSTATUS`, `WTERMSIG`, `WIFSTOPPED`, `WSTOPSIG`, `WIFCONTINUED` | Decode wait status. Check stops and continuations first, then distinguish normal exit from signal death. These are macros. |
| `getpid`, `getpgrp` | Read the caller's PID for the shell variable and the caller's PGID for terminal control. |
| `setpgid` | Assigns a PID to a group. A zero PID selects the caller. A zero group selects that process's own PID as the group ID. |
| `chdir`, `getcwd` | Change or read the process working directory. A failed chdir leaves the old directory intact. ERANGE from getcwd triggers a larger buffer. |
| `getenv`, `setenv`, `unsetenv` | Read, replace or remove environment variables. Copy values that must survive an environment mutation. Children inherit a snapshot through fork. |
| `access` | Checks X_OK for executable completion candidates on PATH. Actual execution still relies on execvp because permissions can change. |
| `glob`, `globfree` | Expand a shell pattern into paths and release libc's allocated results. GLOB_NOMATCH preserves the word. |

### Files and IPC

| Interface | Use and important return behavior |
| --- | --- |
| `open` | Obtains descriptors for files, scripts, history and /dev/null. O_TRUNC clears an existing output file, O_APPEND writes at the end, O_CREAT allows creation, O_NOFOLLOW rejects a final symlink on the history append path. The process umask filters creation permissions. |
| `close` | Releases one descriptor. The underlying object can outlive that descriptor. The Linux RAII wrapper closes each owned descriptor once. |
| `pipe2` | Creates a reader and writer. O_CLOEXEC prevents accidental inheritance across exec. O_NONBLOCK on the wake-up pipe prevents a signal handler blocking on a full pipe. |
| `fcntl` | F_GETFD checks standard descriptor slots. F_DUPFD_CLOEXEC obtains private copies numbered at least 3 for stream restoration and terminal control. |
| `dup2` | Atomically replaces the target descriptor with a reference to the source description. A new target descriptor remains available across exec. |
| `read` | Reads terminal bytes, script chunks, startup EOF or wake-up bytes. A zero result signals EOF. The event pipe drain stops once no bytes are available. |
| `write` | Sends an async-signal-safe wake-up byte or appends a history record. The history loop handles short writes and EINTR. |
| `poll` | Sleeps until command input or a signal notification is ready. Readiness avoids a CPU-consuming idle loop and lets the shell reap children without another keystroke. |
| `strerror` and `errno` | Translate a saved error code to diagnostic text. errno is meaningful after a failing interface documents that it sets errno. |

### Signals and terminal

| Interface | Use and important return behavior |
| --- | --- |
| `sigaction` | Installs a handler, SIG_IGN or SIG_DFL. The shell uses SA_RESTART for SIGCHLD. Children restore default dispositions before running external programs or built-ins. |
| `sigemptyset`, `sigaddset`, `sigprocmask` | Construct a signal set and change the blocked mask. The launch path blocks INT, QUIT and TSTP across fork, then restores the previous mask. The interrupt flag is read and cleared with INT blocked. |
| `kill` | Sends a signal to a positive PID or, for a negative PGID, the members of that process group. MiniShell's command accepts positive PIDs and explicit job references. |
| `isatty` | Detects terminal input for the interactive path and terminal output for optional prompt color. |
| `tcgetpgrp`, `tcsetpgrp` | Read or change the controlling terminal's foreground process group. The shell ignores SIGTTOU when taking back the terminal. |
| `tcgetattr`, `tcsetattr` | Snapshot and restore terminal settings. The editor temporarily clears ICANON and ECHO, preserves ISIG, and sets VMIN to 1 and VTIME to 0. TCSANOW applies immediately. TCSADRAIN waits for queued output. |

## Complexity

Let **n** be line length, **p** pipeline stages, **j** remembered jobs, **m** total remembered processes, **a** aliases, **h** loaded history entries, **d** directory entries scanned and **k** matching completions. String lengths matter when keys are long. Estimates exclude program runtime and I/O latency unless stated.

| Structure or operation | Time | Space and rationale |
| --- | --- | --- |
| Strings and vectors for lexing and parsing | O(n) amortized | O(n) for raw tokens and structured commands. Contiguous vectors preserve source order. |
| Argument vectors | O(number of arguments) to assemble pointers | Pointers refer to already expanded strings and form the null-terminated argv required by execvp. |
| Expansion | Linear in input and substituted bytes before filesystem matching, plus environment lookup costs | A value and a protected pattern preserve mixed quoting. Globbing depends on directory traversal, pattern complexity and the total sorted results. |
| Ordered map of aliases | O(log a) comparisons per lookup or update | O(stored definition bytes). Sorted iteration gives predictable listings. A visited set bounds cycles. Each alias substitution also copies the current argument list. |
| Vector of processes per job | O(p) for status lookup, state calculation or resume | O(p). Contiguous stage order makes the final status easy to identify. Repeated status scans can cost O(p²) across a pipeline. |
| Ordered map of jobs | O(log j) keyed lookup, O(m) worst-case dispatch of a child event | O(m + labels). Ordered IDs simplify listing and reverse selection. A PID index would accelerate dispatch for larger job counts. |
| Rolling pipes | O(p) forks and pipe setup operations | O(1) temporary data-pipe descriptors in the parent. The kernel still holds O(p) pipe and process resources. |
| Deque for history | O(1) end insert, front eviction and indexed recall, excluding string copies | O(h) records, with h at most 1,000. Loading scans the disk file once. |
| Set for completion | O(d + k log k) for distinct matches, plus PATH entries and string comparisons | O(k) candidate strings. Duplicates also incur set lookup. Comparing the first and last candidates gives the common prefix. |
| Editable string | Amortized O(1) append, O(n) middle insert, erase or full redraw | O(n). A gap buffer would reduce frequent mid-line shifts. |

### Engineering choices

- A flat vector of conditional pipelines makes evaluation and last-status tracking straightforward. Parenthesized expressions and compound background lists would benefit from a syntax tree.
- The self-pipe integrates with poll and keeps mutation in one thread. It costs two descriptors. Signal coalescing means the loop must drain all available child statuses.
- The startup barrier adds a pipe and synchronization per external pipeline. It makes the ordering between group assignment, terminal ownership and execution explicit.
- Direct stdin reads avoid consuming input intended for a command. File scripts use 4 KiB reads for throughput. A command string is read through an in-memory stream.
- C++17 owns the application's data. POSIX provides process and terminal primitives. The editor uses standard filesystem iteration and libc implements wildcard matching. There is no readline or third-party parser dependency.

## Failure analysis

| Symptom or fault | Mechanism | Handling or test |
| --- | --- | --- |
| A large producer blocks forever | Waiting before creating the consumer fills the pipe | Launch all stages before waiting. The suite pipes 200,000 lines through four stages. |
| A consumer never observes EOF | A process retained an unrelated writer | Drop redundant endpoints in both branches and exercise short-lived producers. |
| A producer remains after the reader exits | SIGPIPE was inherited as ignored | Restore default child dispositions. Test yes piped to head. |
| Prompt output goes to an old file | A parent built-in returned before restoration | Scope descriptor backups with SavedStreams, including a failed second redirect. |
| Output fails on a full device | A buffered write fails on flush | Check and clear the stream in finishOutput. Verify status 1 and subsequent output using /dev/full. |
| A later pipe cannot be created | The file descriptor limit is exhausted after a fork | Kill by individual PID and wait for every launched child. Test with a limit of nine descriptors. |
| A background child becomes a zombie while idle | The parent was blocked waiting exclusively for input | Poll the signal pipe and drain waitpid. The test waits for /proc's child list to become empty. |
| A foreground reader stops immediately | It touched the terminal before handoff | Gate startup on EOF and test real PTY ownership. |
| A stopped job ignores termination | TERM can remain pending while the job is stopped | Send CONT after TERM for a stopped group and wait for the final status. |
| A child exits before its siblings | A single PID was treated as the whole job | Keep a state per stage and compute aggregate state. |
| A redirect expands to several paths | A wildcard matched multiple files | Reject it before opening any of the target paths. |
| An alias refers back to another alias | Unbounded recursion | Track visited names and reject indirect cycles. |
| A user presses Ctrl+C at the prompt | The editor is waiting for input | Wake it through the event pipe, discard the draft and expose status 130. |
| A history append fails | The path is unwritable or invalid | Warn once, disable further disk appends and retain in-memory navigation. |

## 50 interview questions

### Architecture and parsing

1. **What is the shell responsible for?** It turns a line into a list of pipelines, resolves environment and path expansions, launches or dispatches each selected command, and manages the terminal and child statuses.

2. **Why use C++17 for a POSIX shell?** Standard containers own variable-length data, move semantics express descriptor ownership and destructors clean up early returns. The process and terminal code still calls POSIX interfaces directly.

3. **Where would you start a code review?** Read runLine for control flow, execute for process creation and foreground for terminal transfer. These three boundaries explain most observable behavior.

4. **Why would splitting input on spaces fail?** It loses empty quoted arguments, breaks quoted spaces and misses operators adjacent to words. The lexer tracks quote and escape state and recognizes unquoted operators separately.

5. **How does the parser distinguish a quoted pipe from a real pipe?** Quoted words retain their delimiters until expansion. Only an operator token consisting of a bare vertical bar creates another stage.

6. **Why separate parsing and expansion?** An earlier command can change the environment, current directory or exit status. Late expansion sees those effects and avoids work or errors in skipped branches.

7. **Could a variable containing a semicolon inject another command?** Variable values are appended to an existing word after parsing. The parser never treats the expanded value as a new command list.

8. **How are single and double quotes different?** Single quotes preserve enclosed characters literally. Double quotes allow variable substitution and selected escapes while suppressing globbing.

9. **What happens when a pattern matches nothing?** expandWord returns the literal word. If a redirect pattern matches several paths, the shell reports an ambiguous redirect and opens none of them.

10. **How are conditional chains evaluated?** Each pipeline carries a guard based on the previous separator. A skipped pipeline preserves the last status. Thus **true || false && echo yes** prints yes.

### Processes and descriptors

11. **Why does cd run in the parent?** Working directories belong to processes. Changing a child's directory cannot change the directory from which the shell launches the next command.

12. **What happens to cd in a pipeline?** The built-in executes in a child and only affects that child's current directory. The test pipes cd to cat and checks the parent's subsequent pwd.

13. **What does fork return?** The child receives zero, the parent receives the child PID and failure returns -1 to the parent without creating a child.

14. **Does fork immediately duplicate every memory page?** Linux generally shares pages using copy-on-write and duplicates a page when a process modifies it. Process metadata and page tables still require work.

15. **What survives a successful exec?** The PID, process group, working directory, environment passed by execvp and descriptors without close-on-exec survive. The program image, stack and application objects are replaced.

16. **Why is argv terminated with nullptr?** The exec interface walks pointers until a null sentinel. The strings live in the command's vector and remain stable during the call.

17. **Why call _exit after an exec failure?** The child must end immediately. Returning into the shell or running normal cleanup could duplicate the command loop or flush inherited output.

18. **How do error codes 126 and 127 differ here?** An ENOENT from execvp maps to 127. Other execution failures, such as insufficient execute permission, map to 126. A missing script interpreter can also yield ENOENT.

19. **What is the difference between a descriptor and an open file description?** A descriptor is an integer index in a process table. The open file description is the kernel object behind it. Duplicated descriptors can share offsets and status flags.

20. **Why use dup2?** It replaces a specific target such as descriptor 1 in one operation. The program can then use ordinary stdout without knowing that its output goes to a pipe or file.

21. **How many pipes does a four-stage command need?** Three data pipes connect adjacent stages. MiniShell also creates one launch barrier per forked pipeline and keeps one signal pipe per shell.

22. **Why launch the whole pipeline before waiting?** A producer can fill the finite pipe buffer and block. If the parent waits before launching the consumer, neither side can progress.

23. **Why can one extra writer hang a reader?** EOF requires every writer to close. An unused parent descriptor still counts as a writer even if it never sends data.

24. **What happens in yes piped to head?** head exits after its requested lines. Once the final reader closes, further writes trigger SIGPIPE in yes. The pipeline reports head's status.

25. **Why apply redirects after mapping pipes?** Explicit redirects should take priority. A producer redirected to a file leaves its downstream pipe with no output.

26. **How is append implemented?** The file is opened with O_APPEND. The kernel positions each write at the end, avoiding a separate seek followed by a competing write.

27. **Why does the parent duplicate standard streams for built-ins?** A parent built-in temporarily changes the shell's own descriptors. Private copies let the destructor restore them after success or failure.

28. **What does close-on-exec protect against?** It prevents internal descriptors such as script files or terminal backups leaking into external programs. Unneeded pipe ends still need explicit closing before a built-in executes.

29. **How does partial pipeline failure recover?** The parent retains every created PID, kills those children individually and reaps them. The startup gate keeps them from executing a partially connected pipeline.

30. **What limits the size of a pipeline?** Process limits, available memory, system-wide files and other kernel resources still apply. Rolling data pipes keep the parent's temporary descriptor requirement constant.

### Job control and signals

31. **How do a job ID, PID and PGID differ?** A job ID is a shell-local handle. A PID identifies one process. A PGID identifies the group used to manage the whole pipeline.

32. **Why call setpgid from both parent and child?** Either branch can run first after fork. Having both establish the same membership removes reliance on a particular scheduling order.

33. **Why is the startup pipe still useful with setpgid?** A valid process group may still lack terminal ownership. Waiting for startup EOF lets the parent finish the handoff before children attempt reads.

34. **Who delivers Ctrl+C to a foreground pipeline?** The terminal driver generates SIGINT for the foreground group while ISIG is enabled. The shell also forwards directly delivered terminal signals when a foreground group is active.

35. **How does Ctrl+Z preserve a job?** SIGTSTP stops the group. waitpid reports stops with WUNTRACED. The shell reclaims the terminal and retains the job once no live stage is running.

36. **Why save terminal modes for a stopped job?** A program might have changed echo or canonical mode. The shell needs its own settings while editing and can restore the program's settings before resuming it.

37. **What is the difference between fg and bg?** Both can send SIGCONT. fg first transfers terminal ownership and then waits. bg keeps the shell in the foreground and returns immediately.

38. **What happens when cat runs in the background?** On an interactive controlling terminal its read normally causes SIGTTIN. The job stops until moved into the foreground. In a non-interactive background pipeline the first stage defaults to /dev/null.

39. **How does kill %1 reach every stage?** The shell looks up job 1 and passes its negative PGID to kill. A plain positive PID targets an individual process.

40. **Why keep stopped and exited states separate?** A stopped process still exists and can resume. An exited process has a final status and cannot be resumed. Mixed pipeline states need per-process tracking.

41. **Why avoid waitpid in the signal handler?** A second waiter could consume a foreground status before the normal code sees it. MiniShell uses one serialized collection path and a tiny notification handler.

42. **What if several children exit before one SIGCHLD is processed?** Signals can coalesce. The shell loops over nonblocking waitpid until the kernel has no further events available.

43. **Can the signal pipe overflow?** Yes. Nonblocking writes then fail without blocking the handler. Existing bytes already make poll readable, and the reaper checks kernel state until no child statuses remain.

44. **How do you demonstrate zombie prevention?** Launch 32 background programs and leave the shell idle with stdin open. The Linux test checks that the shell's /proc child list becomes empty before another command is sent.

45. **Why use a pseudoterminal in tests?** Pipes cannot reproduce controlling-terminal ownership or terminal-generated signals. The PTY tests send real control bytes and observe the foreground PGID before and after a job.

### Extensions and validation

46. **How does Tab completion find a shared prefix?** It collects sorted matching names and compares the first and last. Every intermediate string shares their common prefix. A unique file completion escapes special characters.

47. **How does history persist across sessions?** Each accepted interactive command is appended to a file created with mode 0600 subject to umask. A deque retains the most recent 1,000 entries for navigation. The file can grow beyond that limit.

48. **How are alias cycles handled?** Expansion tracks visited keys and stops after 32 levels. Direct self-prefix aliases such as **ls='ls -F'** expand just once. Indirect loops produce an error.

49. **What did the Bash benchmark establish?** It measured wall-clock batches on one machine. The built-in batch was faster for MiniShell there, while startup and external-process workloads were slower. Scheduling and executable loading are included, so attributing the gap to a single call requires additional profiling.

50. **What would you improve for thousands of jobs?** Add a PID-to-job-and-stage index and per-job counters for running and stopped stages. Those would avoid repeated scans at the cost of maintaining consistent indexes on every transition and removal.

## Resume bullets

- Built a C++17 Linux shell with 16 built-ins, quote-aware parsing, environment expansion, aliases, wildcard matching and conditional script execution.
- Implemented concurrent pipelines and process-group job control using fork, execvp, dup2, waitpid and terminal handoff, with RAII descriptor management and asynchronous child reaping.
- Validated a 200,000-line pipeline and 24 concurrent background pipelines in a 27-test integration suite, compared eight command sequences with Bash and benchmarked four workloads over 31 measured rounds each.
