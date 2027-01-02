/**
 * @file      extrusionsnapshot.h
 * @brief     What the 3D extrusion pass draws of the subcatchments: prisms whose height encodes an
 *            attribute or a result at the step (owner 2026-12-09).
 * @details   workplans/3D_GLOBE_VIEWER_FULLNESS_EXTRUSION_2026-12-09.md, Part B. The geometry
 *            (ExtrusionSnapshot) is each shown subcatchment's cap, triangulated as the 2D fill is,
 *            at the mean ground under it, and its walls from the cap's rim down below the lowest
 *            ground under it; the cap and the walls' tops move up by the feature's lift in the
 *            vertex shader. The lifts and colors (ExtrusionValuesSnapshot) travel separately, so a
 *            time step changes no geometry. Vertices are non-indexed float offsets from a per-chunk
 *            anchor, as the mesh's.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_EXTRUSIONSNAPSHOT_H
#define OPENSWMMVIS_SCENE_EXTRUSIONSNAPSHOT_H

#include "scene/scenemath.h"

#include <QColor>
#include <QPointF>
#include <QtGlobal>

#include <array>
#include <memory>
#include <optional>
#include <vector>

class SWMMModelLayer;
class SWMMResultsLayer;

namespace openswmmvis::scene
{

class GeoFrame;
class HeightField;
struct CameraView;

/*! \brief One attribute a subcatchment's height can take, read from the engine. */
struct ExtrusionAttribute {
    const char *key;   ///< SWMMElementSymbol::extrusionAttribute.
    const char *label; ///< The editor's text (translated in the "ExtrusionAttribute" context).
};

/*! \brief The attributes, in the editor's order; an unknown key reads as the first ("area"). */
inline constexpr std::array<ExtrusionAttribute, 8> kExtrusionAttributes = {{
    {"area", "Area"},
    {"width", "Width"},
    {"slope", "Slope (%)"},
    {"impervPct", "Impervious (%)"},
    {"nImperv", "Manning's n, impervious"},
    {"nPerv", "Manning's n, pervious"},
    {"dsImperv", "Depression storage, impervious"},
    {"dsPerv", "Depression storage, pervious"},
}};

/*! \brief Bits of ExtrusionVertex::packed that hold the feature index. */
inline constexpr quint32 kExtrusionFeatureBits = 22;
/*! \brief Largest feature index a vertex can name: 4,194,303. */
inline constexpr quint32 kMaxExtrusionFeatures = (1u << kExtrusionFeatureBits) - 1u;
/*! \brief The vertex moves up by its feature's lift (the cap and the walls' tops). */
inline constexpr quint32 kExtrusionLiftBit = 1u << 22;
/*! \brief The vertex belongs to a wall. */
inline constexpr quint32 kExtrusionWallBit = 1u << 23;
/*! \brief Shift of the triangle corner (0, 1, 2). */
inline constexpr quint32 kExtrusionCornerShift = 24;
/*! \brief Shift of the edge mask: bit k set draws the edge opposite corner k (a rim). */
inline constexpr quint32 kExtrusionEdgeShift = 26;
/*! \brief Width of the feature texture. */
inline constexpr int kExtrusionTextureWidth = 2048;
/*! \brief Most vertices a snapshot holds; past it the remaining subcatchments are not drawn. */
inline constexpr std::size_t kMaxExtrusionVertices = 8'000'000;

/*! \brief Packs a vertex's feature, its lift and wall bits, its corner and its edge mask. */
[[nodiscard]] constexpr quint32 packExtrusionVertex(quint32 feature, bool lift, bool wall,
                                                    quint32 corner, quint32 edgeMask)
{
    return (feature & kMaxExtrusionFeatures) | (lift ? kExtrusionLiftBit : 0u) |
           (wall ? kExtrusionWallBit : 0u) | ((corner & 3u) << kExtrusionCornerShift) |
           ((edgeMask & 7u) << kExtrusionEdgeShift);
}

/*! \brief A prism vertex: an anchor-relative position and packed flags (16 bytes). */
struct ExtrusionVertex {
    float position[3];
    quint32 packed;
};
static_assert(sizeof(ExtrusionVertex) == 16, "ExtrusionVertex is 16 bytes");

/*! \brief The triangles of the prisms within one anchor cell. */
struct ExtrusionChunk {
    Vec3d anchor;
    std::vector<ExtrusionVertex> vertices;
};

/*! \brief One drawn subcatchment. */
struct ExtrusionFeature {
    int index = -1;   ///< SWMMModelLayer's subcatchment row.
    Vec3d up;         ///< Unit local up at the cap's center, world.
    double base = 0;  ///< The cap's height before the lift: the mean ground under it, displayed m.
    double floor = 0; ///< The walls' bottom: below the lowest ground under it, displayed m.
};

/*! \brief The prisms' geometry, rebuilt with the network (not per step). */
struct ExtrusionSnapshot {
    std::vector<ExtrusionChunk> chunks;
    std::vector<ExtrusionFeature> features;
    QColor outlineColor;       ///< The kind's outline with the kind's and the layer's opacity.
    double outlineWidth = 0.0; ///< Logical pixels; 0 draws no rim.
    quint64 revision = 0;

    [[nodiscard]] std::size_t vertexCount() const;
};

/*! \brief The prisms' lifts and colors at the step. */
struct ExtrusionValuesSnapshot {
    std::vector<float> texels;   ///< Four per feature: up.xyz, lift (world units).
    std::vector<quint32> colors; ///< Straight RGBA8 per feature, red in the lowest byte.
    std::vector<double> values;  ///< The attribute or result per feature (NaN: none).
    std::vector<double> heights; ///< The height per feature, meters (before exaggeration).
    int featureCount = 0;
    double low = 0.0; ///< The range the heights span.
    double high = 0.0;
    bool rangeFromRun = false;    ///< The range is the run's (a Result source, scanned).
    quint64 geometryRevision = 0; ///< The ExtrusionSnapshot these belong to.
    quint64 revision = 0;
};

/*!
 * \brief The prisms of \p layer's shown subcatchments. GUI thread.
 * \return Null when the layer or the kind is hidden, the extrusion is off or the layer has no
 *         engine.
 * \param heights The terrain the caps stand on; null or without data: the surface (base 0).
 */
[[nodiscard]] std::shared_ptr<const ExtrusionSnapshot>
buildExtrusionSnapshot(const SWMMModelLayer &layer, const GeoFrame &frame,
                       const HeightField *heights);

/*!
 * \brief The lifts and colors of \p geometry's prisms. GUI thread.
 * \param results The shown results layer, or null: a Result source then lifts every prism by the
 *                minimum height, and the colors are the model's.
 */
[[nodiscard]] std::shared_ptr<const ExtrusionValuesSnapshot>
buildExtrusionValues(const SWMMModelLayer &layer, SWMMResultsLayer *results,
                     const ExtrusionSnapshot &geometry, const GeoFrame &frame,
                     const HeightField *heights);

/*!
 * \struct ExtrusionPick
 * \brief What pickExtrusion() found under a pixel.
 */
struct ExtrusionPick {
    int index = -1; ///< SWMMModelLayer's subcatchment row.
    Vec3d world;    ///< Where the ray meets the prism.
};

/*! \brief The prism the ray through logical pixel \p pixel meets first. GUI thread. */
[[nodiscard]] std::optional<ExtrusionPick> pickExtrusion(const ExtrusionSnapshot &geometry,
                                                         const ExtrusionValuesSnapshot &values,
                                                         const CameraView &view,
                                                         const QPointF &pixel);

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_EXTRUSIONSNAPSHOT_H
