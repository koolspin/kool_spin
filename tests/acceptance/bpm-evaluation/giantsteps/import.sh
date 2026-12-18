#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Writes annotations.tsv (specs/bpm-evaluation/spec.md requirement 12) from
# the GiantSteps Tempo dataset's repository, at the commit below: for each
# track, its name, its tempo from the second annotations (Schreiber and
# Müller, 2018; annotations_v2/tempo), and its MP3's MD5, separated by tabs,
# sorted by name in byte order. Run it from anywhere; it writes next to
# itself. It needs git and the network.
set -euo pipefail

commit=d51ab2422e76abacfaa86616a57054bc222ec9fd
here=$(cd "$(dirname "$0")" && pwd)
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

git clone --quiet https://github.com/GiantSteps/giantsteps-tempo-dataset.git "$scratch/repo"
git -C "$scratch/repo" checkout --quiet "$commit"

for file in "$scratch"/repo/annotations_v2/tempo/*.bpm; do
    name=$(basename "$file" .bpm)
    printf '%s\t%s\t%s\n' "$name" "$(tr -d '[:space:]' <"$file")" \
        "$(tr -d '[:space:]' <"$scratch/repo/md5/$name.md5")"
done | LC_ALL=C sort >"$here/annotations.tsv.tmp"
mv "$here/annotations.tsv.tmp" "$here/annotations.tsv"
wc -l <"$here/annotations.tsv"
