/**
 * @file      surchargesublayer.cpp
 * @brief     The 1D results layer's surcharge row (R40).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "render/sublayers/surchargesublayer.h"

#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <utility>

namespace OpenSWMM::Render
{

namespace
{

/*! \brief The rules' names in JSON, by SurchargeStyle::Rule. */
constexpr const char *kRuleNames[] = {"surcharged", "flooding"};

/*! \brief \p value bounded to [\p lo, \p hi] into \p slot; false when it is not finite or the
 *         slot already holds it. */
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

SurchargeStyle::SurchargeStyle(QObject *parent) : SublayerStyle(parent) {}

void SurchargeStyle::setColor(const QColor &color)
{
    if (!color.isValid() || color == m_color)
        return;
    m_color = color;
    setDirty();
}

void SurchargeStyle::setBaseSize(double pixels)
{
    if (takeBounded(pixels, kMinSize, kMaxBaseSize, m_baseSize))
        setDirty();
}

void SurchargeStyle::setHeight(double pixels)
{
    if (takeBounded(pixels, kMinSize, kMaxHeight, m_height))
        setDirty();
}

void SurchargeStyle::setRule(Rule rule)
{
    if (rule == m_rule || rule < Surcharged || rule > Flooding)
        return;
    m_rule = rule;
    setDirty();
}

QJsonObject SurchargeStyle::toJson() const
{
    return {{"color", m_color.name(QColor::HexArgb)},
            {"baseSize", m_baseSize},
            {"height", m_height},
            {"rule", QLatin1String(kRuleNames[m_rule])}};
}

void SurchargeStyle::fromJson(const QJsonObject &json)
{
    if (json.contains("color"))
        setColor(QColor(json.value("color").toString()));
    if (json.contains("baseSize"))
        setBaseSize(json.value("baseSize").toDouble(m_baseSize));
    if (json.contains("height"))
        setHeight(json.value("height").toDouble(m_height));
    if (json.contains("rule")) {
        const QString name = json.value("rule").toString();
        for (int r = Surcharged; r <= Flooding; ++r)
            if (name == QLatin1String(kRuleNames[r]))
                setRule(Rule(r));
    }
}

SurchargeSublayer::SurchargeSublayer(QString id, QObject *parent)
    : ISublayer(parent), m_id(std::move(id)), m_style(new SurchargeStyle(this))
{
    // R40b: a style edit repaints, as a toggle does; the 3D view rebuilds the cones on it.
    connect(m_style, &SublayerStyle::styleChanged, this, &ISublayer::invalidated);
}

void SurchargeSublayer::setVisible(bool visible)
{
    if (m_visible == visible)
        return;
    m_visible = visible;
    emit invalidated();
}

void SurchargeSublayer::setOpacity(qreal opacity)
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
