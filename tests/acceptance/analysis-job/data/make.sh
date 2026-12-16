#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Makes the analysis-job acceptance tests' one fixture
# (specs/analysis-job/spec.md) with the ffmpeg command-line tool. Run it from
# anywhere; it writes next to itself. The fixture is committed, so the tests
# don't need ffmpeg, and its bytes never change: "Analysis: golden results"
# records what the analyzers find in it.
#
# drums.flac: 30 seconds of a drum pattern at 126 BPM, stereo at 44.1 kHz,
# 16-bit, with no tags. The first beat is at 0.1 s. Every beat has a kick (a
# 55 Hz sine that falls away), every second and fourth a snare (noise and a
# 180 Hz sine), and every off-beat a hi-hat (noise that falls away fast). The
# kick, the snare's body, and the bass line, an 82.4 Hz sine that changes note
# each bar, are in the waveform's low band; the snare's and the hats' noise
# reach its mid and high bands.
set -euo pipefail
cd "$(dirname "$0")"

# The time since the last beat, since the last off-beat, and since the last
# second or fourth beat, with the first beat at 0.1 s; and the bar's number.
# The expressions are quoted in the filter graph, which splits at commas.
p='(60/126)'
beat="mod(t-0.1+4*$p,$p)"
off="mod(t-0.1+4*$p+$p/2,$p)"
snare="mod(t-0.1+4*$p+$p,2*$p)"
bar="floor((t-0.1+4*$p)/(4*$p))"

kick="0.5*sin(2*PI*55*$beat)*exp(-$beat*9)"
snr="(0.2*(2*random(0)-1)+0.15*sin(2*PI*180*$snare))*exp(-$snare*22)"
hat="0.12*(2*random(1)-1)*exp(-$off*90)"
bass="0.1*sin(2*PI*82.4*(1+0.25*mod($bar,2))*t)"
mix="if(gte(t,0.1),$kick+$snr+$hat+$bass,0)"

ffmpeg -nostdin -v error -y -f lavfi \
    -i "aevalsrc=exprs='$mix':c=stereo:s=44100:d=30" \
    -map_metadata -1 -fflags +bitexact -c:a flac -sample_fmt s16 drums.flac
