/**
 * @file      surchargesublayer.h
 * @brief     The 1D results layer's surcharge row: drawn by the 3D view only.
 * @details   3D globe viewer P5 sub-plan, R40 (owner 2026-12-08: "a red 3d conical indicator for
 *            surcharged nodes"). The row shows or hides the cones the 3D view stands on the nodes
 *            surcharged at the results' step (the profile plot's rule, owner 2026-12-12), at the
 *            row's opacity; its visibility and opacity are saved with the layer's other rows. The 2D renderers draw nothing for it.
 *            R40b (owner 2026-12-09: "Proceed with style of cone"): the row's style sets the
 *            cones' color, their base and height on the screen, and which nodes they mark.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMM_RENDER_SUBLAYERS_SURCHARGESUBLAYER_H
#define OPENSWMM_RENDER_SUBLAYERS_SURCHARGESUBLAYER_H

#include "render/isublayer.h"
#include "render/sublayerstyle.h"

#include <QColor>
#include <QJsonObject>

namespace OpenSWMM::Render
{

/*!
 * \class SurchargeStyle
 * \brief The cones' look and the nodes they mark (R40b).
 * \details The color's alpha multiplies the row's and the layer's opacity. The base and the height
 *          are logical pixels, the same at any distance.
 */
class SurchargeStyle : public SublayerStyle
{
    Q_OBJECT
public:
    /*! \brief Which nodes carry a cone at the results' step. */
    enum Rule {
        Surcharged, ///< The profile plot's: the head at or over the rim plus the surcharge depth.
        Flooding    ///< The .out's overflow (the flooding rate) over 0.
    };
    Q_ENUM(Rule)

    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY styleChanged)
    Q_PROPERTY(double baseSize READ baseSize WRITE setBaseSize NOTIFY styleChanged)
    Q_PROPERTY(double height READ height WRITE setHeight NOTIFY styleChanged)
    Q_PROPERTY(
        OpenSWMM::Render::SurchargeStyle::Rule rule READ rule WRITE setRule NOTIFY styleChanged)

    static constexpr double kDefaultBaseSize = 8.0; ///< Logical pixels (owner 2026-12-09).
    static constexpr double kDefaultHeight = 10.0;  ///< Logical pixels (owner 2026-12-09).
    static constexpr double kMinSize = 4.0;         ///< The least base and height.
    static constexpr double kMaxBaseSize = 64.0;
    static constexpr double kMaxHeight = 96.0;
    /*! \brief The default color: red, opaque. */
    [[nodiscard]] static QColor defaultColor() { return QColor(215, 38, 38); }

    explicit SurchargeStyle(QObject *parent = nullptr);

    [[nodiscard]] QColor color() const { return m_color; }
    /*! \brief The base's diameter, logical pixels (4 to 64). */
    [[nodiscard]] double baseSize() const { return m_baseSize; }
    /*! \brief The height, logical pixels (4 to 96). */
    [[nodiscard]] double height() const { return m_height; }
    [[nodiscard]] Rule rule() const { return m_rule; }

    /*! \brief Sets the color; an invalid one is ignored. */
    void setColor(const QColor &color);
    void setBaseSize(double pixels);
    void setHeight(double pixels);
    void setRule(Rule rule);

    [[nodiscard]] QJsonObject toJson() const override;
    void fromJson(const QJsonObject &json) override;

private:
    QColor m_color = defaultColor();
    double m_baseSize = kDefaultBaseSize;
    double m_height = kDefaultHeight;
    Rule m_rule = Surcharged;
};

/*!
 * \class SurchargeSublayer
 * \brief The row: visibility, opacity and style of the 3D view's surcharge cones.
 */
class SurchargeSublayer : public ISublayer
{
    Q_OBJECT
public:
    explicit SurchargeSublayer(QString id, QObject *parent = nullptr);
    [[nodiscard]] Kind kind() const override { return MarkerKind; }
    [[nodiscard]] QString id() const override { return m_id; }
    [[nodiscard]] QString displayName() const override { return tr("Surcharge (3D)"); }
    [[nodiscard]] bool isVisible() const override { return m_visible; }
    void setVisible(bool visible) override;
    [[nodiscard]] qreal opacity() const override { return m_opacity; }
    void setOpacity(qreal opacity) override;
    /*! \brief Static in 2D; the 3D view rebuilds the cones with the results' step. */
    [[nodiscard]] bool isDynamic() const override { return false; }
    [[nodiscard]] SublayerStyle *style() override { return m_style; }
    [[nodiscard]] SurchargeStyle *surchargeStyle() const { return m_style; }
    /*! \brief No legend row: the 2D map does not show the cones. */
    [[nodiscard]] QList<LegendSymbolItem> legendSymbolItems() const override { return {}; }
    /*! \brief The 2D renderers draw nothing for the row. */
    QSGNode *buildOrUpdateNode(QSGNode *existing, const SublayerContext &) override
    {
        return existing;
    }

private:
    QString m_id;
    bool m_visible = true;
    qreal m_opacity = 1.0;
    SurchargeStyle *m_style;
};

} // namespace OpenSWMM::Render

#endif // OPENSWMM_RENDER_SUBLAYERS_SURCHARGESUBLAYER_H
