// SPDX-License-Identifier: GPL-3.0-or-later
#include "results.h"

#include "numbers.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ks::bpm_evaluation {

namespace {

std::string tempo_text(std::optional<double> tempo) {
    return tempo ? std::format("{:.2f}", *tempo) : std::string{"none"};
}

/// The fields of `line`, split at single spaces.
std::vector<std::string_view> fields_of(std::string_view line) {
    std::vector<std::string_view> fields;
    std::size_t start = 0;
    while (true) {
        const std::size_t end = line.find(' ', start);
        fields.push_back(line.substr(start, end == std::string_view::npos ? end : end - start));
        if (end == std::string_view::npos) {
            return fields;
        }
        start = end + 1;
    }
}

/// Reads a results file a line at a time.
class Reader {
public:
    explicit Reader(std::string_view text) : text_{text} {}

    /// The next line, or none at the end of the text.
    std::optional<std::string_view> next() {
        if (position_ >= text_.size()) {
            return std::nullopt;
        }
        ++number_;
        const std::size_t end = text_.find('\n', position_);
        if (end == std::string_view::npos) {
            // A last line without its newline.
            const std::string_view line = text_.substr(position_);
            position_ = text_.size();
            unterminated_ = true;
            return line;
        }
        const std::string_view line = text_.substr(position_, end - position_);
        position_ = end + 1;
        return line;
    }

    [[nodiscard]] std::size_t number() const noexcept { return number_; }
    [[nodiscard]] bool unterminated() const noexcept { return unterminated_; }

    [[nodiscard]] std::string problem(std::string_view what) const {
        return std::format("line {}: {}", number_, what);
    }
    [[nodiscard]] std::string missing(std::string_view what) const {
        return std::format("line {}: {} is missing", number_ + 1, what);
    }

private:
    std::string_view text_;
    std::size_t position_ = 0;
    std::size_t number_ = 0;
    bool unterminated_ = false;
};

/// The value of the line `<key> <value>`, with nothing after it.
std::expected<std::string_view, std::string> keyed(Reader& reader, std::string_view key) {
    const std::optional<std::string_view> line = reader.next();
    if (!line) {
        return std::unexpected{reader.missing(std::format("`{}`", key))};
    }
    const std::vector<std::string_view> fields = fields_of(*line);
    if (fields.size() != 2 || fields.front() != key) {
        return std::unexpected{reader.problem(std::format("expected `{} <value>`", key))};
    }
    return fields.back();
}

std::expected<Hundredths, std::string> keyed_percentage(Reader& reader, std::string_view key) {
    const auto value = keyed(reader, key);
    if (!value) {
        return std::unexpected{value.error()};
    }
    const std::optional<Hundredths> parsed = parse_percentage(*value);
    if (!parsed) {
        return std::unexpected{
            reader.problem(std::format("{} isn't a percentage from 0.00 to 100.00", key))};
    }
    return *parsed;
}

std::optional<bool> parse_flag(std::string_view text) {
    if (text == "1") {
        return true;
    }
    if (text == "0") {
        return false;
    }
    return std::nullopt;
}

std::expected<TrackResult, std::string> parse_track(const Reader& reader, std::string_view line,
                                                    bool with_grid) {
    const std::vector<std::string_view> fields = fields_of(line);
    const std::size_t expected = with_grid ? 8 : 7;
    const std::span<const std::string_view> field{fields};
    if (fields.size() != expected || field[0] != "track") {
        return std::unexpected{reader.problem(
            with_grid ? "expected `track <name> <annotated> <found> <scored> <a1> <a2> <grid>`"
                      : "expected `track <name> <annotated> <found> <scored> <a1> <a2>`")};
    }
    TrackResult track;
    track.name = std::string{field[1]};
    if (track.name.empty()) {
        return std::unexpected{reader.problem("the track has no name")};
    }
    const std::optional<double> annotated = parse_tempo(field[2]);
    if (!annotated) {
        return std::unexpected{reader.problem("the annotated tempo isn't a tempo")};
    }
    track.annotated = *annotated;
    if (field[3] != "none") {
        track.found = parse_tempo(field[3]);
        if (!track.found) {
            return std::unexpected{reader.problem("the tempo found isn't a tempo or `none`")};
        }
    }
    if (field[4] != "none") {
        track.scored = parse_tempo(field[4]);
        if (!track.scored) {
            return std::unexpected{reader.problem("the tempo scored isn't a tempo or `none`")};
        }
    }
    if (track.found.has_value() != track.scored.has_value()) {
        return std::unexpected{
            reader.problem("a tempo is found but not scored, or scored but not found")};
    }
    const std::optional<bool> a1 = parse_flag(field[5]);
    const std::optional<bool> a2 = parse_flag(field[6]);
    if (!a1 || !a2) {
        return std::unexpected{reader.problem("a score isn't 0 or 1")};
    }
    track.accuracy1 = *a1;
    track.accuracy2 = *a2;
    if (with_grid) {
        track.grid = parse_flag(field[7]);
        if (!track.grid) {
            return std::unexpected{reader.problem("a score isn't 0 or 1")};
        }
    }
    return track;
}

std::string change(std::string_view score, Hundredths baseline, Hundredths run) {
    const Hundredths difference = run - baseline;
    return std::format("{}: {} -> {} ({}{})", score, format_hundredths(baseline),
                       format_hundredths(run), difference < 0 ? "-" : "+",
                       format_hundredths(difference < 0 ? -difference : difference));
}

int rights(const TrackResult& track) {
    return static_cast<int>(track.accuracy1) + static_cast<int>(track.accuracy2) +
           static_cast<int>(track.grid.value_or(false));
}

/// A results file's lines before its tracks.
struct Header {
    Results results;
    std::uint64_t count = 0;
    std::size_t accuracy1_line = 0;
    Hundredths accuracy1 = 0;
    Hundredths accuracy2 = 0;
    std::optional<Hundredths> grid;
};

std::expected<Header, std::string> parse_header(Reader& reader) {
    Header header;
    Results& results = header.results;
    const auto set = keyed(reader, "set");
    if (!set) {
        return std::unexpected{set.error()};
    }
    if (*set != "synthetic" && *set != "giantsteps") {
        return std::unexpected{reader.problem("the set isn't `synthetic` or `giantsteps`")};
    }
    results.set = std::string{*set};

    const auto version = keyed(reader, "beats-version");
    if (!version) {
        return std::unexpected{version.error()};
    }
    const std::optional<std::uint64_t> beats_version = parse_count(*version);
    if (!beats_version || *beats_version == 0 || *beats_version > UINT32_MAX) {
        return std::unexpected{reader.problem("the beats version isn't a version")};
    }
    results.beats_version = static_cast<std::uint32_t>(*beats_version);

    const std::optional<std::string_view> range_line = reader.next();
    if (!range_line) {
        return std::unexpected{reader.missing("`range`")};
    }
    const std::vector<std::string_view> range = fields_of(*range_line);
    if (range.size() != 3 || range.front() != "range") {
        return std::unexpected{reader.problem("expected `range <low> <high>`")};
    }
    const std::optional<double> low = parse_tempo(std::span{range}[1]);
    const std::optional<double> high = parse_tempo(std::span{range}[2]);
    if (!low || !high || !analysis::BpmRange{.low = *low, .high = *high}.valid()) {
        return std::unexpected{reader.problem("the range isn't a valid range")};
    }
    results.range = {.low = *low, .high = *high};

    const auto count_text = keyed(reader, "tracks");
    if (!count_text) {
        return std::unexpected{count_text.error()};
    }
    const std::optional<std::uint64_t> count = parse_count(*count_text);
    if (!count || *count == 0 || *count > 100'000) {
        return std::unexpected{reader.problem("the track count isn't a count")};
    }
    header.count = *count;
    header.accuracy1_line = reader.number() + 1;
    const auto a1 = keyed_percentage(reader, "accuracy1");
    if (!a1) {
        return std::unexpected{a1.error()};
    }
    const auto a2 = keyed_percentage(reader, "accuracy2");
    if (!a2) {
        return std::unexpected{a2.error()};
    }
    header.accuracy1 = *a1;
    header.accuracy2 = *a2;
    if (results.set == "synthetic") {
        const auto value = keyed_percentage(reader, "grid");
        if (!value) {
            return std::unexpected{value.error()};
        }
        header.grid = *value;
    }

    return header;
}

} // namespace

Hundredths percentage(std::size_t count, std::size_t tracks) {
    if (tracks == 0) {
        return 0;
    }
    // Rounded half up, in integers, so that every platform agrees.
    const auto scaled = static_cast<std::uint64_t>(count) * 20'000U;
    return static_cast<Hundredths>((scaled / tracks + 1) / 2);
}

Results tally(std::string set, std::uint32_t beats_version, analysis::BpmRange range,
              std::vector<TrackResult> tracks) {
    std::ranges::sort(tracks, {}, &TrackResult::name);
    std::size_t a1 = 0;
    std::size_t a2 = 0;
    std::size_t grid = 0;
    bool with_grid = false;
    for (const TrackResult& track : tracks) {
        a1 += track.accuracy1 ? 1U : 0U;
        a2 += track.accuracy2 ? 1U : 0U;
        if (track.grid) {
            with_grid = true;
            grid += *track.grid ? 1U : 0U;
        }
    }
    Results results{.set = std::move(set),
                    .beats_version = beats_version,
                    .range = range,
                    .tracks = {},
                    .accuracy1 = percentage(a1, tracks.size()),
                    .accuracy2 = percentage(a2, tracks.size()),
                    .grid = std::nullopt};
    if (with_grid) {
        results.grid = percentage(grid, tracks.size());
    }
    results.tracks = std::move(tracks);
    return results;
}

std::string format_hundredths(Hundredths value) {
    return std::format("{}.{:02}", value / 100, value % 100);
}

std::string format_results(const Results& results) {
    std::string text{kResultsHeader};
    text += '\n';
    text += std::format("set {}\n", results.set);
    text += std::format("beats-version {}\n", results.beats_version);
    text += std::format("range {} {}\n", results.range.low, results.range.high);
    text += std::format("tracks {}\n", results.tracks.size());
    text += std::format("accuracy1 {}\n", format_hundredths(results.accuracy1));
    text += std::format("accuracy2 {}\n", format_hundredths(results.accuracy2));
    if (results.grid) {
        text += std::format("grid {}\n", format_hundredths(*results.grid));
    }
    for (const TrackResult& track : results.tracks) {
        text += std::format("track {} {:.2f} {} {} {:d} {:d}", track.name, track.annotated,
                            tempo_text(track.found), tempo_text(track.scored), track.accuracy1,
                            track.accuracy2);
        if (track.grid) {
            text += std::format(" {:d}", *track.grid);
        }
        text += '\n';
    }
    return text;
}

std::expected<Results, std::string> parse_results(std::string_view text) {
    Reader reader{text};
    const std::optional<std::string_view> first = reader.next();
    if (!first || *first != kResultsHeader) {
        return std::unexpected{std::format("line 1: expected `{}`", kResultsHeader)};
    }
    auto header = parse_header(reader);
    if (!header) {
        return std::unexpected{header.error()};
    }
    const Results& results = header->results;
    const bool with_grid = results.set == "synthetic";
    const std::uint64_t count = header->count;
    std::vector<TrackResult> tracks;
    for (std::uint64_t n = 0; n < count; ++n) {
        const std::optional<std::string_view> line = reader.next();
        if (!line) {
            return std::unexpected{reader.missing(std::format("track {} of {}", n + 1, count))};
        }
        auto track = parse_track(reader, *line, with_grid);
        if (!track) {
            return std::unexpected{track.error()};
        }
        if (!tracks.empty() && !(tracks.back().name < track->name)) {
            return std::unexpected{
                reader.problem("the track is repeated, or out of order by name")};
        }
        tracks.push_back(*std::move(track));
    }
    if (reader.next()) {
        return std::unexpected{reader.problem("a line after the last track")};
    }
    if (reader.unterminated()) {
        return std::unexpected{reader.problem("the last line has no newline")};
    }

    Results tallied = tally(results.set, results.beats_version, results.range, std::move(tracks));
    if (tallied.accuracy1 != header->accuracy1 || tallied.accuracy2 != header->accuracy2 ||
        tallied.grid != header->grid) {
        return std::unexpected{
            std::format("line {}: the scores aren't the tracks' scores", header->accuracy1_line)};
    }
    return tallied;
}

Comparison compare(const Results& baseline, const Results& run) {
    Comparison comparison;
    if (baseline.set != run.set) {
        comparison.incomparable = std::format("it's for the {} set", baseline.set);
        return comparison;
    }
    if (baseline.range != run.range) {
        comparison.incomparable =
            std::format("its range is {}-{}", baseline.range.low, baseline.range.high);
        return comparison;
    }
    if (!std::ranges::equal(baseline.tracks, run.tracks, {}, &TrackResult::name,
                            &TrackResult::name)) {
        comparison.incomparable = "its tracks aren't the run's";
        return comparison;
    }
    if (baseline.beats_version != run.beats_version) {
        comparison.note =
            std::format("the baseline is for beats version {}", baseline.beats_version);
    }

    std::vector<std::pair<std::string_view, std::pair<Hundredths, Hundredths>>> scores{
        {"accuracy1", {baseline.accuracy1, run.accuracy1}},
        {"accuracy2", {baseline.accuracy2, run.accuracy2}}};
    if (baseline.grid && run.grid) {
        scores.push_back({"grid", {*baseline.grid, *run.grid}});
    }
    for (const auto& [score, values] : scores) {
        const auto [before, after] = values;
        comparison.lines.push_back(change(score, before, after));
        if (before - after > 100) {
            comparison.regressions.push_back(std::format("regression: {} dropped by {} points",
                                                         score, format_hundredths(before - after)));
        }
        if (after > before) {
            comparison.improved = true;
        }
    }
    for (std::size_t n = 0; n < run.tracks.size(); ++n) {
        const TrackResult& before = std::span{baseline.tracks}[n];
        const TrackResult& after = std::span{run.tracks}[n];
        if (before.accuracy1 == after.accuracy1 && before.accuracy2 == after.accuracy2 &&
            before.grid == after.grid) {
            continue;
        }
        const int difference = rights(after) - rights(before);
        std::string_view word = "changed";
        if (difference > 0) {
            word = "better";
        } else if (difference < 0) {
            word = "worse";
        }
        comparison.lines.push_back(std::format("{} {}", word, after.name));
    }
    return comparison;
}

} // namespace ks::bpm_evaluation
