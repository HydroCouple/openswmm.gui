/**
 * @file      pipefullnesssublayer.h
 * @brief     The 1D results layer's pipe fullness row: drawn by the 3D view only.
 * @details   3D globe viewer, owner 2026-12-09: "highlight the degree that a pipe is full analogous
 *            to the 1d profile ... a dashed line to highlight the hgl profile for surcharging ...
 *            a sublayer with symbology that is stylable". The row shows or hides, at the results'
 *            step, the water in each pipe the 3D view draws as a tube (up to the hydraulic grade
 *            line by the Profile Plot's rules, inside a translucent wall) and a dashed line along
 *            the pipe where the grade line is over its crown. Its visibility, opacity and style are
 *            saved with the layer's other rows. The 2D renderers draw nothing for it.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMM_RENDER_SUBLAYERS_PIPEFULLNESSSUBLAYER_H
#define OPENSWMM_RENDER_SUBLAYERS_PIPEFULLNESSSUBLAYER_H

#include "render/isublayer.h"
#include "render/sublayerstyle.h"

#include <QColor>
#include <QJsonObject>
#include <QList>

namespace OpenSWMM::Render
{

/*!
 * \class PipeFullnessStyle
 * \brief The water's and the grade line's look.
 * \details The colors' alpha multiplies the row's and the layer's opacity. The wall's opacity is
 *          the pipe's own, so the water shows through it. Widths are logical pixels, the same
 *          at any distance. The grade line's stroke is Qt's: its pattern in line widths (Dash
 *          {4, 2}, Dot {1, 2}, DashDot {4, 2, 1, 2}, DashDotDot {4, 2, 1, 2, 1, 2}; PF9: a custom
 *          stroke's own list) times the dash scale, each dash's ends flat, square or round (owner
 *          2026-12-09). PF9: the water is solid or hatched with one of Qt's brush patterns, its
 *          lines in the hatch color over the water's.
 */
class PipeFullnessStyle : public SublayerStyle
{
    Q_OBJECT
public:
    Q_PROPERTY(QColor fillColor READ fillColor WRITE setFillColor NOTIFY styleChanged)
    Q_PROPERTY(double wallOpacity READ wallOpacity WRITE setWallOpacity NOTIFY styleChanged)
    Q_PROPERTY(bool showHgl READ showHgl WRITE setShowHgl NOTIFY styleChanged)
    Q_PROPERTY(QColor hglColor READ hglColor WRITE setHglColor NOTIFY styleChanged)
    Q_PROPERTY(double hglWidth READ hglWidth WRITE setHglWidth NOTIFY styleChanged)
    Q_PROPERTY(Qt::PenStyle hglPenStyle READ hglPenStyle WRITE setHglPenStyle NOTIFY styleChanged)
    Q_PROPERTY(double hglDashScale READ hglDashScale WRITE setHglDashScale NOTIFY styleChanged)
    Q_PROPERTY(
        Qt::PenCapStyle hglCapStyle READ hglCapStyle WRITE setHglCapStyle NOTIFY styleChanged)
    Q_PROPERTY(
        QList<qreal> hglCustomDash READ hglCustomDash WRITE setHglCustomDash NOTIFY styleChanged)
    Q_PROPERTY(Qt::BrushStyle fillBrushStyle READ fillBrushStyle WRITE setFillBrushStyle NOTIFY
                   styleChanged)
    Q_PROPERTY(QColor hatchColor READ hatchColor WRITE setHatchColor NOTIFY styleChanged)

    static constexpr double kDefaultWallOpacity = 0.35;
    static constexpr double kMinWallOpacity = 0.05; ///< A wall is never invisible.
    static constexpr double kDefaultHglWidth = 2.2; ///< The Profile Plot's HGL pen, logical px.
    static constexpr double kMinHglWidth = 0.5;
    static constexpr double kMaxHglWidth = 12.0;
    static constexpr Qt::PenStyle kDefaultHglPenStyle = Qt::DashLine;
    static constexpr double kDefaultHglDashScale = 1.0; ///< Qt's pattern at the line's width.
    static constexpr double kMinHglDashScale = 0.25;
    static constexpr double kMaxHglDashScale = 8.0;
    static constexpr Qt::PenCapStyle kDefaultHglCapStyle = Qt::FlatCap;
    static constexpr Qt::BrushStyle kDefaultFillBrushStyle = Qt::SolidPattern; ///< PF9: no hatch.
    /*! \brief The water's default color: the Profile Plot's HGL fill hue, opaque. */
    [[nodiscard]] static QColor defaultFillColor() { return QColor(0x55, 0xA8, 0xE6); }
    /*! \brief The grade line's default color: the Profile Plot's HGL pen. */
    [[nodiscard]] static QColor defaultHglColor() { return QColor(0x1F, 0x6F, 0xB7); }
    /*! \brief The water hatch's default color: the grade line's blue, over the water's. */
    [[nodiscard]] static QColor defaultHatchColor() { return QColor(0x1F, 0x6F, 0xB7); }

    explicit PipeFullnessStyle(QObject *parent = nullptr);

    [[nodiscard]] QColor fillColor() const { return m_fillColor; }
    /*! \brief The pipe wall's opacity over the water (0.05 to 1). */
    [[nodiscard]] double wallOpacity() const { return m_wallOpacity; }
    /*! \brief Whether the dashed grade line is drawn where the head is over the crown. */
    [[nodiscard]] bool showHgl() const { return m_showHgl; }
    [[nodiscard]] QColor hglColor() const { return m_hglColor; }
    /*! \brief The grade line's width, logical pixels (0.5 to 12). */
    [[nodiscard]] double hglWidth() const { return m_hglWidth; }
    /*! \brief The grade line's stroke: solid, dash, dot, dash-dot or dash-dot-dot; NoPen draws
     *         none. */
    [[nodiscard]] Qt::PenStyle hglPenStyle() const { return m_hglPenStyle; }
    /*! \brief The dash pattern's length in line widths, times this (0.25 to 8). */
    [[nodiscard]] double hglDashScale() const { return m_hglDashScale; }
    /*! \brief Each dash's ends: flat, square (half a width past) or round. */
    [[nodiscard]] Qt::PenCapStyle hglCapStyle() const { return m_hglCapStyle; }
    /*! \brief PF9: a custom stroke's dash and gap lengths in line widths, alternating, 1 to 4
     *         pairs; empty: none (the custom stroke draws solid). */
    [[nodiscard]] QList<qreal> hglCustomDash() const { return m_hglCustomDash; }
    /*! \brief PF9: the water's fill: solid, or one of Qt's patterns (Dense1 to DiagCross). */
    [[nodiscard]] Qt::BrushStyle fillBrushStyle() const { return m_fillBrushStyle; }
    /*! \brief PF9: the hatch's color, over the water's. */
    [[nodiscard]] QColor hatchColor() const { return m_hatchColor; }

    /*! \brief Sets the water's color; an invalid one is ignored. */
    void setFillColor(const QColor &color);
    void setWallOpacity(double opacity);
    void setShowHgl(bool show);
    /*! \brief Sets the grade line's color; an invalid one is ignored. */
    void setHglColor(const QColor &color);
    void setHglWidth(double pixels);
    /*! \brief Sets the stroke; an unknown one gives the default. PF9: a custom stroke draws
     *         hglCustomDash(), solid without one. */
    void setHglPenStyle(Qt::PenStyle style);
    void setHglDashScale(double scale);
    /*! \brief Sets the dash caps; an unknown value gives the default. */
    void setHglCapStyle(Qt::PenCapStyle cap);
    /*! \brief PF9: sets the custom list, or clears it with an empty one; a list that is not 1 to
     *         4 pairs of finite lengths over 0 is refused, without a change or a repaint. */
    void setHglCustomDash(const QList<qreal> &pattern);
    /*! \brief PF9: sets the water's fill; a style that is not solid or a pattern gives solid. */
    void setFillBrushStyle(Qt::BrushStyle style);
    /*! \brief PF9: sets the hatch's color; an invalid one is ignored. */
    void setHatchColor(const QColor &color);

    [[nodiscard]] QJsonObject toJson() const override;
    void fromJson(const QJsonObject &json) override;

private:
    QColor m_fillColor = defaultFillColor();
    double m_wallOpacity = kDefaultWallOpacity;
    bool m_showHgl = true;
    QColor m_hglColor = defaultHglColor();
    double m_hglWidth = kDefaultHglWidth;
    Qt::PenStyle m_hglPenStyle = kDefaultHglPenStyle;
    double m_hglDashScale = kDefaultHglDashScale;
    Qt::PenCapStyle m_hglCapStyle = kDefaultHglCapStyle;
    QList<qreal> m_hglCustomDash;
    Qt::BrushStyle m_fillBrushStyle = kDefaultFillBrushStyle;
    QColor m_hatchColor = defaultHatchColor();
};

/*!
 * \class PipeFullnessSublayer
 * \brief The row: visibility, opacity and style of the 3D view's pipe water and grade line.
 */
class PipeFullnessSublayer : public ISublayer
{
    Q_OBJECT
public:
    explicit PipeFullnessSublayer(QString id, QObject *parent = nullptr);
    [[nodiscard]] Kind kind() const override { return LineKind; }
    [[nodiscard]] QString id() const override { return m_id; }
    [[nodiscard]] QString displayName() const override { return tr("Pipe fullness (3D)"); }
    [[nodiscard]] bool isVisible() const override { return m_visible; }
    void setVisible(bool visible) override;
    [[nodiscard]] qreal opacity() const override { return m_opacity; }
    void setOpacity(qreal opacity) override;
    /*! \brief Static in 2D; the 3D view rebuilds the water with the results' step. */
    [[nodiscard]] bool isDynamic() const override { return false; }
    [[nodiscard]] SublayerStyle *style() override { return m_style; }
    [[nodiscard]] PipeFullnessStyle *fullnessStyle() const { return m_style; }
    /*! \brief No legend row: the 2D map does not show the water. */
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
    PipeFullnessStyle *m_style;
};

} // namespace OpenSWMM::Render

#endif // OPENSWMM_RENDER_SUBLAYERS_PIPEFULLNESSSUBLAYER_H
