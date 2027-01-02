/**
 * @file      parametricsection.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — a parametric cross-section (CIRCULAR, TRAPEZOIDAL, ...) as the section
 *            geometry editor shows it.
 *
 * The model is the shape code and its four [XSECTIONS] geometry values, as the link editor's
 * draft holds them. Every number the editor shows comes from the engine's own section for those
 * values (swmm_xsect_create through XsectSampler), the code the solver routes with: the outline,
 * the full and per-depth properties, and whether the engine takes the values at all.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONVIEW_PARAMETRICSECTION_H
#define OPENSWMMVIS_SECTIONVIEW_PARAMETRICSECTION_H

#include "sectiongeometry/sectiongeometryprovider.h"
#include "ui/sectionview/xsectsampler.h"

#include <QPolygonF>

#include <array>

namespace openswmmvis::sectionview
{

class ParametricSection : public sectiongeometry::SectionSource
{
    Q_OBJECT

public:
    explicit ParametricSection(QObject *parent = nullptr);

    /** @brief Show \p shape (a SWMM_XSECT_* code) at \p geom1 to \p geom4, in meters when \p si,
     *  feet otherwise; announces sectionChanged() when anything changed. */
    void setGeometry(int shape, double geom1, double geom2, double geom3, double geom4, bool si);

    int shape() const noexcept { return m_shape; }
    /** @return Geometry value \p slot, 1 to 4 (0 outside that range). */
    double geom(int slot) const;
    const std::array<double, 4> &geometry() const noexcept { return m_geom; }
    bool si() const noexcept { return m_si; }

    /** @brief The engine's outline: x across the centerline, y up from the conduit's invert (a
     *  filled pipe's starts at its fill); empty when the engine refuses the values. */
    const QPolygonF &outline() const noexcept { return m_outline; }
    /** @return True for an open channel. */
    bool isOpen() const noexcept { return m_open; }
    /** @return How far the flow area's invert is above the conduit's: a filled pipe's fill, 0
     *  otherwise. The engine's depths start there. */
    double flowInvert() const noexcept;
    /** @brief The fill below the flow area, in the outline's coordinates: a filled pipe's
     *  sediment, the pipe's circle up to its fill; empty otherwise. */
    QPolygonF fill() const;

    const sectiongeometry::SectionValidation &validation() const override { return m_validation; }
    bool fullProperties(sectiongeometry::SectionFullProperties *out) const override;
    bool propertiesAtDepth(double depth,
                           sectiongeometry::SectionDepthProperties *out) const override;

private:
    int m_shape = -1;
    std::array<double, 4> m_geom{};
    bool m_si = false;
    XsectSampler m_sampler;
    QPolygonF m_outline;
    bool m_open = false;
    sectiongeometry::SectionValidation m_validation;
};

} // namespace openswmmvis::sectionview

#endif // OPENSWMMVIS_SECTIONVIEW_PARAMETRICSECTION_H
