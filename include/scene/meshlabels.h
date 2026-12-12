/**
 * @file      meshlabels.h
 * @brief     Phase D, D4 (owner 2026-12-09, "Paint into drape"): the 2D results' value labels in
 *            the 3D view, placed as 2D places them and painted as screen text over the mesh.
 * @details   2D draws two kinds (SWMM2DResultsQSGRenderer): the depth isoline row's labels along
 *            its lines (each level's segments chained, one label every 250 screen pixels, turned
 *            to the line, at most 400) and each scalar row's cell and contour labels
 *            (placeResultScalarLabels: value [units] boxes that do not overlap). The 3D view
 *            places the same, each point where the mesh is drawn (on the ground or at its bed),
 *            and draws none while more than kMaxLabeledCells cells lie in view (sub-plan R4).
 *            workplans/3D_GLOBE_VIEWER_VIEW_TAB_AND_DATUM_2026-12-09.md, "D4 design".
 * @author    Caleb Buahin
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_MESHLABELS_H
#define OPENSWMMVIS_SCENE_MESHLABELS_H

#include "render/resultscalargeometry.h"

#include <QColor>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QVector>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QPainter;
class SWMM2DResultsLayer;

namespace openswmmvis::scene
{

struct MeshFieldLayer;
struct MeshFieldsSnapshot;

/// No labels while more cells than this lie in view (sub-plan R4); 2D's far zoom draws none.
constexpr double kMaxLabeledCells = 50000.0;
/// Along-line labels of one isoline row at most: 2D's near budget.
constexpr int kMaxLineLabels = 400;
/// Screen pixels between along-line labels, 2D's; the first lies half of it or a label's width in.
constexpr double kLineLabelSpacing = 250.0;

/*!
 * \struct MeshLevelChains
 * \brief An isoline level's lines, its segments chained into polylines, scene coordinates (the
 *        canvas CRS, y down).
 */
struct MeshLevelChains {
    double level = 0.0;
    QVector<QPolygonF> chains;
};

/*!
 * \struct MeshLabelSet
 * \brief One row's labels of one kind, with the text style 2D draws them in.
 */
struct MeshLabelSet {
    enum class Kind {
        Cells,     ///< A scalar row's cell labels at its cells' centroids (geometry->labels).
        Contours,  ///< A scalar row's contour labels at its segments' midpoints.
        AlongLines ///< The depth isoline row's labels along its chained lines (levels).
    };
    Kind kind = Kind::Cells;
    QString rowId; ///< The row's ISublayer::id.
    /// Cells, Contours: the row's display geometry, as 2D builds it for its labels.
    std::shared_ptr<const OpenSWMM::Render::ResultScalarGeometry> geometry;
    std::vector<MeshLevelChains> levels; ///< AlongLines, ascending.
    QColor color;                        ///< The row's label color (its line style's).
    double opacity = 1.0;                ///< The row's.
    double fontPt = 9.0;                 ///< Bold, as 2D's.
    bool halo = true;                    ///< A 3 px white halo, as 2D's.
    int decimals = 2;
    QString units; ///< Cells, Contours: the frame's units; empty when unknown.
};

/*!
 * \struct MeshLabelsSnapshot
 * \brief A 2D results layer's labels at a time step, in 2D's paint order.
 */
struct MeshLabelsSnapshot {
    std::vector<MeshLabelSet> sets;
    double cells = 0.0; ///< The mesh's cells, for the estimate of the cells in view.
    QRectF bounds;      ///< The mesh's scene bounds, the same.
    quint64 revision = 0;
};

/*!
 * \struct PlacedMeshLabel
 * \brief A label as the view draws it: its text centered on a pixel, turned by angle degrees.
 */
struct PlacedMeshLabel {
    QString text;
    QPointF center;
    double angle = 0.0;
    QColor color;
    double opacity = 1.0;
    double fontPt = 9.0;
    bool halo = true;
};

/// A scene point to its pixel, or none where the view does not draw it.
using MeshLabelProjector = std::function<std::optional<QPointF>(const QPointF &scene)>;
/// Whether a point the projector draws is seen (not behind the terrain); asked last, per label.
using MeshLabelVisibility = std::function<bool(const QPointF &scene)>;

/*!
 * \brief The lines of isoline field \p lines (MeshFieldLayer::Kind::Isolines) over the display
 *        triangles whose corners are \p corners (scene coordinates, parallel to lines.values):
 *        marched per triangle (marchingTriangles; a triangle with a NaN corner draws none) and
 *        chained per level (chainIsoSegments, 2D's quantum). Levels without lines are left out.
 * \param values S3 (2026-12-12): the corner values to march in place of lines.values (a
 *        VertexDepth layer carries none; the layer's fastSceneCorners() are them); null, the
 *        layer's own.
 */
[[nodiscard]] std::vector<MeshLevelChains>
chainIsolines(const MeshFieldLayer &lines, const std::vector<std::array<QPointF, 3>> &corners,
              const std::vector<std::array<float, 3>> *values = nullptr);

/*!
 * \brief \p layer's labels at its current time as 2D draws them: the depth isoline row's along
 *        its lines (from \p fields' layer of that row: what the view draws) when its labels are
 *        on, and every shown scalar row's cell labels and, with its isolines on, contour labels;
 *        null for none. GUI thread.
 */
[[nodiscard]] std::shared_ptr<const MeshLabelsSnapshot>
buildMeshLabels(const SWMM2DResultsLayer &layer, const MeshFieldsSnapshot *fields);

/*!
 * \brief Places \p labels in \p viewport: none when the mesh's cells in \p footprint (scene
 *        coordinates, the part of the mesh in view), estimated from its share of the mesh's
 *        bounds as 2D's level of detail does, exceed kMaxLabeledCells. A point outside
 *        \p footprint is not projected. Cells and Contours: placeResultScalarLabels with
 *        \p project and \p shown. AlongLines: each chain split where a point is not projected,
 *        walked in pixels, a label every kLineLabelSpacing from max(half of it, the label's
 *        width), none on a stretch shorter than 1.5 label widths, turned to the line within
 *        +-90 degrees, at most kMaxLineLabels per set, one \p shown hides is skipped.
 */
[[nodiscard]] std::vector<PlacedMeshLabel> placeMeshLabels(const MeshLabelsSnapshot &labels,
                                                           const QRectF &footprint,
                                                           const MeshLabelProjector &project,
                                                           const MeshLabelVisibility &shown,
                                                           const QRectF &viewport);

/*! \brief Paints \p labels as 2D rasterises them: bold text, the halo under it, at their opacity. */
void paintMeshLabels(QPainter &painter, const std::vector<PlacedMeshLabel> &labels);

/*! \brief A label's box as 2D sizes its image: the bold text's bounds plus 3 px on each side. */
[[nodiscard]] QSizeF meshLabelSize(const QString &text, double fontPt);

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_MESHLABELS_H
