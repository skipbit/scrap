#!/bin/bash
#
# Measures the load clangd puts on the machine while it builds its background
# index of a project and while it stays up afterwards.
#
#   bench/clangd-load.sh [-b <build-dir>] [-r <rounds>] [-i <idle-seconds>]
#                        [-j <workers>] [-t <limit-seconds>] [<source>...]
#
# Each round starts clangd on a copy of the compile_commands.json of the build
# directory, build/debug unless -b names another, in a new temporary
# directory, so that clangd builds the index there from nothing and leaves the
# index of the project alone. The copy holds every entry, or those of the
# sources given as paths from the root of the repository. clangd opens the
# first source of the copy, builds the index with as many workers as -j names,
# or its own default, and then stays up with the source open for 60 seconds
# unless -i names another number. The process is read every second, in each
# of 3 rounds unless -r names another number. The tool is the first clangd on
# PATH, or the one CLANGD names.
#
# Writes bench/results/clangd-load-<time>/ with machine.txt, runs.tsv,
# samples.tsv and summary.tsv, and prints the summary. Exits with 1 when an
# entry failed to index, and stops with the log of clangd in the results when
# clangd stops or the index takes longer than 3600 seconds, or the seconds -t
# names.

set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=bench/lib/measure.sh
. "$root/bench/lib/measure.sh"

build="$root/build/debug"
rounds=3
idle=60
workers=
limit=3600
while getopts 'b:r:i:j:t:' option; do
  case "$option" in
    b) build="$(cd "$OPTARG" && pwd)" ;;
    r)
      require_count -r "$OPTARG"
      rounds="$OPTARG"
      ;;
    i)
      require_count -i "$OPTARG"
      idle="$OPTARG"
      ;;
    j)
      require_count -j "$OPTARG"
      workers="$OPTARG"
      ;;
    t)
      require_count -t "$OPTARG"
      limit="$OPTARG"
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
if ! command -v jq >/dev/null; then
  echo "error: no jq on PATH" >&2
  exit 1
fi
clangd="$(find_tool "${CLANGD:-clangd}" CLANGD)"

scratch="$(mktemp -d)"
clangd_pid=
# Stops clangd and removes the temporary directories.
clean_up() {
  if [ -n "$clangd_pid" ]; then
    kill "$clangd_pid" 2>/dev/null || true
    wait "$clangd_pid" 2>/dev/null || true
  fi
  rm -rf "$scratch"
}
trap clean_up EXIT
trap 'exit 130' INT TERM

# The entries clangd indexes, written once and copied into each round.
entries="$scratch/compile_commands.json"
if [ "$#" -eq 0 ]; then
  cp "$database" "$entries"
else
  for source in "$@"; do
    printf '%s\n' "$root/$source"
  done | jq -R . | jq -s --slurpfile database "$database" '. as $files | [$database[0][] | select(.file as $file | $files | index($file))]' >"$entries"
  if [ "$(jq '[.[].file] | unique | length' "$entries")" -ne "$(printf '%s\n' "$@" | sort -u | wc -l)" ]; then
    echo "error: not every source given has a command in $database" >&2
    exit 1
  fi
fi
count="$(jq length "$entries")"
opened="$(jq -r '.[0].file' "$entries")"

out="$root/bench/results/clangd-load-$(date -u +%Y%m%dT%H%M%SZ)"
mkdir -p "$root/bench/results"
mkdir "$out"

{
  machine_info
  echo "clangd: $(tool_version "$clangd")"
  echo "workers: ${workers:-the default of clangd}"
  echo "idle_s: $idle"
  echo "rounds: $rounds"
  echo "entries: $count"
  case "$opened" in
    "$root"/*) echo "opened: ${opened#"$root"/}" ;;
    *) echo "opened: $(basename "$opened"), outside the repository" ;;
  esac
} >"$out/machine.txt"

# A message to clangd after it stopped fails instead of ending the script.
trap '' PIPE

# Stops with the log of clangd in the results.
stop() {
  cp "$work/log" "$out/clangd-$round.log"
  echo "error: $1; the log of clangd is in ${out#"$root"/}/clangd-$round.log" >&2
  exit 1
}

# Stops unless clangd is still running.
require_clangd() {
  if ! kill -0 "$clangd_pid" 2>/dev/null; then
    clangd_pid=
    stop "clangd stopped while $1"
  fi
}

# Sends one message to clangd, in the form --input-style=delimited reads.
send() {
  printf '%s\n---\n' "$1" >&3 2>/dev/null || stop "clangd stopped reading messages"
}

# Prints how many paths the log names in lines that match the pattern, each
# path once.
count_paths() {
  sed -n "s/$1/\1/p" "$work/log" | sort -u | wc -l | tr -d ' '
}

# Reads clangd once and appends the sample; sets cpu, rss, peak, the most
# clangd has had resident so far, and largest, the most read in the phase.
read_sample() {
  local sample_peak
  read -r cpu rss sample_peak <<<"$(sample_process "$clangd_pid")"
  if [ "$sample_peak" -gt "$peak" ]; then
    peak="$sample_peak"
  fi
  if [ "$rss" -gt "$largest" ]; then
    largest="$rss"
  fi
  printf '%s\t%s\t%s\t%s\t%s\n' "$round" "$1" "$(awk -v a="$started" -v b="$(now)" 'BEGIN { printf "%.2f", b - a }')" "$cpu" "$rss" >>"$out/samples.tsv"
}

# Prints the seconds between the first and the last line of the log that
# match the patterns, from their times of day.
log_span() {
  awk -v first="$1" -v last="$2" '
    function seconds(line,    t) {
      t = substr(line, 3, 12)
      return substr(t, 1, 2) * 3600 + substr(t, 4, 2) * 60 + substr(t, 7)
    }
    $0 ~ first && start == "" { start = seconds($0) }
    $0 ~ last { end = seconds($0) }
    END { span = end - start; if (span < 0) { span += 86400 }; printf "%.2f", span }
  ' "$work/log"
}

printf 'round\tphase\tt_s\tcpu_s\trss_kb\n' >"$out/samples.tsv"
printf 'round\tentries\tindexed\tfailed\tindex_elapsed_s\tindex_cpu_s\tindex_peak_rss_kb\tindex_disk_kb\tidle_elapsed_s\tidle_cpu_s\tidle_rss_kb\tidle_max_rss_kb\tpeak_rss_kb\n' >"$out/runs.tsv"
for round in $(seq 1 "$rounds"); do
  echo "round $round/$rounds: indexing $count entries" >&2
  work="$scratch/round-$round"
  mkdir "$work"
  cp "$entries" "$work/compile_commands.json"
  mkfifo "$work/in"
  arguments=(--input-style=delimited --background-index --log=info "--compile-commands-dir=$work")
  if [ -n "$workers" ]; then
    arguments+=(-j "$workers")
  fi
  "$clangd" "${arguments[@]}" <"$work/in" >"$work/out" 2>"$work/log" &
  clangd_pid=$!
  exec 3>"$work/in"
  started="$(now)"
  send '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"processId":null,"rootUri":null,"capabilities":{}}}'
  send '{"jsonrpc":"2.0","method":"initialized","params":{}}'
  send "$(jq -cn --arg uri "file://$opened" --rawfile text "$opened" '{jsonrpc: "2.0", method: "textDocument/didOpen", params: {textDocument: {uri: $uri, languageId: "cpp", version: 1, text: $text}}}')"

  # The index is built when every entry clangd queued has been indexed or has
  # failed.
  peak=0
  largest=0
  while :; do
    sleep 1
    require_clangd indexing
    read_sample index
    queued="$(sed -n 's/.*Enqueueing \([0-9]*\) commands for indexing.*/\1/p' "$work/log" | head -1)"
    indexed="$(count_paths '.*\] Indexed \(\/.*\) ([0-9]* symbols.*')"
    failed="$(count_paths '.*\] Indexing \(.*\) failed.*')"
    if [ -n "$queued" ] && [ $((indexed + failed)) -ge "$queued" ]; then
      break
    fi
    if awk -v a="$started" -v b="$(now)" -v limit="$limit" 'BEGIN { exit !(b - a > limit) }'; then
      stop "the index took longer than $limit seconds"
    fi
  done
  require_clangd indexing
  read_sample index
  index_cpu="$cpu"
  index_peak="$peak"
  index_elapsed="$(log_span 'Enqueueing [0-9]+ commands' 'Indexed /|Indexing .* failed')"
  index_disk=0
  if [ -d "$work/.cache/clangd/index" ]; then
    index_disk="$(du -sk "$work/.cache/clangd/index" | cut -f 1)"
  fi

  echo "round $round/$rounds: staying up for $idle seconds" >&2
  largest=0
  idle_started="$(now)"
  for _ in $(seq 1 "$idle"); do
    sleep 1
    require_clangd "staying up"
    read_sample idle
  done
  idle_elapsed="$(awk -v a="$idle_started" -v b="$(now)" 'BEGIN { printf "%.2f", b - a }')"
  idle_cpu="$(awk -v a="$index_cpu" -v b="$cpu" 'BEGIN { printf "%.2f", b - a }')"

  send '{"jsonrpc":"2.0","id":2,"method":"shutdown"}'
  send '{"jsonrpc":"2.0","method":"exit"}'
  exec 3>&-
  status=0
  wait "$clangd_pid" || status=$?
  clangd_pid=
  if [ "$status" -ne 0 ]; then
    stop "clangd exited with $status when asked to"
  fi
  rm -rf "$work"
  printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$round" "$queued" "$indexed" "$failed" "$index_elapsed" "$index_cpu" "$index_peak" "$index_disk" "$idle_elapsed" "$idle_cpu" "$rss" "$largest" "$peak" >>"$out/runs.tsv"
done

summarize_rounds "$out/runs.tsv" >"$out/summary.tsv"
column -t -s "$(printf '\t')" "$out/summary.tsv"
echo "results: ${out#"$root"/}" >&2

failed="$(awk -F '\t' 'NR > 1 { sum += $4 } END { print sum + 0 }' "$out/runs.tsv")"
if [ "$failed" -ne 0 ]; then
  echo "error: $failed of the entries failed to index; clangd logs 'Indexing ... failed' for them" >&2
  exit 1
fi
