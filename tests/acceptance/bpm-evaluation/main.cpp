// SPDX-License-Identifier: GPL-3.0-or-later

#include "evaluate.h"

#include <cstddef>
#include <iostream>
#include <span>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
    const std::span<char*> arguments{argv, static_cast<std::size_t>(argc)};
    std::vector<std::string_view> args;
    for (const char* arg : arguments.subspan(1)) {
        args.emplace_back(arg);
    }
    return ks::bpm_evaluation::run(args, KS_BPM_EVALUATION_DATA, std::cout, std::cerr);
}
