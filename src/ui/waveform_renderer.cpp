// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui/waveform_renderer.h>

#include <rhi/qrhi.h>

#include <expected>
#include <string>

namespace ks::ui {

// Stubs, until step 4 is built.

struct WaveformRenderer::Resources {};

WaveformRenderer::WaveformRenderer() = default;
WaveformRenderer::~WaveformRenderer() = default;

std::expected<void, std::string> WaveformRenderer::draw(QRhi& /*rhi*/, QRhiCommandBuffer& commands,
                                                        QRhiRenderTarget& target,
                                                        const WaveformRows& /*rows*/) {
    // An empty picture.
    commands.beginPass(&target, Qt::black, {1.0F, 0});
    commands.endPass();
    ++work_.frames;
    return {};
}

void WaveformRenderer::release() noexcept {
    resources_.reset();
}

} // namespace ks::ui
