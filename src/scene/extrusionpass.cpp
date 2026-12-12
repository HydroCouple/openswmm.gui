/**
 * @file      extrusionpass.cpp
 * @brief     The subcatchments' prisms' QRhi pass.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/extrusionpass.h"

#include "scene/meshpass.h" // putDepthBias
#include "scene/scenecameramodel.h"

#include <QFile>

#include <rhi/qrhi.h>

#include <algorithm>
#include <cstring>

namespace openswmmvis::scene
{

namespace
{

constexpr quint32 kVertexBytes = sizeof(ExtrusionVertex);
constexpr quint32 kUniformBytes = 2 * 64 + 7 * 16; ///< extrusion.vert's Extrusion block.

QShader loadShader(const char *name)
{
    QFile file(QStringLiteral(":/scene/shaders/%1.qsb").arg(QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader();
}

/*! \brief Premultiplied source over the target. */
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

} // namespace

ExtrusionPass::ExtrusionPass() = default;

ExtrusionPass::~ExtrusionPass()
{
    release();
}

void ExtrusionPass::setGeometry(std::shared_ptr<const ExtrusionSnapshot> geometry)
{
    m_geometry = std::move(geometry);
}

void ExtrusionPass::setValues(std::shared_ptr<const ExtrusionValuesSnapshot> values)
{
    m_values = std::move(values);
}

void ExtrusionPass::release()
{
    m_pipeline.reset();
    m_bindings.reset();
    m_vertices.reset();
    m_uniforms.reset();
    m_dataTexture.reset();
    m_colorTexture.reset();
    m_sampler.reset();
    m_geometryRevision = 0;
    m_valuesRevision = 0;
    m_descriptor = nullptr;
    m_descriptorFormat.clear();
    m_sampleCount = 0;
    m_textureRows = 0;
    m_uniformStride = 0;
    m_uniformSlots = 0;
    m_bindingsChanged = false;
    m_ranges.clear();
    m_vertexCount = 0;
    m_draw = false;
    m_rhi = nullptr;
}

bool ExtrusionPass::prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame)
{
    m_stats = Stats();
    m_draw = false;
    if (rhi != m_rhi) {
        release();
        m_rhi = rhi;
    }
    if (!m_geometry || m_geometry->chunks.empty() || !m_values ||
        m_values->geometryRevision != m_geometry->revision ||
        m_values->featureCount != int(m_geometry->features.size()) ||
        m_values->texels.size() < 4 * m_geometry->features.size() ||
        m_values->colors.size() < m_geometry->features.size())
        return true;
    if (!rhi || !updates || !frame.descriptor)
        return false;
    // The vertex shader reads the lifts as floats; a device without them draws no prisms.
    if (!rhi->isTextureFormatSupported(QRhiTexture::RGBA32F))
        return true;
    if (!ensureGeometry(rhi, updates) || !ensureTextures(rhi, updates) || !ensureUniforms(rhi) ||
        !ensurePipeline(rhi, frame))
        return false;
    writeUniforms(rhi, updates, frame);
    m_stats.chunks = int(m_ranges.size());
    m_stats.triangles = int(m_vertexCount / 3);
    m_stats.features = int(m_geometry->features.size());
    m_draw = m_vertexCount > 0;
    return true;
}

bool ExtrusionPass::ensureGeometry(QRhi *rhi, QRhiResourceUpdateBatch *updates)
{
    if (m_vertices && m_geometryRevision == m_geometry->revision)
        return true;
    m_geometryRevision = 0;
    m_vertices.reset();
    m_ranges.clear();
    std::vector<ExtrusionVertex> vertices;
    vertices.reserve(m_geometry->vertexCount());
    for (const ExtrusionChunk &chunk : m_geometry->chunks) {
        Range range;
        range.anchor = chunk.anchor;
        range.firstVertex = quint32(vertices.size());
        range.vertices = quint32(chunk.vertices.size());
        vertices.insert(vertices.end(), chunk.vertices.cbegin(), chunk.vertices.cend());
        m_ranges.push_back(range);
    }
    m_vertexCount = quint32(vertices.size());
    if (m_vertexCount == 0) {
        m_geometryRevision = m_geometry->revision;
        return true;
    }
    m_vertices.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                    m_vertexCount * kVertexBytes));
    if (!m_vertices->create())
        return false;
    updates->uploadStaticBuffer(m_vertices.get(), vertices.data());
    m_geometryRevision = m_geometry->revision;
    m_stats.uploadedGeometry = true;
    return true;
}

bool ExtrusionPass::ensureTextures(QRhi *rhi, QRhiResourceUpdateBatch *updates)
{
    const int features = std::max(1, int(m_geometry->features.size()));
    const int rows = (features + kExtrusionTextureWidth - 1) / kExtrusionTextureWidth;
    if (!m_sampler) {
        m_sampler.reset(rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest,
                                        QRhiSampler::None, QRhiSampler::ClampToEdge,
                                        QRhiSampler::ClampToEdge));
        if (!m_sampler->create())
            return false;
    }
    if (!m_dataTexture || !m_colorTexture || rows != m_textureRows) {
        m_dataTexture.reset(
            rhi->newTexture(QRhiTexture::RGBA32F, QSize(kExtrusionTextureWidth, rows)));
        m_colorTexture.reset(
            rhi->newTexture(QRhiTexture::RGBA8, QSize(kExtrusionTextureWidth, rows)));
        if (!m_dataTexture->create() || !m_colorTexture->create())
            return false;
        m_textureRows = rows;
        m_valuesRevision = 0;
        m_bindingsChanged = true;
    }
    if (m_valuesRevision == m_values->revision)
        return true;
    const std::size_t texelCount = std::size_t(kExtrusionTextureWidth) * std::size_t(rows);
    const std::size_t n = m_geometry->features.size();
    std::vector<float> data(texelCount * 4, 0.0f);
    std::copy_n(m_values->texels.cbegin(), 4 * n, data.begin());
    std::vector<quint32> colors(texelCount, 0u);
    std::copy_n(m_values->colors.cbegin(), n, colors.begin());
    updates->uploadTexture(
        m_dataTexture.get(),
        QRhiTextureUploadEntry(0, 0,
                               QRhiTextureSubresourceUploadDescription(
                                   data.data(), quint32(data.size() * sizeof(float)))));
    updates->uploadTexture(
        m_colorTexture.get(),
        QRhiTextureUploadEntry(0, 0,
                               QRhiTextureSubresourceUploadDescription(
                                   colors.data(), quint32(colors.size() * sizeof(quint32)))));
    m_valuesRevision = m_values->revision;
    m_stats.uploadedValues = true;
    return true;
}

bool ExtrusionPass::ensureUniforms(QRhi *rhi)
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
             QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::VertexStage,
                                                       m_dataTexture.get(), m_sampler.get()),
             QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage,
                                                       m_colorTexture.get(), m_sampler.get())});
        if (!m_bindings->create())
            return false;
        m_bindingsChanged = false;
        m_pipeline.reset(); // Built against the bindings' layout.
    }
    return true;
}

bool ExtrusionPass::ensurePipeline(QRhi *rhi, const FrameContext &frame)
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

    const QShader vert = loadShader("extrusion.vert");
    const QShader frag = loadShader("extrusion.frag");
    if (!vert.isValid() || !frag.isValid())
        return false;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
    pipeline->setShaderStages({{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
    QRhiVertexInputLayout layout;
    layout.setBindings({{kVertexBytes}});
    layout.setAttributes(
        {{0, 0, QRhiVertexInputAttribute::Float3, 0}, {0, 1, QRhiVertexInputAttribute::UInt, 12}});
    pipeline->setVertexInputLayout(layout);
    pipeline->setShaderResourceBindings(m_bindings.get());
    pipeline->setRenderPassDescriptor(frame.descriptor);
    pipeline->setSampleCount(sampleCount);
    // Among the tiles (reversed depth: nearer is greater), writing their depth so the network's
    // layer and the haze see them. No culling: the windings of the slabs and rings vary; the
    // fragment shader turns each face's normal to the eye.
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

void ExtrusionPass::writeUniforms(QRhi *rhi, QRhiResourceUpdateBatch *updates,
                                  const FrameContext &frame)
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
    // The zenith at the view's target in eye space: a level cap's normal.
    const Vec3d right = view.right();
    block[36] = float(right.dot(input.zenith));
    block[37] = float(view.up.dot(input.zenith));
    block[38] = float(-view.forward.dot(input.zenith));
    // The sun in eye space, as MeshPass takes it; the walls are always lit by it (the hillshade
    // or not), so a prism reads as one.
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
        block[43] = float(std::clamp(input.shadingStrength, 0.0, 1.0));
    }
    block[44] = float(0.5 * m_geometry->outlineWidth * dpr); // rim half width, device px
    const QColor rim = m_geometry->outlineColor.toRgb();
    block[48] = float(rim.redF());
    block[49] = float(rim.greenF());
    block[50] = float(rim.blueF());
    block[51] = m_geometry->outlineColor.isValid() ? float(rim.alphaF()) : 0.0f;
    MeshPass::putDepthBias(block + 52, input);
    block[56] = input.hillshade ? float(std::max(input.sunBrightness, 0.0)) : 1.0f;
    const Mat4d viewMatrix = view.viewMatrix();
    for (std::size_t c = 0; c < m_ranges.size(); ++c) {
        const QMatrix4x4 viewFromAnchor =
            (viewMatrix * Mat4d::translation(m_ranges[c].anchor)).toFloat();
        std::memcpy(block, viewFromAnchor.constData(), 64);
        updates->updateDynamicBuffer(m_uniforms.get(), quint32(c) * m_uniformStride, kUniformBytes,
                                     block);
    }
}

void ExtrusionPass::record(QRhiCommandBuffer *commands, const FrameContext &frame)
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
