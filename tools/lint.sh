#!/usr/bin/env bash
# Checks kool_spin's own sources: C++ with clang-format and clang-tidy, and QML
# with qmlformat and qmllint, any warning of which is a failure (.qmllint.ini).
#
# Usage: tools/lint.sh [--fix] [build-dir]
#   --fix       reformat files in place instead of only checking them
#   build-dir   a configured preset build directory (default: build/debug);
#               clang-tidy reads its compile_commands.json. Its Qt has the QML
#               tools, and its KoolSpin module tells qmllint about our types. In
#               a build with KS_BUILD_UI off, clang-tidy skips the UI's code, and
#               the QML isn't checked.
#
# CLANG_FORMAT, CLANG_TIDY, and RUN_CLANG_TIDY override the tool paths.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
fix=0
if [[ "${1:-}" == "--fix" ]]; then
    fix=1
    shift
fi
build_dir="${1:-$root/build/debug}"

# Prefer the pinned LLVM version (apt.llvm.org names), then unversioned names (Homebrew).
pick() {
    local name
    for name in "$@"; do
        if command -v "$name" >/dev/null 2>&1; then
            echo "$name"
            return
        fi
    done
    echo "error: none of $* found" >&2
    exit 1
}
clang_format="${CLANG_FORMAT:-$(pick clang-format-21 clang-format)}"
clang_tidy="${CLANG_TIDY:-$(pick clang-tidy-21 clang-tidy)}"
run_clang_tidy="${RUN_CLANG_TIDY:-$(pick run-clang-tidy-21 run-clang-tidy)}"

cd "$root"
sources=('src/*.cpp' 'src/*.h' 'tests/*.cpp' 'tests/*.h' 'fuzz/*.cpp' 'fuzz/*.h')

# Tracked files plus new files not yet added (but not ignored ones).
list_sources() {
    git ls-files -z --cached --others --exclude-standard -- "${sources[@]}"
}

list_qml() {
    git ls-files -z --cached --others --exclude-standard -- 'src/*.qml' 'tests/*.qml'
}

# Run every check, then fail if any of them failed, so one run reports all problems.
status=0

echo "== clang-format ($clang_format)"
if ((fix)); then
    list_sources | xargs -0 "$clang_format" -i || status=1
else
    list_sources | xargs -0 "$clang_format" --dry-run --Werror || status=1
fi

echo "== clang-tidy ($clang_tidy)"
if [[ ! -f "$build_dir/compile_commands.json" ]]; then
    echo "error: $build_dir/compile_commands.json not found; configure a preset first" >&2
    exit 1
fi
"$run_clang_tidy" -quiet -p "$build_dir" -clang-tidy-binary "$(command -v "$clang_tidy")" \
    "$root/(src|tests|fuzz)/" || status=1

# The value of a variable in the build's CMake cache.
cached() {
    sed -n "s/^$1:[^=]*=//p" "$build_dir/CMakeCache.txt"
}

check_qml() {
    local qt_tools
    qt_tools="$(cd "$(cached Qt6_DIR)/../../../bin" && pwd)"

    echo "== qmlformat ($qt_tools/qmlformat)"
    local file
    while IFS= read -r -d '' file; do
        if ((fix)); then
            "$qt_tools/qmlformat" -i "$file" || status=1
        elif ! "$qt_tools/qmlformat" "$file" |
            diff -u --label "$file" --label "$file (formatted)" "$file" -; then
            status=1
        fi
    done < <(list_qml)

    echo "== qmllint ($qt_tools/qmllint)"
    # The build generates the descriptions of our own types.
    cmake --build "$build_dir" --target all_qmltyperegistrations >/dev/null || status=1
    # Its resource files say which module each .qml file is in.
    local arguments=(-I "$build_dir/qml") resources
    while IFS= read -r -d '' resources; do
        arguments+=(--resource "$resources")
    done < <(find "$build_dir/src" "$build_dir/tests" -path '*/.qt/rcc/*.qrc' -print0)
    list_qml | xargs -0 "$qt_tools/qmllint" "${arguments[@]}" || status=1
}

case "$(cached KS_BUILD_UI)" in
    ON | on | TRUE | true | YES | yes | Y | y | 1) check_qml ;;
    *) echo "== skipped: clang-tidy on the UI's code, qmlformat, and qmllint: $build_dir has KS_BUILD_UI off" ;;
esac

if [[ $status -ne 0 ]]; then
    echo "lint: FAILED" >&2
else
    echo "lint: OK"
fi
exit $status
