/**
 * @file      pipefullnesssublayer.cpp
 * @brief     The 1D results layer's pipe fullness row (3D view, owner 2026-12-09).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "render/sublayers/pipefullnesssublayer.h"

#include "render/linkstroke.h"

#include <QJsonArray>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <utility>

namespace OpenSWMM::Render
{

namespace
{

/*! \brief \p value bounded to [\p lo, \p hi] into \p slot; false when it is not finite or the
 *         slot already holds it (as SurchargeStyle's). */
bool takeBounded(double value, double lo, double hi, double &slot)
{
    if (!std::isfinite(value))
        return false;
    value = std::clamp(value, lo, hi);
    if (value == slot)
        return false;
    slot = value;
    return true;
}

} // namespace

PipeFullnessStyle::PipeFullnessStyle(QObject *parent) : SublayerStyle(parent) {}

void PipeFullnessStyle::setFillColor(const QColor &color)
{
    if (!color.isValid() || color == m_fillColor)
        return;
    m_fillColor = color;
    setDirty();
}

void PipeFullnessStyle::setWallOpacity(double opacity)
{
    if (takeBounded(opacity, kMinWallOpacity, 1.0, m_wallOpacity))
        setDirty();
}

void PipeFullnessStyle::setShowHgl(bool show)
{
    if (show == m_showHgl)
        return;
    m_showHgl = show;
    setDirty();
}

void PipeFullnessStyle::setHglColor(const QColor &color)
{
    if (!color.isValid() || color == m_hglColor)
        return;
    m_hglColor = color;
    setDirty();
}

void PipeFullnessStyle::setHglWidth(double pixels)
{
    if (takeBounded(pixels, kMinHglWidth, kMaxHglWidth, m_hglWidth))
        setDirty();
}

void PipeFullnessStyle::setHglPenStyle(Qt::PenStyle style)
{
    switch (style) {
    case Qt::NoPen:
    case Qt::SolidLine:
    case Qt::DashLine:
    case Qt::DotLine:
    case Qt::DashDotLine:
    case Qt::DashDotDotLine:
    case Qt::CustomDashLine: // PF9: its list draws it
        break;
    default:
        style = kDefaultHglPenStyle;
    }
    if (style == m_hglPenStyle)
        return;
    m_hglPenStyle = style;
    setDirty();
}

void PipeFullnessStyle::setHglDashScale(double scale)
{
    if (takeBounded(scale, kMinHglDashScale, kMaxHglDashScale, m_hglDashScale))
        setDirty();
}

void PipeFullnessStyle::setHglCapStyle(Qt::PenCapStyle cap)
{
    if (cap != Qt::FlatCap && cap != Qt::SquareCap && cap != Qt::RoundCap)
        cap = kDefaultHglCapStyle;
    if (cap == m_hglCapStyle)
        return;
    m_hglCapStyle = cap;
    setDirty();
}

void PipeFullnessStyle::setHglCustomDash(const QList<qreal> &pattern)
{
    if ((!pattern.isEmpty() && !isDrawableDashPattern(pattern)) || pattern == m_hglCustomDash)
        return;
    m_hglCustomDash = pattern;
    setDirty();
}

void PipeFullnessStyle::setFillBrushStyle(Qt::BrushStyle style)
{
    if (style < Qt::SolidPattern || style > Qt::DiagCrossPattern)
        style = kDefaultFillBrushStyle;
    if (style == m_fillBrushStyle)
        return;
    m_fillBrushStyle = style;
    setDirty();
}

void PipeFullnessStyle::setHatchColor(const QColor &color)
{
    if (!color.isValid() || color == m_hatchColor)
        return;
    m_hatchColor = color;
    setDirty();
}

QJsonObject PipeFullnessStyle::toJson() const
{
    QJsonArray customDash;
    for (const qreal length : m_hglCustomDash)
        customDash.append(length);
    return {{"fillColor", m_fillColor.name(QColor::HexArgb)},
            {"wallOpacity", m_wallOpacity},
            {"showHgl", m_showHgl},
            {"hglColor", m_hglColor.name(QColor::HexArgb)},
            {"hglWidth", m_hglWidth},
            {"hglPenStyle", int(m_hglPenStyle)},
            {"hglDashScale", m_hglDashScale},
            {"hglCapStyle", int(m_hglCapStyle)},
            {"hglCustomDash", customDash},
            {"fillBrushStyle", int(m_fillBrushStyle)},
            {"hatchColor", m_hatchColor.name(QColor::HexArgb)}};
}

void PipeFullnessStyle::fromJson(const QJsonObject &json)
{
    if (json.contains("fillColor"))
        setFillColor(QColor(json.value("fillColor").toString()));
    if (json.contains("wallOpacity"))
        setWallOpacity(json.value("wallOpacity").toDouble(m_wallOpacity));
    if (json.contains("showHgl"))
        setShowHgl(json.value("showHgl").toBool(m_showHgl));
    if (json.contains("hglColor"))
        setHglColor(QColor(json.value("hglColor").toString()));
    if (json.contains("hglWidth"))
        setHglWidth(json.value("hglWidth").toDouble(m_hglWidth));
    if (json.contains("hglPenStyle"))
        setHglPenStyle(Qt::PenStyle(json.value("hglPenStyle").toInt(int(m_hglPenStyle))));
    if (json.contains("hglDashScale"))
        setHglDashScale(json.value("hglDashScale").toDouble(m_hglDashScale));
    if (json.contains("hglCapStyle"))
        setHglCapStyle(Qt::PenCapStyle(json.value("hglCapStyle").toInt(int(m_hglCapStyle))));
    // PF9: a saved list or fill style the row cannot draw is ignored (the setters refuse them).
    if (json.contains("hglCustomDash")) {
        QList<qreal> pattern;
        for (const QJsonValue &length : json.value("hglCustomDash").toArray())
            pattern.append(length.toDouble(qQNaN()));
        setHglCustomDash(pattern);
    }
    if (json.contains("fillBrushStyle"))
        setFillBrushStyle(
            Qt::BrushStyle(json.value("fillBrushStyle").toInt(int(m_fillBrushStyle))));
    if (json.contains("hatchColor"))
        setHatchColor(QColor(json.value("hatchColor").toString()));
}

PipeFullnessSublayer::PipeFullnessSublayer(QString id, QObject *parent)
    : ISublayer(parent), m_id(std::move(id)), m_style(new PipeFullnessStyle(this))
{
    // A style edit repaints, as a toggle does; the 3D view rebuilds the water on it.
    connect(m_style, &SublayerStyle::styleChanged, this, &ISublayer::invalidated);
}

void PipeFullnessSublayer::setVisible(bool visible)
{
    if (m_visible == visible)
        return;
    m_visible = visible;
    emit invalidated();
}

void PipeFullnessSublayer::setOpacity(qreal opacity)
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
