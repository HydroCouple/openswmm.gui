/**
 * @file      groundwatersectionpainter.h
 * @brief     Draws the groundwater under a profile: the unsaturated zone shaded by degree of
 *            saturation in its sigma layers, the saturated zone below the water table, the water
 *            table line and its tag, and the degree-of-saturation color bar. Shared by the 1D and
 *            2D profiles so both read the same.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_PLOT_GROUNDWATERSECTIONPAINTER_H
#define OPENSWMMVIS_PLOT_GROUNDWATERSECTIONPAINTER_H

#include "results/sigmacolumnmodel.h"

#include <QPointF>
#include <QRectF>
#include <QPen>
#include <QVector>

#include <functional>

class GroundwaterSectionStyle;
class QPainter;

namespace GroundwaterSection
{

/*! \brief One station of the section: where it is along the plot and the soil column there. */
struct Station {
    double chainage = 0.0;    ///< in the plot's distance coordinate
    bool breakBefore = false; ///< no groundwater drawn between this station and the previous one
    openswmmvis::results::SigmaColumn column;
    int cell = -1; ///< the mesh cell whose values the column holds; -1 off the mesh
};

/*! \brief The plot's data-to-pixel mapping: (distance, elevation) -> pixel. */
using ToPixel = std::function<QPointF(double chainage, double elevation)>;

/*! \brief The width the color bar takes beside the plot (its gutter, margin included). */
constexpr int kBesideWidth = 116;

/*! \brief Shade the unsaturated zone by layer and fill the saturated zone, clipped to \p plot. */
void paintShading(QPainter &p, const QVector<Station> &stations,
                  const GroundwaterSectionStyle &style, const ToPixel &toPixel, const QRectF &plot);
/*!
 * \brief The stations as the style draws them. Cell values: \p stations unchanged. Interpolated:
 *        the aquifer's values (table, bed, water contents) run linearly from one cell's centre to
 *        the next, held flat before the first centre and after the last, at every station (whose
 *        ground stays the drawn ground) plus each cell's centre; breaks remain only where the
 *        section leaves the aquifer or two cells do not touch.
 * @param[in] stations Two or more per cell (its entry and exit), with Station::cell set.
 */
QVector<Station> drawnStations(const QVector<Station> &stations,
                               const GroundwaterSectionStyle &style);
/*! \brief The water table line's pen as the style sets it (also the legends' swatch). */
QPen tablePen(const GroundwaterSectionStyle &style);
/*! \brief The water table line (white casing under the styled line) and its "Water table" tag. */
void paintTable(QPainter &p, const QVector<Station> &stations, const GroundwaterSectionStyle &style,
                const ToPixel &toPixel, const QRectF &plot);
/*!
 * \brief The degree-of-saturation color bar: inside the plot (bottom left) or in the gutter
 *        right of \p plot, as the style says.
 * @return The bar's clickable area (it opens the groundwater settings); empty when not drawn.
 */
QRectF paintColorBar(QPainter &p, const GroundwaterSectionStyle &style, const QRectF &plot);

/*! \brief The water table and the ground at \p chainage, linearly between stations; NaN where
 *         there is none. */
[[nodiscard]] double tableAt(const QVector<Station> &stations, double chainage);
[[nodiscard]] double groundAt(const QVector<Station> &stations, double chainage);
/*! \brief Whether any station has a water table to draw. */
[[nodiscard]] bool anyTable(const QVector<Station> &stations);

} // namespace GroundwaterSection

#endif // OPENSWMMVIS_PLOT_GROUNDWATERSECTIONPAINTER_H
