#!/usr/bin/env bash
# Lists the failures in recent CI runs, grouped by test, so that a flaky test
# shows up as a trend rather than one red run at a time.
#
# Usage: tools/ci-flakes.sh [options]
#   --runs N        how many of the latest CI runs to read (default 100)
#   --branch NAME   only runs on this branch, such as main
#   --since DATE    only runs created on or after DATE (YYYY-MM-DD, UTC)
#   --details       under each failure, list every time it happened
#   --tsv           print one line per failure, tab-separated, and no summary
#
# Every attempt of a run counts, so a failure that a rerun hid still shows.
# The "rerun" column says how many of a failure's jobs passed when they were
# run again: the mark of a flake rather than a broken change.
#
# Needs gh, signed in. Job logs never change once a job ends, so what the
# script finds in each one is kept in ${XDG_CACHE_HOME:-~/.cache}/kool_spin/ci-flakes,
# and only new runs are read from GitHub. GitHub keeps logs for 90 days.
set -euo pipefail

runs=100
branch=""
since=""
details=0
tsv=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        --runs | --branch | --since)
            if [[ $# -lt 2 ]]; then
                echo "error: $1 needs a value" >&2
                exit 2
            fi
            ;;
    esac
    case "$1" in
        --runs) runs="$2"; shift 2 ;;
        --branch) branch="$2"; shift 2 ;;
        --since) since="$2"; shift 2 ;;
        --details) details=1; shift ;;
        --tsv) tsv=1; shift ;;
        -h | --help) sed -n '2,19s/^# \{0,1\}//p' "$0"; exit 0 ;;
        *) echo "error: unknown option $1 (try --help)" >&2; exit 2 ;;
    esac
done
if ! [[ "$runs" =~ ^[1-9][0-9]*$ ]]; then
    echo "error: --runs takes a positive number" >&2
    exit 2
fi
if [[ -n "$since" && ! "$since" =~ ^[0-9]{4}-[0-9]{2}-[0-9]{2}$ ]]; then
    echo "error: --since takes a date, YYYY-MM-DD" >&2
    exit 2
fi

cd "$(dirname "${BASH_SOURCE[0]}")/.."
api="repos/{owner}/{repo}/actions"
# Bump the version when parse_log changes what it finds, so cached results are redone.
cache="${XDG_CACHE_HOME:-$HOME/.cache}/kool_spin/ci-flakes/v3"
# Private folders: ks-library analyze shares kool_spin/ in the cache folder,
# and refuses it if the group or others can write to it.
(umask 077 && mkdir -p "$cache/attempts" "$cache/jobs")
tab=$'\t'
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

# gh api into a file, tried up to five times: GitHub sometimes answers 502.
# Prints gh's last error on failure.
fetch() {
    local out="$1" try
    shift
    for try in 1 2 3 4 5; do
        if gh api "$@" >"$out" 2>"$work/error"; then
            return 0
        fi
        case "$(cat "$work/error")" in
            *"HTTP 404"* | *"HTTP 410"*) break ;;
            # Job logs hold terminal escape sequences (colours). Newer versions
            # of gh refuse to print them without this option; older ones don't
            # know it, so it's added only when gh asks for it.
            *--allow-escape-sequences*)
                set -- "$@" --allow-escape-sequences
                continue
                ;;
        esac
        sleep $((try * 2))
    done
    echo "error: gh api $1: $(cat "$work/error")" >&2
    return 1
}

progress() {
    [[ -t 2 ]] && printf '\r\033[K%s' "$*" >&2
    return 0
}

# The runs, newest first: id, attempts, date, branch.
list_runs() {
    local page=1 query="per_page=100"
    [[ -n "$branch" ]] && query+="&branch=$branch"
    [[ -n "$since" ]] && query+="&created=%3E%3D$since"
    while :; do
        fetch "$work/page" "$api/workflows/ci.yml/runs?$query&page=$page" \
            --jq '.workflow_runs[] | [.id, .run_attempt, .created_at[0:10], .head_branch] | @tsv'
        [[ -s "$work/page" ]] || break
        cat "$work/page"
        page=$((page + 1))
        if [[ $(((page - 1) * 100)) -ge "$runs" ]]; then
            break
        fi
    done | awk -v runs="$runs" 'NR <= runs'
}

# One attempt's jobs: id, name, conclusion. An attempt is cached once all of its jobs have ended.
attempt_jobs() {
    local run="$1" attempt="$2" file="$cache/attempts/$1-$2.tsv"
    if [[ -f "$file" ]]; then
        cat "$file"
        return
    fi
    fetch "$work/jobs" "$api/runs/$run/attempts/$attempt/jobs?per_page=100" \
        --jq '.jobs[] | [.id, .name, .status, (.conclusion // "")] | @tsv'
    if ! awk -F'\t' '$3 != "completed" { found = 1 } END { exit found }' "$work/jobs"; then
        awk -F'\t' -v OFS='\t' '$3 == "completed" { print $1, $2, $4 }' "$work/jobs"
        return
    fi
    awk -F'\t' -v OFS='\t' '{ print $1, $2, $4 }' "$work/jobs" >"$file"
    cat "$file"
}

# Reads a job's log on stdin and prints what went wrong, one line each: kind, name, where.
#   test   a test that failed; name is the test, where is its first failed
#          check (file:line) or sanitizer report
#   hang   a test that started and never finished (the job ran out of time)
#   build  the job failed before its tests, or the lint job failed; where is the first error
#   other  none of these; where is the job's first error annotation
parse_log() {
    awk -v job="$1" '
        # Drops the directories from the path that starts s.
        function trim_path(s) {
            sub(/^[^ :]*\//, "", s)
            return s
        }
        {
            sub(/\r$/, "")
            sub(/^[0-9][0-9-]*T[0-9:.]*Z /, "")
        }
        /^ *Start +[0-9]+: / {
            n = $0
            sub(/^ *Start +/, "", n)
            num = n
            sub(/:.*/, "", num)
            sub(/^[0-9]+: /, "", n)
            # Newer versions of ctest add " (run 3/10)" when they repeat a test.
            sub(/ \(run [0-9]+\/[0-9]+\)$/, "", n)
            started[num] = n
            order[++count] = num
            current = ""
            next
        }
        # "12/700 Test #12: ...", or "Test #12: ..." when ctest repeats a test.
        /^ *([0-9]+\/[0-9]+ )?Test +#[0-9]+: / {
            num = $0
            sub(/^ *([0-9]+\/[0-9]+ )?Test +#/, "", num)
            sub(/:.*/, "", num)
            done[num] = 1
            current = ""
            i = index($0, "***")
            status = substr($0, i + 3)
            sub(/ +[0-9.]+ sec$/, "", status)
            if (i > 0 && status != "Skipped" && status != "Disabled") {
                current = num
                failed[++failures] = num
                state[num] = status
            }
            next
        }
        current != "" && where[current] == "" {
            if ($0 ~ /: FAILED:$/) {
                s = trim_path($0)
                sub(/: FAILED:$/, "", s)
                where[current] = s
            } else if ($0 ~ /(ThreadSanitizer|AddressSanitizer|LeakSanitizer|RealtimeSanitizer|UndefinedBehaviorSanitizer): |runtime error: /) {
                s = $0
                sub(/^.*(WARNING|ERROR): /, "", s)
                sub(/ \(pid=[0-9]+\)/, "", s)
                where[current] = trim_path(s)
            }
        }
        build == "" && ($0 ~ /: (fatal )?error: / || $0 ~ /undefined reference to|^Undefined symbols|^CMake Error/) {
            build = trim_path($0)
        }
        lint == "" && $0 ~ /: (warning|error): / {
            lint = trim_path($0)
        }
        /^##\[start-action display=/ {
            step = $0
            sub(/^##\[start-action display=/, "", step)
            sub(/;id=.*/, "", step)
        }
        other == "" && /^##\[error\]/ {
            other = $0
            sub(/^##\[error\]/, "", other)
            if (said != "") other = said
            if (step != "") other = step ": " other
        }
        $0 != "" && !/^##\[|^\[command\]|^shell: |^env:|^  [A-Z_]+: / {
            said = $0
        }
        END {
            found = 0
            for (k = 1; k <= failures; k++) {
                num = failed[k]
                w = where[num]
                if (w == "") w = state[num]
                else if (state[num] != "Failed") w = state[num] ": " w
                printf "test\t%s\t%s\n", started[num], w
                found = 1
            }
            for (k = 1; k <= count; k++) {
                num = order[k]
                if (!(num in done)) {
                    printf "hang\t%s\t\n", started[num]
                    found = 1
                }
            }
            if (found) exit
            if (job == "Lint" && lint != "") printf "build\tLint\t%s\n", lint
            else if (build != "" && count == 0) printf "build\tconfiguring or compiling\t%s\n", build
            else printf "other\t%s\t%s\n", job, other
        }
    '
}

# What went wrong in one job, cached: kind, name, where.
job_failures() {
    local id="$1" name="$2" file="$cache/jobs/$1.tsv"
    if [[ ! -f "$file" ]]; then
        if fetch "$work/log" "$api/jobs/$id/logs"; then
            parse_log "$name" <"$work/log" >"$file"
        elif grep -q "HTTP 404\|HTTP 410" "$work/error"; then
            printf 'other\t%s\tno log (GitHub keeps them for 90 days)\n' "$name" >"$file"
        else
            exit 1
        fi
    fi
    cat "$file"
}

# Why a job was cancelled: timeout, no-runner, or superseded (by a newer push, or by hand).
cancel_reason() {
    local id="$1" file="$cache/jobs/$1.cancel"
    if [[ ! -f "$file" ]]; then
        local message
        fetch "$work/annotations" "repos/{owner}/{repo}/check-runs/$id/annotations" --jq '.[].message'
        message="$(cat "$work/annotations")"
        case "$message" in
            *"maximum execution time"*) echo timeout >"$file" ;;
            *"not acquired"*) echo no-runner >"$file" ;;
            *) echo superseded >"$file" ;;
        esac
    fi
    cat "$file"
}

repo="$(gh repo view --json nameWithOwner --jq .nameWithOwner)"
list_runs >"$work/runs"
if [[ ! -s "$work/runs" ]]; then
    echo "No CI runs found." >&2
    exit 1
fi

# One line per failure: date, run, attempt, branch, job, kind, name, where, rerun passed (1 or 0), url.
: >"$work/records"
: >"$work/skipped"
total=$(($(wc -l <"$work/runs")))
seen=0
while IFS="$tab" read -r run attempts date head; do
    seen=$((seen + 1))
    progress "Reading run $seen of $total ($run)"
    : >"$work/all"
    for ((a = 1; a <= attempts; a++)); do
        attempt_jobs "$run" "$a" | sed "s/^/$a$tab/" >>"$work/all"
    done
    while IFS="$tab" read -r a id job conclusion; do
        case "$conclusion" in
            failure | timed_out) ;;
            cancelled)
                reason="$(cancel_reason "$id")"
                if [[ "$reason" != timeout ]]; then
                    echo "$reason" >>"$work/skipped"
                    continue
                fi
                ;;
            *) continue ;;
        esac
        # Did the same job pass in a later attempt of this run?
        rerun=$(awk -F'\t' -v a="$a" -v job="$job" \
            '$1 > a && $3 == job && $4 == "success" { found = 1 } END { print found + 0 }' "$work/all")
        url="https://github.com/$repo/actions/runs/$run/job/$id"
        job_failures "$id" "$job" | while IFS="$tab" read -r kind name where; do
            if [[ "$conclusion" == cancelled && "$kind" == other ]]; then
                kind=hang name="$job" where="the job ran out of time"
            fi
            printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
                "$date" "$run" "$a" "$head" "$job" "$kind" "$name" "$where" "$rerun" "$url"
        done >>"$work/records"
    done <"$work/all"
done <"$work/runs"
progress ""

if [[ "$tsv" == 1 ]]; then
    sort -t"$tab" -k1,1r -k2,2nr "$work/records"
    exit 0
fi

first=$(tail -n 1 "$work/runs" | cut -f3)
last=$(head -n 1 "$work/runs" | cut -f3)
jobs=$(cut -f2,3,5 "$work/records" | sort -u | wc -l | tr -d ' ')
echo "CI runs: $total, from $first to $last${branch:+, on $branch}. Failed jobs: $jobs."
echo

if [[ -s "$work/records" ]]; then
    # Group by kind and name; most frequent first, then the most recent.
    awk -F'\t' -v details="$details" '
        function add(list, item,    n) {
            n = count[list SUBSEP item]++
            if (n == 0) items[list] = items[list] "\034" item
        }
        function show(list,    parts, n, k, out, item, c) {
            n = split(substr(items[list], 2), parts, "\034")
            out = ""
            for (k = 1; k <= n && k <= 4; k++) {
                item = parts[k]
                c = count[list SUBSEP item]
                out = out (k > 1 ? ", " : "") item (c > 1 ? " (" c ")" : "")
            }
            if (n > 4) out = out ", and " (n - 4) " more"
            return out
        }
        {
            key = $6 "\t" $7
            times[key]++
            reruns[key] += $9
            if ($1 > lastseen[key]) lastseen[key] = $1
            add(key "j", $5)
            add(key "b", $4)
            if ($8 != "") add(key "w", $8)
            each[key] = each[key] "\034" $1 "  " $5 "  " $4 (($3 > 1) ? " (attempt " $3 ")" : "") "\n" \
                "        " ($8 != "" ? $8 "\n        " : "") $10
        }
        END {
            for (key in times) {
                split(key, kn, "\t")
                text = sprintf("%3d  %5s  %s  %-5s %s\n", times[key], reruns[key] "/" times[key], lastseen[key], kn[1], kn[2])
                text = text "                              " show(key "j") "; " show(key "b") "\n"
                w = show(key "w")
                if (w != "") text = text "                              " w "\n"
                if (details) {
                    m = split(substr(each[key], 2), lines, "\034")
                    for (k = 1; k <= m; k++) text = text "      " lines[k] "\n"
                }
                gsub(/\n/, "\035", text)
                printf "%06d\t%s\t%s\n", times[key], lastseen[key], text
            }
        }
    ' "$work/records" | sort -t"$tab" -k1,1r -k2,2r | cut -f3 | tr '\035' '\n' |
        { echo "  n  rerun  last seen   kind  failure"; cat; }
else
    echo "No failures."
fi

if [[ -s "$work/skipped" ]]; then
    echo
    sort "$work/skipped" | uniq -c | awk '
        function jobs(n) { return n == 1 ? "1 job" : n " jobs" }
        $2 == "no-runner" { printf "Not counted: %s that never got a runner.\n", jobs($1) }
        $2 == "superseded" { printf "Not counted: %s cancelled by a newer push or by hand.\n", jobs($1) }
    '
fi
