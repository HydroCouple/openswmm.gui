/**
 * @file      groundwatersectionstyle.cpp
 * @brief     How the profiles draw the groundwater (see groundwatersectionstyle.h).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "plot/groundwatersectionstyle.h"
#include "plot/propertyjson.h"

#include <QCoreApplication>
#include <QHash>
#include <QSettings>

#include <algorithm>
#include <cmath>

namespace
{
const QString kGroup = QStringLiteral("ProfilePlot/Groundwater");

QColor mix(const QColor &a, const QColor &b, double t)
{
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t),
                            float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t));
}

QColor rampColor(const QGradientStops &stops, double t)
{
    if (stops.isEmpty())
        return {};
    t = std::clamp(t, 0.0, 1.0);
    for (int i = 1; i < stops.size(); ++i) {
        if (t > stops[i].first)
            continue;
        const double span = stops[i].first - stops[i - 1].first;
        return mix(stops[i - 1].second, stops[i].second,
                   span > 0.0 ? (t - stops[i - 1].first) / span : 0.0);
    }
    return stops.last().second;
}
} // namespace

GroundwaterSectionStyle *GroundwaterSectionStyle::shared()
{
    static GroundwaterSectionStyle *style = [] {
        auto *s = new GroundwaterSectionStyle(QCoreApplication::instance());
        s->load();
        // Saved as the user edits it, from either profile.
        QObject::connect(s, &GroundwaterSectionStyle::changed, s, [s] { s->save(); });
        return s;
    }();
    return style;
}

GroundwaterSectionStyle::GroundwaterSectionStyle(QObject *parent) : QObject(parent) {}

void GroundwaterSectionStyle::touch()
{
    emit changed();
}

#define GW_SET(member, value)                                                                      \
    if (member == (value))                                                                         \
        return;                                                                                    \
    member = (value);                                                                              \
    touch();

void GroundwaterSectionStyle::setShowTable(bool on) { GW_SET(m_showTable, on) }
void GroundwaterSectionStyle::setTableColor(const QColor &color) { GW_SET(m_tableColor, color) }
void GroundwaterSectionStyle::setTableDashed(bool on) { GW_SET(m_tableDashed, on) }
void GroundwaterSectionStyle::setShadeUnsaturated(bool on) { GW_SET(m_shade, on) }
void GroundwaterSectionStyle::setColorMap(ColorMap map) { GW_SET(m_colorMap, map) }
void GroundwaterSectionStyle::setRangeMin(double value) { GW_SET(m_rangeMin, value) }
void GroundwaterSectionStyle::setRangeMax(double value) { GW_SET(m_rangeMax, value) }
void GroundwaterSectionStyle::setClasses(int classes) { GW_SET(m_classes, std::max(classes, 0)) }
void GroundwaterSectionStyle::setReversed(bool on) { GW_SET(m_reversed, on) }
void GroundwaterSectionStyle::setShowColorBar(bool on) { GW_SET(m_showColorBar, on) }
void GroundwaterSectionStyle::setColorBarInside(bool on) { GW_SET(m_colorBarInside, on) }
void GroundwaterSectionStyle::setBetweenCells(BetweenCells mode) { GW_SET(m_betweenCells, mode) }
void GroundwaterSectionStyle::setTableWidth(double px) { GW_SET(m_tableWidth, std::clamp(px, 0.5, 12.0)) }
void GroundwaterSectionStyle::setTableEdge(bool on) { GW_SET(m_tableEdge, on) }
void GroundwaterSectionStyle::setShowTableTag(bool on) { GW_SET(m_showTableTag, on) }
void GroundwaterSectionStyle::setShadingOpacity(double opacity)
{
    GW_SET(m_shadingOpacity, std::clamp(opacity, 0.0, 1.0))
}
void GroundwaterSectionStyle::setLayerLinePen(const QPen &pen) { GW_SET(m_layerLinePen, pen) }

QString GroundwaterSectionStyle::displayLabelFor(const QString &propertyName) const
{
    static const QHash<QString, QString> kLabels = {
        {QStringLiteral("betweenCells"), QObject::tr("Between cells (Interpolated or Cell values)")},
        {QStringLiteral("showTable"), QObject::tr("Show water table")},
        {QStringLiteral("tableColor"), QObject::tr("Water table color")},
        {QStringLiteral("tableWidth"), QObject::tr("Water table width (px)")},
        {QStringLiteral("tableDashed"), QObject::tr("Water table dashed")},
        {QStringLiteral("tableEdge"), QObject::tr("Water table white edge")},
        {QStringLiteral("showTableTag"), QObject::tr("Show \u201cWater table\u201d tag")},
        {QStringLiteral("shadeUnsaturated"), QObject::tr("Shade unsaturated zone by saturation")},
        {QStringLiteral("colorMap"), QObject::tr("Saturation color map")},
        {QStringLiteral("rangeMin"), QObject::tr("Saturation range minimum")},
        {QStringLiteral("rangeMax"), QObject::tr("Saturation range maximum")},
        {QStringLiteral("classes"), QObject::tr("Classes (0 = smooth)")},
        {QStringLiteral("reversed"), QObject::tr("Reverse color map")},
        {QStringLiteral("showColorBar"), QObject::tr("Show color bar")},
        {QStringLiteral("colorBarInside"), QObject::tr("Color bar inside the plot")},
        {QStringLiteral("shadingOpacity"), QObject::tr("Shading opacity (0\u20131)")},
        {QStringLiteral("layerLinePen"), QObject::tr("Layer boundary lines")},
    };
    return kLabels.value(propertyName, propertyName);
}

#undef GW_SET

QGradientStops GroundwaterSectionStyle::rampOf(ColorMap map)
{
    const auto stops = [](std::initializer_list<QColor> colors) {
        QGradientStops out;
        const int n = int(colors.size());
        int i = 0;
        for (const QColor &c : colors)
            out.append({n > 1 ? double(i++) / (n - 1) : 0.0, c});
        return out;
    };
    switch (map) {
    case ColorMap::DrySoilToWater:
        return stops({QColor(201, 163, 106), QColor(233, 219, 176), QColor(190, 224, 208),
                      QColor(125, 190, 215), QColor(58, 134, 190)});
    case ColorMap::Blues:
        return stops({QColor(241, 246, 251), QColor(198, 219, 239), QColor(107, 174, 214),
                      QColor(33, 113, 181), QColor(8, 48, 107)});
    case ColorMap::Viridis:
        return stops({QColor(253, 231, 37), QColor(94, 201, 98), QColor(33, 145, 140),
                      QColor(59, 82, 139), QColor(68, 1, 84)});
    case ColorMap::Grey:
        return stops({QColor(245, 245, 245), QColor(189, 189, 189), QColor(99, 99, 99),
                      QColor(37, 37, 37)});
    }
    return {};
}

QString GroundwaterSectionStyle::nameOf(ColorMap map)
{
    switch (map) {
    case ColorMap::DrySoilToWater:
        return QObject::tr("Dry soil to water");
    case ColorMap::Blues:
        return QObject::tr("Blues");
    case ColorMap::Viridis:
        return QObject::tr("Viridis");
    case ColorMap::Grey:
        return QObject::tr("Grey");
    }
    return {};
}

QColor GroundwaterSectionStyle::colorFor(double value) const
{
    const double span = m_rangeMax - m_rangeMin;
    double t = std::clamp((value - m_rangeMin) / (span != 0.0 ? span : 1.0), 0.0, 1.0);
    if (m_reversed)
        t = 1.0 - t;
    if (m_classes > 0) // the class's middle color
        t = (std::min(double(m_classes - 1), std::floor(t * m_classes)) + 0.5) / m_classes;
    return rampColor(rampOf(m_colorMap), t);
}

QGradientStops GroundwaterSectionStyle::drawnRamp() const
{
    QGradientStops out;
    if (m_classes > 0) {
        // Hard steps: each class a flat band.
        for (int k = 0; k < m_classes; ++k) {
            const QColor c = colorFor(m_rangeMin + (m_rangeMax - m_rangeMin) * (k + 0.5) / m_classes);
            out.append({double(k) / m_classes, c});
            out.append({std::nextafter(double(k + 1) / m_classes, 0.0), c});
        }
        return out;
    }
    for (int k = 0; k <= 32; ++k) {
        const double t = k / 32.0;
        out.append({t, colorFor(m_rangeMin + (m_rangeMax - m_rangeMin) * t)});
    }
    return out;
}

void GroundwaterSectionStyle::load()
{
    QSettings s;
    s.beginGroup(kGroup);
    m_showTable = s.value(QStringLiteral("showTable"), m_showTable).toBool();
    m_tableColor = QColor(s.value(QStringLiteral("tableColor"), m_tableColor.name()).toString());
    m_tableDashed = s.value(QStringLiteral("tableDashed"), m_tableDashed).toBool();
    m_shade = s.value(QStringLiteral("shadeUnsaturated"), m_shade).toBool();
    m_colorMap = ColorMap(std::clamp(s.value(QStringLiteral("colorMap"), int(m_colorMap)).toInt(), 0, 3));
    m_rangeMin = s.value(QStringLiteral("rangeMin"), m_rangeMin).toDouble();
    m_rangeMax = s.value(QStringLiteral("rangeMax"), m_rangeMax).toDouble();
    m_classes = std::max(0, s.value(QStringLiteral("classes"), m_classes).toInt());
    m_reversed = s.value(QStringLiteral("reversed"), m_reversed).toBool();
    m_showColorBar = s.value(QStringLiteral("showColorBar"), m_showColorBar).toBool();
    m_colorBarInside = s.value(QStringLiteral("colorBarInside"), m_colorBarInside).toBool();
    m_betweenCells = s.value(QStringLiteral("betweenCells"), int(m_betweenCells)).toInt() == 1
                         ? BetweenCells::CellValues
                         : BetweenCells::Interpolated;
    m_tableWidth = std::clamp(s.value(QStringLiteral("tableWidth"), m_tableWidth).toDouble(), 0.5, 12.0);
    m_tableEdge = s.value(QStringLiteral("tableEdge"), m_tableEdge).toBool();
    m_showTableTag = s.value(QStringLiteral("showTableTag"), m_showTableTag).toBool();
    m_shadingOpacity =
        std::clamp(s.value(QStringLiteral("shadingOpacity"), m_shadingOpacity).toDouble(), 0.0, 1.0);
    if (s.contains(QStringLiteral("layerLinePen")))
        m_layerLinePen = s.value(QStringLiteral("layerLinePen")).value<QPen>();
    s.endGroup();
    if (!m_tableColor.isValid())
        m_tableColor = QColor(0x0B, 0x5C, 0xAD);
}

void GroundwaterSectionStyle::save() const
{
    QSettings s;
    s.beginGroup(kGroup);
    s.setValue(QStringLiteral("showTable"), m_showTable);
    s.setValue(QStringLiteral("tableColor"), m_tableColor.name());
    s.setValue(QStringLiteral("tableDashed"), m_tableDashed);
    s.setValue(QStringLiteral("shadeUnsaturated"), m_shade);
    s.setValue(QStringLiteral("colorMap"), int(m_colorMap));
    s.setValue(QStringLiteral("rangeMin"), m_rangeMin);
    s.setValue(QStringLiteral("rangeMax"), m_rangeMax);
    s.setValue(QStringLiteral("classes"), m_classes);
    s.setValue(QStringLiteral("reversed"), m_reversed);
    s.setValue(QStringLiteral("showColorBar"), m_showColorBar);
    s.setValue(QStringLiteral("colorBarInside"), m_colorBarInside);
    s.setValue(QStringLiteral("betweenCells"), int(m_betweenCells));
    s.setValue(QStringLiteral("tableWidth"), m_tableWidth);
    s.setValue(QStringLiteral("tableEdge"), m_tableEdge);
    s.setValue(QStringLiteral("showTableTag"), m_showTableTag);
    s.setValue(QStringLiteral("shadingOpacity"), m_shadingOpacity);
    s.setValue(QStringLiteral("layerLinePen"), QVariant::fromValue(m_layerLinePen));
    s.endGroup();
}

QJsonObject GroundwaterSectionStyle::toJson() const
{
    return PropertyJson::toJson(*this);
}

bool GroundwaterSectionStyle::fromJson(const QJsonObject &json, QString *error)
{
    return PropertyJson::fromJson(*this, json, error);
}
