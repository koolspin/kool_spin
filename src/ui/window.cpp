// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui/window.h>

#include <expected>
#include <string>
#include <string_view>

namespace ks::ui {

std::expected<QQuickWindow*, std::string> load_window(QQmlApplicationEngine& /*engine*/,
                                                      std::string_view /*type*/) {
    return std::unexpected{std::string{"not built yet"}};
}

} // namespace ks::ui
