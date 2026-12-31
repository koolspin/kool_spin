// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui/waveform_renderer.h>

#include <ks/ipc/analysis_segment.h>
#include <ks/ui_model/colors.h>
#include <ks/ui_model/waveform.h>

#include <rhi/qrhi.h>
#include <rhi/qshader.h>

#include <QByteArray>
#include <QFile>
#include <QMatrix4x4>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QSizeF>
#include <QString>
#include <Qt>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ks::ui {

namespace {

using Vector = std::array<float, 4>;

/// The uniform buffer of one row: `Row` in shaders/waveform.frag, whose layout
/// (std140) has no gaps between these.
struct RowUniforms {
    std::array<float, 16> clip;
    Vector rect;
    Vector points;
    std::array<std::int32_t, 4> level;
    Vector lines;
    Vector track;
    Vector low;
    Vector mid;
    Vector high;
    Vector background;
    Vector row_edge;
    Vector grid;
    Vector track_edge;
    Vector playhead;
};
static_assert(sizeof(RowUniforms) == sizeof(float) * 4 * 17);

/// Points in a line of a waveform's texture. Every device has textures this
/// wide, and the longest waveform, with its copies, is 2,049 lines high.
constexpr std::size_t kTextureWidth = 4'096;

/// Beyond this many pixels, a row's things are all equally far away. A shader
/// may not have infinity.
constexpr double kFarAway = 1e6;

float pixels(double x) {
    return static_cast<float>(std::clamp(x, -kFarAway, kFarAway));
}

Vector vector(ui_model::Color color) {
    constexpr float kFull = 255.0F;
    return {static_cast<float>(color.red) / kFull, static_cast<float>(color.green) / kFull,
            static_cast<float>(color.blue) / kFull, 1.0F};
}

QShader load_shader(const char* name) {
    QFile file{QString::fromUtf8(name)};
    return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader{};
}

/// What a row's uniform buffer holds.
RowUniforms uniforms(const WaveformRow& row, const QMatrix4x4& clip, float top, float width,
                     float height) {
    const ui_model::RowView& view = row.view;
    RowUniforms values{};
    std::ranges::copy(std::span{clip.constData(), values.clip.size()}, values.clip.begin());
    values.rect = {0.0F, top, width, height};
    if (row.waveform && view.level && !view.empty) {
        const ui_model::Level& level = row.waveform->levels[*view.level];
        // The whole points go to the shader as an integer: a float couldn't
        // tell one from the next far into a long track.
        const double whole =
            std::floor(std::clamp(view.first_point, -kFarAway * kFarAway, kFarAway * kFarAway));
        constexpr double kMostPoints = 1e9;
        values.points = {static_cast<float>(view.first_point - whole),
                         static_cast<float>(view.points_per_pixel), 1.0F, 0.0F};
        values.level = {static_cast<std::int32_t>(level.first),
                        static_cast<std::int32_t>(level.points),
                        static_cast<std::int32_t>(kTextureWidth),
                        static_cast<std::int32_t>(std::clamp(whole, -kMostPoints, kMostPoints))};
    }
    values.lines = {pixels(view.first_line), pixels(view.line_spacing), width / 2.0F, 0.0F};
    values.track = {pixels(view.start), pixels(view.end), view.empty ? 0.0F : 1.0F, 0.0F};
    values.low = vector(ui_model::kLowBandColor);
    values.mid = vector(ui_model::kMidBandColor);
    values.high = vector(ui_model::kHighBandColor);
    values.background = vector(ui_model::kRowColor);
    values.row_edge = vector(ui_model::kRowEdgeColor);
    values.grid = vector(ui_model::kGridLineColor);
    values.track_edge = vector(ui_model::kTrackEdgeColor);
    values.playhead = vector(ui_model::kPlayheadColor);
    return values;
}

} // namespace

struct WaveformRenderer::Resources {
    struct Texture {
        /// Kept, so that no other waveform gets its address.
        std::shared_ptr<const ui_model::TrackWaveform> waveform;
        std::unique_ptr<QRhiTexture> texture;
    };
    struct Row {
        std::unique_ptr<QRhiBuffer> uniforms;
        std::unique_ptr<QRhiShaderResourceBindings> bindings;
        /// The texture it's bound to.
        QRhiTexture* bound = nullptr;
    };

    QRhi* rhi = nullptr;
    std::unique_ptr<QRhiSampler> sampler;
    /// For rows without a waveform.
    std::unique_ptr<QRhiTexture> blank;
    std::vector<Texture> textures;
    std::array<Row, kWaveformRows> rows;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline;
    /// What the pipeline was made for.
    QVector<quint32> target_format;

    /// Makes everything but the pipeline and the waveforms' textures.
    std::expected<void, std::string> create(QRhi& device, QRhiResourceUpdateBatch& updates);
    std::expected<void, std::string> create_pipeline(QRhiRenderTarget& target);
    /// The texture of `waveform`, uploaded if it's new.
    std::expected<QRhiTexture*, std::string>
    texture_of(const std::shared_ptr<const ui_model::TrackWaveform>& waveform,
               QRhiResourceUpdateBatch& updates, WaveformWork& work);
    /// Has the shader read `texture` in `row`.
    std::expected<void, std::string> bind(Row& row, QRhiTexture& texture) const;
};

std::expected<void, std::string>
WaveformRenderer::Resources::create(QRhi& device, QRhiResourceUpdateBatch& updates) {
    rhi = &device;
    sampler.reset(device.newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                    QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    blank.reset(device.newTexture(QRhiTexture::RGBA8, QSize{1, 1}));
    if (!sampler->create() || !blank->create()) {
        return std::unexpected{std::string{"can't create a texture"}};
    }
    const QByteArray nothing{4, '\0'};
    updates.uploadTexture(blank.get(),
                          QRhiTextureUploadDescription{QRhiTextureUploadEntry{
                              0, 0, QRhiTextureSubresourceUploadDescription{nothing}}});
    for (Row& row : rows) {
        row.uniforms.reset(
            device.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(RowUniforms)));
        if (!row.uniforms->create()) {
            return std::unexpected{std::string{"can't create a uniform buffer"}};
        }
        if (auto bound = bind(row, *blank); !bound) {
            return bound;
        }
    }
    return {};
}

std::expected<void, std::string> WaveformRenderer::Resources::bind(Row& row,
                                                                   QRhiTexture& texture) const {
    if (row.bound == &texture) {
        return {};
    }
    if (!row.bindings) {
        row.bindings.reset(rhi->newShaderResourceBindings());
    }
    row.bindings->setBindings(
        {QRhiShaderResourceBinding::uniformBuffer(
             0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
             row.uniforms.get()),
         QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage,
                                                   &texture, sampler.get())});
    if (!row.bindings->create()) {
        return std::unexpected{std::string{"can't bind a waveform's texture"}};
    }
    row.bound = &texture;
    return {};
}

std::expected<void, std::string>
WaveformRenderer::Resources::create_pipeline(QRhiRenderTarget& target) {
    const QShader vertex = load_shader(":/ks/ui/shaders/waveform.vert.qsb");
    const QShader fragment = load_shader(":/ks/ui/shaders/waveform.frag.qsb");
    if (!vertex.isValid() || !fragment.isValid()) {
        return std::unexpected{std::string{"the waveforms' shaders are missing"}};
    }
    pipeline.reset(rhi->newGraphicsPipeline());
    pipeline->setTopology(QRhiGraphicsPipeline::TriangleStrip);
    pipeline->setSampleCount(target.sampleCount());
    pipeline->setShaderStages(
        {{QRhiShaderStage::Vertex, vertex}, {QRhiShaderStage::Fragment, fragment}});
    pipeline->setShaderResourceBindings(rows.front().bindings.get());
    pipeline->setRenderPassDescriptor(target.renderPassDescriptor());
    if (!pipeline->create()) {
        pipeline.reset();
        return std::unexpected{std::string{"can't create the waveforms' pipeline"}};
    }
    target_format = target.renderPassDescriptor()->serializedFormat();
    return {};
}

std::expected<QRhiTexture*, std::string> WaveformRenderer::Resources::texture_of(
    const std::shared_ptr<const ui_model::TrackWaveform>& waveform,
    QRhiResourceUpdateBatch& updates, WaveformWork& work) {
    const auto found = std::ranges::find(textures, waveform, &Texture::waveform);
    if (found != textures.end()) {
        return found->texture.get();
    }
    const std::size_t lines = (waveform->points.size() + kTextureWidth - 1) / kTextureWidth;
    if (std::cmp_greater(lines, rhi->resourceLimit(QRhi::TextureSizeMax))) {
        return std::unexpected{std::string{"a waveform is too long for the graphics device"}};
    }
    // No device has to have 3-byte texels.
    const auto size = static_cast<qsizetype>(lines) * static_cast<qsizetype>(kTextureWidth) * 4;
    QByteArray texels;
    texels.reserve(size);
    for (const ipc::WaveformPoint& point : waveform->points) {
        for (const std::uint8_t value : {point.low, point.mid, point.high, std::uint8_t{255}}) {
            texels.append(static_cast<char>(value));
        }
    }
    texels.resize(size, '\0');
    std::unique_ptr<QRhiTexture> texture{rhi->newTexture(
        QRhiTexture::RGBA8, QSize{static_cast<int>(kTextureWidth), static_cast<int>(lines)})};
    if (!texture->create()) {
        return std::unexpected{std::string{"can't create a waveform's texture"}};
    }
    updates.uploadTexture(texture.get(),
                          QRhiTextureUploadDescription{QRhiTextureUploadEntry{
                              0, 0, QRhiTextureSubresourceUploadDescription{texels}}});
    ++work.uploads;
    textures.push_back({.waveform = waveform, .texture = std::move(texture)});
    return textures.back().texture.get();
}

WaveformRenderer::WaveformRenderer() = default;
WaveformRenderer::~WaveformRenderer() = default;

std::expected<void, std::string> WaveformRenderer::draw(QRhi& rhi, QRhiCommandBuffer& commands,
                                                        QRhiRenderTarget& target,
                                                        const WaveformRows& rows,
                                                        std::size_t shown) {
    shown = std::clamp<std::size_t>(shown, 1, kWaveformRows);
    QRhiResourceUpdateBatch* const updates = rhi.nextResourceUpdateBatch();
    const auto failed = [&](std::string why) {
        // What couldn't be made isn't kept.
        updates->release();
        release();
        return std::unexpected{std::move(why)};
    };
    if (!resources_ || resources_->rhi != &rhi) {
        resources_ = std::make_unique<Resources>();
        if (auto created = resources_->create(rhi, *updates); !created) {
            return failed(std::move(created.error()));
        }
    }
    Resources& on_device = *resources_;
    if (!on_device.pipeline ||
        on_device.target_format != target.renderPassDescriptor()->serializedFormat()) {
        if (auto created = on_device.create_pipeline(target); !created) {
            return failed(std::move(created.error()));
        }
    }

    const QSize size = target.pixelSize();
    const auto width = static_cast<float>(size.width());
    const auto height = static_cast<float>(size.height());
    QMatrix4x4 clip = rhi.clipSpaceCorrMatrix();
    clip.ortho(QRectF{QPointF{0.0, 0.0}, QSizeF{size}});
    const float row_height = height / static_cast<float>(shown);
    std::size_t index = 0;
    for (const WaveformRow& row : std::span{rows}.first(shown)) {
        Resources::Row& drawn = std::span{on_device.rows}[index];
        QRhiTexture* texture = on_device.blank.get();
        if (row.waveform && !row.waveform->points.empty()) {
            auto found = on_device.texture_of(row.waveform, *updates, work_);
            if (!found) {
                return failed(std::move(found.error()));
            }
            texture = *found;
        }
        if (auto bound = on_device.bind(drawn, *texture); !bound) {
            return failed(std::move(bound.error()));
        }
        const RowUniforms values =
            uniforms(row, clip, static_cast<float>(index) * row_height, width, row_height);
        updates->updateDynamicBuffer(drawn.uniforms.get(), 0, sizeof values, &values);
        work_.uniform_bytes += sizeof values;
        ++index;
    }
    // No row reads these any more.
    std::erase_if(on_device.textures, [&rows](const Resources::Texture& texture) {
        return std::ranges::find(rows, texture.waveform, &WaveformRow::waveform) == rows.end();
    });

    commands.beginPass(&target, Qt::black, {1.0F, 0}, updates);
    commands.setGraphicsPipeline(on_device.pipeline.get());
    commands.setViewport({0.0F, 0.0F, width, height});
    for (const Resources::Row& row : std::span{on_device.rows}.first(shown)) {
        commands.setShaderResources(row.bindings.get());
        commands.draw(4);
        ++work_.quads;
    }
    commands.endPass();
    ++work_.frames;
    return {};
}

void WaveformRenderer::release() noexcept {
    resources_.reset();
}

} // namespace ks::ui
