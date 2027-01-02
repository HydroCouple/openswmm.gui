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
#include <functional>
#include <utility>

namespace openswmmvis::scene
{

namespace
{

constexpr quint32 kVertexBytes = sizeof(MeshVertex);
/// mesh_cells.vert's Mesh block; owner 2026-12-10 (M5): two more matrices and three vectors for
/// the ground decal.
/// Owner 2026-12-12: the ring and coupled cells' tail of the Mesh and Locate blocks (putRing):
/// eight colors, two vectors of widths, the coupled fill and outline, one vector of switches.
constexpr quint32 kRingBytes = 13 * 16;
/// S5e E3'(b): then the slope rule's (putSlopeRule): its thin and wide colors, one vector of
/// the break and the two widths.
constexpr quint32 kSlopeBytes = 3 * 16;
constexpr quint32 kUniformBytes = 2 * 64 + 9 * 16 + 2 * 64 + 3 * 16 + kRingBytes + kSlopeBytes;
/// Phase D: mesh_field.frag's Field block: mode, limits, below, then the levels and the colors;
/// S3: then the ramp's range and above color, and the ramp as 256 uvec4 of four packed colors.
constexpr quint32 kFieldBytes =
    (5 + 2 * MeshPass::kMaxFieldLevels) * 16 + MeshFieldRamp::kTexels * 4;
static_assert(MeshFieldRamp::kTexels == 1024, "mesh_locate.frag's ramp[256] holds 1,024 colors");
/// S3: the Field block's float offsets of the ramp's range, above color and packed colors.
constexpr std::size_t kFieldRangeAt = (3 + 2 * MeshPass::kMaxFieldLevels) * 4;
constexpr std::size_t kFieldAboveAt = kFieldRangeAt + 4;
constexpr std::size_t kFieldRampAt = kFieldAboveAt + 4;
static_assert(offsetof(MeshVertex, triangle) == 28, "mesh_cells.vert reads the triangle at 28");
/// Phase D: the field limits stay finite (a shader built for fast math may take no infinity).
constexpr double kFieldLimit = 1.0e30;
/// Scalability S2: mesh_locate.vert's Locate block: four matrices and twelve vectors, then
/// the ring's tail (mesh_locate.frag; the vertex stages stop before it).
constexpr quint32 kLocateBytes = 4 * 64 + 12 * 16 + kRingBytes + kSlopeBytes;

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

/*!
 * \brief Step F (2026-12-17): a paint into the decal target takes a pixel only where no earlier
 *        paint of the same draw did: the stencil there is under the draw's reference
 *        (MeshPass::recordDecal sets one more a draw), and a kept fragment sets it to that.
 */
void takePixelsOnce(QRhiGraphicsPipeline &pipeline)
{
    QRhiGraphicsPipeline::StencilOpState once;
    once.failOp = QRhiGraphicsPipeline::Keep;
    once.depthFailOp = QRhiGraphicsPipeline::Keep;
    once.passOp = QRhiGraphicsPipeline::Replace;
    once.compareOp = QRhiGraphicsPipeline::Greater; // the reference over the stored value
    pipeline.setStencilTest(true);
    pipeline.setStencilFront(once);
    pipeline.setStencilBack(once);
    pipeline.setStencilReadMask(0xff);
    pipeline.setStencilWriteMask(0xff);
    pipeline.setFlags(pipeline.flags() | QRhiGraphicsPipeline::UsesStencilRef);
}

void putColor(float *dst, const QColor &color)
{
    const QColor rgb = color.toRgb();
    dst[0] = float(rgb.redF());
    dst[1] = float(rgb.greenF());
    dst[2] = float(rgb.blueF());
    dst[3] = float(rgb.alphaF());
}

/*! \brief S5e E3'(b): \p rule into the blocks' slope tail (kSlopeBytes): the thin and wide
 *         straight RGBA8 as the edge color texture reads them, then the break and the widths. */
void putSlopeRule(float *dst, const MeshColorsSnapshot::SlopeStrokes &rule)
{
    for (int i = 0; i < 4; ++i) {
        dst[i] = float((rule.thinColor >> (8 * i)) & 0xffu) / 255.0f;
        dst[4 + i] = float((rule.wideColor >> (8 * i)) & 0xffu) / 255.0f;
    }
    dst[8] = rule.split;
    dst[9] = rule.thinWidth;
    dst[10] = rule.wideWidth;
}

/*!
 * \brief Owner 2026-12-12: the ring and coupled cells' tail (kRingBytes) at \p at, from
 *        \p selection (null: none): the ring's straight colors by code, their widths in
 *        logical px four a vector, the coupled fill and outline, then whether the edge
 *        flags carry the ring (x) and the coupled outline's half width in device px (y).
 */
void putRing(float *at, const MeshSelectionSnapshot *selection, bool ringed, double dpr)
{
    std::fill(at, at + kRingBytes / sizeof(float), 0.0f);
    if (!selection)
        return;
    const auto put = [](float *dst, quint32 rgba) { // straight RGBA8, red low
        for (int i = 0; i < 4; ++i)
            dst[i] = float((rgba >> (8 * i)) & 0xffu) / 255.0f;
    };
    for (std::size_t code = 0; code < selection->ringColors.size(); ++code) {
        put(at + 4 * code, selection->ringColors[code]);
        at[32 + code] = selection->ringWidths[code];
    }
    put(at + 40, selection->coupledFill);
    put(at + 44, selection->coupledOutline);
    at[48] = ringed ? 1.0f : 0.0f;
    at[49] = selection->coupledCells > 0
                 ? float(0.5 * double(selection->coupledOutlineWidthPx) * dpr)
                 : 0.0f;
}

/*!
 * \brief Scalability S1: writes \p texels to an R8 texture MeshPass::kCellTextureWidth wide, only
 *        the runs of rows that differ from \p last (what the texture holds; every row when it is
 *        of another size), and leaves \p texels in \p last.
 * \return The bytes written.
 */
qint64 uploadChangedRows(QRhiResourceUpdateBatch *updates, QRhiTexture *texture,
                         std::vector<quint8> &&texels, std::vector<quint8> &last)
{
    const std::size_t width = std::size_t(MeshPass::kCellTextureWidth);
    const std::size_t rows = texels.size() / width;
    const bool all = last.size() != texels.size();
    const auto differs = [&](std::size_t row) {
        return all ||
               std::memcmp(texels.data() + row * width, last.data() + row * width, width) != 0;
    };
    QList<QRhiTextureUploadEntry> entries;
    qint64 written = 0;
    for (std::size_t row = 0; row < rows; ++row) {
        if (!differs(row))
            continue;
        std::size_t end = row + 1;
        while (end < rows && differs(end))
            ++end;
        QRhiTextureSubresourceUploadDescription run(texels.data() + row * width,
                                                    quint32((end - row) * width));
        run.setDestinationTopLeft(QPoint(0, int(row)));
        run.setSourceSize(QSize(int(width), int(end - row)));
        entries.append(QRhiTextureUploadEntry(0, 0, run));
        written += qint64((end - row) * width);
        row = end;
    }
    if (!entries.isEmpty()) {
        QRhiTextureUploadDescription description;
        description.setEntries(entries.cbegin(), entries.cend());
        updates->uploadTexture(texture, description);
    }
    last = std::move(texels);
    return written;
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

/*!
 * \brief Scalability S2: a locator table of \p texels texels of \p texelBytes each in a texture
 *        \p width wide (rows of the texture, the last padded), made when its size or format
 *        changes and uploaded whole; seams (owner 2026-12-12): \p tailTexels more from \p tail
 *        after them. Long frames (2026-12-19): each piece goes up from its own memory, in
 *        row-aligned rectangles, nothing copied here (it copied the whole table, ~849 MiB at 10M
 *        quads, on the GUI thread); the memory must last until \p updates is committed.
 *        Long frames Step 2 (2026-12-20): only rows \p firstRow to \p firstRow + \p rowCount
 *        (the table goes up over frames); the texture is made with its first rows.
 *        Step 3 (2026-12-20): with no rows (\p rowCount 0) the texture alone.
 * \return The bytes uploaded, -1 when the texture cannot be made.
 */
qint64 uploadTable(QRhi *rhi, QRhiResourceUpdateBatch *updates,
                   std::unique_ptr<QRhiTexture> &texture, QRhiTexture::Format format,
                   const void *data, std::size_t texels, std::size_t texelBytes, int width,
                   const void *tail = nullptr, std::size_t tailTexels = 0,
                   const void *tail2 = nullptr, std::size_t tail2Texels = 0, int firstRow = 0,
                   int rowCount = std::numeric_limits<int>::max())
{
    // The rest of the last row: zeros (the widest texel across the widest table).
    static const char kZeros[std::size_t(MeshPass::kLocatorTableWidth) * 16] = {};
    Q_ASSERT(width <= MeshPass::kLocatorTableWidth && texelBytes <= 16);
    const std::size_t w = std::size_t(width);
    const std::size_t all = texels + tailTexels + tail2Texels;
    const int rows = std::max(1, int((all + w - 1) / w));
    if (firstRow == 0 &&
        (!texture || texture->pixelSize() != QSize(width, rows) || texture->format() != format)) {
        texture.reset(rhi->newTexture(format, QSize(width, rows)));
        if (!texture->create())
            return -1;
    }
    if (!texture || firstRow < 0 || firstRow >= rows)
        return -1;
    rowCount = std::min(rowCount, rows - firstRow);
    const std::size_t lo = std::size_t(firstRow) * w; // the rows' texels
    const std::size_t hi = lo + std::size_t(rowCount) * w;
    std::vector<QRhiTextureUploadEntry> entries;
    std::size_t at = 0; // texels placed
    const auto put = [&](const void *source, std::size_t count) {
        const char *bytes = static_cast<const char *>(source);
        while (count > 0) {
            // The rest of a started row, else the whole rows, else the start of the last row.
            const std::size_t x = at % w;
            const std::size_t whole = x == 0 ? count / w : 0;
            const QSize size =
                whole > 0 ? QSize(width, int(whole)) : QSize(int(std::min(count, w - x)), 1);
            const std::size_t n = std::size_t(size.width()) * std::size_t(size.height());
            QRhiTextureSubresourceUploadDescription piece(
                QByteArray::fromRawData(bytes, qsizetype(n * texelBytes)));
            piece.setSourceSize(size);
            piece.setDestinationTopLeft(QPoint(int(x), int(at / w)));
            entries.emplace_back(0, 0, piece);
            bytes += n * texelBytes;
            count -= n;
            at += n;
        }
    };
    // Each source's part of the rows, at its place in the table.
    std::size_t start = 0; // the source's first texel in the table
    const auto part = [&](const void *source, std::size_t count) {
        const std::size_t from = std::max(start, lo);
        const std::size_t to = std::min(start + count, hi);
        if (from < to) {
            at = from;
            put(static_cast<const char *>(source) + (from - start) * texelBytes, to - from);
        }
        start += count;
    };
    part(data, texels);
    part(tail, tailTexels);
    part(tail2, tail2Texels); // rim walls
    part(kZeros, w * std::size_t(rows) - all);
    if (!entries.empty()) {
        QRhiTextureUploadDescription description;
        description.setEntries(entries.cbegin(), entries.cend());
        updates->uploadTexture(texture.get(), description);
    }
    return qint64(w * std::size_t(rowCount) * texelBytes);
}

/*!
 * \brief Long frames Step 3 (2026-12-20): rows \p firstRow to \p firstRow + \p rowCount of a
 *        per-cell texture (MeshPass::kCellTextureWidth wide, made by ensureTextures) from
 *        \p data's \p texels texels of \p texelBytes each, zeros after them (all zeros when
 *        \p data is null): whole rows of \p data in one piece, the row it ends in in two, the
 *        zeros from a static block, nothing copied here (\p data must last until \p updates is
 *        committed).
 * \return The bytes written.
 */
qint64 uploadCellRows(QRhiResourceUpdateBatch *updates, QRhiTexture *texture, const void *data,
                      std::size_t texels, std::size_t texelBytes, int firstRow, int rowCount)
{
    static const char kZeroBlock[1 << 20] = {};
    const std::size_t w = std::size_t(MeshPass::kCellTextureWidth);
    const std::size_t rowBytes = w * texelBytes;
    const char *bytes = static_cast<const char *>(data);
    if (!bytes)
        texels = 0;
    std::vector<QRhiTextureUploadEntry> entries;
    const auto put = [&](const char *source, std::size_t x, std::size_t y, std::size_t width,
                         std::size_t height) {
        QRhiTextureSubresourceUploadDescription piece(
            QByteArray::fromRawData(source, qsizetype(width * height * texelBytes)));
        piece.setSourceSize(QSize(int(width), int(height)));
        piece.setDestinationTopLeft(QPoint(int(x), int(y)));
        entries.emplace_back(0, 0, piece);
    };
    const std::size_t end = std::size_t(firstRow) + std::size_t(rowCount);
    const std::size_t full = texels / w; // the rows wholly of data
    std::size_t row = std::size_t(firstRow);
    if (row < std::min(full, end)) {
        put(bytes + row * rowBytes, 0, row, w, std::min(full, end) - row);
        row = std::min(full, end);
    }
    if (row < end && row == full && texels % w != 0) {
        const std::size_t x = texels % w;
        put(bytes + row * rowBytes, 0, row, x, 1);
        put(kZeroBlock, x, row, w - x, 1);
        ++row;
    }
    const std::size_t perPiece = std::max<std::size_t>(1, sizeof(kZeroBlock) / rowBytes);
    while (row < end) {
        const std::size_t n = std::min(perPiece, end - row);
        put(kZeroBlock, 0, row, w, n);
        row += n;
    }
    if (!entries.empty()) {
        QRhiTextureUploadDescription description;
        description.setEntries(entries.cbegin(), entries.cend());
        updates->uploadTexture(texture, description);
    }
    return qint64(rowCount) * qint64(rowBytes);
}

/*! \brief Quads memory: a texture's bytes by its size and format; 0 without one. */
qint64 textureBytes(const std::unique_ptr<QRhiTexture> &texture)
{
    if (!texture)
        return 0;
    qint64 texel = 0;
    switch (texture->format()) {
    case QRhiTexture::R8:
        texel = 1;
        break;
    case QRhiTexture::RGBA8:
    case QRhiTexture::R32F:
    case QRhiTexture::R32UI:
    case QRhiTexture::D32F: // Lever B: the visibility buffer's depth
        texel = 4;
        break;
    case QRhiTexture::RG32UI:
        texel = 8;
        break;
    case QRhiTexture::RGBA32F:
    case QRhiTexture::RGBA32UI:
        texel = 16;
        break;
    default:
        break;
    }
    return qint64(texture->pixelSize().width()) * texture->pixelSize().height() * texel;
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
 * \brief S4b: the leaves' draws (the locator's boxes, the bed's depth): one leaf index per
 *        instance, from the drawn leaves' list (MeshPass::cullLeaves).
 */
QRhiVertexInputLayout leafListLayout()
{
    QRhiVertexInputLayout layout;
    layout.setBindings({{quint32(sizeof(quint32)), QRhiVertexInputBinding::PerInstance}});
    layout.setAttributes({{0, 0, QRhiVertexInputAttribute::UInt, 0}});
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
             QRhiGraphicsPipeline::CompareOp depthOp, bool depthWrite, bool writeColor = true)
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
    QRhiGraphicsPipeline::TargetBlend blend = premultipliedOver();
    if (!writeColor)
        blend.colorWrite = QRhiGraphicsPipeline::ColorMask();
    pipeline->setTargetBlends({blend});
    if (!pipeline->create())
        return nullptr;
    return pipeline;
}

} // namespace

const QColor MeshPass::kSelectionFill(0, 200, 255, 110);
const QColor MeshPass::kSelectionEdge(255, 215, 0, 235);
const QColor MeshPass::kSelectedEdge(0, 200, 255, 235);

MeshPass::MeshPass()
    : m_prismOnly(qEnvironmentVariable("SWMMVIS_MESH_GROUND") == QLatin1String("prism"))
{
    m_visibilityAllowed = !qEnvironmentVariableIsSet("OPENSWMM_BED_VISIBILITY") ||
                          qEnvironmentVariableIntValue("OPENSWMM_BED_VISIBILITY") != 0; // Lever B
}

MeshPass::~MeshPass()
{
    release();
}

void MeshPass::setMesh(std::shared_ptr<const MeshSnapshot> mesh)
{
    if (mesh != m_mesh)
        m_slopesUp = false; // S5e E3'(b): another geometry's slopes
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

void MeshPass::setLocator(std::shared_ptr<const MeshLocatorSnapshot> locator)
{
    m_locator = std::move(locator);
}

void MeshPass::setLocatorBands(std::shared_ptr<const MeshLocatorBands> bands)
{
    m_bands = std::move(bands);
}

void MeshPass::setValues(std::shared_ptr<const MeshValuesSnapshot> values)
{
    m_values = std::move(values);
}

void MeshPass::setUploadBudget(qint64 bytes)
{
    m_uploadBudget = std::max<qint64>(bytes, 1);
}

void MeshPass::setEdgeStyle(double widthPixels, const QColor &color)
{
    m_edgeWidth = std::max(0.0, widthPixels);
    m_edgeColor = color;
}

void MeshPass::release()
{
    m_bedPipeline.reset();    // S4
    m_bedFarPipeline.reset(); // S4c
    m_bedDescriptor = nullptr;
    m_bedDescriptorFormat.clear();
    m_bedSampleCount = 0;
    m_locatorRecords = 0;
    m_locatorPipeline.reset();
    m_locatorBindings.clear();
    m_bedBindings.reset();
    m_bedFarBindings.reset(); // S4c
    m_forwardPipeline.reset(); // B-F
    m_forwardBindings.clear();
    m_forward = false;
    m_boxedFirst = m_boxedCount = m_forwardCount = 0;
    m_forwardRecords = 0;
    m_visible = false; // Lever B
    m_visibleUnsupported = false;
    releaseVisibility();
    m_locatorBindingsUpdates = 0;
    m_visibleBindingsSeen = 0;
    m_locatorUniforms.reset();
    m_fieldBlockPlaceholder.reset();
    m_fieldColorPlaceholder.reset();
    m_fieldValuePlaceholder.reset();
    m_locatorLeaves.reset();
    m_locatorTables.reset();
    m_leafList.reset(); // S4b
    m_drawnRecords = 0;
    m_cellValues.reset(); // S3
    m_vertexDepth.reset();
    m_cellValuesBack.reset();
    m_vertexDepthBack.reset();
    m_valuesRevision = 0;
    m_valuesUploading = 0;
    m_valuesCursor = 0;
    m_valuesBytes = 0;
    m_locatorCandidates.reset();
    m_locatorBins.reset();
    m_locatorTriangles.reset();
    m_locatorVertices.reset();
    m_locatorDescriptor = nullptr;
    m_locatorDescriptorFormat.clear();
    m_locatorSampleCount = 0;
    m_locatorUniformStride = 0;
    m_locatorUniformSlots = 0;
    m_locatorRevision = 0;
    m_locatorFilling = 0; // Long frames Step 2
    m_locatorFillTable = 0;
    m_locatorFillRow = 0;
    m_locatorFillBands = 0;
    m_locatorBytes = 0;
    m_bandsRevision = 0;
    m_leafTexels.clear();
    m_drawnLeaves.clear();
    m_farLeaves.clear();      // S4c
    m_backstopLeaves.clear(); // S4c
    m_forwardLeaves.clear();  // B-F
    m_leafUpload.clear();     // S4c
    m_locatorBindingsMade = 0;
    m_fieldObjectsMade = 0;
    m_locatorFieldObjects = 0;
    m_locatorBoundLayers = -1;
    m_locatorBoundDepth = nullptr;
    m_locate = false;
    m_fieldPipeline.reset();
    m_groundPipeline.reset();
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
    m_locateDepth = nullptr;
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
    m_uploadedFlags.clear();
    m_uploadedEdgeFlags.clear();
    m_colorsUp = false; // Long frames Step 3
    m_cellsPending = false;
    m_cellFillPiece = 0;
    m_cellFillRow = 0;
    m_cellFillKey = {};
    m_fillFlags.clear();
    m_fillEdgeFlags.clear();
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
    m_slopeRule = {};
    m_edgesSelected = false;
    m_ringed = false;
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
    m_locate = false;
    m_bedLocate = false;
    m_forward = false; // B-F
    m_visible = false; // Lever B
    m_walls = false;   // Rim walls
    if (rhi != m_rhi) {
        release();
        m_rhi = rhi;
    }
    if (!m_mesh)
        return true;
    // Scalability S2: a Locator geometry on the ground has no triangles (MeshGroundGeometry);
    // this geometry's locator draws it, nothing else can.
    // S4 (2026-12-12): a bare geometry at its bed (MeshSnapshot::ownDepth) likewise: its depth
    // is drawn from the locator's tables (recordBed) and the locator paints the cells on it.
    const bool locatorFits = locatorFitsMesh();
    if (m_mesh->chunks.empty() && !((m_mesh->onGround || m_mesh->ownDepth) && locatorFits))
        return true;
    if (!rhi || !updates || !frame.descriptor)
        return false;
    if (!ensureGeometry(rhi, updates))
        return false;
    // Owner 2026-12-10 (M5): on the ground, with the terrain's depth to read, the cells are
    // painted onto the terrain under each pixel (recordDecal) instead of standing as triangles.
    m_decal = frame.terrainDepth && frame.decalDescriptor && m_mesh->onGround &&
              !m_mesh->ownDepth && (m_cellVertexCount > 0 || locatorFits);
    m_bedLocate = frame.terrainDepth && frame.decalDescriptor && m_mesh->ownDepth &&
                  m_mesh->chunks.empty() && locatorFits && !m_prismOnly;
    // Scalability S2: with this geometry's locator the decal is the locator's (one box per leaf,
    // the cells found per pixel), unless the environment keeps the prism.
    m_locate = (m_decal && !m_prismOnly && locatorFits) || m_bedLocate;
    // What the frame draws with (Long frames Step 3: the fill frames' warm-up too, before the
    // gate's verdict).
    const auto drawState = [&] {
        m_forward = m_bedLocate && m_forwardAllowed;  // Bed fix B-F
        m_visible = m_forward && m_visibilityAllowed; // Lever B: on B-F's leaf lists
        QRhiTexture *depth = m_decal ? frame.terrainDepth : nullptr;
        if (depth != m_boundDepth) {
            m_boundDepth = depth;
            m_bindingsChanged = true;
        }
        // S4: the locator reads the ground's depth at the bed too (recordBed wrote the cells'
        // into it); the mesh pipeline, which draws the skirt into that depth, keeps its
        // placeholder.
        m_locateDepth = m_locate ? frame.terrainDepth : nullptr;
        // Phase D: fields built for this mesh's display triangles draw over it.
        m_drawFields = m_fields && !m_fields->layers.empty() && m_mesh->triangles > 0 &&
                       m_fields->triangles == m_mesh->triangles;
    };
    // Long frames Step 2 (2026-12-20): a locator's tables go up over frames (ensureLocator);
    // until they are whole the pass draws as it does with no locator. Step 3 (2026-12-20): with
    // nothing else to draw (no chunks) the per-cell textures fill too, with what the tables
    // leave of the budget, and the locator waits for them; meanwhile each frame makes the next
    // of what its first drawn frame needs (warmUp).
    const bool alone = m_mesh->chunks.empty();
    // C-6 M2 (2026-12-25): a slim copy holds no tables: one of a revision the GPU lacks the
    // tables of (after a release) draws as with no locator, and the view is asked for the whole.
    if (m_locate && m_locator->slim && m_locator->revision != m_locatorRevision) {
        m_stats.locatorWantsFull = true;
        m_bedLocate = false;
        m_locate = false;
        m_decal = m_decal && m_cellVertexCount > 0;
        if (alone)
            return true; // nothing draws without the locator
    }
    if (m_locate && (m_locator->revision != m_locatorRevision || (alone && m_cellsPending))) {
        if (!ensureLocator(rhi, updates))
            return false;
        bool whole = m_locator->revision == m_locatorRevision;
        if (alone) {
            drawState();
            if (texturesFit(rhi)) { // else the frame it is whole says it is left out
                if (!ensureTextures(rhi, updates, true))
                    return false;
                whole = whole && !m_cellsPending;
                if (!whole && !warmUp(rhi, updates, frame))
                    return false;
            }
        }
        if (!whole) {
            m_bedLocate = false;
            m_locate = false;
            m_decal = m_decal && m_cellVertexCount > 0;
            if (alone)
                return true; // nothing draws without the locator
        }
    }
    drawState();
    // Scalability S1: a mesh past the device's texture size is left out, the frame still drawn
    // (Metal aborts the process on such a texture).
    if (!texturesFit(rhi)) {
        m_stats.oversize = true;
        if (m_oversizeRevision != m_mesh->revision) {
            m_oversizeRevision = m_mesh->revision;
            qWarning("3D view: the 2D mesh (%d cells, %u triangles) needs a texture larger than "
                     "this graphics device allows (%d); it is not drawn",
                     m_mesh->cellCount, unsigned(m_mesh->triangles),
                     rhi->resourceLimit(QRhi::TextureSizeMax));
        }
        return true;
    }
    if (!ensureTextures(rhi, updates) || !ensureUniforms(rhi) || !ensureFields(rhi, updates) ||
        (m_locate && (!ensureValues(rhi, updates) || !ensureLocator(rhi, updates) ||
                      !ensureLocatorBindings(rhi) || !ensureLocatorPipeline(rhi, frame))) ||
        (m_bedLocate && !ensureBedPipeline(rhi, frame)) || !ensurePipeline(rhi, frame) ||
        !ensureFieldPipeline(rhi, frame) || !ensureDecalPipelines(rhi, frame) ||
        !ensureGroundPipeline(rhi, frame))
        return false;
    if (m_forward && !ensureForwardPipeline(rhi, frame))
        return false;
    m_visible = m_visible && m_forward; // Lever B: without B-F's lists, every leaf's box
    if (m_visible && !ensureVisibility(rhi, frame))
        return false;
    // Rim walls (G-D2b R, 2026-12-16): drawn on B-F's leaf lists, painted by its paint or Lever B's.
    m_walls = m_forward && m_rimWallsAllowed && m_locator->hasWalls();
    m_stats.locatorRevision = m_locatorRevision; // C-6 M2
    if (m_locate && !cullLeaves(rhi, updates, frame))
        return false;
    if (m_locate)
        writeLocatorUniforms(rhi, updates, frame);
    if (!m_locate || m_bedLocate) // S4: at the bed the skirt still draws by the mesh pipeline
        writeUniforms(rhi, updates, frame);
    m_stats.decal = m_decal;
    m_stats.locator = m_locate;
    m_stats.bed = m_bedLocate;
    m_stats.visibility = m_visible; // Lever B
    m_stats.locatorShader = m_locate ? m_locatorShader : 0;
    m_stats.fieldLayers = m_drawFields ? int(m_fields->layers.size()) : 0;
    m_stats.chunks = int(m_ranges.size());
    m_stats.triangles = int(m_cellVertexCount / 3);
    m_stats.skirtTriangles = int((m_vertexCount - m_cellVertexCount) / 3);
    m_stats.ownedBytes = ownedBytes();
    m_draw = m_vertexCount > 0 || m_locate;
    return true;
}

bool MeshPass::texturesFit(QRhi *rhi) const
{
    const qint64 limit = rhi->resourceLimit(QRhi::TextureSizeMax);
    const auto rows = [](qint64 texels, qint64 width) { return (texels + width - 1) / width; };
    const qint64 triangles = qint64(m_mesh->triangles);
    // The cells and the edges, one texel each; a field's values, one per triangle.
    qint64 narrow = std::max<qint64>(m_mesh->cellCount, qint64(m_mesh->edgeSlopes.size()));
    if (m_drawFields)
        narrow = std::max(narrow, triangles);
    if (m_values)
        narrow = std::max(narrow, qint64(m_values->vertexCount)); // S3: the vertex depths
    // The decal's corners and a field's corner colors, three per triangle.
    const bool wide = (m_mesh->onGround && triangles > 0) || m_drawFields;
    return rows(narrow, kCellTextureWidth) <= limit &&
           (!wide ||
            (kCornerTextureWidth <= limit && cornerTextureRows(m_mesh->triangles) <= limit));
}

qint64 MeshPass::ownedBytes() const
{
    const qint64 row = kCellTextureWidth;
    qint64 bytes = qint64(m_vertexCount) * kVertexBytes;
    bytes += row * m_textureRows * 5;     // the colors (RGBA8) and the flags (R8)
    bytes += row * m_edgeTextureRows * 9; // the edges' colors, widths (R32F) and flags
    bytes += qint64(kCornerTextureWidth) * m_cornerRows * 16; // M5: the corners (RGBA32F)
    for (const FieldGpu &field : m_fieldGpu)
        bytes += (field.valueRows > 0 ? row * field.valueRows * 16 : 16) +
                 qint64(kCornerTextureWidth) * field.colorRows * 4;
    if (m_leafList)
        bytes += m_leafList->size();               // S4b: the drawn leaves' list
    bytes += textureBytes(m_visibleIds) + textureBytes(m_visibleDepth); // Lever B: its target
    return bytes + m_locatorBytes + m_valuesBytes; // S2: the locator's tables; S3: the values
}

std::vector<std::pair<const char *, qint64>> MeshPass::ownedBytesByPart() const
{
    // As ownedBytes() counts them: the 1 x 1 stand-ins of the corners and of a field's colors
    // count nothing, a field's 1 x 1 values texture counts its 16 bytes.
    qint64 fields = 0;
    for (const FieldGpu &field : m_fieldGpu)
        fields +=
            textureBytes(field.values) + (field.colorRows > 0 ? textureBytes(field.colors) : 0);
    return {
        {"vertices", qint64(m_vertexCount) * kVertexBytes},
        {"colors", textureBytes(m_colorTexture)},
        {"flags", textureBytes(m_flagTexture)},
        {"edgeColors", textureBytes(m_edgeColorTexture)},
        {"edgeWidths", textureBytes(m_edgeWidthTexture)},
        {"edgeFlags", textureBytes(m_edgeFlagTexture)},
        {"corners", m_cornerRows > 0 ? textureBytes(m_cornerTexture) : 0},
        {"fields", fields},
        {"leafList", m_leafList ? qint64(m_leafList->size()) : 0},
        {"locatorVertices", textureBytes(m_locatorVertices)},
        {"locatorRecords", textureBytes(m_locatorTriangles)},
        {"locatorBins", textureBytes(m_locatorBins)},
        {"locatorCandidates", textureBytes(m_locatorCandidates)},
        {"locatorTables", textureBytes(m_locatorTables)},
        {"locatorLeaves", textureBytes(m_locatorLeaves)},
        {"cellValues", textureBytes(m_cellValues) + textureBytes(m_cellValuesBack)},
        {"vertexDepths", textureBytes(m_vertexDepth) + textureBytes(m_vertexDepthBack)},
        {"visibility", textureBytes(m_visibleIds) + textureBytes(m_visibleDepth)}, // Lever B
    };
}

bool MeshPass::wantsDecal() const
{
    // S4: a bare geometry owning its depth at the bed asks for it too (the locator paints it).
    return m_mesh && ((m_mesh->onGround && (!m_mesh->chunks.empty() || locatorFitsMesh())) ||
                      (m_mesh->ownDepth && locatorFitsMesh()));
}

bool MeshPass::locatorFitsMesh() const
{
    return m_mesh && m_locator && !m_locator->leaves.empty() &&
           m_locator->cellCount == m_mesh->cellCount && m_locator->triangles == m_mesh->triangles;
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
    m_stats.uploadedBytes += qint64(m_vertexCount) * kVertexBytes;
    return true;
}

bool MeshPass::ensureTextures(QRhi *rhi, QRhiResourceUpdateBatch *updates, bool fill)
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
        m_colorsUp = false;
        ++m_cellTexturesMade;
        m_selectionRevision = 0;
        m_uploadedFlags.clear();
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
        m_slopesUp = false;
        m_colorsRevision = 0;
        m_colorsUp = false;
        ++m_cellTexturesMade;
        m_selectionRevision = 0;
        m_uploadedEdgeFlags.clear();
        m_bindingsChanged = true;
    }
    // Owner 2026-12-10 (M5): on the ground the decal's fragments need every corner of their
    // triangle: three RGBA32F texels per display triangle, anchor-relative, in the order of the
    // triangle's vertices; the longest edge sizes the slab the decal paints within. Off the
    // ground a 1 x 1 stand-in keeps the binding, as one does for the terrain's depth.
    // S2: the locator's fragments find their triangle by its tables: no corners then.
    const bool corners =
        m_mesh->onGround && m_mesh->triangles > 0 && !m_locate && !m_mesh->chunks.empty();
    const std::size_t width = std::size_t(kCornerTextureWidth);
    const int cornerRows = corners ? cornerTextureRows(m_mesh->triangles) : 0;
    if (!m_cornerTexture || cornerRows != m_cornerRows) {
        m_cornerTexture.reset(
            rhi->newTexture(QRhiTexture::RGBA32F,
                            cornerRows > 0 ? QSize(kCornerTextureWidth, cornerRows) : QSize(1, 1)));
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
        m_stats.uploadedBytes += qint64(texels.size() * sizeof(float));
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
    // C6b: the edge strokes travel with the colors; without any, the flag goes off (the
    // textures are rewritten only to clear strokes they held). S5e E3'(b): the slope rule
    // reads the geometry's edge slopes in the width texture instead, so its restyle uploads no
    // edge data: they go up once while the rule draws.
    const std::size_t edgeCount = m_mesh->edgeSlopes.size();
    const bool edgesFit = colorsFit && edgeCount > 0 && m_colors->edgeColors.size() == edgeCount &&
                          m_colors->edgeWidths.size() == edgeCount;
    const bool slopeRule = colorsFit && edgeCount > 0 && m_colors->slopeStrokes.on;
    const bool colorsDue = wantColors != m_colorsRevision || !m_colorsUp;
    const bool edgesDue = colorsDue && (edgesFit || m_perEdge);
    const bool slopesDue =
        colorsDue ? slopeRule && (edgesDue || !m_slopesUp) : m_slopeRule.on && !m_slopesUp;
    // Scalability S1: of the flags, only the rows a selection changed are written (one row for a
    // click, whatever the mesh's size); flags that do not fit are written as none, once.
    const bool flagsFit = m_selection && m_selection->cellCount == m_mesh->cellCount &&
                          m_selection->flags.size() >= std::size_t(m_mesh->cellCount);
    const quint64 wantFlags = flagsFit ? m_selection->revision : 0;
    const bool flagsDue = wantFlags != m_selectionRevision || m_uploadedFlags.size() != texelCount;
    // Owner 2026-12-10: the mesh layer's selected edges travel with the flags; their texture is
    // written while some are selected, or once more to clear the ones it held. Owner
    // 2026-12-12: and while the boundary conditions' ring is coded in them.
    const bool edgeFlagsFit =
        flagsFit && edgeCount > 0 && m_selection->edgeFlags.size() == edgeCount;
    const bool edgesSelected = edgeFlagsFit && m_selection->selectedEdges > 0;
    const bool ringed = edgeFlagsFit && m_selection->ringEdges > 0;
    const bool edgeFlagsDue = flagsDue && (edgesSelected || ringed || m_edgesSelected || m_ringed);
    // Long frames Step 3 (2026-12-20): each from its snapshot's own memory, nothing copied
    // (uploadCellRows; zeros from a static block): at 10M quads ~130 MB went up, copied three
    // times, in the frame the locator first drew. Whole in this frame; or (fill) whole rows
    // within what the tables left of the budget, a cursor across them, the flags too, nothing
    // taken as up until all is (a newer snapshot part way starts over; nothing drawn shows
    // them meanwhile, and a texture written part way counts as not holding its old content).
    struct Piece {
        QRhiTexture *texture;
        const void *data; // null: zeros
        std::size_t texels;
        std::size_t texelBytes;
        int rows;
        bool *uploaded;             // the Stats flag a write sets
        std::vector<quint8> *flags; // the flags written, for S1's compare (fill)
    };
    std::vector<Piece> pieces;
    if (colorsDue) {
        pieces.push_back({m_colorTexture.get(), colorsFit ? m_colors->colors.data() : nullptr,
                          std::size_t(m_mesh->cellCount), 4, rows, &m_stats.uploadedColors,
                          nullptr});
        if (edgesDue) {
            pieces.push_back({m_edgeColorTexture.get(),
                              edgesFit ? m_colors->edgeColors.data() : nullptr, edgeCount, 4,
                              m_edgeTextureRows, &m_stats.uploadedEdges, nullptr});
            pieces.push_back({m_edgeWidthTexture.get(),
                              edgesFit ? m_colors->edgeWidths.data() : nullptr, edgeCount, 4,
                              m_edgeTextureRows, &m_stats.uploadedEdges, nullptr});
        }
    }
    if (slopesDue)
        pieces.push_back({m_edgeWidthTexture.get(), m_mesh->edgeSlopes.data(), edgeCount, 4,
                          m_edgeTextureRows, &m_stats.uploadedEdges, nullptr});
    if (fill && flagsDue) {
        pieces.push_back({m_flagTexture.get(), flagsFit ? m_selection->flags.data() : nullptr,
                          std::size_t(m_mesh->cellCount), 1, rows, &m_stats.uploadedSelection,
                          &m_fillFlags});
        if (edgeFlagsDue)
            pieces.push_back({m_edgeFlagTexture.get(),
                              edgesSelected || ringed ? m_selection->edgeFlags.data() : nullptr,
                              edgeCount, 1, m_edgeTextureRows, &m_stats.uploadedSelection,
                              &m_fillEdgeFlags});
    }
    const std::size_t cellWidth = std::size_t(kCellTextureWidth);
    qint64 bytes = 0;
    if (!fill) {
        for (const Piece &piece : pieces) {
            bytes += uploadCellRows(updates, piece.texture, piece.data, piece.texels,
                                    piece.texelBytes, 0, piece.rows);
            *piece.uploaded = true;
        }
        m_cellsPending = false;
    } else {
        const std::array<quint64, 4> key{wantColors, wantFlags, m_cellTexturesMade,
                                         quint64(colorsDue) | quint64(edgesDue) << 1 |
                                             quint64(slopesDue) << 2 | quint64(flagsDue) << 3 |
                                             quint64(edgeFlagsDue) << 4};
        if (key != m_cellFillKey) {
            m_cellFillKey = key;
            m_cellFillPiece = 0;
            m_cellFillRow = 0;
        }
        const qint64 tables = m_stats.locatorBytes; // the tables had the budget first
        while (m_cellFillPiece < int(pieces.size())) {
            const Piece &piece = pieces[std::size_t(m_cellFillPiece)];
            const qint64 rowBytes = qint64(cellWidth * piece.texelBytes);
            const qint64 spent = tables + bytes;
            if (spent > 0 && m_uploadBudget - spent < rowBytes)
                break;
            const int count = int(std::clamp<qint64>((m_uploadBudget - spent) / rowBytes, 1,
                                                     piece.rows - m_cellFillRow));
            if (piece.flags) {
                if (m_cellFillRow == 0)
                    piece.flags->assign(cellWidth * std::size_t(piece.rows), 0u);
                const std::size_t from = std::size_t(m_cellFillRow) * cellWidth;
                const std::size_t to =
                    std::min(piece.data ? piece.texels : 0, from + std::size_t(count) * cellWidth);
                const auto *source = static_cast<const quint8 *>(piece.data);
                if (from < to)
                    std::copy(source + from, source + to,
                              piece.flags->begin() + std::ptrdiff_t(from));
            }
            // Written part way: until all is up, the texture holds neither old nor new.
            if (piece.texture == m_colorTexture.get())
                m_colorsUp = false;
            else if (piece.texture == m_edgeWidthTexture.get())
                m_slopesUp = false;
            else if (piece.texture == m_flagTexture.get())
                m_uploadedFlags.clear();
            else if (piece.texture == m_edgeFlagTexture.get())
                m_edgesSelected = true; // it may hold flagged edges: cleared if none come
            bytes += uploadCellRows(updates, piece.texture, piece.data, piece.texels,
                                    piece.texelBytes, m_cellFillRow, count);
            *piece.uploaded = true;
            m_cellFillRow += count;
            if (m_cellFillRow == piece.rows) {
                ++m_cellFillPiece;
                m_cellFillRow = 0;
            }
        }
        m_stats.cellBytes += bytes;
        m_cellsPending = m_cellFillPiece < int(pieces.size());
        if (m_cellsPending)
            m_stats.uploadsPending = true;
    }
    m_stats.uploadedBytes += bytes;
    if (!m_cellsPending) {
        if (colorsDue) {
            if (edgesDue)
                m_slopesUp = false; // the width texture holds the strokes' widths
            m_perEdge = edgesFit;
            m_slopeRule = slopeRule ? m_colors->slopeStrokes : MeshColorsSnapshot::SlopeStrokes{};
            m_colorsRevision = wantColors;
            m_colorsUp = true;
        }
        if (slopesDue)
            m_slopesUp = true;
        if (fill && flagsDue) {
            m_uploadedFlags = std::move(m_fillFlags);
            if (edgeFlagsDue)
                m_uploadedEdgeFlags = std::move(m_fillEdgeFlags);
            m_edgesSelected = edgesSelected;
            m_ringed = ringed;
            m_selectionRevision = wantFlags;
        }
        m_cellFillKey = {};
        m_cellFillPiece = 0;
        m_cellFillRow = 0;
    }
    m_stats.styledEdges = m_perEdge || m_slopeRule.on ? int(m_mesh->edgeSlopes.size()) : 0;
    if (!fill && flagsDue) {
        std::vector<quint8> texels(texelCount, 0u);
        if (flagsFit)
            std::copy_n(m_selection->flags.cbegin(), std::size_t(m_mesh->cellCount),
                        texels.begin());
        m_stats.stagedBytes += qint64(texels.size()); // S1's compare copy goes to QRhi too
        qint64 written =
            uploadChangedRows(updates, m_flagTexture.get(), std::move(texels), m_uploadedFlags);
        if (edgeFlagsDue) {
            std::vector<quint8> edgeTexels(
                std::size_t(kCellTextureWidth) * std::size_t(m_edgeTextureRows), 0u);
            if (edgesSelected || ringed)
                std::copy_n(m_selection->edgeFlags.cbegin(), edgeCount, edgeTexels.begin());
            m_stats.stagedBytes += qint64(edgeTexels.size());
            written += uploadChangedRows(updates, m_edgeFlagTexture.get(), std::move(edgeTexels),
                                         m_uploadedEdgeFlags);
        }
        m_edgesSelected = edgesSelected;
        m_ringed = ringed;
        m_selectionRevision = wantFlags;
        m_stats.uploadedSelection = written > 0;
        m_stats.uploadedBytes += written;
    }
    m_stats.selected = flagsFit ? m_selection->selectedCount : 0;
    // The textures hold the marks until the next ones are whole; their list may be gone by then.
    m_stats.selectedEdges = m_edgesSelected && m_selection ? m_selection->selectedEdges : 0;
    m_stats.ringEdges = m_ringed && m_selection ? m_selection->ringEdges : 0;
    m_stats.coupledCells = flagsFit ? m_selection->coupledCells : 0;
    return true;
}

bool MeshPass::ensureUniforms(QRhi *rhi)
{
    // Phase D: under fields, a second slot per chunk draws the edges and the selection over them.
    // Owner 2026-12-10 (imagery on the Ground): one more per chunk, unbiased, for the ground draw.
    const quint32 needed = quint32(m_ranges.size()) * (m_drawFields ? 3u : 2u);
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
    const int colorRows = cornerTextureRows(triangles);
    const bool changed = fields.revision != m_fieldsRevision;
    if (m_fieldGpu.size() != fields.layers.size())
        ++m_fieldObjectsMade; // S2: the locator's bindings hold the layers' objects
    m_fieldGpu.resize(fields.layers.size());
    const bool rebind = m_fieldBindings != m_bindingsMade;
    for (std::size_t l = 0; l < fields.layers.size(); ++l) {
        const MeshFieldLayer &layer = fields.layers[l];
        FieldGpu &gpu = m_fieldGpu[l];
        // S3: a layer read from the values (VertexDepth, CellDepth) has no per-triangle
        // textures: 1 x 1 stand-ins keep its bindings; the locator binds the values textures.
        const bool corners = layer.source == MeshFieldLayer::Source::Corners;
        const bool colored = layer.kind == MeshFieldLayer::Kind::Colors;
        const int wantValueRows = corners ? valueRows : 0;
        const int wantColorRows = colored && corners ? colorRows : 0;
        bool made = false;
        if (gpu.source != layer.source) {
            gpu.source = layer.source;
            ++m_fieldObjectsMade; // the locator's slots for the layer change
        }
        if (!gpu.block) {
            gpu.block.reset(
                rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, kFieldBytes));
            if (!gpu.block->create())
                return false;
            made = true;
        }
        if (!gpu.values || gpu.valueRows != wantValueRows) {
            gpu.values.reset(rhi->newTexture(
                QRhiTexture::RGBA32F,
                wantValueRows > 0 ? QSize(kCellTextureWidth, wantValueRows) : QSize(1, 1)));
            if (!gpu.values->create())
                return false;
            gpu.valueRows = wantValueRows;
            made = true;
        }
        if (!gpu.colors || gpu.colorRows != wantColorRows) {
            gpu.colors.reset(rhi->newTexture(
                QRhiTexture::RGBA8,
                wantColorRows > 0 ? QSize(kCornerTextureWidth, wantColorRows) : QSize(1, 1)));
            if (!gpu.colors->create())
                return false;
            gpu.colorRows = wantColorRows;
            made = true;
        }
        if (made)
            ++m_fieldObjectsMade;
        if (changed || made) {
            // The corners' values, w 1 where all three are set (a NaN corner draws nothing).
            // S3: a layer read from the values uploads none (its stand-ins stay as made).
            std::vector<float> values(
                corners ? width * std::size_t(std::max(valueRows, 1)) * 4 : std::size_t(4), 0.0f);
            for (std::size_t t = 0; corners && t < std::min(triangles, layer.values.size()); ++t) {
                const std::array<float, 3> &v = layer.values[t];
                if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]))
                    continue;
                float *texel = values.data() + 4 * t;
                std::copy(v.begin(), v.end(), texel);
                texel[3] = 1.0f;
            }
            if (corners)
                updates->uploadTexture(
                    gpu.values.get(),
                    QRhiTextureUploadEntry(
                        0, 0,
                        QRhiTextureSubresourceUploadDescription(
                            values.data(), quint32(values.size() * sizeof(float)))));
            // Colors: the corners' premultiplied colors as RGBA8, three texels per triangle.
            std::vector<quint32> colors(wantColorRows > 0 ? std::size_t(kCornerTextureWidth) *
                                                                std::size_t(wantColorRows)
                                                          : std::size_t(1),
                                        0u);
            if (colored && corners)
                for (std::size_t t = 0; t < std::min(triangles, layer.colors.size()); ++t)
                    for (std::size_t k = 0; k < 3; ++k) {
                        const QRgb c = layer.colors[t][k];
                        colors[3 * t + k] = quint32(qRed(c)) | quint32(qGreen(c)) << 8 |
                                            quint32(qBlue(c)) << 16 | quint32(qAlpha(c)) << 24;
                    }
            if (corners)
                updates->uploadTexture(
                    gpu.colors.get(),
                    QRhiTextureUploadEntry(
                        0, 0,
                        QRhiTextureSubresourceUploadDescription(
                            colors.data(), quint32(colors.size() * sizeof(quint32)))));
            // The Field block: mode, limits, below, levels (and half widths), colors; S3: the
            // ramp's range and above color, its colors packed four to a uvec4.
            std::vector<float> block(kFieldBytes / sizeof(float), 0.0f);
            const bool bands = layer.kind == MeshFieldLayer::Kind::Bands;
            const std::size_t count = std::min(
                layer.levels.size(), std::size_t(bands ? kMaxFieldLevels - 1 : kMaxFieldLevels));
            block[0] = float(int(layer.kind));
            block[1] = float(count);
            block[2] = layer.values.empty() && corners ? 0.0f : 1.0f;
            block[3] = float(int(layer.source));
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
            if (!layer.ramp.colors.empty()) {
                const MeshFieldRamp &ramp = layer.ramp;
                block[kFieldRangeAt] = fieldLimit(ramp.low);
                block[kFieldRangeAt + 1] = fieldLimit(ramp.high);
                block[kFieldRangeAt + 2] = fieldLimit(ramp.logFloor);
                block[kFieldRangeAt + 3] = 0.0f; // unused
                putPremultiplied(block.data() + kFieldAboveAt, ramp.above);
                std::vector<quint32> words(std::size_t(MeshFieldRamp::kTexels), 0u);
                for (std::size_t i = 0; i < words.size() && i < ramp.colors.size(); ++i) {
                    const QRgb c = ramp.colors[i];
                    words[i] = quint32(qRed(c)) | quint32(qGreen(c)) << 8 |
                               quint32(qBlue(c)) << 16 | quint32(qAlpha(c)) << 24;
                }
                std::memcpy(block.data() + kFieldRampAt, words.data(),
                            words.size() * sizeof(quint32));
            }
            updates->updateDynamicBuffer(gpu.block.get(), 0, kFieldBytes, block.data());
            m_stats.uploadedFields = true;
            if (corners)
                m_stats.uploadedBytes +=
                    qint64(values.size() * sizeof(float) + colors.size() * sizeof(quint32));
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
    m_groundPipeline.reset();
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
    ++m_stats.pipelinesMade;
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
    ++m_stats.pipelinesMade;
    m_fieldPipeline = std::move(pipeline);
    return true;
}

bool MeshPass::ensureDecalPipelines(QRhi *rhi, const FrameContext &frame)
{
    if (!m_decal || m_locate)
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
        ++m_stats.pipelinesMade;
    }
    if (m_drawFields && !m_decalFieldPipeline) {
        m_decalFieldPipeline =
            makePipeline(rhi, "mesh_field.frag", m_fieldGpu.front().bindings.get(),
                         frame.decalDescriptor, sampleCount, QRhiGraphicsPipeline::Always, false);
        if (!m_decalFieldPipeline)
            return false;
        ++m_stats.pipelinesMade;
    }
    return true;
}

bool MeshPass::ensureGroundPipeline(QRhi *rhi, const FrameContext &frame)
{
    // Only while the ground decal paints the ground (the cells at their bed and the skirt are
    // part of it).
    if (!frame.groundDecal || m_decal || m_groundPipeline)
        return true;
    m_groundPipeline =
        makePipeline(rhi, "mesh_cells.frag", m_bindings.get(), frame.descriptor, m_sampleCount,
                     QRhiGraphicsPipeline::GreaterOrEqual, true, false);
    if (!m_groundPipeline)
        return false;
    ++m_stats.pipelinesMade;
    return true;
}

int MeshPass::locatorDraws() const
{
    const int layers = m_drawFields ? int(m_fields->layers.size()) : 0;
    return std::max(1, (layers + kLocatorFieldsPerDraw - 1) / kLocatorFieldsPerDraw);
}

int MeshPass::locatorSlots() const
{
    return locatorDraws() + (m_bedLocate ? 1 : 0);
}

bool MeshPass::ensureValues(QRhi *rhi, QRhiResourceUpdateBatch *updates)
{
    const std::size_t width = std::size_t(kCellTextureWidth);
    const bool fit = m_values && m_values->values && m_values->cellCount == m_mesh->cellCount &&
                     m_values->values->cellDepth.size() == std::size_t(m_values->cellCount) &&
                     m_values->values->shown.size() == std::size_t(m_values->cellCount) &&
                     m_values->values->vertexDepth.size() == std::size_t(m_values->vertexCount);
    const quint64 want = fit ? m_values->revision : 0;
    if (want == 0) {
        // Nothing to show: the layers read from the values draw none (locate.stage.w).
        if (m_cellValues || m_vertexDepth || m_valuesUploading) {
            m_cellValues.reset();
            m_vertexDepth.reset();
            m_cellValuesBack.reset();
            m_vertexDepthBack.reset();
            m_valuesBytes = 0;
            m_valuesUploading = 0;
            ++m_fieldObjectsMade; // the locator's bindings held the textures
        }
        m_valuesRevision = 0;
        return true;
    }
    if (want == m_valuesRevision) {
        m_valuesUploading = 0; // a step that went back to what is shown drops its slices
        return true;
    }
    const FastSurfaceValues &values = *m_values->values;
    const int cellRows = std::max(1, int((std::size_t(m_values->cellCount) + width - 1) / width));
    const int vertexRows =
        std::max(1, int((std::size_t(m_values->vertexCount) + width - 1) / width));
    const auto sized = [&](const std::unique_ptr<QRhiTexture> &texture, int rows) {
        return texture && texture->pixelSize() == QSize(kCellTextureWidth, rows);
    };
    if (want != m_valuesUploading) {
        // A new step: into the back pair, from its first row (a newer step restarts: it wins).
        if (!sized(m_cellValuesBack, cellRows)) {
            m_cellValuesBack.reset(
                rhi->newTexture(QRhiTexture::R32F, QSize(kCellTextureWidth, cellRows)));
            if (!m_cellValuesBack->create())
                return false;
        }
        if (!sized(m_vertexDepthBack, vertexRows)) {
            m_vertexDepthBack.reset(
                rhi->newTexture(QRhiTexture::R32F, QSize(kCellTextureWidth, vertexRows)));
            if (!m_vertexDepthBack->create())
                return false;
        }
        m_valuesUploading = want;
        m_valuesCursor = 0;
    }
    // Whole rows within the budget, one at least: the cells' rows, then the vertices'.
    const qint64 rowBytes = qint64(width) * 4;
    const int total = cellRows + vertexRows;
    // Long frames Step 3 (2026-12-20): never in a frame that wrote the locator's tables or the
    // per-cell textures under the budget (Step 2 gave them what the tables left), so the frame
    // the locator first draws carries none.
    if (m_stats.locatorBytes > 0 || m_stats.cellBytes > 0) {
        m_stats.uploadsPending = true;
        return true;
    }
    const int rows = int(std::clamp<qint64>(std::max<qint64>(m_uploadBudget, rowBytes) / rowBytes,
                                            1, total - m_valuesCursor));
    const auto upload = [&](QRhiTexture *texture, int first, int count,
                            const std::vector<float> &texels) {
        QRhiTextureSubresourceUploadDescription run(texels.data(),
                                                    quint32(texels.size() * sizeof(float)));
        run.setDestinationTopLeft(QPoint(0, first));
        run.setSourceSize(QSize(kCellTextureWidth, count));
        updates->uploadTexture(texture, QRhiTextureUploadEntry(0, 0, run));
        m_stats.uploadedBytes += qint64(texels.size() * sizeof(float));
    };
    constexpr quint32 kHidden = 0x80000000u;
    constexpr quint32 kNoDepth = 0x7f800000u; // +infinity: no depth
    int cursor = m_valuesCursor;
    const int end = cursor + rows;
    if (cursor < cellRows) {
        const int first = cursor;
        const int count = std::min(end, cellRows) - first;
        std::vector<float> texels(std::size_t(count) * width);
        const std::size_t cells = values.cellDepth.size();
        for (std::size_t i = 0; i < texels.size(); ++i) {
            const std::size_t c = std::size_t(first) * width + i;
            quint32 word = kHidden | kNoDepth; // past the cells: hidden, no depth
            if (c < cells) {
                const float d = values.cellDepth[c];
                word = values.shown[c] ? 0u : kHidden;
                if (std::isfinite(d)) {
                    const float clamped = std::max(d, 0.0f); // dry under every cutoff anyway
                    quint32 bits = 0;
                    std::memcpy(&bits, &clamped, sizeof(bits));
                    word |= bits;
                } else {
                    word |= kNoDepth;
                }
            }
            std::memcpy(&texels[i], &word, sizeof(float));
        }
        upload(m_cellValuesBack.get(), first, count, texels);
        cursor += count;
    }
    if (cursor < end) {
        const int first = cursor - cellRows;
        const int count = end - cursor;
        std::vector<float> texels(std::size_t(count) * width,
                                  std::numeric_limits<float>::quiet_NaN());
        const std::size_t begin = std::size_t(first) * width;
        const std::size_t available =
            begin < values.vertexDepth.size() ? values.vertexDepth.size() - begin : 0;
        std::copy_n(values.vertexDepth.cbegin() + std::ptrdiff_t(begin),
                    std::min(texels.size(), available), texels.begin());
        upload(m_vertexDepthBack.get(), first, count, texels);
        cursor += count;
    }
    m_valuesCursor = cursor;
    m_stats.uploadedValues = true;
    if (cursor < total) {
        m_stats.uploadsPending = true;
        return true;
    }
    // Whole: the back pair is shown from this frame; the pair shown takes the next step.
    std::swap(m_cellValues, m_cellValuesBack);
    std::swap(m_vertexDepth, m_vertexDepthBack);
    m_valuesRevision = want;
    m_valuesUploading = 0;
    m_valuesCursor = 0;
    m_valuesBytes = 0;
    for (const std::unique_ptr<QRhiTexture> *texture :
         {&m_cellValues, &m_vertexDepth, &m_cellValuesBack, &m_vertexDepthBack})
        if (*texture)
            m_valuesBytes +=
                qint64((*texture)->pixelSize().width()) * (*texture)->pixelSize().height() * 4;
    ++m_fieldObjectsMade; // the locator's bindings take the front pair
    return true;
}

bool MeshPass::ensureLocator(QRhi *rhi, QRhiResourceUpdateBatch *updates)
{
    // The stand-ins for a draw's empty field slots: a 1 x 1 texture each and an empty block.
    if (!m_fieldValuePlaceholder) {
        m_fieldValuePlaceholder.reset(rhi->newTexture(QRhiTexture::RGBA32F, QSize(1, 1)));
        if (!m_fieldValuePlaceholder->create())
            return false;
        const float zero[4] = {};
        updates->uploadTexture(
            m_fieldValuePlaceholder.get(),
            QRhiTextureUploadEntry(
                0, 0, QRhiTextureSubresourceUploadDescription(zero, quint32(sizeof(zero)))));
    }
    if (!m_fieldColorPlaceholder) {
        m_fieldColorPlaceholder.reset(rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
        if (!m_fieldColorPlaceholder->create())
            return false;
        const quint32 zero = 0u;
        updates->uploadTexture(
            m_fieldColorPlaceholder.get(),
            QRhiTextureUploadEntry(
                0, 0, QRhiTextureSubresourceUploadDescription(&zero, quint32(sizeof(zero)))));
    }
    if (!m_fieldBlockPlaceholder) {
        m_fieldBlockPlaceholder.reset(
            rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, kFieldBytes));
        if (!m_fieldBlockPlaceholder->create())
            return false;
        const std::vector<float> zeros(kFieldBytes / sizeof(float), 0.0f);
        updates->updateDynamicBuffer(m_fieldBlockPlaceholder.get(), 0, kFieldBytes, zeros.data());
    }
    const MeshLocatorSnapshot &locator = *m_locator;
    // The leaves' height bands: the ground's when bands for this locator are set, else the
    // leaves' own (the bed's). Texel 8 of each leaf (mesh_locate.vert).
    const std::size_t per = std::size_t(MeshLocatorSnapshot::kTexelsPerLeaf);
    const MeshLocatorBands *bands = m_bands && m_bands->locatorRevision == locator.revision &&
                                            m_bands->minMax.size() == locator.leaves.size() * 2
                                        ? m_bands.get()
                                        : nullptr;
    const quint64 bandsWanted = bands ? bands->revision : 0;
    const auto writeBands = [&] {
        for (std::size_t l = 0; l < locator.leaves.size(); ++l) {
            float *t = m_leafTexels.data() + l * per * 4;
            t[32] = bands ? bands->minMax[2 * l] : float(locator.leaves[l].minHeight);
            t[33] = bands ? bands->minMax[2 * l + 1] : float(locator.leaves[l].maxHeight);
        }
    };
    if (locator.revision == m_locatorRevision) {
        if (bandsWanted == m_bandsRevision)
            return true;
        // New bands: the leaves alone (a tile landing), never the tables.
        writeBands();
        const qint64 uploaded =
            uploadTable(rhi, updates, m_locatorLeaves, QRhiTexture::RGBA32F, m_leafTexels.data(),
                        locator.leaves.size() * per, 16, kLocatorTableWidth);
        if (uploaded < 0)
            return false;
        m_bandsRevision = bandsWanted;
        m_stats.uploadedBands = true;
        m_stats.uploadedBytes += uploaded;
        return true;
    }
    // Long frames Step 2 (2026-12-20): a new locator's tables (a newer one part way starts over)
    // overwrite the old ones, whose locator is not drawn from here on, and go up over frames.
    const bool starting = locator.revision != m_locatorFilling;
    if (starting) {
        m_locatorFilling = locator.revision;
        m_locatorFillTable = 0;
        m_locatorFillRow = 0;
        m_locatorRevision = 0;
        m_locatorBytes = 0;
        m_locatorBindings.clear(); // they hold the tables
        m_bedBindings.reset();     // likewise
        m_bedFarBindings.reset();  // S4c: likewise
        writeLeaves(locator);
        writeBands();
        m_locatorFillBands = bandsWanted;
    }
    // Slice D: two leaf vertex entries per RGBA32F texel (QRhi has no RG32F) and two 16-bit
    // leaf-local candidates per R32UI texel (no R16UI): the builder pads both to an even count.
    // Seams: the seam points after the vertex entries, one texel each (the fragment stage has
    // no sampler to spare). Rim walls: the walls' feet after the seam points, one texel each.
    // One RGBA32UI texel per record; R32UI leafTables (the records' topology triangles, the
    // leaves' edge tables). Then the leaves.
    struct Table {
        std::unique_ptr<QRhiTexture> *texture;
        QRhiTexture::Format format;
        const void *data;
        std::size_t texels;
        std::size_t texelBytes;
        const void *tail = nullptr;
        std::size_t tailTexels = 0;
        const void *tail2 = nullptr;
        std::size_t tail2Texels = 0;
    };
    const Table tables[] = {
        {&m_locatorVertices, QRhiTexture::RGBA32F, locator.leafVertexXY.data(),
         locator.leafVertexXY.size() / 4, 16, locator.seamPoints.data(),
         locator.seamPoints.size() / 4, locator.wallFeet.data(), locator.wallFeet.size() / 4},
        {&m_locatorTriangles, QRhiTexture::RGBA32UI, locator.triangleWords.data(),
         locator.triangleWords.size() / 4, 16},
        {&m_locatorBins, QRhiTexture::RG32UI, locator.bins.data(), locator.bins.size() / 2, 8},
        {&m_locatorCandidates, QRhiTexture::R32UI, locator.candidates.data(),
         locator.candidates.size() / 2, 4},
        {&m_locatorTables, QRhiTexture::R32UI, locator.leafTables.data(), locator.leafTables.size(),
         4},
        {&m_locatorLeaves, QRhiTexture::RGBA32F, m_leafTexels.data(), locator.leaves.size() * per,
         16},
    };
    constexpr int kTables = int(std::size(tables));
    // Long frames Step 3 (2026-12-20): every table's texture made at the fill's start (no rows
    // written), so the fill frames can make the locator's bindings and pipelines (warmUp).
    if (starting)
        for (const Table &t : tables)
            if (uploadTable(rhi, updates, *t.texture, t.format, t.data, t.texels, t.texelBytes,
                            kLocatorTableWidth, t.tail, t.tailTexels, t.tail2, t.tail2Texels, 0,
                            0) < 0)
                return false;
    // Whole rows within the budget, one at least, the cursor across the tables.
    const std::size_t w = std::size_t(kLocatorTableWidth);
    qint64 bytes = 0;
    while (m_locatorFillTable < kTables) {
        const Table &t = tables[m_locatorFillTable];
        const qint64 rowBytes = qint64(w * t.texelBytes);
        if (bytes > 0 && m_uploadBudget - bytes < rowBytes)
            break;
        const std::size_t all = t.texels + t.tailTexels + t.tail2Texels;
        const int rows = std::max(1, int((all + w - 1) / w));
        const int count = int(
            std::clamp<qint64>((m_uploadBudget - bytes) / rowBytes, 1, rows - m_locatorFillRow));
        const qint64 uploaded = uploadTable(rhi, updates, *t.texture, t.format, t.data, t.texels,
                                            t.texelBytes, kLocatorTableWidth, t.tail, t.tailTexels,
                                            t.tail2, t.tail2Texels, m_locatorFillRow, count);
        if (uploaded < 0)
            return false;
        bytes += uploaded;
        m_locatorFillRow += count;
        if (m_locatorFillRow == rows) {
            m_locatorBytes += qint64(rows) * rowBytes;
            ++m_locatorFillTable;
            m_locatorFillRow = 0;
        }
    }
    m_stats.uploadedLocator = true;
    m_stats.uploadedBytes += bytes;
    m_stats.locatorBytes += bytes;
    if (m_locatorFillTable < kTables) {
        m_stats.uploadsPending = true;
        return true;
    }
    // Whole: the locator draws from this frame.
    m_locatorRevision = locator.revision;
    m_locatorFilling = 0;
    m_bandsRevision = m_locatorFillBands;
    m_stats.uploadedBands = m_locatorFillBands != 0;
    return true;
}

void MeshPass::writeLeaves(const MeshLocatorSnapshot &locator)
{
    const std::size_t per = std::size_t(MeshLocatorSnapshot::kTexelsPerLeaf);
    // The leaves: anchor and first bin; the frame's columns; the inverse's rows; the box (the
    // height band is ensureLocator's writeBands; mesh_locate.vert); S4: the heights' offset and
    // the triangle count (texel 11).
    m_leafTexels.assign(locator.leaves.size() * per * 4, 0.0f);
    qint64 records = 0;
    for (std::size_t l = 0; l < locator.leaves.size(); ++l) {
        const MeshLocatorLeaf &leaf = locator.leaves[l];
        float *t = m_leafTexels.data() + l * per * 4;
        const Vec3d rel = leaf.anchor - locator.anchor;
        t[0] = float(rel.x);
        t[1] = float(rel.y);
        t[2] = float(rel.z);
        t[3] = float(leaf.firstBin);
        for (int k = 0; k < 3; ++k) {
            t[4 * (1 + k)] = float(leaf.toWorld[std::size_t(3 * k)]);
            t[4 * (1 + k) + 1] = float(leaf.toWorld[std::size_t(3 * k + 1)]);
            t[4 * (1 + k) + 2] = float(leaf.toWorld[std::size_t(3 * k + 2)]);
            t[4 * (4 + k)] = float(leaf.fromWorld[std::size_t(3 * k)]);
            t[4 * (4 + k) + 1] = float(leaf.fromWorld[std::size_t(3 * k + 1)]);
            t[4 * (4 + k) + 2] = float(leaf.fromWorld[std::size_t(3 * k + 2)]);
        }
        t[28] = float(leaf.centerX);
        t[29] = float(leaf.centerY);
        t[30] = float(leaf.halfX);
        t[31] = float(leaf.halfY);
        // Slice D: the leaf's table offsets, 16 bits a float (exact), texels 9 and 10.
        t[36] = float(leaf.firstTriangle & 0xffffu);
        t[37] = float(leaf.firstTriangle >> 16);
        t[38] = float(leaf.firstVertex & 0xffffu);
        t[39] = float(leaf.firstVertex >> 16);
        t[40] = float(leaf.firstEdge & 0xffffu);
        t[41] = float(leaf.firstEdge >> 16);
        t[42] = float(leaf.firstVertexId & 0xffffu); // S3: the vertex depths' ids
        t[43] = float(leaf.firstVertexId >> 16);
        t[44] = float(leaf.firstHeight & 0xffffu); // S4: the entries' heights, texel 11
        t[45] = float(leaf.firstHeight >> 16);
        t[46] = float(leaf.triangleCount);
        t[48] = float(leaf.firstGrid & 0xffffu); // S4c: the far grid and its tolerance, texel 12
        t[49] = float(leaf.firstGrid >> 16);
        t[50] = float(leaf.depthTolerance);
        // Seams: its seam points' first texel in the vertices texture, their count and the
        // slack, texel 13.
        const quint32 firstSeam = quint32(locator.leafVertexXY.size() / 4) + leaf.firstSeam;
        t[52] = float(firstSeam & 0xffffu);
        t[53] = float(firstSeam >> 16);
        t[54] = float(leaf.seamCount);
        t[55] = float(leaf.seamSlack);
        // Rim walls: its walls' first word in leafTables and their count, texel 14; their feet's
        // first texel in the vertices texture (after the seam points, two a wall), texel 15.
        t[56] = float(leaf.firstWall & 0xffffu);
        t[57] = float(leaf.firstWall >> 16);
        t[58] = float(leaf.wallCount);
        const quint32 firstFoot =
            quint32((locator.leafVertexXY.size() + locator.seamPoints.size()) / 4) +
            2 * leaf.firstWallIndex;
        t[60] = float(firstFoot & 0xffffu);
        t[61] = float(firstFoot >> 16);
        records += leaf.triangleCount;
    }
    m_locatorRecords = records;
}

QRhiTexture *MeshPass::locatorTableForTests(LocatorTable which) const
{
    switch (which) {
    case LocatorTable::Vertices:
        return m_locatorVertices.get();
    case LocatorTable::Triangles:
        return m_locatorTriangles.get();
    case LocatorTable::Bins:
        return m_locatorBins.get();
    case LocatorTable::Candidates:
        return m_locatorCandidates.get();
    case LocatorTable::Tables:
        return m_locatorTables.get();
    }
    return nullptr;
}

bool MeshPass::ensureLocatorBindings(QRhi *rhi)
{
    const int draws = locatorDraws();
    const int slotCount = locatorSlots(); // S4: one more for the bed's depth draw
    const int layers = m_drawFields ? int(m_fields->layers.size()) : 0;
    if (!m_locatorUniforms || m_locatorUniformSlots < quint32(slotCount)) {
        m_locatorUniformStride = quint32(rhi->ubufAligned(kLocateBytes));
        m_locatorUniformSlots = std::max<quint32>(quint32(slotCount), 2u);
        m_locatorUniforms.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                               m_locatorUniformSlots * m_locatorUniformStride));
        if (!m_locatorUniforms->create())
            return false;
        m_locatorBindings.clear();
        m_bedBindings.reset();
        m_bedFarBindings.reset(); // S4c
    }
    if (int(m_locatorBindings.size()) == draws && m_locatorBindingsMade == m_bindingsMade &&
        m_locatorFieldObjects == m_fieldObjectsMade && m_locatorBoundLayers == layers &&
        m_locatorBoundDepth == m_locateDepth)
        return true;
    // S3: the same layout every time (the binding points and types never change): existing
    // bindings take their new resources in place (a step swaps the values textures), the
    // pipeline stays; only a new count makes them, and the pipeline, anew.
    const bool make = int(m_locatorBindings.size()) != draws;
    if (make)
        m_locatorBindings.clear();
    const auto both =
        QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage;
    const auto fragment = QRhiShaderResourceBinding::FragmentStage;
    const auto field = [&](int index) {
        return index < layers ? &m_fieldGpu[std::size_t(index)] : nullptr;
    };
    // S3: slot 12 (the values) and 13 (the colors) of a layer: its own textures for a Corners
    // layer; the vertex depths and the cells' words for VertexDepth; the cells' words and the
    // 1 x 1 stand-in for CellDepth; the stand-ins while no step is whole (locate.stage.w 0).
    const auto valuesOf = [&](const FieldGpu *g) -> QRhiTexture * {
        if (!g)
            return m_fieldValuePlaceholder.get();
        switch (g->source) {
        case MeshFieldLayer::Source::VertexDepth:
            return m_vertexDepth ? m_vertexDepth.get() : m_fieldValuePlaceholder.get();
        case MeshFieldLayer::Source::CellDepth:
            return m_cellValues ? m_cellValues.get() : m_fieldValuePlaceholder.get();
        case MeshFieldLayer::Source::Corners:
            break;
        }
        return g->values.get();
    };
    const auto colorsOf = [&](const FieldGpu *g) -> QRhiTexture * {
        if (!g)
            return m_fieldColorPlaceholder.get();
        if (g->source == MeshFieldLayer::Source::VertexDepth)
            return m_cellValues ? m_cellValues.get() : m_fieldColorPlaceholder.get();
        return g->colors.get();
    };
    // Metal sampler binding (2026-12-19): a draw's bindings, those its vertex stage reads too
    // (0, 3, 4, 6, 18) in `shared`: both stages for the locator's, the fragment's alone for the
    // visibility paint's (m_visibleLists says why).
    const auto listOf = [&](const FieldGpu *a, const FieldGpu *b,
                            QRhiShaderResourceBinding::StageFlags shared) {
        return std::vector<QRhiShaderResourceBinding>{
            QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                0, shared, m_locatorUniforms.get(), kLocateBytes),
            QRhiShaderResourceBinding::sampledTexture(1, fragment, m_colorTexture.get(),
                                                      m_sampler.get()),
            QRhiShaderResourceBinding::sampledTexture(2, fragment, m_flagTexture.get(),
                                                      m_sampler.get()),
            QRhiShaderResourceBinding::sampledTexture(3, shared, m_locatorVertices.get(),
                                                      m_sampler.get()), // S4: mesh_bed.vert too
            QRhiShaderResourceBinding::sampledTexture(4, shared, m_locatorTriangles.get(),
                                                      m_sampler.get()),
            QRhiShaderResourceBinding::sampledTexture(5, fragment, m_locatorBins.get(),
                                                      m_sampler.get()),
            QRhiShaderResourceBinding::sampledTexture(6, shared, m_locatorLeaves.get(),
                                                      m_sampler.get()),
            QRhiShaderResourceBinding::sampledTexture(7, fragment, m_locatorCandidates.get(),
                                                      m_sampler.get()),
            QRhiShaderResourceBinding::sampledTexture(8, fragment, m_edgeColorTexture.get(),
                                                      m_sampler.get()),
            QRhiShaderResourceBinding::sampledTexture(
                9, fragment, m_locateDepth ? m_locateDepth : m_depthPlaceholder.get(),
                m_sampler.get()),
            QRhiShaderResourceBinding::sampledTexture(10, fragment, m_edgeWidthTexture.get(),
                                                      m_sampler.get()),
            QRhiShaderResourceBinding::sampledTexture(11, fragment, m_edgeFlagTexture.get(),
                                                      m_sampler.get()),
            QRhiShaderResourceBinding::sampledTexture(12, fragment, valuesOf(a), m_sampler.get()),
            QRhiShaderResourceBinding::sampledTexture(13, fragment, colorsOf(a), m_sampler.get()),
            QRhiShaderResourceBinding::sampledTexture(14, fragment, valuesOf(b), m_sampler.get()),
            QRhiShaderResourceBinding::sampledTexture(15, fragment, colorsOf(b), m_sampler.get()),
            QRhiShaderResourceBinding::uniformBuffer(
                16, fragment, a ? a->block.get() : m_fieldBlockPlaceholder.get()),
            QRhiShaderResourceBinding::uniformBuffer(
                17, fragment, b ? b->block.get() : m_fieldBlockPlaceholder.get()),
            QRhiShaderResourceBinding::sampledTexture(18, shared, m_locatorTables.get(),
                                                      m_sampler.get())};
    };
    m_visibleLists.resize(std::size_t(draws));
    for (int d = 0; d < draws; ++d) {
        const FieldGpu *a = field(d * kLocatorFieldsPerDraw);
        const FieldGpu *b = field(d * kLocatorFieldsPerDraw + 1);
        std::unique_ptr<QRhiShaderResourceBindings> made;
        if (make)
            made.reset(rhi->newShaderResourceBindings());
        QRhiShaderResourceBindings *bindings =
            make ? made.get() : m_locatorBindings[std::size_t(d)].get();
        const std::vector<QRhiShaderResourceBinding> list = listOf(a, b, both);
        bindings->setBindings(list.cbegin(), list.cend());
        m_visibleLists[std::size_t(d)] = listOf(a, b, fragment); // Metal sampler binding
        if (make) {
            if (!bindings->create())
                return false;
            m_locatorBindings.push_back(std::move(made));
        } else {
            bindings->updateResources();
        }
    }
    // Metal sampler binding (2026-12-19): the bed's draws bind the vertex stage's bindings alone
    // (m_bedBindings says why); S4c: the far grids' draw its own copy (the member says why).
    const auto vertex = QRhiShaderResourceBinding::VertexStage;
    for (std::unique_ptr<QRhiShaderResourceBindings> *bed : {&m_bedBindings, &m_bedFarBindings}) {
        const bool create = make || !*bed;
        if (create)
            bed->reset(rhi->newShaderResourceBindings());
        (*bed)->setBindings({QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                                 0, vertex, m_locatorUniforms.get(), kLocateBytes),
                             QRhiShaderResourceBinding::sampledTexture(
                                 3, vertex, m_locatorVertices.get(), m_sampler.get()),
                             QRhiShaderResourceBinding::sampledTexture(
                                 4, vertex, m_locatorTriangles.get(), m_sampler.get()),
                             QRhiShaderResourceBinding::sampledTexture(
                                 6, vertex, m_locatorLeaves.get(), m_sampler.get()),
                             QRhiShaderResourceBinding::sampledTexture(
                                 18, vertex, m_locatorTables.get(), m_sampler.get())});
        if (create && !(*bed)->create())
            return false;
        if (!create)
            (*bed)->updateResources();
    }
    // Bed fix B-F: the forward paint's copies, one per draw, likewise (it alternates with the
    // locator's pipeline).
    if (make)
        m_forwardBindings.clear();
    for (int d = 0; d < draws; ++d) {
        const QRhiShaderResourceBindings *source = m_locatorBindings[std::size_t(d)].get();
        if (std::size_t(d) < m_forwardBindings.size()) {
            QRhiShaderResourceBindings *copy = m_forwardBindings[std::size_t(d)].get();
            copy->setBindings(source->cbeginBindings(), source->cendBindings());
            copy->updateResources();
            continue;
        }
        std::unique_ptr<QRhiShaderResourceBindings> copy(rhi->newShaderResourceBindings());
        copy->setBindings(source->cbeginBindings(), source->cendBindings());
        if (!copy->create())
            return false;
        m_forwardBindings.push_back(std::move(copy));
    }
    ++m_locatorBindingsUpdates; // Lever B: the paint's copies follow
    m_locatorBindingsMade = m_bindingsMade;
    m_locatorFieldObjects = m_fieldObjectsMade;
    m_locatorBoundLayers = layers;
    m_locatorBoundDepth = m_locateDepth;
    if (make) {
        m_locatorPipeline.reset(); // built against the bindings' layout
        m_bedPipeline.reset();     // S4: likewise
        m_bedFarPipeline.reset();  // S4c: likewise
        m_forwardPipeline.reset(); // B-F: likewise
        m_visibleIdPipeline.reset(); // Lever B: likewise
        m_visiblePipeline.reset();
        m_visibleBindings.clear();
    }
    return true;
}

bool MeshPass::ensureBedPipeline(QRhi *rhi, const FrameContext &frame)
{
    // S4: the bed's depth into the frame's own target (before the depth copy), nothing else:
    // the color is masked off, the depth test the ground's (reversed: GreaterOrEqual), a leaf
    // index per instance (S4b) and nothing else in (the triangles come from the locator's tables
    // through the locator's bindings).
    const std::vector<quint32> format = [&] {
        const QVector<quint32> f = frame.descriptor->serializedFormat();
        return std::vector<quint32>(f.cbegin(), f.cend());
    }();
    const int sampleCount = std::max(1, frame.sampleCount);
    if (m_bedPipeline && m_bedFarPipeline && frame.descriptor == m_bedDescriptor &&
        format == m_bedDescriptorFormat && sampleCount == m_bedSampleCount)
        return true;
    m_bedDescriptor = frame.descriptor;
    m_bedDescriptorFormat = format;
    m_bedSampleCount = sampleCount;
    const QShader vert = loadShader("mesh_bed.vert");
    const QShader farVert = loadShader("mesh_bed_far.vert"); // S4c: the far leaves' grids
    const QShader frag = loadShader("mesh_bed.frag");
    if (!vert.isValid() || !farVert.isValid() || !frag.isValid())
        return false;
    const auto make = [&](const QShader &stage) -> std::unique_ptr<QRhiGraphicsPipeline> {
        std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
        pipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, stage}, {QRhiShaderStage::Fragment, frag}});
        pipeline->setVertexInputLayout(leafListLayout());
        pipeline->setShaderResourceBindings(m_bedBindings.get());
        pipeline->setRenderPassDescriptor(frame.descriptor);
        pipeline->setSampleCount(sampleCount);
        pipeline->setDepthTest(true);
        pipeline->setDepthOp(QRhiGraphicsPipeline::GreaterOrEqual);
        pipeline->setDepthWrite(true);
        pipeline->setCullMode(QRhiGraphicsPipeline::None);
        QRhiGraphicsPipeline::TargetBlend blend;
        blend.colorWrite = QRhiGraphicsPipeline::ColorMask();
        pipeline->setTargetBlends({blend});
        if (!pipeline->create())
            return nullptr;
        ++m_stats.pipelinesMade;
        return pipeline;
    };
    m_bedPipeline = make(vert);
    m_bedFarPipeline = make(farVert);
    return m_bedPipeline && m_bedFarPipeline;
}

bool MeshPass::ensureLocatorPipeline(QRhi *rhi, const FrameContext &frame)
{
    const std::vector<quint32> format = [&] {
        const QVector<quint32> f = frame.decalDescriptor->serializedFormat();
        return std::vector<quint32>(f.cbegin(), f.cend());
    }();
    const int sampleCount = std::max(1, frame.sampleCount);
    // 4K quads fps (2026-12-15): on the ground, the shader without its bed mode
    // (mesh_locate_ground.frag: 29 to 35 % of a 4K frame at 10M quads).
    const bool ground = !m_bedLocate;
    if (m_locatorPipeline && frame.decalDescriptor == m_locatorDescriptor &&
        format == m_locatorDescriptorFormat && sampleCount == m_locatorSampleCount &&
        ground == m_locatorGround && frame.decalStencil == m_decalStencil)
        return true;
    m_locatorDescriptor = frame.decalDescriptor;
    m_locatorDescriptorFormat = format;
    m_locatorSampleCount = sampleCount;
    m_locatorGround = ground;
    m_decalStencil = frame.decalStencil;
    const QShader vert = loadShader("mesh_locate.vert");
    QShader frag = loadShader(ground ? "mesh_locate_ground.frag" : "mesh_locate.frag");
    m_locatorShader = ground ? 2 : 1;
    if (ground && !frag.isValid()) { // a build without the variant: the whole shader, slower
        static bool warned = false;
        if (!warned) {
            warned = true;
            qWarning("3D view: mesh_locate_ground.frag is missing; the 2D mesh draws on the "
                     "ground with mesh_locate.frag");
        }
        frag = loadShader("mesh_locate.frag");
        m_locatorShader = 1;
    }
    if (!vert.isValid() || !frag.isValid())
        return false;
    m_forwardPipeline.reset(); // B-F: built against the same descriptor
    m_visiblePipeline.reset(); // Lever B: likewise
    m_locatorPipeline.reset(rhi->newGraphicsPipeline());
    m_locatorPipeline->setShaderStages(
        {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
    // The boxes come from the leaf texture, the leaf from the drawn leaves' list (S4b).
    m_locatorPipeline->setVertexInputLayout(leafListLayout());
    m_locatorPipeline->setShaderResourceBindings(m_locatorBindings.front().get());
    m_locatorPipeline->setRenderPassDescriptor(frame.decalDescriptor);
    m_locatorPipeline->setSampleCount(sampleCount);
    // No depth test: the terrain's depth is read in the shader; the pushed-back depth is written.
    m_locatorPipeline->setDepthTest(true);
    m_locatorPipeline->setDepthOp(QRhiGraphicsPipeline::Always);
    m_locatorPipeline->setDepthWrite(true);
    m_locatorPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_locatorPipeline->setTargetBlends({premultipliedOver()});
    if (m_decalStencil)
        takePixelsOnce(*m_locatorPipeline);
    if (!m_locatorPipeline->create())
        return false;
    ++m_stats.pipelinesMade;
    return true;
}

bool MeshPass::warmUp(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame)
{
    // Long frames Step 3 (2026-12-20): prepare()'s draw chain up to its cull, each step returning
    // at once when made; the first step that makes pipelines ends the frame's (making one
    // compiles its shaders on a first launch after a build or a driver update, and on Windows;
    // from Metal's own cache ~1 ms each).
    if (!ensureUniforms(rhi) || !ensureFields(rhi, updates) || !ensureLocatorBindings(rhi))
        return false;
    const int before = m_stats.pipelinesMade;
    const std::function<bool()> steps[] = {
        [&] { return ensureLocatorPipeline(rhi, frame); },
        [&] { return !m_bedLocate || ensureBedPipeline(rhi, frame); },
        [&] { return ensurePipeline(rhi, frame); },
        [&] { return ensureFieldPipeline(rhi, frame); },
        [&] { return ensureGroundPipeline(rhi, frame); },
        [&] { return !m_forward || ensureForwardPipeline(rhi, frame); },
        [&] { return !(m_visible && m_forward) || ensureVisibility(rhi, frame); },
    };
    for (const std::function<bool()> &step : steps) {
        if (!step())
            return false;
        if (m_stats.pipelinesMade > before)
            return true; // one step a frame
    }
    return true;
}

bool MeshPass::ensureForwardPipeline(QRhi *rhi, const FrameContext &frame)
{
    // Bed fix B-F (2026-12-15): the near leaves' triangles again after the depth copy, each
    // pixel shaded from its own (mesh_locate_forward.frag tests the frame's depth itself: the
    // paint writes the pushed-back depth, which a pipeline's depth test would compare instead).
    // The locator pipeline's state. A build without the pair keeps every leaf's box (slower),
    // said once.
    if (m_forwardPipeline)
        return true;
    const QShader vert = loadShader("mesh_bed_forward.vert");
    const QShader frag = loadShader("mesh_locate_forward.frag");
    if (!vert.isValid() || !frag.isValid() || m_forwardBindings.empty()) {
        static bool said = false;
        if (!std::exchange(said, true))
            qWarning("MeshPass: no forward paint shaders (mesh_bed_forward.vert, "
                     "mesh_locate_forward.frag): the mesh at its bed searches every leaf's box");
        m_forward = false;
        return true;
    }
    m_forwardPipeline.reset(rhi->newGraphicsPipeline());
    m_forwardPipeline->setShaderStages(
        {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
    m_forwardPipeline->setVertexInputLayout(leafListLayout());
    m_forwardPipeline->setShaderResourceBindings(m_forwardBindings.front().get());
    m_forwardPipeline->setRenderPassDescriptor(frame.decalDescriptor);
    m_forwardPipeline->setSampleCount(std::max(1, frame.sampleCount));
    m_forwardPipeline->setDepthTest(true);
    m_forwardPipeline->setDepthOp(QRhiGraphicsPipeline::Always);
    m_forwardPipeline->setDepthWrite(true);
    m_forwardPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_forwardPipeline->setTargetBlends({premultipliedOver()});
    if (m_decalStencil)
        takePixelsOnce(*m_forwardPipeline);
    if (m_forwardPipeline->create()) {
        ++m_stats.pipelinesMade;
        return true;
    }
    m_forwardPipeline.reset();
    return false;
}

void MeshPass::releaseVisibility()
{
    m_visiblePipeline.reset();
    m_visibleBindings.clear();
    m_visibleDepthPipeline.reset();
    m_visibleDepthBindings.reset();
    m_visibleDepthDescriptor = nullptr;
    m_visibleDepthFormat.clear();
    m_visibleIdPipeline.reset();
    m_visibleTarget.reset();
    m_visibleDescriptor.reset();
    m_visibleDepth.reset();
    m_visibleIds.reset();
}

bool MeshPass::ensureVisibility(QRhi *rhi, const FrameContext &frame)
{
    // Lever B (2026-12-16): without its shaders or R32UI textures, or when its target, bindings or
    // pipelines do not build on the device (Windows readiness: a shader Direct3D's compiler
    // refuses), the near leaves keep B-F's second rasterization and the buffer goes (said once).
    const auto without = [this](const char *why) {
        releaseVisibility();
        static bool said = false;
        if (!std::exchange(said, true))
            qWarning("MeshPass: no visibility buffer (%s): the mesh at its bed paints its near "
                     "leaves' triangles a second time",
                     why);
        m_visibleUnsupported = true;
        m_visible = false;
        return true;
    };
    if (m_visibleUnsupported) {
        m_visible = false;
        return true;
    }
    if (!rhi->isTextureFormatSupported(QRhiTexture::R32UI))
        return without("no R32UI textures");
    // The own target: the triangles' ids and their depth, the frame's size.
    bool fresh = false;
    if (!m_visibleIds) {
        m_visibleIds.reset(
            rhi->newTexture(QRhiTexture::R32UI, frame.pixelSize, 1, QRhiTexture::RenderTarget));
        m_visibleDepth.reset(
            rhi->newTexture(QRhiTexture::D32F, frame.pixelSize, 1, QRhiTexture::RenderTarget));
        if (!m_visibleIds->create() || !m_visibleDepth->create())
            return without("its textures did not build");
        QRhiTextureRenderTargetDescription description{QRhiColorAttachment(m_visibleIds.get())};
        description.setDepthTexture(m_visibleDepth.get());
        m_visibleTarget.reset(rhi->newTextureRenderTarget(description));
        m_visibleDescriptor.reset(m_visibleTarget->newCompatibleRenderPassDescriptor());
        m_visibleTarget->setRenderPassDescriptor(m_visibleDescriptor.get());
        if (!m_visibleTarget->create())
            return without("its target did not build");
        fresh = true;
    } else if (m_visibleIds->pixelSize() != frame.pixelSize) {
        m_visibleIds->setPixelSize(frame.pixelSize);
        m_visibleDepth->setPixelSize(frame.pixelSize);
        if (!m_visibleIds->create() || !m_visibleDepth->create() || !m_visibleTarget->create())
            return without("its target did not resize");
    }
    const auto fragment = QRhiShaderResourceBinding::FragmentStage;
    if (!m_visibleDepthBindings) {
        m_visibleDepthBindings.reset(rhi->newShaderResourceBindings());
        m_visibleDepthBindings->setBindings({QRhiShaderResourceBinding::sampledTexture(
            0, fragment, m_visibleDepth.get(), m_sampler.get())});
        if (!m_visibleDepthBindings->create())
            return without("its depth bindings did not build");
    }
    // The paint's bindings: each locator draw's, the fragment stage's alone (m_visibleLists),
    // with the ids.
    const bool remake = fresh || m_visibleBindings.size() != m_locatorBindings.size();
    if (remake || m_visibleBindingsSeen != m_locatorBindingsUpdates) {
        if (remake) {
            m_visibleBindings.clear();
            m_visiblePipeline.reset();
        }
        for (std::size_t d = 0; d < m_locatorBindings.size(); ++d) {
            std::vector<QRhiShaderResourceBinding> list = m_visibleLists[d];
            list.push_back(QRhiShaderResourceBinding::sampledTexture(
                19, fragment, m_visibleIds.get(), m_sampler.get()));
            if (remake) {
                std::unique_ptr<QRhiShaderResourceBindings> made(rhi->newShaderResourceBindings());
                made->setBindings(list.cbegin(), list.cend());
                if (!made->create())
                    return without("its paint bindings did not build");
                m_visibleBindings.push_back(std::move(made));
            } else {
                m_visibleBindings[d]->setBindings(list.cbegin(), list.cend());
                m_visibleBindings[d]->updateResources();
            }
        }
        m_visibleBindingsSeen = m_locatorBindingsUpdates;
    }
    // The ids and their depth: mesh_bed.vert's depth test and bias, the id written as is.
    if (!m_visibleIdPipeline) {
        const QShader vert = loadShader("mesh_bed_visible.vert");
        const QShader frag = loadShader("mesh_bed_visible.frag");
        if (!vert.isValid() || !frag.isValid())
            return without("mesh_bed_visible.vert/.frag missing");
        std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
        pipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
        pipeline->setVertexInputLayout(leafListLayout());
        pipeline->setShaderResourceBindings(m_bedBindings.get());
        pipeline->setRenderPassDescriptor(m_visibleDescriptor.get());
        pipeline->setDepthTest(true);
        pipeline->setDepthOp(QRhiGraphicsPipeline::GreaterOrEqual);
        pipeline->setDepthWrite(true);
        pipeline->setCullMode(QRhiGraphicsPipeline::None);
        pipeline->setTargetBlends({QRhiGraphicsPipeline::TargetBlend()}); // no blending
        if (!pipeline->create())
            return without("the mesh_bed_visible pipeline did not build");
        ++m_stats.pipelinesMade;
        m_visibleIdPipeline = std::move(pipeline);
    }
    // The own depth into the frame's, tested against what stands (no color).
    const std::vector<quint32> format = [&] {
        const QVector<quint32> f = frame.descriptor->serializedFormat();
        return std::vector<quint32>(f.cbegin(), f.cend());
    }();
    if (!m_visibleDepthPipeline || frame.descriptor != m_visibleDepthDescriptor ||
        format != m_visibleDepthFormat) {
        const QShader vert = loadShader("depth_copy.vert");
        const QShader frag = loadShader("depth_copy.frag");
        if (!vert.isValid() || !frag.isValid())
            return without("depth_copy.vert/.frag missing");
        std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
        pipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
        pipeline->setVertexInputLayout({});
        pipeline->setShaderResourceBindings(m_visibleDepthBindings.get());
        pipeline->setRenderPassDescriptor(frame.descriptor);
        pipeline->setSampleCount(std::max(1, frame.sampleCount));
        pipeline->setDepthTest(true);
        pipeline->setDepthOp(QRhiGraphicsPipeline::GreaterOrEqual);
        pipeline->setDepthWrite(true);
        pipeline->setCullMode(QRhiGraphicsPipeline::None);
        QRhiGraphicsPipeline::TargetBlend blend;
        blend.colorWrite = QRhiGraphicsPipeline::ColorMask();
        pipeline->setTargetBlends({blend});
        if (!pipeline->create())
            return without("its depth pipeline did not build");
        ++m_stats.pipelinesMade;
        m_visibleDepthPipeline = std::move(pipeline);
        m_visibleDepthDescriptor = frame.descriptor;
        m_visibleDepthFormat = format;
    }
    // The paint, after the depth copy: the locator pipeline's state, one full-screen triangle.
    if (!m_visiblePipeline) {
        const QShader vert = loadShader("depth_copy.vert");
        const QShader frag = loadShader("mesh_locate_visible.frag");
        if (!vert.isValid() || !frag.isValid())
            return without("mesh_locate_visible.frag missing");
        std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
        pipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
        pipeline->setVertexInputLayout({});
        pipeline->setShaderResourceBindings(m_visibleBindings.front().get());
        pipeline->setRenderPassDescriptor(frame.decalDescriptor);
        pipeline->setSampleCount(std::max(1, frame.sampleCount));
        pipeline->setDepthTest(true);
        pipeline->setDepthOp(QRhiGraphicsPipeline::Always);
        pipeline->setDepthWrite(true);
        pipeline->setCullMode(QRhiGraphicsPipeline::None);
        pipeline->setTargetBlends({premultipliedOver()});
        if (m_decalStencil)
            takePixelsOnce(*pipeline);
        if (m_visibleFailForTests || !pipeline->create())
            return without("the mesh_locate_visible pipeline did not build");
        ++m_stats.pipelinesMade;
        m_visiblePipeline = std::move(pipeline);
    }
    return true;
}

void MeshPass::writeLocatorUniforms(QRhi *rhi, QRhiResourceUpdateBatch *updates,
                                    const FrameContext &frame)
{
    const GlobeRenderer::FrameInput &input = frame.input;
    const CameraView &view = input.view;
    const bool zeroToOne = rhi->isClipDepthZeroToOne();
    const bool yUp = rhi->isYUpInNDC();
    float block[kLocateBytes / sizeof(float)] = {};
    const Vec3d &anchor = m_locator->anchor;
    const QMatrix4x4 viewFromAnchor = (view.viewMatrix() * Mat4d::translation(anchor)).toFloat();
    std::memcpy(block, viewFromAnchor.constData(), 64);
    const QMatrix4x4 projection =
        view.projectionMatrix(DepthConvention::Reversed, zeroToOne, !yUp).toFloat();
    std::memcpy(block + 16, projection.constData(), 64);
    // The view's inverse (a rigid transform: the eye's axes, its offset from the anchor) and the
    // projection's, for the ground points read back from the depth.
    const Vec3d right = view.right();
    const Vec3d offset = view.eye - anchor;
    const QMatrix4x4 anchorFromEye(
        float(right.x), float(view.up.x), float(-view.forward.x), float(offset.x), float(right.y),
        float(view.up.y), float(-view.forward.y), float(offset.y), float(right.z), float(view.up.z),
        float(-view.forward.z), float(offset.z), 0.0f, 0.0f, 0.0f, 1.0f);
    std::memcpy(block + 32, anchorFromEye.constData(), 64);
    const QMatrix4x4 eyeFromClip = projection.inverted();
    std::memcpy(block + 48, eyeFromClip.constData(), 64);
    const double dpr = std::max(input.devicePixelRatio, 1e-9);
    block[64] = float(frame.pixelSize.width());
    block[65] = float(frame.pixelSize.height());
    block[66] = float(dpr);
    block[67] = view.orthographic ? 1.0f : 0.0f;
    // The zenith at the locator's anchor in eye space: level ground's normal.
    const Vec3d zenith = input.globe ? anchor.normalized() : input.zenith;
    block[68] = float(right.dot(zenith));
    block[69] = float(view.up.dot(zenith));
    block[70] = float(-view.forward.dot(zenith));
    // R30: the sun in eye space (writeUniforms's rule), its strength the hillshade's.
    {
        const Vec3d up = input.zenith;
        Vec3d north = input.globe ? Vec3d(0.0, 0.0, 1.0) - up * up.z : Vec3d(0.0, 1.0, 0.0);
        if (north.length() < 1e-9)
            north = Vec3d(0.0, 1.0, 0.0);
        north = north.normalized();
        const Vec3d east = north.cross(up);
        const Vec3d local = GlobeRenderer::sunDirection(input);
        const Vec3d sun = east * local.x + north * local.y + up * local.z;
        block[72] = float(right.dot(sun));
        block[73] = float(view.up.dot(sun));
        block[74] = float(-view.forward.dot(sun));
        block[75] = input.hillshade ? float(std::clamp(input.shadingStrength, 0.0, 1.0)) : 0.0f;
    }
    block[76] = float(0.5 * m_edgeWidth * dpr);                   // edge half width, device px
    block[77] = float(0.5 * kSelectionEdgeWidth * dpr);           // selection outline half width
    block[78] = m_edgeFade ? float(kEdgeFadePixels * dpr) : 0.0f; // edges fade under this size
    block[79] = m_perEdge ? 1.0f : (m_slopeRule.on ? 2.0f : 0.0f); // C6b; S5e E3'(b): 2 the rule
    putColor(block + 80, m_edgeColor.isValid() ? m_edgeColor : QColor(Qt::transparent));
    putColor(block + 84, kSelectionFill);
    putColor(block + 88, kSelectionEdge);
    block[92] = input.hillshade ? float(std::max(input.sunBrightness, 0.0)) : 1.0f;
    // Owner 2026-12-10: the selected edges' stroke half width in device px; 0 while none is.
    block[94] = m_edgesSelected ? float(0.5 * kSelectedEdgeWidth * dpr) : 0.0f;
    // Rim walls: under the mesh-bed Ground the walls are ground (the decal paints them).
    block[95] = frame.groundDecal ? 1.0f : 0.0f;
    putDepthBias(block + 96, input); // S4: the bed's depth biased as the triangles' (mesh_bed.vert)
    block[98] = zeroToOne ? 1.0f : 0.0f;
    block[99] = yUp != rhi->isYUpInFramebuffer() ? 1.0f : 0.0f;
    GlobeRenderer::putDrapeMargin(block + 100, input);
    block[104] = float(MeshLocatorSnapshot::kGrid);
    block[105] = float(MeshLocatorSnapshot::kTexelsPerLeaf);
    block[106] = 0.0f;                      // S4b: free (the leaves come from their list)
    block[107] = m_bedLocate ? 1.0f : 0.0f; // S4: bed mode: the point must lie on the bed plane
    putRing(block + 112, m_selectionRevision != 0 ? m_selection.get() : nullptr, m_ringed, dpr);
    putSlopeRule(block + 164, m_slopeRule); // S5e E3'(b)
    // One slot per draw: the first draws the cells, each its two field layers, the last the
    // edges and the selection over everything.
    const int draws = locatorDraws();
    const int layers = m_drawFields ? int(m_fields->layers.size()) : 0;
    for (int d = 0; d < draws; ++d) {
        block[108] = d == 0 ? 1.0f : 0.0f;
        block[109] =
            float(std::clamp(layers - d * kLocatorFieldsPerDraw, 0, kLocatorFieldsPerDraw));
        block[110] = d == draws - 1 ? 1.0f : 0.0f;
        block[111] = m_cellValues && m_vertexDepth ? 1.0f : 0.0f; // S3: a step's values are up
        updates->updateDynamicBuffer(m_locatorUniforms.get(), quint32(d) * m_locatorUniformStride,
                                     kLocateBytes, block);
    }
    // S4: the bed's depth draw reads the same block (the matrices, the grid) from its own slot.
    if (m_bedLocate)
        updates->updateDynamicBuffer(m_locatorUniforms.get(),
                                     quint32(draws) * m_locatorUniformStride, kLocateBytes, block);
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
    block[46] = m_edgeFade ? float(kEdgeFadePixels * dpr) : 0.0f; // edges fade under this size
    block[47] = m_perEdge ? 1.0f : (m_slopeRule.on ? 2.0f : 0.0f); // C6b; S5e E3'(b): 2 the rule
    putColor(block + 48, m_edgeColor);
    putColor(block + 52, kSelectionFill);
    putColor(block + 56, kSelectionEdge);
    putDepthBias(block + 60, input);
    // R38: the sun's brightness, while the sun lights the cells (the hillshade, as block[43]).
    block[64] = input.hillshade ? float(std::max(input.sunBrightness, 0.0)) : 1.0f;
    block[65] = m_drawFields ? 1.0f : 0.0f; // Phase D: under fields, the cells alone
    // Owner 2026-12-10: the selected edges' stroke half width in device px; 0 while none is.
    block[66] = m_edgesSelected ? float(0.5 * kSelectedEdgeWidth * dpr) : 0.0f;
    putRing(block + 112, m_selectionRevision != 0 ? m_selection.get() : nullptr, m_ringed, dpr);
    putSlopeRule(block + 164, m_slopeRule); // S5e E3'(b)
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
    // Owner 2026-12-10 (imagery on the Ground): the ground draw, everything the cells draw, with
    // no depth bias: the imagery decal reads the ground point back from this depth, and the
    // biased color draw passes GreaterOrEqual over it. Owner 2026-12-11 (I3): every cell of the
    // bed, colored or not (the bed is ground; the imagery drapes on the whole of it).
    block[65] = 3.0f; // I3: mesh_cells.frag's ground mode
    block[60] = 0.0f;
    block[61] = 0.0f;
    writeSlots(groundSlot());
}

void MeshPass::drawRanges(QRhiCommandBuffer *commands, QRhiShaderResourceBindings *bindings,
                          quint32 firstSlot, std::size_t count, quint32 instances)
{
    const QRhiCommandBuffer::VertexInput vertexInput(m_vertices.get(), 0);
    for (std::size_t c = 0; c < count; ++c) {
        if (m_ranges[c].vertices == 0)
            continue;
        const QRhiCommandBuffer::DynamicOffset offset(0,
                                                      (firstSlot + quint32(c)) * m_uniformStride);
        commands->setShaderResources(bindings, 1, &offset);
        commands->setVertexInput(0, 1, &vertexInput);
        commands->draw(m_ranges[c].vertices, instances, m_ranges[c].firstVertex);
        ++m_stats.draws;
        m_stats.trianglesSubmitted += qint64(m_ranges[c].vertices / 3) * instances;
    }
}

void MeshPass::drawCells(QRhiCommandBuffer *commands, const FrameContext &frame,
                         QRhiGraphicsPipeline *cells, QRhiGraphicsPipeline *fields,
                         quint32 instances, std::size_t ranges)
{
    const QRhiViewport viewport(0.0f, 0.0f, float(frame.pixelSize.width()),
                                float(frame.pixelSize.height()));
    commands->setGraphicsPipeline(cells);
    commands->setViewport(viewport);
    drawRanges(commands, m_bindings.get(), 0, ranges, instances);
    if (!m_drawFields)
        return;
    // Phase D: the fields from the bottom up over the cells (the skirt has none), then the
    // edges and the selection over them.
    commands->setGraphicsPipeline(fields);
    commands->setViewport(viewport);
    for (const FieldGpu &field : m_fieldGpu)
        drawRanges(commands, field.bindings.get(), 0, m_cellRanges, instances);
    commands->setGraphicsPipeline(cells);
    commands->setViewport(viewport);
    drawRanges(commands, m_bindings.get(), quint32(m_ranges.size()), ranges, instances);
}

void MeshPass::recordBefore(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    // Lever B (2026-12-16): the near leaves' triangles once (the list's second run), each
    // pixel's id and depth into the pass's own target, from the Locate block's bed slot as
    // recordBed draws them; recordBed then writes the depth into the frame's and recordDecal
    // paints each pixel from its id.
    if (!m_draw || !m_visible || !commands)
        return;
    commands->beginPass(m_visibleTarget.get(), QColor(0, 0, 0, 0), {0.0f, 0});
    if (m_forwardCount > 0) {
        commands->setGraphicsPipeline(m_visibleIdPipeline.get());
        commands->setViewport(QRhiViewport(0.0f, 0.0f, float(frame.pixelSize.width()),
                                           float(frame.pixelSize.height())));
        const QRhiCommandBuffer::DynamicOffset offset(0, quint32(locatorDraws()) *
                                                             m_locatorUniformStride);
        commands->setShaderResources(m_bedBindings.get(), 1, &offset);
        const QRhiCommandBuffer::VertexInput list(
            m_leafList.get(), quint32(m_drawnLeaves.size() * sizeof(quint32))); // the near run
        commands->setVertexInput(0, 1, &list);
        commands->draw(3 * MeshLocatorSnapshot::kLeafTriangles, m_forwardCount);
        ++m_stats.draws;
        if (m_wallCount > 0) { // rim walls: their run after the near one, six vertices a wall
            const QRhiCommandBuffer::VertexInput walls(
                m_leafList.get(),
                quint32((m_drawnLeaves.size() + m_forwardCount) * sizeof(quint32)));
            commands->setVertexInput(0, 1, &walls);
            commands->draw(6 * m_maxWalls, m_wallCount);
            ++m_stats.draws;
        }
        m_stats.trianglesSubmitted += m_drawnRecords + 2 * m_drawnWalls;
        m_stats.bedTriangles += m_drawnRecords;
    }
    commands->endPass();
}

void MeshPass::recordGround(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    if (!m_draw || !commands || m_decal)
        return;
    if (m_bedLocate)
        recordBed(commands, frame); // S4: the bed's depth from the locator's tables
    if (!m_groundPipeline)
        return;
    commands->setGraphicsPipeline(m_groundPipeline.get());
    commands->setViewport(
        QRhiViewport(0.0f, 0.0f, float(frame.pixelSize.width()), float(frame.pixelSize.height())));
    // Rim walls: at the bed the locator's walls stand for the skirt.
    const std::size_t ranges = m_walls ? m_cellRanges : m_ranges.size();
    drawRanges(commands, m_bindings.get(), groundSlot(), ranges, 1);
    m_stats.skirtDrawn = m_stats.skirtDrawn || skirtIn(ranges);
}

void MeshPass::record(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    // Owner 2026-12-10 (M5): on the ground the cells drew as the decal (recordDecal).
    if (!m_draw || !commands || m_decal)
        return;
    // S4: at the bed the cells' depth comes from the locator's tables, before the depth copy
    // (under the mesh-bed Ground recordGround drew it); the locator paints them after the copy
    // (recordDecal). The skirt alone draws by the mesh pipeline here.
    if (m_bedLocate && !frame.groundDecal)
        recordBed(commands, frame);
    // Owner 2026-12-10: with the mesh bed the Ground the skirt is ground, painted by the ground
    // decal as the terrain is (recordGround drew its depth); the cells' colors leave it out.
    // Rim walls: at the bed the locator's walls stand for it.
    const std::size_t ranges = frame.groundDecal || m_walls ? m_cellRanges : m_ranges.size();
    drawCells(commands, frame, m_pipeline.get(), m_fieldPipeline.get(), 1, ranges);
    m_stats.skirtDrawn = m_stats.skirtDrawn || skirtIn(ranges);
}

bool MeshPass::skirtIn(std::size_t ranges) const
{
    for (std::size_t c = m_cellRanges; c < ranges && c < m_ranges.size(); ++c)
        if (m_ranges[c].vertices > 0)
            return true;
    return false;
}

void MeshPass::recordBed(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    // S4: one instanced draw: an instance per drawn leaf (S4b: its index from their list),
    // three vertices per record slot of the leaf (mesh_bed.vert clips the slots past the leaf's
    // triangles); nothing per triangle is held beyond the locator's own tables. The Locate
    // block's last slot is its. S4c: the near leaves so, from the list's second run; then the
    // far leaves' grids and the near backstops' (mesh_bed_far.vert, walls along their boxes),
    // from its third and fourth runs, one draw.
    const int leaves = int(m_drawnLeaves.size());
    m_stats.leaves = leaves;
    if (leaves == 0)
        return;
    const quint32 farCount = quint32(m_farLeaves.size());
    const quint32 nearCount = quint32(leaves) - farCount;
    const quint32 backstopCount = quint32(m_backstopLeaves.size()); // the fourth run, after the far
    const QRhiCommandBuffer::DynamicOffset offset(0,
                                                  quint32(locatorDraws()) * m_locatorUniformStride);
    const auto draw = [&](QRhiGraphicsPipeline *pipeline, QRhiShaderResourceBindings *bindings,
                          quint32 first, quint32 vertices, quint32 count) {
        commands->setGraphicsPipeline(pipeline);
        commands->setViewport(QRhiViewport(0.0f, 0.0f, float(frame.pixelSize.width()),
                                           float(frame.pixelSize.height())));
        commands->setShaderResources(bindings, 1, &offset);
        const QRhiCommandBuffer::VertexInput list(m_leafList.get(),
                                                  quint32(first * sizeof(quint32)));
        commands->setVertexInput(0, 1, &list);
        commands->draw(vertices, count);
        ++m_stats.draws;
    };
    if (nearCount > 0 && m_visible) {
        // Lever B: the near leaves' depth from the pass's own target (recordBefore drew it), one
        // full-screen write tested against what stands (where no triangle drew, the cleared
        // depth cannot win).
        commands->setGraphicsPipeline(m_visibleDepthPipeline.get());
        commands->setViewport(QRhiViewport(0.0f, 0.0f, float(frame.pixelSize.width()),
                                           float(frame.pixelSize.height())));
        commands->setShaderResources(m_visibleDepthBindings.get());
        commands->draw(3);
        ++m_stats.draws;
        m_stats.trianglesSubmitted += 1;
    } else if (nearCount > 0) {
        draw(m_bedPipeline.get(), m_bedBindings.get(), quint32(leaves),
             3 * MeshLocatorSnapshot::kLeafTriangles, nearCount);
        if (m_wallCount > 0) // rim walls: their run after the near one, six vertices a wall
            draw(m_bedPipeline.get(), m_bedBindings.get(), quint32(leaves) + nearCount,
                 6 * m_maxWalls, m_wallCount);
        m_stats.trianglesSubmitted += m_drawnRecords + 2 * m_drawnWalls;
        m_stats.bedTriangles += m_drawnRecords;
    }
    if (farCount + backstopCount > 0) {
        constexpr quint32 kGridTriangles = MeshLocatorSnapshot::kFarGridTriangles;
        const quint32 grids = farCount + backstopCount;
        draw(m_bedFarPipeline.get(), m_bedFarBindings.get(),
             quint32(leaves) + nearCount + m_wallCount, 3 * kGridTriangles, grids);
        m_stats.trianglesSubmitted += qint64(kGridTriangles) * grids;
        m_stats.bedTriangles += qint64(kGridTriangles) * grids;
    }
}

bool MeshPass::cullLeaves(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame)
{
    // S4b: the leaves whose boxes can be in the view, by each box's bounding sphere against the
    // frustum (the box the locator draws: the leaf's bed with the ground's band, so the bed's
    // triangles lie in it too), in increasing order: the order every leaf is drawn in, so a
    // pixel two boxes cover is painted as before. A margin of a meter and two pixels keeps a
    // box whose edge a pixel's anti-aliasing reaches.
    // S4c: at its bed, a drawn leaf with a far grid draws it instead of its triangles when its
    // cells are under a pixel: its longest edge spans at most one device pixel and its grid's
    // tolerance at most half of one, both at the nearest depth of its sphere (the owner's rule:
    // anything simplified is smaller than a pixel; the locator still finds the true cell under
    // each pixel). The list then holds three runs: every drawn leaf, in increasing order, for
    // the boxes (the top bit set for a far one: mesh_locate.vert hands its tolerance to the bed
    // test), the near leaves (their triangles) and the far ones (their grids).
    constexpr double kMarginMeters = 1.0;
    constexpr double kMarginPixels = 2.0;
    constexpr quint32 kFarBit = 0x80000000u;
    constexpr quint32 kGridOnlyBit = 0x40000000u; // B-F: a near leaf's box beside its triangles
    constexpr quint32 kWallBit = 0x20000000u;     // rim walls: a near leaf's walls
    const MeshLocatorSnapshot &locator = *m_locator;
    const std::size_t per = std::size_t(MeshLocatorSnapshot::kTexelsPerLeaf) * 4;
    const CameraView &view = frame.input.view;
    const bool farAllowed = m_far && m_bedLocate;
    const double devicePerLogical = view.viewport.height() > 0
                                        ? double(frame.pixelSize.height()) / view.viewport.height()
                                        : 1.0;
    std::vector<quint32> drawn;
    std::vector<quint32> listed;
    std::vector<quint32> near;
    std::vector<quint32> far;
    drawn.reserve(locator.leaves.size());
    listed.reserve(locator.leaves.size());
    qint64 records = 0;
    for (std::size_t l = 0; l < locator.leaves.size(); ++l) {
        const MeshLocatorLeaf &leaf = locator.leaves[l];
        const float *band = m_leafTexels.data() + l * per + 32; // texel 8: the band
        const double lo = std::min(leaf.minHeight, double(band[0]));
        const double hi = std::max(leaf.maxHeight, double(band[1]));
        const std::array<double, 9> &m = leaf.toWorld;
        const Vec3d mx{m[0], m[1], m[2]};
        const Vec3d my{m[3], m[4], m[5]};
        const Vec3d mh{m[6], m[7], m[8]};
        const Vec3d center = leaf.anchor + mh * (0.5 * (lo + hi));
        const double radius =
            mx.length() * leaf.halfX + my.length() * leaf.halfY + mh.length() * 0.5 * (hi - lo);
        if (m_culling && view.outsideFrustum(center, radius + kMarginMeters, kMarginPixels))
            continue;
        bool isFar = false;
        // Only where every leaf meeting the box (itself included) has a grid: no leaf without
        // one (off the mesh, or on its rim with the true skirt) meets a far leaf, and each near
        // leaf that does has a backstop.
        bool gridded = farAllowed && leaf.gridTolerance >= 0.0;
        for (quint32 k = 0; k < leaf.meetingCount && gridded; ++k)
            gridded =
                locator.leaves[locator.meetingLeaves[leaf.firstMeeting + k]].gridTolerance >= 0.0;
        if (gridded) {
            double perMeter = 0.0; // device pixels per meter at the sphere's nearest depth
            if (view.orthographic) {
                perMeter = view.pixelsPerUnitAt(1.0);
            } else {
                const double depth = (center - view.eye).dot(view.forward) - radius;
                if (depth > view.nearPlane)
                    perMeter = view.pixelsPerUnitAt(depth);
            }
            perMeter *= devicePerLogical;
            isFar = perMeter > 0.0 &&
                    leaf.longestEdge * std::max(mx.length(), my.length()) * perMeter <= 1.0 &&
                    leaf.depthTolerance * mh.length() * perMeter <= 0.5;
        }
        drawn.push_back(quint32(l));
        if (isFar) {
            far.push_back(quint32(l));
        } else {
            near.push_back(quint32(l));
            records += leaf.triangleCount;
        }
    }
    // The leaves whose box meets a far one's (the meeting lists are symmetric): their cells may
    // show a grid's depth (a ray slipping under an edge), so their boxes take their depth
    // tolerance (the top bit), and the near ones with a grid draw it under their triangles too
    // (a backstop the slipping ray meets).
    std::vector<char> meetsFar(locator.leaves.size(), 0);
    for (quint32 f : far) {
        const MeshLocatorLeaf &leaf = locator.leaves[f];
        for (quint32 k = 0; k < leaf.meetingCount; ++k)
            meetsFar[locator.meetingLeaves[leaf.firstMeeting + k]] = 1;
    }
    std::vector<quint32> backstop;
    for (quint32 l : drawn)
        listed.push_back(meetsFar[l] ? (l | kFarBit) : l);
    for (quint32 l : near)
        if (meetsFar[l] && locator.leaves[l].gridTolerance >= 0.0)
            backstop.push_back(l);
    std::vector<quint32> upload = std::move(listed);
    upload.insert(upload.end(), near.cbegin(), near.cend());
    // Rim walls (G-D2b R, 2026-12-16): the near leaves with walls, the wall bit set, right after
    // the near run, so the near draws take them too (mesh_bed.vert: six vertices a wall).
    m_wallCount = 0;
    m_drawnWalls = 0;
    m_maxWalls = 0;
    if (m_walls)
        for (quint32 l : near) {
            const quint32 walls = locator.leaves[l].wallCount;
            if (walls == 0)
                continue;
            upload.push_back(l | kWallBit);
            ++m_wallCount;
            m_drawnWalls += walls;
            m_maxWalls = std::max(m_maxWalls, walls);
        }
    upload.insert(upload.end(), far.cbegin(), far.cend());
    upload.insert(upload.end(), backstop.cbegin(), backstop.cend());
    // Bed fix B-F: the near leaves paint their own triangles (the list's second run, forward-
    // shaded); the far leaves and the near ones meeting a far one keep their boxes, a fifth run
    // in increasing order with the far bit. A near one's box paints only where its triangles
    // cannot: past its bed test's own tolerance, where a grid gave the depth (the second bit).
    // So a pixel a near leaf's triangle covers is painted by that triangle whichever leaf's
    // box its shown point falls in, and by nothing else.
    m_boxedFirst = quint32(upload.size());
    m_boxedCount = 0;
    m_forwardCount = 0;
    m_forwardRecords = 0;
    if (m_forward) {
        std::vector<char> isFar(locator.leaves.size(), 0);
        for (quint32 f : far)
            isFar[f] = 1;
        std::vector<quint32> boxed;
        for (std::size_t i = 0; i < drawn.size(); ++i) {
            const quint32 entry = upload[i];
            if (isFar[drawn[i]])
                boxed.push_back(entry);
            else if ((entry & kFarBit) != 0)
                boxed.push_back(entry | kGridOnlyBit);
        }
        m_boxedCount = quint32(boxed.size());
        m_forwardCount = quint32(near.size());
        m_forwardRecords = records;
        upload.insert(upload.end(), boxed.cbegin(), boxed.cend());
        m_forwardLeaves = near;
    } else {
        m_forwardLeaves.clear();
    }
    const quint32 bytes = // rim walls: their run makes five a leaf at most
        quint32(std::max<std::size_t>(5 * locator.leaves.size(), 1) * sizeof(quint32));
    bool fresh = false;
    if (!m_leafList || m_leafList->size() < bytes) {
        m_leafList.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, bytes));
        if (!m_leafList->create())
            return false;
        fresh = true;
    }
    if ((fresh || upload != m_leafUpload) && !upload.empty()) {
        const quint32 size = quint32(upload.size() * sizeof(quint32));
        updates->updateDynamicBuffer(m_leafList.get(), 0, size, upload.data());
        m_stats.uploadedBytes += size;
    }
    m_leafUpload = std::move(upload);
    m_drawnLeaves = std::move(drawn);
    m_farLeaves = std::move(far);
    m_backstopLeaves = std::move(backstop);
    m_drawnRecords = records; // S4c: the near leaves'
    m_stats.leavesCulled = int(locator.leaves.size() - m_drawnLeaves.size());
    m_stats.leavesFar = int(m_farLeaves.size());
    m_stats.leavesBackstop = int(m_backstopLeaves.size());
    m_stats.forwardLeaves = int(m_forwardLeaves.size());
    m_stats.wallLeaves = int(m_wallCount); // rim walls
    m_stats.boxedLeaves =
        !m_bedLocate ? 0 : (m_forward ? int(m_boxedCount) : int(m_drawnLeaves.size()));
    return true;
}

void MeshPass::recordDecal(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    if (!m_draw || !commands || !(m_decal || m_bedLocate))
        return;
    if (m_locate) {
        // Scalability S2: one instanced box per leaf of the locator, the cells found per pixel
        // (mesh_locate.vert/frag); one draw per two field layers. S4b: the drawn leaves alone,
        // a leaf index per instance from their list.
        const int leaves = int(m_drawnLeaves.size());
        m_stats.leaves = leaves;
        if (leaves == 0)
            return;
        m_stats.stencil = m_decalStencil;
        commands->setGraphicsPipeline(m_locatorPipeline.get());
        commands->setViewport(QRhiViewport(0.0f, 0.0f, float(frame.pixelSize.width()),
                                           float(frame.pixelSize.height())));
        if (m_forward && m_forwardPipeline) {
            // Bed fix B-F: per draw, the near leaves' triangles (mesh_bed.vert's slots, clipped
            // past each leaf's count), then the boxed leaves' boxes.
            const QRhiViewport viewport(0.0f, 0.0f, float(frame.pixelSize.width()),
                                        float(frame.pixelSize.height()));
            const QRhiCommandBuffer::VertexInput boxedList(m_leafList.get(),
                                                           quint32(m_boxedFirst * sizeof(quint32)));
            const QRhiCommandBuffer::VertexInput forwardList(
                m_leafList.get(), quint32(m_drawnLeaves.size() * sizeof(quint32))); // the near run
            const QRhiCommandBuffer::VertexInput wallList(
                m_leafList.get(),
                quint32((m_drawnLeaves.size() + m_forwardCount) * sizeof(quint32))); // rim walls
            for (std::size_t d = 0; d < m_locatorBindings.size(); ++d) {
                const QRhiCommandBuffer::DynamicOffset offset(0,
                                                              quint32(d) * m_locatorUniformStride);
                // Step F: the draw's paints take a pixel once, one more reference a draw.
                const quint32 reference = quint32(d) + 1;
                if (m_forwardCount > 0 && m_visible) {
                    // Lever B: one full-screen draw paints the near triangles' pixels from the
                    // ids.
                    commands->setGraphicsPipeline(m_visiblePipeline.get());
                    if (m_decalStencil)
                        commands->setStencilRef(reference);
                    commands->setViewport(viewport);
                    commands->setShaderResources(m_visibleBindings[d].get(), 1, &offset);
                    commands->draw(3);
                    ++m_stats.draws;
                    m_stats.trianglesSubmitted += 1;
                } else if (m_forwardCount > 0) {
                    commands->setGraphicsPipeline(m_forwardPipeline.get());
                    if (m_decalStencil)
                        commands->setStencilRef(reference);
                    commands->setViewport(viewport);
                    commands->setShaderResources(m_forwardBindings[d].get(), 1, &offset);
                    commands->setVertexInput(0, 1, &forwardList);
                    commands->draw(3 * MeshLocatorSnapshot::kLeafTriangles, m_forwardCount);
                    ++m_stats.draws;
                    if (m_wallCount > 0) { // rim walls: their run after the near one
                        commands->setVertexInput(0, 1, &wallList);
                        commands->draw(6 * m_maxWalls, m_wallCount);
                        ++m_stats.draws;
                    }
                    m_stats.trianglesSubmitted += m_forwardRecords + 2 * m_drawnWalls;
                }
                if (m_boxedCount > 0) {
                    commands->setGraphicsPipeline(m_locatorPipeline.get());
                    if (m_decalStencil)
                        commands->setStencilRef(reference);
                    commands->setViewport(viewport);
                    commands->setShaderResources(m_locatorBindings[d].get(), 1, &offset);
                    commands->setVertexInput(0, 1, &boxedList);
                    commands->draw(36, m_boxedCount);
                    ++m_stats.draws;
                    m_stats.trianglesSubmitted += qint64(12) * m_boxedCount;
                }
            }
            return;
        }
        const QRhiCommandBuffer::VertexInput list(m_leafList.get(), 0);
        for (std::size_t d = 0; d < m_locatorBindings.size(); ++d) {
            const QRhiCommandBuffer::DynamicOffset offset(0, quint32(d) * m_locatorUniformStride);
            if (m_decalStencil) // Step F: the draw's paints take a pixel once
                commands->setStencilRef(quint32(d) + 1);
            commands->setShaderResources(m_locatorBindings[d].get(), 1, &offset);
            commands->setVertexInput(0, 1, &list);
            commands->draw(36, quint32(leaves));
            ++m_stats.draws;
            m_stats.trianglesSubmitted += qint64(12) * leaves;
        }
        m_stats.leaves = leaves;
        return;
    }
    // Eight prism faces per triangle (mesh_cells.vert), the cells alone: no skirt on the ground.
    drawCells(commands, frame, m_decalPipeline.get(), m_decalFieldPipeline.get(), 8, m_cellRanges);
}

} // namespace openswmmvis::scene
