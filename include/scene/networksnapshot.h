/**
 * @file      networksnapshot.h
 * @brief     What the 3D network pass draws: the model's nodes, links and subcatchment outlines as
 *            immutable instance arrays, and the selection as one flag per feature.
 * @details   Plan section 4.2: the renderer never reads a live layer; it receives
 *            shared_ptr<const ...> snapshots. P4a (display only) builds them on the GUI thread
 *            from SWMMModelLayer's scene cache, with the colors, sizes and shapes the 2D QSG
 *            renderer resolves (SWMMLayerQSGRenderer::updatePaintNode), so the two views agree.
 *            Positions are float offsets from a per-chunk anchor (plan section 4.6): a chunk is a
 *            cell of GeoFrame::kAnchorSpan, so no offset exceeds about 55 km on the globe.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_NETWORKSNAPSHOT_H
#define OPENSWMMVIS_SCENE_NETWORKSNAPSHOT_H

#include "scene/scenemath.h"

#include <QColor>
#include <QList>
#include <QPointF>
#include <QVector>
#include <QtGlobal>

#include <memory>
#include <vector>

class SWMMModelLayer;

namespace openswmmvis::scene
{

class HeightField;

class GeoFrame;

/*!
 * \struct NetworkSegment
 * \brief One straight piece of a link or a subcatchment outline: one instance of the line pipeline.
 * \details Colors are straight (not premultiplied) RGBA8, red in the lowest byte; widths are
 *          logical pixels. A piece has a round cap at an end that is a vertex of the polyline,
 *          which also joins it to the next one, and none where a long piece was split. 48 bytes,
 *          the vertex layout of network_line.vert.
 */
struct NetworkSegment {
    float a[3] = {0.0f, 0.0f, 0.0f}; ///< Start, relative to the chunk anchor.
    float b[3] = {0.0f, 0.0f, 0.0f}; ///< End, relative to the chunk anchor.
    quint32 color = 0;               ///< Unselected color; transparent draws nothing.
    quint32 selectedColor = 0;       ///< Color when its feature is selected.
    float width = 1.5f;              ///< Unselected width, logical pixels.
    float selectedWidth = 3.0f;      ///< Width when selected, logical pixels.
    float caps = 0.0f;               ///< Round cap at a (1), at b (2) or both (3).
    float reserved = 0.0f;           ///< Pads the instance to 48 bytes.
};
static_assert(sizeof(NetworkSegment) == 48, "network_line.vert reads 48-byte instances");

/*!
 * \struct NetworkMarker
 * \brief One node glyph: one instance of the marker pipeline.
 * \details Same color and width conventions as NetworkSegment; \c shape is an
 *          OpenSWMM::Render::MarkerShape value (Circle, Square, Triangle, Diamond and
 *          EquilateralTriangle are drawn as themselves, the rest as circles). 48 bytes, the vertex
 *          layout of network_marker.vert.
 */
struct NetworkMarker {
    float position[3] = {0.0f, 0.0f, 0.0f}; ///< Relative to the chunk anchor.
    quint32 fill = 0;                       ///< Unselected fill.
    quint32 outline = 0;                    ///< Unselected outline.
    quint32 selectedFill = 0;               ///< Fill when selected.
    quint32 selectedOutline = 0;            ///< Outline when selected.
    float size = 8.0f;                      ///< Diameter, logical pixels.
    float outlineWidth = 1.0f;              ///< Unselected outline width, logical pixels.
    float selectedOutlineWidth = 1.5f;      ///< Outline width when selected, logical pixels.
    float shape = 0.0f;                     ///< MarkerShape, as a float.
    float reserved = 0.0f;                  ///< Pads the instance to 48 bytes.
};
static_assert(sizeof(NetworkMarker) == 48, "network_marker.vert reads 48-byte instances");

/*!
 * \struct NetworkFeature
 * \brief A model object the snapshot draws: its kind and its SoA index in SWMMModelLayer.
 */
struct NetworkFeature {
    enum Kind : quint8 { Node = 0, Link = 1, Subcatchment = 2 };
    Kind kind = Node;
    int index = -1; ///< m_nodes, m_links or m_catchments index.
};

/*!
 * \struct NetworkChunk
 * \brief The instances that share one anchor.
 * \details Segments hold the subcatchment outlines first, then the links, so links draw over
 *          outlines. Each instance names its feature in the snapshot's feature table.
 */
struct NetworkChunk {
    Vec3d anchor;                         ///< World position the offsets are relative to.
    std::vector<NetworkSegment> segments; ///< Outlines, then links.
    std::vector<quint32> segmentFeatures; ///< Feature table index of each segment.
    std::size_t outlineSegments = 0;      ///< How many of the segments are outlines.
    std::vector<NetworkMarker> markers;   ///< Nodes.
    std::vector<quint32> markerFeatures;  ///< Feature table index of each marker.
};

/*!
 * \struct NetworkSnapshot
 * \brief The model's network, ready to upload; one revision per build.
 */
struct NetworkSnapshot {
    std::vector<NetworkChunk> chunks;
    std::vector<NetworkFeature> features; ///< The features the instances name.
    quint64 revision = 0;                 ///< New for every build.

    /*! \brief Number of segments over every chunk. */
    [[nodiscard]] std::size_t segmentCount() const;
    /*! \brief Number of markers over every chunk. */
    [[nodiscard]] std::size_t markerCount() const;
};

/*!
 * \struct SelectionSnapshot
 * \brief Which of a NetworkSnapshot's features are selected.
 */
struct SelectionSnapshot {
    std::vector<quint8> flags;   ///< One per NetworkSnapshot::features entry; 1 = selected.
    quint64 networkRevision = 0; ///< The NetworkSnapshot these flags index.
    quint64 revision = 0;        ///< New for every build.
};

/*!
 * \brief Builds the network snapshot of \p layer in \p frame's world. GUI thread.
 * \details Nothing when the layer is hidden. Each kind follows the layer's show toggles and
 *          hidden flags. Link and outline pieces are split in canvas coordinates so none spans
 *          more than kMaxSegmentMeters, so that on the globe they follow the surface. Points PROJ
 *          cannot place are left out with the pieces that touch them.
 * \param layer The model layer; its scene cache must be current (the 2D renderers read the same).
 * \param frame The scene's frame for the canvas CRS.
 * \param heights The terrain surface every point sits on (P3, R3); null for the ellipsoid.
 */
[[nodiscard]] std::shared_ptr<const NetworkSnapshot>
buildNetworkSnapshot(const SWMMModelLayer &layer, const GeoFrame &frame,
                     const HeightField *heights = nullptr);

/*!
 * \brief The selection of \p network's features, read from \p layer's selected flags. GUI thread.
 */
[[nodiscard]] std::shared_ptr<const SelectionSnapshot>
buildSelectionSnapshot(const SWMMModelLayer &layer, const NetworkSnapshot &network);

/*!
 * \struct SubcatchmentFills
 * \brief What the globe drapes for the model's subcatchments (P3.5): the visible polygons in scene
 *        coordinates (y down; rings as the layer stores them, holes after the exterior) and the
 *        kind's fill color at the kind's opacity.
 */
struct SubcatchmentFills {
    QList<QVector<QPointF>> polygons;
    QColor color;
};

/*! \brief The fills of \p layer; no polygons when the layer or the kind is hidden. GUI thread. */
[[nodiscard]] SubcatchmentFills subcatchmentFills(const SWMMModelLayer &layer);

/*! \brief Longest straight piece a link or outline is drawn with on the globe, meters. */
inline constexpr double kMaxSegmentMeters = 50.0;

/*!
 * \struct NetworkLayerAccess
 * \brief Reads SWMMModelLayer's private scene cache for the builders above (a friend of the
 *        layer, as SWMMLayerQSGRenderer is).
 */
struct NetworkLayerAccess;

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_NETWORKSNAPSHOT_H
