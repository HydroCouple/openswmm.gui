/**
 * @file      globerenderer.cpp
 * @brief     Draws the 3D scene through QRhi: sky, then the ellipsoid's imagery tiles, then the haze.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/globerenderer.h"
#include "scene/scenepass.h"

#include "scene/globetilegeometry.h"

#include <QFile>
#include <QVarLengthArray>

#include <rhi/qrhi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace openswmmvis::scene
{

namespace
{

constexpr int kTileImageSize = 256;
// Owner 2026-12-10 (imagery on the Ground): the tile block ends with the tile frame from eye
// space and the decal's slab; the frame block with eye space from the clip, the clip conventions,
// the sun and the zenith in eye space (globe_tile_decal.frag).
constexpr quint32 kTileUniformBytes = 64 + 64 + 5 * 16 + 64 + 16;
constexpr quint32 kFrameUniformBytes = 7 * 16 + 64 + 3 * 16;
/// Imagery on the Ground: the ground above the plane by this much is the mesh (the decal paints
/// it); up to this much over the bed's top the prism reaches.
constexpr double kGroundDecalTolerance = 0.02;
constexpr double kGroundDecalMargin = 2.0;
/*! Owner 2026-12-09: how far the terrain under a 2D mesh's half mask goes back from the eye, so
 *  the cells draped on it (flat between their corners) stay over its finer bumps: meters, and a
 *  share of the distance (the farther tiles are coarser). */
constexpr double kDrapeMarginMeters = 2.0;
constexpr double kDrapeMarginShare = 2.0e-3;
constexpr quint32 kHeightTileBytes =
    quint32(HeightTile::kSize * HeightTile::kSize * HeightTile::kChannels * sizeof(float));
constexpr quint32 kSkyUniformBytes = 10 * 16;
constexpr double kGraticuleDegrees = 30.0;
constexpr double kLineWidth = 0.6;      ///< Graticule and grid, logical pixels (scene_orbit.svg).
constexpr double kLineAlpha = 0.22;     ///< Graticule and grid opacity (scene_orbit.svg).
constexpr double kSkirtFraction = 0.02; ///< Skirt depth over a tile's north-south extent.

/*! \brief The flat frame's ground: the base of scene_perspective.svg. */
constexpr float kGround[3] = {0x22 / 255.0f, 0x3f / 255.0f, 0x58 / 255.0f};

/*! \brief \p tile's ancestor at \p z (or the tile itself when it is not deeper). */
TileId ancestorAt(TileId tile, int z)
{
    while (tile.z > z)
        tile = TilePyramid::parent(tile);
    return tile;
}

QShader loadShader(const char *name)
{
    QFile file(QStringLiteral(":/scene/shaders/%1.qsb").arg(QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader();
}

double smoothstep(double edge0, double edge1, double x)
{
    const double t = std::clamp((x - edge0) / (edge1 - edge0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

/*! \brief How much the view looks like the orbit mock: 0 near the ground, 1 from orbit. */
double orbitLook(const GlobeRenderer::FrameInput &input)
{
    if (!input.globe)
        return 0.0;
    const double altitude = input.view.orthographic ? input.range : input.eyeAltitude;
    return smoothstep(300.0e3, 3000.0e3, altitude);
}

void putVec4(float *out, double x, double y, double z, double w)
{
    out[0] = float(x);
    out[1] = float(y);
    out[2] = float(z);
    out[3] = float(w);
}

void putVec4(float *out, const Vec3d &v, double w)
{
    putVec4(out, v.x, v.y, v.z, w);
}

void putMatrix(float *out, const QMatrix4x4 &m)
{
    std::memcpy(out, m.constData(), 16 * sizeof(float));
}

/*! \brief The inverse of a rigid transform (a rotation and a translation): the transpose, moved. */
Mat4d rigidInverse(const Mat4d &m)
{
    Mat4d r = Mat4d::identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r.m[i][j] = m.m[j][i];
    for (int i = 0; i < 3; ++i)
        r.m[i][3] = -(r.m[i][0] * m.m[0][3] + r.m[i][1] * m.m[1][3] + r.m[i][2] * m.m[2][3]);
    return r;
}

/*! \brief A point or direction in sphere units: z scaled so the ellipsoid is the unit sphere. */
Vec3d sphereUnits(const Vec3d &v)
{
    return {v.x / GeoFrame::kSemiMajor, v.y / GeoFrame::kSemiMajor, v.z / GeoFrame::kSemiMinor};
}

} // namespace

namespace
{

/*! \brief The mip chain of \p image, 256 px down to 1 px, premultiplied. */
std::vector<QImage> mipChain(const QImage &image)
{
    std::vector<QImage> levels;
    QImage level = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (level.size() != QSize(kTileImageSize, kTileImageSize))
        level = level.scaled(kTileImageSize, kTileImageSize, Qt::IgnoreAspectRatio,
                             Qt::SmoothTransformation);
    levels.push_back(level);
    for (int size = kTileImageSize / 2; size >= 1; size /= 2) {
        level = level.scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        levels.push_back(level);
    }
    return levels;
}

} // namespace

std::shared_ptr<const TileImage> TileImage::fromImage(const QImage &image, const QImage &mask,
                                                      const QImage &bed, const QImage &over)
{
    auto out = std::make_shared<TileImage>();
    out->levels = mipChain(image);
    if (!bed.isNull())
        out->bedLevels = mipChain(bed); // I3b
    if (!over.isNull())
        out->overLevels = mipChain(over); // owner 2026-12-12: over the mesh
    if (!mask.isNull()) {
        out->mask = mask.convertToFormat(QImage::Format_Grayscale8);
        if (out->mask.size() != QSize(kTileImageSize, kTileImageSize))
            out->mask = out->mask.scaled(kTileImageSize, kTileImageSize, Qt::IgnoreAspectRatio,
                                         Qt::SmoothTransformation);
    }
    return out;
}

TileImageProvider::~TileImageProvider() = default;

ScenePass::~ScenePass() = default;

GlobeRenderer::GlobeRenderer() = default;

GlobeRenderer::~GlobeRenderer()
{
    release();
}

void GlobeRenderer::addPass(std::unique_ptr<ScenePass> pass)
{
    if (pass)
        m_passes.push_back(std::move(pass));
}

void GlobeRenderer::release()
{
    for (const auto &pass : m_passes)
        pass->release();
    m_tilePipeline.reset();
    m_skyPipeline.reset();
    m_hazePipeline.reset();
    m_depthCopyPipeline.reset();
    m_depthCopyBindings.reset();
    m_depthSampler.reset();
    m_decalTarget.reset();
    m_decalDescriptor.reset();
    m_decalDepth.reset();
    m_decalColor = nullptr;
    m_decalSource = nullptr;
    m_groundDecalPipeline.reset();
    m_groundDecalBindings.reset();
    m_overDecalBindings.reset();
    m_groundDecalDepth = nullptr;
    m_groundDecalDescriptor = nullptr;
    m_tileBindings.reset();
    m_skyBindings.reset();
    m_sampler.reset();
    m_imagery.reset();
    m_heightSampler.reset();
    m_heights.reset();
    m_maskSampler.reset();
    m_masks.reset();
    m_bedImagery.reset();
    m_overImagery.reset();
    m_skyUniforms.reset();
    m_frameUniforms.reset();
    m_overFrameUniforms.reset();
    m_tileUniforms.reset();
    m_gridIndices.reset();
    m_gridVertices.reset();
    m_gridUploaded = false;
    m_slots.clear();
    m_slotOfTile.clear();
    m_heightSlots.clear();
    m_heightSlotOfTile.clear();
    m_descriptor = nullptr;
    m_descriptorFormat.clear();
    m_rhi = nullptr;
}

bool GlobeRenderer::ensureResources(QRhiRenderPassDescriptor *descriptor)
{
    QRhi *rhi = m_rhi;
    if (!m_gridVertices) {
        m_tileStride = quint32(rhi->ubufAligned(kTileUniformBytes));
        m_skyStride = quint32(rhi->ubufAligned(kSkyUniformBytes));
        const int n = kGridSize;
        const quint32 vertexCount = quint32(n * n + 4 * n);
        m_gridVertices.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                            vertexCount * 3 * sizeof(float)));
        m_gridIndexCount = quint32((n - 1) * (n - 1) * 6 + 4 * (n - 1) * 6);
        m_gridIndices.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer,
                                           m_gridIndexCount * sizeof(quint32)));
        m_tileUniforms.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                            quint32(kMaxTiles) * m_tileStride));
        m_frameUniforms.reset(
            rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, kFrameUniformBytes));
        // Owner 2026-12-12: the same block with clip.z = 1, the ground decal's over mode.
        m_overFrameUniforms.reset(
            rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, kFrameUniformBytes));
        m_skyUniforms.reset(
            rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 2 * m_skyStride));
        m_imagery.reset(rhi->newTextureArray(QRhiTexture::RGBA8, kTextureSlots,
                                             QSize(kTileImageSize, kTileImageSize), 1,
                                             QRhiTexture::MipMapped));
        m_sampler.reset(rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear,
                                        QRhiSampler::Linear, QRhiSampler::ClampToEdge,
                                        QRhiSampler::ClampToEdge));
        // P3: the heights, fetched by texel in the vertex shader (the sampler is nominal).
        m_heights.reset(rhi->newTextureArray(QRhiTexture::RGBA32F, kHeightSlots,
                                             QSize(HeightTile::kSize, HeightTile::kSize), 1, {}));
        m_heightSampler.reset(rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest,
                                              QRhiSampler::None, QRhiSampler::ClampToEdge,
                                              QRhiSampler::ClampToEdge));
        // P5.3 (R1): each imagery slot's terrain mask, read with the image's uv.
        m_masks.reset(rhi->newTextureArray(QRhiTexture::R8, kTextureSlots,
                                           QSize(kTileImageSize, kTileImageSize), 1, {}));
        m_maskSampler.reset(rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear,
                                            QRhiSampler::None, QRhiSampler::ClampToEdge,
                                            QRhiSampler::ClampToEdge));
        if (!m_gridVertices->create() || !m_gridIndices->create() || !m_tileUniforms->create() ||
            !m_frameUniforms->create() || !m_overFrameUniforms->create() ||
            !m_skyUniforms->create() || !m_imagery->create() || !m_sampler->create() ||
            !m_heights->create() || !m_heightSampler->create() || !m_masks->create() ||
            !m_maskSampler->create())
            return false;

        m_tileBindings.reset(rhi->newShaderResourceBindings());
        const auto stages =
            QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage;
        m_tileBindings->setBindings(
            {QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                 0, stages, m_tileUniforms.get(), kTileUniformBytes),
             QRhiShaderResourceBinding::uniformBuffer(1, stages, m_frameUniforms.get()),
             QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage,
                                                       m_imagery.get(), m_sampler.get()),
             QRhiShaderResourceBinding::sampledTexture(3, stages, m_heights.get(),
                                                       m_heightSampler.get()),
             QRhiShaderResourceBinding::sampledTexture(4, QRhiShaderResourceBinding::FragmentStage,
                                                       m_masks.get(), m_maskSampler.get())});
        m_skyBindings.reset(rhi->newShaderResourceBindings());
        m_skyBindings->setBindings({QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
            0, stages, m_skyUniforms.get(), kSkyUniformBytes)});
        if (!m_tileBindings->create() || !m_skyBindings->create())
            return false;
        m_slots.assign(1, Slot{});
        m_slotOfTile.clear();
        m_heightSlots.assign(1, Slot{});
        m_heightSlotOfTile.clear();
    }

    const std::vector<quint32> format = [&] {
        const QVector<quint32> f = descriptor->serializedFormat();
        return std::vector<quint32>(f.cbegin(), f.cend());
    }();
    if (m_tilePipeline && descriptor == m_descriptor && format == m_descriptorFormat)
        return true;
    m_descriptor = descriptor;
    m_descriptorFormat = format;

    const QShader tileVert = loadShader("globe_tile.vert");
    const QShader tileFrag = loadShader("globe_tile.frag");
    const QShader skyVert = loadShader("globe_sky.vert");
    const QShader skyFrag = loadShader("globe_sky.frag");
    if (!tileVert.isValid() || !tileFrag.isValid() || !skyVert.isValid() || !skyFrag.isValid())
        return false;

    m_tilePipeline.reset(rhi->newGraphicsPipeline());
    m_tilePipeline->setShaderStages(
        {{QRhiShaderStage::Vertex, tileVert}, {QRhiShaderStage::Fragment, tileFrag}});
    QRhiVertexInputLayout layout;
    layout.setBindings({{3 * sizeof(float)}});
    layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0}});
    m_tilePipeline->setVertexInputLayout(layout);
    m_tilePipeline->setShaderResourceBindings(m_tileBindings.get());
    m_tilePipeline->setRenderPassDescriptor(descriptor);
    m_tilePipeline->setDepthTest(true);
    m_tilePipeline->setDepthWrite(true);
    m_tilePipeline->setDepthOp(QRhiGraphicsPipeline::Greater);
    // P3 (R7): the surface over the sky, premultiplied. Owner 2026-12-12: the tiles are solid;
    // the display's opacity is NetworkPass's ghost alpha (1 - it), not a fade.
    QRhiGraphicsPipeline::TargetBlend surfaceBlend;
    surfaceBlend.enable = true;
    surfaceBlend.srcColor = QRhiGraphicsPipeline::One;
    surfaceBlend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    surfaceBlend.srcAlpha = QRhiGraphicsPipeline::One;
    surfaceBlend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    m_tilePipeline->setTargetBlends({surfaceBlend});

    m_skyPipeline.reset(rhi->newGraphicsPipeline());
    m_skyPipeline->setShaderStages(
        {{QRhiShaderStage::Vertex, skyVert}, {QRhiShaderStage::Fragment, skyFrag}});
    m_skyPipeline->setVertexInputLayout({});
    m_skyPipeline->setShaderResourceBindings(m_skyBindings.get());
    m_skyPipeline->setRenderPassDescriptor(descriptor);

    m_hazePipeline.reset(rhi->newGraphicsPipeline());
    m_hazePipeline->setShaderStages(
        {{QRhiShaderStage::Vertex, skyVert}, {QRhiShaderStage::Fragment, skyFrag}});
    m_hazePipeline->setVertexInputLayout({});
    m_hazePipeline->setShaderResourceBindings(m_skyBindings.get());
    m_hazePipeline->setRenderPassDescriptor(descriptor);
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::One;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    m_hazePipeline->setTargetBlends({blend});

    return m_tilePipeline->create() && m_skyPipeline->create() && m_hazePipeline->create();
}

namespace
{

/*! \brief A transparent tile's mip chain: slot 0 of every imagery array, and the image over the
 *         mesh of a tile that has none (owner 2026-12-12). */
const TileImage &transparentTile()
{
    static const std::shared_ptr<const TileImage> clear = [] {
        QImage image(kTileImageSize, kTileImageSize, QImage::Format_RGBA8888_Premultiplied);
        image.fill(Qt::transparent);
        return TileImage::fromImage(image);
    }();
    return *clear;
}

/*! \brief Uploads a mip chain into \p slot of \p array, counting its bytes into \p bytes. */
void uploadChain(QRhiResourceUpdateBatch *updates, QRhiTexture *array, int slot,
                 const std::vector<QImage> &levels, qint64 *bytes)
{
    QVarLengthArray<QRhiTextureUploadEntry, 16> entries;
    for (int level = 0; level < int(levels.size()); ++level)
        entries.append(QRhiTextureUploadEntry(
            slot, level, QRhiTextureSubresourceUploadDescription(levels[size_t(level)])));
    QRhiTextureUploadDescription description;
    description.setEntries(entries.cbegin(), entries.cend());
    updates->uploadTexture(array, description);
    if (bytes)
        for (const QImage &level : levels)
            *bytes += level.sizeInBytes();
}

} // namespace

bool GlobeRenderer::ensureSideImagery(std::unique_ptr<QRhiTexture> &array, QRhi *rhi,
                                      QRhiResourceUpdateBatch *updates)
{
    array.reset(rhi->newTextureArray(QRhiTexture::RGBA8, kTextureSlots,
                                     QSize(kTileImageSize, kTileImageSize), 1,
                                     QRhiTexture::MipMapped));
    if (!array->create()) {
        array.reset();
        return false;
    }
    // Slot 0: transparent, as the tiles' (the decal paints the ground's color alone there).
    uploadChain(updates, array.get(), 0, transparentTile().levels, nullptr);
    // Every tile uploads again, its side image with it; the decal's bindings are remade over
    // the new array.
    m_slots.assign(1, Slot{});
    m_slotOfTile.clear();
    m_groundDecalPipeline.reset();
    m_groundDecalBindings.reset();
    m_overDecalBindings.reset();
    m_groundDecalDepth = nullptr;
    return true;
}

int GlobeRenderer::slotFor(const TileId &tile) const
{
    return m_slotOfTile.value(tile, -1);
}

int GlobeRenderer::allocateSlot(const TileId &tile)
{
    int slot = -1;
    if (int(m_slots.size()) < kTextureSlots) {
        slot = int(m_slots.size());
        m_slots.push_back(Slot{});
    } else {
        // The least recently drawn slot that this frame has not drawn (slot 0 stays transparent).
        quint64 oldest = m_frame;
        for (int i = 1; i < int(m_slots.size()); ++i)
            if (m_slots[size_t(i)].lastFrame < oldest) {
                oldest = m_slots[size_t(i)].lastFrame;
                slot = i;
            }
        if (slot < 0)
            return -1;
        m_slotOfTile.remove(m_slots[size_t(slot)].tile);
    }
    m_slots[size_t(slot)] = Slot{tile, m_frame};
    m_slotOfTile.insert(tile, slot);
    return slot;
}

int GlobeRenderer::heightSlotFor(const TileId &tile) const
{
    return m_heightSlotOfTile.value(tile, -1);
}

int GlobeRenderer::allocateHeightSlot(const TileId &tile)
{
    int slot = -1;
    if (int(m_heightSlots.size()) < kHeightSlots) {
        slot = int(m_heightSlots.size());
        m_heightSlots.push_back(Slot{});
    } else {
        quint64 oldest = m_frame;
        for (int i = 1; i < int(m_heightSlots.size()); ++i)
            if (m_heightSlots[size_t(i)].lastFrame < oldest) {
                oldest = m_heightSlots[size_t(i)].lastFrame;
                slot = i;
            }
        if (slot < 0)
            return -1;
        m_heightSlotOfTile.remove(m_heightSlots[size_t(slot)].tile);
    }
    m_heightSlots[size_t(slot)] = Slot{tile, m_frame};
    m_heightSlotOfTile.insert(tile, slot);
    return slot;
}

void GlobeRenderer::writeTileUniforms(QRhiResourceUpdateBatch *updates, int index,
                                      const TileId &tile, int slot, const TileId &imageTile,
                                      int heightSlot, const TileId &heightTile,
                                      const HeightTile *heights, const FrameInput &input)
{
    float u[kTileUniformBytes / sizeof(float)] = {};
    const Mat4d view = input.view.viewMatrix();
    const Mat4d projection = input.view.projectionMatrix(
        DepthConvention::Reversed, m_rhi->isClipDepthZeroToOne(), !m_rhi->isYUpInNDC());
    const TileShape shape = tileShape(tile);
    const Mat4d model = shape.frame();
    putMatrix(u, (projection * view * model).toFloat());
    putMatrix(u + 16, (view * model).toFloat());
    putVec4(u + 32, shape.spanLon, shape.spanY, shape.coshY0, shape.sinhY0);
    putVec4(u + 36, shape.sinLat0, shape.cosLat0, shape.n0, shape.s0);
    const int k = tile.z - imageTile.z;
    const double scale = 1.0 / double(1 << k);
    putVec4(u + 40, double(tile.x - (imageTile.x << k)) * scale,
            double(tile.y - (imageTile.y << k)) * scale, scale, scale);
    // P3: the skirt reaches below the tile's lowest point, so a neighbor's relief never shows a
    // gap through it; the height texel window of the tile within the height tile it draws.
    double skirt = kSkirtFraction * shape.edgeMeters;
    if (heights)
        skirt = std::max(skirt, double(heights->maxHeight - heights->minHeight) *
                                        std::max(input.exaggeration, 1.0) +
                                    2.0);
    putVec4(u + 44, double(slot), skirt, shape.lon0 / kDegree, shape.lat0 / kDegree);
    const int kh = tile.z - heightTile.z;
    const double heightScale = 1.0 / double(1 << kh);
    putVec4(u + 48, double(tile.x - (heightTile.x << kh)) * heightScale,
            double(tile.y - (heightTile.y << kh)) * heightScale, heightScale, double(heightSlot));
    // Owner 2026-12-10 (imagery on the Ground): the tile's frame from eye space, and the decal's
    // slab: the ground above the plane by the tolerance is the mesh; the prism reaches from the
    // plane to the bed's top plus the margin, widened by the sag of the tile's curved surface
    // under its chords (the diagonal's, edge^2 / 4R) and past its edges by the same share.
    putMatrix(u + 52, rigidInverse(view * model).toFloat());
    const double sag = shape.edgeMeters * shape.edgeMeters / (4.0 * GeoFrame::kSemiMajor);
    const double low = input.baseHeight + kGroundDecalTolerance;
    // Owner 2026-12-12 (imagery over the mesh): the prism takes in the plane and, on a terrain,
    // the height tile's relief (globe_tile.vert's heights at weight 1; lesser weights lie between
    // them and the base), so the imagery over the mesh reaches the ground wherever the tile is.
    double prismLow = input.baseHeight - kGroundDecalMargin;
    double prismHigh = std::max(input.meshBedTop, input.baseHeight) + kGroundDecalMargin;
    if (heights && heights->anyValid) {
        const double e = std::max(input.exaggeration, 0.0);
        const double a = input.baseHeight + (double(heights->minHeight) - input.baseHeight) * e;
        const double b = input.baseHeight + (double(heights->maxHeight) - input.baseHeight) * e;
        prismLow = std::min(prismLow, std::min(a, b) - kGroundDecalMargin);
        prismHigh = std::max(prismHigh, std::max(a, b) + kGroundDecalMargin);
    }
    putVec4(u + 68, low, prismLow - sag, prismHigh + sag,
            sag / std::max(shape.edgeMeters, 1.0) + 1.0e-3);
    updates->updateDynamicBuffer(m_tileUniforms.get(), quint32(index) * m_tileStride,
                                 kTileUniformBytes, u);
}

Vec3d GlobeRenderer::sunDirection(const FrameInput &input)
{
    constexpr double kDegree = M_PI / 180.0;
    const double azimuth = input.sunAzimuth * kDegree;
    const double altitude = std::clamp(input.sunAltitude, 0.0, 90.0) * kDegree;
    return Vec3d(std::cos(altitude) * std::sin(azimuth), std::cos(altitude) * std::cos(azimuth),
                 std::sin(altitude));
}

void GlobeRenderer::writeFrameUniforms(QRhiResourceUpdateBatch *updates, const FrameInput &input,
                                       QRhi *rhi)
{
    float u[kFrameUniformBytes / sizeof(float)] = {};
    const double dpr = input.devicePixelRatio;
    const QSize viewport = input.view.viewport;
    putVec4(u, viewport.width() * dpr, viewport.height() * dpr, dpr, input.globe ? 0.0 : 1.0);
    double lineAlpha = 0.0;
    double gridStep = 0.0;
    double hazeStrength = 0.0;
    double hazeEnd = 1.0;
    const double altitude = std::max(input.eyeAltitude, 0.0);
    if (input.globe) {
        lineAlpha = kLineAlpha *
                    smoothstep(500.0e3, 3000.0e3, input.view.orthographic ? input.range : altitude);
        gridStep = kGraticuleDegrees;
        hazeEnd = std::sqrt(altitude * (2.0 * GeoFrame::kSemiMajor + altitude));
    } else {
        lineAlpha = input.gridStep > 0.0 ? kLineAlpha : 0.0;
        gridStep = input.gridStep;
        hazeEnd = 40.0 * std::max(input.range, altitude);
    }
    if (!input.view.orthographic)
        hazeStrength = 0.5 * (1.0 - orbitLook(input));
    putVec4(u + 4, lineAlpha, hazeStrength, 0.15 * hazeEnd, std::max(hazeEnd, 1.0e-3));
    putVec4(u + 8, gridStep, kLineWidth, 0.0, 0.0);
    // R23: the world's look (alpha 1: the globe's ocean shading, the flat frame's ground) or the
    // surface color (alpha 0).
    if (input.worldBasemap) {
        putVec4(u + 12, kGround[0], kGround[1], kGround[2], 1.0);
    } else {
        const QColor surface =
            input.surfaceColor.isValid() ? input.surfaceColor.toRgb() : QColor(Qt::white);
        putVec4(u + 12, surface.redF(), surface.greenF(), surface.blueF(), 0.0);
    }
    // P3 relief: exaggeration, base height, flags (1 hillshade, 2 elevation tint), opacity.
    putVec4(u + 16, std::max(input.exaggeration, 0.0), input.baseHeight,
            (input.hillshade ? 1.0 : 0.0) + (input.elevationTint ? 2.0 : 0.0),
            std::clamp(input.opacity, 0.0, 1.0));
    // R30: the sun in the tile's east-north-up frame, and the Lambert share of the shading.
    const Vec3d sun = sunDirection(input);
    putVec4(u + 20, sun.x, sun.y, sun.z, std::clamp(input.shadingStrength, 0.0, 1.0));
    // R38: the sun's brightness (the shader leaves it out with the hillshade off). Owner
    // 2026-12-09: the drape margin under a 2D mesh's half mask: meters (exaggerated as the
    // relief is), a share of the distance, the orthographic depth per meter.
    float drape[3];
    putDrapeMargin(drape, input);
    putVec4(u + 24, std::max(input.sunBrightness, 0.0), drape[0], drape[1], drape[2]);
    // Owner 2026-12-10 (imagery on the Ground): back from the clip to the eye for the ground
    // under a pixel, the backend's depth and row conventions, the sun and the zenith in eye space
    // (as MeshPass::writeUniforms gives the cells), for globe_tile_decal.frag.
    const CameraView &view = input.view;
    const QMatrix4x4 projection =
        view.projectionMatrix(DepthConvention::Reversed, rhi->isClipDepthZeroToOne(),
                              !rhi->isYUpInNDC())
            .toFloat();
    putMatrix(u + 28, projection.inverted());
    putVec4(u + 44, rhi->isClipDepthZeroToOne() ? 1.0 : 0.0,
            rhi->isYUpInNDC() != rhi->isYUpInFramebuffer() ? 1.0 : 0.0, 0.0, 0.0);
    {
        const Vec3d up = input.zenith;
        Vec3d north = input.globe ? Vec3d(0.0, 0.0, 1.0) - up * up.z : Vec3d(0.0, 1.0, 0.0);
        if (north.length() < 1e-9)
            north = Vec3d(0.0, 1.0, 0.0);
        north = north.normalized();
        const Vec3d east = north.cross(up);
        const Vec3d world = east * sun.x + north * sun.y + up * sun.z;
        const Vec3d right = view.right();
        putVec4(u + 48, right.dot(world), view.up.dot(world), -view.forward.dot(world), 0.0);
        putVec4(u + 52, right.dot(up), view.up.dot(up), -view.forward.dot(up), 0.0);
    }
    updates->updateDynamicBuffer(m_frameUniforms.get(), 0, kFrameUniformBytes, u);
    // Owner 2026-12-12: the same block in the ground decal's over mode (clip.z = 1): the imagery
    // over the mesh, painted after the cells by globe_tile_decal.frag.
    u[46] = 1.0f;
    updates->updateDynamicBuffer(m_overFrameUniforms.get(), 0, kFrameUniformBytes, u);
}

bool GlobeRenderer::ensureGroundDecal(QRhiTexture *depth)
{
    QRhi *rhi = m_rhi;
    if (m_groundDecalPipeline && depth == m_groundDecalDepth &&
        m_decalDescriptor.get() == m_groundDecalDescriptor &&
        (!m_overImagery || m_overDecalBindings))
        return true;
    m_groundDecalPipeline.reset();
    const auto stages =
        QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage;
    m_groundDecalBindings.reset(rhi->newShaderResourceBindings());
    m_groundDecalBindings->setBindings(
        {QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(0, stages, m_tileUniforms.get(),
                                                                   kTileUniformBytes),
         QRhiShaderResourceBinding::uniformBuffer(1, stages, m_frameUniforms.get()),
         // I3b: the bed images, not the tiles' (ensureSideImagery made the array first); owner
         // 2026-12-12: the tiles' while there is no bed array (the pipeline serves the over mode
         // on a terrain too, where the ground decal itself never draws).
         QRhiShaderResourceBinding::sampledTexture(
             2, QRhiShaderResourceBinding::FragmentStage,
             m_bedImagery ? m_bedImagery.get() : m_imagery.get(), m_sampler.get()),
         QRhiShaderResourceBinding::sampledTexture(9, QRhiShaderResourceBinding::FragmentStage,
                                                   depth, m_depthSampler.get())});
    if (!m_groundDecalBindings->create())
        return false;
    // Owner 2026-12-12: the over mode's bindings: the frame block with clip.z = 1 and the images
    // over the mesh; the same layout, so the pipeline serves both.
    m_overDecalBindings.reset();
    if (m_overImagery) {
        m_overDecalBindings.reset(rhi->newShaderResourceBindings());
        m_overDecalBindings->setBindings(
            {QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                 0, stages, m_tileUniforms.get(), kTileUniformBytes),
             QRhiShaderResourceBinding::uniformBuffer(1, stages, m_overFrameUniforms.get()),
             QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage,
                                                       m_overImagery.get(), m_sampler.get()),
             QRhiShaderResourceBinding::sampledTexture(9, QRhiShaderResourceBinding::FragmentStage,
                                                       depth, m_depthSampler.get())});
        if (!m_overDecalBindings->create())
            return false;
    }
    const QShader vert = loadShader("globe_tile_decal.vert");
    const QShader frag = loadShader("globe_tile_decal.frag");
    if (!vert.isValid() || !frag.isValid())
        return false;
    m_groundDecalPipeline.reset(rhi->newGraphicsPipeline());
    m_groundDecalPipeline->setShaderStages(
        {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
    m_groundDecalPipeline->setVertexInputLayout({});
    m_groundDecalPipeline->setShaderResourceBindings(m_groundDecalBindings.get());
    m_groundDecalPipeline->setRenderPassDescriptor(m_decalDescriptor.get());
    // No depth test: the ground's depth is read in the shader; none written, the cells draw their
    // colors over the imagery at their own depth afterwards.
    m_groundDecalPipeline->setDepthTest(false);
    m_groundDecalPipeline->setDepthWrite(false);
    m_groundDecalPipeline->setCullMode(QRhiGraphicsPipeline::None);
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::One;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    m_groundDecalPipeline->setTargetBlends({blend});
    if (!m_groundDecalPipeline->create())
        return false;
    m_groundDecalDepth = depth;
    m_groundDecalDescriptor = m_decalDescriptor.get();
    return true;
}

void GlobeRenderer::putDrapeMargin(float *at, const FrameInput &input)
{
    const double depthRange = std::max(input.view.farPlane - input.view.nearPlane, 1e-9);
    at[0] = float(kDrapeMarginMeters * std::max(input.exaggeration, 1.0));
    at[1] = float(kDrapeMarginShare);
    at[2] = input.view.orthographic ? float(1.0 / depthRange) : 0.0f;
}

QRhiTexture *GlobeRenderer::newFrameDepth(QRhi *rhi, const QSize &size)
{
    const QRhiTexture::Format format = rhi->isTextureFormatSupported(QRhiTexture::D32FS8)
                                           ? QRhiTexture::D32FS8
                                           : QRhiTexture::D32F;
    return rhi->newTexture(format, size, 1, QRhiTexture::RenderTarget);
}

bool GlobeRenderer::ensureDecalTarget(QRhiTexture *color, QRhiTexture *depth)
{
    QRhi *rhi = m_rhi;
    const QSize size = color->pixelSize();
    // Step F (2026-12-17): the depth with a stencil where the frame's has one (newFrameDepth), so
    // the 2D mesh's paints each take a pixel once (MeshPass::recordDecal). Depth format
    // (2026-12-19): the frame's own format, so the pipelines built for the frame, drawn here
    // after the decal paints, fit this target.
    const QRhiTexture::Format depthFormat = depth->format();
    if (!m_decalTarget || color != m_decalColor || m_decalDepth->pixelSize() != size ||
        m_decalDepth->format() != depthFormat) {
        m_depthCopyPipeline.reset();
        m_decalTarget.reset();
        m_decalDescriptor.reset();
        if (!m_decalDepth || m_decalDepth->format() != depthFormat)
            m_decalDepth.reset(rhi->newTexture(depthFormat, size, 1, QRhiTexture::RenderTarget));
        else
            m_decalDepth->setPixelSize(size);
        if (!m_decalDepth->create())
            return false;
        QRhiTextureRenderTargetDescription description{QRhiColorAttachment(color)};
        description.setDepthTexture(m_decalDepth.get());
        m_decalTarget.reset(rhi->newTextureRenderTarget(
            description, QRhiTextureRenderTarget::PreserveColorContents));
        m_decalDescriptor.reset(m_decalTarget->newCompatibleRenderPassDescriptor());
        m_decalTarget->setRenderPassDescriptor(m_decalDescriptor.get());
        if (!m_decalTarget->create())
            return false;
        m_decalColor = color;
    }
    if (!m_depthSampler) {
        m_depthSampler.reset(rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest,
                                             QRhiSampler::None, QRhiSampler::ClampToEdge,
                                             QRhiSampler::ClampToEdge));
        if (!m_depthSampler->create())
            return false;
    }
    if (!m_depthCopyBindings || depth != m_decalSource) {
        m_depthCopyBindings.reset(rhi->newShaderResourceBindings());
        m_depthCopyBindings->setBindings({QRhiShaderResourceBinding::sampledTexture(
            0, QRhiShaderResourceBinding::FragmentStage, depth, m_depthSampler.get())});
        if (!m_depthCopyBindings->create())
            return false;
        m_decalSource = depth;
        m_depthCopyPipeline.reset();
    }
    if (!m_depthCopyPipeline) {
        const QShader vert = loadShader("depth_copy.vert");
        const QShader frag = loadShader("depth_copy.frag");
        if (!vert.isValid() || !frag.isValid())
            return false;
        m_depthCopyPipeline.reset(rhi->newGraphicsPipeline());
        m_depthCopyPipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
        m_depthCopyPipeline->setVertexInputLayout({});
        m_depthCopyPipeline->setShaderResourceBindings(m_depthCopyBindings.get());
        m_depthCopyPipeline->setRenderPassDescriptor(m_decalDescriptor.get());
        // Every pixel's depth, the color left alone.
        m_depthCopyPipeline->setDepthTest(true);
        m_depthCopyPipeline->setDepthOp(QRhiGraphicsPipeline::Always);
        m_depthCopyPipeline->setDepthWrite(true);
        QRhiGraphicsPipeline::TargetBlend blend;
        blend.colorWrite = QRhiGraphicsPipeline::ColorMask();
        m_depthCopyPipeline->setTargetBlends({blend});
        if (!m_depthCopyPipeline->create())
            return false;
    }
    return true;
}

void GlobeRenderer::writeSkyUniforms(QRhiResourceUpdateBatch *updates, const FrameInput &input,
                                     QRhi *rhi)
{
    const CameraView &v = input.view;
    const double aspect = v.aspect();
    const double tanY = std::tan(0.5 * v.fieldOfView * kDegree);
    const double tanX = tanY * aspect;
    const Vec3d right = v.right();
    const double altitude = std::max(input.eyeAltitude, 0.0);

    float u[kSkyUniformBytes / sizeof(float)] = {};
    if (input.globe) {
        putVec4(u, sphereUnits(v.eye), v.orthographic ? 1.0 : 0.0);
        if (v.orthographic) {
            putVec4(u + 4, sphereUnits(right * (v.halfHeight * aspect)), 0.0);
            putVec4(u + 8, sphereUnits(v.up * v.halfHeight), 0.0);
        } else {
            putVec4(u + 4, sphereUnits(right * tanX), 0.0);
            putVec4(u + 8, sphereUnits(v.up * tanY), 0.0);
        }
        putVec4(u + 12, sphereUnits(v.forward), orbitLook(input));
    }
    putVec4(u + 16, right * tanX, rhi->isYUpInNDC() ? 1.0 : -1.0);
    putVec4(u + 20, v.up * tanY, input.globe ? 0.0 : 1.0);
    const double dip =
        input.globe ? std::acos(GeoFrame::kSemiMajor / (GeoFrame::kSemiMajor + altitude)) : 0.0;
    const Vec3d topRay = (v.forward + v.up * tanY).normalized();
    const double topElevation = std::asin(std::clamp(topRay.dot(input.zenith), -1.0, 1.0)) + dip;
    putVec4(u + 24, v.forward, topElevation);
    putVec4(u + 28, input.zenith, dip);
    const double dpr = input.devicePixelRatio;
    const double deviceHeight = std::max(1.0, v.viewport.height() * dpr);
    putVec4(u + 32, v.viewport.width() * dpr, deviceHeight, 2.0 * tanY / deviceHeight, dpr);
    // R30's sun in world space (its disc and glow): east-north-up at the eye, as the passes take it.
    {
        const Vec3d up = input.zenith;
        Vec3d north = input.globe ? Vec3d(0.0, 0.0, 1.0) - up * up.z : Vec3d(0.0, 1.0, 0.0);
        if (north.length() < 1e-9)
            north = Vec3d(0.0, 1.0, 0.0);
        north = north.normalized();
        const Vec3d east = north.cross(up);
        const Vec3d local = sunDirection(input);
        putVec4(u + 36, east * local.x + north * local.y + up * local.z, 1.0);
    }
    updates->updateDynamicBuffer(m_skyUniforms.get(), 0, kSkyUniformBytes, u);
    u[11] = 1.0f; // upS.w: the haze line pass
    updates->updateDynamicBuffer(m_skyUniforms.get(), m_skyStride, kSkyUniformBytes, u);
}

bool GlobeRenderer::render(QRhi *rhi, QRhiCommandBuffer *commands, QRhiRenderTarget *target,
                           const FrameInput &input, QRhiResourceUpdateBatch *updates)
{
    if (!rhi || !commands || !target)
        return false;
    if (rhi != m_rhi) {
        release();
        m_rhi = rhi;
    }
    if (!ensureResources(target->renderPassDescriptor()))
        return false;

    const auto started = std::chrono::steady_clock::now();
    ++m_frame;
    m_stats = Stats{};
    if (!updates)
        updates = rhi->nextResourceUpdateBatch();

    if (!m_gridUploaded) {
        const int n = kGridSize;
        std::vector<float> vertices;
        vertices.reserve(size_t(n * n + 4 * n) * 3);
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i)
                vertices.insert(vertices.end(), {float(i) / (n - 1), float(j) / (n - 1), 0.0f});
        // The skirt ring: the four edges again, lowered by the shader.
        const auto edgePoint = [n](int edge, int k) -> std::pair<int, int> {
            switch (edge) {
            case 0:
                return {k, 0}; // north
            case 1:
                return {n - 1, k}; // east
            case 2:
                return {n - 1 - k, n - 1}; // south
            default:
                return {0, n - 1 - k}; // west
            }
        };
        for (int edge = 0; edge < 4; ++edge)
            for (int k = 0; k < n; ++k) {
                const auto [i, j] = edgePoint(edge, k);
                vertices.insert(vertices.end(), {float(i) / (n - 1), float(j) / (n - 1), 1.0f});
            }
        std::vector<quint32> indices;
        indices.reserve(m_gridIndexCount);
        for (int j = 0; j + 1 < n; ++j)
            for (int i = 0; i + 1 < n; ++i) {
                const quint32 a = quint32(j * n + i);
                const quint32 b = a + 1;
                const quint32 c = a + quint32(n);
                const quint32 d = c + 1;
                indices.insert(indices.end(), {a, c, b, b, c, d});
            }
        for (int edge = 0; edge < 4; ++edge)
            for (int k = 0; k + 1 < n; ++k) {
                const auto [i0, j0] = edgePoint(edge, k);
                const auto [i1, j1] = edgePoint(edge, k + 1);
                const quint32 top0 = quint32(j0 * n + i0);
                const quint32 top1 = quint32(j1 * n + i1);
                const quint32 skirt0 = quint32(n * n + edge * n + k);
                const quint32 skirt1 = skirt0 + 1;
                indices.insert(indices.end(), {top0, skirt0, top1, top1, skirt0, skirt1});
            }
        updates->uploadStaticBuffer(m_gridVertices.get(), vertices.data());
        updates->uploadStaticBuffer(m_gridIndices.get(), indices.data());
        // Slot 0: transparent, for tiles with no image yet.
        QImage clear(kTileImageSize, kTileImageSize, QImage::Format_RGBA8888_Premultiplied);
        clear.fill(Qt::transparent);
        const auto empty = TileImage::fromImage(clear);
        QVarLengthArray<QRhiTextureUploadEntry, 16> entries;
        for (int level = 0; level < int(empty->levels.size()); ++level)
            entries.append(QRhiTextureUploadEntry(
                0, level, QRhiTextureSubresourceUploadDescription(empty->levels[size_t(level)])));
        QRhiTextureUploadDescription description;
        description.setEntries(entries.cbegin(), entries.cend());
        updates->uploadTexture(m_imagery.get(), description);
        // Mask slot 0: nothing masked (P5.3).
        const std::vector<quint8> noMask(size_t(kTileImageSize) * kTileImageSize, 0);
        updates->uploadTexture(
            m_masks.get(),
            QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                0, 0,
                QRhiTextureSubresourceUploadDescription(noMask.data(), quint32(noMask.size())))));
        // Height slot 0: zeros, the ellipsoid (P3).
        const std::vector<float> zeros(size_t(kHeightTileBytes / sizeof(float)), 0.0f);
        updates->uploadTexture(
            m_heights.get(),
            QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                0, 0, QRhiTextureSubresourceUploadDescription(zeros.data(), kHeightTileBytes))));
        m_gridUploaded = true;
    }
    if (m_heightProvider && m_heightProvider->revision() != m_heightRevision) {
        m_heightRevision = m_heightProvider->revision();
        m_heightSlots.resize(1);
        m_heightSlotOfTile.clear();
    }
    // I3b: the ground decal reads the bed images' array; made when it is first wanted. Owner
    // 2026-12-12: the images over the mesh likewise, when a layer first lies above it.
    if (input.meshBedGround && input.globe && !m_bedImagery &&
        !ensureSideImagery(m_bedImagery, rhi, updates))
        return false;
    if (input.imageryOverMesh && input.globe && !m_overImagery &&
        !ensureSideImagery(m_overImagery, rhi, updates))
        return false;

    // A new imagery revision (owner 2026-12-09, "the ground blinks each step": a drape's next
    // step) keeps the slots: each draws its now stale image until the tile's new one is ready and
    // replaces it in place, instead of the bare surface while the new images are composed.
    if (m_provider)
        m_providerRevision = m_provider->revision();

    // Pass 2 helper: puts a ready image on the GPU, under the frame's budget; into \p into when
    // given (a stale slot of the tile), else a new slot.
    const auto upload = [&](const TileId &tile, bool request, int into = -1) -> int {
        if (!m_provider)
            return -1;
        const auto image = m_provider->tileImage(tile, request);
        if (!image)
            return -1; // The provider signals when it arrives.
        if (m_stats.uploadBytes >= kUploadBytesPerFrame) {
            m_stats.pending = true; // Ready; the next frame uploads it.
            return -1;
        }
        const int slot = into >= 0 ? into : allocateSlot(tile);
        if (slot < 0)
            return -1;
        m_slots[size_t(slot)].revision = m_providerRevision;
        QVarLengthArray<QRhiTextureUploadEntry, 16> entries;
        for (int level = 0; level < int(image->levels.size()); ++level)
            entries.append(QRhiTextureUploadEntry(
                slot, level,
                QRhiTextureSubresourceUploadDescription(image->levels[size_t(level)])));
        QRhiTextureUploadDescription description;
        description.setEntries(entries.cbegin(), entries.cend());
        updates->uploadTexture(m_imagery.get(), description);
        ++m_stats.uploads;
        for (const QImage &level : image->levels)
            m_stats.uploadBytes += level.sizeInBytes();
        // P5.3: the slot's terrain mask, cleared where the tile carries none.
        if (image->mask.isNull()) {
            static const std::vector<quint8> noMask(size_t(kTileImageSize) * kTileImageSize, 0);
            updates->uploadTexture(m_masks.get(),
                                   QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                                       slot, 0,
                                       QRhiTextureSubresourceUploadDescription(
                                           noMask.data(), quint32(noMask.size())))));
        } else {
            updates->uploadTexture(
                m_masks.get(),
                QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                    slot, 0,
                    QRhiTextureSubresourceUploadDescription(image->mask.constBits(),
                                                            quint32(image->mask.sizeInBytes())))));
            m_stats.uploadBytes += image->mask.sizeInBytes();
        }
        // I3b: the slot's bed image, the tiles' where the tile has none of its own.
        if (m_bedImagery)
            uploadChain(updates, m_bedImagery.get(), slot,
                        image->bedLevels.empty() ? image->levels : image->bedLevels,
                        &m_stats.uploadBytes);
        // Owner 2026-12-12: the slot's image over the mesh, transparent where the tile has none
        // (a stale slot then shows nothing over the mesh while its new image is composed).
        if (m_overImagery)
            uploadChain(updates, m_overImagery.get(), slot,
                        image->overLevels.empty() ? transparentTile().levels : image->overLevels,
                        &m_stats.uploadBytes);
        return slot;
    };

    // P3 helper: puts a ready height tile on the GPU; a few dozen a frame. A slot whose tile
    // waited for online terrain is asked for until the whole tile takes its place.
    int heightUploads = 0;
    const auto uploadHeights = [&](const TileId &tile, bool request,
                                   std::shared_ptr<const HeightTile> &heights) -> int {
        if (!m_heightProvider)
            return -1;
        int slot = heightSlotFor(tile);
        if (slot >= 0 && !m_heightSlots[size_t(slot)].waiting)
            return slot;
        heights = m_heightProvider->heightTile(tile, request);
        if (!heights || (slot >= 0 && heights->waiting))
            return slot;
        if (heightUploads >= kHeightUploadsPerFrame) {
            m_stats.pending = true;
            return slot;
        }
        if (slot < 0)
            slot = allocateHeightSlot(tile);
        if (slot < 0)
            return -1;
        m_heightSlots[size_t(slot)].waiting = heights->waiting;
        updates->uploadTexture(m_heights.get(),
                               QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                                   slot, 0,
                                   QRhiTextureSubresourceUploadDescription(heights->texels.data(),
                                                                           kHeightTileBytes))));
        ++heightUploads;
        ++m_stats.uploads;
        m_stats.uploadBytes += kHeightTileBytes;
        return slot;
    };

    // The tiles and the image each draws.
    struct Draw {
        TileId tile;
        TileId imageTile;
        int slot = 0;
        TileId heightTile;
        int heightSlot = 0;
        std::shared_ptr<const HeightTile> heights;
    };
    std::vector<Draw> draws;
    if (input.globe) {
        const double maxEdge = kMaxTileEdgePixels / std::max(input.devicePixelRatio, 0.5);
        // P4.1: the selection takes the terrain's raised surface (exaggerated about the base); at
        // least the base, the datum plane the tiles draw where they have no height.
        double raised = std::max(
            input.baseHeight,
            m_heightProvider
                ? input.baseHeight +
                      (m_heightProvider->maxCachedHeight() - input.baseHeight) * input.exaggeration
                : input.baseHeight);
        // 2026-12-15: the ground decal paints the mesh bed from the tiles' prisms, so a tile
        // culled against the plane leaves the bed above it unpainted (the owner's imagery seen
        // "through the cells" at the view's foot): the selection reaches up to the bed's top.
        if (input.meshBedGround || input.imageryOverMesh)
            raised = std::max(raised, input.meshBedTop);
        const TilePyramid::Selection selection = TilePyramid::select(
            input.view, maxEdge, TilePyramid::kMaxZoom, kMaxTiles, std::max(0.0, raised));
        m_stats.tilesSelected = int(selection.tiles.size());
        m_stats.budgetReached = selection.budgetReached;
        const int dataZoom =
            m_provider ? std::clamp(m_provider->maxDataZoom(), 0, TilePyramid::kMaxZoom) : -1;
        const int heightZoom =
            m_heightProvider ? std::min(m_heightProvider->maxDataZoom(), TilePyramid::kMaxZoom)
                             : -1;
        if (heightZoom >= 0) {
            // The deepest height level's texel spacing at the target, against a device pixel.
            const GeoPoint at = GeoFrame::geodeticFromEcef(input.target);
            m_stats.heightTexelMeters =
                2.0 * kPi * GeoFrame::kSemiMajor * std::cos(at.lat * kDegree) /
                double(TilePyramid::tilesAcross(heightZoom)) / double(kGridSize - 1);
            const double devicePixels =
                std::max(input.view.viewport.height() * input.devicePixelRatio, 1.0);
            const double pixelMeters = input.view.orthographic
                                           ? 2.0 * input.view.halfHeight / devicePixels
                                           : 2.0 * input.range *
                                                 std::tan(0.5 * input.view.fieldOfView * kDegree) /
                                                 devicePixels;
            m_stats.heightTexelsPerPixel = pixelMeters / std::max(m_stats.heightTexelMeters, 1e-9);
        }
        for (const TileId &tile : selection.tiles) {
            Draw d{tile, tile, 0, tile, 0, nullptr};
            if (heightZoom >= 0) {
                const TileId wanted = ancestorAt(tile, heightZoom);
                int slot = uploadHeights(wanted, true, d.heights);
                TileId source = wanted;
                // Parent while loading: an ancestor already sampled (never asked for).
                while (slot < 0 && source.z > 0) {
                    source = TilePyramid::parent(source);
                    slot = uploadHeights(source, false, d.heights);
                }
                if (slot >= 0) {
                    m_heightSlots[size_t(slot)].lastFrame = m_frame;
                    d.heightSlot = slot;
                    d.heightTile = source;
                    if (!d.heights)
                        d.heights = m_heightProvider->heightTile(source, false);
                    if (source == wanted)
                        ++m_stats.heightTilesOwn;
                    else
                        ++m_stats.heightTilesAncestor;
                } else {
                    d.heights.reset();
                }
            }
            if (dataZoom >= 0) {
                TileId wanted = tile;
                while (wanted.z > dataZoom)
                    wanted = TilePyramid::parent(wanted);
                int slot = slotFor(wanted);
                if (slot >= 0 && m_slots[size_t(slot)].revision != m_providerRevision)
                    upload(wanted, true, slot); // stale: replaced once the new image is ready
                if (slot < 0)
                    slot = upload(wanted, true);
                TileId source = wanted;
                // Parent while loading: the nearest ancestor that has, or can get, an image now.
                while (slot < 0 && source.z > 0) {
                    source = TilePyramid::parent(source);
                    slot = slotFor(source);
                    if (slot < 0)
                        slot = upload(source, source.z <= 3);
                }
                if (slot >= 0) {
                    m_slots[size_t(slot)].lastFrame = m_frame;
                    d.slot = slot;
                    d.imageTile = source;
                    if (source == wanted)
                        ++m_stats.tilesOwnImage;
                    else
                        ++m_stats.tilesAncestor;
                } else {
                    ++m_stats.tilesBare;
                }
            } else {
                ++m_stats.tilesBare;
            }
            draws.push_back(d);
        }
        for (int i = 0; i < int(draws.size()); ++i)
            writeTileUniforms(updates, i, draws[size_t(i)].tile, draws[size_t(i)].slot,
                              draws[size_t(i)].imageTile, draws[size_t(i)].heightSlot,
                              draws[size_t(i)].heightTile, draws[size_t(i)].heights.get(), input);
    } else {
        // The flat frame: one ground plane under the target, its center on a grid line.
        const double half = 100.0 * std::max(input.range, std::max(input.eyeAltitude, 1.0));
        Vec3d center{input.target.x, input.target.y, 0.0};
        if (input.gridStep > 0.0) {
            center.x = std::round(center.x / input.gridStep) * input.gridStep;
            center.y = std::round(center.y / input.gridStep) * input.gridStep;
        }
        float u[kTileUniformBytes / sizeof(float)] = {};
        const Mat4d view = input.view.viewMatrix();
        const Mat4d projection = input.view.projectionMatrix(
            DepthConvention::Reversed, rhi->isClipDepthZeroToOne(), !rhi->isYUpInNDC());
        const Mat4d model = Mat4d::translation(center);
        putMatrix(u, (projection * view * model).toFloat());
        putMatrix(u + 16, (view * model).toFloat());
        putVec4(u + 32, 2.0 * half, 2.0 * half, 1.0, 0.0);
        putVec4(u + 36, 0.0, 1.0, 0.0, 1.0);
        putVec4(u + 40, 0.0, 0.0, 1.0, 1.0);
        putVec4(u + 44, 0.0, 0.0, 0.0, 0.0);
        putVec4(u + 48, 0.0, 0.0, 1.0, 0.0);
        updates->updateDynamicBuffer(m_tileUniforms.get(), 0, kTileUniformBytes, u);
        draws.push_back(Draw{});
        m_stats.tilesSelected = 1;
        m_stats.tilesBare = 1;
    }
    if (m_provider)
        m_provider->endFrame();
    if (m_heightProvider)
        m_heightProvider->endFrame();
    writeFrameUniforms(updates, input, rhi);
    writeSkyUniforms(updates, input, rhi);

    const QSize pixels = target->pixelSize();
    // Owner 2026-12-10 (M5): a pass that paints the ground per pixel (the 2D mesh on the terrain)
    // reads the terrain's depth as a texture: the target's, when it has one and a pass asks, in
    // a second render pass whose own depth starts as its copy (a texture is not read while it is
    // attached).
    // Owner 2026-12-10 (imagery on the Ground): with the 2D mesh bed the Ground, the ground's
    // color and imagery are such a pass of the renderer's own (globe_tile_decal.frag), on the
    // globe, with or without a basemap: the skirt under the mesh is ground, as the terrain is.
    const bool groundDecalWanted = input.meshBedGround && input.globe;
    // Owner 2026-12-12 (the layer tree's order counts): the imagery above the mesh in the tree is
    // painted onto the ground after the mesh's cells, by the same pipeline in its over mode.
    const bool overWanted = input.imageryOverMesh && input.globe && m_overImagery != nullptr;
    QRhiTexture *terrainDepth = nullptr;
    if (target->resourceType() == QRhiResource::TextureRenderTarget && target->sampleCount() <= 1 &&
        (groundDecalWanted || overWanted ||
         std::any_of(m_passes.cbegin(), m_passes.cend(),
                     [](const std::unique_ptr<ScenePass> &pass) { return pass->wantsDecal(); }))) {
        const QRhiTextureRenderTargetDescription &description =
            static_cast<QRhiTextureRenderTarget *>(target)->description();
        QRhiTexture *color = description.colorAttachmentCount() > 0
                                 ? description.colorAttachmentAt(0)->texture()
                                 : nullptr;
        if (color && description.depthTexture() &&
            ensureDecalTarget(color, description.depthTexture()))
            terrainDepth = description.depthTexture();
    }
    FrameContext frame{input, target->renderPassDescriptor(), target->sampleCount(), pixels};
    frame.terrainDepth = terrainDepth;
    frame.decalDescriptor = terrainDepth ? m_decalDescriptor.get() : nullptr;
    frame.decalStencil =
        terrainDepth && m_decalStencilWanted && m_decalDepth->format() == QRhiTexture::D32FS8;
    frame.groundDecal = groundDecalWanted && terrainDepth;
    const bool overDecal = overWanted && terrainDepth;
    if ((frame.groundDecal || overDecal) && !ensureGroundDecal(terrainDepth))
        return false;
    std::vector<ScenePass *> recording;
    for (const auto &pass : m_passes)
        if (pass->prepare(rhi, updates, frame))
            recording.push_back(pass.get());
    // P4.8 (R27): passes that draw into targets of their own first; their draws need the
    // frame's uploads, so those are committed here instead of with the scene's pass.
    if (std::any_of(recording.cbegin(), recording.cend(),
                    [](const ScenePass *pass) { return pass->drawsBefore(); })) {
        commands->resourceUpdate(updates);
        updates = nullptr;
        for (ScenePass *pass : recording)
            if (pass->drawsBefore())
                pass->recordBefore(commands, frame);
    }
    commands->beginPass(target, QColor(0x04, 0x0a, 0x12), {0.0f, 0}, updates);
    const QRhiViewport viewport(0, 0, float(pixels.width()), float(pixels.height()));

    // Pass 10: the sky, behind everything.
    commands->setGraphicsPipeline(m_skyPipeline.get());
    commands->setViewport(viewport);
    {
        const QRhiCommandBuffer::DynamicOffset offset(0, 0);
        commands->setShaderResources(m_skyBindings.get(), 1, &offset);
    }
    commands->draw(3);

    // Pass 3: the terrain.
    commands->setGraphicsPipeline(m_tilePipeline.get());
    commands->setViewport(viewport);
    const QRhiCommandBuffer::VertexInput vertexInput(m_gridVertices.get(), 0);
    for (int i = 0; i < int(draws.size()); ++i) {
        const QRhiCommandBuffer::DynamicOffset offset(0, quint32(i) * m_tileStride);
        commands->setShaderResources(m_tileBindings.get(), 1, &offset);
        commands->setVertexInput(0, 1, &vertexInput, m_gridIndices.get(), 0,
                                 QRhiCommandBuffer::IndexUInt32);
        commands->drawIndexed(m_gridIndexCount);
    }

    // Owner 2026-12-10 (M5): the ground decal. The terrain's depth is complete: the frame goes on
    // in the decal target (the same color, a depth of its own that starts as a copy of the
    // terrain's), where the decal passes read the terrain's depth texture, no longer attached, to
    // paint the ground under each pixel; everything else then draws over them as before (the
    // pipelines built against the frame's descriptor fit: the same formats).
    const bool decal =
        terrainDepth && (frame.groundDecal || overDecal ||
                         std::any_of(recording.cbegin(), recording.cend(),
                                     [](const ScenePass *pass) { return pass->drawsDecal(); }));
    if (decal) {
        // Owner 2026-12-10 (W): what is part of the ground (the 2D mesh at its bed) draws into
        // the terrain's depth first, so the decals paint onto it too; under the imagery decal its
        // depth alone, its colors after the imagery.
        for (ScenePass *pass : recording)
            if (pass->drawsUnderDecal()) {
                if (frame.groundDecal)
                    pass->recordGround(commands, frame);
                else
                    pass->record(commands, frame);
            }
        commands->endPass();
        commands->beginPass(m_decalTarget.get(), QColor(), {0.0f, 0});
        commands->setGraphicsPipeline(m_depthCopyPipeline.get());
        commands->setViewport(viewport);
        commands->setShaderResources(m_depthCopyBindings.get());
        commands->draw(3);
        if (frame.groundDecal) {
            // Owner 2026-12-10 (imagery on the Ground): each tile paints the ground's color and
            // its image (slot 0, transparent, without one) onto the ground under its prism
            // (globe_tile_decal.vert: 36 vertices).
            commands->setGraphicsPipeline(m_groundDecalPipeline.get());
            commands->setViewport(viewport);
            for (int i = 0; i < int(draws.size()); ++i) {
                const QRhiCommandBuffer::DynamicOffset offset(0, quint32(i) * m_tileStride);
                commands->setShaderResources(m_groundDecalBindings.get(), 1, &offset);
                commands->draw(36);
            }
            m_stats.groundDecal = true;
            for (ScenePass *pass : recording)
                if (pass->drawsUnderDecal())
                    pass->record(commands, frame);
        }
        // Owner 2026-12-12: the imagery over the mesh, once, right after the mesh's paint (its
        // decal; or, when its cells drew as part of the ground above, before the first decal pass
        // after it), so it covers the cells and nothing drawn later.
        bool overDrawn = !overDecal;
        const auto drawOver = [&] {
            if (overDrawn)
                return;
            overDrawn = true;
            commands->setGraphicsPipeline(m_groundDecalPipeline.get());
            commands->setViewport(viewport);
            for (int i = 0; i < int(draws.size()); ++i) {
                const QRhiCommandBuffer::DynamicOffset offset(0, quint32(i) * m_tileStride);
                commands->setShaderResources(m_overDecalBindings.get(), 1, &offset);
                commands->draw(36);
            }
            m_stats.overDecal = true;
        };
        for (ScenePass *pass : recording)
            if (pass->drawsDecal()) {
                if (m_overAnchor && pass != m_overAnchor)
                    drawOver();
                pass->recordDecal(commands, frame);
                if (pass == m_overAnchor)
                    drawOver();
            }
        drawOver();
        m_stats.decal = true;
    }

    // The added passes: the network (P4a), later the mesh and the particles.
    for (ScenePass *pass : recording)
        if (!(decal && pass->drawsUnderDecal()))
            pass->record(commands, frame);

    // The haze line on the horizon, over the terrain.
    commands->setGraphicsPipeline(m_hazePipeline.get());
    commands->setViewport(viewport);
    {
        const QRhiCommandBuffer::DynamicOffset offset(0, m_skyStride);
        commands->setShaderResources(m_skyBindings.get(), 1, &offset);
    }
    commands->draw(3);
    commands->endPass();
    const auto finished = std::chrono::steady_clock::now();
    m_stats.recordMs = std::chrono::duration<double, std::milli>(finished - started).count();
    m_stats.gpuMs = commands->lastCompletedGpuTime() * 1000.0;
    m_stats.finishedAtNs =
        std::chrono::duration_cast<std::chrono::nanoseconds>(finished.time_since_epoch()).count();
    return true;
}

} // namespace openswmmvis::scene
