// SPDX-License-Identifier: GPL-3.0-or-later
// ks-ui's own options, which it refuses before Qt starts
// (specs/ui-process/spec.md requirement 18, specs/waveforms/spec.md
// requirements 5 and 26).

#include <ks/ui/run.h>

#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>
#include <vector>

namespace {

struct Outcome {
    int status = 0;
    std::string out;
    std::string err;
};

Outcome run(std::vector<std::string> args) {
    args.insert(args.begin(), "ks-ui");
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (std::string& arg : args) {
        argv.push_back(arg.data());
    }
    argv.push_back(nullptr);
    int argc = static_cast<int>(args.size());
    std::ostringstream out;
    std::ostringstream err;
    const int status = ks::ui::main_entry(argc, argv.data(), out, err);
    return Outcome{.status = status, .out = out.str(), .err = err.str()};
}

} // namespace

TEST_CASE("UI options: usage errors", "[ui]") {
    for (const std::vector<std::string>& args : std::vector<std::vector<std::string>>{
             {"--runtime-dir"},
             {"--runtime-dir", ""},
             {"--log-fd"},
             {"--log-fd", ""},
             {"--log-fd", "-1"},
             {"--log-fd", "3x"},
             {"--log-fd", "99999999999"},
             // Not open, so not a log segment.
             {"--log-fd", "1000000"},
             {"--display-delay"},
             {"--display-delay", ""},
             {"--display-delay", "-1"},
             {"--display-delay", "201"},
             {"--display-delay", "12.5"},
             {"--display-delay", "20ms"},
             {"--frame-stats", "--display-delay", "x"},
         }) {
        CAPTURE(args);
        const Outcome outcome = run(args);
        CHECK(outcome.status == 2);
        CHECK(outcome.err.starts_with("ks-ui: "));
        CHECK(outcome.out.empty());
    }
}
