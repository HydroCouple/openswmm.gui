/**
 * @file      groundwatertablesublayer.h
 * @brief     The 2D results' "Groundwater table (3D)" row: the aquifer's water table drawn in the
 *            3D view as a surface at its elevations, seen through the ground as buried pipes are.
 * @details   A 3D-only row (3D globe viewer P5 recipe R5): its color and opacity reach the 3D
 *            view's water pass, which lifts the water's own triangles to the table; the 2D map
 *            draws nothing for it. Saved with the layer's rows. Results without a water table
 *            draw nothing.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMM_RENDER_SUBLAYERS_GROUNDWATERTABLESUBLAYER_H
#define OPENSWMM_RENDER_SUBLAYERS_GROUNDWATERTABLESUBLAYER_H

#include "render/isublayer.h"
#include "render/sublayerstyle.h"

#include <QColor>
#include <QJsonObject>

namespace OpenSWMM::Render
{

/*! \brief How the water table looks in 3D. */
class GroundwaterTableStyle : public SublayerStyle
{
    Q_OBJECT
public:
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY styleChanged)
    Q_PROPERTY(bool shaded READ shaded WRITE setShaded NOTIFY styleChanged)

    explicit GroundwaterTableStyle(QObject *parent = nullptr);

    /*! \brief The surface's color (straight, opaque). */
    [[nodiscard]] QColor color() const { return m_color; }
    /*! \brief Whether the sun lights the surface (its relief reads), else flat. */
    [[nodiscard]] bool shaded() const { return m_shaded; }

    void setColor(const QColor &color);
    void setShaded(bool on);

    [[nodiscard]] QJsonObject toJson() const override;
    void fromJson(const QJsonObject &json) override;

private:
    QColor m_color{0x0E, 0x7C, 0x66};
    bool m_shaded = true;
};

/*! \brief The row: visibility, opacity and the style above. */
class GroundwaterTableSublayer : public ISublayer
{
    Q_OBJECT
public:
    explicit GroundwaterTableSublayer(QString id, QObject *parent = nullptr);
    [[nodiscard]] Kind kind() const override { return FillKind; }
    [[nodiscard]] QString id() const override { return m_id; }
    [[nodiscard]] QString displayName() const override { return tr("Groundwater table (3D)"); }
    [[nodiscard]] bool isVisible() const override { return m_visible; }
    void setVisible(bool visible) override;
    [[nodiscard]] qreal opacity() const override { return m_opacity; }
    void setOpacity(qreal opacity) override;
    [[nodiscard]] bool isDynamic() const override { return false; }
    [[nodiscard]] SublayerStyle *style() override { return m_style; }
    [[nodiscard]] GroundwaterTableStyle *tableStyle() const { return m_style; }
    /*! \brief No legend row: the 2D map does not show the table. */
    [[nodiscard]] QList<LegendSymbolItem> legendSymbolItems() const override { return {}; }
    /*! \brief The 2D renderers draw nothing for the row. */
    QSGNode *buildOrUpdateNode(QSGNode *existing, const SublayerContext &) override
    {
        return existing;
    }

private:
    QString m_id;
    bool m_visible = true;
    qreal m_opacity = 0.85;
    GroundwaterTableStyle *m_style;
};

} // namespace OpenSWMM::Render

#endif // OPENSWMM_RENDER_SUBLAYERS_GROUNDWATERTABLESUBLAYER_H
