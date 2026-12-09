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
 *            The renderer owns its passes and calls release() when the QRhi changes.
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
    /*! \brief Drops every GPU resource; called when the QRhi changes and before destruction. */
    virtual void release() = 0;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_SCENEPASS_H
