// SPDX-License-Identifier: GPL-3.0-or-later
#include "walk.h"

#include <ks/ipc/messages.h>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ks::library::detail {

namespace {

/// Requirement 6's extensions, lower case, without the dot.
constexpr std::array<std::string_view, 11> kMusicExtensions{
    "mp3", "flac", "ogg", "oga", "opus", "m4a", "mp4", "wav", "aif", "aiff", "aifc",
};

std::string error_text(int error) {
    return std::error_code{error, std::system_category()}.message();
}

char lower(char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

std::int64_t nanoseconds(const struct timespec& time) noexcept {
    constexpr std::int64_t kPerSecond = 1'000'000'000;
    return (static_cast<std::int64_t>(time.tv_sec) * kPerSecond) +
           static_cast<std::int64_t>(time.tv_nsec);
}

} // namespace

FileStatus status_of(const struct stat& info) noexcept {
#ifdef __APPLE__
    return {.size = static_cast<std::int64_t>(info.st_size),
            .mtime_ns = nanoseconds(info.st_mtimespec),
            .ctime_ns = nanoseconds(info.st_ctimespec)};
#else
    return {.size = static_cast<std::int64_t>(info.st_size),
            .mtime_ns = nanoseconds(info.st_mtim),
            .ctime_ns = nanoseconds(info.st_ctim)};
#endif
}

namespace {

/// Closes a folder stream.
struct CloseFolder {
    void operator()(DIR* stream) const noexcept { ::closedir(stream); }
};

/// An open folder stream, shared by the subfolders still to be opened in it.
using FolderStream = std::shared_ptr<DIR>;

/// openat(), retried on EINTR.
int open_at(int parent, const char* name, int flags) noexcept {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): openat() is variadic
    int fd = ::openat(parent, name, flags);
    while (fd == -1 && errno == EINTR) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): openat() is variadic
        fd = ::openat(parent, name, flags);
    }
    return fd;
}

/// Opens the folder `name` in the folder `parent` (or `name` itself, an
/// absolute path, if `parent` is AT_FDCWD) for listing. Symbolic links are
/// followed only for the music folder itself.
std::expected<FolderStream, int> open_folder(int parent, const char* name, bool follow) {
    const int flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC | (follow ? 0 : O_NOFOLLOW);
    const int fd = open_at(parent, name, flags);
    if (fd == -1) {
        return std::unexpected{errno};
    }
    std::unique_ptr<DIR, CloseFolder> stream{::fdopendir(fd)};
    if (!stream) {
        const int error = errno;
        ::close(fd);
        return std::unexpected{error};
    }
    return FolderStream{std::move(stream)};
}

/// What an entry is, from its d_type, or from fstatat() without following
/// it when the file system doesn't say.
enum class EntryKind : std::uint8_t { Folder, File, Link, Other, Gone };

EntryKind kind_of(int folder, const struct dirent& entry) noexcept {
    switch (entry.d_type) {
    case DT_DIR:
        return EntryKind::Folder;
    case DT_REG:
        return EntryKind::File;
    case DT_LNK:
        return EntryKind::Link;
    case DT_UNKNOWN:
        break;
    default:
        return EntryKind::Other;
    }
    struct stat info{};
    if (::fstatat(folder, static_cast<const char*>(entry.d_name), &info, AT_SYMLINK_NOFOLLOW) !=
        0) {
        // A name that can't be looked at is treated as a file, so that its
        // status is taken, and its error reported, by the caller.
        return errno == ENOENT ? EntryKind::Gone : EntryKind::File;
    }
    if (S_ISDIR(info.st_mode)) {
        return EntryKind::Folder;
    }
    if (S_ISREG(info.st_mode)) {
        return EntryKind::File;
    }
    if (S_ISLNK(info.st_mode)) {
        return EntryKind::Link;
    }
    return EntryKind::Other;
}

class Walker {
public:
    explicit Walker(std::string root) : root_{std::move(root)} {}

    /// Lists the open music folder `root`, and every subfolder under it,
    /// depth first. A subfolder's parent stays open until the subfolder is
    /// opened, so at most one stream is open for each level, plus the
    /// parents of subfolders still to be opened.
    void walk(const FolderStream& root) {
        std::vector<Pending> pending;
        list(root, "", pending);
        while (!pending.empty()) {
            Pending next = std::move(pending.back());
            pending.pop_back();
            // The parent's descriptor was valid when it was listed.
            const int parent = ::dirfd(next.parent.get());
            if (parent == -1) {
                walk_.unlisted.push_back(
                    {.path = std::move(next.path), .error = error_text(errno)});
                continue;
            }
            auto opened = open_folder(parent, next.name.c_str(), false);
            next.parent.reset();
            if (!opened) {
                // Gone since it was listed: its files are gone too. A link
                // that replaced it isn't followed.
                if (opened.error() != ENOENT && opened.error() != ELOOP &&
                    opened.error() != ENOTDIR) {
                    walk_.unlisted.push_back(
                        {.path = std::move(next.path), .error = error_text(opened.error())});
                }
                continue;
            }
            list(*opened, next.path + '/', pending);
        }
    }

    [[nodiscard]] FolderWalk finish() && {
        const auto by_path = [](const auto& entry) -> const std::string& { return entry.path; };
        std::ranges::sort(walk_.files, {}, by_path);
        std::ranges::sort(walk_.skipped, {}, by_path);
        std::ranges::sort(walk_.unlisted, {}, by_path);
        std::ranges::sort(walk_.unstatable, {}, by_path);
        return std::move(walk_);
    }

private:
    /// A subfolder still to be opened.
    struct Pending {
        FolderStream parent;
        std::string name;
        /// Relative to the music folder.
        std::string path;
    };

    static std::string without_slash(const std::string& relative) {
        return relative.empty() ? relative : relative.substr(0, relative.size() - 1);
    }

    /// Lists the open folder `stream`, at `relative` ("" for the music
    /// folder; otherwise ending in '/'): takes its music files, and adds its
    /// subfolders to `pending`.
    void list(const FolderStream& stream, const std::string& relative,
              std::vector<Pending>& pending) {
        const int fd = ::dirfd(stream.get());
        if (fd == -1) {
            walk_.unlisted.push_back({.path = without_slash(relative), .error = error_text(errno)});
            return;
        }
        while (true) {
            errno = 0;
            // NOLINTNEXTLINE(concurrency-mt-unsafe): each stream is read by this thread only
            const struct dirent* const entry = ::readdir(stream.get());
            if (entry == nullptr) {
                if (errno != 0) {
                    walk_.unlisted.push_back(
                        {.path = without_slash(relative), .error = error_text(errno)});
                }
                return;
            }
            const std::string_view name{static_cast<const char*>(entry->d_name)};
            if (name.empty() || name.starts_with('.')) {
                continue; // ".", "..", and hidden names (requirement 6)
            }
            switch (kind_of(fd, *entry)) {
            case EntryKind::Folder:
                pending.push_back({.parent = stream,
                                   .name = std::string{name},
                                   .path = relative + std::string{name}});
                break;
            case EntryKind::File:
                file(fd, name, relative, false);
                break;
            case EntryKind::Link:
                file(fd, name, relative, true);
                break;
            case EntryKind::Other:
            case EntryKind::Gone:
                break;
            }
        }
    }

    /// The entry `name` in the folder `fd`, at `relative`: a regular file,
    /// or a symbolic link (`link`) that may point to one.
    void file(int fd, std::string_view name, const std::string& relative, bool link) {
        if (!has_music_extension(name)) {
            return;
        }
        std::string path = relative;
        path += name;
        if (const auto reason = skip_reason(root_, path)) {
            if (link && !points_to_file(fd, name)) {
                return;
            }
            walk_.skipped.push_back({.path = std::move(path), .reason = *reason});
            return;
        }
        struct stat info{};
        const std::string owned{name};
        if (::fstatat(fd, owned.c_str(), &info, 0) != 0) {
            const int error = errno;
            // Gone since it was listed (requirement 21). A link that leads
            // nowhere is ignored (requirement 6): its target is gone, or is a
            // loop of links, or its path goes through a file.
            const bool dangling = link && (error == ELOOP || error == ENOTDIR);
            if (error != ENOENT && !dangling) {
                walk_.unstatable.push_back({.path = std::move(path), .error = error_text(error)});
            }
            return;
        }
        if (!S_ISREG(info.st_mode)) {
            return; // a link to a folder or to anything else
        }
        walk_.files.push_back({.path = std::move(path), .status = status_of(info)});
    }

    /// Whether the link `name` in the folder `fd` points to a regular file.
    static bool points_to_file(int fd, std::string_view name) {
        struct stat info{};
        const std::string owned{name};
        return ::fstatat(fd, owned.c_str(), &info, 0) == 0 && S_ISREG(info.st_mode);
    }

    std::string root_;
    FolderWalk walk_;
};

} // namespace

bool has_music_extension(std::string_view name) noexcept {
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0) {
        return false;
    }
    const std::string_view extension = name.substr(dot + 1);
    return std::ranges::any_of(kMusicExtensions, [&](std::string_view known) {
        return std::ranges::equal(extension, known, {}, lower);
    });
}

bool valid_utf8(std::string_view text) noexcept {
    std::size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        if (lead < 0x80U) {
            ++i;
            continue;
        }
        std::size_t extra = 0;
        std::uint32_t code = 0;
        if (lead >= 0xC2U && lead <= 0xDFU) {
            extra = 1;
            code = lead & 0x1FU;
        } else if (lead >= 0xE0U && lead <= 0xEFU) {
            extra = 2;
            code = lead & 0x0FU;
        } else if (lead >= 0xF0U && lead <= 0xF4U) {
            extra = 3;
            code = lead & 0x07U;
        } else {
            return false;
        }
        if (i + extra >= text.size()) {
            return false;
        }
        for (std::size_t k = 1; k <= extra; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0U) != 0x80U) {
                return false;
            }
            code = (code << 6U) | (next & 0x3FU);
        }
        if ((extra == 2 && code < 0x800U) || (extra == 3 && code < 0x10000U) ||
            (code >= 0xD800U && code <= 0xDFFFU) || code > 0x10FFFFU) {
            return false;
        }
        i += extra + 1;
    }
    return true;
}

// A path the scan stores, it must be able to load on a deck too.
static_assert(kMaxFullPath <= ipc::kMaxPathSize);

std::optional<SkipReason> skip_reason(std::string_view root, std::string_view relative) noexcept {
    if (!valid_utf8(relative)) {
        return SkipReason::NotUtf8;
    }
    constexpr unsigned char kDelete = 0x7FU;
    constexpr unsigned char kFirstPrintable = 0x20U;
    if (std::ranges::any_of(relative, [](char c) {
            const auto byte = static_cast<unsigned char>(c);
            return byte < kFirstPrintable || byte == kDelete;
        })) {
        return SkipReason::ControlCharacter;
    }
    // The full path: the root, a '/' unless the root ends in one, and the
    // relative path.
    const std::size_t separator = root.ends_with('/') ? 0 : 1;
    if (root.size() + separator + relative.size() > kMaxFullPath) {
        return SkipReason::TooLong;
    }
    return std::nullopt;
}

std::string_view describe(SkipReason reason) noexcept {
    switch (reason) {
    case SkipReason::NotUtf8:
        return "its name isn't valid UTF-8";
    case SkipReason::ControlCharacter:
        return "its name has a control character";
    case SkipReason::TooLong:
#ifdef __APPLE__
        static_assert(kMaxFullPath == 1023);
        return "its path is longer than 1023 bytes, the most macOS can open";
#else
        static_assert(kMaxFullPath == 4095);
        return "its path is longer than 4095 bytes, the most Linux can open";
#endif
    }
    return "its name can't be stored";
}

std::expected<FolderWalk, WalkFailure> walk_folder(const std::filesystem::path& root) {
    auto opened = open_folder(AT_FDCWD, root.c_str(), true);
    if (!opened) {
        return std::unexpected{WalkFailure{.error = error_text(opened.error())}};
    }
    Walker walker{root.string()};
    walker.walk(*opened);
    return std::move(walker).finish();
}

} // namespace ks::library::detail
