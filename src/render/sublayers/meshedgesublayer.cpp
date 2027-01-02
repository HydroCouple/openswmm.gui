/**
 * @file      meshedgesublayer.cpp
 * @brief     Stylable wireframe-edge row for the 2D mesh.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "render/sublayers/meshedgesublayer.h"

#include <QJsonObject>

#include <cmath>

namespace OpenSWMM::Render
{

// Boundary-condition coloring moved to MeshBcStyle (meshbcsublayer.cpp) —
// BC indicators are their own sublayer now. Legacy "bc*"-prefixed keys in a
// style file are ignored here and migrated by
// SWMM2DMeshLayer::onSublayersJsonLoaded.

MeshEdgeStyle::MeshEdgeStyle(QObject *parent) : AttributeColoredStyle(MeshDomain::Edge, parent)
{
    seedSchemeFromLegacy();
}

void MeshEdgeStyle::seedSchemeFromLegacy()
{
    // Mirror the legacy two-tier slope split as a 2-class scheme over the
    // normalized slope range [0,1] (slope / maxSlope). The single interior
    // break sits at slopeBreak; low class = color, high class = wideColor.
    // The renderer keeps its dedicated thin/wide path while the scheme stays
    // at this default; once classCount > 2 (or the user edits it) the edge
    // pass colors by slope class instead.
    m_scheme.setMode(ClassificationScheme::ClassMode::Classified);
    m_scheme.setRampName(QString());
    m_scheme.setUseCustomRange(true);
    m_scheme.setRangeMin(0.0);
    m_scheme.setRangeMax(1.0);
    m_scheme.setMethod(BinMethod::Manual);
    m_scheme.setManualBreaks({m_slopeBreak});
    m_scheme.setClassCount(2);
    m_scheme.setLowColor(m_color);
    m_scheme.setHighColor(m_wideColor);
    m_scheme.setColorOverride(0, m_color);
    m_scheme.setColorOverride(1, m_wideColor);
}

void MeshEdgeStyle::setLineWidthPx(double v)
{
    v = qBound(0.1, v, 20.0);
    if (qFuzzyCompare(m_lineWidthPx + 1.0, v + 1.0))
        return;
    m_lineWidthPx = v;
    touch();
}

void MeshEdgeStyle::setSlopeBreak(double v)
{
    v = qBound(0.0, v, 1.0);
    if (qFuzzyCompare(m_slopeBreak + 1.0, v + 1.0))
        return;
    m_slopeBreak = v;
    touch();
}

void MeshEdgeStyle::setWideWidthPx(double v)
{
    v = qBound(0.1, v, 20.0);
    if (qFuzzyCompare(m_wideWidthPx + 1.0, v + 1.0))
        return;
    m_wideWidthPx = v;
    touch();
}

void MeshEdgeStyle::setColorByAttributeKey(const QByteArray &key)
{
    const bool wasKeyed = colorsByAttribute();
    AttributeColoredStyle::setColorByAttributeKey(key);
    if (colorsByAttribute() == wasKeyed)
        return;
    if (colorsByAttribute())
        m_scheme = ClassificationScheme(); // attribute classes over the row's own range
    else
        seedSchemeFromLegacy(); // back to the uniform look: the slope split
    touch();
}

void MeshEdgeStyle::setWidthByAttributeKey(const QByteArray &key)
{
    const MeshAttribute *a = meshAttribute(MeshDomain::Edge, key);
    const QByteArray accepted = a && a->kind == MeshAttribute::Kind::Numeric ? key : QByteArray();
    if (m_widthByAttributeKey == accepted)
        return;
    m_widthByAttributeKey = accepted;
    touch();
}

void MeshEdgeStyle::setWidthMinPx(double v)
{
    v = qBound(0.1, v, 20.0);
    if (qFuzzyCompare(m_widthMinPx + 1.0, v + 1.0))
        return;
    m_widthMinPx = v;
    touch();
}

void MeshEdgeStyle::setWidthMaxPx(double v)
{
    v = qBound(0.1, v, 20.0);
    if (qFuzzyCompare(m_widthMaxPx + 1.0, v + 1.0))
        return;
    m_widthMaxPx = v;
    touch();
}

QJsonObject MeshEdgeStyle::toJson() const
{
    QJsonObject j;
    j[QStringLiteral("color")] = m_color.name(QColor::HexArgb);
    j[QStringLiteral("lineWidthPx")] = m_lineWidthPx;
    j[QStringLiteral("dashPattern")] = int(m_dashPattern);
    j[QStringLiteral("useSlopeDrivenWidth")] = m_useSlopeDrivenWidth;
    j[QStringLiteral("slopeBreak")] = m_slopeBreak;
    j[QStringLiteral("wideWidthPx")] = m_wideWidthPx;
    j[QStringLiteral("wideColor")] = m_wideColor.name(QColor::HexArgb);
    writeAttributeJson(j); // colorByAttribute, classification, noDataColor, category fields
    j[QStringLiteral("widthByAttribute")] = QString::fromUtf8(m_widthByAttributeKey);
    j[QStringLiteral("widthMinPx")] = m_widthMinPx;
    j[QStringLiteral("widthMaxPx")] = m_widthMaxPx;
    return j;
}

void MeshEdgeStyle::fromJson(const QJsonObject &j)
{
    if (j.contains(QStringLiteral("color"))) {
        const QColor c(j.value(QStringLiteral("color")).toString());
        if (c.isValid())
            m_color = c;
    }
    if (j.contains(QStringLiteral("lineWidthPx")))
        m_lineWidthPx =
            qBound(0.1, j.value(QStringLiteral("lineWidthPx")).toDouble(m_lineWidthPx), 20.0);
    if (j.contains(QStringLiteral("dashPattern")))
        m_dashPattern = static_cast<Qt::PenStyle>(
            j.value(QStringLiteral("dashPattern")).toInt(int(Qt::SolidLine)));
    if (j.contains(QStringLiteral("useSlopeDrivenWidth")))
        m_useSlopeDrivenWidth =
            j.value(QStringLiteral("useSlopeDrivenWidth")).toBool(m_useSlopeDrivenWidth);
    if (j.contains(QStringLiteral("slopeBreak")))
        m_slopeBreak =
            qBound(0.0, j.value(QStringLiteral("slopeBreak")).toDouble(m_slopeBreak), 1.0);
    if (j.contains(QStringLiteral("wideWidthPx")))
        m_wideWidthPx =
            qBound(0.1, j.value(QStringLiteral("wideWidthPx")).toDouble(m_wideWidthPx), 20.0);
    if (j.contains(QStringLiteral("wideColor"))) {
        const QColor c(j.value(QStringLiteral("wideColor")).toString());
        if (c.isValid())
            m_wideColor = c;
    }

    // Legacy "colorByBC" / "bc*" keys are intentionally ignored here — they
    // migrate to the MeshBcSublayer in SWMM2DMeshLayer::onSublayersJsonLoaded.

    readAttributeJson(j);
    if (!j.contains(QStringLiteral("classification")))
        seedSchemeFromLegacy(); // older file — reproduce the legacy 2-tier look

    if (j.contains(QStringLiteral("widthByAttribute"))) {
        const QByteArray key = j.value(QStringLiteral("widthByAttribute")).toString().toUtf8();
        const MeshAttribute *a = meshAttribute(MeshDomain::Edge, key);
        m_widthByAttributeKey = a && a->kind == MeshAttribute::Kind::Numeric ? key : QByteArray();
    }
    if (j.contains(QStringLiteral("widthMinPx")))
        m_widthMinPx =
            qBound(0.1, j.value(QStringLiteral("widthMinPx")).toDouble(m_widthMinPx), 20.0);
    if (j.contains(QStringLiteral("widthMaxPx")))
        m_widthMaxPx =
            qBound(0.1, j.value(QStringLiteral("widthMaxPx")).toDouble(m_widthMaxPx), 20.0);

    touch();
}

MeshEdgeSublayer::MeshEdgeSublayer(QString id_, QObject *parent)
    : ISublayer(parent), m_id(std::move(id_)), m_style(new MeshEdgeStyle(this))
{
    connect(m_style, &SublayerStyle::styleChanged, this, &ISublayer::invalidated);
}

QString MeshEdgeSublayer::displayName() const
{
    const MeshEdgeStyle *st = m_style;
    QString name = st->colorsByAttribute()
                       ? tr("Mesh Edges — %1").arg(attributeLegendTitle(*st, m_inputs))
                       : tr("Mesh Edges");
    if (!st->widthByAttributeKey().isEmpty()) {
        const MeshAttribute *w = meshAttribute(MeshDomain::Edge, st->widthByAttributeKey());
        name +=
            tr(", width by %1").arg(w ? w->label : QString::fromUtf8(st->widthByAttributeKey()));
    }
    return name;
}

void MeshEdgeSublayer::setVisible(bool v)
{
    if (m_visible == v)
        return;
    m_visible = v;
    emit invalidated();
}

void MeshEdgeSublayer::setOpacity(qreal o)
{
    o = qBound(0.0, o, 1.0);
    if (qFuzzyCompare(m_opacity + 1.0, o + 1.0))
        return;
    m_opacity = o;
    emit invalidated();
}

void MeshEdgeSublayer::setLegendInputs(const AttributeLegendInputs &in)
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

QList<LegendSymbolItem> MeshEdgeSublayer::legendSymbolItems() const
{
    // BC legend rows moved to MeshBcSublayer — this sublayer is the wireframe only.
    const MeshEdgeStyle *st = m_style;
    const QVariantMap lineProps{{QStringLiteral("widthPx"), st->lineWidthPx()}};
    QList<LegendSymbolItem> out;
    if (st->colorsByAttribute())
        out = attributeLegendRows(*st, m_inputs, m_id, attributeLegendTitle(*st, m_inputs),
                                  SymbolLayerKind::SimpleLine, lineProps, st->color(), m_opacity);
    else
        out.append(legendSwatch(m_id, {}, tr("Mesh Edges"), st->color(), m_opacity,
                                SymbolLayerKind::SimpleLine, lineProps));
    if (!st->widthByAttributeKey().isEmpty()) {
        const MeshAttribute *w = meshAttribute(MeshDomain::Edge, st->widthByAttributeKey());
        const QString label = w ? w->label : QString::fromUtf8(st->widthByAttributeKey());
        out.append(legendSwatch(m_id, QStringLiteral("width.min"), tr("%1 — narrowest").arg(label),
                                st->color(), m_opacity, SymbolLayerKind::SimpleLine,
                                {{QStringLiteral("widthPx"), st->widthMinPx()}}));
        out.append(legendSwatch(m_id, QStringLiteral("width.max"), tr("%1 — widest").arg(label),
                                st->color(), m_opacity, SymbolLayerKind::SimpleLine,
                                {{QStringLiteral("widthPx"), st->widthMaxPx()}}));
    }
    return out;
}

QSGNode *MeshEdgeSublayer::buildOrUpdateNode(QSGNode *existing, const SublayerContext &ctx)
{
    Q_UNUSED(ctx);
    return existing; // QSG geometry is built in SWMM2DMeshQSGRenderer (style is consumed there).
}

} // namespace OpenSWMM::Render
