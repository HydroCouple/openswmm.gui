/**
 * @file      watersurfacesublayer.h
 * @brief     The 2D results layer's water surface row: drawn by the 3D view only.
 * @details   3D globe viewer P5 sub-plan, P5.7 ("true water"). The row carries the look of the
 *            water the 3D view draws over the wet cells (its color with depth, its clarity, the
 *            ripples, the sun's glint, the shoreline foam) and is saved with the layer's other
 *            rows. The 2D renderers draw nothing for it. Owner look R37: the water draws where it
 *            is deeper than a minimum depth, a line marks that boundary, and shallow water hides
 *            at least a minimum opacity of what is under it. Owner 2026-12-27 (the outline read as
 *            too definite): no line by default; the shore then feathers into the ground.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMM_RENDER_SUBLAYERS_WATERSURFACESUBLAYER_H
#define OPENSWMM_RENDER_SUBLAYERS_WATERSURFACESUBLAYER_H

#include "render/isublayer.h"
#include "render/sublayerstyle.h"

#include <QColor>
#include <QJsonObject>

namespace OpenSWMM::Render
{

/*!
 * \class WaterSurfaceStyle
 * \brief How the water looks: a preset or custom colors and clarity, ripples, glint, foam.
 * \details Choosing River, Clear or Floodwater writes the shallow and deep colors and the clarity;
 *          setting one of those three to another value makes the water Custom.
 */
class WaterSurfaceStyle : public SublayerStyle
{
    Q_OBJECT
public:
    /*! \brief The water presets. */
    enum WaterType { River, Clear, Floodwater, Custom };
    Q_ENUM(WaterType)

    Q_PROPERTY(OpenSWMM::Render::WaterSurfaceStyle::WaterType waterType READ waterType WRITE
                   setWaterType NOTIFY styleChanged)
    Q_PROPERTY(QColor shallowColor READ shallowColor WRITE setShallowColor NOTIFY styleChanged)
    Q_PROPERTY(QColor deepColor READ deepColor WRITE setDeepColor NOTIFY styleChanged)
    Q_PROPERTY(double clarity READ clarity WRITE setClarity NOTIFY styleChanged)
    Q_PROPERTY(double waves READ waves WRITE setWaves NOTIFY styleChanged)
    Q_PROPERTY(double glint READ glint WRITE setGlint NOTIFY styleChanged)
    Q_PROPERTY(bool shoreline READ shoreline WRITE setShoreline NOTIFY styleChanged)
    Q_PROPERTY(
        double shorelineWidth READ shorelineWidth WRITE setShorelineWidth NOTIFY styleChanged)
    Q_PROPERTY(bool animate READ animate WRITE setAnimate NOTIFY styleChanged)
    Q_PROPERTY(
        bool drawOverTerrain READ drawOverTerrain WRITE setDrawOverTerrain NOTIFY styleChanged)
    Q_PROPERTY(double minimumDepth READ minimumDepth WRITE setMinimumDepth NOTIFY styleChanged)
    Q_PROPERTY(double edgeWidth READ edgeWidth WRITE setEdgeWidth NOTIFY styleChanged)
    Q_PROPERTY(QColor edgeColor READ edgeColor WRITE setEdgeColor NOTIFY styleChanged)
    Q_PROPERTY(
        double minimumOpacity READ minimumOpacity WRITE setMinimumOpacity NOTIFY styleChanged)

    explicit WaterSurfaceStyle(QObject *parent = nullptr);

    [[nodiscard]] WaterType waterType() const { return m_type; }
    /*! \brief The color over shallow water (straight, opaque). */
    [[nodiscard]] QColor shallowColor() const { return m_shallow; }
    /*! \brief The color the water tends to with depth. */
    [[nodiscard]] QColor deepColor() const { return m_deep; }
    /*! \brief Meters of water through which what is under it fades to 1/e. */
    [[nodiscard]] double clarity() const { return m_clarity; }
    /*! \brief Ripple strength: 0 a mirror, 1 the default ripples, up to 2. */
    [[nodiscard]] double waves() const { return m_waves; }
    /*! \brief Strength of the sun's highlight on the water, 0 to 2. */
    [[nodiscard]] double glint() const { return m_glint; }
    /*! \brief Whether a band of foam marks the shoreline. */
    [[nodiscard]] bool shoreline() const { return m_shoreline; }
    /*! \brief The shoreline band: water shallower than this, meters. */
    [[nodiscard]] double shorelineWidth() const { return m_shorelineWidth; }
    /*! \brief Whether the ripples move. */
    [[nodiscard]] bool animate() const { return m_animate; }
    /*!
     * \brief P5.7e (an illustration): the 3D view draws the water over the terrain in place of the
     *        cells, so the DEM and its imagery show under it and cut it.
     */
    [[nodiscard]] bool drawOverTerrain() const { return m_drawOverTerrain; }
    /*! \brief R37: the water draws where it is deeper than this, meters (0 to 10). */
    [[nodiscard]] double minimumDepth() const { return m_minimumDepth; }
    /*! \brief R37: the line along the water's boundary, logical pixels (0, no line, to 8);
     *         none by default (owner 2026-12-27). */
    [[nodiscard]] double edgeWidth() const { return m_edgeWidth; }
    /*! \brief R37: the boundary line's color. */
    [[nodiscard]] QColor edgeColor() const { return m_edgeColor; }
    /*! \brief R37: the least share of what is under the water it hides (0 to 1). */
    [[nodiscard]] double minimumOpacity() const { return m_minimumOpacity; }

    /*! \brief Chooses a preset; River, Clear and Floodwater write their colors and clarity. */
    void setWaterType(WaterType type);
    void setShallowColor(const QColor &color);
    void setDeepColor(const QColor &color);
    void setClarity(double meters);
    void setWaves(double waves);
    void setGlint(double glint);
    void setShoreline(bool on);
    void setShorelineWidth(double meters);
    void setAnimate(bool on);
    void setDrawOverTerrain(bool on);
    void setMinimumDepth(double meters);
    void setEdgeWidth(double pixels);
    void setEdgeColor(const QColor &color);
    void setMinimumOpacity(double opacity);

    [[nodiscard]] QJsonObject toJson() const override;
    void fromJson(const QJsonObject &json) override;

private:
    /*! \brief After an edit of a preset's value: Custom unless the three still match the preset. */
    void followPreset();

    WaterType m_type = River;
    QColor m_shallow;
    QColor m_deep;
    double m_clarity = 1.0;
    double m_waves = 1.0;
    double m_glint = 1.0;
    bool m_shoreline = false;
    double m_shorelineWidth = 0.05;
    bool m_animate = true;
    bool m_drawOverTerrain = false;
    double m_minimumDepth = 0.05;
    double m_edgeWidth = 0.0;
    QColor m_edgeColor{14, 56, 140};
    double m_minimumOpacity = 0.55;
};

/*!
 * \class WaterSurfaceSublayer
 * \brief The row: visibility, opacity and the water's style. Static; the 3D view draws it.
 */
class WaterSurfaceSublayer : public ISublayer
{
    Q_OBJECT
public:
    explicit WaterSurfaceSublayer(QString id, QObject *parent = nullptr);
    [[nodiscard]] Kind kind() const override { return FillKind; }
    [[nodiscard]] QString id() const override { return m_id; }
    [[nodiscard]] QString displayName() const override { return tr("Water surface (3D)"); }
    [[nodiscard]] bool isVisible() const override { return m_visible; }
    void setVisible(bool visible) override;
    [[nodiscard]] qreal opacity() const override { return m_opacity; }
    void setOpacity(qreal opacity) override;
    [[nodiscard]] bool isDynamic() const override { return false; }
    [[nodiscard]] SublayerStyle *style() override { return m_style; }
    [[nodiscard]] WaterSurfaceStyle *waterStyle() const { return m_style; }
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
    WaterSurfaceStyle *m_style;
};

} // namespace OpenSWMM::Render

#endif // OPENSWMM_RENDER_SUBLAYERS_WATERSURFACESUBLAYER_H
