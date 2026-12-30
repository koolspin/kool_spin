#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Starts ks-ui offscreen, waits for the line it writes at its first frame, and
# checks that it's the only one, and that ks-ui then keeps running until it's
# stopped (specs/qt-build/spec.md requirements 11 and 13). Where Qt draws in
# software, there's one more, which says that the waveforms can't be drawn
# (specs/waveforms/spec.md requirement 22).
#
# Usage: opens_window.sh <ks-ui> <Qt version>
set -uo pipefail

ks_ui="$1"
qt_version="$2"
scratch="$(mktemp -d)"
pid=""
finish() {
    if [[ -n "$pid" ]]; then
        kill -KILL "$pid" 2>/dev/null
        wait "$pid" 2>/dev/null
    fi
    rm -rf "$scratch"
}
trap finish EXIT

fail() {
    echo "FAIL: $1"
    echo "--- ks-ui's output:"
    cat "$scratch/output"
    exit 1
}

# Into a file, so that a leftover ks-ui can't hold ctest's pipe open. With a
# runtime directory of its own, where no kool_spin runs: the default is the
# developer's session (specs/ui-process/spec.md). Without Qt's font warnings: the
# offscreen platform's default font is "Sans Serif", which macOS doesn't have, and
# Qt there warns how long it took to look for another.
QT_QPA_PLATFORM=offscreen QT_LOGGING_RULES="qt.qpa.fonts.warning=false" \
    "$ks_ui" --runtime-dir "$scratch" >"$scratch/output" 2>&1 </dev/null &
pid=$!

# Up to 60 s, which only a hang reaches.
for ((i = 0; i < 600; i++)); do
    grep -q 'window open' "$scratch/output" && break
    kill -0 "$pid" 2>/dev/null || fail "ks-ui ended before its window opened"
    sleep 0.1
done

version="${qt_version//./\\.}"
grep -Eqx "ks-ui: window open \(Qt $version, offscreen, [A-Za-z0-9 ]+\)" "$scratch/output" ||
    fail "no line says that the window is open, with the version, platform, and graphics API"

# Nothing closes the window, so it stays.
sleep 1
kill -0 "$pid" 2>/dev/null || fail "ks-ui ended by itself"
lines=1
if grep -q ', software)$' "$scratch/output"; then
    lines=2
    [[ "$(grep -Fxc "ks-ui: No graphics driver: the waveforms can't be drawn" "$scratch/output")" -eq 1 ]] ||
        fail "it doesn't say that the waveforms can't be drawn"
fi
[[ "$(wc -l <"$scratch/output")" -eq "$lines" ]] || fail "it wrote more than $lines line(s)"

kill -TERM "$pid"
for ((i = 0; i < 600; i++)); do
    kill -0 "$pid" 2>/dev/null || exit 0
    sleep 0.1
done
fail "ks-ui didn't end on SIGTERM"
