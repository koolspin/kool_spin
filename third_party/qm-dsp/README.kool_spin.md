# qm-dsp, vendored

The beat tracker from [qm-dsp](https://github.com/c4dm/qm-dsp), the Centre for Digital Music's DSP library (Queen Mary, University of London). The analysis worker uses it to find beats (ADR 0004 §8). It isn't in vcpkg, so it is vendored here.

- **Upstream:** https://github.com/c4dm/qm-dsp, commit `e34a3cc188332ed7c33cd9257ef164de5b587191` (2020-01-28), the head of its default branch.
- **Licence:** GPL-2.0-or-later (`COPYING`), so it can be used under GPL-3.0-or-later. Its FFT, kissfft 1.3.0, is BSD-3-Clause (`ext/kissfft/COPYING`).
- **What's here:** only what the beat tracker needs, in upstream's layout:
  - `dsp/onsets/DetectionFunction`, the onset detection function;
  - `dsp/tempotracking/TempoTrackV2`, the tempo and beat tracker;
  - what those include: `dsp/phasevocoder/PhaseVocoder`, `dsp/transforms/FFT`, `maths/MathUtilities`, `maths/MathAliases.h`, `maths/nan-inf.h`, and `base/Window.h`;
  - kissfft: `ext/kissfft/kiss_fft` and `ext/kissfft/tools/kiss_fftr`.
- **Changes:** none. The files are byte-for-byte upstream's. Only `CMakeLists.txt` and this file are ours.

To update, copy the same files from a newer commit, record it here, and run the analysis tests and the BPM evaluation. A change in the beat tracker's output means raising the analyzer's version (ADR 0004 §8).
