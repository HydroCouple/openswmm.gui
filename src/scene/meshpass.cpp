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
#include <cstddef>
#include <cstring>

namespace openswmmvis::scene
{

namespace
{

constexpr quint32 kVertexBytes = sizeof(MeshVertex);
/// mesh_cells.vert's Mesh block; owner 2026-12-10 (M5): two more matrices and three vectors for
/// the ground decal.
constexpr quint32 kUniformBytes = 2 * 64 + 9 * 16 + 2 * 64 + 3 * 16;
/// Phase D: mesh_field.frag's Field block: mode, limits, below, then the levels and the colors.
constexpr quint32 kFieldBytes = (3 + 2 * MeshPass::kMaxFieldLevels) * 16;
static_assert(offsetof(MeshVertex, triangle) == 28, "mesh_cells.vert reads the triangle at 28");
/// Phase D: the field limits stay finite (a shader built for fast math may take no infinity).
constexpr double kFieldLimit = 1.0e30;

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

/*! \brief Phase D: a premultiplied QRgb as is, channels over 255. */
void putPremultiplied(float *dst, QRgb rgb)
{
    dst[0] = float(qRed(rgb)) / 255.0f;
    dst[1] = float(qGreen(rgb)) / 255.0f;
    dst[2] = float(qBlue(rgb)) / 255.0f;
    dst[3] = float(qAlpha(rgb)) / 255.0f;
}

float fieldLimit(double value)
{
    return float(std::clamp(value, -kFieldLimit, kFieldLimit));
}

/*! \brief mesh_cells.vert's vertex layout: MeshVertex. */
QRhiVertexInputLayout vertexLayout()
{
    QRhiVertexInputLayout layout;
    layout.setBindings({{kVertexBytes}});
    layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                          {0, 1, QRhiVertexInputAttribute::UInt, 12},
                          {0, 2, QRhiVertexInputAttribute::UInt3, 16},  // C6b: the edges
                          {0, 3, QRhiVertexInputAttribute::UInt, 28}}); // Phase D: the triangle
    return layout;
}

/*!
 * \brief Owner 2026-12-10 (M5): a mesh pipeline, mesh_cells.vert with \p frag, drawing into
 *        \p descriptor's targets with the depth test \p depthOp and \p depthWrite; null when it
 *        cannot be made.
 */
std::unique_ptr<QRhiGraphicsPipeline>
makePipeline(QRhi *rhi, const char *frag, QRhiShaderResourceBindings *bindings,
             QRhiRenderPassDescriptor *descriptor, int sampleCount,
             QRhiGraphicsPipeline::CompareOp depthOp, bool depthWrite)
{
    const QShader vert = loadShader("mesh_cells.vert");
    const QShader fragment = loadShader(frag);
    if (!vert.isValid() || !fragment.isValid())
        return nullptr;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
    pipeline->setShaderStages(
        {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, fragment}});
    pipeline->setVertexInputLayout(vertexLayout());
    pipeline->setShaderResourceBindings(bindings);
    pipeline->setRenderPassDescriptor(descriptor);
    pipeline->setSampleCount(sampleCount);
    pipeline->setDepthTest(true);
    pipeline->setDepthOp(depthOp);
    pipeline->setDepthWrite(depthWrite);
    pipeline->setCullMode(QRhiGraphicsPipeline::None);
    pipeline->setTargetBlends({premultipliedOver()});
    if (!pipeline->create())
        return nullptr;
    return pipeline;
}

} // namespace

const QColor MeshPass::kSelectionFill(0, 200, 255, 110);
const QColor MeshPass::kSelectionEdge(255, 215, 0, 235);
const QColor MeshPass::kSelectedEdge(0, 200, 255, 235);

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

void MeshPass::setFields(std::shared_ptr<const MeshFieldsSnapshot> fields)
{
    m_fields = std::move(fields);
}

void MeshPass::setEdgeStyle(double widthPixels, const QColor &color)
{
    m_edgeWidth = std::max(0.0, widthPixels);
    m_edgeColor = color;
}

void MeshPass::release()
{
    m_fieldPipeline.reset();
    m_fieldGpu.clear();
    m_fieldsRevision = 0;
    m_fieldBindings = 0;
    m_bindingsMade = 0;
    m_decalPipeline.reset();
    m_decalFieldPipeline.reset();
    m_cornerTexture.reset();
    m_depthPlaceholder.reset();
    m_decalDescriptor = nullptr;
    m_decalDescriptorFormat.clear();
    m_boundDepth = nullptr;
    m_cornerRevision = 0;
    m_cornerRows = 0;
    m_longestEdge = 0.0f;
    m_decal = false;
    m_drawFields = false;
    m_cellRanges = 0;
    m_pipeline.reset();
    m_bindings.reset();
    m_vertices.reset();
    m_uniforms.reset();
    m_colorTexture.reset();
    m_flagTexture.reset();
    m_edgeColorTexture.reset();
    m_edgeWidthTexture.reset();
    m_edgeFlagTexture.reset();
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
    m_edgesSelected = false;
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
    m_decal = false;
    if (rhi != m_rhi) {
        release();
        m_rhi = rhi;
    }
    if (!m_mesh || m_mesh->chunks.empty())
        return true;
    if (!rhi || !updates || !frame.descriptor)
        return false;
    if (!ensureGeometry(rhi, updates))
        return false;
    // Owner 2026-12-10 (M5): on the ground, with the terrain's depth to read, the cells are
    // painted onto the terrain under each pixel (recordDecal) instead of standing as triangles.
    m_decal =
        frame.terrainDepth && frame.decalDescriptor && m_mesh->onGround && m_cellVertexCount > 0;
    QRhiTexture *depth = m_decal ? frame.terrainDepth : nullptr;
    if (depth != m_boundDepth) {
        m_boundDepth = depth;
        m_bindingsChanged = true;
    }
    // Phase D: fields built for this mesh's display triangles draw over it.
    m_drawFields = m_fields && !m_fields->layers.empty() && m_mesh->triangles > 0 &&
                   m_fields->triangles == m_mesh->triangles;
    if (!ensureTextures(rhi, updates) || !ensureUniforms(rhi) || !ensureFields(rhi, updates) ||
        !ensurePipeline(rhi, frame) || !ensureFieldPipeline(rhi, frame) ||
        !ensureDecalPipelines(rhi, frame))
        return false;
    writeUniforms(rhi, updates, frame);
    m_stats.decal = m_decal;
    m_stats.fieldLayers = m_drawFields ? int(m_fields->layers.size()) : 0;
    m_stats.chunks = int(m_ranges.size());
    m_stats.triangles = int(m_cellVertexCount / 3);
    m_stats.skirtTriangles = int((m_vertexCount - m_cellVertexCount) / 3);
    m_draw = m_vertexCount > 0;
    return true;
}

bool MeshPass::wantsDecal() const
{
    return m_mesh && m_mesh->onGround && !m_mesh->chunks.empty();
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
    m_cellRanges = m_ranges.size();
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
    if (!m_edgeColorTexture || !m_edgeWidthTexture || !m_edgeFlagTexture ||
        edgeRows != m_edgeTextureRows || edges != m_edgeTextureEdges) {
        m_edgeColorTexture.reset(
            rhi->newTexture(QRhiTexture::RGBA8, QSize(kCellTextureWidth, edgeRows)));
        m_edgeWidthTexture.reset(
            rhi->newTexture(QRhiTexture::R32F, QSize(kCellTextureWidth, edgeRows)));
        // Owner 2026-12-10: the selected edges, one flag per edge (uploaded with the selection).
        m_edgeFlagTexture.reset(
            rhi->newTexture(QRhiTexture::R8, QSize(kCellTextureWidth, edgeRows)));
        if (!m_edgeColorTexture->create() || !m_edgeWidthTexture->create() ||
            !m_edgeFlagTexture->create())
            return false;
        m_edgeTextureRows = edgeRows;
        m_edgeTextureEdges = edges;
        m_colorsRevision = 0;
        m_selectionRevision = 0;
        m_bindingsChanged = true;
    }
    // Owner 2026-12-10 (M5): on the ground the decal's fragments need every corner of their
    // triangle: three RGBA32F texels per display triangle, anchor-relative, in the order of the
    // triangle's vertices; the longest edge sizes the slab the decal paints within. Off the
    // ground a 1 x 1 stand-in keeps the binding, as one does for the terrain's depth.
    const bool corners = m_mesh->onGround && m_mesh->triangles > 0;
    const std::size_t width = std::size_t(kCellTextureWidth);
    const int cornerRows = corners ? int((3 * m_mesh->triangles + width - 1) / width) : 0;
    if (!m_cornerTexture || cornerRows != m_cornerRows) {
        m_cornerTexture.reset(
            rhi->newTexture(QRhiTexture::RGBA32F,
                            cornerRows > 0 ? QSize(kCellTextureWidth, cornerRows) : QSize(1, 1)));
        if (!m_cornerTexture->create())
            return false;
        m_cornerRows = cornerRows;
        m_cornerRevision = 0;
        m_bindingsChanged = true;
    }
    if (corners && m_cornerRevision != m_mesh->revision) {
        std::vector<float> texels(width * std::size_t(cornerRows) * 4, 0.0f);
        float longest = 0.0f;
        for (const MeshChunk &chunk : m_mesh->chunks)
            for (std::size_t v = 0; v + 2 < chunk.vertices.size(); v += 3) {
                const quint32 triangle = chunk.vertices[v].triangle;
                if (triangle == kNoMeshTriangle || triangle >= m_mesh->triangles)
                    continue;
                for (std::size_t k = 0; k < 3; ++k) {
                    const MeshVertex &a = chunk.vertices[v + k];
                    const MeshVertex &b = chunk.vertices[v + (k + 1) % 3];
                    float *texel = texels.data() + 4 * (3 * std::size_t(triangle) + k);
                    std::copy_n(a.position, 3, texel);
                    texel[3] = 1.0f;
                    longest = std::max(longest, std::hypot(b.position[0] - a.position[0],
                                                           b.position[1] - a.position[1],
                                                           b.position[2] - a.position[2]));
                }
            }
        updates->uploadTexture(
            m_cornerTexture.get(),
            QRhiTextureUploadEntry(0, 0,
                                   QRhiTextureSubresourceUploadDescription(
                                       texels.data(), quint32(texels.size() * sizeof(float)))));
        m_longestEdge = longest;
        m_cornerRevision = m_mesh->revision;
    }
    if (!m_depthPlaceholder) {
        m_depthPlaceholder.reset(rhi->newTexture(QRhiTexture::R32F, QSize(1, 1)));
        if (!m_depthPlaceholder->create())
            return false;
        const float zero = 0.0f;
        updates->uploadTexture(
            m_depthPlaceholder.get(),
            QRhiTextureUploadEntry(
                0, 0, QRhiTextureSubresourceUploadDescription(&zero, quint32(sizeof(zero)))));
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
        // Owner 2026-12-10: the mesh layer's selected edges travel with the flags; their texture
        // is written while some are selected, or once more to clear the ones it held.
        const std::size_t edgeTotal = m_mesh->edgeSlopes.size();
        const bool edgesSelected = flagsFit && edgeTotal > 0 &&
                                   m_selection->edgeFlags.size() == edgeTotal &&
                                   m_selection->selectedEdges > 0;
        if (edgesSelected || m_edgesSelected) {
            std::vector<quint8> edgeTexels(
                std::size_t(kCellTextureWidth) * std::size_t(m_edgeTextureRows), 0u);
            if (edgesSelected)
                std::copy_n(m_selection->edgeFlags.cbegin(), edgeTotal, edgeTexels.begin());
            updates->uploadTexture(
                m_edgeFlagTexture.get(),
                QRhiTextureUploadEntry(0, 0,
                                       QRhiTextureSubresourceUploadDescription(
                                           edgeTexels.data(), quint32(edgeTexels.size()))));
        }
        m_edgesSelected = edgesSelected;
        m_selectionRevision = wantFlags;
        m_stats.uploadedSelection = true;
    }
    m_stats.selected = flagsFit ? m_selection->selectedCount : 0;
    m_stats.selectedEdges = m_edgesSelected ? m_selection->selectedEdges : 0;
    return true;
}

bool MeshPass::ensureUniforms(QRhi *rhi)
{
    // Phase D: under fields, a second slot per chunk draws the edges and the selection over them.
    const quint32 needed = quint32(m_ranges.size()) * (m_drawFields ? 2u : 1u);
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
                                                       m_edgeWidthTexture.get(), m_sampler.get()),
             QRhiShaderResourceBinding::sampledTexture(5, QRhiShaderResourceBinding::FragmentStage,
                                                       m_edgeFlagTexture.get(), m_sampler.get()),
             // Owner 2026-12-10 (M5): the triangles' corners (the prism's vertices, the
             // fragments' barycentric coordinates) and the terrain's depth, for the decal.
             QRhiShaderResourceBinding::sampledTexture(8,
                                                       QRhiShaderResourceBinding::VertexStage |
                                                           QRhiShaderResourceBinding::FragmentStage,
                                                       m_cornerTexture.get(), m_sampler.get()),
             QRhiShaderResourceBinding::sampledTexture(
                 9, QRhiShaderResourceBinding::FragmentStage,
                 m_boundDepth ? m_boundDepth : m_depthPlaceholder.get(), m_sampler.get())});
        if (!m_bindings->create())
            return false;
        m_bindingsChanged = false;
        ++m_bindingsMade;   // Phase D: the field bindings follow
        m_pipeline.reset(); // Built against the bindings' layout.
        m_decalPipeline.reset();
        m_decalFieldPipeline.reset();
    }
    return true;
}

bool MeshPass::ensureFields(QRhi *rhi, QRhiResourceUpdateBatch *updates)
{
    if (!m_drawFields)
        return true; // what the GPU holds waits for the fields' return
    const MeshFieldsSnapshot &fields = *m_fields;
    const std::size_t triangles = fields.triangles;
    const std::size_t width = std::size_t(kCellTextureWidth);
    const int valueRows = int((triangles + width - 1) / width);
    const int colorRows = int((3 * triangles + width - 1) / width);
    const bool changed = fields.revision != m_fieldsRevision;
    m_fieldGpu.resize(fields.layers.size());
    const bool rebind = m_fieldBindings != m_bindingsMade;
    for (std::size_t l = 0; l < fields.layers.size(); ++l) {
        const MeshFieldLayer &layer = fields.layers[l];
        FieldGpu &gpu = m_fieldGpu[l];
        const bool colored = layer.kind == MeshFieldLayer::Kind::Colors;
        const int wantColorRows = colored ? colorRows : 0;
        bool made = false;
        if (!gpu.block) {
            gpu.block.reset(
                rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, kFieldBytes));
            if (!gpu.block->create())
                return false;
            made = true;
        }
        if (!gpu.values || gpu.valueRows != valueRows) {
            gpu.values.reset(rhi->newTexture(QRhiTexture::RGBA32F,
                                             QSize(kCellTextureWidth, std::max(valueRows, 1))));
            if (!gpu.values->create())
                return false;
            gpu.valueRows = valueRows;
            made = true;
        }
        if (!gpu.colors || gpu.colorRows != wantColorRows) {
            gpu.colors.reset(rhi->newTexture(
                QRhiTexture::RGBA8,
                wantColorRows > 0 ? QSize(kCellTextureWidth, wantColorRows) : QSize(1, 1)));
            if (!gpu.colors->create())
                return false;
            gpu.colorRows = wantColorRows;
            made = true;
        }
        if (changed || made) {
            // The corners' values, w 1 where all three are set (a NaN corner draws nothing).
            std::vector<float> values(width * std::size_t(std::max(valueRows, 1)) * 4, 0.0f);
            for (std::size_t t = 0; t < std::min(triangles, layer.values.size()); ++t) {
                const std::array<float, 3> &v = layer.values[t];
                if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]))
                    continue;
                float *texel = values.data() + 4 * t;
                std::copy(v.begin(), v.end(), texel);
                texel[3] = 1.0f;
            }
            updates->uploadTexture(
                gpu.values.get(),
                QRhiTextureUploadEntry(0, 0,
                                       QRhiTextureSubresourceUploadDescription(
                                           values.data(), quint32(values.size() * sizeof(float)))));
            // Colors: the corners' premultiplied colors as RGBA8, three texels per triangle.
            std::vector<quint32> colors(
                wantColorRows > 0 ? width * std::size_t(wantColorRows) : std::size_t(1), 0u);
            if (colored)
                for (std::size_t t = 0; t < std::min(triangles, layer.colors.size()); ++t)
                    for (std::size_t k = 0; k < 3; ++k) {
                        const QRgb c = layer.colors[t][k];
                        colors[3 * t + k] = quint32(qRed(c)) | quint32(qGreen(c)) << 8 |
                                            quint32(qBlue(c)) << 16 | quint32(qAlpha(c)) << 24;
                    }
            updates->uploadTexture(
                gpu.colors.get(),
                QRhiTextureUploadEntry(
                    0, 0,
                    QRhiTextureSubresourceUploadDescription(
                        colors.data(), quint32(colors.size() * sizeof(quint32)))));
            // The Field block: mode, limits, below, levels (and half widths), colors.
            std::vector<float> block(kFieldBytes / sizeof(float), 0.0f);
            const bool bands = layer.kind == MeshFieldLayer::Kind::Bands;
            const std::size_t count = std::min(
                layer.levels.size(), std::size_t(bands ? kMaxFieldLevels - 1 : kMaxFieldLevels));
            block[0] = float(int(layer.kind));
            block[1] = float(count);
            block[2] = layer.values.empty() ? 0.0f : 1.0f;
            block[4] = fieldLimit(layer.cutoff);
            block[5] = fieldLimit(layer.lowerLimit);
            block[6] = fieldLimit(layer.upperLimit);
            putPremultiplied(block.data() + 8, layer.belowColor);
            for (std::size_t i = 0; i < count; ++i) {
                block[12 + 4 * i] = fieldLimit(layer.levels[i]);
                block[12 + 4 * i + 1] = i < layer.halfWidths.size() ? layer.halfWidths[i] : 0.5f;
            }
            // Bands: one per band, the top one saturating; Isolines: the line's, first.
            float *levelColors = block.data() + 12 + 4 * kMaxFieldLevels;
            if (!layer.levelColors.empty())
                for (std::size_t i = 0; i <= count && i < std::size_t(kMaxFieldLevels); ++i)
                    putPremultiplied(levelColors + 4 * i,
                                     layer.levelColors[std::min(i, layer.levelColors.size() - 1)]);
            updates->updateDynamicBuffer(gpu.block.get(), 0, kFieldBytes, block.data());
            m_stats.uploadedFields = true;
        }
        if (!gpu.bindings || made || rebind) {
            gpu.bindings.reset(rhi->newShaderResourceBindings());
            gpu.bindings->setBindings(
                {QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                     0,
                     QRhiShaderResourceBinding::VertexStage |
                         QRhiShaderResourceBinding::FragmentStage,
                     m_uniforms.get(), kUniformBytes),
                 QRhiShaderResourceBinding::uniformBuffer(
                     5, QRhiShaderResourceBinding::FragmentStage, gpu.block.get()),
                 QRhiShaderResourceBinding::sampledTexture(6,
                                                           QRhiShaderResourceBinding::FragmentStage,
                                                           gpu.values.get(), m_sampler.get()),
                 QRhiShaderResourceBinding::sampledTexture(7,
                                                           QRhiShaderResourceBinding::FragmentStage,
                                                           gpu.colors.get(), m_sampler.get()),
                 // M5: the cells' bindings 8 and 9, for the decal.
                 QRhiShaderResourceBinding::sampledTexture(
                     8,
                     QRhiShaderResourceBinding::VertexStage |
                         QRhiShaderResourceBinding::FragmentStage,
                     m_cornerTexture.get(), m_sampler.get()),
                 QRhiShaderResourceBinding::sampledTexture(
                     9, QRhiShaderResourceBinding::FragmentStage,
                     m_boundDepth ? m_boundDepth : m_depthPlaceholder.get(), m_sampler.get())});
            if (!gpu.bindings->create())
                return false;
        }
    }
    m_fieldBindings = m_bindingsMade;
    m_fieldsRevision = fields.revision;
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
    m_fieldPipeline.reset(); // Phase D: for the same target
    m_descriptor = frame.descriptor;
    m_descriptorFormat = format;
    m_sampleCount = sampleCount;

    const QShader vert = loadShader("mesh_cells.vert");
    const QShader frag = loadShader("mesh_cells.frag");
    if (!vert.isValid() || !frag.isValid())
        return false;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
    pipeline->setShaderStages({{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
    pipeline->setVertexInputLayout(vertexLayout());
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

bool MeshPass::ensureFieldPipeline(QRhi *rhi, const FrameContext &frame)
{
    if (!m_drawFields || m_fieldPipeline)
        return true;
    const QShader vert = loadShader("mesh_cells.vert");
    const QShader frag = loadShader("mesh_field.frag");
    if (!vert.isValid() || !frag.isValid())
        return false;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
    pipeline->setShaderStages({{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
    pipeline->setVertexInputLayout(vertexLayout());
    // Every layer's bindings share this layout.
    pipeline->setShaderResourceBindings(m_fieldGpu.front().bindings.get());
    pipeline->setRenderPassDescriptor(frame.descriptor);
    pipeline->setSampleCount(m_sampleCount);
    // Over the cells at their own depth (the same vertices), leaving it as the cells wrote it.
    pipeline->setDepthTest(true);
    pipeline->setDepthOp(QRhiGraphicsPipeline::GreaterOrEqual);
    pipeline->setDepthWrite(false);
    pipeline->setCullMode(QRhiGraphicsPipeline::None);
    pipeline->setTargetBlends({premultipliedOver()});
    if (!pipeline->create())
        return false;
    m_fieldPipeline = std::move(pipeline);
    return true;
}

bool MeshPass::ensureDecalPipelines(QRhi *rhi, const FrameContext &frame)
{
    if (!m_decal)
        return true;
    const std::vector<quint32> format = [&] {
        const QVector<quint32> f = frame.decalDescriptor->serializedFormat();
        return std::vector<quint32>(f.cbegin(), f.cend());
    }();
    if (m_decalPipeline &&
        (frame.decalDescriptor != m_decalDescriptor || format != m_decalDescriptorFormat)) {
        m_decalPipeline.reset();
        m_decalFieldPipeline.reset();
    }
    m_decalDescriptor = frame.decalDescriptor;
    m_decalDescriptorFormat = format;
    const int sampleCount = std::max(1, frame.sampleCount);
    // No depth test: the terrain's depth is read in the shader. The cells write the pushed-back
    // depth under what they paint; the fields over them leave it.
    if (!m_decalPipeline) {
        m_decalPipeline =
            makePipeline(rhi, "mesh_cells_decal.frag", m_bindings.get(), frame.decalDescriptor,
                         sampleCount, QRhiGraphicsPipeline::Always, true);
        if (!m_decalPipeline)
            return false;
    }
    if (m_drawFields && !m_decalFieldPipeline) {
        m_decalFieldPipeline =
            makePipeline(rhi, "mesh_field.frag", m_fieldGpu.front().bindings.get(),
                         frame.decalDescriptor, sampleCount, QRhiGraphicsPipeline::Always, false);
        if (!m_decalFieldPipeline)
            return false;
    }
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
    // Owner 2026-12-10 (M5): back from the clip to the eye, for the decal's ground points; the
    // decal's mode and the slab's half height; the backend's depth and row conventions; the drape
    // margin the ground goes back by under the cells.
    const QMatrix4x4 eyeFromClip = projection.inverted();
    std::memcpy(block + 84, eyeFromClip.constData(), 64);
    block[100] = m_decal ? 1.0f : 0.0f;
    block[101] = float(std::max(kDecalMarginMeters, 0.5 * double(m_longestEdge)) *
                       std::max(input.exaggeration, 1.0));
    block[102] = zeroToOne ? 1.0f : 0.0f;
    block[103] = yUp != rhi->isYUpInFramebuffer() ? 1.0f : 0.0f;
    GlobeRenderer::putDrapeMargin(block + 108, input);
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
    block[65] = m_drawFields ? 1.0f : 0.0f; // Phase D: under fields, the cells alone
    // Owner 2026-12-10: the selected edges' stroke half width in device px; 0 while none is.
    block[66] = m_edgesSelected ? float(0.5 * kSelectedEdgeWidth * dpr) : 0.0f;
    const Mat4d viewMatrix = view.viewMatrix();
    const auto writeSlots = [&](quint32 first) {
        for (std::size_t c = 0; c < m_ranges.size(); ++c) {
            const Vec3d &anchor = m_ranges[c].anchor;
            const QMatrix4x4 viewFromAnchor = (viewMatrix * Mat4d::translation(anchor)).toFloat();
            std::memcpy(block, viewFromAnchor.constData(), 64);
            // M5: its inverse (a rigid transform: the eye's axes, its offset from the anchor) and
            // the zenith at the anchor, in the anchor's frame, for the decal.
            const Vec3d offset = view.eye - anchor;
            const QMatrix4x4 anchorFromEye(float(right.x), float(view.up.x), float(-view.forward.x),
                                           float(offset.x), float(right.y), float(view.up.y),
                                           float(-view.forward.y), float(offset.y), float(right.z),
                                           float(view.up.z), float(-view.forward.z),
                                           float(offset.z), 0.0f, 0.0f, 0.0f, 1.0f);
            std::memcpy(block + 68, anchorFromEye.constData(), 64);
            const Vec3d zenith = input.globe ? anchor.normalized() : input.zenith;
            block[104] = float(zenith.x);
            block[105] = float(zenith.y);
            block[106] = float(zenith.z);
            block[107] = 0.0f;
            updates->updateDynamicBuffer(m_uniforms.get(), (first + quint32(c)) * m_uniformStride,
                                         kUniformBytes, block);
        }
    };
    writeSlots(0);
    if (m_drawFields) {
        block[65] = 2.0f; // Phase D: the edges and the selection, over the fields
        writeSlots(quint32(m_ranges.size()));
    }
}

void MeshPass::drawCells(QRhiCommandBuffer *commands, const FrameContext &frame,
                         QRhiGraphicsPipeline *cells, QRhiGraphicsPipeline *fields,
                         quint32 instances, std::size_t ranges)
{
    const QRhiViewport viewport(0.0f, 0.0f, float(frame.pixelSize.width()),
                                float(frame.pixelSize.height()));
    const QRhiCommandBuffer::VertexInput vertexInput(m_vertices.get(), 0);
    const auto drawRanges = [&](QRhiShaderResourceBindings *bindings, quint32 firstSlot,
                                std::size_t count) {
        for (std::size_t c = 0; c < count; ++c) {
            if (m_ranges[c].vertices == 0)
                continue;
            const QRhiCommandBuffer::DynamicOffset offset(0, (firstSlot + quint32(c)) *
                                                                 m_uniformStride);
            commands->setShaderResources(bindings, 1, &offset);
            commands->setVertexInput(0, 1, &vertexInput);
            commands->draw(m_ranges[c].vertices, instances, m_ranges[c].firstVertex);
        }
    };
    commands->setGraphicsPipeline(cells);
    commands->setViewport(viewport);
    drawRanges(m_bindings.get(), 0, ranges);
    if (!m_drawFields)
        return;
    // Phase D: the fields from the bottom up over the cells (the skirt has none), then the
    // edges and the selection over them.
    commands->setGraphicsPipeline(fields);
    commands->setViewport(viewport);
    for (const FieldGpu &field : m_fieldGpu)
        drawRanges(field.bindings.get(), 0, m_cellRanges);
    commands->setGraphicsPipeline(cells);
    commands->setViewport(viewport);
    drawRanges(m_bindings.get(), quint32(m_ranges.size()), ranges);
}

void MeshPass::record(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    // Owner 2026-12-10 (M5): on the ground the cells drew as the decal (recordDecal).
    if (!m_draw || !commands || m_decal)
        return;
    drawCells(commands, frame, m_pipeline.get(), m_fieldPipeline.get(), 1, m_ranges.size());
}

void MeshPass::recordDecal(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    if (!m_draw || !commands || !m_decal)
        return;
    // Eight prism faces per triangle (mesh_cells.vert), the cells alone: no skirt on the ground.
    drawCells(commands, frame, m_decalPipeline.get(), m_decalFieldPipeline.get(), 8, m_cellRanges);
}

} // namespace openswmmvis::scene
