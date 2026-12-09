/**
 * @file      watersurfacesublayer.cpp
 * @brief     The water surface row's style (presets, JSON) and its visibility and opacity.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "render/sublayers/watersurfacesublayer.h"

#include <QtGlobal>

#include <cmath>
#include <utility>

namespace OpenSWMM::Render
{

namespace
{

/*! \brief A preset's colors and clarity. */
struct Preset {
    QColor shallow;
    QColor deep;
    double clarity;
};

/*! \brief The values River, Clear and Floodwater write (P5 sub-plan, P5.7b). */
Preset presetOf(WaterSurfaceStyle::WaterType type)
{
    switch (type) {
    case WaterSurfaceStyle::Clear:
        return {QColor(140, 217, 217), QColor(5, 46, 89), 3.0};
    case WaterSurfaceStyle::Floodwater:
        return {QColor(158, 133, 97), QColor(77, 56, 31), 0.25};
    case WaterSurfaceStyle::River:
    case WaterSurfaceStyle::Custom:
        break;
    }
    return {QColor(115, 158, 140), QColor(13, 51, 64), 1.0};
}

/*! \brief The saved names of the presets, in WaterType order. */
constexpr const char *kTypeNames[] = {"river", "clear", "floodwater", "custom"};

/*! \brief \p value bounded to [lo, hi]; false when it is not finite or would not change \p out. */
bool takeBounded(double value, double lo, double hi, double &out)
{
    if (!std::isfinite(value))
        return false;
    value = qBound(lo, value, hi);
    if (qFuzzyCompare(value + 1.0, out + 1.0))
        return false;
    out = value;
    return true;
}

} // namespace

WaterSurfaceStyle::WaterSurfaceStyle(QObject *parent) : SublayerStyle(parent)
{
    const Preset river = presetOf(River);
    m_shallow = river.shallow;
    m_deep = river.deep;
    m_clarity = river.clarity;
}

void WaterSurfaceStyle::setWaterType(WaterType type)
{
    if (type == m_type || type < River || type > Custom)
        return;
    m_type = type;
    if (type != Custom) {
        const Preset preset = presetOf(type);
        m_shallow = preset.shallow;
        m_deep = preset.deep;
        m_clarity = preset.clarity;
    }
    setDirty();
}

void WaterSurfaceStyle::followPreset()
{
    if (m_type == Custom)
        return;
    const Preset preset = presetOf(m_type);
    if (m_shallow != preset.shallow || m_deep != preset.deep ||
        !qFuzzyCompare(m_clarity + 1.0, preset.clarity + 1.0))
        m_type = Custom;
}

void WaterSurfaceStyle::setShallowColor(const QColor &color)
{
    if (!color.isValid() || color == m_shallow)
        return;
    m_shallow = color;
    followPreset();
    setDirty();
}

void WaterSurfaceStyle::setDeepColor(const QColor &color)
{
    if (!color.isValid() || color == m_deep)
        return;
    m_deep = color;
    followPreset();
    setDirty();
}

void WaterSurfaceStyle::setClarity(double meters)
{
    if (!takeBounded(meters, 0.05, 20.0, m_clarity))
        return;
    followPreset();
    setDirty();
}

void WaterSurfaceStyle::setWaves(double waves)
{
    if (takeBounded(waves, 0.0, 2.0, m_waves))
        setDirty();
}

void WaterSurfaceStyle::setGlint(double glint)
{
    if (takeBounded(glint, 0.0, 2.0, m_glint))
        setDirty();
}

void WaterSurfaceStyle::setShoreline(bool on)
{
    if (on == m_shoreline)
        return;
    m_shoreline = on;
    setDirty();
}

void WaterSurfaceStyle::setShorelineWidth(double meters)
{
    if (takeBounded(meters, 0.0, 1.0, m_shorelineWidth))
        setDirty();
}

void WaterSurfaceStyle::setAnimate(bool on)
{
    if (on == m_animate)
        return;
    m_animate = on;
    setDirty();
}

void WaterSurfaceStyle::setDrawOverTerrain(bool on)
{
    if (on == m_drawOverTerrain)
        return;
    m_drawOverTerrain = on;
    setDirty();
}

void WaterSurfaceStyle::setMinimumDepth(double meters)
{
    if (takeBounded(meters, 0.0, 10.0, m_minimumDepth))
        setDirty();
}

void WaterSurfaceStyle::setEdgeWidth(double pixels)
{
    if (takeBounded(pixels, 0.0, 8.0, m_edgeWidth))
        setDirty();
}

void WaterSurfaceStyle::setEdgeColor(const QColor &color)
{
    if (!color.isValid() || color == m_edgeColor)
        return;
    m_edgeColor = color;
    setDirty();
}

void WaterSurfaceStyle::setMinimumOpacity(double opacity)
{
    if (takeBounded(opacity, 0.0, 1.0, m_minimumOpacity))
        setDirty();
}

QJsonObject WaterSurfaceStyle::toJson() const
{
    return {{"waterType", QLatin1String(kTypeNames[m_type])},
            {"shallowColor", m_shallow.name(QColor::HexArgb)},
            {"deepColor", m_deep.name(QColor::HexArgb)},
            {"clarity", m_clarity},
            {"waves", m_waves},
            {"glint", m_glint},
            {"shoreline", m_shoreline},
            {"shorelineWidth", m_shorelineWidth},
            {"animate", m_animate},
            {"drawOverTerrain", m_drawOverTerrain},
            {"minimumDepth", m_minimumDepth},
            {"edgeWidth", m_edgeWidth},
            {"edgeColor", m_edgeColor.name(QColor::HexArgb)},
            {"minimumOpacity", m_minimumOpacity}};
}

void WaterSurfaceStyle::fromJson(const QJsonObject &json)
{
    // The type first: a preset writes the three values the saved ones then confirm or override.
    if (json.contains("waterType")) {
        const QString name = json.value("waterType").toString();
        for (int t = River; t <= Custom; ++t)
            if (name == QLatin1String(kTypeNames[t]))
                setWaterType(WaterType(t));
    }
    if (json.contains("shallowColor"))
        setShallowColor(QColor(json.value("shallowColor").toString()));
    if (json.contains("deepColor"))
        setDeepColor(QColor(json.value("deepColor").toString()));
    if (json.contains("clarity"))
        setClarity(json.value("clarity").toDouble(m_clarity));
    if (json.contains("waves"))
        setWaves(json.value("waves").toDouble(m_waves));
    if (json.contains("glint"))
        setGlint(json.value("glint").toDouble(m_glint));
    if (json.contains("shoreline"))
        setShoreline(json.value("shoreline").toBool(m_shoreline));
    if (json.contains("shorelineWidth"))
        setShorelineWidth(json.value("shorelineWidth").toDouble(m_shorelineWidth));
    if (json.contains("animate"))
        setAnimate(json.value("animate").toBool(m_animate));
    if (json.contains("drawOverTerrain"))
        setDrawOverTerrain(json.value("drawOverTerrain").toBool(m_drawOverTerrain));
    if (json.contains("minimumDepth"))
        setMinimumDepth(json.value("minimumDepth").toDouble(m_minimumDepth));
    if (json.contains("edgeWidth"))
        setEdgeWidth(json.value("edgeWidth").toDouble(m_edgeWidth));
    if (json.contains("edgeColor"))
        setEdgeColor(QColor(json.value("edgeColor").toString()));
    if (json.contains("minimumOpacity"))
        setMinimumOpacity(json.value("minimumOpacity").toDouble(m_minimumOpacity));
}

WaterSurfaceSublayer::WaterSurfaceSublayer(QString id, QObject *parent)
    : ISublayer(parent), m_id(std::move(id)), m_style(new WaterSurfaceStyle(this))
{
    connect(m_style, &SublayerStyle::styleChanged, this, &ISublayer::invalidated);
}

void WaterSurfaceSublayer::setVisible(bool visible)
{
    if (m_visible == visible)
        return;
    m_visible = visible;
    emit invalidated();
}

void WaterSurfaceSublayer::setOpacity(qreal opacity)
{
    if (!std::isfinite(opacity))
        return;
    opacity = qBound(0.0, opacity, 1.0);
    if (qFuzzyCompare(m_opacity + 1.0, opacity + 1.0))
        return;
    m_opacity = opacity;
    emit invalidated();
}

} // namespace OpenSWMM::Render
