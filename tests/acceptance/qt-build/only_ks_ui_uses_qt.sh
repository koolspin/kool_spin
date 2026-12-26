#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Checks that ks-ui names a Qt library among those it loads, so the check
# works, and that no other program does (specs/qt-build/spec.md requirement 9).
#
# Usage: only_ks_ui_uses_qt.sh <ks-ui> <other program>...
set -uo pipefail

libraries() {
    if [[ "$(uname)" == Darwin ]]; then
        otool -L "$1" | tail -n +2
    else
        readelf --dynamic --wide "$1" | grep NEEDED
    fi
}

ks_ui="$1"
shift
failures=0

if ! libraries "$ks_ui" | grep -Eq 'libQt6|Qt[A-Z][A-Za-z]*\.framework'; then
    echo "FAIL: $ks_ui names no Qt library:"
    libraries "$ks_ui"
    failures=1
fi
for program in "$@"; do
    found="$(libraries "$program")"
    if [[ -z "$found" ]]; then
        echo "FAIL: can't list the libraries of $program"
        failures=1
    elif grep -E 'Qt' <<<"$found"; then
        echo "FAIL: $program uses Qt"
        failures=1
    fi
done
exit "$failures"
