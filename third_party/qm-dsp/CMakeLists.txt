# ks::qm_dsp: qm-dsp's beat tracker (GPL-2.0-or-later), vendored; see
# README.kool_spin.md. Only the analysis worker links it (ADR 0004).
#
# Users include its headers by their upstream paths, such as
# <dsp/tempotracking/TempoTrackV2.h>. They are SYSTEM headers, so neither the
# compiler's warnings nor clang-tidy report anything in them. kissfft stays
# private: no public header includes it.

add_library(ks_qm_dsp STATIC
    dsp/onsets/DetectionFunction.cpp
    dsp/phasevocoder/PhaseVocoder.cpp
    dsp/tempotracking/TempoTrackV2.cpp
    dsp/transforms/FFT.cpp
    maths/MathUtilities.cpp
    ext/kissfft/kiss_fft.c
    ext/kissfft/tools/kiss_fftr.c)
add_library(ks::qm_dsp ALIAS ks_qm_dsp)

target_include_directories(ks_qm_dsp
    SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/ext/kissfft" "${CMAKE_CURRENT_SOURCE_DIR}/ext/kissfft/tools")
# As upstream builds it: kissfft in double precision, to match FFT.cpp.
target_compile_definitions(ks_qm_dsp PRIVATE kiss_fft_scalar=double)
target_link_libraries(ks_qm_dsp PUBLIC $<$<PLATFORM_ID:Linux>:m>)
