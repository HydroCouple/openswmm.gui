/**
 * @file      surchargepass.cpp
 * @brief     The QRhi pass of the 3D view's surcharge cones (R40).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/surchargepass.h"

#include "scene/geoframe.h"
#include "scene/meshpass.h"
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

constexpr quint32 kVertexBytes = 6 * sizeof(float); ///< The unit cone: position, facet.
constexpr quint32 kConeBytes = sizeof(SurchargeCone);
constexpr quint32 kUniformBytes = 64 + 6 * 16; ///< The Cone block (surcharge_cone.vert/.frag).
constexpr double kDepthBias = 1.0e-4;          ///< Of the depth, toward the eye (the network's).
constexpr double kMaxTanTilt = 8.0;            ///< The slope bias stops growing past this.

QShader loadShader(const char *name)
{
    QFile file(QStringLiteral(":/scene/shaders/%1.qsb").arg(QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader();
}

/*!
 * \brief The unit cone, upside down (owner 2026-12-09): the apex at height 0 (on the node), the
 *        base, radius 1, at height 1. Each side facet is a triangle from the base to the apex,
 *        counterclockwise seen from outside; its apex corner takes the facet's middle direction,
 *        so the sides shade smoothly. The base faces up. A side's facet is its radial direction
 *        and 0, the base's (0, 0, 1).
 */
std::vector<float> unitCone()
{
    std::vector<float> v;
    v.reserve(std::size_t(SurchargePass::kSides) * 6 * 6);
    const auto put = [&v](double x, double y, double z, double fx, double fy, double fz) {
        v.insert(v.end(), {float(x), float(y), float(z), float(fx), float(fy), float(fz)});
    };
    const double step = 2.0 * M_PI / SurchargePass::kSides;
    for (int k = 0; k < SurchargePass::kSides; ++k) {
        const double a0 = step * k;
        const double a1 = step * (k + 1);
        const double am = 0.5 * (a0 + a1);
        put(std::cos(a1), std::sin(a1), 1.0, std::cos(a1), std::sin(a1), 0.0);
        put(std::cos(a0), std::sin(a0), 1.0, std::cos(a0), std::sin(a0), 0.0);
        put(0.0, 0.0, 0.0, std::cos(am), std::sin(am), 0.0);
        // The base, seen from above.
        put(0.0, 0.0, 1.0, 0.0, 0.0, 1.0);
        put(std::cos(a0), std::sin(a0), 1.0, 0.0, 0.0, 1.0);
        put(std::cos(a1), std::sin(a1), 1.0, 0.0, 0.0, 1.0);
    }
    return v;
}

} // namespace

SurchargePass::SurchargePass() = default;

SurchargePass::~SurchargePass()
{
    release();
}

void SurchargePass::setSurcharge(std::shared_ptr<const SurchargeSnapshot> surcharge)
{
    m_surcharge = std::move(surcharge);
}

void SurchargePass::release()
{
    m_pipeline.reset();
    m_bindings.reset();
    m_uniforms.reset();
    m_instances.reset();
    m_mesh.reset();
    m_revision = 0;
    m_descriptor = nullptr;
    m_descriptorFormat.clear();
    m_sampleCount = 0;
    m_meshVertices = 0;
    m_uniformStride = 0;
    m_uniformSlots = 0;
    m_ranges.clear();
    m_rhi = nullptr;
}

bool SurchargePass::prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates, const FrameContext &frame)
{
    m_stats = Stats();
    if (rhi != m_rhi) {
        release();
        m_rhi = rhi;
    }
    if (!m_surcharge || m_surcharge->count <= 0) {
        m_ranges.clear();
        m_revision = 0;
        return true;
    }
    if (!rhi || !updates || !frame.descriptor)
        return false;

    if (!m_mesh) {
        const std::vector<float> cone = unitCone();
        m_mesh.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                    quint32(cone.size() * sizeof(float))));
        if (!m_mesh->create())
            return false;
        updates->uploadStaticBuffer(m_mesh.get(), cone.data());
        m_meshVertices = quint32(cone.size() * sizeof(float) / kVertexBytes);
    }

    // The cones: one instance buffer, a range per anchor.
    if (!m_instances || m_revision != m_surcharge->revision) {
        m_instances.reset();
        m_ranges.clear();
        std::vector<SurchargeCone> all;
        all.reserve(std::size_t(m_surcharge->count));
        for (const SurchargeChunk &chunk : m_surcharge->chunks) {
            if (chunk.cones.empty())
                continue;
            m_ranges.push_back({chunk.anchor, quint32(all.size()), quint32(chunk.cones.size())});
            all.insert(all.end(), chunk.cones.cbegin(), chunk.cones.cend());
        }
        if (all.empty())
            return true;
        m_instances.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                         quint32(all.size()) * kConeBytes));
        if (!m_instances->create())
            return false;
        updates->uploadStaticBuffer(m_instances.get(), all.data());
        m_revision = m_surcharge->revision;
        m_stats.uploaded = true;
    }

    // One uniform slot per anchor.
    const quint32 needed = quint32(m_ranges.size());
    if (needed == 0)
        return true;
    if (!m_uniforms || m_uniformSlots < needed) {
        m_uniformStride = quint32(rhi->ubufAligned(kUniformBytes));
        m_uniformSlots = std::max<quint32>(needed, 4u);
        m_uniforms.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                        m_uniformSlots * m_uniformStride));
        if (!m_uniforms->create())
            return false;
        m_bindings.reset();
    }
    if (!m_bindings) {
        m_bindings.reset(rhi->newShaderResourceBindings());
        m_bindings->setBindings({QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_uniforms.get(), kUniformBytes)});
        if (!m_bindings->create())
            return false;
        m_pipeline.reset(); // Built against the bindings' layout.
    }

    // The pipeline: on the scene (reversed depth: nearer is greater), writing its depth, back
    // faces culled, premultiplied over.
    const std::vector<quint32> format = [&] {
        const QVector<quint32> f = frame.descriptor->serializedFormat();
        return std::vector<quint32>(f.cbegin(), f.cend());
    }();
    const int sampleCount = std::max(1, frame.sampleCount);
    if (frame.descriptor != m_descriptor || format != m_descriptorFormat ||
        sampleCount != m_sampleCount) {
        m_pipeline.reset();
        m_descriptor = frame.descriptor;
        m_descriptorFormat = format;
        m_sampleCount = sampleCount;
    }
    if (!m_pipeline) {
        const QShader vert = loadShader("surcharge_cone.vert");
        const QShader frag = loadShader("surcharge_cone.frag");
        if (!vert.isValid() || !frag.isValid())
            return false;
        std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
        pipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, vert}, {QRhiShaderStage::Fragment, frag}});
        QRhiVertexInputLayout layout;
        layout.setBindings({{kVertexBytes}, {kConeBytes, QRhiVertexInputBinding::PerInstance}});
        layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                              {0, 1, QRhiVertexInputAttribute::Float3, 12},
                              {1, 2, QRhiVertexInputAttribute::Float3, 0},
                              {1, 3, QRhiVertexInputAttribute::UNormByte4, 12},
                              {1, 4, QRhiVertexInputAttribute::Float3, 16}});
        pipeline->setVertexInputLayout(layout);
        pipeline->setShaderResourceBindings(m_bindings.get());
        pipeline->setRenderPassDescriptor(frame.descriptor);
        pipeline->setSampleCount(sampleCount);
        pipeline->setDepthTest(true);
        pipeline->setDepthOp(QRhiGraphicsPipeline::GreaterOrEqual);
        pipeline->setDepthWrite(true);
        pipeline->setCullMode(QRhiGraphicsPipeline::Back);
        pipeline->setFrontFace(QRhiGraphicsPipeline::CCW);
        QRhiGraphicsPipeline::TargetBlend blend;
        blend.enable = true;
        blend.srcColor = QRhiGraphicsPipeline::One;
        blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        blend.srcAlpha = QRhiGraphicsPipeline::One;
        blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        pipeline->setTargetBlends({blend});
        if (!pipeline->create())
            return false;
        m_pipeline = std::move(pipeline);
    }

    // The uniforms: the network glyphs' depth and size terms (mesh_vertex.vert's), the cone's
    // size and the solids' light (NetworkPass, R30, R38).
    const GlobeRenderer::FrameInput &input = frame.input;
    const CameraView &view = input.view;
    const bool zeroToOne = rhi->isClipDepthZeroToOne();
    const bool yUp = rhi->isYUpInNDC();
    float block[kUniformBytes / sizeof(float)] = {};
    block[16] = float(frame.pixelSize.width());
    block[17] = float(frame.pixelSize.height());
    block[18] = float(input.devicePixelRatio);
    block[20] = view.orthographic ? 0.0f : float(kDepthBias);
    const double depthRange = std::max(view.farPlane - view.nearPlane, 1e-9);
    block[21] =
        view.orthographic
            ? float(kDepthBias * std::max(input.range, MeshPass::kOrthoBiasShare * depthRange) /
                    depthRange)
            : 0.0f;
    block[23] = view.orthographic ? -1.0f : float(view.nearPlane * 1.001);
    const double cosTilt = std::clamp(-view.forward.dot(input.zenith), 0.0, 1.0);
    const double tanTilt =
        std::min(std::sqrt(1.0 - cosTilt * cosTilt) / std::max(cosTilt, 1e-9), kMaxTanTilt);
    const double pixelsPerUnit = view.pixelsPerUnitAt(1.0) * std::max(input.devicePixelRatio, 1e-9);
    block[24] = float(1.0 + tanTilt);
    block[25] = pixelsPerUnit > 0.0 ? float(1.0 / pixelsPerUnit) : 0.0f;
    block[27] = view.orthographic ? float(1.0 / depthRange) : 0.0f;
    block[28] = m_surcharge->baseSize; // R40b: the row's style.
    block[29] = m_surcharge->height;
    {
        // The sun in the world, as the solids take it: north is the pole axis projected onto
        // the horizon at the eye (the flat frame's y); east = north x up.
        const Vec3d up = input.zenith;
        Vec3d north = input.globe ? Vec3d(0.0, 0.0, 1.0) - up * up.z : Vec3d(0.0, 1.0, 0.0);
        if (north.length() < 1e-9)
            north = Vec3d(0.0, 1.0, 0.0);
        north = north.normalized();
        const Vec3d east = north.cross(up);
        const Vec3d local = GlobeRenderer::sunDirection(input);
        const Vec3d sun = east * local.x + north * local.y + up * local.z;
        block[32] = float(sun.x);
        block[33] = float(sun.y);
        block[34] = float(sun.z);
        block[35] = float(std::clamp(input.shadingStrength, 0.0, 1.0));
        block[36] = float(-view.forward.x);
        block[37] = float(-view.forward.y);
        block[38] = float(-view.forward.z);
        block[39] = float(std::max(input.sunBrightness, 0.0));
    }
    for (std::size_t c = 0; c < m_ranges.size(); ++c) {
        const QMatrix4x4 mvp =
            view.clipFromAnchor(m_ranges[c].anchor, DepthConvention::Reversed, zeroToOne, !yUp);
        std::memcpy(block, mvp.constData(), 64);
        updates->updateDynamicBuffer(m_uniforms.get(), quint32(c) * m_uniformStride, kUniformBytes,
                                     block);
    }
    m_stats.chunks = int(m_ranges.size());
    m_stats.cones = m_surcharge->count;
    return true;
}

void SurchargePass::record(QRhiCommandBuffer *commands, const FrameContext &frame)
{
    if (!commands || !m_pipeline || !m_mesh || !m_instances || m_ranges.empty() || !m_surcharge ||
        m_surcharge->count <= 0)
        return;
    commands->setGraphicsPipeline(m_pipeline.get());
    commands->setViewport(
        QRhiViewport(0.0f, 0.0f, float(frame.pixelSize.width()), float(frame.pixelSize.height())));
    for (std::size_t c = 0; c < m_ranges.size(); ++c) {
        const QRhiCommandBuffer::DynamicOffset offset(0, quint32(c) * m_uniformStride);
        // The resources before the vertex input: Metal places the vertex buffers after the bound
        // resources' highest binding.
        commands->setShaderResources(m_bindings.get(), 1, &offset);
        const QRhiCommandBuffer::VertexInput inputs[2] = {
            {m_mesh.get(), 0}, {m_instances.get(), m_ranges[c].first * kConeBytes}};
        commands->setVertexInput(0, 2, inputs);
        commands->draw(m_meshVertices, m_ranges[c].count);
    }
}

} // namespace openswmmvis::scene
