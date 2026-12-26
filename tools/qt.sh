#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Installs the Qt that kool_spin's UI is built with, at the version in
# cmake/qt-version, for the machine it runs on: Linux x86-64 or macOS
# (specs/qt-build/spec.md). About 300 MB to download, and 1.6 GB on the disk.
#
# Usage: tools/qt.sh [<folder>]
#   folder   where to put it, in <folder>/<version>/ (default: ~/Qt, where the
#            build looks, and where Qt's own installer puts it). For any other
#            folder, tell the build with KS_QT_ROOT=<folder>, in the environment
#            or as a CMake variable.
#
# If that version is already there, it changes nothing. It never uses sudo: on
# Linux, it prints the command that installs the Ubuntu packages Qt needs, if
# any is missing.
#
# Needs a Python from 3.9 to 3.14, such as the one in Xcode's command-line
# tools; if python3 is another version, it looks for one of those. The installer
# is aqtinstall, pinned with everything it needs in tools/qt-requirements.txt.
# It checks what it downloads against the checksums that Qt publishes.
#
# Written for the bash 3.2 that macOS ships.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

usage() {
    echo "usage: tools/qt.sh [<folder>]  (default: ~/Qt)"
}
case "${1:-}" in
    --help)
        usage
        exit 0
        ;;
    -*)
        usage >&2
        exit 2
        ;;
esac
if [[ $# -gt 1 ]]; then
    usage >&2
    exit 2
fi
folder="${1:-$HOME/Qt}"
version="$(head -n 1 "$root/cmake/qt-version")"

# What aqtinstall calls this machine's build of Qt, and the folder it goes in.
modules=(qtshadertools)
case "$(uname -s) $(uname -m)" in
    "Linux x86_64")
        host=linux
        arch=linux_gcc_64
        arch_folder=gcc_64
        # Only Linux has ICU, and the Wayland plugin, which draws its window
        # decorations with QtSvg.
        archives=(icu qtbase qtdeclarative qtsvg qtwayland)
        ;;
    Darwin\ *)
        host=mac
        arch=clang_64
        arch_folder=macos
        archives=(qtbase qtdeclarative)
        ;;
    *)
        echo "error: tools/qt.sh installs Qt on Linux x86-64 and macOS only, not $(uname -sm)" >&2
        exit 1
        ;;
esac

# Building needs the first, and Qt's X11 plugin the second.
print_missing_packages() {
    if [[ "$host" != linux ]] || ! command -v dpkg-query >/dev/null 2>&1; then
        return
    fi
    local package missing=""
    for package in libgl-dev libxcb-cursor0; do
        if [[ "$(dpkg-query -W -f '${db:Status-Status}' "$package" 2>/dev/null)" != installed ]]; then
            missing="$missing $package"
        fi
    done
    if [[ -n "$missing" ]]; then
        echo "Qt also needs Ubuntu packages that aren't installed. Run:"
        echo "  sudo apt install$missing"
    fi
}

mkdir -p "$folder"
folder="$(cd "$folder" && pwd)"
installed="$folder/$version/$arch_folder"
if [[ -e "$installed" ]]; then
    echo "Qt $version is already in $installed"
    print_missing_packages
    exit 0
fi

# aqtinstall needs 3.9. In 3.15, some of what it needs has no wheels yet, and
# only wheels are installed (below). When the pins in tools/qt-requirements.txt
# change, check whether that's still so.
python=""
for candidate in python3 python3.14 python3.13 python3.12 python3.11 python3.10 python3.9 /usr/bin/python3; do
    if command -v "$candidate" >/dev/null 2>&1 &&
        "$candidate" -c 'import sys; sys.exit(not (3, 9) <= sys.version_info[:2] <= (3, 14))' 2>/dev/null; then
        python="$(command -v "$candidate")"
        break
    fi
done
if [[ -z "$python" ]]; then
    echo "error: tools/qt.sh needs a Python from 3.9 to 3.14, and found only $(python3 --version 2>&1)" >&2
    exit 1
fi

# Beside the final folder, so that the rename at the end is one step. What an
# interrupted run leaves behind is never taken for Qt.
scratch="$(mktemp -d "$folder/.qt-install.XXXXXX")"
trap 'rm -rf "$scratch"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

echo "== aqtinstall ($("$python" --version), $python)"
if ! "$python" -m venv "$scratch/venv"; then
    echo "error: $python can't make a virtual environment (on Ubuntu: sudo apt install python3-venv)" >&2
    exit 1
fi
# Wheels only: installing one runs none of its code.
"$scratch/venv/bin/python" -m pip --disable-pip-version-check install --quiet \
    --require-hashes --only-binary :all: -r "$root/tools/qt-requirements.txt"

echo "== Qt $version"
# From the temporary folder, since it writes a log where it runs. Without its
# line for each file it changes, of which there are hundreds.
(cd "$scratch" && venv/bin/python -m aqt install-qt "$host" desktop "$version" "$arch" \
    --outputdir "$scratch/qt" --archives "${archives[@]}" --modules "${modules[@]}") 2>&1 |
    { grep -v ': Patching ' || true; }

# aqtinstall writes the folder it installs into in some of Qt's files, such as
# those for pkg-config, so change it there to the final one.
new="$scratch/qt/$version/$arch_folder"
if [[ ! -f "$new/lib/cmake/Qt6/Qt6Config.cmake" ]]; then
    echo "error: aqtinstall left no Qt in $new" >&2
    exit 1
fi
{ grep -rIlF "$scratch/qt" "$new" || true; } | while IFS= read -r file; do
    OLD="$scratch/qt" NEW="$folder" perl -pi -e 's/\Q$ENV{OLD}\E/$ENV{NEW}/g' "$file"
done

mkdir -p "$folder/$version"
mv "$new" "$installed"
echo "Qt $version is in $installed"
print_missing_packages
