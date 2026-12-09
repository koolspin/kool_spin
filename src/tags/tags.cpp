// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/tags/tags.h>

#include <ks/decode/decoder.h>
#include <ks/ipc/messages.h>

#include <taglib/aifffile.h>
#include <taglib/flacfile.h>
#include <taglib/id3v2tag.h>
#include <taglib/mp4file.h>
#include <taglib/mpegfile.h>
#include <taglib/oggflacfile.h>
#include <taglib/opusfile.h>
#include <taglib/tbytevector.h>
#include <taglib/tdebuglistener.h>
#include <taglib/tfile.h>
#include <taglib/tiostream.h>
#include <taglib/tpropertymap.h>
#include <taglib/tstring.h>
#include <taglib/tstringlist.h>
#include <taglib/vorbisfile.h>
#include <taglib/wavfile.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ks::tags {

namespace {

/// TagLib's debug messages, which a debug build of TagLib prints to standard
/// error, go nowhere: a worker's standard error is for starting failures
/// only (specs/decode-worker/spec.md requirement 20).
class QuietListener final : public TagLib::DebugListener {
public:
    void printMessage(const TagLib::String& /*message*/) override {}
};

void quiet_taglib() {
    static QuietListener listener;
    static std::once_flag once;
    std::call_once(once, [] { TagLib::setDebugListener(&listener); });
}

/// A read-only TagLib stream over a Source (requirement 7): it never opens
/// a path, and never writes.
class SourceStream final : public TagLib::IOStream {
public:
    explicit SourceStream(decode::Source& source) : source_{&source} {
        const std::expected<std::uint64_t, int> size = source_->size();
        size_ = size ? static_cast<TagLib::offset_t>(*size) : 0;
    }

    [[nodiscard]] TagLib::FileName name() const override { return ""; }

    TagLib::ByteVector readBlock(size_t length) override {
        const TagLib::offset_t left = std::max<TagLib::offset_t>(size_ - position_, 0);
        const auto wanted = static_cast<std::size_t>(
            std::min<TagLib::offset_t>(static_cast<TagLib::offset_t>(length), left));
        TagLib::ByteVector block(static_cast<unsigned int>(wanted), '\0');
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): TagLib's bytes
        const std::span<std::byte> bytes{reinterpret_cast<std::byte*>(block.data()), wanted};
        std::size_t done = 0;
        while (done < wanted) {
            const std::expected<std::size_t, int> read =
                source_->read_at(static_cast<std::uint64_t>(position_) + done, bytes.subspan(done));
            if (!read || *read == 0) {
                break;
            }
            done += *read;
        }
        block.resize(static_cast<unsigned int>(done));
        position_ += static_cast<TagLib::offset_t>(done);
        return block;
    }

    void writeBlock(const TagLib::ByteVector& /*data*/) override {}
    void insert(const TagLib::ByteVector& /*data*/, TagLib::offset_t /*start*/,
                size_t /*replace*/) override {}
    void removeBlock(TagLib::offset_t /*start*/, size_t /*length*/) override {}
    [[nodiscard]] bool readOnly() const override { return true; }
    [[nodiscard]] bool isOpen() const override { return true; }

    void seek(TagLib::offset_t offset, Position from) override {
        switch (from) {
        case Beginning:
            position_ = offset;
            break;
        case Current:
            position_ += offset;
            break;
        case End:
            position_ = size_ + offset;
            break;
        }
        position_ = std::max<TagLib::offset_t>(position_, 0);
    }

    void clear() override {}
    [[nodiscard]] TagLib::offset_t tell() const override { return position_; }
    TagLib::offset_t length() override { return size_; }
    void truncate(TagLib::offset_t /*length*/) override {}

private:
    decode::Source* source_;
    TagLib::offset_t size_ = 0;
    TagLib::offset_t position_ = 0;
};

/// The file, as TagLib's file type for `container` and `codec`
/// (requirement 8), or null for a pair the table doesn't have. Audio
/// properties aren't read: read_identity() has the stream's facts.
std::unique_ptr<TagLib::File> open_file(TagLib::IOStream& stream, std::string_view container,
                                        std::string_view codec) {
    constexpr bool kNoProperties = false;
    if (container == "mp3") {
        return std::make_unique<TagLib::MPEG::File>(&stream, kNoProperties);
    }
    if (container == "flac") {
        return std::make_unique<TagLib::FLAC::File>(&stream, kNoProperties);
    }
    if (container == "ogg") {
        if (codec == "vorbis") {
            return std::make_unique<TagLib::Ogg::Vorbis::File>(&stream, kNoProperties);
        }
        if (codec == "opus") {
            return std::make_unique<TagLib::Ogg::Opus::File>(&stream, kNoProperties);
        }
        if (codec == "flac") {
            return std::make_unique<TagLib::Ogg::FLAC::File>(&stream, kNoProperties);
        }
        return nullptr;
    }
    if (container == "mov,mp4,m4a,3gp,3g2,mj2") {
        return std::make_unique<TagLib::MP4::File>(&stream, kNoProperties);
    }
    if (container == "wav") {
        return std::make_unique<TagLib::RIFF::WAV::File>(&stream, kNoProperties);
    }
    if (container == "aiff") {
        return std::make_unique<TagLib::RIFF::AIFF::File>(&stream, kNoProperties);
    }
    return nullptr;
}

/// The ID3v2 tag of an MP3 or WAV file, if it has one: grouping falls back
/// to its TIT1 (requirement 9).
const TagLib::ID3v2::Tag* id3v2_of(TagLib::File& file) {
    if (auto* const mpeg = dynamic_cast<TagLib::MPEG::File*>(&file)) {
        return mpeg->hasID3v2Tag() ? mpeg->ID3v2Tag() : nullptr;
    }
    if (auto* const wav = dynamic_cast<TagLib::RIFF::WAV::File*>(&file)) {
        return wav->hasID3v2Tag() ? wav->ID3v2Tag() : nullptr;
    }
    return nullptr;
}

constexpr char32_t kReplacement = 0xFFFD;

/// Appends the code points of TagLib's UTF-16 text to `out`: a surrogate
/// pair becomes its code point, and half of one U+FFFD (requirement 10).
void append_code_points(std::u32string& out, const TagLib::String& text) {
    const std::wstring units = text.toWString();
    for (std::size_t i = 0; i < units.size(); ++i) {
        const auto unit = static_cast<char32_t>(units[i]) & 0xFFFFU;
        if (unit >= 0xD800U && unit <= 0xDBFFU && i + 1 < units.size()) {
            const auto next = static_cast<char32_t>(units[i + 1]) & 0xFFFFU;
            if (next >= 0xDC00U && next <= 0xDFFFU) {
                out.push_back(0x1'0000U + ((unit - 0xD800U) << 10U) + (next - 0xDC00U));
                ++i;
                continue;
            }
        }
        if (unit >= 0xD800U && unit <= 0xDFFFU) {
            out.push_back(kReplacement);
        } else {
            out.push_back(unit);
        }
    }
}

/// `code` in UTF-8.
std::string utf8_of(char32_t code) {
    std::string out;
    if (code < 0x80U) {
        out.push_back(static_cast<char>(code));
    } else if (code < 0x800U) {
        out.push_back(static_cast<char>(0xC0U | (code >> 6U)));
        out.push_back(static_cast<char>(0x80U | (code & 0x3FU)));
    } else if (code < 0x1'0000U) {
        out.push_back(static_cast<char>(0xE0U | (code >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((code >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (code & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (code >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((code >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((code >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (code & 0x3FU)));
    }
    return out;
}

/// The values joined with "; ", in UTF-8, without U+0000, cut at a code
/// point's boundary to at most `limit` bytes (requirements 9 and 10).
std::string safe_text(const TagLib::StringList& values, std::size_t limit) {
    std::u32string codes;
    bool first = true;
    for (const TagLib::String& value : values) {
        if (!first) {
            codes += U"; ";
        }
        first = false;
        append_code_points(codes, value);
    }
    std::string out;
    for (const char32_t code : codes) {
        if (code == 0) {
            continue;
        }
        const std::string bytes = utf8_of(code > 0x10'FFFFU ? kReplacement : code);
        if (out.size() + bytes.size() > limit) {
            break;
        }
        out += bytes;
    }
    return out;
}

/// The TagLib property each field reads (requirement 9), in TagField order.
constexpr std::array<std::string_view, ipc::kTagFieldCount> kProperties{
    "TITLE",   "ARTIST", "ALBUM",    "ALBUMARTIST", "GENRE",       "COMMENT", "COMPOSER",
    "REMIXER", "LABEL",  "GROUPING", "DATE",        "TRACKNUMBER", "BPM",     "INITIALKEY",
};

Tags read(decode::Source& source, std::string_view container, std::string_view codec) {
    SourceStream stream{source};
    const std::unique_ptr<TagLib::File> file = open_file(stream, container, codec);
    if (!file || !file->isValid()) {
        return {};
    }
    const TagLib::PropertyMap properties = file->properties();
    Tags tags;
    std::size_t index = 0;
    for (const std::string_view name : kProperties) {
        const auto tag_field = static_cast<ipc::TagField>(index);
        ++index;
        const TagLib::String key{std::string{name}, TagLib::String::UTF8};
        if (!properties.contains(key)) {
            continue;
        }
        field(tags, tag_field) = safe_text(properties[key], ipc::max_tag_size(tag_field));
    }
    if (tags.grouping.empty()) {
        if (const TagLib::ID3v2::Tag* const id3v2 = id3v2_of(*file)) {
            const TagLib::PropertyMap own = id3v2->properties();
            if (own.contains("WORK")) {
                tags.grouping = safe_text(own["WORK"], ipc::kMaxTagSize);
            }
        }
    }
    return tags;
}

} // namespace

std::string& field(Tags& tags, ipc::TagField field) noexcept {
    switch (field) {
    case ipc::TagField::Title:
        return tags.title;
    case ipc::TagField::Artist:
        return tags.artist;
    case ipc::TagField::Album:
        return tags.album;
    case ipc::TagField::AlbumArtist:
        return tags.album_artist;
    case ipc::TagField::Genre:
        return tags.genre;
    case ipc::TagField::Comment:
        return tags.comment;
    case ipc::TagField::Composer:
        return tags.composer;
    case ipc::TagField::Remixer:
        return tags.remixer;
    case ipc::TagField::Label:
        return tags.label;
    case ipc::TagField::Grouping:
        return tags.grouping;
    case ipc::TagField::Year:
        return tags.year;
    case ipc::TagField::TrackNumber:
        return tags.track_number;
    case ipc::TagField::Bpm:
        return tags.bpm;
    case ipc::TagField::Key:
        return tags.key;
    }
    return tags.title;
}

const std::string& field(const Tags& tags, ipc::TagField field) noexcept {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): the same field, read-only
    return tags::field(const_cast<Tags&>(tags), field);
}

Tags read_tags(decode::Source& source, std::string_view container, std::string_view codec) {
    quiet_taglib();
    // TagLib doesn't throw, but its containers can: whatever happens inside
    // it, the file has no tags (requirement 11).
    try {
        return read(source, container, codec);
    } catch (...) {
        return {};
    }
}

} // namespace ks::tags
