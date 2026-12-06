# shellcheck shell=bash
# Shared by the measurements in bench/. Source it; it defines functions only.
# Runs on Linux with GNU time and on macOS with its /usr/bin/time, in bash 3.2.

# Prints the machine and the load on it, without its name or any path.
machine_info() {
  echo "os: $(uname -srm)"
  if [ "$(uname -s)" = Darwin ]; then
    echo "cpu: $(sysctl -n machdep.cpu.brand_string)"
    echo "memory_kb: $(($(sysctl -n hw.memsize) / 1024))"
  else
    echo "cpu: $(sed -n 's/^model name[[:space:]]*: //p' /proc/cpuinfo | head -1)"
    echo "memory_kb: $(sed -n 's/^MemTotal: *\([0-9]*\) kB$/\1/p' /proc/meminfo)"
  fi
  echo "cores: $(getconf _NPROCESSORS_ONLN)"
  echo "load: $(uptime | sed 's/.*load average[s]*: //')"
}

# Prints the line of a tool's --version output that names the version, or its
# first line when none says "version".
tool_version() {
  "$1" --version 2>&1 | awk 'NR == 1 { first = $0 } tolower($0) ~ /version/ { print; found = 1; exit } END { if (!found) { print first } }'
}

# Prints the path of a tool, or stops naming the variable that picks another.
find_tool() {
  if ! command -v "$1"; then
    echo "error: no $1 on PATH; $2 names another" >&2
    exit 1
  fi
}

# Stops unless the value given to an option is a whole number from 1.
require_count() {
  case "$2" in
    '' | *[!0-9]* | 0*)
      echo "error: $1 takes a whole number from 1, not '$2'" >&2
      exit 2
      ;;
  esac
}

# Stops unless /usr/bin/time is there, and on Linux is GNU time.
require_time() {
  if [ "$(uname -s)" = Darwin ]; then
    [ -x /usr/bin/time ] && return
  elif /usr/bin/time --version 2>&1 | grep -q 'GNU'; then
    return
  fi
  echo "error: /usr/bin/time is missing or is not GNU time; on Debian and Ubuntu it comes with the time package" >&2
  exit 1
}

# Runs a command once with its output discarded and prints
# "rc elapsed_s user_s sys_s max_rss_kb".
measure() {
  measure_into /dev/null "$@"
}

# Runs a command once with its output written to the file given first and
# prints what measure prints.
measure_into() {
  local output="$1" report rc
  shift
  report="$(mktemp)"
  if [ "$(uname -s)" = Darwin ]; then
    /usr/bin/time -l -o "$report" "$@" >"$output" 2>&1 && rc=0 || rc=$?
    awk -v rc="$rc" '
      / real / { elapsed = $1; user = $3; sys = $5 }
      /maximum resident set size/ { rss = int($1 / 1024) }
      END { print rc, elapsed, user, sys, rss }
    ' "$report"
  else
    /usr/bin/time -f '%e %U %S %M' -o "$report" "$@" >"$output" 2>&1 && rc=0 || rc=$?
    echo "$rc $(tail -n 1 "$report")"
  fi
  rm -f "$report"
}

# Prints the seconds since a fixed point, to the hundredth on Linux and to the
# second on macOS.
now() {
  if [ -r /proc/uptime ]; then
    cut -d ' ' -f 1 /proc/uptime
  else
    date +%s
  fi
}

# Prints "cpu_s rss_kb peak_rss_kb" of a running process: the CPU seconds it
# has used, its resident memory and the most it has had resident. macOS keeps
# no peak for another process, so there the peak is the resident memory.
sample_process() {
  if [ -r "/proc/$1/stat" ]; then
    awk -v ticks="$(getconf CLK_TCK)" '
      FILENAME ~ /stat$/ { sub(/.*\) /, ""); cpu = ($12 + $13) / ticks }
      /^VmRSS:/ { rss = $2 }
      /^VmHWM:/ { peak = $2 }
      END { printf "%.2f %d %d\n", cpu, rss, peak }
    ' "/proc/$1/stat" "/proc/$1/status"
  else
    ps -o time=,rss= -p "$1" | awk '{
      n = split($1, parts, ":")
      cpu = 0
      for (i = 1; i <= n; i++) { cpu = cpu * 60 + parts[i] }
      printf "%.2f %d %d\n", cpu, $2, $2
    }'
  fi
}

# The awk function the summaries share: sorts values[1..n] and returns their
# median, minimum, maximum and sample standard deviation, tab separated.
stats_awk='
  function stats(values, n,    i, j, t, mean, sq) {
    for (i = 2; i <= n; i++) {
      for (j = i; j > 1 && values[j - 1] > values[j]; j--) {
        t = values[j]; values[j] = values[j - 1]; values[j - 1] = t
      }
    }
    mean = 0
    for (i = 1; i <= n; i++) { mean += values[i] }
    mean /= n
    sq = 0
    for (i = 1; i <= n; i++) { sq += (values[i] - mean) ^ 2 }
    return sprintf("%.2f\t%.2f\t%.2f\t%.2f", \
      (n % 2 ? values[(n + 1) / 2] : (values[n / 2] + values[n / 2 + 1]) / 2), \
      values[1], values[n], (n > 1 ? sqrt(sq / (n - 1)) : 0))
  }
'

# Reads a runs.tsv with one row per run of a tool on a file,
#
#   round  file  tool  rc  elapsed_s  user_s  sys_s  max_rss_kb
#
# and prints, for each tool, the median, minimum, maximum and standard
# deviation over the rounds of the elapsed and CPU (user + sys) seconds summed
# over the files, the largest max_rss_kb of any run, and the number of runs
# that failed.
summarize() {
  awk -F '\t' "$stats_awk"'
    NR == 1 { next }
    {
      key = $3 SUBSEP $1
      if (!($3 in seen)) { seen[$3] = 1; tools[++ntools] = $3 }
      if (!(key in elapsed)) { rounds[$3] = rounds[$3] " " $1 }
      elapsed[key] += $5
      cpu[key] += $6 + $7
      if ($8 > rss[$3]) { rss[$3] = $8 }
      if ($4 != 0) { failed[$3]++ }
      files[$3 SUBSEP $2] = 1
    }
    END {
      print "tool\trounds\tfiles\telapsed_median\telapsed_min\telapsed_max\telapsed_sd\tcpu_median\tcpu_min\tcpu_max\tcpu_sd\tmax_rss_kb\tfailed"
      for (k in files) { split(k, parts, SUBSEP); nfiles[parts[1]]++ }
      for (t = 1; t <= ntools; t++) {
        tool = tools[t]
        n = split(substr(rounds[tool], 2), ids, " ")
        for (i = 1; i <= n; i++) {
          e[i] = elapsed[tool SUBSEP ids[i]]
          c[i] = cpu[tool SUBSEP ids[i]]
        }
        printf "%s\t%d\t%d\t%s\t%s\t%d\t%d\n", tool, n, nfiles[tool], stats(e, n), stats(c, n), rss[tool], failed[tool]
      }
    }
  ' "$1"
}

# Reads a runs.tsv with one row per round, the round in the first column and a
# number in each of the others, and prints for each of those columns its
# median, minimum, maximum and standard deviation over the rounds.
summarize_rounds() {
  awk -F '\t' "$stats_awk"'
    NR == 1 { for (i = 2; i <= NF; i++) { names[i] = $i }; ncolumns = NF; next }
    { n++; for (i = 2; i <= ncolumns; i++) { value[i, n] = $i } }
    END {
      print "value\tmedian\tmin\tmax\tsd"
      for (i = 2; i <= ncolumns; i++) {
        for (j = 1; j <= n; j++) { values[j] = value[i, j] }
        print names[i] "\t" stats(values, n)
      }
    }
  ' "$1"
}
