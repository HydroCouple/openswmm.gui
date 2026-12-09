/**
 * @file      meshpass.cpp
 * @brief     The 2D mesh's QRhi pass: cells in their result colors, edges, selection, lighting.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/meshpass.h"

#include "scene/geoframe.h"
#include "scene/scenecameramodel.h"

#include <QFile>

#include <rhi/qrhi.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace openswmmvis::scene
{

namespace
{

constexpr quint32 kVertexBytes = sizeof(MeshVertex);
constexpr quint32 kUniformBytes = 2 * 64 + 9 * 16; ///< mesh_cells.vert's Mesh block.

QShader loadShader(const char *name)
{
    QFile file(QStringLiteral(":/scene/shaders/%1.qsb").arg(QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader();
}

/*! \brief Premultiplied source over the target, as the network and the haze. */
QRhiGraphicsPipeline::TargetBlend premultipliedOver()
{
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::One;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    return blend;
}

void putColor(float *dst, const QColor &color)
{
    const QColor rgb = color.toRgb();
    dst[0] = float(rgb.redF());
    dst[1] = float(rgb.greenF());
    dst[2] = float(rgb.blueF());
    dst[3] = float(rgb.alphaF());
}

} // namespace

const QColor MeshPass::kSelectionFill(0, 200, 255, 110);
const QColor MeshPass::kSelectionEdge(255, 215, 0, 235);

MeshPass::MeshPass() = default;

MeshPass::~MeshPass()
{
    release();
}

void MeshPass::setMesh(std::shared_ptr<const MeshSnapshot> mesh)
{
    m_mesh = std::move(mesh);
}

void MeshPass::setColors(std::shared_ptr<const MeshColorsSnapshot> colors)
{
    m_colors = std::move(colors);
}

void MeshPass::setSelection(std::shared_ptr<const MeshSelectionSnapshot> selection)
{
    m_selection = std::move(selection);
}

void MeshPass::setEdgeStyle(double widthPixels, const QColor &color)
{
    m_edgeWidth = std::max(0.0, widthPixels);
    m_edgeColor = color;
}

void MeshPass::release()
{
    m_pipeline.reset();
    m_bindings.reset();
    m_vertices.reset();
    m_uniforms.reset();
    m_colorTexture.reset();
    m_flagTexture.reset();
    m_edgeColorTexture.reset();
    m_edgeWidthTexture.reset();
    m_sampler.reset();
    m_geometryRevision = 0;
    m_colorsRevision = 0;
    m_selectionRevision = 0;
    m_descriptor = nullptr;
    m_descriptorFormat.clear();
    m_sampleCount = 0;
    m_textureRows = 0;
    m_textureCells = 0;
    m_edgeTextureRows = 0;
    m_edgeTextureEdges = 0;
    m_perEdge = false;
    m_uniformStride = 0;
    m_uniformSlots = 0;
    m_bindingsChanged = false;
    m_ranges.clear();
    m_vertexCount = 0;
    m_cellVertexCount = 0;
    m_draw = false;
    m_rhi = nullptr;
}

bool MeshPass::prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame)
{
    m_stats = Stats();
    m_draw = false;
    if (rhi != m_rhi) {
        release();
        m_rhi = rhi;
    }
    if (!m_mesh || m_mesh->chunks.empty())
        return true;
    if (!rhi || !updates || !frame.descriptor)
        return false;
    if (!ensureGeometry(rhi, updates) || !ensureTextures(rhi, updates) || !ensureUniforms(rhi) ||
        !ensurePipeline(rhi, frame))
        return false;
    writeUniforms(rhi, updates, frame);
    m_stats.chunks = int(m_ranges.size());
    m_stats.triangles = int(m_cellVertexCount / 3);
    m_stats.skirtTriangles = int((m_vertexCount - m_cellVertexCount) / 3);
    m_draw = m_vertexCount > 0;
    return true;
}

bool MeshPass::ensureGeometry(QRhi *rhi, QRhiResourceUpdateBatch *updates)
{
    if (m_vertices && m_geometryRevision == m_mesh->revision)
        return true;
    m_geometryRevision = 0;
    m_vertices.reset();
    m_ranges.clear();
    std::vector<MeshVertex> vertices;
    vertices.reserve(m_mesh->vertexCount());
    const auto append = [&](const std::vector<MeshChunk> &chunks) {
        for (const MeshChunk &chunk : chunks) {
            Range range;
            range.anchor = chunk.anchor;
            range.firstVertex = quint32(vertices.size());
            range.vertices = quint32(chunk.vertices.size());
            vertices.insert(vertices.end(), chunk.vertices.cbegin(), chunk.vertices.cend());
            m_ranges.push_back(range);
        }
    };
    append(m_mesh->chunks);
    m_cellVertexCount = quint32(vertices.size());
    append(m_mesh->skirt); // P5.3: the walls draw as more cell triangles
    m_vertexCount = quint32(vertices.size());
    if (m_vertexCount == 0) {
        m_geometryRevision = m_mesh->revision;
        return true;
    }
    m_vertices.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                    m_vertexCount * kVertexBytes));
    if (!m_vertices->create())
        return false;
    updates->uploadStaticBuffer(m_vertices.get(), vertices.data());
    m_geometryRevision = m_mesh->revision;
    m_stats.uploadedGeometry = true;
    return true;
}

bool MeshPass::ensureTextures(QRhi *rhi, QRhiResourceUpdateBatch *updates)
{
    const int cells = std::max(1, m_mesh->cellCount);
    const int rows = (cells + kCellTextureWidth - 1) / kCellTextureWidth;
    if (!m_sampler) {
        m_sampler.reset(rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest,
                                        QRhiSampler::None, QRhiSampler::ClampToEdge,
                                        QRhiSampler::ClampToEdge));
        if (!m_sampler->create())
            return false;
    }
    if (!m_colorTexture || !m_flagTexture || rows != m_textureRows || cells != m_textureCells) {
        m_colorTexture.reset(rhi->newTexture(QRhiTexture::RGBA8, QSize(kCellTextureWidth, rows)));
        m_flagTexture.reset(rhi->newTexture(QRhiTexture::R8, QSize(kCellTextureWidth, rows)));
        if (!m_colorTexture->create() || !m_flagTexture->create())
            return false;
        m_textureRows = rows;
        m_textureCells = cells;
        m_colorsRevision = 0;
        m_selectionRevision = 0;
        m_bindingsChanged = true;
    }
    // C6b: the per-edge strokes, one texel per edge of the mesh (one row at least, so the
    // bindings always hold a texture); read only while the colors carry them (mesh.edge.w).
    const int edges = std::max(1, int(m_mesh->edgeSlopes.size()));
    const int edgeRows = (edges + kCellTextureWidth - 1) / kCellTextureWidth;
    if (!m_edgeColorTexture || !m_edgeWidthTexture || edgeRows != m_edgeTextureRows ||
        edges != m_edgeTextureEdges) {
        m_edgeColorTexture.reset(
            rhi->newTexture(QRhiTexture::RGBA8, QSize(kCellTextureWidth, edgeRows)));
        m_edgeWidthTexture.reset(
            rhi->newTexture(QRhiTexture::R32F, QSize(kCellTextureWidth, edgeRows)));
        if (!m_edgeColorTexture->create() || !m_edgeWidthTexture->create())
            return false;
        m_edgeTextureRows = edgeRows;
        m_edgeTextureEdges = edges;
        m_colorsRevision = 0;
        m_bindingsChanged = true;
    }
    const std::size_t texelCount = std::size_t(kCellTextureWidth) * std::size_t(rows);
    const bool colorsFit = m_colors && m_colors->cellCount == m_mesh->cellCount &&
                           m_colors->colors.size() >= std::size_t(m_mesh->cellCount);
    const quint64 wantColors = colorsFit ? m_colors->revision : 0;
    if (wantColors != m_colorsRevision || !colorsFit) {
        std::vector<quint32> texels(texelCount, 0u);
        if (colorsFit)
            std::copy_n(m_colors->colors.cbegin(), std::size_t(m_mesh->cellCount), texels.begin());
        updates->uploadTexture(
            m_colorTexture.get(),
            QRhiTextureUploadEntry(0, 0,
                                   QRhiTextureSubresourceUploadDescription(
                                       texels.data(), quint32(texels.size() * sizeof(quint32)))));
        // C6b: the edge strokes travel with the colors; without any, the flag goes off (the
        // textures are rewritten only to clear strokes they held).
        const std::size_t edgeCount = m_mesh->edgeSlopes.size();
        const bool edgesFit = colorsFit && edgeCount > 0 &&
                              m_colors->edgeColors.size() == edgeCount &&
                              m_colors->edgeWidths.size() == edgeCount;
        if (edgesFit || m_perEdge) {
            const std::size_t edgeTexels =
                std::size_t(kCellTextureWidth) * std::size_t(m_edgeTextureRows);
            std::vector<quint32> edgeColors(edgeTexels, 0u);
            std::vector<float> edgeWidths(edgeTexels, 0.0f);
            if (edgesFit) {
                std::copy_n(m_colors->edgeColors.cbegin(), edgeCount, edgeColors.begin());
                std::copy_n(m_colors->edgeWidths.cbegin(), edgeCount, edgeWidths.begin());
            }
            updates->uploadTexture(
                m_edgeColorTexture.get(),
                QRhiTextureUploadEntry(
                    0, 0,
                    QRhiTextureSubresourceUploadDescription(
                        edgeColors.data(), quint32(edgeColors.size() * sizeof(quint32)))));
            updates->uploadTexture(
                m_edgeWidthTexture.get(),
                QRhiTextureUploadEntry(
                    0, 0,
                    QRhiTextureSubresourceUploadDescription(
                        edgeWidths.data(), quint32(edgeWidths.size() * sizeof(float)))));
            m_stats.uploadedEdges = true;
        }
        m_perEdge = edgesFit;
        m_colorsRevision = wantColors;
        m_stats.uploadedColors = true;
    }
    m_stats.styledEdges = m_perEdge ? int(m_mesh->edgeSlopes.size()) : 0;
    const bool flagsFit = m_selection && m_selection->cellCount == m_mesh->cellCount &&
                          m_selection->flags.size() >= std::size_t(m_mesh->cellCount);
    const quint64 wantFlags = flagsFit ? m_selection->revision : 0;
    if (wantFlags != m_selectionRevision || !flagsFit) {
        std::vector<quint8> texels(texelCount, 0u);
        if (flagsFit)
            std::copy_n(m_selection->flags.cbegin(), std::size_t(m_mesh->cellCount),
                        texels.begin());
        updates->uploadTexture(m_flagTexture.get(),
                               QRhiTextureUploadEntry(0, 0,
                                                      QRhiTextureSubresourceUploadDescription(
                                                          texels.data(), quint32(texels.size()))));
        m_selectionRevision = wantFlags;
        m_stats.uploadedSelection = true;
    }
    m_stats.selected = flagsFit ? m_selection->selectedCount : 0;
    return true;
}

bool MeshPass::ensureUniforms(QRhi *rhi)
{
    const quint32 needed = quint32(m_ranges.size());
    if (!m_uniforms || m_uniformSlots < needed) {
        m_uniformStride = quint32(rhi->ubufAligned(kUniformBytes));
        m_uniformSlots = std::max<quint32>(needed, 4u);
        m_uniforms.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                        m_uniformSlots * m_uniformStride));
        if (!m_uniforms->create())
            return false;
        m_bindingsChanged = true;
    }
    if (!m_bindings || m_bindingsChanged) {
        m_bindings.reset(rhi->newShaderResourceBindings());
        m_bindings->setBindings(
            {QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                 0,
                 QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
                 m_uniforms.get(), kUniformBytes),
             QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage,
                                                       m_colorTexture.get(), m_sampler.get()),
             QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage,
                                                       m_flagTexture.get(), m_sampler.get()),
             QRhiShaderResourceBinding::sampledTexture(3, QRhiShaderResourceBinding::FragmentStage,
                                                       m_edgeColorTexture.get(), m_sampler.get()),
             QRhiShaderResourceBinding::sampledTexture(4, QRhiShaderResourceBinding::FragmentStage,
                                                       m_edgeWidthTexture.get(), m_sampler.get())});
        if (!m_bindings->create())
            return false;
        m_bindingsChanged = false;
        m_pipeline.reset(); // Built against the bindings' layout.
    }
    return true;
}

bool MeshPass::ensurePipeline(QRhi *rhi, const FrameContext &frame)
{
    const std::vector<quint32> format = [&] {
        const QVector<quint32> f = frame.descriptor->serializedFormat();
        return std::vector<quint32>(f.cbegin(), f.cend());
    }();
    const int sampleCount = std::max(1, frame.sampleCount);
    if (m_pipeline && frame.descriptor == m_descriptor && format == m_descriptorFormat &&
        sampleCount == m_sampleCount)
        return true;
    m_pipeline.reset();
    m_descriptor = frame.descriptor;
    m_descriptorFormat = format;
    m_sampleCount = sampleCount;

    const QShader vert = loadShader("mesh_cells.vert");
    const QShader frag = loadShader("mesh_cells.frag");
    if (!vert.isValid() || !frag.isValid())
        return false;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
    pipeline->setShaderStages({{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
    QRhiVertexInputLayout layout;
    layout.setBindings({{kVertexBytes}});
    layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                          {0, 1, QRhiVertexInputAttribute::UInt, 12},
                          {0, 2, QRhiVertexInputAttribute::UInt3, 16}}); // C6b: the edges
    pipeline->setVertexInputLayout(layout);
    pipeline->setShaderResourceBindings(m_bindings.get());
    pipeline->setRenderPassDescriptor(frame.descriptor);
    pipeline->setSampleCount(sampleCount);
    // The cells stand on the bed among the tiles (reversed depth: nearer is greater) and write
    // their depth, so the network's layer and the haze see them.
    pipeline->setDepthTest(true);
    pipeline->setDepthOp(QRhiGraphicsPipeline::GreaterOrEqual);
    pipeline->setDepthWrite(true);
    pipeline->setCullMode(QRhiGraphicsPipeline::None);
    pipeline->setTargetBlends({premultipliedOver()});
    if (!pipeline->create())
        return false;
    m_pipeline = std::move(pipeline);
    return true;
}

void MeshPass::putDepthBias(float *at, const GlobeRenderer::FrameInput &input)
{
    // As MeshOverlayPass takes its own: relative in perspective, over the range in orthographic.
    const CameraView &view = input.view;
    const double depthRange = std::max(view.farPlane - view.nearPlane, 1e-9);
    at[0] = view.orthographic ? 0.0f : float(kDepthBias);
    at[1] =
        view.orthographic
            ? float(kDepthBias * std::max(input.range, kOrthoBiasShare * depthRange) / depthRange)
            : 0.0f;
}

void MeshPass::writeUniforms(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame)
{
    const GlobeRenderer::FrameInput &input = frame.input;
    const CameraView &view = input.view;
    const bool zeroToOne = rhi->isClipDepthZeroToOne();
    const bool yUp = rhi->isYUpInNDC();
    float block[kUniformBytes / sizeof(float)] = {};
    const QMatrix4x4 projection =
        view.projectionMatrix(DepthConvention::Reversed, zeroToOne, !yUp).toFloat();
    std::memcpy(block + 16, projection.constData(), 64);
    const double dpr = std::max(input.devicePixelRatio, 1e-9);
    block[32] = float(frame.pixelSize.width());
    block[33] = float(frame.pixelSize.height());
    block[34] = float(dpr);
    block[35] = view.orthographic ? 1.0f : 0.0f;
    // The zenith at the view's target in eye space: a level face's normal.
    const Vec3d right = view.right();
    block[36] = float(right.dot(input.zenith));
    block[37] = float(view.up.dot(input.zenith));
    block[38] = float(-view.forward.dot(input.zenith));
    // R30: the sun in eye space, as the network's solids take it; its strength is the hillshade's.
    {
        const Vec3d up = input.zenith;
        Vec3d north = input.globe ? Vec3d(0.0, 0.0, 1.0) - up * up.z : Vec3d(0.0, 1.0, 0.0);
        if (north.length() < 1e-9)
            north = Vec3d(0.0, 1.0, 0.0);
        north = north.normalized();
        const Vec3d east = north.cross(up);
        const Vec3d local = GlobeRenderer::sunDirection(input);
        const Vec3d sun = east * local.x + north * local.y + up * local.z;
        block[40] = float(right.dot(sun));
        block[41] = float(view.up.dot(sun));
        block[42] = float(-view.forward.dot(sun));
        block[43] = input.hillshade ? float(std::clamp(input.shadingStrength, 0.0, 1.0)) : 0.0f;
    }
    block[44] = float(0.5 * m_edgeWidth * dpr);         // edge half width, device px
    block[45] = float(0.5 * kSelectionEdgeWidth * dpr); // selection outline half width
    block[46] = float(kEdgeFadePixels * dpr);           // edges fade under this cell size
    block[47] = m_perEdge ? 1.0f : 0.0f;                // C6b: strokes per edge in the textures
    putColor(block + 48, m_edgeColor);
    putColor(block + 52, kSelectionFill);
    putColor(block + 56, kSelectionEdge);
    putDepthBias(block + 60, input);
    // R38: the sun's brightness, while the sun lights the cells (the hillshade, as block[43]).
    block[64] = input.hillshade ? float(std::max(input.sunBrightness, 0.0)) : 1.0f;
    const Mat4d viewMatrix = view.viewMatrix();
    for (std::size_t c = 0; c < m_ranges.size(); ++c) {
        const QMatrix4x4 viewFromAnchor =
            (viewMatrix * Mat4d::translation(m_ranges[c].anchor)).toFloat();
        std::memcpy(block, viewFromAnchor.constData(), 64);
        updates->updateDynamicBuffer(m_uniforms.get(), quint32(c) * m_uniformStride, kUniformBytes,
                                     block);
    }
}

void MeshPass::record(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    if (!m_draw || !commands)
        return;
    commands->setGraphicsPipeline(m_pipeline.get());
    commands->setViewport(
        QRhiViewport(0.0f, 0.0f, float(frame.pixelSize.width()), float(frame.pixelSize.height())));
    const QRhiCommandBuffer::VertexInput vertexInput(m_vertices.get(), 0);
    for (std::size_t c = 0; c < m_ranges.size(); ++c) {
        if (m_ranges[c].vertices == 0)
            continue;
        const QRhiCommandBuffer::DynamicOffset offset(0, quint32(c) * m_uniformStride);
        commands->setShaderResources(m_bindings.get(), 1, &offset);
        commands->setVertexInput(0, 1, &vertexInput);
        commands->draw(m_ranges[c].vertices, 1, m_ranges[c].firstVertex);
    }
}

} // namespace openswmmvis::scene
