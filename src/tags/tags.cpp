// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/tags/tags.h>

#include <ks/decode/decoder.h>
#include <ks/ipc/messages.h>

#include <string>
#include <string_view>

namespace ks::tags {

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

Tags read_tags(decode::Source& /*source*/, std::string_view /*container*/,
               std::string_view /*codec*/) {
    // Stub (specs/read-job/spec.md): no tags until it's built.
    return {};
}

} // namespace ks::tags
