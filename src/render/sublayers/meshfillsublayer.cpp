/**
 * @file      meshfillsublayer.cpp
 * @brief     Slice S5.1 — static mesh cell-fill sublayer; cell-data styling 2026-12-03.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "render/sublayers/meshfillsublayer.h"

#include "mesh/meshcellparams.h"
#include "render/categoricalpalette.h"
#include "render/legendrampspec.h"
#include "render/meshcellattributes.h"

#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>
#include <cmath>
#include <limits>

namespace OpenSWMM::Render
{

namespace
{

constexpr int kMaxLabelDecimals = 6;
constexpr int kMinLabelFontPt = 6;
constexpr int kMaxLabelFontPt = 24;
constexpr int kContinuousLegendSamples = 6;

LegendSymbolItem swatch(const QString &id, const QString &key, const QString &label,
                        const QColor &color, qreal opacity)
{
    LegendSymbolItem item;
    item.sublayerId = id;
    item.classKey = key;
    item.label = label;
    SymbolLayer fill;
    fill.kind = SymbolLayerKind::SimpleFill;
    SymbolProps::writeColor(fill.props, QStringLiteral("color"), color);
    item.symbol.layers.append(fill);
    item.symbol.opacity = opacity;
    return item;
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

MeshFillStyle::MeshFillStyle(QObject *parent) : SublayerStyle(parent)
{
    // Default to a smooth (Continuous) elevation ramp so terrain fill keeps
    // its historic graduated look. The default names the "Terrain" builtin —
    // the same 5-stop palette the renderer used to hard-code — so the editor's
    // ramp combo and the renderer agree on the default. The renderer still
    // takes the byte-identical legacy path for this ramp; it switches to the
    // scheme's color only once the user picks a *different* ramp, inverts it,
    // or chooses Classified mode (which bins the bed elevation).
    m_scheme.setMode(ClassificationScheme::ClassMode::Continuous);
    m_scheme.setRampName(QStringLiteral("Terrain"));
    m_scheme.setClassCount(5);
}

void MeshFillStyle::touch()
{
    ++m_revision;
    setDirty();
}

void MeshFillStyle::setScheme(const ClassificationScheme &s)
{
    if (m_scheme == s)
        return;
    m_scheme = s;
    touch();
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

QJsonObject MeshFillStyle::attributeBundleJson() const
{
    QJsonObject b;
    b.insert(QStringLiteral("classification"), m_scheme.toJson());
    b.insert(QStringLiteral("categoryPalette"), m_categoryPalette);
    b.insert(QStringLiteral("categoryColors"), colorMapToJson(m_categoryColors));
    b.insert(QStringLiteral("categoryLabels"), labelMapToJson(m_categoryLabels));
    QJsonArray hidden;
    QList<int> hiddenSorted(m_hiddenCategories.cbegin(), m_hiddenCategories.cend());
    std::sort(hiddenSorted.begin(), hiddenSorted.end());
    for (int v : hiddenSorted)
        hidden.append(v);
    b.insert(QStringLiteral("hiddenCategories"), hidden);
    b.insert(QStringLiteral("showLabels"), m_showLabels);
    b.insert(QStringLiteral("labelDecimals"), m_labelDecimals);
    b.insert(QStringLiteral("labelFontPt"), m_labelFontPt);
    b.insert(QStringLiteral("labelColor"), m_labelColor.name(QColor::HexArgb));
    b.insert(QStringLiteral("labelHalo"), m_labelHalo);
    return b;
}

void MeshFillStyle::applyAttributeBundle(const QJsonObject &b)
{
    if (b.contains(QStringLiteral("classification")))
        m_scheme =
            ClassificationScheme::fromJson(b.value(QStringLiteral("classification")).toObject());
    const QString p = b.value(QStringLiteral("categoryPalette")).toString();
    if (!p.isEmpty())
        m_categoryPalette = p;
    m_categoryColors = colorMapFromJson(b.value(QStringLiteral("categoryColors")).toObject());
    m_categoryLabels = labelMapFromJson(b.value(QStringLiteral("categoryLabels")).toObject());
    m_hiddenCategories.clear();
    for (const QJsonValue &v : b.value(QStringLiteral("hiddenCategories")).toArray())
        if (v.isDouble())
            m_hiddenCategories.insert(v.toInt());
    m_showLabels = b.value(QStringLiteral("showLabels")).toBool(m_showLabels);
    m_labelDecimals = std::clamp(b.value(QStringLiteral("labelDecimals")).toInt(m_labelDecimals), 0,
                                 kMaxLabelDecimals);
    m_labelFontPt = std::clamp(b.value(QStringLiteral("labelFontPt")).toInt(m_labelFontPt),
                               kMinLabelFontPt, kMaxLabelFontPt);
    {
        const QColor c(b.value(QStringLiteral("labelColor")).toString());
        if (c.isValid())
            m_labelColor = c;
    }
    m_labelHalo = b.value(QStringLiteral("labelHalo")).toBool(m_labelHalo);
}

void MeshFillStyle::applyDefaultBundle(const QByteArray &key)
{
    // Fresh settings for an attribute never styled before. Label settings are
    // kept: they are a display preference, not a per-attribute classification.
    ClassificationScheme s;
    s.setMode(ClassificationScheme::ClassMode::Continuous);
    s.setClassCount(5);
    s.setRampName(key == kElevationKey ? QStringLiteral("Terrain") : QStringLiteral("Viridis"));
    m_scheme = s;
    m_categoryPalette = QStringLiteral("Tab10");
    m_categoryColors.clear();
    m_categoryLabels.clear();
    m_hiddenCategories.clear();
}

void MeshFillStyle::setColorByAttributeKey(const QByteArray &key)
{
    if (key.isEmpty() || key == m_colorByAttributeKey)
        return;
    m_perAttribute.insert(m_colorByAttributeKey, attributeBundleJson());
    m_colorByAttributeKey = key;
    const auto remembered = m_perAttribute.constFind(key);
    if (remembered != m_perAttribute.cend())
        applyAttributeBundle(remembered.value());
    else
        applyDefaultBundle(key);
    touch();
}

void MeshFillStyle::setNoDataColor(const QColor &v)
{
    if (m_noDataColor == v)
        return;
    m_noDataColor = v;
    touch();
}

void MeshFillStyle::setCategoryPalette(const QString &v)
{
    if (m_categoryPalette == v)
        return;
    // Unknown names fall back to Tab10 inside CategoricalPalette::byName, so
    // no validation is needed here.
    m_categoryPalette = v;
    touch();
}

void MeshFillStyle::setCategoryColor(int v, const QColor &c)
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

void MeshFillStyle::resetCategoryColors()
{
    if (m_categoryColors.isEmpty())
        return;
    m_categoryColors.clear();
    touch();
}

void MeshFillStyle::setCategoryLabel(int v, const QString &label)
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

void MeshFillStyle::setCategoryHidden(int v, bool hidden)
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

bool MeshFillStyle::colorsByCategory() const
{
    if (colorsByElevation())
        return false;
    const MeshCellAttribute *a = meshCellAttribute(m_colorByAttributeKey);
    return a && a->kind == MeshCellAttribute::Kind::Category;
}

QColor MeshFillStyle::categoryColorForValue(int v) const
{
    const QColor over = m_categoryColors.value(v);
    if (over.isValid())
        return over;
    const QList<QColor> pal = ::CategoricalPalette::byName(m_categoryPalette);
    const int n = int(pal.size());
    if (n <= 0)
        return m_fillColor;
    // A registry enumeration's first value is the spec's min (mesh::InfilMethod::None
    // is -1), so shift it to a 0-based palette index before wrapping. Collected
    // categories (tag, ownership text, …) are already 0-based indices.
    const mesh::CellParamSpec *s = mesh::cellParamSpec(m_colorByAttributeKey);
    const int base = s ? int(std::lround(s->min)) : 0;
    int i = (v - base) % n;
    if (i < 0)
        i += n;
    return pal.at(i);
}

QString MeshFillStyle::categoryLabel(int v, const QString &fallback) const
{
    const QString over = m_categoryLabels.value(v);
    return over.isEmpty() ? fallback : over;
}

QJsonObject MeshFillStyle::toJson() const
{
    QJsonObject obj;
    obj.insert(QStringLiteral("fillColor"), m_fillColor.name(QColor::HexArgb));
    obj.insert(QStringLiteral("hillshadeStrength"), m_hillshadeStrength);
    obj.insert(QStringLiteral("useElevationRamp"), m_useElevationRamp);
    // Persisted by catalog key (the same string older files already carry).
    obj.insert(QStringLiteral("colorByAttribute"), QString::fromUtf8(m_colorByAttributeKey));
    obj.insert(QStringLiteral("noDataColor"), m_noDataColor.name(QColor::HexArgb));
    // The current attribute's settings stay top-level, where older readers and
    // the style dialog's snapshot expect them; every other remembered attribute
    // sits under perAttribute keyed by catalog key.
    const QJsonObject active = attributeBundleJson();
    for (auto it = active.constBegin(); it != active.constEnd(); ++it)
        obj.insert(it.key(), it.value());
    QJsonObject remembered;
    for (auto it = m_perAttribute.cbegin(); it != m_perAttribute.cend(); ++it)
        if (it.key() != m_colorByAttributeKey)
            remembered.insert(QString::fromUtf8(it.key()), it.value());
    if (!remembered.isEmpty())
        obj.insert(QStringLiteral("perAttribute"), remembered);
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

    // Absent in pre-change style files → stays Elevation → historic render.
    // A key the catalog does not know (a removed parameter) also falls back
    // to elevation rather than coloring by nothing.
    {
        const QByteArray a = j.value(QStringLiteral("colorByAttribute")).toString().toUtf8();
        if (!a.isEmpty())
            m_colorByAttributeKey =
                (a == kElevationKey || meshCellAttribute(a)) ? a : QByteArray(kElevationKey);
    }
    {
        const QString tokNd = j.value(QStringLiteral("noDataColor")).toString();
        if (!tokNd.isEmpty()) {
            const QColor c(tokNd);
            if (c.isValid())
                m_noDataColor = c;
        }
    }

    // The active attribute's settings (top level) — every field optional.
    applyAttributeBundle(j);

    m_perAttribute.clear();
    const QJsonObject remembered = j.value(QStringLiteral("perAttribute")).toObject();
    for (auto it = remembered.constBegin(); it != remembered.constEnd(); ++it)
        if (it.value().isObject())
            m_perAttribute.insert(it.key().toUtf8(), it.value().toObject());

    touch();
}

MeshFillSublayer::MeshFillSublayer(QString id_, QObject *parent)
    : ISublayer(parent), m_id(std::move(id_)), m_style(new MeshFillStyle(this))
{
    connect(m_style, &SublayerStyle::styleChanged, this, &ISublayer::invalidated);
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

void MeshFillSublayer::setAttributeHasData(bool hasData)
{
    if (m_attributeHasData == hasData)
        return;
    m_attributeHasData = hasData;
    emit invalidated();
}

void MeshFillSublayer::setAttributeRange(double lo, double hi, bool valid)
{
    valid = valid && std::isfinite(lo) && std::isfinite(hi);
    if (m_hasRange == valid && (!valid || (m_rangeLo == lo && m_rangeHi == hi)))
        return;
    m_hasRange = valid;
    m_rangeLo = valid ? lo : 0.0;
    m_rangeHi = valid ? hi : 0.0;
    emit invalidated();
}

void MeshFillSublayer::setAttributeSamples(const QVector<double> &samples)
{
    if (m_attributeSamples == samples)
        return;
    m_attributeSamples = samples;
    emit invalidated();
}

void MeshFillSublayer::setCategoriesPresent(const QVector<int> &values)
{
    if (m_categoriesPresent == values)
        return;
    m_categoriesPresent = values;
    emit invalidated();
}

void MeshFillSublayer::setCategoryNames(const QStringList &names)
{
    if (m_categoryNames == names)
        return;
    m_categoryNames = names;
    emit invalidated();
}

QString MeshFillSublayer::categoryName(int value) const
{
    // Registry enumerations start at the spec's min (InfilMethod::None is -1);
    // collected categories are 0-based indices into the pushed names.
    const mesh::CellParamSpec *spec = mesh::cellParamSpec(m_style->colorByAttributeKey());
    const int i = spec ? value - int(std::lround(spec->min)) : value;
    if (i >= 0 && i < m_categoryNames.size())
        return m_categoryNames.at(i);
    return QString::number(value);
}

void MeshFillSublayer::setCategoryCounts(const QHash<int, int> &counts)
{
    if (m_categoryCounts == counts)
        return;
    m_categoryCounts = counts;
    emit invalidated();
}

QList<LegendSymbolItem> MeshFillSublayer::legendSymbolItems() const
{
    const MeshFillStyle *st = m_style;
    const MeshCellAttribute *attr = meshCellAttribute(st->colorByAttributeKey());
    QString title = attr ? attr->label : QString::fromUtf8(st->colorByAttributeKey());
    if (attr && attr->lengthUnit && !m_depthUnitLabel.isEmpty())
        title += QStringLiteral(" [%1]").arg(m_depthUnitLabel);

    // Categorical fill: one row per value actually present and not hidden,
    // labeled with the category's (overridden) name. A single ramp swatch
    // would say nothing about which categories are in play, which is the
    // entire reason to color by them before a run.
    if (st->useElevationRamp() && st->colorsByCategory()) {
        QList<LegendSymbolItem> out;
        for (int v : m_categoriesPresent) {
            if (!st->categoryVisible(v))
                continue;
            LegendSymbolItem row =
                swatch(m_id, QString::number(v), st->categoryLabel(v, categoryName(v)),
                       st->categoryColorForValue(v), m_opacity);
            row.sortIndex = v;
            out.append(row);
        }
        if (!out.isEmpty())
            return out;
        // Nothing present yet (no values at all) — fall through to the no-data
        // swatch below rather than emitting an empty legend.
    }

    if (!st->useElevationRamp())
        return {swatch(m_id, {}, tr("Cell fill"), st->fillColor(), m_opacity)};

    // A selected attribute with no data at all (every gw.* key today) must
    // not render as a plausible-looking uniform fill — say so.
    if (!st->colorsByElevation() && !m_attributeHasData) {
        const QString label = st->colorsByCategory() ? tr("%1 — no values").arg(title)
                              : (attr && !attr->live)
                                  ? tr("%1 — no data (engine support pending)").arg(title)
                                  : tr("%1 — no data").arg(title);
        return {swatch(m_id, {}, label, st->noDataColor(), m_opacity)};
    }

    const ClassificationScheme &scheme = st->scheme();
    if (m_hasRange) {
        // Numeric attribute with a known span: the results layer's legend shape.
        const auto effective = scheme.effectiveRange(m_rangeLo, m_rangeHi);
        const QString error = scheme.validationError(m_rangeLo, m_rangeHi);
        if (!error.isEmpty() || !std::isfinite(effective.first) || !std::isfinite(effective.second))
            return {swatch(m_id, {}, tr("%1 — invalid classification: %2").arg(title, error),
                           st->noDataColor(), m_opacity)};
        QList<LegendSymbolItem> block;
        if (scheme.mode() == ClassificationScheme::ClassMode::Classified) {
            block = scheme.legendItems(m_rangeLo, m_rangeHi, m_attributeSamples);
            for (auto &item : block) {
                item.sublayerId = m_id;
                item.symbol.opacity = m_opacity;
                item.label = title + QLatin1Char(' ') + item.label;
            }
            return block;
        }
        const int count = effective.first == effective.second ? 1 : kContinuousLegendSamples;
        for (int i = 0; i < count; ++i) {
            const double value =
                effective.first + (effective.second - effective.first) * i / std::max(1, count - 1);
            auto item = swatch(m_id, QString::number(i),
                               title + QLatin1Char(' ') + scheme.numberFormat().formatLabel(value),
                               scheme.colorForValue(value, m_rangeLo, m_rangeHi), m_opacity);
            item.range = {value, value};
            block.append(item);
        }
        scheme.addOutsideRangeLegendItems(block, effective.first, effective.second);
        for (auto &item : block)
            if (item.classKey.isEmpty()) { // the outside rows
                item.sublayerId = m_id;
                item.symbol.opacity = m_opacity;
                item.label = title + QLatin1Char(' ') + item.label;
            }
        // The samples and the outside rows are one continuous ramp: the map
        // legend can draw them as a color bar.
        if (effective.second > effective.first)
            tagLegendRamp(block, 0, int(block.size()),
                          scheme.rampSpec(effective.first, effective.second));
        return block;
    }

    // No span pushed yet (a bare sublayer, or before the layer's first refresh):
    // one summary swatch plus the outside-range rows.
    QList<LegendSymbolItem> out{swatch(m_id, {}, title, st->fillColor(), m_opacity)};
    const double nan = std::numeric_limits<double>::quiet_NaN();
    scheme.addOutsideRangeLegendItems(out, scheme.useCustomRange() ? scheme.rangeMin() : nan,
                                      scheme.useCustomRange() ? scheme.rangeMax() : nan);
    for (auto &row : out) {
        row.sublayerId = m_id;
        row.symbol.opacity = m_opacity;
    }
    return out;
}

QSGNode *MeshFillSublayer::buildOrUpdateNode(QSGNode *existing, const SublayerContext &ctx)
{
    Q_UNUSED(ctx);
    // The SWMM2DMeshQSGRenderer paints the terrain fill in its own pass
    // (Pass 1) from the style bag; this sublayer owns the style, not the
    // geometry. Return the caller's node unchanged.
    return existing;
}

} // namespace OpenSWMM::Render
