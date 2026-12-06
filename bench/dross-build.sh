#!/bin/bash
#
# Measures how long scrap and CMake take to build the library of dross: from
# nothing, again with nothing changed, after a source changed and after a
# header changed.
#
#   bench/dross-build.sh [-r <rounds>] [-j <jobs>] [-v <ref>] [-s <repository>]
#                        [-c <source>] [-H <header>]
#
# Clones the tag or branch of dross -v names, v0.2.0 unless it names another,
# from the repository -s names, its home on GitHub unless it names another,
# into a new temporary directory. scrap builds it with bench/dross/scrap.toml
# copied to its root; CMake configures it with the debug preset, Ninja, a
# static library and no GNU extensions, in a directory of its own, and builds
# the target dross. Both run as many jobs as -j names, or as many as there
# are cores. GoogleTest, which the configuration of dross fetches for its
# tests, is fetched once before the rounds and given to each configuration.
#
# In each of 3 rounds unless -r names another number, each tool builds from
# nothing, then again, then after src/type/error.cpp or the source -c names
# is touched, then after include/dross/type/error.h or the header -H names
# is touched, as paths from the root of dross. CMake configures before it
# builds from nothing. The tools are the first scrap, cmake and ninja on
# PATH, or the ones SCRAP, CMAKE and NINJA name.
#
# Writes bench/results/dross-build-<time>/ with machine.txt, flags.txt,
# runs.tsv and summary.tsv, and prints the summary. Stops with the output of
# the tool in the results when a step fails.

set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=bench/lib/measure.sh
. "$root/bench/lib/measure.sh"

rounds=3
jobs="$(getconf _NPROCESSORS_ONLN)"
ref=v0.2.0
repository=https://github.com/skipbit/dross.git
source=src/type/error.cpp
header=include/dross/type/error.h
while getopts 'r:j:v:s:c:H:' option; do
  case "$option" in
    r)
      require_count -r "$OPTARG"
      rounds="$OPTARG"
      ;;
    j)
      require_count -j "$OPTARG"
      jobs="$OPTARG"
      ;;
    v) ref="$OPTARG" ;;
    s) repository="$OPTARG" ;;
    c) source="$OPTARG" ;;
    H) header="$OPTARG" ;;
    *) exit 2 ;;
  esac
done
shift $((OPTIND - 1))
if [ "$#" -ne 0 ]; then
  echo "error: no argument is taken after the options, not '$1'" >&2
  exit 2
fi

require_time
if ! command -v jq >/dev/null; then
  echo "error: no jq on PATH" >&2
  exit 1
fi
scrap="$(find_tool "${SCRAP:-scrap}" SCRAP)"
cmake="$(find_tool "${CMAKE:-cmake}" CMAKE)"
ninja="$(find_tool "${NINJA:-ninja}" NINJA)"

# The path without links, as CMake writes it into compile_commands.json.
scratch="$(cd "$(mktemp -d)" && pwd -P)"
trap 'rm -rf "$scratch"' EXIT
trap 'exit 130' INT TERM

dross="$scratch/dross"
echo "cloning $ref of dross" >&2
if ! git clone -q -c advice.detachedHead=false --depth 1 --branch "$ref" "$repository" "$dross"; then
  echo "error: could not clone $ref of $repository" >&2
  exit 1
fi
for file in "$source" "$header"; do
  if [ ! -f "$dross/$file" ]; then
    echo "error: $ref of dross has no $file; -c and -H name another source and header" >&2
    exit 1
  fi
done
cp "$root/bench/dross/scrap.toml" "$dross/scrap.toml"

configuration=(-S "$dross" --preset debug -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninja" -DBUILD_SHARED_LIBS=OFF -DCMAKE_CXX_EXTENSIONS=OFF -DCMAKE_EXPORT_COMPILE_COMMANDS=ON)
echo "fetching what the configuration of dross fetches" >&2
if ! "$cmake" "${configuration[@]}" -B "$scratch/fetch" >"$scratch/fetch.log" 2>&1; then
  cat "$scratch/fetch.log" >&2
  echo "error: CMake could not configure $ref of dross" >&2
  exit 1
fi
if [ -d "$scratch/fetch/_deps/googletest-src" ]; then
  configuration+=("-DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=$scratch/fetch/_deps/googletest-src")
fi

out="$root/bench/results/dross-build-$(date -u +%Y%m%dT%H%M%SZ)"
mkdir -p "$root/bench/results"
mkdir "$out"

{
  machine_info
  echo "scrap: $(tool_version "$scrap")"
  echo "cmake: $(tool_version "$cmake")"
  echo "ninja: $("$ninja" --version)"
  echo "dross: $ref, $(git -C "$dross" rev-parse HEAD)"
  echo "jobs: $jobs"
  echo "rounds: $rounds"
  echo "source: $source"
  echo "header: $header"
} >"$out/machine.txt"

cmake_build="$scratch/cmake-build"
log="$scratch/step.log"

# Runs one step of a tool and appends its row with the objects it wrote below
# the directory given, none when it is empty, and the warnings in its output;
# stops with the output when it fails.
step() {
  local tool="$1" name="$2" objects="$3" result rc compiled=0
  shift 3
  touch "$scratch/stamp"
  result="$(measure_into "$log" "$@")"
  rc="${result%% *}"
  if [ "$rc" -ne 0 ]; then
    cp "$log" "$out/$tool-$name-$round.log"
    echo "error: $tool failed to $name in round $round; its output is in ${out#"$root"/}/$tool-$name-$round.log" >&2
    exit 1
  fi
  if [ -n "$objects" ]; then
    if [ ! -d "$objects" ]; then
      echo "error: $tool wrote no ${objects#"$scratch"/} to $name in round $round; it keeps its objects elsewhere" >&2
      exit 1
    fi
    compiled="$(find "$objects" -name '*.o' -newer "$scratch/stamp" | wc -l | tr -d ' ')"
  fi
  printf '%s\tdross\t%s-%s\t%s\t%s\t%s\n' "$round" "$tool" "$name" "$(tr ' ' '\t' <<<"$result")" "$compiled" "$(grep -c 'warning:' "$log" || true)" >>"$out/runs.tsv"
}

# Prints the flags of the command a compile_commands.json holds for the source,
# one a line and sorted, without the compiler, the source, the object and the
# dependency file. A flag that takes the next word keeps it, relative to dross
# when it is a path in it.
flags_of() {
  jq -r --arg file "$dross/$source" '
    .[] | select((if (.file | startswith("/")) then .file else .directory + "/" + .file end) == $file)
    | .command // (.arguments | join(" "))
  ' "$1" | awk -v prefix="$dross/" '{
    for (i = 2; i <= NF; i++) {
      flag = $i
      if (flag == "-o" || flag == "-MF" || flag == "-MT" || flag == "-MQ") { i++; continue }
      if (flag == "-c" || flag == "-MD" || flag == "-MMD") { continue }
      if (flag !~ /^-/) { continue }
      value = ""
      if (flag ~ /^-(I|isystem|iquote|idirafter|include|isysroot|arch|target|x|Xclang)$/) {
        i++
        value = $i
      } else if (flag ~ /^-I/) {
        value = substr(flag, 3)
        flag = "-I"
      }
      if (index(value, prefix) == 1) { value = substr(value, length(prefix) + 1) }
      if (flag == "-I") { print flag value } else if (value != "") { print flag " " value } else { print flag }
    }
  }' | sort -u
}

printf 'round\tfile\ttool\trc\telapsed_s\tuser_s\tsys_s\tmax_rss_kb\tcompiled\twarnings\n' >"$out/runs.tsv"
for round in $(seq 1 "$rounds"); do
  echo "round $round/$rounds: scrap" >&2
  rm -rf "$dross/build"
  step scrap build "$dross/build/debug/obj" "$scrap" build -j "$jobs" "$dross"
  step scrap again "$dross/build/debug/obj" "$scrap" build -j "$jobs" "$dross"
  touch "$dross/$source"
  step scrap source "$dross/build/debug/obj" "$scrap" build -j "$jobs" "$dross"
  touch "$dross/$header"
  step scrap header "$dross/build/debug/obj" "$scrap" build -j "$jobs" "$dross"

  echo "round $round/$rounds: cmake" >&2
  rm -rf "$cmake_build"
  step cmake configure "" "$cmake" "${configuration[@]}" -B "$cmake_build"
  step cmake build "$cmake_build" "$cmake" --build "$cmake_build" --target dross -j "$jobs"
  step cmake again "$cmake_build" "$cmake" --build "$cmake_build" --target dross -j "$jobs"
  touch "$dross/$source"
  step cmake source "$cmake_build" "$cmake" --build "$cmake_build" --target dross -j "$jobs"
  touch "$dross/$header"
  step cmake header "$cmake_build" "$cmake" --build "$cmake_build" --target dross -j "$jobs"
done

flags_of "$dross/build/debug/compile_commands.json" >"$scratch/scrap.flags"
flags_of "$cmake_build/compile_commands.json" >"$scratch/cmake.flags"
for tool in scrap cmake; do
  if [ ! -s "$scratch/$tool.flags" ]; then
    echo "warning: no command of $tool for $source was found, so flags.txt compares nothing" >&2
  fi
done
{
  echo "source: $source"
  echo "scrap: $(tr '\n' ' ' <"$scratch/scrap.flags")"
  echo "cmake: $(tr '\n' ' ' <"$scratch/cmake.flags")"
  echo "only scrap: $(comm -23 "$scratch/scrap.flags" "$scratch/cmake.flags" | tr '\n' ' ')"
  echo "only cmake: $(comm -13 "$scratch/scrap.flags" "$scratch/cmake.flags" | tr '\n' ' ')"
} >"$out/flags.txt"

summarize "$out/runs.tsv" >"$out/summary.tsv"
column -t -s "$(printf '\t')" "$out/summary.tsv"
cat "$out/flags.txt"
echo "results: ${out#"$root"/}" >&2

# Each step compiles the same sources with either tool when both follow the
# changes alike, and a touched file the library uses makes them compile one.
awk -F '\t' 'NR > 1 {
  split($3, parts, "-")
  key = $1 SUBSEP parts[2]
  if (key in seen && seen[key] != $9) { print "warning: in round " $1 ", scrap compiled " seen[key] " sources and cmake " $9 " at the step " parts[2] }
  seen[key] = $9
  if ((parts[2] == "source" || parts[2] == "header") && $9 == 0) { print "warning: in round " $1 ", " parts[1] " compiled nothing at the step " parts[2] "; the library may not use the file -c or -H names" }
}' "$out/runs.tsv" >&2
