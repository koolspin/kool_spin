// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Drawing the waveform area (specs/waveforms/spec.md requirements 12 to 21
/// and 24), into any render target, so that a test can draw into an image.

#include <ks/ui_model/waveform.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>

class QRhi;
class QRhiCommandBuffer;
class QRhiRenderTarget;

namespace ks::ui {

/// The most rows the area has: one for each deck.
inline constexpr std::size_t kWaveformRows = 4;

/// A deck's row.
struct WaveformRow {
    /// Where things are, from ui_model::row_view(), in the target's pixels.
    ui_model::RowView view;
    /// Uploaded when it's first drawn, and forgotten when no row has it. Null
    /// without one.
    std::shared_ptr<const ui_model::TrackWaveform> waveform;
};

using WaveformRows = std::array<WaveformRow, kWaveformRows>;

/// What a renderer has done since it was made.
struct WaveformWork {
    std::uint64_t frames = 0;
    /// Waveforms uploaded.
    std::uint64_t uploads = 0;
    /// Draw calls, of one quad each.
    std::uint64_t quads = 0;
    /// Bytes written to uniform buffers.
    std::uint64_t uniform_bytes = 0;

    friend bool operator==(const WaveformWork&, const WaveformWork&) = default;
};

/// Draws the rows, one above the other, over the whole of a render target.
class WaveformRenderer {
public:
    WaveformRenderer();
    WaveformRenderer(const WaveformRenderer&) = delete;
    WaveformRenderer& operator=(const WaveformRenderer&) = delete;
    WaveformRenderer(WaveformRenderer&&) = delete;
    WaveformRenderer& operator=(WaveformRenderer&&) = delete;
    ~WaveformRenderer();

    /// Draws a frame, in a render pass of its own: the first `shown` of the rows,
    /// from 1 to all of them, over the whole target (specs/deck-views/spec.md
    /// requirement 30). `commands` is recording a frame of `rhi`, and `target`
    /// belongs to it. Says what went wrong if it can't.
    [[nodiscard]] std::expected<void, std::string> draw(QRhi& rhi, QRhiCommandBuffer& commands,
                                                        QRhiRenderTarget& target,
                                                        const WaveformRows& rows,
                                                        std::size_t shown = kWaveformRows);

    /// Lets go of everything on the graphics device, which must still be
    /// there. The next draw() may be with another QRhi.
    void release() noexcept;

    [[nodiscard]] const WaveformWork& work() const noexcept { return work_; }

private:
    struct Resources;
    std::unique_ptr<Resources> resources_;
    WaveformWork work_;
};

} // namespace ks::ui
