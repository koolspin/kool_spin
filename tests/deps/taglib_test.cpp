// SPDX-License-Identifier: GPL-3.0-or-later
// Smoke test for TagLib (ADR 0004 §4): tags written to a file in memory read
// back, Unicode included, with the file's audio properties.

#include <taglib/taglib.h>

#include <catch2/catch_test_macros.hpp>
#include <taglib/audioproperties.h>
#include <taglib/tag.h>
#include <taglib/tbytevector.h>
#include <taglib/tbytevectorstream.h>
#include <taglib/tstring.h>
#include <taglib/wavfile.h>

#include <cstdint>
#include <string>

namespace {

void append_le(TagLib::ByteVector& bytes, std::uint32_t value, int size) {
    for (int i = 0; i < size; ++i) {
        bytes.append(static_cast<char>((value >> (8U * static_cast<unsigned>(i))) & 0xFFU));
    }
}

/// A WAV file: `seconds` of 16-bit stereo silence at 44.1 kHz.
TagLib::ByteVector silent_wav(std::uint32_t seconds) {
    constexpr std::uint32_t kRate = 44'100;
    constexpr std::uint32_t kChannels = 2;
    constexpr std::uint32_t kBytesPerFrame = kChannels * 2;
    const std::uint32_t data_size = seconds * kRate * kBytesPerFrame;
    TagLib::ByteVector wav;
    wav.append("RIFF");
    append_le(wav, 36 + data_size, 4);
    wav.append("WAVE");
    wav.append("fmt ");
    append_le(wav, 16, 4);
    append_le(wav, 1, 2); // PCM
    append_le(wav, kChannels, 2);
    append_le(wav, kRate, 4);
    append_le(wav, kRate * kBytesPerFrame, 4);
    append_le(wav, kBytesPerFrame, 2);
    append_le(wav, 16, 2);
    wav.append("data");
    append_le(wav, data_size, 4);
    wav.append(TagLib::ByteVector(data_size, '\0'));
    return wav;
}

} // namespace

TEST_CASE("TagLib: tags written in memory read back", "[deps][taglib]") {
    INFO("TagLib " << TAGLIB_MAJOR_VERSION << '.' << TAGLIB_MINOR_VERSION << '.'
                   << TAGLIB_PATCH_VERSION);
    CHECK(TAGLIB_MAJOR_VERSION >= 2);

    TagLib::ByteVectorStream stream{silent_wav(2)};
    {
        TagLib::RIFF::WAV::File file{&stream};
        REQUIRE(file.isValid());
        REQUIRE(file.tag() != nullptr);
        file.tag()->setArtist(TagLib::String{"Beyoncé", TagLib::String::UTF8});
        file.tag()->setTitle(TagLib::String{"Halo", TagLib::String::UTF8});
        file.tag()->setYear(2008);
        REQUIRE(file.save());
    }

    // Read a copy of the saved bytes, as a new file.
    TagLib::ByteVectorStream saved{*stream.data()};
    const TagLib::RIFF::WAV::File file{&saved};
    REQUIRE(file.isValid());
    REQUIRE(file.tag() != nullptr);
    CHECK(file.tag()->artist().to8Bit(true) == std::string{"Beyoncé"});
    CHECK(file.tag()->title().to8Bit(true) == std::string{"Halo"});
    CHECK(file.tag()->year() == 2008);
    REQUIRE(file.audioProperties() != nullptr);
    CHECK(file.audioProperties()->sampleRate() == 44'100);
    CHECK(file.audioProperties()->channels() == 2);
    CHECK(file.audioProperties()->lengthInMilliseconds() == 2'000);
}
