// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// An image to draw waveforms into, without a window (specs/waveforms/spec.md
// requirement 24): with OpenGL on Linux, and Metal on macOS.

#include <ks/ui/waveform_renderer.h>
#include <ks/ui_model/colors.h>

#include <catch2/catch_test_macros.hpp>
#include <rhi/qrhi.h>

#include <QColor>
#include <QGuiApplication>
#include <QImage>
#include <QOffscreenSurface>
#include <QSize>
#include <Qt>
#include <QtGlobal>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <memory>
#include <string>

namespace ks::waveforms::test {

/// Qt, for as long as a test draws.
class Application {
public:
    Application() = default;

private:
    std::string name_ = "test";
    std::array<char*, 2> argv_{name_.data(), nullptr};
    int argc_ = 1;
    QGuiApplication application_{argc_, argv_.data()};
};

/// A graphics device, and an image on it.
class Canvas {
public:
    explicit Canvas(QSize size) : size_{size} {
#ifdef __APPLE__
        QRhiMetalInitParams metal;
        rhi_.reset(QRhi::create(QRhi::Metal, &metal));
#else
        surface_.reset(QRhiGles2InitParams::newFallbackSurface());
        QRhiGles2InitParams gl;
        gl.fallbackSurface = surface_.get();
        rhi_.reset(QRhi::create(QRhi::OpenGLES2, &gl));
#endif
        REQUIRE(rhi_ != nullptr);
        texture_.reset(
            rhi_->newTexture(QRhiTexture::RGBA8, size, 1,
                             QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        REQUIRE(texture_->create());
        target_.reset(rhi_->newTextureRenderTarget({{texture_.get()}}));
        pass_.reset(target_->newCompatibleRenderPassDescriptor());
        target_->setRenderPassDescriptor(pass_.get());
        REQUIRE(target_->create());
    }

    /// Draws a frame, and waits until the device has finished it.
    void draw(ui::WaveformRenderer& renderer, const ui::WaveformRows& rows,
              std::size_t shown = ui::kWaveformRows) {
        QRhiCommandBuffer* commands = nullptr;
        REQUIRE(rhi_->beginOffscreenFrame(&commands) == QRhi::FrameOpSuccess);
        const std::expected<void, std::string> drawn =
            renderer.draw(*rhi_, *commands, *target_, rows, shown);
        REQUIRE(rhi_->endOffscreenFrame() == QRhi::FrameOpSuccess);
        REQUIRE(rhi_->finish() == QRhi::FrameOpSuccess);
        CAPTURE(drawn.error_or(std::string{}));
        REQUIRE(drawn.has_value());
    }

    /// Draws a frame, and returns what it looks like.
    [[nodiscard]] QImage picture(ui::WaveformRenderer& renderer, const ui::WaveformRows& rows,
                                 std::size_t shown = ui::kWaveformRows) {
        draw(renderer, rows, shown);
        QRhiCommandBuffer* commands = nullptr;
        REQUIRE(rhi_->beginOffscreenFrame(&commands) == QRhi::FrameOpSuccess);
        QRhiReadbackResult read;
        QRhiResourceUpdateBatch* const batch = rhi_->nextResourceUpdateBatch();
        batch->readBackTexture({texture_.get()}, &read);
        commands->resourceUpdate(batch);
        REQUIRE(rhi_->endOffscreenFrame() == QRhi::FrameOpSuccess);
        REQUIRE(read.data.size() == qsizetype{4} * size_.width() * size_.height());
        QImage image{size_, QImage::Format_RGBA8888};
        REQUIRE(image.sizeInBytes() == read.data.size());
        std::memcpy(image.bits(), read.data.constData(),
                    static_cast<std::size_t>(read.data.size()));
        return rhi_->isYUpInFramebuffer() ? image.flipped(Qt::Vertical) : image;
    }

    [[nodiscard]] std::string device() const { return rhi_->driverInfo().deviceName.toStdString(); }

private:
    QSize size_;
#ifndef __APPLE__
    std::unique_ptr<QOffscreenSurface> surface_;
#endif
    std::unique_ptr<QRhi> rhi_;
    std::unique_ptr<QRhiTexture> texture_;
    std::unique_ptr<QRhiTextureRenderTarget> target_;
    std::unique_ptr<QRhiRenderPassDescriptor> pass_;
};

/// How far apart two colours are, in the channel that differs most.
inline int difference(const QColor& color, ui_model::Color expected) {
    return std::max({std::abs(color.red() - expected.red), std::abs(color.green() - expected.green),
                     std::abs(color.blue() - expected.blue)});
}

/// Whether the pixel at `x`, `y` of `image` has this colour, but for rounding.
inline bool has_color(const QImage& image, int x, int y, ui_model::Color expected) {
    const QColor color = image.pixelColor(x, y);
    UNSCOPED_INFO("at " << x << ", " << y << ": " << color.name().toStdString());
    return difference(color, expected) <= 2;
}

} // namespace ks::waveforms::test
