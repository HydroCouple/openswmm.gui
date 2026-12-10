/**
 * @file      meshnodesublayer.cpp
 * @brief     Stylable mesh-vertex marker row.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "render/sublayers/meshnodesublayer.h"

#include <QJsonObject>

#include <cmath>

namespace OpenSWMM::Render
{

MeshNodeStyle::MeshNodeStyle(QObject *parent) : AttributeColoredStyle(MeshDomain::Vertex, parent)
{
    ClassificationScheme s;
    s.setMode(ClassificationScheme::ClassMode::Continuous);
    s.setRampName(QStringLiteral("Viridis"));
    s.setClassCount(5);
    m_scheme = s;
}

void MeshNodeStyle::setMarkerSizePx(double v)
{
    v = qBound(0.5, v, 50.0);
    if (qFuzzyCompare(m_markerSizePx + 1.0, v + 1.0))
        return;
    m_markerSizePx = v;
    touch();
}

void MeshNodeStyle::setOutlineWidthPx(double v)
{
    v = qBound(0.0, v, 10.0);
    if (qFuzzyCompare(m_outlineWidthPx + 1.0, v + 1.0))
        return;
    m_outlineWidthPx = v;
    touch();
}

void MeshNodeStyle::setSizeByAttributeKey(const QByteArray &key)
{
    const MeshAttribute *a = meshAttribute(MeshDomain::Vertex, key);
    const QByteArray accepted = a && a->kind == MeshAttribute::Kind::Numeric ? key : QByteArray();
    if (m_sizeByAttributeKey == accepted)
        return;
    m_sizeByAttributeKey = accepted;
    touch();
}

void MeshNodeStyle::setSizeMinPx(double v)
{
    v = qBound(0.5, v, 50.0);
    if (qFuzzyCompare(m_sizeMinPx + 1.0, v + 1.0))
        return;
    m_sizeMinPx = v;
    touch();
}

void MeshNodeStyle::setSizeMaxPx(double v)
{
    v = qBound(0.5, v, 50.0);
    if (qFuzzyCompare(m_sizeMaxPx + 1.0, v + 1.0))
        return;
    m_sizeMaxPx = v;
    touch();
}

QJsonObject MeshNodeStyle::toJson() const
{
    QJsonObject j;
    j[QStringLiteral("color")] = m_color.name(QColor::HexArgb);
    j[QStringLiteral("markerSizePx")] = m_markerSizePx;
    j[QStringLiteral("shape")] = int(m_shape);
    j[QStringLiteral("outlineColor")] = m_outlineColor.name(QColor::HexArgb);
    j[QStringLiteral("outlineWidthPx")] = m_outlineWidthPx;
    writeAttributeJson(j); // colorByAttribute, classification, noDataColor, category fields
    j[QStringLiteral("sizeByAttribute")] = QString::fromUtf8(m_sizeByAttributeKey);
    j[QStringLiteral("sizeMinPx")] = m_sizeMinPx;
    j[QStringLiteral("sizeMaxPx")] = m_sizeMaxPx;
    return j;
}

void MeshNodeStyle::fromJson(const QJsonObject &j)
{
    if (j.contains(QStringLiteral("color"))) {
        const QColor c(j.value(QStringLiteral("color")).toString());
        if (c.isValid())
            m_color = c;
    }
    if (j.contains(QStringLiteral("markerSizePx")))
        m_markerSizePx =
            qBound(0.5, j.value(QStringLiteral("markerSizePx")).toDouble(m_markerSizePx), 50.0);
    if (j.contains(QStringLiteral("shape")))
        m_shape = static_cast<MarkerShape>(j.value(QStringLiteral("shape")).toInt(int(Circle)));
    if (j.contains(QStringLiteral("outlineColor"))) {
        const QColor c(j.value(QStringLiteral("outlineColor")).toString());
        if (c.isValid())
            m_outlineColor = c;
    }
    if (j.contains(QStringLiteral("outlineWidthPx")))
        m_outlineWidthPx =
            qBound(0.0, j.value(QStringLiteral("outlineWidthPx")).toDouble(m_outlineWidthPx), 10.0);
    // Legacy "highlightTagged"/"tagged*" keys are intentionally ignored —
    // they migrate to the CoupledNodeSublayer in
    // SWMM2DMeshLayer::onSublayersJsonLoaded.

    readAttributeJson(j);
    if (j.contains(QStringLiteral("sizeByAttribute"))) {
        const QByteArray key = j.value(QStringLiteral("sizeByAttribute")).toString().toUtf8();
        const MeshAttribute *a = meshAttribute(MeshDomain::Vertex, key);
        m_sizeByAttributeKey = a && a->kind == MeshAttribute::Kind::Numeric ? key : QByteArray();
    }
    if (j.contains(QStringLiteral("sizeMinPx")))
        m_sizeMinPx = qBound(0.5, j.value(QStringLiteral("sizeMinPx")).toDouble(m_sizeMinPx), 50.0);
    if (j.contains(QStringLiteral("sizeMaxPx")))
        m_sizeMaxPx = qBound(0.5, j.value(QStringLiteral("sizeMaxPx")).toDouble(m_sizeMaxPx), 50.0);
    touch();
}

MeshNodeSublayer::MeshNodeSublayer(QString id_, QObject *parent)
    : ISublayer(parent), m_id(std::move(id_)), m_style(new MeshNodeStyle(this))
{
    connect(m_style, &SublayerStyle::styleChanged, this, &ISublayer::invalidated);
}

QString MeshNodeSublayer::displayName() const
{
    const MeshNodeStyle *st = m_style;
    QString name = st->colorsByAttribute()
                       ? tr("Mesh Vertices — %1").arg(attributeLegendTitle(*st, m_inputs))
                       : tr("Mesh Vertices");
    if (!st->sizeByAttributeKey().isEmpty()) {
        const MeshAttribute *s = meshAttribute(MeshDomain::Vertex, st->sizeByAttributeKey());
        name += tr(", size by %1").arg(s ? s->label : QString::fromUtf8(st->sizeByAttributeKey()));
    }
    return name;
}

void MeshNodeSublayer::setVisible(bool v)
{
    if (m_visible == v)
        return;
    m_visible = v;
    emit invalidated();
}

void MeshNodeSublayer::setOpacity(qreal o)
{
    o = qBound(0.0, o, 1.0);
    if (qFuzzyCompare(m_opacity + 1.0, o + 1.0))
        return;
    m_opacity = o;
    emit invalidated();
}

void MeshNodeSublayer::setLegendInputs(const AttributeLegendInputs &in)
{
    AttributeLegendInputs next = in;
    if (!std::isfinite(next.lo) || !std::isfinite(next.hi))
        next.hasRange = false;
    if (!next.hasRange)
        next.lo = next.hi = 0.0;
    if (next == m_inputs)
        return;
    m_inputs = std::move(next);
    emit invalidated();
}

QList<LegendSymbolItem> MeshNodeSublayer::legendSymbolItems() const
{
    const MeshNodeStyle *st = m_style;
    const auto markerProps = [st](double sizePx) {
        return QVariantMap{{QStringLiteral("sizePx"), sizePx},
                           {QStringLiteral("shape"), int(st->shape())}};
    };
    QList<LegendSymbolItem> out;
    if (st->colorsByAttribute())
        out = attributeLegendRows(*st, m_inputs, m_id, attributeLegendTitle(*st, m_inputs),
                                  SymbolLayerKind::SimpleMarker, markerProps(st->markerSizePx()),
                                  st->color(), m_opacity);
    else
        out.append(legendSwatch(m_id, {}, tr("Mesh Vertices"), st->color(), m_opacity,
                                SymbolLayerKind::SimpleMarker, markerProps(st->markerSizePx())));
    if (!st->sizeByAttributeKey().isEmpty()) {
        const MeshAttribute *s = meshAttribute(MeshDomain::Vertex, st->sizeByAttributeKey());
        const QString label = s ? s->label : QString::fromUtf8(st->sizeByAttributeKey());
        out.append(legendSwatch(m_id, QStringLiteral("size.min"), tr("%1 — smallest").arg(label),
                                st->color(), m_opacity, SymbolLayerKind::SimpleMarker,
                                markerProps(st->sizeMinPx())));
        out.append(legendSwatch(m_id, QStringLiteral("size.max"), tr("%1 — largest").arg(label),
                                st->color(), m_opacity, SymbolLayerKind::SimpleMarker,
                                markerProps(st->sizeMaxPx())));
    }
    return out;
}

QSGNode *MeshNodeSublayer::buildOrUpdateNode(QSGNode *existing, const SublayerContext &ctx)
{
    Q_UNUSED(ctx);
    return existing; // QSG geometry is built in SWMM2DMeshQSGRenderer (style is consumed there).
}

} // namespace OpenSWMM::Render
