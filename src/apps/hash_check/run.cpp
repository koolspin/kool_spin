// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/hash_check_app/run.h>

#include <ks/decode/decoder.h>
#include <ks/decode/identity.h>
#include <ks/hash_check_app/options.h>
#include <ks/hash_check_app/report.h>
#include <ks/hash_check_app/shapes.h>
#include <ks/ipc/fd.h>

#include <fcntl.h>
#include <taglib/fileref.h>
#include <taglib/mpegfile.h>
#include <taglib/tbytevector.h>
#include <taglib/tdebuglistener.h>
#include <taglib/tlist.h>
#include <taglib/tpropertymap.h>
#include <taglib/tstring.h>
#include <taglib/tvariant.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace ks::hash_check_app {

namespace {

namespace fs = std::filesystem;

/// The stop signal received, or 0. A signal handler can reach only a global.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): see above
std::atomic<int> stop_signal{0};

static_assert(std::atomic<int>::is_always_lock_free, "a signal handler may store it");

extern "C" void on_stop_signal(int signal) {
    stop_signal.store(signal, std::memory_order_relaxed);
}

bool stopping() {
    return stop_signal.load(std::memory_order_relaxed) != 0;
}

/// The retags of requirement 8, in the order they're made.
enum class RetagKind : std::uint8_t { Longer, Shorter, Picture, Stripped };

constexpr std::array<RetagKind, 4> kRetags{RetagKind::Longer, RetagKind::Shorter,
                                           RetagKind::Picture, RetagKind::Stripped};

std::string_view retag_name(RetagKind kind) {
    switch (kind) {
    case RetagKind::Longer:
        return "longer";
    case RetagKind::Shorter:
        return "shorter";
    case RetagKind::Picture:
        return "picture";
    case RetagKind::Stripped:
        return "stripped";
    }
    return "unknown";
}

/// The picture of the `picture` retag: 300 KB.
constexpr unsigned kPictureSize = 300'000;
/// What the `longer` retag adds to the title.
constexpr std::size_t kLongerBy = 200;

class QuietTagLib final : public TagLib::DebugListener {
public:
    void printMessage(const TagLib::String& /*message*/) override {}
};

/// Makes `kind` on the file at `path`, a copy. Why it couldn't, if it
/// couldn't.
std::optional<std::string> retag(const fs::path& path, RetagKind kind) {
    TagLib::FileRef file{path.c_str()};
    if (file.isNull() || file.tag() == nullptr) {
        return "TagLib can't open it";
    }
    switch (kind) {
    case RetagKind::Longer:
        file.tag()->setTitle(file.tag()->title() + TagLib::String{std::string(kLongerBy, 'x')});
        break;
    case RetagKind::Shorter:
        file.tag()->setTitle(TagLib::String{"x"});
        file.tag()->setComment(TagLib::String{});
        break;
    case RetagKind::Picture: {
        const TagLib::VariantMap picture{
            {"data", TagLib::ByteVector(kPictureSize, 'p')},
            {"mimeType", TagLib::String{"image/png"}},
            {"description", TagLib::String{"Cover"}},
            {"pictureType", TagLib::String{"Front Cover"}},
        };
        TagLib::List<TagLib::VariantMap> pictures = file.complexProperties("PICTURE");
        pictures.append(picture);
        if (!file.setComplexProperties("PICTURE", pictures)) {
            return "TagLib can't add a picture to it";
        }
        break;
    }
    case RetagKind::Stripped:
        if (auto* const mpeg = dynamic_cast<TagLib::MPEG::File*>(file.file()); mpeg != nullptr) {
            // strip() writes the file itself.
            return mpeg->strip(TagLib::MPEG::File::AllTags)
                       ? std::nullopt
                       : std::optional<std::string>{"TagLib can't strip its tags"};
        }
        file.file()->removeUnsupportedProperties(file.file()->properties().unsupportedData());
        static_cast<void>(file.file()->setProperties(TagLib::PropertyMap{}));
        static_cast<void>(file.setComplexProperties("PICTURE", {}));
        break;
    }
    if (!file.save()) {
        return "TagLib can't save it";
    }
    return std::nullopt;
}

/// A file read for the check: its identity, its packets, and its shapes.
struct Reading {
    decode::AudioIdentity identity;
    std::vector<PacketDigest> packets;
    std::vector<Shape> shapes;
};

/// Why a file couldn't be read: the error's text.
struct ReadFailed {
    std::string text;
};

/// The run was told to stop.
struct Stopped {};

using ReadOutcome = std::variant<Reading, decode::Refusal, ReadFailed, Stopped>;

std::string error_text(int error) {
    return std::error_code{error, std::generic_category()}.message();
}

/// The file at `path`, opened for reading only.
std::expected<ipc::Fd, std::string> open_read_only(const fs::path& path) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
    ipc::Fd fd{::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW)};
    if (!fd.valid()) {
        return std::unexpected{"can't open it: " + error_text(errno)};
    }
    return fd;
}

/// Reads the file at `path`: its identity and packets, and, with
/// `with_shapes`, its shapes.
ReadOutcome read_file(const fs::path& path, bool with_shapes) {
    std::expected<ipc::Fd, std::string> fd = open_read_only(path);
    if (!fd) {
        return ReadFailed{fd.error()};
    }
    Reading reading;
    PacketFacts facts;
    const auto observe = [&reading, &facts](const decode::Packet& packet) {
        reading.packets.push_back(digest_of(packet.payload));
        if (reading.packets.size() == 1) {
            facts.first_offset = packet.offset;
        }
        facts.last_packet.assign(packet.payload.begin(), packet.payload.end());
    };
    std::expected<decode::AudioIdentity, decode::IdentityFailure> identity = decode::read_identity(
        std::make_unique<decode::FdSource>(std::move(*fd)), stopping, observe);
    if (stopping()) {
        return Stopped{};
    }
    if (!identity) {
        if (auto* const refusal = std::get_if<decode::Refusal>(&identity.error())) {
            return std::move(*refusal);
        }
        return ReadFailed{std::get<decode::ReadError>(identity.error()).text};
    }
    reading.identity = std::move(*identity);
    if (with_shapes) {
        std::expected<ipc::Fd, std::string> again = open_read_only(path);
        if (again) {
            decode::FdSource source{std::move(*again)};
            const std::expected<std::uint64_t, int> size = source.size();
            facts.mp3 = reading.identity.container == "mp3";
            if (size) {
                reading.shapes = find_shapes(source, *size, facts);
            }
        }
    }
    return reading;
}

/// True if two readings of a file describe different audio (requirement 9).
bool changed(const decode::AudioIdentity& a, const decode::AudioIdentity& b) {
    return a.hash != b.hash || a.sample_rate != b.sample_rate || a.channels != b.channels ||
           a.frames != b.frames;
}

/// The files to check under `folder` (requirement 5), and the folders that
/// couldn't be listed.
void walk(const fs::path& folder, std::vector<fs::path>& files,
          std::vector<std::pair<fs::path, std::string>>& failures) {
    std::vector<fs::path> folders{folder};
    while (!folders.empty()) {
        const fs::path current = std::move(folders.back());
        folders.pop_back();
        std::error_code error;
        fs::directory_iterator entries{current, error};
        for (; !error && entries != fs::directory_iterator{}; entries.increment(error)) {
            const fs::path& path = entries->path();
            if (path.filename().string().starts_with('.')) {
                continue;
            }
            std::error_code status_error;
            const fs::file_status status = entries->symlink_status(status_error);
            if (status_error) {
                failures.emplace_back(path, status_error.message());
            } else if (fs::is_directory(status)) {
                folders.push_back(path);
            } else if (fs::is_regular_file(status)) {
                files.push_back(path);
            }
        }
        if (error) {
            failures.emplace_back(current, "can't list it: " + error.message());
        }
    }
}

/// The counts of the summary (requirement 12).
struct Totals {
    std::size_t files = 0;
    std::size_t audio = 0;
    std::size_t failed = 0;
    std::size_t missing = 0;
    std::size_t changed = 0;
    std::map<std::string, std::size_t> not_audio;
    std::map<std::string, std::size_t> formats;
    std::map<std::string, std::size_t> changed_by;
    /// Each shape's files, and how many of them changed.
    std::map<std::string, std::pair<std::size_t, std::size_t>> shapes;
};

std::size_t sum(const std::map<std::string, std::size_t>& counts) {
    std::size_t total = 0;
    for (const auto& [name, count] : counts) {
        total += count;
    }
    return total;
}

/// `name n, ...`, or `none`.
std::string list_of(const std::map<std::string, std::size_t>& counts) {
    std::string list;
    for (const auto& [name, count] : counts) {
        list += (list.empty() ? "" : ", ") + name + " " + std::to_string(count);
    }
    return list.empty() ? "none" : list;
}

void print_summary(std::ostream& out, const Totals& totals, bool compare) {
    out << "files: " << totals.files << '\n';
    out << "audio: " << totals.audio << '\n';
    out << "not audio: " << sum(totals.not_audio) << " (" << list_of(totals.not_audio) << ")\n";
    out << "failed: " << totals.failed << '\n';
    if (compare) {
        out << "missing: " << totals.missing << '\n';
    }
    out << "formats: " << list_of(totals.formats) << '\n';
    out << "changed: " << totals.changed << " (" << list_of(totals.changed_by) << ")\n";
    std::string shapes;
    for (const auto& [name, counts] : totals.shapes) {
        shapes += (shapes.empty() ? "" : ", ") + name + " " + std::to_string(counts.first) + "/" +
                  std::to_string(counts.second);
    }
    out << "shapes: " << (shapes.empty() ? "none" : shapes) << '\n';
    out.flush();
}

/// The block for a file that changed (requirement 11).
void print_changed(std::ostream& out, std::string_view kind, const fs::path& path,
                   const Reading& before, const Reading& after) {
    out << "changed " << kind << ' ' << path.string() << '\n';
    out << "  format: " << before.identity.container << ' ' << before.identity.codec << '\n';
    out << "  packets: " << before.packets.size() << " -> " << after.packets.size() << '\n';
    out << "  differ: " << where_differ(before.packets, after.packets) << '\n';
    out << "  shapes:";
    if (before.shapes.empty()) {
        out << " none";
    }
    for (const Shape shape : before.shapes) {
        out << ' ' << shape_name(shape);
    }
    out << '\n';
    out.flush();
}

void print_failed(std::ostream& out, const fs::path& path, std::string_view text) {
    out << "failed " << path.string() << ": " << text << '\n';
    out.flush();
}

/// Shows progress on standard error, when it's a terminal (requirement 14).
class Progress {
public:
    Progress(std::ostream& err, std::size_t total)
        : err_{&err}, total_{total}, shown_{::isatty(STDERR_FILENO) == 1} {}
    Progress(const Progress&) = delete;
    Progress& operator=(const Progress&) = delete;
    Progress(Progress&&) = delete;
    Progress& operator=(Progress&&) = delete;
    ~Progress() {
        if (shown_) {
            *err_ << "\r\x1b[K" << std::flush;
        }
    }

    void show(std::size_t done, const fs::path& path) {
        if (shown_) {
            *err_ << "\r\x1b[K" << done << '/' << total_ << ' ' << path.string() << std::flush;
        }
    }

private:
    std::ostream* err_;
    std::size_t total_;
    bool shown_;
};

/// Counts a file that was read, or prints why it failed. The reading, if
/// it's audio.
const Reading* count_original(const ReadOutcome& outcome, const fs::path& path, Totals& totals,
                              std::ostream& out) {
    if (const auto* const refusal = std::get_if<decode::Refusal>(&outcome)) {
        ++totals.not_audio[std::string{reason_name(refusal->reason)}];
        return nullptr;
    }
    if (const auto* const failed = std::get_if<ReadFailed>(&outcome)) {
        print_failed(out, path, failed->text);
        ++totals.failed;
        return nullptr;
    }
    const auto* const reading = std::get_if<Reading>(&outcome);
    if (reading != nullptr) {
        ++totals.audio;
        ++totals.formats[reading->identity.container + "/" + reading->identity.codec];
    }
    return reading;
}

/// Counts an audio file's shapes, and whether it changed.
void count_shapes(const Reading& reading, bool file_changed, Totals& totals) {
    if (file_changed) {
        ++totals.changed;
    }
    for (const Shape shape : reading.shapes) {
        auto& counts = totals.shapes[std::string{shape_name(shape)}];
        ++counts.first;
        if (file_changed) {
            ++counts.second;
        }
    }
}

/// The text for a copy or other file whose reading isn't a Reading.
std::string not_read_text(const ReadOutcome& outcome) {
    if (const auto* const refusal = std::get_if<decode::Refusal>(&outcome)) {
        return "it isn't audio: " + refusal->text;
    }
    if (const auto* const failed = std::get_if<ReadFailed>(&outcome)) {
        return failed->text;
    }
    return "stopped";
}

/// The folder for a run's copies, made in `temp`, and removed with
/// everything in it when this is destroyed.
class RunFolder {
public:
    static std::expected<std::unique_ptr<RunFolder>, std::string> make(const fs::path& temp) {
        for (int attempt = 0; attempt < 1'000; ++attempt) {
            const fs::path path = temp / ("ks-hash-check-" + std::to_string(::getpid()) + "-" +
                                          std::to_string(attempt));
            std::error_code error;
            if (fs::create_directory(path, error)) {
                return std::unique_ptr<RunFolder>{new RunFolder{path}};
            }
            if (error) {
                return std::unexpected{"can't make a folder in " + temp.string() + ": " +
                                       error.message()};
            }
        }
        return std::unexpected{"can't make a folder in " + temp.string()};
    }
    RunFolder(const RunFolder&) = delete;
    RunFolder& operator=(const RunFolder&) = delete;
    RunFolder(RunFolder&&) = delete;
    RunFolder& operator=(RunFolder&&) = delete;
    ~RunFolder() {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    explicit RunFolder(fs::path path) : path_{std::move(path)} {}
    fs::path path_;
};

/// What became of one retag of a file.
enum class RetagResult : std::uint8_t { Same, Changed, Failed, Stopped, CopyFailed };

/// Makes `kind` on a copy of `path` in `folder`, and compares it with
/// `original`.
RetagResult check_retag(const fs::path& path, const Reading& original, RetagKind kind,
                        const fs::path& folder, Totals& totals, std::ostream& out) {
    const fs::path copy = folder / path.filename();
    const std::string name{retag_name(kind)};
    std::error_code error;
    fs::copy_file(path, copy, fs::copy_options::overwrite_existing, error);
    if (!error) {
        fs::permissions(copy, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::add,
                        error);
    }
    if (error) {
        print_failed(out, path, name + ": can't copy it: " + error.message());
        fs::remove(copy, error);
        return RetagResult::CopyFailed;
    }
    const std::optional<std::string> refused = retag(copy, kind);
    const ReadOutcome after = refused ? ReadOutcome{Stopped{}} : read_file(copy, false);
    fs::remove(copy, error);
    if (refused) {
        print_failed(out, path, name + ": " + *refused);
        return RetagResult::Failed;
    }
    if (std::holds_alternative<Stopped>(after)) {
        return RetagResult::Stopped;
    }
    const auto* const reading = std::get_if<Reading>(&after);
    if (reading == nullptr) {
        print_failed(out, path, name + ": the copy: " + not_read_text(after));
        return RetagResult::Failed;
    }
    if (!changed(original.identity, reading->identity)) {
        return RetagResult::Same;
    }
    ++totals.changed_by[name];
    print_changed(out, name, path, original, *reading);
    return RetagResult::Changed;
}

/// Runs `retag` (requirements 7 to 9). False if it stopped early.
bool run_retag(const std::vector<fs::path>& files, const fs::path& folder, Totals& totals,
               std::ostream& out, std::ostream& err) {
    Progress progress{err, files.size()};
    for (const fs::path& path : files) {
        if (stopping()) {
            return false;
        }
        progress.show(totals.files, path);
        ++totals.files;
        const ReadOutcome outcome = read_file(path, true);
        if (std::holds_alternative<Stopped>(outcome)) {
            return false;
        }
        const Reading* const original = count_original(outcome, path, totals, out);
        if (original == nullptr) {
            continue;
        }
        bool file_changed = false;
        bool file_failed = false;
        for (const RetagKind kind : kRetags) {
            const RetagResult result = check_retag(path, *original, kind, folder, totals, out);
            if (result == RetagResult::Stopped || stopping()) {
                return false;
            }
            if (result == RetagResult::CopyFailed) {
                ++totals.failed;
                return false;
            }
            file_changed = file_changed || result == RetagResult::Changed;
            file_failed = file_failed || result == RetagResult::Failed;
        }
        if (file_failed) {
            ++totals.failed;
        }
        count_shapes(*original, file_changed, totals);
    }
    return true;
}

/// Runs `compare` (requirement 10). False if it stopped early.
bool run_compare(const std::vector<fs::path>& files, const Compare& compare, Totals& totals,
                 std::ostream& out, std::ostream& err) {
    Progress progress{err, files.size()};
    for (const fs::path& path : files) {
        if (stopping()) {
            return false;
        }
        progress.show(totals.files, path);
        ++totals.files;
        const fs::path other = compare.after / path.lexically_relative(compare.before);
        std::error_code error;
        if (!fs::is_regular_file(fs::symlink_status(other, error))) {
            out << "missing " << path.string() << '\n' << std::flush;
            ++totals.missing;
            continue;
        }
        const ReadOutcome outcome = read_file(path, true);
        if (std::holds_alternative<Stopped>(outcome)) {
            return false;
        }
        const Reading* const original = count_original(outcome, path, totals, out);
        if (original == nullptr) {
            continue;
        }
        const ReadOutcome after = read_file(other, false);
        if (std::holds_alternative<Stopped>(after)) {
            return false;
        }
        const auto* const reading = std::get_if<Reading>(&after);
        bool file_changed = false;
        if (reading == nullptr) {
            print_failed(out, path, other.string() + ": " + not_read_text(after));
            ++totals.failed;
        } else if (changed(original->identity, reading->identity)) {
            ++totals.changed_by["compare"];
            print_changed(out, "compare", path, *original, *reading);
            file_changed = true;
        }
        count_shapes(*original, file_changed, totals);
    }
    return true;
}

/// A usage error's line; its exit status.
int usage_error(std::ostream& err, std::string_view text) {
    err << "ks-hash-check: " << text << '\n';
    return kExitUsage;
}

/// The stop signals' handlers, while this lives.
class StopSignals {
public:
    StopSignals() {
        stop_signal.store(0, std::memory_order_relaxed);
        struct sigaction action{};
        action.sa_handler = &on_stop_signal;
        sigemptyset(&action.sa_mask);
        for (std::size_t i = 0; i < kSignals.size(); ++i) {
            static_cast<void>(::sigaction(std::span{kSignals}[i], &action, &std::span{old_}[i]));
        }
    }
    StopSignals(const StopSignals&) = delete;
    StopSignals& operator=(const StopSignals&) = delete;
    StopSignals(StopSignals&&) = delete;
    StopSignals& operator=(StopSignals&&) = delete;
    ~StopSignals() {
        for (std::size_t i = 0; i < kSignals.size(); ++i) {
            static_cast<void>(::sigaction(std::span{kSignals}[i], &std::span{old_}[i], nullptr));
        }
    }

private:
    static constexpr std::array<int, 3> kSignals{SIGINT, SIGTERM, SIGHUP};
    std::array<struct sigaction, 3> old_{};
};

} // namespace

int run(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    if (std::holds_alternative<Help>(invocation.request)) {
        out << usage();
        return kExitClean;
    }
    static QuietTagLib quiet;
    TagLib::setDebugListener(&quiet);

    // Requirement 4: the folders must be directories.
    const auto* const retag_request = std::get_if<Retag>(&invocation.request);
    const auto* const compare_request = std::get_if<Compare>(&invocation.request);
    std::vector<fs::path> folders;
    if (retag_request != nullptr) {
        folders = retag_request->folders;
    } else if (compare_request != nullptr) {
        folders = {compare_request->before, compare_request->after};
    }
    std::error_code error;
    for (const fs::path& folder : folders) {
        if (!fs::is_directory(folder, error)) {
            return usage_error(err, "not a folder: " + folder.string());
        }
    }
    fs::path temp;
    if (retag_request != nullptr) {
        temp = invocation.temp_dir.value_or(fs::temp_directory_path(error));
        if (temp.empty() || !fs::is_directory(temp, error)) {
            return usage_error(err, "--temp-dir isn't a folder: " + temp.string());
        }
    }

    const StopSignals signals;
    std::vector<fs::path> files;
    std::vector<std::pair<fs::path, std::string>> unlisted;
    for (const fs::path& folder :
         retag_request != nullptr ? folders : std::vector{folders.front()}) {
        walk(folder, files, unlisted);
    }
    std::ranges::sort(files);

    Totals totals;
    for (const auto& [path, text] : unlisted) {
        print_failed(out, path, text);
        ++totals.failed;
    }
    bool finished = false;
    if (retag_request != nullptr) {
        std::expected<std::unique_ptr<RunFolder>, std::string> folder = RunFolder::make(temp);
        if (!folder) {
            print_failed(out, temp, folder.error());
            return kExitFound;
        }
        finished = run_retag(files, (*folder)->path(), totals, out, err);
    } else {
        finished = run_compare(files, *compare_request, totals, out, err);
    }
    if (!finished && stopping()) {
        return 128 + stop_signal.load(std::memory_order_relaxed);
    }
    print_summary(out, totals, compare_request != nullptr);
    const bool clean = finished && totals.changed == 0 && totals.failed == 0 && totals.missing == 0;
    return clean ? kExitClean : kExitFound;
}

int main_entry(int argc, char** argv, std::ostream& out, std::ostream& err) {
    const std::span<char*> arguments{argv, static_cast<std::size_t>(argc)};
    std::vector<std::string_view> args;
    for (const char* const argument : arguments.subspan(1)) {
        args.emplace_back(argument);
    }
    const std::expected<Invocation, std::string> invocation = parse_args(args);
    if (!invocation) {
        return usage_error(err, invocation.error());
    }
    return run(*invocation, out, err);
}

} // namespace ks::hash_check_app
