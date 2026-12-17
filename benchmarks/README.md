# MiniShell and Bash measurements

Run the comparison from the repository root.

```sh
make benchmark
python3 benchmarks/benchmark.py --rounds 51 --warmups 5 --save build/my-samples.json
```

## Recorded run

Each cell is milliseconds for one complete invocation including the indicated batch. Difference is MiniShell median minus Bash median, rounded after subtraction. The p95 uses the nearest rank.

| Workload | MiniShell median | Bash median | Difference | MiniShell p95 | Bash p95 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Startup | 0.994 | 0.782 | +0.212 | 1.124 | 0.888 |
| 500 built-ins | 1.647 | 2.022 | -0.375 | 1.782 | 2.236 |
| 25 external commands | 14.539 | 13.964 | +0.575 | 16.789 | 15.307 |
| 10 three-stage pipelines | 27.697 | 25.845 | +1.852 | 29.657 | 26.565 |

The [raw nanosecond samples](samples.json) contain 31 measurements per shell and workload. The machine reported Ubuntu 26.04.1 LTS, Linux 7.0.0-44-generic, x86-64, Intel Core i7-13650HX, GCC 15.2.0, Bash 5.3.9 and Python 3.14.4. MiniShell used the default optimized build.

## What the harness measures

1. Run each shell with the same command string via the -c option, a temporary working directory, a minimal environment and standard input from /dev/null. Disable Bash startup files. Check exit code, exact stdout and empty stderr before timing.
2. Warm up three times per shell for each workload. Alternate which shell runs first to reduce order bias.
3. Use Python's monotonic performance counter around creation and completion of a fresh shell. Send output to /dev/null during timing. Fail on nonzero exit status. Exclude the preflight and warm-up runs.
4. Report the median and the 95th percentile. No CI performance gate depends on machine load.

| Workload | Command payload | What contributes to the timing |
| --- | --- | --- |
| Startup | Empty command string | Python process launch, loader, shell initialization and shutdown |
| Built-ins | 500 repetitions of `echo sample` | Startup, parsing, dispatch, formatting, writes |
| External | 25 invocations of `/usr/bin/true` with failure checks, then exit | Startup, process creation, program loading, waiting |
| Pipeline | 10 repetitions of `/usr/bin/printf x \| /usr/bin/cat \| /usr/bin/wc -c` with failure checks, then exit | Startup, 30 external processes, pipe creation, I/O, synchronization |

The explicit final exit keeps the shell alive after the last external command. This avoids timing a last-command replacement optimization in one shell.

## Interpretation

MiniShell took an additional 0.212 ms at median startup on this run. The 500-echo batch finished 0.375 ms earlier. The external and pipeline batches took 0.575 ms and 1.852 ms longer, respectively. MiniShell sets up a process group and startup pipe even for non-interactive external commands. Isolating the cost of that design would require a controlled variant or profiling.

The numbers include Python launch overhead, kernel scheduling, file cache state and the commands themselves. CPU affinity and frequency were uncontrolled. The runs measure a small non-interactive workload on one host. They cannot establish an intrinsic fork cost or predict interactive responsiveness.
