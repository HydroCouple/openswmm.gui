/**
 * @file      attributecoloredstyle.cpp
 * @brief     Mesh style rows, Phase 2 — the shared attribute-colored style base, the legend
 *            inputs and the legend row builder.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "render/sublayers/attributecoloredstyle.h"

#include "mesh/meshcellparams.h"
#include "render/categoricalpalette.h"
#include "render/legendrampspec.h"

#include <QCoreApplication>
#include <QJsonArray>

#include <algorithm>
#include <cmath>
#include <limits>

namespace OpenSWMM::Render
{

namespace
{

constexpr int kContinuousLegendSamples = 6;

QString legendTr(const char *text)
{
    return QCoreApplication::translate("AttributeLegendRows", text);
}

QJsonObject colorMapToJson(const QHash<int, QColor> &map)
{
    QJsonObject obj;
    for (auto it = map.cbegin(); it != map.cend(); ++it)
        if (it.value().isValid())
            obj.insert(QString::number(it.key()), it.value().name(QColor::HexArgb));
    return obj;
}

QHash<int, QColor> colorMapFromJson(const QJsonObject &obj)
{
    QHash<int, QColor> map;
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
        bool ok = false;
        const int v = it.key().toInt(&ok);
        const QColor c(it.value().toString());
        if (ok && c.isValid())
            map.insert(v, c);
    }
    return map;
}

QJsonObject labelMapToJson(const QHash<int, QString> &map)
{
    QJsonObject obj;
    for (auto it = map.cbegin(); it != map.cend(); ++it)
        if (!it.value().isEmpty())
            obj.insert(QString::number(it.key()), it.value());
    return obj;
}

QHash<int, QString> labelMapFromJson(const QJsonObject &obj)
{
    QHash<int, QString> map;
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
        bool ok = false;
        const int v = it.key().toInt(&ok);
        const QString s = it.value().toString();
        if (ok && !s.isEmpty())
            map.insert(v, s);
    }
    return map;
}

} // namespace

// ─── AttributeColoredStyle ──────────────────────────────────────────────────

AttributeColoredStyle::AttributeColoredStyle(MeshDomain domain, QObject *parent)
    : SublayerStyle(parent), m_domain(domain)
{
}

void AttributeColoredStyle::touch()
{
    ++m_revision;
    setDirty();
}

const MeshAttribute *AttributeColoredStyle::attribute() const
{
    return meshAttribute(m_domain, m_colorByAttributeKey);
}

bool AttributeColoredStyle::colorsByCategory() const
{
    const MeshAttribute *a = attribute();
    return a && a->kind == MeshAttribute::Kind::Category;
}

int AttributeColoredStyle::categoryBase() const
{
    if (m_domain != MeshDomain::Cell)
        return 0;
    const mesh::CellParamSpec *s = mesh::cellParamSpec(m_colorByAttributeKey);
    return s ? int(std::lround(s->min)) : 0;
}

QColor AttributeColoredStyle::categoryColorForValue(int v) const
{
    const QColor over = m_categoryColors.value(v);
    if (over.isValid())
        return over;
    const QList<QColor> pal = ::CategoricalPalette::byName(m_categoryPalette);
    const int n = int(pal.size());
    if (n <= 0)
        return m_noDataColor;
    // A registry enumeration's first value is the spec's min, so shift it to a 0-based
    // palette index before wrapping. Collected categories are already 0-based indices.
    int i = (v - categoryBase()) % n;
    if (i < 0)
        i += n;
    return pal.at(i);
}

QString AttributeColoredStyle::categoryLabel(int v, const QString &fallback) const
{
    const QString over = m_categoryLabels.value(v);
    return over.isEmpty() ? fallback : over;
}

void AttributeColoredStyle::setColorByAttributeKey(const QByteArray &key)
{
    if (key == m_colorByAttributeKey)
        return;
    m_colorByAttributeKey = key;
    touch();
}

void AttributeColoredStyle::setNoDataColor(const QColor &v)
{
    if (m_noDataColor == v)
        return;
    m_noDataColor = v;
    touch();
}

void AttributeColoredStyle::setCategoryPalette(const QString &v)
{
    if (m_categoryPalette == v)
        return;
    m_categoryPalette = v;
    touch();
}

void AttributeColoredStyle::setCategoryColor(int v, const QColor &c)
{
    if (c.isValid()) {
        if (m_categoryColors.value(v) == c)
            return;
        m_categoryColors.insert(v, c);
    } else if (!m_categoryColors.remove(v)) {
        return;
    }
    touch();
}

void AttributeColoredStyle::resetCategoryColors()
{
    if (m_categoryColors.isEmpty())
        return;
    m_categoryColors.clear();
    touch();
}

void AttributeColoredStyle::setCategoryLabel(int v, const QString &label)
{
    if (!label.isEmpty()) {
        if (m_categoryLabels.value(v) == label)
            return;
        m_categoryLabels.insert(v, label);
    } else if (!m_categoryLabels.remove(v)) {
        return;
    }
    touch();
}

void AttributeColoredStyle::setCategoryHidden(int v, bool hidden)
{
    if (hidden) {
        if (m_hiddenCategories.contains(v))
            return;
        m_hiddenCategories.insert(v);
    } else if (!m_hiddenCategories.remove(v)) {
        return;
    }
    touch();
}

void AttributeColoredStyle::setScheme(const ClassificationScheme &s)
{
    if (m_scheme == s)
        return;
    m_scheme = s;
    touch();
}

bool AttributeColoredStyle::numberFormat(NumberLabelFormat *out) const
{
    *out = m_scheme.numberFormat();
    return true;
}

bool AttributeColoredStyle::setNumberFormat(const NumberLabelFormat &f)
{
    ClassificationScheme s = m_scheme;
    s.setNumberFormat(f);
    setScheme(s);
    return true;
}

QByteArray AttributeColoredStyle::acceptedAttributeKey(const QByteArray &key) const
{
    return meshAttribute(m_domain, key) ? key : QByteArray();
}

void AttributeColoredStyle::writeAttributeJson(QJsonObject &j) const
{
    j.insert(QStringLiteral("colorByAttribute"), QString::fromUtf8(m_colorByAttributeKey));
    j.insert(QStringLiteral("classification"), m_scheme.toJson());
    j.insert(QStringLiteral("noDataColor"), m_noDataColor.name(QColor::HexArgb));
    j.insert(QStringLiteral("categoryPalette"), m_categoryPalette);
    j.insert(QStringLiteral("categoryColors"), colorMapToJson(m_categoryColors));
    j.insert(QStringLiteral("categoryLabels"), labelMapToJson(m_categoryLabels));
    QJsonArray hidden;
    QList<int> hiddenSorted(m_hiddenCategories.cbegin(), m_hiddenCategories.cend());
    std::sort(hiddenSorted.begin(), hiddenSorted.end());
    for (int v : hiddenSorted)
        hidden.append(v);
    j.insert(QStringLiteral("hiddenCategories"), hidden);
}

void AttributeColoredStyle::readAttributeJson(const QJsonObject &j)
{
    if (j.contains(QStringLiteral("colorByAttribute")))
        m_colorByAttributeKey =
            acceptedAttributeKey(j.value(QStringLiteral("colorByAttribute")).toString().toUtf8());
    if (j.contains(QStringLiteral("classification")))
        m_scheme =
            ClassificationScheme::fromJson(j.value(QStringLiteral("classification")).toObject());
    {
        const QColor c(j.value(QStringLiteral("noDataColor")).toString());
        if (c.isValid())
            m_noDataColor = c;
    }
    const QString p = j.value(QStringLiteral("categoryPalette")).toString();
    if (!p.isEmpty())
        m_categoryPalette = p;
    m_categoryColors = colorMapFromJson(j.value(QStringLiteral("categoryColors")).toObject());
    m_categoryLabels = labelMapFromJson(j.value(QStringLiteral("categoryLabels")).toObject());
    m_hiddenCategories.clear();
    for (const QJsonValue &v : j.value(QStringLiteral("hiddenCategories")).toArray())
        if (v.isDouble())
            m_hiddenCategories.insert(v.toInt());
}

// ─── AttributeLegendInputs ──────────────────────────────────────────────────

QString AttributeLegendInputs::categoryName(int value) const
{
    const int i = value - categoryBase;
    if (i >= 0 && i < names.size())
        return names.at(i);
    return QString::number(value);
}

bool AttributeLegendInputs::operator==(const AttributeLegendInputs &o) const
{
    return hasData == o.hasData && hasRange == o.hasRange && lo == o.lo && hi == o.hi &&
           samples == o.samples && present == o.present && names == o.names &&
           categoryBase == o.categoryBase && counts == o.counts &&
           depthUnitLabel == o.depthUnitLabel;
}

// ─── Legend rows ────────────────────────────────────────────────────────────

LegendSymbolItem legendSwatch(const QString &sublayerId, const QString &classKey,
                              const QString &label, const QColor &color, qreal opacity,
                              SymbolLayerKind kind, const QVariantMap &props)
{
    LegendSymbolItem item;
    item.sublayerId = sublayerId;
    item.classKey = classKey;
    item.label = label;
    SymbolLayer layer;
    layer.kind = kind;
    layer.props = props;
    SymbolProps::writeColor(layer.props, QStringLiteral("color"), color);
    item.symbol.layers.append(layer);
    item.symbol.opacity = opacity;
    return item;
}

namespace
{
QString attributeName(const AttributeColoredStyle &style)
{
    const MeshAttribute *attr = style.attribute();
    return attr ? attr->label : QString::fromUtf8(style.colorByAttributeKey());
}

/** "m" or "ft" for a length; empty for other attributes or when not known. */
QString attributeUnits(const AttributeColoredStyle &style, const AttributeLegendInputs &in)
{
    const MeshAttribute *attr = style.attribute();
    return attr && attr->lengthUnit ? in.depthUnitLabel : QString();
}
} // namespace

QString attributeLegendTitle(const AttributeColoredStyle &style, const AttributeLegendInputs &in)
{
    const QString units = attributeUnits(style, in);
    return units.isEmpty() ? attributeName(style)
                           : QStringLiteral("%1 [%2]").arg(attributeName(style), units);
}

QList<LegendSymbolItem>
attributeLegendRows(const AttributeColoredStyle &style, const AttributeLegendInputs &in,
                    const QString &sublayerId, const QString &title, SymbolLayerKind swatchKind,
                    const QVariantMap &swatchProps, const QColor &uniformColor, qreal opacity)
{
    const auto swatch = [&](const QString &key, const QString &label, const QColor &color) {
        return legendSwatch(sublayerId, key, label, color, opacity, swatchKind, swatchProps);
    };
    const MeshAttribute *attr = style.attribute();

    // Categorical: one row per value actually present and not hidden, labeled with the
    // category's (overridden) name. A single ramp swatch would say nothing about which
    // categories are in play, which is the entire reason to color by them.
    if (style.colorsByCategory()) {
        QList<LegendSymbolItem> out;
        for (int v : in.present) {
            if (!style.categoryVisible(v))
                continue;
            LegendSymbolItem row =
                swatch(QString::number(v), style.categoryLabel(v, in.categoryName(v)),
                       style.categoryColorForValue(v));
            row.sortIndex = v;
            out.append(row);
        }
        if (!out.isEmpty())
            return out;
        // Nothing present yet — fall through to the no-data swatch rather than an empty legend.
    }

    // An attribute with no data at all must not render as a plausible-looking uniform
    // swatch — say so.
    if (!in.hasData) {
        const QString label = style.colorsByCategory() ? legendTr("%1 — no values").arg(title)
                              : (attr && !attr->live)
                                  ? legendTr("%1 — no data (engine support pending)").arg(title)
                                  : legendTr("%1 — no data").arg(title);
        return {swatch({}, label, style.noDataColor())};
    }

    const ClassificationScheme &scheme = style.scheme();
    if (in.hasRange) {
        // Numeric attribute with a known span: the results layer's legend shape.
        const auto effective = scheme.effectiveRange(in.lo, in.hi);
        const QString error = scheme.validationError(in.lo, in.hi);
        if (!error.isEmpty() || !std::isfinite(effective.first) || !std::isfinite(effective.second))
            return {swatch({}, legendTr("%1 — invalid classification: %2").arg(title, error),
                           style.noDataColor())};
        QList<LegendSymbolItem> block;
        if (scheme.mode() == ClassificationScheme::ClassMode::Classified) {
            block = scheme.legendItems(in.lo, in.hi, in.samples);
            for (auto &item : block) {
                item.sublayerId = sublayerId;
                item.symbol.opacity = opacity;
                item.label = title + QLatin1Char(' ') + item.label;
                // The scheme's swatches are fills; a line or marker row keeps its own kind.
                if (swatchKind != SymbolLayerKind::SimpleFill && !item.symbol.layers.isEmpty()) {
                    SymbolLayer &layer = item.symbol.layers.first();
                    const QColor color =
                        SymbolProps::readColor(layer.props, QStringLiteral("color"), QColor());
                    layer.kind = swatchKind;
                    layer.props = swatchProps;
                    SymbolProps::writeColor(layer.props, QStringLiteral("color"), color);
                }
            }
            return block;
        }
        const int count = effective.first == effective.second ? 1 : kContinuousLegendSamples;
        for (int i = 0; i < count; ++i) {
            const double value =
                effective.first + (effective.second - effective.first) * i / std::max(1, count - 1);
            auto item = swatch(QString::number(i),
                               title + QLatin1Char(' ') + scheme.numberFormat().formatLabel(value),
                               scheme.colorForValue(value, in.lo, in.hi));
            item.range = {value, value};
            block.append(item);
        }
        scheme.addOutsideRangeLegendItems(block, effective.first, effective.second);
        for (auto &item : block)
            if (item.classKey.isEmpty()) { // the outside rows
                item.sublayerId = sublayerId;
                item.symbol.opacity = opacity;
                item.label = title + QLatin1Char(' ') + item.label;
            }
        // The samples and the outside rows are one continuous ramp: the map legend can draw
        // them as a color bar.
        if (effective.second > effective.first) {
            LegendRampSpec spec = scheme.rampSpec(effective.first, effective.second);
            spec.title = attributeName(style);
            spec.units = attributeUnits(style, in);
            tagLegendRamp(block, 0, int(block.size()), spec);
        }
        return block;
    }

    // No span pushed yet (a bare sublayer, or before the host's first refresh): one summary
    // swatch plus the outside-range rows.
    QList<LegendSymbolItem> out{swatch({}, title, uniformColor)};
    const double nan = std::numeric_limits<double>::quiet_NaN();
    scheme.addOutsideRangeLegendItems(out, scheme.useCustomRange() ? scheme.rangeMin() : nan,
                                      scheme.useCustomRange() ? scheme.rangeMax() : nan);
    for (auto &row : out) {
        row.sublayerId = sublayerId;
        row.symbol.opacity = opacity;
    }
    return out;
}

} // namespace OpenSWMM::Render
