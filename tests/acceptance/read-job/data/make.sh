#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Makes the read-job acceptance tests' fixtures (specs/read-job/spec.md) with
# the ffmpeg command-line tool, built with libmp3lame, libvorbis, and libopus.
# Run it from anywhere; it writes next to itself. The fixtures are committed,
# so the tests don't need ffmpeg, and their bytes, and so their hashes, never
# change: "Audio identity: golden hashes" records them.
#
# Each is a 1-second, 1 kHz sine tone at -6 dBFS, stereo at 44.1 kHz (48 kHz
# for Opus), with no tags. The tests tag their own copies with TagLib.
set -euo pipefail
cd "$(dirname "$0")"

# The tone at `rate` and `seconds`, through the options that follow.
tone() {
    local out=$1 rate=$2 seconds=$3
    shift 3
    ffmpeg -nostdin -v error -y -f lavfi \
        -i "aevalsrc=exprs=0.5*sin(2*PI*1000*t):c=stereo:s=$rate:d=$seconds" \
        -map_metadata -1 -fflags +bitexact "$@" "$out"
}

# One fixture for each row of requirement 8's table, and ALAC and AAC in MP4.
tone tone.mp3 44100 1 -c:a libmp3lame -b:a 192k
tone tone.flac 44100 1 -c:a flac
tone tone.ogg 44100 1 -c:a libvorbis -q:a 6
tone tone.opus 48000 1 -c:a libopus -b:a 128k
tone tone_flac.oga 44100 1 -c:a flac -f ogg
tone tone_aac.m4a 44100 1 -c:a aac -b:a 192k
tone tone_alac.m4a 44100 1 -c:a alac
tone tone.wav 44100 1 -c:a pcm_s16le
tone tone.aiff 44100 1 -c:a pcm_s16be

# The same packets in new containers, without re-encoding ("Audio identity:
# remuxed without re-encoding"): the AAC with its index at the front; the
# FLAC copied into a new file without +bitexact, so that its metadata names
# the muxer's version; and the Ogg Vorbis in pages with another serial
# number. A bit-exact copy of the FLAC or the Ogg would be the same bytes.
ffmpeg -nostdin -v error -y -i tone_aac.m4a -map 0:a -c copy -fflags +bitexact \
    -movflags +faststart tone_aac_faststart.m4a
ffmpeg -nostdin -v error -y -i tone.flac -map 0:a -c copy tone_copy.flac
ffmpeg -nostdin -v error -y -i tone.ogg -map 0:a -c copy -fflags +bitexact \
    -serial_offset 1000 tone_copy.ogg

# A picture, which has no audio.
ffmpeg -nostdin -v error -y -f lavfi -i "color=c=red:s=64x64:d=1" -frames:v 1 -update 1 \
    picture.png

# The tag reader's seed corpus (requirement 20): a 0.1-second tone in each
# format of requirement 8's table, tagged by ffmpeg, with the byte that
# chooses the table's row in front, as ks_tag_reader_fuzz reads its input.
mkdir -p corpus
tags=(-metadata title="Seed title" -metadata artist="Seed artist" -metadata album="Seed album"
      -metadata genre="Techno" -metadata comment="Seed comment" -metadata date="2026")
seed() {
    local row=$1 name=$2
    shift 2
    local tagged="corpus/.$name"
    tone "$tagged" 44100 0.1 "$@" "${tags[@]}"
    { printf "\\x$(printf '%02x' "$row")"; cat "$tagged"; } > "corpus/$row-$name"
    rm "$tagged"
}
seed 0 tone.mp3 -c:a libmp3lame -b:a 128k
seed 1 tone.flac -c:a flac
seed 2 tone.ogg -c:a libvorbis -q:a 2
seed 3 tone.opus -c:a libopus -b:a 64k -ar 48000
seed 4 tone_flac.oga -c:a flac -f ogg
seed 5 tone.m4a -c:a aac -b:a 128k
seed 6 tone.wav -c:a pcm_s16le
seed 7 tone.aiff -c:a pcm_s16be -write_id3v2 1
