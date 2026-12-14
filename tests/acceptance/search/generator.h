// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The synthetic library of specs/search/spec.md requirements 19 and 20: a
// library shaped like a DJ's, and harder, that the timing criterion searches,
// and the queries it runs. The tests and the helper program share it, so it
// uses no test framework.
//
// Everything comes from SplitMix64 and integer arithmetic: no floating point,
// and no standard distribution, whose results the standard leaves to each
// library. So a seed gives the same rows, byte for byte, on Linux and macOS.

#include <ks/ipc/messages.h>

#include <SQLiteCpp/SQLiteCpp.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ks::search::test {

/// SplitMix64 (Steele, Lea, and Flood, 2014): small, fast, and the same
/// everywhere.
class SplitMix64 {
public:
    explicit SplitMix64(std::uint64_t seed) noexcept : state_{seed} {}

    std::uint64_t next() noexcept {
        state_ += 0x9E37'79B9'7F4A'7C15ULL;
        std::uint64_t z = state_;
        z = (z ^ (z >> 30U)) * 0xBF58'476D'1CE4'E5B9ULL;
        z = (z ^ (z >> 27U)) * 0x94D0'49BB'1331'11EBULL;
        return z ^ (z >> 31U);
    }

    /// From 0 to `n` - 1; `n` > 0.
    std::uint64_t below(std::uint64_t n) noexcept { return next() % n; }

    /// From `low` to `high`, both included.
    std::uint64_t between(std::uint64_t low, std::uint64_t high) noexcept {
        return low + below(high - low + 1);
    }

    /// True once in `n` times, on average.
    bool one_in(std::uint64_t n) noexcept { return below(n) == 0; }

private:
    std::uint64_t state_;
};

/// Picks from `n` things, the i-th with a weight of 1 / (i + `offset`): Zipf's
/// law, with a larger offset flattening the head. The weights are integers.
class Zipf {
public:
    Zipf(std::size_t n, std::uint64_t offset) {
        cumulative_.reserve(n);
        std::uint64_t total = 0;
        for (std::uint64_t i = 0; i < n; ++i) {
            total += kScale / (i + offset);
            cumulative_.push_back(total);
        }
    }

    std::size_t pick(SplitMix64& rng) const {
        const std::uint64_t r = rng.below(cumulative_.back());
        return static_cast<std::size_t>(std::ranges::upper_bound(cumulative_, r) -
                                        cumulative_.begin());
    }

private:
    static constexpr std::uint64_t kScale = 1ULL << 32U;
    std::vector<std::uint64_t> cumulative_;
};

/// One generated file: what a scan would have stored for it.
struct GeneratedFile {
    /// Relative to the music folder.
    std::string path;
    /// Indexed by ipc::TagField.
    std::array<std::string, ipc::kTagFieldCount> tags;
    std::string codec;
    std::uint64_t frames = 0;
    /// Its track's audio hash.
    std::array<std::uint8_t, 16> hash{};

    [[nodiscard]] const std::string& tag(ipc::TagField field) const {
        return std::span{tags}[static_cast<std::size_t>(field)];
    }
    std::string& tag(ipc::TagField field) {
        return std::span{tags}[static_cast<std::size_t>(field)];
    }

    friend bool operator==(const GeneratedFile&, const GeneratedFile&) = default;
};

namespace detail {

/// The most frequent words, as in real tags: they come first, so Zipf's law
/// makes them the most common.
inline constexpr std::array<std::string_view, 24> kCommonWords{
    "the",  "mix",  "remix", "original", "love", "night", "dub",  "edit",
    "club", "feat", "deep",  "you",      "me",   "my",    "in",   "on",
    "of",   "to",   "a",     "radio",    "live", "dance", "with", "extended",
};

/// Syllables for the rest, a few with diacritics, which the index folds
/// away.
inline constexpr std::array<std::string_view, 48> kSyllables{
    "ka",  "lo",  "mi",  "ne",  "ra",  "to",  "vu",  "shi", "dan", "bel", "or",  "an",
    "el",  "is",  "tro", "ver", "sun", "mon", "rey", "zan", "qua", "fi",  "pol", "gar",
    "bro", "nix", "tek", "sa",  "mo",  "ri",  "ta",  "len", "ko",  "jo",  "pe",  "di",
    "na",  "fu",  "ze",  "bu",  "dé",  "rö",  "ña",  "sü",  "lé",  "mà",  "çi",  "ô",
};

inline constexpr std::array<std::string_view, 20> kRealGenres{
    "House",  "Deep House",        "Tech House", "Techno",   "Minimal", "Drum & Bass", "Dubstep",
    "Trance", "Progressive House", "Disco",      "Nu Disco", "Funk",    "Soul",        "Hip-Hop",
    "Breaks", "Electro",           "UK Garage",  "Garage",   "Ambient", "Downtempo",
};

inline constexpr std::array<std::string_view, 4> kLabelSuffixes{" Records", " Recordings", " Music",
                                                                " Audio"};

/// mp3 six times in eleven, flac twice, the rest once: extension, codec.
inline constexpr std::array<std::array<std::string_view, 2>, 11> kFormats{{
    {"mp3", "mp3"},
    {"mp3", "mp3"},
    {"mp3", "mp3"},
    {"mp3", "mp3"},
    {"mp3", "mp3"},
    {"mp3", "mp3"},
    {"flac", "flac"},
    {"flac", "flac"},
    {"m4a", "aac"},
    {"wav", "pcm_s16le"},
    {"aiff", "pcm_s16be"},
}};

inline constexpr std::size_t kWords = 6'000;
inline constexpr std::size_t kArtists = 9'000;
inline constexpr std::size_t kRemixers = 2'000;
inline constexpr std::size_t kLabels = 500;
inline constexpr std::size_t kGenres = 50;

/// `word` with its first letter in upper case, if it's an ASCII letter.
inline std::string capitalized(std::string_view word) {
    std::string out{word};
    if (!out.empty() && out.front() >= 'a' && out.front() <= 'z') {
        out.front() = static_cast<char>(out.front() - 'a' + 'A');
    }
    return out;
}

/// The vocabulary: the common words, then words of one to three syllables,
/// each once.
inline std::vector<std::string> make_words(SplitMix64& rng) {
    std::vector<std::string> words;
    std::set<std::string> seen;
    for (const std::string_view word : kCommonWords) {
        if (seen.emplace(word).second) {
            words.emplace_back(word);
        }
    }
    while (words.size() < kWords) {
        std::string word;
        const std::uint64_t syllables = rng.between(1, 3);
        for (std::uint64_t i = 0; i < syllables; ++i) {
            word += std::span{kSyllables}[rng.below(kSyllables.size())];
        }
        if (seen.insert(word).second) {
            words.push_back(std::move(word));
        }
    }
    return words;
}

/// `low` to `high` words, each chosen by `zipf`, joined with spaces, each
/// capitalized if `capitals`.
inline std::string phrase(SplitMix64& rng, const std::vector<std::string>& words, const Zipf& zipf,
                          std::uint64_t low, std::uint64_t high, bool capitals) {
    std::string out;
    const std::uint64_t count = rng.between(low, high);
    for (std::uint64_t i = 0; i < count; ++i) {
        if (i > 0) {
            out += ' ';
        }
        const std::string& word = words.at(zipf.pick(rng));
        out += capitals ? capitalized(word) : word;
    }
    return out;
}

/// `count` different names of `low` to `high` capitalized words.
inline std::vector<std::string> names(SplitMix64& rng, const std::vector<std::string>& words,
                                      const Zipf& zipf, std::size_t count, std::uint64_t low,
                                      std::uint64_t high) {
    std::vector<std::string> out;
    std::set<std::string> seen;
    while (out.size() < count) {
        std::string name = phrase(rng, words, zipf, low, high, true);
        if (seen.insert(name).second) {
            out.push_back(std::move(name));
        }
    }
    return out;
}

/// `value` in decimal, with at least two digits.
inline std::string two_digits(std::uint64_t value) {
    return value < 10 ? "0" + std::to_string(value) : std::to_string(value);
}

} // namespace detail

/// `count` files, from `seed` (requirement 19). The same arguments give the
/// same files everywhere.
inline std::vector<GeneratedFile> generate(std::uint64_t seed, std::size_t count) {
    using ipc::TagField;
    using namespace detail;

    SplitMix64 rng{seed};
    const std::vector<std::string> words = make_words(rng);
    const Zipf word_zipf{words.size(), 1};

    const std::vector<std::string> artists = names(rng, words, word_zipf, kArtists, 1, 3);
    const std::vector<std::string> remixers = names(rng, words, word_zipf, kRemixers, 1, 2);
    std::vector<std::string> labels;
    for (const std::string& name : names(rng, words, word_zipf, kLabels, 1, 2)) {
        labels.push_back(name + std::string{std::span{kLabelSuffixes}[rng.below(4)]});
    }
    std::vector<std::string> genres{kRealGenres.begin(), kRealGenres.end()};
    {
        std::set<std::string> seen{genres.begin(), genres.end()};
        while (genres.size() < kGenres) {
            std::string genre = capitalized(words.at(rng.below(words.size())));
            if (seen.insert(genre).second) {
                genres.push_back(std::move(genre));
            }
        }
    }
    const Zipf artist_zipf{artists.size(), 20};
    const Zipf remixer_zipf{remixers.size(), 10};
    const Zipf label_zipf{labels.size(), 5};
    const Zipf genre_zipf{genres.size(), 2};

    std::vector<GeneratedFile> files;
    files.reserve(count);
    std::set<std::string> paths;
    for (std::size_t i = 0; i < count; ++i) {
        GeneratedFile file;
        const std::string& artist = artists.at(artist_zipf.pick(rng));
        std::string title = phrase(rng, words, word_zipf, 1, 4, true);
        std::string remixer;
        if (rng.one_in(3)) {
            remixer = remixers.at(remixer_zipf.pick(rng));
            title += " (" + remixer + " Remix)";
        }
        const std::string album = phrase(rng, words, word_zipf, 1, 3, true);
        const std::string& genre = genres.at(genre_zipf.pick(rng));
        const std::string comment =
            rng.one_in(2) ? std::string{} : phrase(rng, words, word_zipf, 1, 12, false);
        const std::string label = rng.one_in(4) ? std::string{} : labels.at(label_zipf.pick(rng));
        const std::uint64_t track = rng.between(1, 20);
        const auto& format = std::span{kFormats}[rng.below(kFormats.size())];

        file.tag(TagField::Title) = title;
        file.tag(TagField::Artist) = artist;
        file.tag(TagField::Album) = album;
        file.tag(TagField::AlbumArtist) = artist;
        file.tag(TagField::Genre) = genre;
        file.tag(TagField::Comment) = comment;
        file.tag(TagField::Remixer) = remixer;
        file.tag(TagField::Label) = label;
        file.tag(TagField::Year) = std::to_string(rng.between(1990, 2026));
        file.tag(TagField::TrackNumber) = std::to_string(track);
        file.tag(TagField::Bpm) = std::to_string(rng.between(80, 175));
        file.tag(TagField::Key) = std::to_string(rng.between(1, 12)) + (rng.one_in(2) ? "A" : "B");

        std::string stem = genre;
        for (const std::string& part : {artist, album}) {
            stem += '/';
            stem += part;
        }
        stem += '/';
        stem += two_digits(track);
        for (const std::string& part : {artist, title}) {
            stem += " - ";
            stem += part;
        }
        std::string extension = ".";
        extension += format.at(0);
        std::string path = stem;
        path += extension;
        for (int copy = 2; !paths.insert(path).second; ++copy) {
            path = stem;
            path += " (";
            path += std::to_string(copy);
            path += ')';
            path += extension;
        }
        file.path = std::move(path);
        file.codec = std::string{format.at(1)};
        file.frames = rng.between(44'100ULL * 120, 44'100ULL * 480);
        for (std::size_t half = 0; half < 2; ++half) {
            const std::uint64_t bits = rng.next();
            for (std::size_t byte = 0; byte < 8; ++byte) {
                std::span{file.hash}[(half * 8) + byte] =
                    static_cast<std::uint8_t>(bits >> (56U - (8U * byte)));
            }
        }
        files.push_back(std::move(file));
    }
    return files;
}

/// Writes `files` into the music folder `folder_id` of the open library
/// `db`, in one transaction: each a present file, read at `added_at`
/// (seconds since the epoch), with a track of its own. Throws
/// SQLite::Exception if SQLite fails.
inline void write_files(SQLite::Database& db, std::int64_t folder_id,
                        const std::vector<GeneratedFile>& files, std::int64_t added_at) {
    using ipc::TagField;
    SQLite::Transaction transaction{db};
    SQLite::Statement track{db, "INSERT INTO tracks (hash, hash_version, codec, sample_rate, "
                                "channels, frames) VALUES (?, 2, ?, 44100, 2, ?)"};
    SQLite::Statement file{
        db, "INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, track_id, "
            "title, artist, album, album_artist, genre, comment, composer, remixer, label, "
            "grouping, year, track_number, bpm, initial_key) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, "
            "?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"};
    constexpr std::array<TagField, 14> kTags{
        TagField::Title, TagField::Artist,   TagField::Album,    TagField::AlbumArtist,
        TagField::Genre, TagField::Comment,  TagField::Composer, TagField::Remixer,
        TagField::Label, TagField::Grouping, TagField::Year,     TagField::TrackNumber,
        TagField::Bpm,   TagField::Key,
    };
    for (const GeneratedFile& generated : files) {
        track.bind(1, generated.hash.data(), static_cast<int>(generated.hash.size()));
        track.bind(2, generated.codec);
        track.bind(3, static_cast<std::int64_t>(generated.frames));
        track.exec();
        track.reset();
        const std::int64_t track_id = db.getLastInsertRowid();

        const auto size = static_cast<std::int64_t>(generated.frames / 8);
        const std::int64_t time_ns = added_at * 1'000'000'000;
        file.bind(1, folder_id);
        file.bind(2, generated.path);
        file.bind(3, size);
        file.bind(4, time_ns);
        file.bind(5, time_ns);
        file.bind(6, added_at);
        file.bind(7, track_id);
        int column = 8;
        for (const TagField field : kTags) {
            file.bind(column, generated.tag(field));
            ++column;
        }
        file.exec();
        file.reset();
    }
    transaction.commit();
}

namespace detail {

/// The prefixes of `word` that end between characters, shortest first: what
/// typing it one letter at a time gives.
inline std::vector<std::string> typed(std::string_view word) {
    std::vector<std::string> prefixes;
    for (std::size_t end = 1; end <= word.size(); ++end) {
        const bool boundary =
            end == word.size() || (static_cast<unsigned char>(word.at(end)) & 0xC0U) != 0x80U;
        if (boundary) {
            prefixes.emplace_back(word.substr(0, end));
        }
    }
    return prefixes;
}

/// `text`'s words, split at spaces.
inline std::vector<std::string> words_of(std::string_view text) {
    std::vector<std::string> words;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t end = std::min(text.find(' ', start), text.size());
        if (end > start) {
            words.emplace_back(text.substr(start, end - start));
        }
        start = end + 1;
    }
    return words;
}

} // namespace detail

/// The query set (requirement 20): for 200 files chosen from `seed`, the
/// first word of the artist or the title typed one letter at a time, then
/// the second word after the first, a quarter of them with an `artist:` or
/// `title:` filter.
inline std::vector<std::string> timing_queries(const std::vector<GeneratedFile>& files,
                                               std::uint64_t seed) {
    using ipc::TagField;
    std::vector<std::string> queries;
    if (files.empty()) {
        return queries;
    }
    SplitMix64 rng{seed ^ 0x5EA2'C4ED'0000'0000ULL};
    for (int i = 0; i < 200; ++i) {
        const GeneratedFile& file = files.at(rng.below(files.size()));
        const bool title = rng.one_in(2);
        const std::string filter =
            rng.one_in(4) ? std::string{title ? "title:" : "artist:"} : std::string{};
        const std::vector<std::string> words =
            detail::words_of(file.tag(title ? TagField::Title : TagField::Artist));
        if (words.empty()) {
            continue;
        }
        for (const std::string& prefix : detail::typed(words.front())) {
            queries.push_back(filter + prefix);
        }
        if (words.size() >= 2) {
            for (const std::string& prefix : detail::typed(words.at(1))) {
                std::string query = filter;
                query += words.front();
                query += ' ';
                query += prefix;
                queries.push_back(std::move(query));
            }
        }
    }
    return queries;
}

} // namespace ks::search::test
