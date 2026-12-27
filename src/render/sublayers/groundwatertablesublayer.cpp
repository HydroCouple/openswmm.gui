/**
 * @file      groundwatertablesublayer.cpp
 * @brief     The "Groundwater table (3D)" row's style (JSON) and its visibility and opacity.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "render/sublayers/groundwatertablesublayer.h"

#include <QtGlobal>

#include <cmath>
#include <utility>

namespace OpenSWMM::Render
{

GroundwaterTableStyle::GroundwaterTableStyle(QObject *parent) : SublayerStyle(parent) {}

void GroundwaterTableStyle::setColor(const QColor &color)
{
    if (!color.isValid() || color == m_color)
        return;
    m_color = color;
    emit styleChanged();
}

void GroundwaterTableStyle::setShaded(bool on)
{
    if (on == m_shaded)
        return;
    m_shaded = on;
    emit styleChanged();
}

QJsonObject GroundwaterTableStyle::toJson() const
{
    return {{"color", m_color.name(QColor::HexArgb)}, {"shaded", m_shaded}};
}

void GroundwaterTableStyle::fromJson(const QJsonObject &json)
{
    if (json.contains("color"))
        setColor(QColor(json.value("color").toString()));
    if (json.contains("shaded"))
        setShaded(json.value("shaded").toBool(m_shaded));
}

GroundwaterTableSublayer::GroundwaterTableSublayer(QString id, QObject *parent)
    : ISublayer(parent), m_id(std::move(id)), m_style(new GroundwaterTableStyle(this))
{
    connect(m_style, &SublayerStyle::styleChanged, this, &ISublayer::invalidated);
}

void GroundwaterTableSublayer::setVisible(bool visible)
{
    if (m_visible == visible)
        return;
    m_visible = visible;
    emit invalidated();
}

void GroundwaterTableSublayer::setOpacity(qreal opacity)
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
