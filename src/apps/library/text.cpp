// SPDX-License-Identifier: GPL-3.0-or-later
#include "text.h"

#include <format>
#include <string>
#include <string_view>

namespace ks::library_app {

std::string one_line(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20U || byte == 0x7FU) {
            out += std::format("\\x{:02X}", byte);
        } else {
            out += c;
        }
    }
    return out;
}

} // namespace ks::library_app
