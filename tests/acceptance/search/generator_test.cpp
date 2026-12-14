// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/search/spec.md: the synthetic library
// (requirements 19 and 20), which must be the same everywhere, since the
// timing criterion is measured against it on Linux and macOS.

#include "generator.h"

#include <ks/ipc/messages.h>
#include <ks/library/database.h>
#include <ks/library/files.h>
#include <ks/library/folders.h>

#include "search_support.h"
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ks::ipc::TagField;
using ks::library_core::test::at;
using ks::library_core::test::kT0;
using ks::search::test::GeneratedFile;

/// What the test checks of the first files of seed 1.
struct Expected {
    std::string path;
    std::string artist;
    std::string title;
    std::string label;
    std::string bpm;
};

// The first five files of seed 1, as the generator made them when it was
// written. Any change to the generator changes them, and what the timing
// criterion measures.
const std::array<Expected, 5> kSeedOne{{
    Expected{.path = "House/Riqua Love/Remix Feat Anqua/01 - Riqua Love - Joña Tro.mp3",
             .artist = "Riqua Love",
             .title = "Joña Tro",
             .label = "Zannalé Original Audio",
             .bpm = "113"},
    Expected{.path =
                 "Minimal/Ko ñashior ôvuan/Mix Belshine Edit/04 - Ko ñashior ôvuan - Nemisü.mp3",
             .artist = "Ko ñashior ôvuan",
             .title = "Nemisü",
             .label = "Belze Records",
             .bpm = "98"},
    Expected{.path =
                 "Techno/Lenbelna Tekraçi/Màmàne The Ko/14 - Lenbelna Tekraçi - Pera Milo The.mp3",
             .artist = "Lenbelna Tekraçi",
             .title = "Pera Milo The",
             .label = "Edit Tekmàlen Music",
             .bpm = "158"},
    Expected{.path =
                 "Léorsü/Deep Club/Original The/11 - Deep Club - Edit Shi Mix (Vermonshi Danrey "
                 "Remix).mp3",
             .artist = "Deep Club",
             .title = "Edit Shi Mix (Vermonshi Danrey Remix)",
             .label = "",
             .bpm = "91"},
    Expected{.path = "Versü/Deep Rökadi/Edit Love/12 - Deep Rökadi - Tekis Me Furö Elsüfi.mp3",
             .artist = "Deep Rökadi",
             .title = "Tekis Me Furö Elsüfi",
             .label = "Sun Music",
             .bpm = "89"},
}};

} // namespace

TEST_CASE("Search: the generator", "[search]") {
    constexpr std::size_t kFiles = 2'000;
    const std::vector<GeneratedFile> files = ks::search::test::generate(1, kFiles);
    REQUIRE(files.size() == kFiles);

    // Deterministic.
    CHECK(ks::search::test::generate(1, kFiles) == files);
    CHECK(ks::search::test::generate(2, kFiles) != files);
    // The first files don't depend on how many are made.
    CHECK(ks::search::test::generate(1, 5) ==
          std::vector<GeneratedFile>(files.begin(), files.begin() + 5));

    // The same on Linux and macOS.
    for (std::size_t i = 0; i < kSeedOne.size(); ++i) {
        CAPTURE(i);
        const GeneratedFile& file = files.at(i);
        const Expected& expected = kSeedOne.at(i);
        CHECK(file.path == expected.path);
        CHECK(file.tag(TagField::Artist) == expected.artist);
        CHECK(file.tag(TagField::Title) == expected.title);
        CHECK(file.tag(TagField::Label) == expected.label);
        CHECK(file.tag(TagField::Bpm) == expected.bpm);
    }

    // Shaped as requirement 19 says.
    std::set<std::string> paths;
    std::set<std::string> artists;
    std::set<std::string> genres;
    std::size_t remixed = 0;
    std::size_t commented = 0;
    std::size_t labelled = 0;
    std::size_t diacritics = 0;
    for (const GeneratedFile& file : files) {
        paths.insert(file.path);
        artists.insert(file.tag(TagField::Artist));
        genres.insert(file.tag(TagField::Genre));
        remixed += file.tag(TagField::Remixer).empty() ? 0 : 1;
        commented += file.tag(TagField::Comment).empty() ? 0 : 1;
        labelled += file.tag(TagField::Label).empty() ? 0 : 1;
        bool non_ascii = false;
        for (const char c : file.path) {
            non_ascii = non_ascii || static_cast<unsigned char>(c) >= 0x80U;
        }
        diacritics += non_ascii ? 1 : 0;
        CHECK(file.path.starts_with(file.tag(TagField::Genre) + "/" + file.tag(TagField::Artist) +
                                    "/"));
        CHECK_FALSE(file.tag(TagField::Title).empty());
    }
    CHECK(paths.size() == kFiles);
    CHECK(artists.size() > 1'000);
    CHECK(genres.size() > 20);
    CHECK(remixed > kFiles / 5);
    CHECK(remixed < kFiles / 2);
    CHECK(commented > kFiles / 3);
    CHECK(commented < 2 * kFiles / 3);
    CHECK(labelled > kFiles / 2);
    CHECK(diacritics > kFiles / 20);

    // Every file searchable, in one music folder, with a track of its own.
    const ks::search::test::SearchLibrary lib;
    {
        ks::library::Database db = lib.writer();
        const fs::path music = lib.folder("music");
        ks::library_core::test::make_folder(music);
        REQUIRE(ks::library::add_music_folder(db, music, at(kT0)).has_value());
        REQUIRE_NOTHROW(ks::search::test::write_files(*db.connection(), 1, files,
                                                      kT0.time_since_epoch().count()));
    }
    const std::expected<ks::library::Database, ks::library::OpenFailure> db =
        ks::library::open_reader(lib.library(), true, at(kT0));
    REQUIRE(db.has_value());
    const std::expected<ks::library::Listing, std::string> listing = ks::library::list_files(*db);
    REQUIRE(listing.has_value());
    CHECK(listing->files.size() == kFiles);
    CHECK(listing->tracks.size() == kFiles);
    std::set<std::int64_t> tracks;
    for (const ks::library::File& file : listing->files) {
        CHECK_FALSE(file.missing_since.has_value());
        CHECK_FALSE(file.refused.has_value());
        REQUIRE(file.track_id.has_value());
        tracks.insert(file.track_id.value_or(0));
    }
    CHECK(tracks.size() == kFiles);

    // The query set.
    const std::vector<std::string> queries = ks::search::test::timing_queries(files, 1);
    CHECK(queries.size() >= 1'000);
    CHECK(ks::search::test::timing_queries(files, 1) == queries);
    std::size_t one_letter = 0;
    std::size_t filtered = 0;
    for (const std::string& query : queries) {
        one_letter += query.size() == 1 ? 1 : 0;
        filtered += query.starts_with("artist:") || query.starts_with("title:") ? 1 : 0;
    }
    CHECK(one_letter > 100);
    CHECK(filtered > queries.size() / 10);
}
