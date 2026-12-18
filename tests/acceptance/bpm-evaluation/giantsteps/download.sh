#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Downloads the GiantSteps Tempo audio into <folder>
# (specs/bpm-evaluation/spec.md requirement 13). A file already there whose
# MD5 matches annotations.tsv is kept; any other is fetched from JKU's copy,
# then from Beatport's link (gone since 2026, but the dataset's own script
# still tries it). One file at a time, retrying a failed transfer twice. A
# file that still doesn't match is deleted. Exits 1 if any is missing.
#
# usage: download.sh <folder>
set -euo pipefail

if [[ $# -ne 1 ]]; then
    echo "usage: download.sh <folder>" >&2
    exit 2
fi
folder=$1
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$folder"

sources=(
    https://www.cp.jku.at/datasets/giantsteps/backup/
    http://geo-samples.beatport.com/lofi/
)

md5_of() {
    if command -v md5sum >/dev/null; then
        md5sum <"$1" | cut -d' ' -f1
    else
        md5 -q "$1"
    fi
}

downloaded=0
kept=0
missing=0
while IFS=$'\t' read -r name _ md5; do
    file="$folder/$name.mp3"
    if [[ -f $file && $(md5_of "$file") == "$md5" ]]; then
        kept=$((kept + 1))
        continue
    fi
    found=no
    for source in "${sources[@]}"; do
        if curl --silent --show-error --fail --location --retry 2 --max-time 120 \
            --output "$file.part" "$source$name.mp3" &&
            [[ $(md5_of "$file.part") == "$md5" ]]; then
            mv "$file.part" "$file"
            found=yes
            break
        fi
    done
    rm -f "$file.part"
    if [[ $found == yes ]]; then
        downloaded=$((downloaded + 1))
    else
        rm -f "$file"
        missing=$((missing + 1))
        echo "missing $name" >&2
    fi
done <"$here/annotations.tsv"

echo "downloaded $downloaded, kept $kept, missing $missing"
[[ $missing -eq 0 ]]
