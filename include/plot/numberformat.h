/**
 * @file      numberformat.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Single source of truth for how chart plots render numeric values.
 *
 * A `NumberFormat` pairs a mode (decimal places vs. significant figures)
 * with a count and turns it into either a printf format string (for
 * `QValueAxis::setLabelFormat`) or a formatted `QString` (for axis ticks
 * drawn by hand, point labels, tooltips, cursor readouts, and stats
 * panels). Every plot sources its format from here so the choice of
 * `'f'`/`'g'` and `%.Nf`/`%.Ng` lives in exactly one place.
 *
 * Significant figures are realized via printf `g`, which is the only
 * sig-fig mechanism Qt's axis label format supports.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_PLOT_NUMBERFORMAT_H
#define OPENSWMMVIS_PLOT_NUMBERFORMAT_H

#include <QList>
#include <QString>
#include <QStringList>

namespace openswmmvis::plot
{

/*! \brief Interpretation of `NumberFormat::count`.
 *
 *  Values are persisted (QSettings / project files): append, never renumber.
 *  Scientific maps 1:1 onto printf 'e'. Engineering and Thousands have no
 *  printf equivalent, so on a `QValueAxis` (printf-only labels) they degrade
 *  to 'e' / 'f' respectively via `printfSpec()`; hand-drawn ticks, tooltips
 *  and stats use `format()` and render them exactly. */
enum class NumberFormatMode {
    Decimals = 0,           ///< Fixed-point: `count` digits after the point ('f').
    SignificantFigures = 1, ///< General: `count` significant figures ('g').
    Scientific = 2,         ///< 1.23e+04: `count` mantissa decimals ('e').
    Engineering = 3,        ///< 12.3e+03: exponent a multiple of 3, `count` mantissa decimals.
    Thousands = 4,          ///< 12,345.68: locale group separators, `count` decimals.
    General = 5,            ///< printf "%g"; `count` is not used.
    Custom = 6              ///< `custom` printf spec; "%g" when it is not valid.
};

/*! \brief The printf spec General renders and Custom starts from. */
inline const QString kDefaultFormatSpec = QStringLiteral("%g");

/*! \brief The printf specs a format editor offers (it also takes typed input).
 * @return kDefaultFormatSpec first, then fixed, scientific and %g variants; every entry passes
 *         NumberFormat::hasValidCustom().
 */
[[nodiscard]] QStringList standardFormatSpecs();

/*! \brief A mode + count describing how to render a double. */
struct NumberFormat {
    NumberFormatMode mode = NumberFormatMode::Decimals;
    int count = 2; ///< Decimals (>=0) or sig figs (>=1).

    /*! \brief User-supplied printf spec (for example "%.2f", "%.1f m"), read only in
     *  Custom mode and only when it holds a single valid floating-point conversion (see
     *  `hasValidCustom()`); otherwise Custom renders "%g". Kept while another mode is
     *  chosen. Empty by default. */
    QString custom;

    /*! \brief Effective, clamped digit count for the current mode.
     * @return At least one for SignificantFigures, otherwise at least zero; there is no upper precision limit. Does not modify count or inspect custom.
     */
    int effectiveCount() const noexcept;

    /*! \brief printf conversion the mode maps onto: 'f' (Decimals,
     *  Thousands), 'g' (SignificantFigures, General, Custom), 'e' (Scientific, Engineering).
     * @return Lowercase printf conversion; an unknown mode falls back to f. Does not inspect custom.
     */
    char fmtChar() const noexcept;

    /*! \brief True when `custom` is a single, safe floating-point printf
     *  conversion (specifier in eEfFgGaA, no '*' width/precision, no other
     *  conversions). Only then is `custom` honored.
     * @return False for empty text, multiple conversions, nonfloating conversions, dynamic width/precision or length modifiers; literal text and escaped percent signs are allowed. This validates syntax without limiting numeric widths.
     */
    bool hasValidCustom() const;

    /*! \brief printf spec for `QValueAxis::setLabelFormat`: "%g" for General, `custom` for
     *  Custom (when valid, else "%g"), otherwise for example "%.2f" / "%.3g".
     * @return The spec; digit modes use effectiveCount() precision. No locale or unit conversion occurs.
     */
    QString printfSpec() const;

    /*! \brief Format \a v for hand-drawn ticks, labels, tooltips, stats.
     * @param[in] v Value in the caller's display units; no physical conversion or finite-value filtering occurs.
     * @return Formatted value. Thousands uses the current default QLocale; Engineering uses a signed exponent divisible by three and renormalizes rounding carries; General and Custom go through printf.
     */
    QString format(double v) const;
};

/*! \brief The format a saved combined-preset index stood for.
 *
 *  Before 2026-12-05 every plot offered one preset list per axis and saved its index (2D
 *  section display options). Files saved then still carry it: 0 integer, 1–5 decimals 1/2/3/4/6,
 *  6–8 significant figures 3/4/6, 9–11 scientific 2/3/4, 12–13 engineering 2/3, 14–16 thousands
 *  0/1/2.
 * @param[in] preset Saved index; values outside [0,17) give two decimals.
 * @return Independent NumberFormat with an empty custom spec.
 */
[[nodiscard]] NumberFormat numberFormatForLegacyPreset(int preset);

/*! \brief printf spec for a value axis that draws \a ticks.
 *
 *  General prints one decimal count for the whole axis. When every tick needs at most four
 *  significant digits it is the fewest decimals at which each prints exactly (0 | 0.25 | 0.5 reads
 *  0.00 | 0.25 | 0.50); otherwise the fewest at which each gap between neighboring labels reads
 *  within 5% of the tick step, so ticks 4.905988 / 3.679491 print 4.91 / 3.68 instead of 4.90599 /
 *  3.67949. Every other mode returns `format.printfSpec()`.
 * @param[in] format Axis number format.
 * @param[in] ticks Tick values in drawing order; fewer than two, or a zero or nonfinite first
 *            step, give `format.printfSpec()`.
 * @return printf spec for `QValueAxis::setLabelFormat`.
 */
[[nodiscard]] QString axisLabelSpec(const NumberFormat &format, const QList<double> &ticks);

/*! \brief Labels for hand-drawn \a ticks, as a chart axis in \a format labels them.
 * @param[in] format Axis number format.
 * @param[in] ticks Tick values in drawing order.
 * @return One label per tick: General through axisLabelSpec() (one decimal count for the axis),
 *         every other mode through NumberFormat::format().
 */
[[nodiscard]] QStringList axisTickLabels(const NumberFormat &format, const QList<double> &ticks);

/*! \brief A round tick step for an axis spanning \a span: the smallest 1, 2, 2.5 or 5 x 10^n that
 *  splits it into at most \a maxIntervals steps.
 * @param[in] span Axis max - min; zero, negative or nonfinite gives 0.
 * @param[in] maxIntervals Most steps across the span, at least 1.
 * @return The step, or 0 for an empty span.
 */
[[nodiscard]] double roundTickStep(double span, int maxIntervals = 6);

/*! \brief A round tick step for an axis in hours spanning \a span: below an hour as
 *  roundTickStep(), from 1 to 24 h the smallest of 1, 2, 3, 6, 12 or 24 h, beyond that whole days
 *  of 1, 2 or 5 x 10^n; each the smallest that splits the span into at most \a maxIntervals steps.
 * @param[in] span Axis max - min in hours; zero, negative or nonfinite gives 0.
 * @param[in] maxIntervals Most steps across the span, at least 1.
 * @return The step in hours, or 0 for an empty span.
 */
[[nodiscard]] double roundHourStep(double span, int maxIntervals = 6);

/*! \brief Round tick values in [\a lo, \a hi]: the multiples of roundTickStep(hi - lo).
 * @param[in] lo Low end of the axis.
 * @param[in] hi High end of the axis.
 * @param[in] maxIntervals Most steps across the span, at least 1.
 * @return Ascending ticks, without float noise (0.3, not 0.30000000000000004); empty when the
 *         range is empty or not finite.
 */
[[nodiscard]] QList<double> roundTicks(double lo, double hi, int maxIntervals = 6);

} // namespace openswmmvis::plot

#endif // OPENSWMMVIS_PLOT_NUMBERFORMAT_H
