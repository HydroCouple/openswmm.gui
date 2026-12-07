/**
 * @file      numberformat.cpp
 * @brief     A `NumberFormat` pairs a mode (decimal places versus significant figures) with a count
 *            and turns it into either a printf format string (for `QValueAxis::setLabelFormat`) or
 *            a formatted `QString` (for axis ticks drawn by hand, point labels, tooltips, cursor
 *            readouts, and stats panels).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "plot/numberformat.h"

#include <QLocale>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <iterator>

namespace openswmmvis::plot
{

int NumberFormat::effectiveCount() const noexcept
{
    // printf 'g' treats precision 0 as 1, so floor sig figs at 1 to keep
    // the printf spec and QString::number in agreement; decimals floor at 0.
    return mode == NumberFormatMode::SignificantFigures ? std::max(1, count) : std::max(0, count);
}

char NumberFormat::fmtChar() const noexcept
{
    switch (mode) {
    case NumberFormatMode::SignificantFigures:
    case NumberFormatMode::General:
    case NumberFormatMode::Custom:
        return 'g';
    case NumberFormatMode::Scientific:
    case NumberFormatMode::Engineering:
        return 'e';
    case NumberFormatMode::Decimals:
    case NumberFormatMode::Thousands:
    default:
        return 'f';
    }
}

namespace
{

// 12.3e+03 style: exponent snapped down to a multiple of 3, mantissa in
// [1, 1000) with `decimals` places, exponent always signed and 2+ digits
// like printf 'e' so the two scientific styles read alike.
/**
 * @brief Render engineering notation with a signed exponent divisible by three.
 * @param[in] v Numeric value; zero uses exponent +00 and nonfinite values use QString's standard spelling.
 * @param[in] decimals Nonnegative mantissa precision supplied by effectiveCount().
 * @return Fixed-precision mantissa/exponent text, carrying rounded magnitudes near 1000 into the next exponent.
 */
QString formatEngineering(double v, int decimals)
{
    if (!std::isfinite(v))
        return QString::number(v);
    if (v == 0.0)
        return QStringLiteral("%1e+00").arg(QString::number(0.0, 'f', decimals));
    int e3 = static_cast<int>(std::floor(std::log10(std::fabs(v)) / 3.0)) * 3;
    double mant = v / std::pow(10.0, e3);
    // Rounding at `decimals` can carry the mantissa to 1000 — renormalize.
    const double lim = 1000.0 - 0.5 * std::pow(10.0, -decimals);
    if (std::fabs(mant) >= lim) {
        mant /= 1000.0;
        e3 += 3;
    }
    const QString exp = QStringLiteral("%1%2")
                            .arg(e3 < 0 ? QLatin1Char('-') : QLatin1Char('+'))
                            .arg(std::abs(e3), 2, 10, QLatin1Char('0'));
    return QString::number(mant, 'f', decimals) + QLatin1Char('e') + exp;
}

} // namespace

bool NumberFormat::hasValidCustom() const
{
    if (custom.isEmpty())
        return false;
    // Exactly one floating-point conversion (optionally surrounded by literal
    // text and escaped "%%"). Reject '*' width/precision and any non-float
    // specifier so QString::asprintf(custom, double) is type-safe.
    static const QRegularExpression re(
        QStringLiteral("\\A(?:[^%]|%%)*%[-+ #0]*[0-9]*(?:\\.[0-9]+)?[eEfFgGaA](?:[^%]|%%)*\\z"));
    return re.match(custom).hasMatch();
}

QStringList standardFormatSpecs()
{
    return {kDefaultFormatSpec,     QStringLiteral("%.0f"), QStringLiteral("%.1f"),
            QStringLiteral("%.2f"), QStringLiteral("%.3f"), QStringLiteral("%.4f"),
            QStringLiteral("%.2e"), QStringLiteral("%.3e"), QStringLiteral("%.3g"),
            QStringLiteral("%.6g")};
}

QString NumberFormat::printfSpec() const
{
    if (mode == NumberFormatMode::Custom && hasValidCustom())
        return custom;
    if (mode == NumberFormatMode::General || mode == NumberFormatMode::Custom)
        return kDefaultFormatSpec;
    return QStringLiteral("%.") + QString::number(effectiveCount()) + QChar::fromLatin1(fmtChar());
}

QString NumberFormat::format(double v) const
{
    if (mode == NumberFormatMode::General || mode == NumberFormatMode::Custom)
        return QString::asprintf(printfSpec().toUtf8().constData(), v);
    switch (mode) {
    case NumberFormatMode::Engineering:
        return formatEngineering(v, effectiveCount());
    case NumberFormatMode::Thousands:
        if (!std::isfinite(v))
            return QString::number(v);
        return QLocale().toString(v, 'f', effectiveCount()); // grouped
    default:
        return QString::number(v, fmtChar(), effectiveCount());
    }
}

QString axisLabelSpec(const NumberFormat &format, const QList<double> &ticks)
{
    if (format.mode != NumberFormatMode::General || ticks.size() < 2)
        return format.printfSpec();
    const double step = std::fabs(ticks.at(1) - ticks.at(0));
    if (!std::isfinite(step) || step <= 0.0)
        return format.printfSpec();
    // Tolerance relative to the step absorbs the float noise of min + i * step.
    const double noise = 1e-9 * step;
    const bool round = std::all_of(ticks.cbegin(), ticks.cend(), [noise](double t) {
        return std::isfinite(t) && std::fabs(QString::number(t, 'g', 4).toDouble() - t) <= noise;
    });
    if (round) {
        // One decimal count for the axis: the fewest at which every tick prints exactly, so
        // 0 | 0.25 | 0.5 reads 0.00 | 0.25 | 0.50 (owner, 2026-12-06).
        for (int decimals = 0; decimals <= 10; ++decimals) {
            const double scale = std::pow(10.0, decimals);
            if (std::all_of(ticks.cbegin(), ticks.cend(), [scale, noise](double t) {
                    return std::fabs(std::round(t * scale) / scale - t) <= noise;
                }))
                return QStringLiteral("%.") + QString::number(decimals) + QLatin1Char('f');
        }
        return kDefaultFormatSpec;
    }
    // Rounding to d decimals moves each label by at most half a unit in the last place, so a gap
    // between neighbors by at most 10^-d; keep that within 5% of the step.
    const int decimals =
        std::clamp(static_cast<int>(std::ceil(-std::log10(0.05 * step) - 1e-9)), 0, 10);
    return QStringLiteral("%.") + QString::number(decimals) + QLatin1Char('f');
}

QStringList axisTickLabels(const NumberFormat &format, const QList<double> &ticks)
{
    QStringList labels;
    if (format.mode == NumberFormatMode::General) {
        const QByteArray spec = axisLabelSpec(format, ticks).toLatin1();
        for (double t : ticks)
            labels << QString::asprintf(spec.constData(), t);
        return labels;
    }
    for (double t : ticks)
        labels << format.format(t);
    return labels;
}

namespace
{
/// The smallest m x 10^n (m from \a multipliers, ascending, ending at 10) at least \a least.
double roundStepAtLeast(double least, std::initializer_list<double> multipliers)
{
    const double magnitude = std::pow(10.0, std::floor(std::log10(least)));
    for (double m : multipliers)
        if (m * magnitude >= least * (1.0 - 1e-12))
            return m * magnitude;
    return 10.0 * magnitude;
}
} // namespace

double roundTickStep(double span, int maxIntervals)
{
    if (!std::isfinite(span) || span <= 0.0)
        return 0.0;
    return roundStepAtLeast(span / std::max(1, maxIntervals), {1.0, 2.0, 2.5, 5.0, 10.0});
}

double roundHourStep(double span, int maxIntervals)
{
    if (!std::isfinite(span) || span <= 0.0)
        return 0.0;
    const double least = span / std::max(1, maxIntervals);
    if (least <= 1.0)
        return roundTickStep(span, maxIntervals);
    for (double hours : {1.0, 2.0, 3.0, 6.0, 12.0, 24.0})
        if (hours >= least * (1.0 - 1e-12))
            return hours;
    return 24.0 * roundStepAtLeast(least / 24.0, {1.0, 2.0, 5.0, 10.0});
}

QList<double> roundTicks(double lo, double hi, int maxIntervals)
{
    QList<double> ticks;
    const double step = roundTickStep(hi - lo, maxIntervals);
    if (!(step > 0.0) || !std::isfinite(lo))
        return ticks;
    for (double k = std::ceil(lo / step - 1e-9); k * step <= hi + 1e-9 * step; k += 1.0) {
        // Print-and-parse drops the float noise of k * step.
        ticks.append(QString::number(k * step, 'g', 15).toDouble());
    }
    return ticks;
}

NumberFormat numberFormatForLegacyPreset(int preset)
{
    struct Legacy {
        NumberFormatMode mode;
        int count;
    };
    // Index == the saved preset value.
    static constexpr Legacy kLegacy[] = {
        {NumberFormatMode::Decimals, 0},           {NumberFormatMode::Decimals, 1},
        {NumberFormatMode::Decimals, 2},           {NumberFormatMode::Decimals, 3},
        {NumberFormatMode::Decimals, 4},           {NumberFormatMode::Decimals, 6},
        {NumberFormatMode::SignificantFigures, 3}, {NumberFormatMode::SignificantFigures, 4},
        {NumberFormatMode::SignificantFigures, 6}, {NumberFormatMode::Scientific, 2},
        {NumberFormatMode::Scientific, 3},         {NumberFormatMode::Scientific, 4},
        {NumberFormatMode::Engineering, 2},        {NumberFormatMode::Engineering, 3},
        {NumberFormatMode::Thousands, 0},          {NumberFormatMode::Thousands, 1},
        {NumberFormatMode::Thousands, 2},
    };
    if (preset < 0 || preset >= static_cast<int>(std::size(kLegacy)))
        return {NumberFormatMode::Decimals, 2};
    return {kLegacy[preset].mode, kLegacy[preset].count};
}

} // namespace openswmmvis::plot
