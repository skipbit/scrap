# Measurements

Scripts that measure how much time and memory the tools around scrap take, on the machine they run on. They are for comparing ways of building and analyzing a project, not for checking scrap; nothing here runs in the pull request checks.

Each script writes to `bench/results/<name>-<time>/`, which git ignores:

- `machine.txt`: the operating system, CPU, memory, cores, load and tool versions. It holds no host name or path.
- `runs.tsv`: one row per run of a tool, with its exit status, elapsed, user and system seconds and peak resident memory in KiB.
- `summary.tsv`: for each tool, the median, minimum, maximum and standard deviation over the rounds of the elapsed seconds and of the CPU (user and system) seconds, each summed over the sources; the largest peak memory of any run; and the number of runs that failed.

A script that had a run fail still writes its results, then says how many failed and exits with 1.

Numbers taken on a busy machine vary; close other work while a script runs, and compare results from the same machine only.

The scripts run in bash 3.2 and later, with GNU time on Linux or `/usr/bin/time` on macOS, and need `jq`. On macOS, `/usr/bin/time` drops the `DYLD_*` variables, so a tool that needs them to start fails when measured.

## Reading the same sources with each tool

`analysis-duplication.sh` reads each source with each tool that parses it on its own:

| Tool | Run as |
|---|---|
| `clang++-compile` | the command of the source in `compile_commands.json`, with `clang++` as the compiler and the object discarded |
| `clang++-syntax` | the same with `-fsyntax-only` in place of `-c` |
| `clang-tidy` | `clang-tidy -p <build-dir>`, with no warning made an error |
| `clangd` | `clangd --check=<source> --check-locations=false --clang-tidy=false` |

```sh
cmake --preset debug
bench/analysis-duplication.sh                       # every source of src/, 3 rounds
bench/analysis-duplication.sh -r 5 src/main.cpp     # one source, 5 rounds
```

`-b` names a build directory other than `build/debug`. `CXX_TOOL`, `CLANG_TIDY` and `CLANGD` name tools other than the first on `PATH`.
