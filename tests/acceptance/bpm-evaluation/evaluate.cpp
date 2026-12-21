// SPDX-License-Identifier: GPL-3.0-or-later
#include "evaluate.h"

#include <ks/analysis/analyzer.h>
#include <ks/analysis/results.h>
#include <ks/analysis/versions.h>
#include <ks/decode/decoder.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/track_segment.h>

#include "numbers.h"
#include "scoring.h"
#include "synthetic.h"
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>

namespace ks::bpm_evaluation {

namespace fs = std::filesystem;

namespace {

/// Frames given to the analyzer at a time (requirement 4).
constexpr std::size_t kBlockFrames = 4'096;
constexpr unsigned kMaxJobs = 64;

/// One track to analyze: a synthetic one, or a GiantSteps file.
struct Item {
    std::string name;
    double annotated = 0.0;
    std::variant<SyntheticTrack, fs::path> source;
};

/// What analyzing one track gave.
struct Outcome {
    std::optional<analysis::Grid> grid;
    std::optional<std::string> failure;
};

Outcome analyze_synthetic(const SyntheticTrack& track) {
    SyntheticSource source{track};
    analysis::Analyzer analyzer{track.rate};
    std::vector<float> block(kBlockFrames * 2);
    while (true) {
        const std::size_t frames = source.read(block);
        if (frames == 0) {
            break;
        }
        analyzer.add(std::span{block}.first(frames * 2));
    }
    return Outcome{.grid = analyzer.finish().grid, .failure = std::nullopt};
}

Outcome analyze_file(const fs::path& path) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
    ipc::Fd fd{::open(path.c_str(), O_RDONLY | O_CLOEXEC)};
    if (!fd.valid()) {
        return Outcome{.grid = std::nullopt,
                       .failure = "can't open it: " +
                                  std::error_code{errno, std::generic_category()}.message()};
    }
    auto decoder = decode::Decoder::open(std::make_unique<decode::FdSource>(std::move(fd)));
    if (!decoder) {
        return Outcome{.grid = std::nullopt, .failure = decoder.error().text};
    }
    const std::uint32_t rate = decoder->info().sample_rate;
    if (rate < ipc::kMinTrackRate || rate > ipc::kMaxTrackRate) {
        return Outcome{.grid = std::nullopt,
                       .failure = std::format("its rate, {} Hz, is out of range", rate)};
    }
    analysis::Analyzer analyzer{rate};
    std::vector<float> block(kBlockFrames * 2);
    while (true) {
        const auto frames = decoder->read(block);
        if (!frames) {
            return Outcome{.grid = std::nullopt, .failure = frames.error().text};
        }
        if (*frames == 0) {
            break;
        }
        analyzer.add(std::span{block}.first(*frames * 2));
    }
    return Outcome{.grid = analyzer.finish().grid, .failure = std::nullopt};
}

Outcome analyze(const Item& item) {
    if (const auto* track = std::get_if<SyntheticTrack>(&item.source)) {
        return analyze_synthetic(*track);
    }
    return analyze_file(std::get<fs::path>(item.source));
}

/// Analyzes every item on `jobs` threads, which take them in order.
std::vector<Outcome> analyze_all(const std::vector<Item>& items, unsigned jobs) {
    std::vector<Outcome> outcomes(items.size());
    std::atomic<std::size_t> next{0};
    const auto work = [&] {
        while (true) {
            const std::size_t index = next.fetch_add(1, std::memory_order_relaxed);
            if (index >= items.size()) {
                return;
            }
            std::span{outcomes}[index] = analyze(std::span{items}[index]);
        }
    };
    std::vector<std::thread> threads;
    const auto count = std::min<std::size_t>(jobs, items.size());
    threads.reserve(count);
    for (std::size_t n = 0; n < count; ++n) {
        threads.emplace_back(work);
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    return outcomes;
}

std::optional<std::string> read_text(const fs::path& path) {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        return std::nullopt;
    }
    std::string text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    if (in.bad()) {
        return std::nullopt;
    }
    return text;
}

/// Writes `text` to a temporary file beside `path`, and renames it into
/// place.
std::optional<std::string> write_text(const fs::path& path, const std::string& text) {
    const fs::path temporary = path.string() + ".tmp";
    {
        std::ofstream out{temporary, std::ios::binary | std::ios::trunc};
        out << text;
        out.flush();
        if (!out) {
            std::error_code ignored;
            fs::remove(temporary, ignored);
            return std::format("can't write {}", temporary.string());
        }
    }
    std::error_code error;
    fs::rename(temporary, path, error);
    if (error) {
        fs::remove(temporary, error);
        return std::format("can't write {}", path.string());
    }
    return std::nullopt;
}

std::expected<analysis::BpmRange, std::string> parse_range(std::string_view text) {
    const std::size_t dash = text.find('-');
    if (dash != std::string_view::npos) {
        const std::optional<double> low = parse_tempo(text.substr(0, dash));
        const std::optional<double> high = parse_tempo(text.substr(dash + 1));
        if (low && high) {
            const analysis::BpmRange range{.low = *low, .high = *high};
            if (range.valid()) {
                return range;
            }
            return std::unexpected{std::format(
                "--range {} isn't valid: its top must be at least twice its bottom", text)};
        }
    }
    return std::unexpected{std::format("--range takes <low>-<high>, such as 60-175, not {}", text)};
}

} // namespace

std::expected<std::vector<Annotation>, std::string> read_annotations(const fs::path& path) {
    const std::optional<std::string> text = read_text(path);
    if (!text) {
        return std::unexpected{std::format("{}: can't be read", path.string())};
    }
    std::vector<Annotation> annotations;
    std::size_t start = 0;
    std::size_t number = 0;
    while (start < text->size()) {
        ++number;
        const std::size_t end = text->find('\n', start);
        if (end == std::string::npos) {
            return std::unexpected{
                std::format("{}: line {}: has no newline", path.string(), number)};
        }
        const std::string_view line = std::string_view{*text}.substr(start, end - start);
        start = end + 1;
        const std::size_t tab1 = line.find('\t');
        const std::size_t tab2 = tab1 == std::string_view::npos ? tab1 : line.find('\t', tab1 + 1);
        const auto bad = [&](std::string_view why) {
            return std::unexpected{std::format("{}: line {}: {}", path.string(), number, why)};
        };
        if (tab2 == std::string_view::npos || line.find('\t', tab2 + 1) != std::string_view::npos) {
            return bad("expected <name>, <tempo>, and <md5>, separated by tabs");
        }
        Annotation annotation;
        annotation.name = std::string{line.substr(0, tab1)};
        const std::string_view tempo = line.substr(tab1 + 1, tab2 - tab1 - 1);
        annotation.md5 = std::string{line.substr(tab2 + 1)};
        if (annotation.name.empty() || annotation.name.find_first_of(" /") != std::string::npos) {
            return bad("the name isn't a track's name");
        }
        const std::optional<double> value = parse_decimal(tempo);
        if (!value) {
            return bad("the tempo isn't a number");
        }
        if (*value > 0.0) {
            annotation.tempo = parse_tempo(tempo);
            if (!annotation.tempo) {
                return bad("the tempo is out of range");
            }
        }
        if (annotation.md5.size() != 32) {
            return bad("the MD5 isn't 32 characters");
        }
        if (!annotations.empty() && !(annotations.back().name < annotation.name)) {
            return bad("the name is repeated, or out of order");
        }
        annotations.push_back(std::move(annotation));
    }
    return annotations;
}

Part part_of(const Annotation& annotation) {
    constexpr std::string_view kTuningDigits = "01234567";
    return !annotation.md5.empty() && kTuningDigits.contains(annotation.md5.front())
               ? Part::Tuning
               : Part::HeldOut;
}

std::string usage() {
    return "usage: ks_bpm_eval [options] synthetic\n"
           "       ks_bpm_eval [options] giantsteps <audio-folder>\n"
           "       ks_bpm_eval --help\n"
           "\n"
           "Analyzes a set of tracks of known tempo, and scores the grids found\n"
           "(specs/bpm-evaluation/spec.md).\n"
           "\n"
           "options:\n"
           "  --jobs <n>         tracks analyzed at once, 1 to 64 (default: the\n"
           "                     logical cores)\n"
           "  --baseline <file>  compare with this baseline\n"
           "  --write <file>     write the results, in the baseline's format\n"
           "  --range <lo>-<hi>  the range the grids are folded into (default:\n"
           "                     60-175)\n"
           "  --only <name>      analyze only this track; repeatable\n"
           "  --part <part>      analyze only this half of giantsteps: tuning or\n"
           "                     held-out (specs/bpm-tuning/spec.md)\n";
}

namespace {

/// Takes the option `arg` and its value into `options`, or says what's wrong.
std::optional<std::string> take_option(std::string_view arg, std::string_view value,
                                       Options& options) {
    if (arg == "--jobs") {
        const std::optional<std::uint64_t> jobs = parse_count(value);
        if (!jobs || *jobs < 1 || *jobs > kMaxJobs) {
            return std::format("--jobs takes 1 to {}, not {}", kMaxJobs, value);
        }
        options.jobs = static_cast<unsigned>(*jobs);
    } else if (arg == "--baseline" || arg == "--write") {
        if (value.empty()) {
            return std::format("{} needs a file", arg);
        }
        (arg == "--baseline" ? options.baseline : options.write) = fs::path{value};
    } else if (arg == "--range") {
        const auto range = parse_range(value);
        if (!range) {
            return range.error();
        }
        options.range = *range;
    } else if (arg == "--part") {
        if (value != "tuning" && value != "held-out") {
            return std::format("--part takes tuning or held-out, not {}", value);
        }
        options.part = value == "tuning" ? Part::Tuning : Part::HeldOut;
    } else {
        if (value.empty()) {
            return "--only needs a track's name";
        }
        options.only.emplace_back(value);
    }
    return std::nullopt;
}

/// Takes the set and its folder into `options`, or says what's wrong.
std::optional<std::string> take_operands(std::span<const std::string_view> operands,
                                         Options& options) {
    if (operands.empty()) {
        return "no set: synthetic or giantsteps";
    }
    if (operands.front() == "synthetic") {
        if (operands.size() != 1) {
            return "synthetic takes no folder";
        }
        options.set = Options::Set::Synthetic;
        return std::nullopt;
    }
    if (operands.front() != "giantsteps") {
        return std::format("unknown set {}", operands.front());
    }
    if (operands.size() != 2) {
        return "giantsteps takes one audio folder";
    }
    options.set = Options::Set::GiantSteps;
    options.audio = fs::path{operands.back()};
    std::error_code error;
    if (options.audio.empty() || !fs::is_directory(options.audio, error)) {
        return std::format("{} isn't a folder", operands.back());
    }
    return std::nullopt;
}

/// What's wrong with options that can't be used together, if anything.
std::optional<std::string> conflict(const Options& options) {
    const bool compared = options.baseline || options.write;
    if (!options.only.empty() && compared) {
        return "--only can't be used with --baseline or --write: a part of a set can't be compared";
    }
    if (options.part && options.set != Options::Set::GiantSteps) {
        return "--part takes a half of giantsteps only";
    }
    if (options.part && (!options.only.empty() || compared)) {
        return "--part can't be used with --only, --baseline, or --write";
    }
    return std::nullopt;
}

} // namespace

std::expected<Options, std::string> parse_options(std::span<const std::string_view> args) {
    Options options;
    options.range = kEvaluationRange;
    options.jobs = std::clamp(std::thread::hardware_concurrency(), 1U, kMaxJobs);
    if (!args.empty() && args.front() == "--help") {
        if (args.size() != 1) {
            return std::unexpected{std::string{"--help takes nothing else"}};
        }
        options.help = true;
        return options;
    }
    std::set<std::string_view> seen;
    std::vector<std::string_view> operands;
    for (std::size_t n = 0; n < args.size(); ++n) {
        const std::string_view arg = args[n];
        if (!arg.starts_with("--")) {
            operands.push_back(arg);
            continue;
        }
        if (arg != "--jobs" && arg != "--baseline" && arg != "--write" && arg != "--range" &&
            arg != "--only" && arg != "--part") {
            return std::unexpected{std::format("unknown option {}", arg)};
        }
        if (arg != "--only" && !seen.insert(arg).second) {
            return std::unexpected{std::format("{} is given twice", arg)};
        }
        if (n + 1 >= args.size()) {
            return std::unexpected{std::format("{} needs a value", arg)};
        }
        if (auto problem = take_option(arg, args[++n], options)) {
            return std::unexpected{*std::move(problem)};
        }
    }
    if (auto problem = take_operands(operands, options)) {
        return std::unexpected{*std::move(problem)};
    }
    if (auto problem = conflict(options)) {
        return std::unexpected{*std::move(problem)};
    }
    return options;
}

std::vector<analysis::BpmRange> table_ranges() {
    std::vector<analysis::BpmRange> ranges;
    for (int step = 0; step <= 16; ++step) {
        const double low = 60.0 + (2.5 * step);
        ranges.push_back({.low = low, .high = 2.0 * low});
    }
    return ranges;
}

namespace {

/// The tracks of the set that `options` names, or what's wrong.
std::expected<std::vector<Item>, std::string> collect_items(const Options& options,
                                                            const fs::path& data) {
    std::vector<Item> items;
    if (options.set == Options::Set::Synthetic) {
        for (SyntheticTrack& track : synthetic_set()) {
            Item item{.name = track.name, .annotated = track.bpm, .source = SyntheticTrack{}};
            item.source = std::move(track);
            items.push_back(std::move(item));
        }
    } else {
        const auto annotations = read_annotations(data / "giantsteps" / "annotations.tsv");
        if (!annotations) {
            return std::unexpected{annotations.error()};
        }
        for (const Annotation& annotation : *annotations) {
            if (annotation.tempo && (!options.part || part_of(annotation) == *options.part)) {
                items.push_back(Item{.name = annotation.name,
                                     .annotated = *annotation.tempo,
                                     .source = options.audio / (annotation.name + ".mp3")});
            }
        }
    }
    if (options.only.empty()) {
        return items;
    }
    for (const std::string& name : options.only) {
        if (std::ranges::find(items, name, &Item::name) == items.end()) {
            return std::unexpected{std::format("--only {} names no track of the set", name)};
        }
    }
    std::erase_if(items, [&](const Item& item) {
        return std::ranges::find(options.only, item.name) == options.only.end();
    });
    return items;
}

/// The baseline that `options` names, if it names one, or what's wrong.
std::expected<std::optional<Results>, std::string> read_baseline(const Options& options) {
    if (!options.baseline) {
        return std::nullopt;
    }
    const std::optional<std::string> text = read_text(*options.baseline);
    if (!text) {
        return std::unexpected{std::format("{}: can't be read", options.baseline->string())};
    }
    auto results = parse_results(*text);
    if (!results) {
        return std::unexpected{std::format("{}: {}", options.baseline->string(), results.error())};
    }
    return *std::move(results);
}

/// What one track scored.
TrackResult score(const Item& item, const Outcome& outcome, analysis::BpmRange range) {
    TrackResult track{.name = item.name,
                      .annotated = item.annotated,
                      .found = std::nullopt,
                      .scored = scored_tempo(outcome.grid, range),
                      .accuracy1 = false,
                      .accuracy2 = false,
                      .grid = std::nullopt};
    if (outcome.grid) {
        track.found = outcome.grid->bpm;
    }
    track.accuracy1 = accuracy1(track.scored, item.annotated);
    track.accuracy2 = accuracy2(track.scored, item.annotated);
    if (const auto* synthetic = std::get_if<SyntheticTrack>(&item.source)) {
        const std::vector<double> beats = true_beats(*synthetic);
        track.grid =
            track.accuracy1 && grid_on_beats(outcome.grid, synthetic->bpm, beats, synthetic->rate);
    }
    return track;
}

/// Accuracy1 at each range of the table, from the tempos as found.
void print_range_table(const Results& results, std::ostream& out) {
    for (const analysis::BpmRange& range : table_ranges()) {
        std::size_t right = 0;
        for (const TrackResult& track : results.tracks) {
            std::optional<double> tempo;
            if (track.found) {
                tempo = analysis::fold({.bpm = *track.found, .first_beat = 0.0}, range).bpm;
            }
            right += accuracy1(tempo, track.annotated) ? 1U : 0U;
        }
        out << std::format("range {}-{}: accuracy1 {}\n", range.low, range.high,
                           format_hundredths(percentage(right, results.tracks.size())));
    }
}

/// Prints the run against the baseline, and returns 1 if a score dropped by
/// more than a point or they can't be compared, else 0.
int report_comparison(const Results& baseline, const Results& results, std::ostream& out,
                      std::ostream& err) {
    const Comparison comparison = compare(baseline, results);
    if (comparison.incomparable) {
        err << "ks_bpm_eval: the baseline can't be compared: " << *comparison.incomparable << '\n';
        return 1;
    }
    if (comparison.note) {
        out << *comparison.note << '\n';
    }
    for (const std::string& line : comparison.lines) {
        out << line << '\n';
    }
    for (const std::string& line : comparison.regressions) {
        err << line << '\n';
    }
    if (comparison.improved) {
        out << "improved: record it with --write\n";
    }
    return comparison.regressions.empty() ? 0 : 1;
}

} // namespace

std::expected<Evaluation, std::string> evaluate(const Options& options, const fs::path& data) {
    const auto items = collect_items(options, data);
    if (!items) {
        return std::unexpected{items.error()};
    }
    const std::vector<Outcome> outcomes = analyze_all(*items, options.jobs);
    std::vector<std::string> failures;
    std::vector<TrackResult> tracks;
    tracks.reserve(items->size());
    for (std::size_t n = 0; n < items->size(); ++n) {
        const Item& item = std::span{*items}[n];
        const Outcome& outcome = std::span{outcomes}[n];
        if (outcome.failure) {
            failures.push_back(std::format("{}: {}", item.name, *outcome.failure));
        }
        tracks.push_back(score(item, outcome, options.range));
    }
    return Evaluation{.results =
                          tally(options.set == Options::Set::Synthetic ? "synthetic" : "giantsteps",
                                analysis::kBeatsVersion, options.range, std::move(tracks)),
                      .failures = std::move(failures)};
}

int run(std::span<const std::string_view> args, const fs::path& data, std::ostream& out,
        std::ostream& err) {
    const auto parsed = parse_options(args);
    if (!parsed) {
        err << "ks_bpm_eval: " << parsed.error() << '\n';
        return 2;
    }
    const Options& options = *parsed;
    if (options.help) {
        out << usage();
        return 0;
    }
    // The baseline is read before the run, so that a damaged one costs
    // nothing.
    const auto baseline = read_baseline(options);
    if (!baseline) {
        err << "ks_bpm_eval: " << baseline.error() << '\n';
        return 2;
    }
    const auto evaluation = evaluate(options, data);
    if (!evaluation) {
        err << "ks_bpm_eval: " << evaluation.error() << '\n';
        return 2;
    }
    for (const std::string& failure : evaluation->failures) {
        err << "failed " << failure << '\n';
    }
    int status = evaluation->failures.empty() ? 0 : 1;
    const Results& results = evaluation->results;
    out << format_results(results);
    print_range_table(results, out);
    if (*baseline && report_comparison(**baseline, results, out, err) != 0) {
        status = 1;
    }
    if (options.write) {
        if (const auto failure = write_text(*options.write, format_results(results))) {
            err << "ks_bpm_eval: " << *failure << '\n';
            status = 1;
        }
    }
    return status;
}

} // namespace ks::bpm_evaluation
