/**
 * @file      culverticonrenderer.h
 * @brief     Schematic drawings of the FHWA HDS-5 culvert inlets, composed from each code's
 *            inlet attributes (culvertcodes.h): the culvert code editor's tiles and preview.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Three views of an inlet, all schematic (proportions, not model scale):
 *  - Section: a vertical cut along the barrel axis, water arriving from the left. The fill slope
 *    of the embankment, the barrel's crown and invert, and how the barrel ends (headwall,
 *    projecting past the slope, mitered to it, tapered) with its edge (square, groove, bevel,
 *    chamfer, thin or thick wall). Corrugated metal walls are drawn wavy.
 *  - Plan: seen from above, water arriving from the left. Barrel side walls, the headwall square or
 *    skewed, wingwalls at their flare angle measured from the barrel side walls (0 = straight
 *    sides, 90 = in line with the headwall), tapered side walls.
 *  - Front: looking downstream into the inlet. The barrel's shape inside the headwall or the fill.
 * Geometry is built by pure functions so tests can check what is drawn; painting takes its colors
 * from the palette through the section-diagram roles, like the cross-section tiles.
 * Workplan: workplans/CULVERT_CODE_EDITOR_2026-12-06.md
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONVIEW_CULVERTICONRENDERER_H
#define OPENSWMMVIS_SECTIONVIEW_CULVERTICONRENDERER_H

#include <QIcon>
#include <QLineF>
#include <QPainterPath>
#include <QPalette>
#include <QPolygonF>
#include <QRectF>
#include <QSize>
#include <QString>

#include <vector>

class QPainter;
struct CulvertInletInfo;

namespace openswmmvis::sectionview
{

/*! The three schematic views of an inlet. */
enum class CulvertView { Section, Plan, Front };

/*! Plan geometry in barrel units: the barrel is 1 wide, centered on y = 0, running from the inlet
 *  face at x = 0 toward +x (downstream); upstream is -x. */
struct CulvertPlanGeometry {
    QLineF headwall;              ///< the headwall's upstream face; empty when there is none
    std::vector<QLineF> walls;    ///< wingwalls or tapered side walls, from the face outward
    std::vector<QLineF> altWalls; ///< the other bound of a flare range or alternative, if any
    QLineF barrelLeft;            ///< barrel side wall at y = +0.5
    QLineF barrelRight;           ///< barrel side wall at y = -0.5
};

/*! Section geometry in barrel units: the barrel is 1 high with its invert at y = 0 (y up), the
 *  face at x = 0, downstream toward +x. */
struct CulvertSectionGeometry {
    QLineF slope;         ///< the embankment's upstream fill slope (left low, right high)
    QPolygonF wall;       ///< the headwall's outline; empty when there is none
    QLineF crown;         ///< barrel crown from its upstream end downstream
    QLineF invert;        ///< barrel invert from its upstream end downstream
    QPolygonF depression; ///< slope-tapered throat depression below the invert; may be empty
    QPolygonF edgeDetail; ///< the edge treatment at the crown's upstream end (groove, bevel ...)
};

/*! The view a tile draws: the one that tells a family's variants apart. Plan for wingwalls,
 *  skewed headwalls and side-tapered inlets (pipe and box); section for every other inlet. */
[[nodiscard]] CulvertView culvertTileView(const CulvertInletInfo &inlet);

/*! @return The plan of @p inlet in barrel units. */
[[nodiscard]] CulvertPlanGeometry culvertPlanGeometry(const CulvertInletInfo &inlet);

/*! @return The section of @p inlet in barrel units. */
[[nodiscard]] CulvertSectionGeometry culvertSectionGeometry(const CulvertInletInfo &inlet);

/*! Draw one view of @p inlet fitted into @p rect. @p barrelOutline, when not empty, is the
 *  conduit's own cross-section (any units, y up) for the front view; otherwise the barrel of the
 *  inlet's HDS-5 family is drawn. GUI thread; @p p is left as it was found. */
void paintCulvertView(QPainter &p, const QRectF &rect, const CulvertInletInfo &inlet,
                      CulvertView view, const QPalette &palette,
                      const QPolygonF &barrelOutline = {});

/*! Labels the preview prints beside its views (already formatted with units). */
struct CulvertPreviewLabels {
    QString rise; ///< barrel height, for example "D 3.00 ft"
    QString span; ///< barrel width, for example "B 5.00 ft"
};

/*! Where the preview puts its views inside @p rect: section across the bottom, front and plan
 *  above it. */
struct CulvertPreviewLayout {
    QRectF front;
    QRectF plan;
    QRectF section;
};

/*! @return The preview's view rectangles in @p rect. */
[[nodiscard]] CulvertPreviewLayout culvertPreviewLayout(const QRectF &rect);

/*! Draw the large preview of @p inlet (nullptr: "no culvert", a plain barrel) into @p rect: all
 *  three views with their captions, the flare, skew and bevel angles written beside them and
 *  @p labels on the front view. */
void paintCulvertPreview(QPainter &p, const QRectF &rect, const CulvertInletInfo *inlet,
                         const QPalette &palette, const CulvertPreviewLabels &labels = {},
                         const QPolygonF &barrelOutline = {});

/*! Tile icon for culvert @p code (0: no culvert), cached per code, size and palette.
 * @return Never null for valid sizes. GUI thread. */
[[nodiscard]] QIcon culvertCodeIcon(int code, const QSize &size, const QPalette &palette);

} // namespace openswmmvis::sectionview

#endif // OPENSWMMVIS_SECTIONVIEW_CULVERTICONRENDERER_H
