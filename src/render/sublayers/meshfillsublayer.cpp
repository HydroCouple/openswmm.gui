/**
 * @file      meshfillsublayer.cpp
 * @brief     Slice S5.1 — static mesh cell row; cell-data styling 2026-12-03; mesh style rows
 *            (one attribute per row, drawn as fill / filled contours / contour lines / labels).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "render/sublayers/meshfillsublayer.h"

#include "render/meshattributes.h"

#include <QJsonObject>

#include <algorithm>
#include <cmath>

namespace OpenSWMM::Render
{

namespace
{

constexpr int kMaxLabelDecimals = 6;
constexpr int kMinLabelFontPt = 6;
constexpr int kMaxLabelFontPt = 24;

} // namespace

MeshFillStyle::MeshFillStyle(QObject *parent) : AttributeColoredStyle(MeshDomain::Cell, parent)
{
    // Default to a smooth (Continuous) elevation ramp so terrain fill keeps
    // its historic graduated look. The default names the "Terrain" builtin —
    // the same 5-stop palette the renderer used to hard-code — so the editor's
    // ramp combo and the renderer agree on the default. The renderer still
    // takes the byte-identical legacy path for this ramp; it switches to the
    // scheme's color only once the user picks a *different* ramp, inverts it,
    // or chooses Classified mode (which bins the bed elevation).
    AttributeColoredStyle::setColorByAttributeKey(kElevationKey);
    ClassificationScheme s;
    s.setMode(ClassificationScheme::ClassMode::Continuous);
    s.setRampName(QStringLiteral("Terrain"));
    s.setClassCount(5);
    setScheme(s);

    // The embedded contour styles follow the row's attribute. A child edit is an edit of this
    // style: bump the revision so the renderer's per-row caches rebuild.
    m_bandStyle = new ContourBandStyle(this);
    m_bandStyle->setAttribute(QString::fromUtf8(kElevationKey));
    m_isolineStyle = new IsolineStyle(this);
    m_isolineStyle->setAttribute(QString::fromUtf8(kElevationKey));
    connect(m_bandStyle, &SublayerStyle::styleChanged, this, [this] { touch(); });
    connect(m_isolineStyle, &SublayerStyle::styleChanged, this, [this] { touch(); });
}

void MeshFillStyle::setFillColor(const QColor &v)
{
    if (m_fillColor == v)
        return;
    m_fillColor = v;
    touch();
}

void MeshFillStyle::setHillshadeStrength(double v)
{
    if (v < 0.0)
        v = 0.0;
    if (v > 1.0)
        v = 1.0;
    if (qFuzzyCompare(m_hillshadeStrength + 1.0, v + 1.0))
        return;
    m_hillshadeStrength = v;
    touch();
}

void MeshFillStyle::setUseElevationRamp(bool v)
{
    if (m_useElevationRamp == v)
        return;
    m_useElevationRamp = v;
    touch();
}

void MeshFillStyle::setColorByAttributeKey(const QByteArray &key)
{
    if (key.isEmpty() || key == colorByAttributeKey())
        return;
    // The children's setters emit styleChanged → touch(); the base touches once more for the
    // key itself. Both land before any listener can observe a half-switched row.
    m_bandStyle->setAttribute(QString::fromUtf8(key));
    m_isolineStyle->setAttribute(QString::fromUtf8(key));
    AttributeColoredStyle::setColorByAttributeKey(key);
}

QByteArray MeshFillStyle::acceptedAttributeKey(const QByteArray &key) const
{
    // Absent or unknown in a saved file (a removed parameter) → the historic elevation fill
    // rather than coloring by nothing.
    return (key == kElevationKey || meshCellAttribute(key)) ? key : QByteArray(kElevationKey);
}

void MeshFillStyle::setFill(bool on)
{
    if (m_fill == on)
        return;
    m_fill = on;
    touch();
}

void MeshFillStyle::setFilledContours(bool on)
{
    if (m_filledContours == on)
        return;
    m_filledContours = on;
    touch();
}

void MeshFillStyle::setIsolines(bool on)
{
    if (m_isolines == on)
        return;
    m_isolines = on;
    touch();
}

void MeshFillStyle::setShowLabels(bool on)
{
    if (m_showLabels == on)
        return;
    m_showLabels = on;
    touch();
}

void MeshFillStyle::setLabelDecimals(int decimals)
{
    decimals = std::clamp(decimals, 0, kMaxLabelDecimals);
    if (m_labelDecimals == decimals)
        return;
    m_labelDecimals = decimals;
    touch();
}

void MeshFillStyle::setLabelFontPt(int pt)
{
    pt = std::clamp(pt, kMinLabelFontPt, kMaxLabelFontPt);
    if (m_labelFontPt == pt)
        return;
    m_labelFontPt = pt;
    touch();
}

void MeshFillStyle::setLabelColor(const QColor &c)
{
    if (!c.isValid() || m_labelColor == c)
        return;
    m_labelColor = c;
    touch();
}

void MeshFillStyle::setLabelHalo(bool on)
{
    if (m_labelHalo == on)
        return;
    m_labelHalo = on;
    touch();
}

bool MeshFillStyle::setNumberFormat(const NumberLabelFormat &f)
{
    AttributeColoredStyle::setNumberFormat(f);
    m_bandStyle->setNumberFormat(f);
    m_isolineStyle->setNumberFormat(f);
    return true;
}

QJsonObject MeshFillStyle::toJson() const
{
    QJsonObject obj;
    obj.insert(QStringLiteral("fillColor"), m_fillColor.name(QColor::HexArgb));
    obj.insert(QStringLiteral("hillshadeStrength"), m_hillshadeStrength);
    obj.insert(QStringLiteral("useElevationRamp"), m_useElevationRamp);
    obj.insert(QStringLiteral("fill"), m_fill);
    obj.insert(QStringLiteral("filledContours"), m_filledContours);
    obj.insert(QStringLiteral("isolines"), m_isolines);
    // Persisted by catalog key (the same string older files already carry), with the
    // classification and category settings at the top level where older readers and the style
    // dialog's snapshot expect them.
    writeAttributeJson(obj);
    obj.insert(QStringLiteral("showLabels"), m_showLabels);
    obj.insert(QStringLiteral("labelDecimals"), m_labelDecimals);
    obj.insert(QStringLiteral("labelFontPt"), m_labelFontPt);
    obj.insert(QStringLiteral("labelColor"), m_labelColor.name(QColor::HexArgb));
    obj.insert(QStringLiteral("labelHalo"), m_labelHalo);
    obj.insert(QStringLiteral("contourBandStyle"), m_bandStyle->toJson());
    obj.insert(QStringLiteral("isolineStyle"), m_isolineStyle->toJson());
    return obj;
}

void MeshFillStyle::fromJson(const QJsonObject &j)
{
    const QString tok = j.value(QStringLiteral("fillColor")).toString();
    if (!tok.isEmpty()) {
        const QColor c(tok);
        if (c.isValid())
            m_fillColor = c;
    }

    double h = j.value(QStringLiteral("hillshadeStrength")).toDouble(m_hillshadeStrength);
    if (h < 0.0)
        h = 0.0;
    if (h > 1.0)
        h = 1.0;
    m_hillshadeStrength = h;

    m_useElevationRamp = j.value(QStringLiteral("useElevationRamp")).toBool(m_useElevationRamp);
    m_fill = j.value(QStringLiteral("fill")).toBool(m_fill);
    m_filledContours = j.value(QStringLiteral("filledContours")).toBool(m_filledContours);
    m_isolines = j.value(QStringLiteral("isolines")).toBool(m_isolines);

    readAttributeJson(j);

    m_showLabels = j.value(QStringLiteral("showLabels")).toBool(m_showLabels);
    m_labelDecimals = std::clamp(j.value(QStringLiteral("labelDecimals")).toInt(m_labelDecimals), 0,
                                 kMaxLabelDecimals);
    m_labelFontPt = std::clamp(j.value(QStringLiteral("labelFontPt")).toInt(m_labelFontPt),
                               kMinLabelFontPt, kMaxLabelFontPt);
    {
        const QColor c(j.value(QStringLiteral("labelColor")).toString());
        if (c.isValid())
            m_labelColor = c;
    }
    m_labelHalo = j.value(QStringLiteral("labelHalo")).toBool(m_labelHalo);

    // The embedded styles: read when saved, then pinned to the row's attribute (their own
    // "attribute" field is the row's key, whatever the file says). Their styleChanged
    // emissions touch this style on the way; the final touch() reports the whole load.
    if (j.value(QStringLiteral("contourBandStyle")).isObject())
        m_bandStyle->fromJson(j.value(QStringLiteral("contourBandStyle")).toObject());
    if (j.value(QStringLiteral("isolineStyle")).isObject())
        m_isolineStyle->fromJson(j.value(QStringLiteral("isolineStyle")).toObject());
    m_bandStyle->setAttribute(colorByAttribute());
    m_isolineStyle->setAttribute(colorByAttribute());

    touch();
}

MeshFillSublayer::MeshFillSublayer(QString id_, QObject *parent)
    : ISublayer(parent), m_id(std::move(id_)), m_style(new MeshFillStyle(this))
{
    connect(m_style, &SublayerStyle::styleChanged, this, &ISublayer::invalidated);
}

QString MeshFillSublayer::displayName() const
{
    const MeshFillStyle *st = m_style;
    const QString title = attributeLegendTitle(*st, m_inputs);
    QStringList shown;
    if (st->fill())
        shown << tr("fill");
    if (st->filledContours())
        shown << tr("filled contours");
    if (st->isolines())
        shown << tr("contours");
    if (st->showLabels())
        shown << tr("labels");
    // A plain fill keeps the bare attribute name.
    if (shown.isEmpty() || (shown.size() == 1 && st->fill()))
        return title;
    return tr("%1 — %2").arg(title, shown.join(QStringLiteral(", ")));
}

void MeshFillSublayer::setVisible(bool v)
{
    if (m_visible == v)
        return;
    m_visible = v;
    emit invalidated();
}

void MeshFillSublayer::setOpacity(qreal o)
{
    if (o < 0.0)
        o = 0.0;
    if (o > 1.0)
        o = 1.0;
    if (qFuzzyCompare(m_opacity + 1.0, o + 1.0))
        return;
    m_opacity = o;
    emit invalidated();
}

void MeshFillSublayer::setLegendInputs(const AttributeLegendInputs &in)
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

QList<LegendSymbolItem> MeshFillSublayer::legendSymbolItems() const
{
    const MeshFillStyle *st = m_style;
    const QString title = attributeLegendTitle(*st, m_inputs);
    QList<LegendSymbolItem> out;

    if (st->fill()) {
        if (!st->useElevationRamp())
            out.append(legendSwatch(m_id, {}, tr("Cell fill"), st->fillColor(), m_opacity));
        else
            out.append(attributeLegendRows(*st, m_inputs, m_id, title, SymbolLayerKind::SimpleFill,
                                           {}, st->fillColor(), m_opacity));
    }

    if (st->filledContours()) {
        // The bands classify separately from the fill: their own block, keyed "bands." so a
        // legend override of a band class never lands on a fill class.
        const QString prefix = st->fill() ? tr("Filled contours: ") : QString();
        if (m_inputs.hasData && m_inputs.hasRange) {
            QList<LegendSymbolItem> block =
                st->bandStyle()->scheme().legendItems(m_inputs.lo, m_inputs.hi, m_inputs.samples);
            for (auto &item : block) {
                item.sublayerId = m_id;
                item.symbol.opacity = m_opacity;
                item.label = prefix + title + QLatin1Char(' ') + item.label;
                if (!item.classKey.isEmpty())
                    item.classKey.prepend(QStringLiteral("bands."));
            }
            out.append(block);
        } else {
            out.append(legendSwatch(m_id, QStringLiteral("bands.unavailable"),
                                    tr("%1%2 — no data").arg(prefix, title), st->noDataColor(),
                                    m_opacity));
        }
    }

    if (st->isolines()) {
        const IsolineStyle *lines = st->isolineStyle();
        out.append(legendSwatch(m_id, QStringLiteral("isolines"), tr("%1 contours").arg(title),
                                lines->color(), m_opacity, SymbolLayerKind::SimpleLine,
                                {{QStringLiteral("widthPx"), lines->lineWidthPx()}}));
    }

    if (st->showLabels())
        out.append(legendSwatch(m_id, QStringLiteral("labels"), tr("%1 cell values").arg(title),
                                st->labelColor(), m_opacity, SymbolLayerKind::SimpleLine,
                                {{QStringLiteral("widthPx"), 1.0}}));
    return out;
}

QSGNode *MeshFillSublayer::buildOrUpdateNode(QSGNode *existing, const SublayerContext &ctx)
{
    Q_UNUSED(ctx);
    // The SWMM2DMeshQSGRenderer paints the cell row in its own passes from the style bag; this
    // sublayer owns the style, not the geometry. Return the caller's node unchanged.
    return existing;
}

} // namespace OpenSWMM::Render
