#!/bin/bash
#
# Measures what it costs to read the same sources with each tool that parses
# them on its own: clang++ compiling, clang++ only parsing, clang-tidy and
# clangd.
#
#   bench/analysis-duplication.sh [-b <build-dir>] [-r <rounds>] [<source>...]
#
# The sources are those of src/ in the compile_commands.json of the build
# directory, build/debug unless -b names another, or the ones given, as paths
# from the root of the repository. Each source is read by every tool in turn,
# and all of them again in each of 3 rounds unless -r names another number.
# clang++ takes the command of the source with the compiler replaced and its
# object discarded. The tools are the first clang++, clang-tidy and clangd on
# PATH, or the ones CXX_TOOL, CLANG_TIDY and CLANGD name.
#
# Writes bench/results/analysis-duplication-<time>/ with machine.txt, runs.tsv
# and summary.tsv, and prints the summary. Exits with 1 when a run failed.

set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=bench/lib/measure.sh
. "$root/bench/lib/measure.sh"

build="$root/build/debug"
rounds=3
while getopts 'b:r:' option; do
  case "$option" in
    b) build="$(cd "$OPTARG" && pwd)" ;;
    r)
      case "$OPTARG" in
        '' | *[!0-9]* | 0*)
          echo "error: -r takes a whole number of rounds from 1, not '$OPTARG'" >&2
          exit 2
          ;;
      esac
      rounds="$OPTARG"
      ;;
    *) exit 2 ;;
  esac
done
shift $((OPTIND - 1))

database="$build/compile_commands.json"
if [ ! -f "$database" ]; then
  echo "error: no $database; configure the build first, as with cmake --preset debug" >&2
  exit 1
fi

# Prints the path of a tool, or stops naming the variable that picks another.
find_tool() {
  if ! command -v "$1"; then
    echo "error: no $1 on PATH; $2 names another" >&2
    exit 1
  fi
}

require_time
if ! command -v jq >/dev/null; then
  echo "error: no jq on PATH" >&2
  exit 1
fi
cxx="$(find_tool "${CXX_TOOL:-clang++}" CXX_TOOL)"
tidy="$(find_tool "${CLANG_TIDY:-clang-tidy}" CLANG_TIDY)"
clangd="$(find_tool "${CLANGD:-clangd}" CLANGD)"

sources=()
if [ "$#" -eq 0 ]; then
  while IFS= read -r file; do
    sources+=("${file#"$root"/}")
  done < <(jq -r --arg prefix "$root/src/" '.[].file | select(startswith($prefix))' "$database" | sort)
else
  sources=("$@")
fi
if [ "${#sources[@]}" -eq 0 ]; then
  echo "error: no source to measure" >&2
  exit 1
fi

out="$root/bench/results/analysis-duplication-$(date -u +%Y%m%dT%H%M%SZ)"
mkdir -p "$root/bench/results"
mkdir "$out"
{
  machine_info
  echo "clang++: $(tool_version "$cxx")"
  echo "clang-tidy: $(tool_version "$tidy")"
  echo "clangd: $(tool_version "$clangd")"
  echo "rounds: $rounds"
  echo "sources: ${#sources[@]}"
} >"$out/machine.txt"

# Sets directory and arguments to those of the source's command, without the
# compiler, the object it writes and -c.
read_command() {
  local entry
  entry="$(jq -r --arg file "$root/$1" '.[] | select(.file == $file) | .directory, .command' "$database")"
  if [ -z "$entry" ]; then
    echo "error: no command for $1 in $database" >&2
    exit 1
  fi
  directory="$(sed -n 1p <<<"$entry")"
  eval "set -- $(sed -n 2p <<<"$entry")"
  shift
  arguments=()
  while [ "$#" -gt 0 ]; do
    case "$1" in
      -o) shift ;;
      -c) ;;
      *) arguments+=("$1") ;;
    esac
    shift
  done
}

# Measures one run of a tool on the current source and appends its row.
row() {
  local tool="$1"
  shift
  printf '%s\t%s\t%s\t%s\n' "$round" "$source" "$tool" "$(measure "$@" | tr ' ' '\t')" >>"$out/runs.tsv"
}

printf 'round\tfile\ttool\trc\telapsed_s\tuser_s\tsys_s\tmax_rss_kb\n' >"$out/runs.tsv"
for round in $(seq 1 "$rounds"); do
  for source in "${sources[@]}"; do
    echo "round $round/$rounds: $source" >&2
    read_command "$source"
    (cd "$directory" && row clang++-compile "$cxx" "${arguments[@]}" -c -o /dev/null)
    (cd "$directory" && row clang++-syntax "$cxx" "${arguments[@]}" -fsyntax-only)
    # A warning the configuration makes an error is a finding, not a failure.
    row clang-tidy "$tidy" -p "$build" --quiet '--warnings-as-errors=-*' "$root/$source"
    # Its clang-tidy checks are measured in the clang-tidy row.
    row clangd "$clangd" --check="$root/$source" --check-locations=false --clang-tidy=false --compile-commands-dir="$build"
  done
done

summarize "$out/runs.tsv" >"$out/summary.tsv"
column -t -s "$(printf '\t')" "$out/summary.tsv"
echo "results: ${out#"$root"/}" >&2

failed="$(awk -F '\t' 'NR > 1 && $4 != 0' "$out/runs.tsv" | wc -l | tr -d ' ')"
if [ "$failed" -ne 0 ]; then
  echo "error: $failed of the runs failed; their rows in runs.tsv have a non-zero rc" >&2
  exit 1
fi
