#!/usr/bin/env bash
# Runs the hardware tier: the [hardware] tests, in a release build, on one of
# the reference machines, and records what they measured in
# docs/hardware/<machine>.md (docs/process.md, "Timing: CI and the hardware
# tier").
#
# Usage: tools/hardware.sh <machine>
#   machine   the reference machine's name in the results, such as
#             linux-desktop or macbook: lowercase letters, digits, and '-'.
#
# Run it on an idle machine, plugged in, with nothing else building or
# playing. It refuses to run on battery. Commit the results file with the
# change it measures.
#
# Written for the bash 3.2 that macOS ships.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
machine="${1:-}"
if [[ $# -ne 1 || ! "$machine" =~ ^[a-z0-9][a-z0-9-]*$ ]]; then
    echo "usage: tools/hardware.sh <machine>  (lowercase letters, digits, and '-')" >&2
    exit 2
fi
cd "$root"

# What the machine is, and the state it's in.
case "$(uname -s)" in
    Linux)
        os="$(uname -sr) $(uname -m)"
        cpu="$(grep -m1 'model name' /proc/cpuinfo | sed 's/.*: //')"
        load="$(cut -d' ' -f1 /proc/loadavg)"
        # A wireless mouse's or keyboard's battery has the scope "Device":
        # only the machine's own count.
        power="mains (no battery)"
        for supply in /sys/class/power_supply/*; do
            [[ -r "$supply/type" ]] || continue
            if [[ -r "$supply/scope" && "$(cat "$supply/scope")" == "Device" ]]; then
                continue
            fi
            if [[ "$(cat "$supply/type")" == "Battery" ]]; then
                power="battery"
                break
            fi
        done
        if [[ "$power" == "battery" ]]; then
            for supply in /sys/class/power_supply/*; do
                [[ -r "$supply/type" && -r "$supply/online" ]] || continue
                if [[ "$(cat "$supply/type")" == "Mains" && "$(cat "$supply/online")" == "1" ]]; then
                    power="mains"
                fi
            done
        fi
        ;;
    Darwin)
        os="$(sw_vers -productName) $(sw_vers -productVersion) $(uname -m)"
        cpu="$(sysctl -n machdep.cpu.brand_string)"
        load="$(sysctl -n vm.loadavg | awk '{print $2}')"
        if pmset -g ps | head -1 | grep -q "AC Power"; then
            power="mains"
        else
            power="battery"
        fi
        ;;
    *)
        echo "error: the hardware tier runs on Linux and macOS" >&2
        exit 1
        ;;
esac
if [[ "$power" == "battery" ]]; then
    echo "error: on battery: plug the machine in, so that it runs at full speed" >&2
    exit 1
fi

commit="$(git rev-parse --short HEAD)"
if [[ -n "$(git status --porcelain --untracked-files=no)" ]]; then
    commit="$commit, with local changes"
fi

cmake --preset release
cmake --build --preset release

mkdir -p build/hardware
started="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
log="build/hardware/$machine-$(date -u +%Y%m%dT%H%M%SZ).log"
set +e
ctest --preset hardware --verbose 2>&1 | tee "$log"
status=${PIPESTATUS[0]}
set -e

# ctest --verbose puts "<test number>: " before each line of a test's output.
rows="$(sed -n 's/^[0-9]*: hardware: \(.*\): \([^ ]*\) \([^ ]*\) (limit \([^ ]*\) [^)]*)$/| \1 | \2 \3 | \4 \3 |/p' "$log")"

results="docs/hardware/$machine.md"
mkdir -p docs/hardware
if [[ ! -f "$results" ]]; then
    {
        echo "# Hardware tier: $machine"
        echo
        echo "What tools/hardware.sh measured on this machine, newest last (docs/process.md, \"Timing: CI and the hardware tier\")."
    } >"$results"
fi
{
    echo
    echo "## $started, $commit"
    echo
    echo "- **Machine:** $os; $cpu; on $power; load $load when it started."
    if [[ $status -eq 0 ]]; then
        echo "- **Result:** every [hardware] test passed."
    else
        echo "- **Result:** ctest failed, with status $status: see the log, $log, which isn't committed."
    fi
    if [[ -n "$rows" ]]; then
        echo
        echo "| Measurement | Value | Limit |"
        echo "|---|---|---|"
        echo "$rows"
    fi
} >>"$results"

echo
echo "Recorded in $results."
exit "$status"
