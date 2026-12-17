"""Time matching shell workloads. No third-party packages or shell=True."""
import argparse
import json
import math
import os
from pathlib import Path
import platform
import shutil
import statistics
import subprocess
import tempfile
from time import perf_counter_ns

ROOT = Path(__file__).resolve().parents[1]
WORK = {
    "Startup": ("", ""),
    "500 built-ins": ("echo sample;" * 500, "sample\n" * 500),
    "25 external commands": ("/usr/bin/true || exit 1;" * 25 + "exit 0", ""),
    "10 three-stage pipelines": (
        "/usr/bin/printf x | /usr/bin/cat | /usr/bin/wc -c || exit 1;" * 10 + "exit 0",
        "1\n" * 10,
    ),
}


def measure(shells, rounds, warmups, home):
    env = dict(HOME=home, PATH="/usr/bin:/bin", LC_ALL="C")
    samples = {}
    for name, (code, expected) in WORK.items():
        jobs = [(key, [*shell, "-c", code]) for key, shell in shells.items()]
        samples[name] = {key: [] for key in shells}
        options = dict(stdin=subprocess.DEVNULL, cwd=home, env=env, check=True)
        for key, command in jobs:
            result = subprocess.run(command, **options, capture_output=True, timeout=10, text=True)
            if result.stdout != expected or result.stderr:
                raise RuntimeError(f"{key} failed {name} preflight: {result}")
        for index in range(-warmups, rounds):
            # Alternate launch order. Always time whole shell invocations.
            for key, command in (jobs if index % 2 == 0 else reversed(jobs)):
                start = perf_counter_ns()
                subprocess.run(command, **options, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL)
                elapsed = perf_counter_ns() - start
                if index >= 0:
                    samples[name][key].append(elapsed)
    return samples


def report(samples):
    print("| Workload | MiniShell median | Bash median | Difference | MiniShell p95 | Bash p95 |")
    print("| --- | ---: | ---: | ---: | ---: | ---: |")
    for name, row in samples.items():
        a, b = [statistics.median(series) / 1e6 for series in row.values()]
        pa, pb = [sorted(series)[math.ceil(len(series) * .95) - 1] / 1e6
                  for series in row.values()]
        print(f"| {name} | {a:.3f} | {b:.3f} | {a-b:+.3f} | {pa:.3f} | {pb:.3f} |")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--rounds", type=int, default=31)
    parser.add_argument("--warmups", type=int, default=3)
    parser.add_argument("--save", type=Path, help="save raw nanosecond samples")
    args = parser.parse_args()
    if args.rounds <= 0 or args.warmups < 0:
        parser.error("rounds must be positive and warmups non-negative")
    shells = {"MiniShell": [str(ROOT / "minishell")],
              "Bash": [shutil.which("bash"), "--noprofile", "--norc"]}
    with tempfile.TemporaryDirectory() as home:
        samples = measure(shells, args.rounds, args.warmups, home)
    print(f"Milliseconds per invocation, {args.rounds} measured rounds, {args.warmups} warm-ups.")
    report(samples)
    if args.save:
        def version(program):
            return subprocess.check_output([program, "--version"], text=True).splitlines()[0]
        data = dict(os=platform.freedesktop_os_release()["PRETTY_NAME"],
                    kernel=platform.release(), machine=platform.machine(),
                    python=platform.python_version(), bash=version("bash"),
                    compiler=version(os.getenv("CXX", "g++")), warmups=args.warmups,
                    rounds=args.rounds, samples_ns=samples)
        args.save.write_text(json.dumps(data, indent=2) + "\n")


if __name__ == "__main__":
    main()
