#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Guardrail: proves that qmllint, with our .qmllint.ini, fails on a warning,
# which it doesn't by default. The QML is written here, not in a .qml file,
# because tools/lint.sh checks every one of those.
#
# Usage: qml_lint_test.sh <qmllint>
set -uo pipefail

qmllint="$1"
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
scratch="$(mktemp -d)"
trap 'rm -rf "$scratch"' EXIT

# qmllint takes its settings from the nearest folder above the file.
cp "$root/.qmllint.ini" "$scratch/" || exit 1

write_qml() { # write_qml <file> <expression>
    cat >"$scratch/$1" <<EOF
import QtQuick

Item {
    id: root

    width: $2
}
EOF
}
write_qml Good.qml "root.height"
write_qml Bad.qml "no_such_name.height"

failures=0
if ! "$qmllint" "$scratch/Good.qml"; then
    echo "FAIL: qmllint fails on a file without a mistake"
    failures=1
fi
output="$("$qmllint" "$scratch/Bad.qml" 2>&1)"
status=$?
echo "$output"
if [[ $status -eq 0 ]]; then
    echo "FAIL: qmllint passes a file that uses an unknown name"
    failures=1
elif ! grep -q 'unqualified' <<<"$output"; then
    echo "FAIL: qmllint failed, but not for the unknown name"
    failures=1
fi
exit "$failures"
