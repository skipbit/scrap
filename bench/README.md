# Measurements

Scripts that measure how much time and memory the tools around scrap take, on the machine they run on. They are for comparing ways of building and analyzing a project, not for checking scrap; nothing here runs in the pull request checks.

Each script writes to `bench/results/<name>-<time>/`, which git ignores:

- `machine.txt`: the operating system, CPU, memory, cores, load, tool versions and the settings of the measurement. It holds no host name or path outside the repository.
- `runs.tsv`: the numbers measured, in rows each script describes below.
- `summary.tsv`: the median, minimum, maximum and standard deviation of those numbers over the rounds.

A script that had a run fail still writes its results, then says how many failed and exits with 1.

Numbers taken on a busy machine vary; close other work while a script runs, and compare results from the same machine only.

The scripts run in bash 3.2 and later and need `jq`.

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

It needs GNU time on Linux or `/usr/bin/time` on macOS. On macOS, `/usr/bin/time` drops the `DYLD_*` variables, so a tool that needs them to start fails when measured.

`runs.tsv` has a row for each tool on each source in each round, with its exit status, elapsed, user and system seconds and peak resident memory in KiB. `summary.tsv` has a row for each tool, over the elapsed and the CPU (user and system) seconds summed over the sources, with the largest peak memory of any run and the number of runs that failed.

`-b` names a build directory other than `build/debug`. `CXX_TOOL`, `CLANG_TIDY` and `CLANGD` name tools other than the first on `PATH`.

## The load of clangd

`clangd-load.sh` starts clangd on the commands of the build, has it build its background index from nothing, and then keeps it up with a source open, as an editor would. It reads the CPU time and resident memory of clangd every second.

Each round copies `compile_commands.json` into a temporary directory and points clangd at it, so the index is built there and the one clangd keeps for the repository is left alone. clangd opens the first source of the copy; the index is built when clangd has indexed every command it queued.

```sh
cmake --preset debug
bench/clangd-load.sh                                 # every command, 3 rounds
bench/clangd-load.sh -i 300 -j 4 src/main.cpp        # one source, 300 seconds up, 4 workers
```

`runs.tsv` has a row for each round:

| Column | What |
|---|---|
| `entries`, `indexed`, `failed` | commands clangd queued, indexed and failed to index |
| `index_elapsed_s` | seconds from queueing the commands to indexing the last, from the times in the log of clangd |
| `index_cpu_s`, `index_peak_rss_kb` | CPU seconds and the most memory resident until then |
| `index_disk_kb` | the size of the index on disk |
| `idle_elapsed_s`, `idle_cpu_s` | seconds kept up after that and the CPU seconds used in them |
| `idle_rss_kb`, `idle_max_rss_kb` | the memory resident at the end and the most read in that time |
| `peak_rss_kb` | the most memory resident over the round |

`samples.tsv` has every reading. On macOS the most resident memory is the most read, since nothing else keeps it for another process.

`-b` names a build directory other than `build/debug`, `-i` the seconds to keep clangd up instead of 60, `-j` the workers instead of the default of clangd and `-t` the seconds the index may take instead of 3600. `CLANGD` names a clangd other than the first on `PATH`.

When clangd stops, or the index takes longer than that, the script stops and leaves the log of clangd in the results.

## Building dross with scrap and with CMake

`dross-build.sh` builds the library of [dross](https://github.com/skipbit/dross) with scrap and with CMake, and measures each step:

| Step | What |
|---|---|
| `configure` | CMake alone: `cmake --preset debug` in a new directory |
| `build` | the build from nothing |
| `again` | the build again with nothing changed |
| `source` | the build after a source is touched, `src/type/error.cpp` unless `-c` names another |
| `header` | the build after a header is touched, `include/dross/type/error.h` unless `-H` names another |

```sh
bench/dross-build.sh                         # v0.2.0 of dross, 3 rounds
bench/dross-build.sh -r 5 -j 4               # 5 rounds, 4 jobs
```

It clones dross into a temporary directory. scrap builds it with `bench/dross/scrap.toml` copied to its root. CMake configures it with the debug preset, Ninja, a static library and no GNU extensions, and builds the target `dross` alone. Both run the same number of jobs, as many as there are cores unless `-j` names another. The Debug configuration of dross adds `-g3` and `-fPIC` to its target, so `scrap.toml` adds them too, but not the `-Werror` it adds as well; `flags.txt` lists the flags each tool gave one source and those only one of them gave.

GoogleTest, which the configuration of dross fetches for its tests, is fetched once before the rounds, and each configuration is given that copy, so the `configure` step reaches no network. It still configures GoogleTest.

`runs.tsv` has a row for each step of each tool in each round, with its exit status, elapsed, user and system seconds, peak resident memory in KiB, the objects it compiled and the lines of its output that hold `warning:`. `summary.tsv` has a row for each step of each tool, over the elapsed and the CPU (user and system) seconds, with the largest peak memory; its `files` is 1, for dross. The script warns when the tools compiled a different number of objects in a step.

`-v` names a tag or branch of dross other than `v0.2.0`, and `-s` a repository to clone it from other than its home on GitHub. `SCRAP`, `CMAKE` and `NINJA` name tools other than the first on `PATH`; it needs GNU time on Linux or `/usr/bin/time` on macOS, and git.

When a step fails, the script stops and leaves the output of the tool in the results.
