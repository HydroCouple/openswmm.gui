/**
 * @file      groundwatersectionstyle.h
 * @brief     How the profiles draw the groundwater: the water table line, the shading of the
 *            unsaturated zone by degree of saturation and its color bar. One shared object, so
 *            the 1D and 2D profiles (and their popups) stay in step.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_PLOT_GROUNDWATERSECTIONSTYLE_H
#define OPENSWMMVIS_PLOT_GROUNDWATERSECTIONSTYLE_H

#include <QJsonObject>
#include <QColor>
#include <QGradientStops>
#include <QObject>
#include <QPen>
#include <QString>

class GroundwaterSectionStyle : public QObject
{
    Q_OBJECT
    Q_PROPERTY(BetweenCells betweenCells READ betweenCells WRITE setBetweenCells NOTIFY changed)
    Q_PROPERTY(bool showTable READ showTable WRITE setShowTable NOTIFY changed)
    Q_PROPERTY(QColor tableColor READ tableColor WRITE setTableColor NOTIFY changed)
    Q_PROPERTY(double tableWidth READ tableWidth WRITE setTableWidth NOTIFY changed)
    Q_PROPERTY(bool tableDashed READ tableDashed WRITE setTableDashed NOTIFY changed)
    Q_PROPERTY(bool tableEdge READ tableEdge WRITE setTableEdge NOTIFY changed)
    Q_PROPERTY(bool showTableTag READ showTableTag WRITE setShowTableTag NOTIFY changed)
    Q_PROPERTY(bool shadeUnsaturated READ shadeUnsaturated WRITE setShadeUnsaturated NOTIFY changed)
    Q_PROPERTY(ColorMap colorMap READ colorMap WRITE setColorMap NOTIFY changed)
    Q_PROPERTY(double rangeMin READ rangeMin WRITE setRangeMin NOTIFY changed)
    Q_PROPERTY(double rangeMax READ rangeMax WRITE setRangeMax NOTIFY changed)
    Q_PROPERTY(int classes READ classes WRITE setClasses NOTIFY changed)
    Q_PROPERTY(bool reversed READ reversed WRITE setReversed NOTIFY changed)
    Q_PROPERTY(bool showColorBar READ showColorBar WRITE setShowColorBar NOTIFY changed)
    Q_PROPERTY(bool colorBarInside READ colorBarInside WRITE setColorBarInside NOTIFY changed)
    Q_PROPERTY(double shadingOpacity READ shadingOpacity WRITE setShadingOpacity NOTIFY changed)
    Q_PROPERTY(QPen layerLinePen READ layerLinePen WRITE setLayerLinePen NOTIFY changed)

public:
    enum class ColorMap { DrySoilToWater, Blues, Viridis, Grey };
    Q_ENUM(ColorMap)
    /*! \brief How the aquifer is drawn between cell centres: interpolated (contoured), or each
     *         cell's values held across it (stepped, as the model stores them). */
    enum class BetweenCells { Interpolated, CellValues };
    Q_ENUM(BetweenCells)

    /*! \brief The style both profiles share, restored from the settings on first use. */
    static GroundwaterSectionStyle *shared();

    explicit GroundwaterSectionStyle(QObject *parent = nullptr);

    /*! \brief The label the Display options tree shows for \p propertyName. */
    Q_INVOKABLE QString displayLabelFor(const QString &propertyName) const;

    [[nodiscard]] BetweenCells betweenCells() const { return m_betweenCells; }
    [[nodiscard]] double tableWidth() const { return m_tableWidth; }
    /*! \brief A white edge under the water table line, so it reads over the shading. */
    [[nodiscard]] bool tableEdge() const { return m_tableEdge; }
    [[nodiscard]] bool showTableTag() const { return m_showTableTag; }
    /*! \brief 0..1, the shading's opacity (the soil and the saturated zone show through). */
    [[nodiscard]] double shadingOpacity() const { return m_shadingOpacity; }
    /*! \brief The lines between the sigma layers; Qt::NoPen (the default) draws none. */
    [[nodiscard]] QPen layerLinePen() const { return m_layerLinePen; }
    void setBetweenCells(BetweenCells mode);
    void setTableWidth(double px);
    void setTableEdge(bool on);
    void setShowTableTag(bool on);
    void setShadingOpacity(double opacity);
    void setLayerLinePen(const QPen &pen);

    [[nodiscard]] bool showTable() const { return m_showTable; }
    [[nodiscard]] QColor tableColor() const { return m_tableColor; }
    [[nodiscard]] bool tableDashed() const { return m_tableDashed; }
    [[nodiscard]] bool shadeUnsaturated() const { return m_shade; }
    [[nodiscard]] ColorMap colorMap() const { return m_colorMap; }
    [[nodiscard]] double rangeMin() const { return m_rangeMin; }
    [[nodiscard]] double rangeMax() const { return m_rangeMax; }
    /*! \brief 0 for a smooth ramp, else the number of classes (5 or 10). */
    [[nodiscard]] int classes() const { return m_classes; }
    [[nodiscard]] bool reversed() const { return m_reversed; }
    [[nodiscard]] bool showColorBar() const { return m_showColorBar; }
    /*! \brief The bar inside the plot (bottom left) rather than beside it. */
    [[nodiscard]] bool colorBarInside() const { return m_colorBarInside; }

    void setShowTable(bool on);
    void setTableColor(const QColor &color);
    void setTableDashed(bool on);
    void setShadeUnsaturated(bool on);
    void setColorMap(ColorMap map);
    void setRangeMin(double value);
    void setRangeMax(double value);
    void setClasses(int classes);
    void setReversed(bool on);
    void setShowColorBar(bool on);
    void setColorBarInside(bool on);

    /*! \brief The color of a degree of saturation \p value (range, classes and reverse applied). */
    [[nodiscard]] QColor colorFor(double value) const;
    /*! \brief The ramp of \p map from dry (0) to wet (1), unreversed and smooth. */
    [[nodiscard]] static QGradientStops rampOf(ColorMap map);
    /*! \brief The ramp as drawn now (reverse and classes applied), from rangeMin to rangeMax. */
    [[nodiscard]] QGradientStops drawnRamp() const;
    /*! \brief A color map's display name. */
    [[nodiscard]] static QString nameOf(ColorMap map);

    /*! \brief Restore from / save to the settings group "ProfilePlot/Groundwater". */
    void load();
    void save() const;

    /**
     * @brief Serialize the declared properties for a saved profile (PropertyJson shape).
     * @return Owned {version 1, values} object; no settings IO.
     */
    [[nodiscard]] QJsonObject toJson() const;
    /**
     * @brief Apply saved properties; see PropertyJson::fromJson for the rules.
     * @param[in] json Empty is a no-op; otherwise version 1 with an object of values.
     * @param[out] error Optional diagnostic naming the first malformed property.
     * @return False with nothing changed for a malformed payload; true emits changed() once.
     */
    bool fromJson(const QJsonObject &json, QString *error = nullptr);

signals:
    void changed();

private:
    void touch();

    bool m_showTable = true;
    QColor m_tableColor{0x0B, 0x5C, 0xAD};
    bool m_tableDashed = true;
    bool m_shade = true;
    ColorMap m_colorMap = ColorMap::DrySoilToWater;
    double m_rangeMin = 0.0;
    double m_rangeMax = 1.0;
    int m_classes = 0;
    bool m_reversed = false;
    bool m_showColorBar = true;
    bool m_colorBarInside = false;
    BetweenCells m_betweenCells = BetweenCells::Interpolated;
    double m_tableWidth = 2.0;
    bool m_tableEdge = true;
    bool m_showTableTag = true;
    double m_shadingOpacity = 1.0;
    QPen m_layerLinePen{Qt::NoPen};
};

#endif // OPENSWMMVIS_PLOT_GROUNDWATERSECTIONSTYLE_H
