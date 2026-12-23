// SPDX-License-Identifier: GPL-3.0-or-later
#include "pipewire_support.h"

#include <catch2/catch_test_macros.hpp>
#include <fcntl.h>
#include <spawn.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iterator>
#include <ranges>
#include <span>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>

namespace ks::pipewire::test {
namespace {

namespace fs = std::filesystem;

/// WirePlumber 0.4's own configuration and scripts. 0.5 has no main.lua.d.
constexpr std::string_view kWirePlumberData = "/usr/share/wireplumber";

std::optional<std::string> environment(const std::string& name) {
    // NOLINTNEXTLINE(concurrency-mt-unsafe): nothing changes it while a test runs
    const char* const value = std::getenv(name.c_str());
    return value == nullptr ? std::nullopt : std::optional<std::string>{value};
}

bool in_path(std::string_view program) {
    const std::string path = environment("PATH").value_or("");
    return std::ranges::any_of(std::views::split(path, ':'), [program](auto&& part) {
        const fs::path file = fs::path{std::string_view{part}} / program;
        return ::access(file.c_str(), X_OK) == 0;
    });
}

/// What the tests need and the machine lacks; empty if nothing.
std::string missing() {
    constexpr std::array<std::string_view, 7> kPrograms{
        "pipewire", "wireplumber", "wpctl", "pw-cli", "pw-metadata", "pw-record", "pw-top"};
    for (const std::string_view program : kPrograms) {
        if (!in_path(program)) {
            return std::format("{} isn't installed", program);
        }
    }
    if (!fs::is_directory(fs::path{kWirePlumberData} / "main.lua.d")) {
        return "WirePlumber 0.4's configuration isn't installed";
    }
    return {};
}

std::string read_file(const fs::path& path) {
    std::ifstream file{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

std::vector<std::string> words(const std::string& text) {
    std::istringstream in{text};
    return {std::istream_iterator<std::string>{in}, std::istream_iterator<std::string>{}};
}

} // namespace

PrivatePipeWire::PrivatePipeWire() {
    if (const std::string why = missing(); !why.empty()) {
        if (environment("KS_REQUIRE_PIPEWIRE") == "1") {
            FAIL("KS_REQUIRE_PIPEWIRE=1, but " << why);
        }
        SKIP("needs a private PipeWire, and " << why);
    }
    REQUIRE(!dir().empty());

    // WirePlumber's configuration, less what reaches the machine's devices.
    const fs::path config{KS_PIPEWIRE_TEST_CONFIG};
    const fs::path manager = dir() / "wireplumber";
    fs::create_directories(manager);
    fs::create_directories(dir() / "pipewire");
    fs::copy_file(config / "pipewire.conf", dir() / "pipewire" / "pipewire.conf");
    fs::copy_file(config / "wireplumber.conf", manager / "wireplumber.conf");
    const fs::path data{kWirePlumberData};
    fs::copy(data / "policy.lua.d", manager / "policy.lua.d");
    fs::create_directories(manager / "main.lua.d");
    for (const std::string_view name :
         {"00-functions.lua", "40-device-defaults.lua", "40-stream-defaults.lua"}) {
        fs::copy_file(data / "main.lua.d" / name, manager / "main.lua.d" / name);
    }
    fs::copy_file(config / "90-enable-all.lua", manager / "main.lua.d" / "90-enable-all.lua");

    // Everything started from here on, and this process, finds only this
    // daemon, and keeps its files here.
    const std::string home = dir().string();
    for (const std::string_view name : {"PIPEWIRE_RUNTIME_DIR", "XDG_RUNTIME_DIR", "HOME"}) {
        set_environment(std::string{name}, home);
    }
    set_environment("XDG_STATE_HOME", home + "/state");
    set_environment("XDG_CONFIG_HOME", home + "/config");
    set_environment("XDG_CACHE_HOME", home + "/cache");
    set_environment("WIREPLUMBER_CONFIG_DIR", manager.string());
    // Neither D-Bus bus: PipeWire's real-time module would ask the machine's
    // rtkit, which allows each user only so many requests.
    set_environment("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + home + "/no-bus");
    set_environment("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=" + home + "/no-bus");
    // Falling back from PipeWire finds no PulseAudio, and an ALSA that plays
    // into nothing.
    set_environment("ALSA_CONFIG_PATH", (config / "asound.conf").string());
    for (const std::string_view name :
         {"PULSE_SERVER", "PIPEWIRE_REMOTE", "PIPEWIRE_NODE", "PIPEWIRE_LATENCY", "PIPEWIRE_RATE",
          "PIPEWIRE_QUANTUM", "PIPEWIRE_PROPS", "PIPEWIRE_CONFIG_DIR", "PIPEWIRE_CONFIG_NAME",
          "DISPLAY", "WAYLAND_DISPLAY"}) {
        set_environment(std::string{name}, std::nullopt);
    }
    start();
}

PrivatePipeWire::~PrivatePipeWire() {
    manager_ = Process{};
    daemon_ = Process{};
    for (const auto& [name, value] : saved_) {
        // NOLINTBEGIN(concurrency-mt-unsafe): the test's threads have ended
        if (value) {
            ::setenv(name.c_str(), value->c_str(), 1);
        } else {
            ::unsetenv(name.c_str());
        }
        // NOLINTEND(concurrency-mt-unsafe)
    }
}

void PrivatePipeWire::set_environment(const std::string& name,
                                      const std::optional<std::string>& value) {
    saved_.try_emplace(name, environment(name));
    // NOLINTBEGIN(concurrency-mt-unsafe): the test has no other thread yet
    if (value) {
        ::setenv(name.c_str(), value->c_str(), 1);
    } else {
        ::unsetenv(name.c_str());
    }
    // NOLINTEND(concurrency-mt-unsafe)
}

std::string PrivatePipeWire::logs() const {
    return "pipewire:\n" + read_file(dir() / "pipewire.log") + "\nwireplumber:\n" +
           read_file(dir() / "wireplumber.log");
}

void PrivatePipeWire::start() {
    const fs::path socket = dir() / "pipewire-0";
    daemon_ = launch("pipewire", {"-c", (dir() / "pipewire" / "pipewire.conf").string()},
                     dir() / "pipewire.log");
    REQUIRE(daemon_.pid() > 0);
    const bool answers = eventually(
        [&] { return fs::exists(socket) && run("pw-cli", {"info", "0"}).status == 0; }, kHang);
    INFO(logs());
    REQUIRE(answers);

    manager_ = launch("wireplumber", {}, dir() / "wireplumber.log");
    REQUIRE(manager_.pid() > 0);
    // Its "default" metadata is the last thing the tests need from it.
    const bool manages = eventually(
        [&] { return run("pw-metadata", {"0"}).output.contains("Found \"default\" metadata"); },
        kHang);
    INFO(logs());
    REQUIRE(manages);
}

void PrivatePipeWire::kill() {
    daemon_.signal(SIGKILL);
    REQUIRE(daemon_.wait(kHang).has_value());
    // It ends when its connection does.
    manager_.signal(SIGTERM);
    REQUIRE(manager_.wait(kHang).has_value());
}

void PrivatePipeWire::freeze() const {
    daemon_.signal(SIGSTOP);
}

void PrivatePipeWire::thaw() const {
    daemon_.signal(SIGCONT);
}

void PrivatePipeWire::add_sink(const SinkSpec& sink) {
    const std::string rate = sink.rate == 0 ? "" : std::format("audio.rate = {} ", sink.rate);
    const std::string properties = std::format(
        "{{ factory.name = support.null-audio-sink node.name = {} node.description = \"{}\" "
        "media.class = Audio/Sink audio.position = [ {} ] {}object.linger = true }}",
        sink.name, sink.description, sink.positions, rate);
    const Ran created = run("pw-cli", {"create-node", "adapter", properties});
    CAPTURE(created.output);
    REQUIRE(created.status == 0);
    REQUIRE(eventually([&] { return node_id(sink.name).has_value(); }, kHang));
}

void PrivatePipeWire::remove_sink(const std::string& name) {
    const std::optional<std::string> id = node_id(name);
    REQUIRE(id.has_value());
    const Ran destroyed = run("pw-cli", {"destroy", id.value_or("")});
    CAPTURE(destroyed.output);
    REQUIRE(destroyed.status == 0);
    REQUIRE(eventually([&] { return !node_id(name).has_value(); }, kHang));
}

void PrivatePipeWire::set_default(const std::string& name) {
    const std::string value = std::format(R"({{"name":"{}"}})", name);
    const Ran set =
        run("pw-metadata", {"0", "default.configured.audio.sink", value, "Spa:String:JSON"});
    REQUIRE(set.status == 0);
    const std::string chosen = std::format("key:'default.audio.sink' value:'{}'", value);
    REQUIRE(eventually([&] { return run("pw-metadata", {"0"}).output.contains(chosen); }, kHang));
}

std::optional<std::string> PrivatePipeWire::node_id(const std::string& name) {
    // Each object is a line "id <n>, type ...", and then its properties.
    std::istringstream listed{run("pw-cli", {"ls", "Node"}).output};
    const std::string wanted = std::format("node.name = \"{}\"", name);
    std::string id;
    for (std::string line; std::getline(listed, line);) {
        const std::vector<std::string> parts = words(line);
        if (parts.size() > 2 && parts.at(0) == "id") {
            id = parts.at(1).substr(0, parts.at(1).find(','));
        } else if (line.contains(wanted)) {
            return id;
        }
    }
    return std::nullopt;
}

std::optional<std::uint32_t> PrivatePipeWire::graph_rate(const std::string& name) {
    // "R <id> <quantum> <rate> ... <name>": its second report is the first
    // with anything measured.
    std::istringstream report{run("pw-top", {"-b", "-n", "2"}).output};
    std::optional<std::uint32_t> rate;
    for (std::string line; std::getline(report, line);) {
        const std::vector<std::string> parts = words(line);
        if (parts.size() > 4 && parts.back() == name) {
            const unsigned long value = std::strtoul(parts.at(3).c_str(), nullptr, 10);
            rate = value == 0 ? std::nullopt : std::optional{static_cast<std::uint32_t>(value)};
        }
    }
    return rate;
}

Process PrivatePipeWire::launch(std::string_view program, const std::vector<std::string>& args,
                                const fs::path& output) {
    std::vector<std::string> all{std::string{program}};
    all.insert(all.end(), args.begin(), args.end());
    std::vector<char*> argv;
    argv.reserve(all.size() + 1);
    for (std::string& arg : all) {
        argv.push_back(arg.data());
    }
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions{};
    ::posix_spawn_file_actions_init(&actions);
    ::posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    ::posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, output.c_str(),
                                       O_WRONLY | O_CREAT | O_TRUNC, 0600);
    ::posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    pid_t pid = 0;
    const int error =
        ::posix_spawnp(&pid, all.front().c_str(), &actions, nullptr, argv.data(), environ);
    ::posix_spawn_file_actions_destroy(&actions);
    return Process{error == 0 ? pid : 0};
}

Ran PrivatePipeWire::run(std::string_view program, const std::vector<std::string>& args) {
    const fs::path output = dir() / std::format("run-{}.txt", runs_++);
    Process process = launch(program, args, output);
    Ran ran;
    if (process.pid() > 0) {
        ran.status = process.wait(kHang);
    }
    ran.output = read_file(output);
    std::error_code ignored;
    fs::remove(output, ignored);
    return ran;
}

Recorder::Recorder(PrivatePipeWire& pipewire, const std::string& sink, std::string positions,
                   std::uint32_t rate)
    : path_{pipewire.dir() / (sink + ".wav")}, channels_{words(positions).size()}, rate_{rate} {
    std::ranges::replace(positions, ' ', ',');
    process_ =
        PrivatePipeWire::launch("pw-record",
                                {"--target", sink, "-P", "{ stream.capture.sink = true }", "--rate",
                                 std::to_string(rate_), "--channels", std::to_string(channels_),
                                 "--channel-map", positions, "--format", "f32", path_.string()},
                                pipewire.dir() / (sink + ".record.log"));
    REQUIRE(process_.pid() > 0);
    REQUIRE(record_for(Milliseconds{50}));
}

bool Recorder::record_for(Milliseconds duration) {
    const auto size = [this]() -> std::uintmax_t {
        std::error_code error;
        const std::uintmax_t bytes = fs::file_size(path_, error);
        return error ? 0 : bytes;
    };
    const auto frames = static_cast<std::uintmax_t>(duration.count()) * rate_ / 1'000;
    const std::uintmax_t enough = size() + (frames * channels_ * sizeof(float));
    return eventually([&] { return size() >= enough; }, kHang);
}

std::vector<float> Recorder::stop() {
    process_.signal(SIGINT);
    if (!process_.wait(kHang)) {
        return {};
    }
    const std::string file = read_file(path_);
    // The samples follow the "data" chunk's name and its size.
    const std::size_t chunk = file.find("data");
    if (chunk == std::string::npos || file.size() < chunk + 8) {
        return {};
    }
    const std::string_view bytes = std::string_view{file}.substr(chunk + 8);
    std::vector<float> samples(bytes.size() / sizeof(float));
    std::memcpy(samples.data(), bytes.data(), samples.size() * sizeof(float));
    std::vector<float> peaks(channels_, 0.0F);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        float& peak = peaks.at(i % channels_);
        peak = std::max(peak, std::abs(samples.at(i)));
    }
    return peaks;
}

void write_levels(const std::filesystem::path& path) {
    constexpr std::uint32_t kChannels = 4;
    constexpr std::uint32_t kRate = 48'000;
    constexpr std::uint32_t kFrames = kRate * 60;
    constexpr std::uint32_t kFrameBytes = kChannels * std::uint32_t{sizeof(float)};
    constexpr std::uint32_t kBytes = kFrames * kFrameBytes;
    std::ofstream file{path, std::ios::binary};
    const auto put = [&file](auto value) {
        const auto bytes = std::bit_cast<std::array<char, sizeof(value)>>(value);
        file.write(bytes.data(), bytes.size());
    };
    file << "RIFF";
    put(std::uint32_t{36 + kBytes});
    file << "WAVEfmt ";
    put(std::uint32_t{16});
    put(std::uint16_t{3}); // IEEE float
    put(std::uint16_t{kChannels});
    put(kRate);
    put(std::uint32_t{kRate * kFrameBytes});
    put(std::uint16_t{kFrameBytes});
    put(std::uint16_t{32});
    file << "data";
    put(kBytes);
    for (std::uint32_t i = 0; i < kFrames; ++i) {
        for (const float level : {0.1F, 0.2F, 0.3F, 0.4F}) {
            put(level);
        }
    }
    REQUIRE(file.good());
}

bool has_levels(std::span<const float> peaks) {
    float level = 0.0F;
    return !peaks.empty() && std::ranges::all_of(peaks, [&level](float peak) {
        level += 0.1F;
        return peak > 0.0F && std::abs(20.0F * std::log10(peak / level)) <= 0.01F;
    });
}

} // namespace ks::pipewire::test
