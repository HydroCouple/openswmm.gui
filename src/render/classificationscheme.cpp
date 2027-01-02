/**
 * @file      classificationscheme.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Slice US.1 — shared classification value type.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "render/classificationscheme.h"

#include "render/symbolstyle.h"

#include <QJsonObject>
#include <QCoreApplication>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

namespace OpenSWMM::Render
{

namespace
{

// Process-global revision source. Starts at 1 so a freshly stamped scheme
// never collides with the default-constructed revision of 0.
std::atomic<quint64> g_revisionCounter{1};

/** @brief Check an entire manual boundary list without repairing its contents.
 * @param breaks Data-unit boundaries in their supplied order; an empty list is legal.
 * @return True only when every entry is finite and strictly greater than its predecessor. */
bool validManualBreaks(const QVector<double> &breaks)
{
    for (qsizetype i = 0; i < breaks.size(); ++i)
        if (!std::isfinite(breaks[i]) || (i > 0 && !(breaks[i] > breaks[i - 1])))
            return false;
    return true;
}

/** @brief Encode the class-mode JSON token.
 * @param m Mode to encode; any value other than Continuous selects classified.
 * @return Lowercase continuous or classified token. */
QString modeToString(ClassificationScheme::ClassMode m)
{
    return m == ClassificationScheme::ClassMode::Continuous ? QStringLiteral("continuous")
                                                            : QStringLiteral("classified");
}

/** @brief Decode a case-sensitive class-mode token without trimming.
 * @param s JSON text to inspect; only exact continuous selects Continuous.
 * @return Continuous for the recognized token, otherwise Classified. */
ClassificationScheme::ClassMode modeFromString(const QString &s)
{
    return s == QLatin1String("continuous") ? ClassificationScheme::ClassMode::Continuous
                                            : ClassificationScheme::ClassMode::Classified;
}

} // namespace

ClassificationScheme::ClassificationScheme() = default;

void ClassificationScheme::bump()
{
    m_revision = g_revisionCounter.fetch_add(1, std::memory_order_relaxed);
}

void ClassificationScheme::setMode(ClassMode m)
{
    if (m_mode == m)
        return;
    m_mode = m;
    bump();
}

void ClassificationScheme::setBinner(const IntervalBinner &b)
{
    if (m_binner.method() == b.method() && m_binner.binCount() == b.binCount() &&
        m_binner.manualBreaks() == b.manualBreaks())
        return;
    m_binner = b;
    bump();
}

void ClassificationScheme::setMethod(BinMethod m)
{
    if (m_binner.method() == m)
        return;
    m_binner.setMethod(m);
    bump();
}

void ClassificationScheme::setClassCount(int n)
{
    if (n < 1)
        n = 1;
    if (m_binner.binCount() == n)
        return;
    m_binner.setBinCount(n);
    bump();
}

void ClassificationScheme::setManualBreaks(QVector<double> breaks)
{
    // A replacement is atomic. Interactive callers report the rejected draft;
    // the value type never sorts or drops entries to make invalid input fit.
    if (!validManualBreaks(breaks))
        return;
    if (m_binner.manualBreaks() == breaks)
        return;
    m_binner.setManualBreaks(std::move(breaks));
    bump();
}

void ClassificationScheme::setRampName(const QString &name)
{
    // Same label = no-op, deliberately KEEPING any embedded custom payload
    // (redundant setRampName("Custom 1") calls must not degrade to the
    // builtin-lookup grayscale fallback). A different name means the user
    // picked another ramp, so the stale custom payload is dropped.
    if (m_rampName == name)
        return;
    m_rampName = name;
    m_hasCustomRamp = false;
    m_customRamp = RasterColorRamp();
    bump();
}

void ClassificationScheme::setCustomRamp(const RasterColorRamp &ramp, const QString &name)
{
    if (m_hasCustomRamp && m_rampName == name && m_customRamp.stops == ramp.stops &&
        m_customRamp.interp == ramp.interp && m_customRamp.clampMin == ramp.clampMin &&
        m_customRamp.clampMax == ramp.clampMax)
        return;
    m_customRamp = ramp;
    m_hasCustomRamp = true;
    m_rampName = name;
    bump();
}

void ClassificationScheme::clearCustomRamp()
{
    if (!m_hasCustomRamp)
        return;
    m_hasCustomRamp = false;
    m_customRamp = RasterColorRamp();
    bump();
}

void ClassificationScheme::setInvertRamp(bool on)
{
    if (m_invertRamp == on)
        return;
    m_invertRamp = on;
    bump();
}

void ClassificationScheme::setLogScale(bool on)
{
    if (m_logScale == on)
        return;
    m_logScale = on;
    bump();
}

void ClassificationScheme::setBelowColor(const QColor &c)
{
    if (m_belowColor == c)
        return;
    m_belowColor = c;
    bump();
}

void ClassificationScheme::setAboveColor(const QColor &c)
{
    if (m_aboveColor == c)
        return;
    m_aboveColor = c;
    bump();
}

double ClassificationScheme::logFloor(double lo, double hi)
{
    if (lo > 0.0)
        return lo;
    return hi > 0.0 ? hi / 1000.0 : std::numeric_limits<double>::quiet_NaN();
}

double ClassificationScheme::rampPosition(double value, double lo, double hi) const
{
    if (m_logScale) {
        const double floor = logFloor(lo, hi);
        if (std::isfinite(floor) && hi > floor) {
            if (!(value > 0.0))
                return -1.0; // at or below zero: below a log scale
            return std::log(value / floor) / std::log(hi / floor);
        }
    }
    return hi > lo ? (value - lo) / (hi - lo) : 0.0;
}

QColor ClassificationScheme::colorForClassified(double value, const QVector<double> &edges) const
{
    if (!std::isfinite(value))
        return QColor(Qt::transparent);
    const int n = edges.size() >= 2 ? int(edges.size()) - 1 : 1;
    if (edges.size() >= 2) {
        if (value < edges.front())
            return m_belowColor.isValid() ? m_belowColor : QColor(Qt::transparent);
        if (value > edges.back() && m_aboveColor.isValid())
            return m_aboveColor;
    }
    return colorForClass(classIndexFor(value, edges), n);
}

void ClassificationScheme::setLowColor(const QColor &c)
{
    if (m_lowColor == c)
        return;
    m_lowColor = c;
    bump();
}

void ClassificationScheme::setHighColor(const QColor &c)
{
    if (m_highColor == c)
        return;
    m_highColor = c;
    bump();
}

RasterColorRamp ClassificationScheme::resolvedRamp() const
{
    if (m_hasCustomRamp && !m_customRamp.stops.isEmpty())
        return m_customRamp;
    if (!m_rampName.isEmpty())
        return RasterColorRamp::builtin(m_rampName);
    RasterColorRamp ramp;
    ramp.minValue = 0.0;
    ramp.maxValue = 1.0;
    ramp.stops = {{0.0, m_lowColor}, {1.0, m_highColor}};
    return ramp;
}

void ClassificationScheme::setUseCustomRange(bool on)
{
    if (m_useCustomRange == on)
        return;
    m_useCustomRange = on;
    bump();
}

void ClassificationScheme::setRangeMin(double v)
{
    if (m_rangeMin == v)
        return;
    m_rangeMin = v;
    bump();
}

void ClassificationScheme::setRangeMax(double v)
{
    if (m_rangeMax == v)
        return;
    m_rangeMax = v;
    bump();
}

void ClassificationScheme::setRangeMode(RangeMode m)
{
    if (m_rangeMode == m)
        return;
    m_rangeMode = m;
    bump();
}

void ClassificationScheme::setLabelFormat(LabelFormat f)
{
    const auto mode = NumberLabelFormat::Mode(int(f));
    if (m_numbers.mode == mode)
        return;
    m_numbers.mode = mode;
    bump();
}

void ClassificationScheme::setLabelPrecision(int digits)
{
    const int d = std::clamp(digits, 0, 12);
    if (m_numbers.precision == d)
        return;
    m_numbers.precision = d;
    bump();
}

void ClassificationScheme::setNumberFormat(const NumberLabelFormat &f)
{
    NumberLabelFormat clamped = f;
    clamped.precision = std::clamp(f.precision, 0, 12);
    if (m_numbers == clamped)
        return;
    m_numbers = clamped;
    bump();
}

QString ClassificationScheme::formatValue(double v) const
{
    if (m_numbers.mode == NumberLabelFormat::Mode::Decimals)
        return QString::number(v, 'f', m_numbers.precision);
    // Significant figures: 'g' needs precision >= 1.
    return QString::number(v, 'g', std::max(1, m_numbers.precision));
}

QPair<double, double> ClassificationScheme::effectiveRange(double dataMin, double dataMax) const
{
    if (m_useCustomRange)
        return {m_rangeMin, m_rangeMax};
    return {dataMin, dataMax};
}

QString ClassificationScheme::validationError(double dataMin, double dataMax) const
{
    const auto [lo, hi] = effectiveRange(dataMin, dataMax);
    const auto text = [](const char *message) {
        return QCoreApplication::translate("ClassificationScheme", message);
    };
    if (!std::isfinite(lo) || !std::isfinite(hi))
        return text("Classification bounds must be finite numbers.");
    if (hi < lo || (m_useCustomRange && hi == lo))
        return text("The maximum classification bound must be greater than the minimum.");
    if (m_mode == ClassMode::Classified && m_binner.method() == BinMethod::Logarithmic && lo <= 0.0)
        return text("Logarithmic classification requires a strictly positive range.");
    if (m_binner.method() == BinMethod::Manual && !validManualBreaks(m_binner.manualBreaks()))
        return text("Class breaks must be finite and strictly increasing.");
    return {};
}

QColor ClassificationScheme::colorOverride(int classIndex) const
{
    return m_colorOverrides.value(classIndex, QColor());
}

void ClassificationScheme::setColorOverride(int classIndex, const QColor &c)
{
    if (!c.isValid()) {
        clearColorOverride(classIndex);
        return;
    }
    if (m_colorOverrides.value(classIndex) == c)
        return;
    m_colorOverrides.insert(classIndex, c);
    bump();
}

void ClassificationScheme::clearColorOverride(int classIndex)
{
    if (m_colorOverrides.remove(classIndex) > 0)
        bump();
}

QString ClassificationScheme::labelOverride(int classIndex) const
{
    return m_labelOverrides.value(classIndex);
}

void ClassificationScheme::setLabelOverride(int classIndex, const QString &label)
{
    if (label.isEmpty()) {
        clearLabelOverride(classIndex);
        return;
    }
    if (m_labelOverrides.value(classIndex) == label)
        return;
    m_labelOverrides.insert(classIndex, label);
    bump();
}

void ClassificationScheme::clearLabelOverride(int classIndex)
{
    if (m_labelOverrides.remove(classIndex) > 0)
        bump();
}

void ClassificationScheme::clearOverrides()
{
    if (m_colorOverrides.isEmpty() && m_labelOverrides.isEmpty())
        return;
    m_colorOverrides.clear();
    m_labelOverrides.clear();
    bump();
}

QVector<double> ClassificationScheme::levelEdges(double dataMin, double dataMax,
                                                 const QVector<double> &samples) const
{
    if (!validationError(dataMin, dataMax).isEmpty())
        return {};
    const auto [lo, hi] = effectiveRange(dataMin, dataMax);
    if (!(hi > lo))
        return {};

    const int n = m_binner.binCount();
    QVector<double> edges;

    auto equallySpaced = [&]() {
        // Under logScale(): equal ratios from the log floor (geometric edges).
        if (m_logScale) {
            const double floor = logFloor(lo, hi);
            if (std::isfinite(floor) && hi > floor) {
                QVector<double> out;
                out.reserve(n + 1);
                for (int i = 0; i <= n; ++i)
                    out.append(floor * std::pow(hi / floor, double(i) / double(n)));
                out.front() = floor;
                out.back() = hi;
                return out;
            }
        }
        // Mirrors Contour::evenlySpacedLevelsInclusive so default-styled
        // output is bit-identical to the pre-scheme renderers.
        QVector<double> out;
        out.reserve(n + 1);
        const double step = (hi - lo) / double(n);
        for (int i = 0; i <= n; ++i)
            out.append(lo + step * double(i));
        out.back() = hi; // guard against floating-point drift
        return out;
    };

    switch (m_binner.method()) {
    case BinMethod::EqualInterval:
        return equallySpaced();

    case BinMethod::Manual: {
        edges.append(lo);
        for (double b : m_binner.manualBreaks())
            if (b > lo && b < hi && (edges.size() < 2 || b != edges.last()))
                edges.append(b);
        edges.append(hi);
        return edges;
    }

    case BinMethod::Logarithmic:
    case BinMethod::Exponential:
    case BinMethod::Quantile:
    case BinMethod::NaturalBreaks:
    case BinMethod::StdDev: {
        // Range-only methods (Log/Exp) get the range endpoints as their
        // sample set; data-driven methods classify the in-range finite
        // samples and degrade to the endpoints when none are available.
        QVector<double> classifyOn;
        if (m_binner.method() == BinMethod::Quantile ||
            m_binner.method() == BinMethod::NaturalBreaks ||
            m_binner.method() == BinMethod::StdDev) {
            classifyOn.reserve(samples.size());
            for (double v : samples)
                if (std::isfinite(v) && v >= lo && v <= hi)
                    classifyOn.append(v);
        }
        if (classifyOn.isEmpty())
            classifyOn = {lo, hi};

        QVector<double> breaks = m_binner.computeBreaks(classifyOn);
        if (breaks.isEmpty())
            return equallySpaced();
        for (double &b : breaks)
            b = std::clamp(b, lo, hi);
        std::sort(breaks.begin(), breaks.end());

        edges.reserve(breaks.size() + 2);
        edges.append(lo);
        for (double b : breaks)
            edges.append(b);
        edges.append(hi);
        return edges;
    }
    }
    return equallySpaced();
}

QVector<double> ClassificationScheme::interiorLevels(double dataMin, double dataMax,
                                                     const QVector<double> &samples) const
{
    QVector<double> edges = levelEdges(dataMin, dataMax, samples);
    if (edges.size() <= 2)
        return {};
    edges.removeFirst();
    edges.removeLast();
    return edges;
}

int ClassificationScheme::classIndexFor(double value, const QVector<double> &edges)
{
    if (!std::isfinite(value))
        return -1;
    if (edges.size() < 2)
        return 0; // Constant fields still have one color.
    if (value < edges.front())
        return -1;
    // Interior edges are edges[1..size-2]; the class index is the count of
    // interior edges <= value, clamped to the last class.
    const auto it = std::upper_bound(edges.cbegin() + 1, edges.cend() - 1, value);
    const int idx = int(std::distance(edges.cbegin() + 1, it));
    return std::clamp(idx, 0, int(edges.size()) - 2);
}

QColor ClassificationScheme::colorAtF(double f) const
{
    f = std::clamp(f, 0.0, 1.0);
    const double t = m_invertRamp ? 1.0 - f : f;
    return resolvedRamp().colorAt(t);
}

QColor ClassificationScheme::colorForClass(int classIndex) const
{
    return colorForClass(classIndex, m_binner.binCount());
}

QColor ClassificationScheme::colorForClass(int classIndex, int count) const
{
    if (classIndex < 0)
        return QColor(Qt::transparent);
    const QColor override_ = m_colorOverrides.value(classIndex, QColor());
    if (override_.isValid())
        return override_;
    const int n = std::max(1, count);
    const double f = (double(std::clamp(classIndex, 0, n - 1)) + 0.5) / double(n);
    return colorAtF(f);
}

QColor ClassificationScheme::colorForValue(double value, double dataMin, double dataMax) const
{
    const auto [lo, hi] = effectiveRange(dataMin, dataMax);
    if (!std::isfinite(value))
        return QColor(Qt::transparent);
    const double f = rampPosition(value, lo, hi);
    if (value < lo || f < 0.0)
        return m_belowColor.isValid() ? m_belowColor : QColor(Qt::transparent);
    if (value > hi && m_aboveColor.isValid())
        return m_aboveColor;
    if (!(hi > lo))
        return colorAtF(0.0);
    return colorAtF(f);
}

QList<LegendSymbolItem> ClassificationScheme::legendItems(double dataMin, double dataMax,
                                                          const QVector<double> &samples) const
{
    QList<LegendSymbolItem> out;
    const QVector<double> edges = levelEdges(dataMin, dataMax, samples);
    const int n = edges.size() >= 2 ? int(edges.size()) - 1 : m_binner.binCount();

    for (int i = 0; i < n; ++i) {
        LegendSymbolItem item;
        // Separate the numeric class range (item.range / item.label, formatted
        // per labelFormat()/labelPrecision()) from any user-supplied label
        // override (item.userLabel). The legend/editor render the range and
        // the override label as distinct fields.
        if (edges.size() >= 2) {
            item.label = m_numbers.formatRange(edges[i], edges[i + 1]);
        } else {
            item.label = QStringLiteral("Class %1").arg(i + 1);
        }
        const QString override_ = m_labelOverrides.value(i);
        if (!override_.isEmpty())
            item.userLabel = override_;
        if (edges.size() >= 2)
            item.range = {edges[i], edges[i + 1]};
        item.classKey = QString::number(i);
        item.sortIndex = i;

        SymbolLayer fill;
        fill.kind = SymbolLayerKind::SimpleFill;
        SymbolProps::writeColor(fill.props, QStringLiteral("color"), colorForClass(i, n));
        item.symbol.layers.append(fill);
        out.append(item);
    }
    const double nan = std::numeric_limits<double>::quiet_NaN();
    addOutsideRangeLegendItems(out, edges.size() >= 2 ? edges.front() : nan,
                               edges.size() >= 2 ? edges.back() : nan);
    return out;
}

LegendRampSpec ClassificationScheme::rampSpec(double lo, double hi) const
{
    LegendRampSpec spec;
    if (!std::isfinite(lo) || !std::isfinite(hi) || !(hi > lo))
        return spec;
    spec.lo = lo;
    spec.hi = hi;
    constexpr int kStops = 33;
    for (int k = 0; k < kStops; ++k) {
        const double f = double(k) / (kStops - 1);
        // Inside the range, so the below/above colors never apply here.
        const double v = std::clamp(lo + (hi - lo) * f, lo, hi);
        spec.stops.append({f, colorForValue(v, lo, hi)});
    }
    spec.belowColor = m_belowColor;
    spec.aboveColor = m_aboveColor;
    // With a range from the data there is nothing above it.
    spec.openTop = m_useCustomRange && !m_aboveColor.isValid();
    spec.numbers = m_numbers;
    return spec;
}

void ClassificationScheme::addOutsideRangeLegendItems(QList<LegendSymbolItem> &rows, double lo,
                                                      double hi) const
{
    const auto row = [this](const QColor &color, const QString &label) {
        LegendSymbolItem item;
        item.label = label;
        SymbolLayer fill;
        fill.kind = SymbolLayerKind::SimpleFill;
        SymbolProps::writeColor(fill.props, QStringLiteral("color"), color);
        item.symbol.layers.append(fill);
        return item;
    };
    if (m_logScale)
        lo = logFloor(lo, hi);
    if (m_belowColor.isValid())
        rows.prepend(row(m_belowColor,
                         std::isfinite(lo)
                             ? m_numbers.formatBelow(lo)
                             : QCoreApplication::translate("ClassificationScheme", "Below range")));
    if (m_aboveColor.isValid())
        rows.append(row(m_aboveColor,
                        std::isfinite(hi)
                            ? m_numbers.formatAbove(hi)
                            : QCoreApplication::translate("ClassificationScheme", "Above range")));
}

QJsonObject ClassificationScheme::toJson() const
{
    QJsonObject obj;
    obj.insert(QStringLiteral("mode"), modeToString(m_mode));
    obj.insert(QStringLiteral("binner"), m_binner.toJson());
    obj.insert(QStringLiteral("rampName"), m_rampName);
    if (m_hasCustomRamp)
        obj.insert(QStringLiteral("customRamp"), m_customRamp.toJson());
    obj.insert(QStringLiteral("invertRamp"), m_invertRamp);
    // Written only when set, so files without them read and diff as before.
    if (m_logScale)
        obj.insert(QStringLiteral("logScale"), true);
    if (m_belowColor.isValid())
        obj.insert(QStringLiteral("belowColor"), m_belowColor.name(QColor::HexArgb));
    if (m_aboveColor.isValid())
        obj.insert(QStringLiteral("aboveColor"), m_aboveColor.name(QColor::HexArgb));
    obj.insert(QStringLiteral("lowColor"), m_lowColor.name(QColor::HexArgb));
    obj.insert(QStringLiteral("highColor"), m_highColor.name(QColor::HexArgb));
    obj.insert(QStringLiteral("useCustomRange"), m_useCustomRange);
    obj.insert(QStringLiteral("rangeMin"), m_rangeMin);
    obj.insert(QStringLiteral("rangeMax"), m_rangeMax);
    obj.insert(QStringLiteral("rangeMode"), rangeModeToString(m_rangeMode));
    obj.insert(QStringLiteral("labelFormat"), int(m_numbers.mode));
    obj.insert(QStringLiteral("labelPrecision"), m_numbers.precision);
    // The text options, only when set (older files and builds see the same object as before).
    {
        NumberLabelFormat numbersOnly;
        numbersOnly.mode = m_numbers.mode;
        numbersOnly.precision = m_numbers.precision;
        const QJsonObject text = m_numbers.toJson(numbersOnly);
        if (!text.isEmpty())
            obj.insert(QStringLiteral("labelText"), text);
    }

    if (!m_colorOverrides.isEmpty()) {
        QJsonObject co;
        for (auto it = m_colorOverrides.cbegin(); it != m_colorOverrides.cend(); ++it)
            co.insert(QString::number(it.key()), it.value().name(QColor::HexArgb));
        obj.insert(QStringLiteral("colorOverrides"), co);
    }
    if (!m_labelOverrides.isEmpty()) {
        QJsonObject lo;
        for (auto it = m_labelOverrides.cbegin(); it != m_labelOverrides.cend(); ++it)
            lo.insert(QString::number(it.key()), it.value());
        obj.insert(QStringLiteral("labelOverrides"), lo);
    }
    return obj;
}

ClassificationScheme ClassificationScheme::fromJson(const QJsonObject &j)
{
    ClassificationScheme s;
    s.m_mode = modeFromString(j.value(QStringLiteral("mode")).toString());
    s.m_binner = IntervalBinner::fromJson(j.value(QStringLiteral("binner")).toObject());
    s.m_rampName = j.value(QStringLiteral("rampName")).toString(s.m_rampName);
    if (j.contains(QStringLiteral("customRamp"))) {
        const RasterColorRamp cr =
            RasterColorRamp::fromJson(j.value(QStringLiteral("customRamp")).toObject());
        if (!cr.stops.isEmpty()) {
            s.m_customRamp = cr;
            s.m_hasCustomRamp = true;
        }
    }
    s.m_invertRamp = j.value(QStringLiteral("invertRamp")).toBool(s.m_invertRamp);

    auto readColor = [&](const char *key, QColor &slot) {
        const QString t = j.value(QString::fromLatin1(key)).toString();
        if (!t.isEmpty()) {
            const QColor c(t);
            if (c.isValid())
                slot = c;
        }
    };
    readColor("lowColor", s.m_lowColor);
    readColor("highColor", s.m_highColor);
    s.m_logScale = j.value(QStringLiteral("logScale")).toBool(false);
    readColor("belowColor", s.m_belowColor);
    readColor("aboveColor", s.m_aboveColor);

    s.m_useCustomRange = j.value(QStringLiteral("useCustomRange")).toBool(s.m_useCustomRange);
    s.m_rangeMin = j.value(QStringLiteral("rangeMin")).toDouble(s.m_rangeMin);
    s.m_rangeMax = j.value(QStringLiteral("rangeMax")).toDouble(s.m_rangeMax);
    s.m_rangeMode = rangeModeFromString(j.value(QStringLiteral("rangeMode")).toString());
    s.m_numbers.mode = (j.value(QStringLiteral("labelFormat")).toInt(int(s.m_numbers.mode)) ==
                        int(LabelFormat::Decimals))
                           ? NumberLabelFormat::Mode::Decimals
                           : NumberLabelFormat::Mode::SignificantFigures;
    s.m_numbers.precision =
        std::clamp(j.value(QStringLiteral("labelPrecision")).toInt(s.m_numbers.precision), 0, 12);
    s.m_numbers =
        NumberLabelFormat::fromJson(j.value(QStringLiteral("labelText")).toObject(), s.m_numbers);

    const QJsonObject co = j.value(QStringLiteral("colorOverrides")).toObject();
    for (auto it = co.constBegin(); it != co.constEnd(); ++it) {
        bool ok = false;
        const int idx = it.key().toInt(&ok);
        const QColor c(it.value().toString());
        if (ok && idx >= 0 && c.isValid())
            s.m_colorOverrides.insert(idx, c);
    }
    const QJsonObject lo = j.value(QStringLiteral("labelOverrides")).toObject();
    for (auto it = lo.constBegin(); it != lo.constEnd(); ++it) {
        bool ok = false;
        const int idx = it.key().toInt(&ok);
        if (ok && idx >= 0 && !it.value().toString().isEmpty())
            s.m_labelOverrides.insert(idx, it.value().toString());
    }

    s.bump();
    return s;
}

bool ClassificationScheme::operator==(const ClassificationScheme &o) const
{
    return m_mode == o.m_mode && m_binner.method() == o.m_binner.method() &&
           m_binner.binCount() == o.m_binner.binCount() &&
           m_binner.manualBreaks() == o.m_binner.manualBreaks() && m_rampName == o.m_rampName &&
           m_hasCustomRamp == o.m_hasCustomRamp &&
           (!m_hasCustomRamp || (m_customRamp.stops == o.m_customRamp.stops &&
                                 m_customRamp.interp == o.m_customRamp.interp &&
                                 m_customRamp.clampMin == o.m_customRamp.clampMin &&
                                 m_customRamp.clampMax == o.m_customRamp.clampMax)) &&
           m_invertRamp == o.m_invertRamp && m_logScale == o.m_logScale &&
           m_belowColor == o.m_belowColor && m_aboveColor == o.m_aboveColor &&
           m_lowColor == o.m_lowColor && m_highColor == o.m_highColor &&
           m_useCustomRange == o.m_useCustomRange && m_rangeMin == o.m_rangeMin &&
           m_rangeMax == o.m_rangeMax && m_rangeMode == o.m_rangeMode && m_numbers == o.m_numbers &&
           m_colorOverrides == o.m_colorOverrides && m_labelOverrides == o.m_labelOverrides;
}

} // namespace OpenSWMM::Render
