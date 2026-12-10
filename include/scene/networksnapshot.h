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

#include "render/sublayers/pipefullnesssublayer.h" // PipeFullnessStyle's defaults
#include "render/sublayers/surchargesublayer.h"    // SurchargeStyle's defaults (R40b)
#include "scene/scenemath.h"
#include "scene/terraindisplaymodel.h" // NetworkPlacement

#include <QColor>
#include <QList>
#include <QPointF>
#include <QVector>
#include <QtGlobal>

#include <limits>
#include <memory>
#include <optional>
#include <vector>

class GISVectorLayer;
class SWMMModelLayer;
class SWMMResultsLayer;
class SpatialReferenceSystem;

namespace openswmmvis::scene
{

class HeightField;

class GeoFrame;

struct CameraView;

/*!
 * \struct NetworkSegment
 * \brief One straight piece of a link or a subcatchment outline: one instance of the line pipeline.
 * \details Colors are straight (not premultiplied) RGBA8, red in the lowest byte; widths are
 *          logical pixels. A piece has a round cap at an end that is a vertex of the polyline,
 *          which also joins it to the next one, and none where a long piece was split. 116
 *          bytes, the vertex layout of network_line.vert and network_solid.vert.
 */
struct NetworkSegment {
    float a[3] = {0.0f, 0.0f, 0.0f}; ///< Start, relative to the chunk anchor.
    float b[3] = {0.0f, 0.0f, 0.0f}; ///< End, relative to the chunk anchor.
    quint32 color = 0;               ///< Unselected color; transparent draws nothing.
    quint32 selectedColor = 0;       ///< Color when its feature is selected.
    float width = 1.5f;              ///< Unselected width, logical pixels.
    float selectedWidth = 3.0f;      ///< Width when selected, logical pixels.
    float caps = 0.0f; ///< Round cap at a (1), at b (2) or both (3); kBodyCaps: a node's body.
    float onSurface =
        0.0f; ///< 1: lies on the terrain (an outline), depth-tested with the slope bias.
    float tube =
        0.0f; ///< P4.4: a tube of this diameter, meters, drawn at least that wide; 0: a line.
    /// B3: dashed at this period, logical pixels, 4/7 of it on (Qt's {4, 3} pattern), the
    /// pattern starting at a; 0: solid. A tube ignores it. PF8: with a \c pattern of 2 to 5, the
    /// period of that pattern (its length in line widths times the width and any scale).
    float dash = 0.0f;
    /// PF8: the dash pattern, Qt::PenStyle's code: 2 Dash {4, 2}, 3 Dot {1, 2}, 4 DashDot
    /// {4, 2, 1, 2}, 5 DashDotDot {4, 2, 1, 2, 1, 2}, on and off in line widths; 1 solid; 0 B3's.
    /// PF9: 6 (Qt::CustomDashLine) \c custom's.
    float pattern = 0.0f;
    float dashCap = 0.0f; ///< PF8: a pattern's dash ends: 0 flat, 1 square, 2 round.
    /// PF9: a custom pattern's dash and gap lengths in line widths, alternating (Qt's
    /// QPen::setDashPattern), 1 to 4 pairs, zeros after the last; a results row's (C3's dash
    /// code 6 draws it) or the grade line's.
    float custom[8] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    /// N1: a tube's section: its sectionview::SectionSolid (0 round), its width (a trough's at
    /// its top) and a trough's floor, meters.
    float section[3] = {0.0f, 0.0f, 0.0f};
    /// N1: how far a box or trough tube runs on past a and past b to meet the next piece at a
    /// bend (its mitre), meters.
    float runOn[2] = {0.0f, 0.0f};
};
static_assert(sizeof(NetworkSegment) == 116,
              "network_line.vert and network_solid.vert read 116-byte instances");

/*!
 * \struct NetworkMarker
 * \brief One node glyph: one instance of the marker pipeline.
 * \details Same color and width conventions as NetworkSegment; \c shape is an
 *          OpenSWMM::Render::MarkerShape value (B3: every value drawn as the 2D renderer draws
 *          it). R39: with \c ground
 *          the glyph lies in the ground plane at its position (a node's ring where it meets the
 *          terrain), its size measured as seen from above. 48 bytes, the vertex layout of
 *          network_marker.vert.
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
    float ground = 0.0f; ///< R39: 1 lies flat on the terrain (a node's ring); 0 faces the screen.
};
static_assert(sizeof(NetworkMarker) == 48, "network_marker.vert reads 48-byte instances");

/*!
 * \struct NetworkArrow
 * \brief A link's flow-direction arrowhead (P4.6c, R13): one instance of the arrow pipeline.
 * \details A filled triangle in logical pixels centered on \c position, its tip toward where
 *          \c toward lands on the screen, as SWMMLayerQSGRenderer's appendFlowArrowColored draws
 *          it. Never selected, picked or result-colored (2D draws it in the kind's arrow color).
 *          R33: not drawn while its link is shorter on the screen than the head. 40 bytes, the
 *          vertex layout of network_arrow.vert.
 */
struct NetworkArrow {
    float position[3] = {0.0f, 0.0f, 0.0f}; ///< The link's half-length point, from the anchor.
    float toward[3] = {0.0f, 0.0f, 0.0f};   ///< A point downstream along the link there.
    quint32 color = 0;                      ///< Straight RGBA8.
    float length = 16.0f;                   ///< Along the link, logical pixels.
    float width = 8.0f;                     ///< Across its base, logical pixels.
    /// R33: the link's length over the distance from \c position to \c toward, so the screen
    /// length of the link is that of the two points times it; 0: always drawn.
    float span = 0.0f;
};
static_assert(sizeof(NetworkArrow) == 40, "network_arrow.vert reads 40-byte instances");

/*!
 * \struct NetworkFeature
 * \brief A model object the snapshot draws: its kind and its SoA index in SWMMModelLayer.
 * \details P4.6d: a GIS layer's line or point (buildVectorSnapshot) is a Vector, never picked;
 *          its index is the part's place in the build.
 */
struct NetworkFeature {
    enum Kind : quint8 { Node = 0, Link = 1, Subcatchment = 2, Gage = 3, Vector = 4 };
    Kind kind = Node;
    int index = -1; ///< m_nodes, m_links, m_catchments or m_gages index.
};

/*!
 * \struct NetworkChunk
 * \brief The instances that share one anchor.
 * \details Segments hold the subcatchment outlines (and outlet lines) first, then the links, so
 *          links draw over outlines. Each instance names its feature in the snapshot's feature table.
 *          R32: a chunk holds the instances of one kNetworkCellMeters square of the canvas (a
 *          piece by its start), at most kMaxNetworkChunkInstances of them, so the view leaves out
 *          the chunks it does not see.
 */
struct NetworkChunk {
    Vec3d anchor;                         ///< World position the offsets are relative to.
    std::vector<NetworkSegment> segments; ///< Outlines, then links.
    std::vector<quint32> segmentFeatures; ///< Feature table index of each segment.
    std::size_t outlineSegments = 0;      ///< How many of the segments are outlines.
    std::vector<NetworkMarker> markers;   ///< Nodes.
    std::vector<quint32> markerFeatures;  ///< Feature table index of each marker.
    std::vector<NetworkArrow> arrows;     ///< P4.6c: links' flow-direction arrowheads.
};

/*!
 * \struct NetworkStation
 * \brief R40: a node the snapshot draws, where it meets the surface, and the head at which SWMM
 *        counts it surcharged.
 * \details The rule is the engine's (SWMMEngine::initGeometry and its node statistics): the crown
 *          is the highest of the node's invert and, for each link end there, the invert plus the
 *          end's offset (a weir's or an outlet's crest height at its from-node) plus the link's
 *          full depth (none for a pump, a tiny one for an outlet or a dummy section); the node is
 *          surcharged while its head + FUDGE reaches it, under dynamic wave only, never an outfall
 *          and a storage unit only with a surcharge depth.
 */
struct NetworkStation {
    quint32 feature = 0; ///< The node's NetworkSnapshot::features entry.
    Vec3d ground;        ///< Where its glyph sits (on the terrain, or the ellipsoid), world.
    /// Surcharged at or over this head (the crown less SWMM's FUDGE), project length units; NaN:
    /// never.
    double surchargeHead = std::numeric_limits<double>::quiet_NaN();
};

/*!
 * \struct NetworkConduitPiece
 * \brief A tube piece of a NetworkConduit as drawn (owner 2026-12-09, pipe fullness): its axis
 *        ends and the share of the link's canvas length they span. CPU only.
 */
struct NetworkConduitPiece {
    quint32 chunk = 0;               ///< The NetworkSnapshot::chunks entry its anchor is.
    float a[3] = {0.0f, 0.0f, 0.0f}; ///< Axis start, relative to the chunk anchor (as displayed).
    float b[3] = {0.0f, 0.0f, 0.0f}; ///< Axis end, relative to the chunk anchor.
    float t0 = 0.0f;                 ///< Share of the link's length at a: 0 at the from-node.
    float t1 = 0.0f;                 ///< Share at b: 1 at the to-node.
};

/*!
 * \struct NetworkConduit
 * \brief A link drawn as a tube (an elevated conduit, orifice or weir with a section) and where
 *        water stands in it, by the Profile Plot's rules (profileplotwidget.cpp: hglInletOutletInv,
 *        hglEdgeCrown).
 * \details Levels are the engine's, project length units, at the from-node (0) and the to-node
 *          (1): a conduit's floor is each end's invert plus its offset, an orifice's its sill
 *          (from-node invert plus its offset) and a weir's its crest at both ends; the crown is
 *          the floor plus the full depth, none (NaN) for a weir or an open section; the axis is
 *          half the full depth over the floor, where the tube is drawn.
 */
struct NetworkConduit {
    quint32 feature = 0;    ///< The link's NetworkSnapshot::features entry.
    int node[2] = {-1, -1}; ///< The from- and to-node, SWMMModelLayer SoA indices.
    double axis[2] = {0.0, 0.0};
    double floor[2] = {0.0, 0.0};
    double crown[2] = {std::numeric_limits<double>::quiet_NaN(),
                       std::numeric_limits<double>::quiet_NaN()};
    double yFull = 0.0; ///< Full depth, project length units.
    float tube = 0.0f;  ///< The tube's diameter, meters (NetworkSegment::tube).
    /// N1: the tube's section (NetworkSegment::section): kind, width, floor, meters.
    float section[3] = {0.0f, 0.0f, 0.0f};
    std::vector<NetworkConduitPiece> pieces; ///< From the from-node to the to-node.
};

/*!
 * \struct NetworkSnapshot
 * \brief The model's network, ready to upload; one revision per build.
 */
struct NetworkSnapshot {
    std::vector<NetworkChunk> chunks;
    std::vector<NetworkFeature> features; ///< The features the instances name.
    std::vector<NetworkStation> stations; ///< R40: one per node drawn.
    /// Pipe fullness: each tube's levels and pieces; elevated snapshots only.
    std::vector<NetworkConduit> conduits;
    double metersPerLength = 1.0;         ///< Meters per project length unit.
    quint64 revision = 0;                 ///< New for every build.
    /*!
     * \brief Plan D14: the points have the model's elevations (glyphs on the ground or on the
     *        nodes' tops, stems down to the inverts where there is a ground, links at their
     *        inverts), so the pass depth-tests them and ghosts what the surface hides. False:
     *        everything on the surface and drawn on top of it.
     */
    bool elevated = false;
    /*!
     * \brief P4.7 (R17): drawn over the surface without a depth test, so nothing is ghosted: the
     *        flat network, On surface, At inverts, see-through, and the network over the datum
     *        plane alone (no terrain, no mesh).
     */
    bool onTop = true;

    /*! \brief Number of segments over every chunk. */
    [[nodiscard]] std::size_t segmentCount() const;
    /*! \brief Number of markers over every chunk. */
    [[nodiscard]] std::size_t markerCount() const;
    /*! \brief Number of arrowheads over every chunk. */
    [[nodiscard]] std::size_t arrowCount() const;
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
 * \struct ResultColorsSnapshot
 * \brief The colors a results layer gives a NetworkSnapshot's features this step (P4.6a, R11).
 * \details One straight RGBA8 per feature, NetworkSegment's convention; 0 keeps the feature's own
 *          colors. A link and a node's stem take the color; a glyph (a node's or a rain gage's,
 *          C1) fills with it and outlines with it darker(130), as the 2D results layer paints it.
 *          Subcatchment outlines keep theirs: their rows color the drape.
 */
struct ResultColorsSnapshot {
    std::vector<quint32> colors; ///< One per NetworkSnapshot::features entry; 0: its own colors.
    // C3: the geometry a results row's renderer or size channel gives a feature this step, as 2D
    // paints it (SWMMResultsLayer::featureSize/Shape/Width/DashOverride); one per feature entry.
    std::vector<float> sizes;    ///< A glyph's diameter, logical px; 0: its own.
    std::vector<float> shapes;   ///< A glyph's MarkerShape; -1: its own.
    std::vector<float> widths;   ///< A link piece's width, logical px (the 3D line's); 0: its own.
    std::vector<float> dashes;   ///< A link piece's dash as its Qt::PenStyle code (the shader
                                 ///< owns the periods); 1 solid; -1: its own.
    quint64 networkRevision = 0; ///< The NetworkSnapshot these colors index.
    quint64 revision = 0;        ///< New for every build.
};

/*!
 * \brief Builds the network snapshot of \p layer in \p frame's world. GUI thread.
 * \details Nothing when the layer is hidden. Each kind follows the layer's show toggles and
 *          hidden flags. Link and outline pieces are split in canvas coordinates so none spans
 *          more than kMaxSegmentMeters, so that on the globe they follow the surface. Points PROJ
 *          cannot place are left out with the pieces that touch them. With a height field on the
 *          globe and an engine (plan D14, P4 sub-plan R1-R4) the snapshot is elevated: glyphs and
 *          outlines on the surface, a stem from each glyph down to its node's invert, links from
 *          invert plus offset to invert plus offset along their length, the engine's project
 *          lengths in meters and exaggerated as the terrain is. P4.6b (R12): rain gages are glyphs
 *          on the surface, and each subcatchment's outlet line runs among the outlines. P4.7
 *          (R17): the placement chooses between that and the flat network on the terrain. Datum
 *          (owner 2026-12-09): the ground is the terrain or the 2D mesh's bed
 *          (HeightField::groundAt); where there is none, over the datum plane, a node's glyph
 *          stands on its top (its rim, or its invert without a body) with no stem and no ground
 *          ring; without any ground the network draws on top, at its inverts under Automatic (the
 *          default) and the invert placements, flat on the plane under On surface.
 * \param layer The model layer; its scene cache must be current (the 2D renderers read the same).
 * \param frame The scene's frame for the canvas CRS.
 * \param heights The displayed surface (P3): terrain, mesh bed or datum plane; null for the
 *        ellipsoid, flat.
 * \param placement Where the ground puts the network: Automatic drapes it on a ground and stands
 *        it at its inverts over the plane alone; On surface never elevates it (flat on the plane
 *        without a ground); see-through elevates it but draws it on top.
 * \param resultsOnly R34: the network for a results layer shown over the hidden model, as 2D
 *        draws it: built whatever the layer's visibility, every model color transparent, so only
 *        the result colors (ResultColorsSnapshot) show.
 * \param results C2: the results layer over \p layer, or null. A shown row's static style replaces
 *        its kind's, as the 2D results layer paints its items over the model's: a Point row's
 *        marker size and shape; a Line row's width and dash, its own flow arrowheads beside the
 *        model's, or, when it is not drawn as a line, a dot at the link's middle vertex that takes
 *        the step's color in the line's place. Hidden or transparent, the layer styles nothing.
 *        The per-step colors stay ResultColorsSnapshot's.
 */
[[nodiscard]] std::shared_ptr<const NetworkSnapshot>
buildNetworkSnapshot(const SWMMModelLayer &layer, const GeoFrame &frame,
                     const HeightField *heights = nullptr,
                     NetworkPlacement placement = NetworkPlacement::AtInverts,
                     bool resultsOnly = false, const SWMMResultsLayer *results = nullptr);

/*!
 * \brief The lowest node invert of \p layer's model, meters over the datum of its elevations: the
 *        3D view's reference plane without a terrain (owner 2026-12-09). GUI thread.
 * \return Nothing without an engine or a node.
 */
[[nodiscard]] std::optional<double> lowestNetworkElevation(const SWMMModelLayer &layer);

/*!
 * \brief The selection of \p network's features, read from \p layer's selected flags. GUI thread.
 */
[[nodiscard]] std::shared_ptr<const SelectionSnapshot>
buildSelectionSnapshot(const SWMMModelLayer &layer, const NetworkSnapshot &network);

/*!
 * \brief P4.6d (R14): the lines and points of the shown GIS vector \p layers, bottom first, as
 *        their 2D items draw them (GISVectorLayer::populateScene). GUI thread.
 * \details Lines in the symbol's pen (color, width, pattern, cap; a cosmetic 0 is 1 px), points
 *          in its marker (shape, size, fill, outline), both at the layer's opacity, on the
 *          surface (\p heights) and drawn on top of it: never elevated, under the model's
 *          network (the view draws them first). The selection is written in at build, as 2D
 *          draws it: a selected line in the selection pen's color, 2 px wider, solid; a
 *          selected point filled in it; so the view rebuilds when the selection changes.
 *          Polygons are left to the drape; a hidden or clear layer draws nothing.
 * \param canvasSRS The canvas CRS the layers reproject to.
 * \return Null when nothing is drawn.
 */
[[nodiscard]] std::shared_ptr<const NetworkSnapshot>
buildVectorSnapshot(const QList<GISVectorLayer *> &layers, const GeoFrame &frame,
                    const SpatialReferenceSystem *canvasSRS, const HeightField *heights = nullptr);

/*!
 * \brief The colors \p results paints \p network's nodes and links this step (R11). GUI thread.
 * \details SWMMResultsLayer::displayedColors for each node and link kind, at the layer's opacity;
 *          null while the layer is hidden or transparent. Then each shown flow balance / travel
 *          time row (owner 2026-12-10), bottom first, colors the links and nodes it reaches as 2D
 *          paints them: its color, a link's one width (doubled, solid), a node's diameter (round);
 *          over a results row's feature only from above that row.
 */
[[nodiscard]] std::shared_ptr<const ResultColorsSnapshot>
buildResultColors(SWMMResultsLayer &results, const NetworkSnapshot &network);

/// R40: a cone's base diameter, logical pixels (R40b: the style's default).
constexpr double kSurchargeConeBase = OpenSWMM::Render::SurchargeStyle::kDefaultBaseSize;
/// R40: its height, logical pixels (R40b: the style's default).
constexpr double kSurchargeConeHeight = OpenSWMM::Render::SurchargeStyle::kDefaultHeight;

/*! \brief R40: the cones' color (straight, opaque; R40b: the style's default). */
[[nodiscard]] inline QColor surchargeConeColor()
{
    return OpenSWMM::Render::SurchargeStyle::defaultColor();
}

/*!
 * \struct SurchargeCone
 * \brief R40: one cone on a surcharged node, its apex on the node and its base up; one instance
 *        of SurchargePass's pipeline.
 *        32 bytes, the instance layout of surcharge_cone.vert.
 */
struct SurchargeCone {
    float position[3] = {0.0f, 0.0f, 0.0f}; ///< The apex (on the node), relative to the anchor.
    quint32 color = 0;                      ///< Straight RGBA8, red in the lowest byte.
    float up[3] = {0.0f, 0.0f, 1.0f};       ///< The axis: the local up at the node, world.
    float reserved = 0.0f;
};
static_assert(sizeof(SurchargeCone) == 32, "surcharge_cone.vert reads 32-byte instances");

/*! \struct SurchargeChunk \brief The cones that share one anchor. */
struct SurchargeChunk {
    Vec3d anchor;
    std::vector<SurchargeCone> cones;
    std::vector<quint32> features; ///< The node each cone stands on (NetworkSnapshot::features).
};

/*!
 * \struct SurchargeSnapshot
 * \brief R40: the cones on the nodes a results layer's step surcharges.
 */
struct SurchargeSnapshot {
    std::vector<SurchargeChunk> chunks;
    int count = 0;                              ///< Cones over every chunk.
    quint64 networkRevision = 0;                ///< The NetworkSnapshot whose stations these are.
    quint64 revision = 0;                       ///< New for every build.
    float baseSize = float(kSurchargeConeBase); ///< R40b: the style's, logical pixels.
    float height = float(kSurchargeConeHeight); ///< R40b: the style's, logical pixels.
};

/*!
 * \brief R40: a cone on each of \p network's stations whose head at \p results's step reaches its
 *        surcharge head. GUI thread.
 * \details The heads are the .out's (SWMM_OUT_NODE_HEAD) by node name. R40b: the "Surcharge (3D)"
 *          row's style gives the color (its alpha times the row's and the layer's opacity), the
 *          sizes and the rule; under Flooding a cone stands on each station whose overflow
 *          (SWMM_OUT_NODE_OVERFLOW) is over 0. Null while the layer or the row is hidden or
 *          transparent, or without results.
 */
[[nodiscard]] std::shared_ptr<const SurchargeSnapshot>
buildSurcharge(const SWMMResultsLayer &results, const NetworkSnapshot &network,
               const GeoFrame &frame);

/*!
 * \struct PipeFillPiece
 * \brief The water in one tube piece: one instance of NetworkPass's fill pipeline (owner
 *        2026-12-09). 64 bytes, the instance layout of network_fill.vert.
 * \details The water surface is a plane through the axis ends' levels; the shader keeps the part
 *          of the capsule of \c radius around the axis that is under it (N1: of the box, trough
 *          or elliptic tube of \c section, as a little inside the link's as \c radius is).
 */
struct PipeFillPiece {
    float a[3] = {0.0f, 0.0f, 0.0f}; ///< Axis start, relative to the network chunk's anchor.
    float b[3] = {0.0f, 0.0f, 0.0f}; ///< Axis end.
    float radius = 0.0f;             ///< Meters: a little inside the tube's.
    float levelA = 0.0f;             ///< The water over the axis at a, true meters (-radius: dry).
    float levelB = 0.0f;             ///< The water over the axis at b.
    quint32 color = 0;               ///< Straight RGBA8, red in the lowest byte.
    quint32 hatchColor = 0;          ///< PF9: the hatch's color, over the water's.
    /// PF9: the fill style's 8x8 pattern, Qt's own, as bits: rows 0 to 3 in the first word, 4 to
    /// 7 in the second, bit (row % 4) * 8 + column set where Qt paints; zero: no hatch.
    quint32 hatch[2] = {0u, 0u};
    /// N1: the section (NetworkConduit::section): kind, width and floor a little inside the
    /// link's, meters; kind 0: the capsule.
    float section[3] = {0.0f, 0.0f, 0.0f};
};
static_assert(sizeof(PipeFillPiece) == 64, "network_fill.vert reads 64-byte instances");

/*! \struct PipeFullnessChunk \brief The water and grade line pieces on one network chunk. */
struct PipeFullnessChunk {
    std::size_t networkChunk = 0;     ///< The NetworkSnapshot::chunks entry (its anchor).
    std::vector<PipeFillPiece> fills; ///< The water in the tubes.
    std::vector<NetworkSegment> hgl;  ///< The dashed grade line over the crowns.
};

/*!
 * \struct PipeFullnessSnapshot
 * \brief How full each tube is at a results layer's step, and where its head is over the crown.
 */
struct PipeFullnessSnapshot {
    std::vector<PipeFullnessChunk> chunks;
    std::vector<quint8> walls; ///< One per NetworkSnapshot::features entry; 1: a see-through tube.
    float wallOpacity = float(OpenSWMM::Render::PipeFullnessStyle::kDefaultWallOpacity);
    int fillCount = 0;           ///< Fill pieces over every chunk.
    int hglCount = 0;            ///< Grade line pieces over every chunk.
    quint64 networkRevision = 0; ///< The NetworkSnapshot whose conduits these are.
    quint64 revision = 0;        ///< New for every build.
};

/*!
 * \brief The water in \p network's tubes and the grade line over their crowns at \p results's
 *        step (owner 2026-12-09), as the 1D Profile Plot draws them. GUI thread.
 * \details The heads are the .out's (SWMM_OUT_NODE_HEAD) at each link end's node; the water stands
 *          at the higher of the head and the end's floor (hglPolylineForLink), straight between
 *          the ends, and a tube whose both ends are under the fill's bottom holds none. Every
 *          tube's wall is see-through. Where the head is over the crown the grade line runs over
 *          the tube, clipped where it crosses the crown (buildHglFillTop's crossing), not for a
 *          weir or an open section. The "Pipe fullness (3D)" row's style gives the colors (times
 *          the row's and the layer's opacity), the wall's opacity and the line's width and dash.
 *          Null while the layer or the row is hidden or transparent, without results, or when
 *          the network is not elevated (no tubes).
 * \param heights The terrain whose exaggeration lifts the line; null: none.
 */
[[nodiscard]] std::shared_ptr<const PipeFullnessSnapshot>
buildPipeFullness(const SWMMResultsLayer &results, const NetworkSnapshot &network,
                  const GeoFrame &frame, const HeightField *heights);

/*!
 * \struct SubcatchmentFills
 * \brief What the globe drapes for the model's subcatchments (P3.5): the visible polygons in scene
 *        coordinates (y down; rings as the layer stores them, holes after the exterior) and the
 *        kind's fill color at the kind's opacity.
 */
struct SubcatchmentFills {
    QList<QVector<QPointF>> polygons;
    QColor color;
    QList<QColor> colors; ///< C4: per polygon, the shown results row's color; invalid: \c color.
};

/*! \brief The fills of \p layer; no polygons when the layer or the kind is hidden. GUI thread.
 *  \param results C4: \p layer's shown results layer, or null. When its Subcatchments row is shown,
 *    \c colors holds, per polygon, the color 2D paints it with (displayedColors, at the layer's
 *    opacity); the kind's \c color is the fallback. */
[[nodiscard]] SubcatchmentFills subcatchmentFills(const SWMMModelLayer &layer,
                                                  SWMMResultsLayer *results = nullptr);

/*!
 * \struct NetworkPick
 * \brief What pickNetwork() found drawn under a pixel.
 */
struct NetworkPick {
    quint32 feature = 0; ///< Index in the snapshot's feature table.
    Vec3d world;         ///< The point of the feature under the pixel.
    bool hidden = false; ///< The terrain hides it (drawn ghosted).
};

/*!
 * \brief The node or link drawn at logical pixel \p pixel (P4 sub-plan R10, on the CPU). GUI thread.
 * \details A glyph within its radius, a link or stem piece within half its width, each with
 *          kPickSlackPixels more. What the terrain does not hide wins, then glyphs over lines, then
 *          the nearest. Subcatchment outlines are not picked: their areas are, at the terrain point.
 * \param heights The terrain; null, or one without data: nothing is hidden.
 */
[[nodiscard]] std::optional<NetworkPick> pickNetwork(const NetworkSnapshot &network,
                                                     const CameraView &view, const QPointF &pixel,
                                                     const GeoFrame &frame,
                                                     const HeightField *heights);

/*!
 * \brief The name of \p feature's object in \p layer (P4.8, R29), as SWMMModelLayer::identifyAt
 *        names it; empty when the snapshot is older than the layer's rows. GUI thread.
 */
[[nodiscard]] QString featureName(const SWMMModelLayer &layer, const NetworkFeature &feature);

/*!
 * \brief Whether the ellipsoid hides \p world from \p view's eye: the eye is under the tangent
 *        plane at the ellipsoid point under it (orthographic: that plane faces away). Globe only.
 */
[[nodiscard]] bool beyondTheHorizon(const CameraView &view, const Vec3d &world);

/*!
 * \brief Whether the terrain hides \p world: the ray through its pixel meets the terrain more than a
 *        meter (and a thousandth of the distance) nearer, so a point on the terrain is not hidden.
 *        False without a terrain or behind the eye.
 */
[[nodiscard]] bool behindTheTerrain(const CameraView &view, const GeoFrame &frame,
                                    const HeightField &heights, const Vec3d &world);

/*! \brief Logical pixels pickNetwork() reaches past what is drawn (the Select tool's halo). */
inline constexpr double kPickSlackPixels = 4.0;

/*! \brief Longest straight piece a link or outline is drawn with on the globe, meters. */
inline constexpr double kMaxSegmentMeters = 50.0;
/*!
 * \brief Longest piece with model elevations (P4.8, R28): a chord, not a path over the terrain;
 *        500 m sags 5 mm under the ellipsoid.
 */
inline constexpr double kMaxElevatedSegmentMeters = 500.0;
/*! \brief NetworkSegment::caps of a node's body (P4.8, R25): a flat-ended upright cylinder. */
inline constexpr float kBodyCaps = 4.0f;
/*!
 * \brief NetworkSegment::caps of a node's stem (R33): drawn as a wire with both round caps; with
 *        a body, not drawn while the whole of it is under a pixel on the screen.
 */
inline constexpr float kStemCaps = 5.0f;
/*!
 * \brief R32: side of the canvas squares the network is chunked by, meters, counted from the
 *        nodes' south-west corner: a network smaller than one is one chunk.
 */
inline constexpr double kNetworkCellMeters = 1000.0;
/*! \brief R32: most segments, markers and arrows in one chunk; a fuller square opens another. */
inline constexpr std::size_t kMaxNetworkChunkInstances = 50'000;

/*!
 * \struct NetworkChunkBounds
 * \brief R32: what a chunk can cover, for the view to leave it out when it sees none of it.
 */
struct NetworkChunkBounds {
    Vec3d center;        ///< World.
    double radius = 0.0; ///< Reaches every piece's ends, glyph and arrowhead, world units.
    double tube = 0.0;   ///< Its widest tube, section (N1: with its run-ons) or body, meters
                         ///< (drawn taller with the exaggeration).
    double pixels = 0.0; ///< How far a glyph, arrowhead or line reaches past its point, px.
};

/*! \brief R32: \p chunk's bounds; a zero radius around its anchor when it is empty. */
[[nodiscard]] NetworkChunkBounds networkChunkBounds(const NetworkChunk &chunk);

/*!
 * \struct NetworkLayerAccess
 * \brief Reads SWMMModelLayer's private scene cache for the builders above (a friend of the
 *        layer, as SWMMLayerQSGRenderer is).
 */
struct NetworkLayerAccess;

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_NETWORKSNAPSHOT_H
