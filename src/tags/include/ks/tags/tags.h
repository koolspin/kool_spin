// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Reading a file's tags with TagLib (specs/read-job/spec.md requirements 6
/// to 12), through a Source, never by path, and never writing. Only workers
/// use it (ADR 0002). Nothing here includes TagLib.

#include <ks/decode/decoder.h>
#include <ks/ipc/messages.h>

#include <string>
#include <string_view>

namespace ks::tags {

/// A file's tags, each the raw text of a TagLib property, made safe for a
/// message (requirement 10): valid UTF-8, with no NUL, at most
/// ipc::max_tag_size() bytes. Empty when the file has none. The fields are
/// in the order a FileRead carries them (ipc::TagField).
struct Tags {
    std::string title;
    std::string artist;
    std::string album;
    std::string album_artist;
    std::string genre;
    std::string comment;
    std::string composer;
    std::string remixer;
    std::string label;
    std::string grouping;
    std::string year;
    std::string track_number;
    std::string bpm;
    std::string key;

    friend bool operator==(const Tags&, const Tags&) = default;
};

/// The field of `tags` that `field` names.
[[nodiscard]] std::string& field(Tags& tags, ipc::TagField field) noexcept;
[[nodiscard]] const std::string& field(const Tags& tags, ipc::TagField field) noexcept;

/// Reads the tags of the file that `source` reads, as the TagLib file type
/// that requirement 8's table gives for `container` and `codec`, which
/// read_identity() found. Any other pair, a file TagLib finds invalid, and
/// any failure inside TagLib give empty Tags.
[[nodiscard]] Tags read_tags(decode::Source& source, std::string_view container,
                             std::string_view codec);

} // namespace ks::tags
