/**
 * @file      scenepass.h
 * @brief     A render pass another part of the scene adds to GlobeRenderer's frame: the network
 *            (P4a), later the mesh and the particles.
 * @details   GlobeRenderer records the sky, the tiles and the haze line in one render pass. Every
 *            added ScenePass is asked to prepare() before that pass begins (create or refresh its
 *            resources, queue uploads into the frame's batch) and to record() inside it, after the
 *            tiles and before the haze line, sharing the depth attachment: reversed depth (1 near,
 *            0 far, cleared to 0, test Greater, infinite far plane in perspective). The camera is
 *            FrameContext::input.view (CameraView: viewMatrix(), projectionMatrix(),
 *            clipFromAnchor()); vertices are float offsets from a double anchor (plan section 4.6).
 *            The renderer owns its passes and calls release() when the QRhi changes. Owner
 *            2026-12-10 (M5): a pass that paints the ground per pixel (the 2D mesh on the terrain)
 *            asks for the decal (wantsDecal); the renderer then ends the pass after the tiles and
 *            goes on in a target whose depth starts as a copy of the terrain's, where the decal
 *            passes read the terrain's depth texture (recordDecal) before everything else draws.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_SCENEPASS_H
#define OPENSWMMVIS_SCENE_SCENEPASS_H

#include "scene/globerenderer.h"

#include <QSize>

class QRhi;
class QRhiCommandBuffer;
class QRhiRenderPassDescriptor;
class QRhiResourceUpdateBatch;
class QRhiTexture;

namespace openswmmvis::scene
{

/*!
 * \struct FrameContext
 * \brief What a pass needs to know about the frame being recorded.
 */
struct FrameContext {
    const GlobeRenderer::FrameInput &input; ///< The camera copy and the scene settings.
    QRhiRenderPassDescriptor *descriptor;   ///< Build pipelines against this.
    int sampleCount;                        ///< Of the render target; 1 in P2.
    QSize pixelSize;                        ///< The render target, in device pixels.
    /*!
     * \brief Owner 2026-12-10 (M5): the depth the terrain wrote this frame (reversed: 0 is the
     *        sky), which the decal passes sample to find the ground under each pixel; null when
     *        the target's depth cannot be sampled or no pass asked (nothing draws as a decal).
     */
    QRhiTexture *terrainDepth = nullptr;
    /*! \brief With terrainDepth: build the decal pipelines against this (the decal target: the
     *         frame's color kept, a depth of its own). */
    QRhiRenderPassDescriptor *decalDescriptor = nullptr;
    /*! \brief Step F (2026-12-17): with decalDescriptor, the decal target's depth carries a
     *         stencil, 0 at the pass's start (a device without D32FS8: none). */
    bool decalStencil = false;
    /*!
     * \brief Owner 2026-12-10 (imagery on the Ground): with terrainDepth, the tiles paint the
     *        ground's color and imagery onto the ground as a decal after the depth copy, so a pass
     *        that is part of the ground (drawsUnderDecal) records its depth alone before the copy
     *        (recordGround) and its colors after the decal (record).
     */
    bool groundDecal = false;
};

/*!
 * \class ScenePass
 * \brief One more thing drawn into the scene's render pass. Lives on the render thread.
 */
class ScenePass
{
public:
    virtual ~ScenePass();
    /*!
     * \brief Before the render pass, once per frame: make or refresh resources against
     *        \p frame.descriptor and queue uploads into \p updates.
     * \return False to skip record() this frame.
     */
    virtual bool prepare(QRhi *rhi, QRhiResourceUpdateBatch *updates,
                         const FrameContext &frame) = 0;
    /*!
     * \brief Whether recordBefore() has something to draw this frame (after a true prepare()).
     *        The renderer then commits the frame's uploads before the scene's render pass.
     */
    [[nodiscard]] virtual bool drawsBefore() const { return false; }
    /*!
     * \brief Before the scene's render pass: render passes of the pass's own, into its own
     *        targets (P4.8, R27: the network's layer). Every upload of the frame is committed.
     */
    virtual void recordBefore(QRhiCommandBuffer *commands, const FrameContext &frame)
    {
        Q_UNUSED(commands);
        Q_UNUSED(frame);
    }
    /*! \brief Inside the render pass, after the tiles: pipeline, viewport, bindings, draws. */
    virtual void record(QRhiCommandBuffer *commands, const FrameContext &frame) = 0;
    /*!
     * \brief Owner 2026-12-10 (M5): whether the pass would paint the ground per pixel this frame
     *        (asked before prepare()): the renderer then makes the decal target and hands
     *        FrameContext its terrainDepth and decalDescriptor.
     */
    [[nodiscard]] virtual bool wantsDecal() const { return false; }
    /*! \brief Whether recordDecal() has something to draw (after a true prepare()). */
    [[nodiscard]] virtual bool drawsDecal() const { return false; }
    /*!
     * \brief Owner 2026-12-10 (W): whether record() draws part of the ground this frame (the 2D
     *        mesh at its bed). With a decal target the renderer records it before the terrain's
     *        depth is copied, so the decals (the subcatchments) paint onto it as onto the terrain.
     */
    [[nodiscard]] virtual bool drawsUnderDecal() const { return false; }
    /*!
     * \brief Owner 2026-12-10 (imagery on the Ground): the depth of what record() draws, the color
     *        left alone, for a pass that drawsUnderDecal() while FrameContext::groundDecal: the
     *        ground decal then paints onto it, and record() draws the colors over the ground.
     */
    virtual void recordGround(QRhiCommandBuffer *commands, const FrameContext &frame)
    {
        Q_UNUSED(commands);
        Q_UNUSED(frame);
    }
    /*!
     * \brief Owner 2026-12-10 (M5): in the decal target's render pass, after the terrain's depth
     *        was copied into it and before the passes' record(): paint the ground under each
     *        pixel, reading frame.terrainDepth with the depth test off, and write the pushed-back
     *        depth under what is painted (as the terrain's half mask did), so what lies on the
     *        ground stays over its bumps.
     */
    virtual void recordDecal(QRhiCommandBuffer *commands, const FrameContext &frame)
    {
        Q_UNUSED(commands);
        Q_UNUSED(frame);
    }
    /*! \brief Drops every GPU resource; called when the QRhi changes and before destruction. */
    virtual void release() = 0;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_SCENEPASS_H
