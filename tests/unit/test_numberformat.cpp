/**
 * @file      test_numberformat.cpp
 * @brief     Unit tests for openswmmvis::plot::NumberFormat — the single source
 *         of truth for chart-plot numeric precision (decimals vs sig figs).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <gtest/gtest.h>

#include <limits>

#include "plot/numberformat.h"

#include <QLocale>

using openswmmvis::plot::axisLabelSpec;
using openswmmvis::plot::axisTickLabels;
using openswmmvis::plot::roundHourStep;
using openswmmvis::plot::roundTickStep;
using openswmmvis::plot::roundTicks;
using openswmmvis::plot::NumberFormat;
using openswmmvis::plot::NumberFormatMode;
using openswmmvis::plot::kDefaultFormatSpec;
using openswmmvis::plot::numberFormatForLegacyPreset;
using openswmmvis::plot::standardFormatSpecs;

namespace
{
/**
 *
 * @brief Build a decimal-mode numeric-format fixture.
 * @param n Requested raw decimal count, including invalid cases for later clamping.
 * @return Owned NumberFormat with Decimals mode and n count; no formatting/validation.
 *
 */
NumberFormat decimals(int n)
{
    return {NumberFormatMode::Decimals, n};
}
/**
 *
 * @brief Build a significant-figure numeric-format fixture.
 * @param n Requested raw significant count, including zero for later clamping checks.
 * @return Owned SignificantFigures format; helper does not clamp or render a value.
 *
 */
NumberFormat sigfigs(int n)
{
    return {NumberFormatMode::SignificantFigures, n};
}
}

/**
 *
 * @brief Verify decimal counts 0, 2 and 4 produce the exact fixed-point printf specs.
 *
 */
TEST(NumberFormat, PrintfSpecDecimals)
{
    EXPECT_EQ(decimals(0).printfSpec().toStdString(), "%.0f");
    EXPECT_EQ(decimals(2).printfSpec().toStdString(), "%.2f");
    EXPECT_EQ(decimals(4).printfSpec().toStdString(), "%.4f");
}

/**
 *
 * @brief Verify significant counts 1, 3 and 6 produce the exact general printf specs.
 *
 */
TEST(NumberFormat, PrintfSpecSignificantFigures)
{
    EXPECT_EQ(sigfigs(1).printfSpec().toStdString(), "%.1g");
    EXPECT_EQ(sigfigs(3).printfSpec().toStdString(), "%.3g");
    EXPECT_EQ(sigfigs(6).printfSpec().toStdString(), "%.6g");
}

/**
 *
 * @brief Verify fixed-point rounding and preservation of requested trailing zeros.
 *
 */
TEST(NumberFormat, FormatDecimals)
{
    EXPECT_EQ(decimals(0).format(3.14159).toStdString(), "3");
    EXPECT_EQ(decimals(2).format(3.14159).toStdString(), "3.14");
    EXPECT_EQ(decimals(4).format(3.14159).toStdString(), "3.1416");
    // Trailing zeros are kept in fixed-point.
    EXPECT_EQ(decimals(3).format(2.0).toStdString(), "2.000");
}

/**
 *
 * @brief Verify significant-digit rounding across ordinary, scientific and small-value output.
 *
 */
TEST(NumberFormat, FormatSignificantFigures)
{
    EXPECT_EQ(sigfigs(3).format(3.14159).toStdString(), "3.14");
    EXPECT_EQ(sigfigs(3).format(12345.0).toStdString(), "1.23e+04");
    EXPECT_EQ(sigfigs(2).format(0.012345).toStdString(), "0.012");
}

/**
 *
 * @brief Require significant precision at least one and decimal precision at least zero.
 *
 */
TEST(NumberFormat, ClampsCountToValidRange)
{
    // Sig figs floor at 1 (printf 'g' treats precision 0 as 1).
    EXPECT_EQ(sigfigs(0).effectiveCount(), 1);
    EXPECT_EQ(sigfigs(0).printfSpec().toStdString(), "%.1g");
    // Decimals floor at 0.
    EXPECT_EQ(decimals(-3).effectiveCount(), 0);
    EXPECT_EQ(decimals(-3).printfSpec().toStdString(), "%.0f");
}

/**
 *
 * @brief Require decimal and significant modes to select f and g conversion characters.
 *
 */
TEST(NumberFormat, FmtChar)
{
    EXPECT_EQ(decimals(2).fmtChar(), 'f');
    EXPECT_EQ(sigfigs(2).fmtChar(), 'g');
}

/**
 *
 * @brief Verify Custom mode renders its printf spec, including unit text and escaped percent.
 *
 */
TEST(NumberFormat, CustomModeUsesTheCustomSpec)
{
    NumberFormat f{NumberFormatMode::Custom, 0, QStringLiteral("%.2f")};
    EXPECT_TRUE(f.hasValidCustom());
    EXPECT_EQ(f.printfSpec().toStdString(), "%.2f");
    EXPECT_EQ(f.format(3.14159).toStdString(), "3.14");

    // Literal text and an escaped percent are allowed alongside one conversion.
    NumberFormat g{NumberFormatMode::Custom, 0, QStringLiteral("%.1f m")};
    EXPECT_EQ(g.format(3.14159).toStdString(), "3.1 m");
    NumberFormat p{NumberFormatMode::Custom, 0, QStringLiteral("%.1f%%")};
    EXPECT_EQ(p.format(42.0).toStdString(), "42.0%");
}

/**
 *
 * @brief Verify custom text is kept but not used while another format is chosen.
 *
 */
TEST(NumberFormat, CustomSpecIsIgnoredOutsideCustomMode)
{
    // The editor keeps the custom text while the user picks another format;
    // only Custom reads it.
    NumberFormat f{NumberFormatMode::Decimals, 0, QStringLiteral("%.2f")};
    EXPECT_EQ(f.printfSpec().toStdString(), "%.0f");
    EXPECT_EQ(f.format(3.14159).toStdString(), "3");
    NumberFormat g{NumberFormatMode::General, 0, QStringLiteral("%.2f")};
    EXPECT_EQ(g.printfSpec().toStdString(), "%g");
}

/**
 *
 * @brief Reject empty/literal/nonfloat/star/multiple-conversion specs; Custom then renders %g.
 *
 */
TEST(NumberFormat, InvalidCustomFallsBackToGeneral)
{
    // Empty, non-float conversions, '*' precision, or multiple conversions are
    // all rejected, so Custom renders like General ("%g").
    for (const char *bad : {"", "plain", "%s", "%d", "%.*f", "%.2f and %.2f"}) {
        NumberFormat f{NumberFormatMode::Custom, 2, QString::fromLatin1(bad)};
        EXPECT_FALSE(f.hasValidCustom()) << "spec: " << bad;
        EXPECT_EQ(f.printfSpec().toStdString(), "%g") << "spec: " << bad;
        EXPECT_EQ(f.format(3.14159).toStdString(), "3.14159") << "spec: " << bad;
    }
}

/**
 *
 * @brief Verify General is printf %g whatever the digit count.
 *
 */
TEST(NumberFormat, GeneralIsPrintfG)
{
    const NumberFormat f{NumberFormatMode::General, 4};
    EXPECT_EQ(f.printfSpec().toStdString(), "%g");
    EXPECT_EQ(f.format(12.3456789).toStdString(), "12.3457");
    EXPECT_EQ(f.format(1234567.0).toStdString(), "1.23457e+06");
    EXPECT_EQ(f.format(0.5).toStdString(), "0.5");
    EXPECT_EQ(f.format(100.0).toStdString(), "100");
}

/**
 *
 * @brief Verify the editable format list starts with the %g default and holds only valid specs.
 *
 */
TEST(NumberFormat, StandardSpecsAreValidAndStartWithTheDefault)
{
    EXPECT_EQ(kDefaultFormatSpec.toStdString(), "%g");
    const QStringList specs = standardFormatSpecs();
    ASSERT_FALSE(specs.isEmpty());
    EXPECT_EQ(specs.first(), kDefaultFormatSpec);
    for (const QString &spec : specs)
        EXPECT_TRUE((NumberFormat{NumberFormatMode::Custom, 0, spec}.hasValidCustom()))
            << spec.toStdString();
}

/**
 *
 * @brief Check the rounded example for each digit-based format and count.
 *
 */
TEST(NumberFormat, DigitFormatsRenderTheirDocumentedExamples)
{
    // 12.3456789 exercises both rounding and sig-fig cutover.
    const double v = 12.3456789;
    const struct {
        NumberFormatMode mode;
        int count;
        const char *shown;
    } kCases[] = {
        {NumberFormatMode::Decimals, 0, "12"},
        {NumberFormatMode::Decimals, 1, "12.3"},
        {NumberFormatMode::Decimals, 2, "12.35"},
        {NumberFormatMode::Decimals, 3, "12.346"},
        {NumberFormatMode::Decimals, 4, "12.3457"},
        {NumberFormatMode::Decimals, 6, "12.345679"},
        {NumberFormatMode::SignificantFigures, 3, "12.3"},
        {NumberFormatMode::SignificantFigures, 4, "12.35"},
        {NumberFormatMode::SignificantFigures, 6, "12.3457"},
        {NumberFormatMode::Scientific, 2, "1.23e+01"},
        {NumberFormatMode::Scientific, 3, "1.235e+01"},
        {NumberFormatMode::Scientific, 4, "1.2346e+01"},
        {NumberFormatMode::Engineering, 2, "12.35e+00"},
        {NumberFormatMode::Engineering, 3, "12.346e+00"},
    };
    for (const auto &c : kCases)
        EXPECT_EQ((NumberFormat{c.mode, c.count}.format(v).toStdString()), c.shown)
            << "mode " << static_cast<int>(c.mode) << " count " << c.count;
}

/**
 *
 * @brief Verify engineering exponent multiples of three, sign/zero/rounding carry and axis printf
 * fallback.
 *
 */
TEST(NumberFormat, EngineeringSnapsExponentToMultipleOfThree)
{
    const NumberFormat e2{NumberFormatMode::Engineering, 2};
    EXPECT_EQ(e2.format(12345.678).toStdString(), "12.35e+03");
    EXPECT_EQ(e2.format(0.00123).toStdString(), "1.23e-03");
    EXPECT_EQ(e2.format(-999999.0).toStdString(), "-1.00e+06"); // rounds up past 1000
    EXPECT_EQ(e2.format(0.0).toStdString(), "0.00e+00");
    // QValueAxis can't do engineering notation: printf spec degrades to 'e'.
    EXPECT_EQ(e2.printfSpec().toStdString(), "%.2e");
}

/**
 *
 * @brief Compare grouped output against current QLocale and verify plain fixed-point axis
 * fallback.
 *
 */
TEST(NumberFormat, ThousandsUsesLocaleGroupSeparators)
{
    const NumberFormat t1{NumberFormatMode::Thousands, 1};
    // Locale-dependent separators: compare against QLocale itself.
    EXPECT_EQ(t1.format(12345.67), QLocale().toString(12345.67, 'f', 1));
    EXPECT_EQ((NumberFormat{NumberFormatMode::Thousands, 0}.format(1234567.0)),
              QLocale().toString(1234567.0, 'f', 0));
    EXPECT_EQ(t1.printfSpec().toStdString(), "%.1f"); // QValueAxis fallback
}

/**
 *
 * @brief Require saved combined-preset indices to read back as the format they stood for.
 *
 */
TEST(NumberFormat, LegacyPresetsReadBackAsTheirFormats)
{
    const struct {
        int preset;
        NumberFormatMode mode;
        int count;
    } kCases[] = {
        {0, NumberFormatMode::Decimals, 0},           {5, NumberFormatMode::Decimals, 6},
        {6, NumberFormatMode::SignificantFigures, 3}, {9, NumberFormatMode::Scientific, 2},
        {13, NumberFormatMode::Engineering, 3},       {16, NumberFormatMode::Thousands, 2},
        {-1, NumberFormatMode::Decimals, 2},          {17, NumberFormatMode::Decimals, 2},
    };
    for (const auto &c : kCases) {
        const NumberFormat f = numberFormatForLegacyPreset(c.preset);
        EXPECT_EQ(f.mode, c.mode) << "preset " << c.preset;
        EXPECT_EQ(f.count, c.count) << "preset " << c.preset;
        EXPECT_TRUE(f.custom.isEmpty());
    }
}

/**
 *
 * @brief Require General on an axis to print one decimal count per axis: round ticks at the fewest
 *        decimals at which each prints exactly (owner, 2026-12-06: 0.00 | 0.25 | 0.50, not
 *        0 | 0.25 | 0.5), other ticks at just enough decimals that every gap between neighboring
 *        labels reads within 5% of the tick step.
 *
 */
TEST(NumberFormat, GeneralAxisSpecShowsJustEnoughDigits)
{
    const NumberFormat general{NumberFormatMode::General, 2};
    const auto evenTicks = [](double max, int count) {
        QList<double> ticks;
        for (int i = 0; i < count; ++i)
            ticks.append(i * max / (count - 1));
        return ticks;
    };
    // Rainfall intensity 0..4.905988 in five ticks: 4.90599 / 3.67949 under plain %g.
    const QString rain = axisLabelSpec(general, evenTicks(4.905988, 5));
    EXPECT_EQ(rain.toStdString(), "%.2f");
    EXPECT_EQ(QString::asprintf(rain.toUtf8().constData(), 4.905988).toStdString(), "4.91");
    // Unit hydrograph 0..0.05775 in seven ticks: 0.048125 / 0.028875 under plain %g.
    EXPECT_EQ(axisLabelSpec(general, evenTicks(0.05775, 7)).toStdString(), "%.4f");
    // Pattern factors 0..1.43 in five ticks: 1.0725 / 0.3575 under plain %g.
    EXPECT_EQ(axisLabelSpec(general, evenTicks(1.43, 5)).toStdString(), "%.2f");
    // Round ticks (each at most four significant digits) share the decimals the finest needs.
    EXPECT_EQ(axisLabelSpec(general, evenTicks(21.0, 5)).toStdString(), "%.2f");
    EXPECT_EQ(axisLabelSpec(general, {-0.6, 2.7, 6.0, 9.3, 12.6}).toStdString(), "%.1f");
    EXPECT_EQ(axisLabelSpec(general, {0.0, 0.25, 0.5, 0.75, 1.0}).toStdString(), "%.2f");
    EXPECT_EQ(axisLabelSpec(general, {0.0, 5.0, 10.0, 15.0}).toStdString(), "%.0f");
    EXPECT_EQ(axisLabelSpec(general, {1215.0, 1217.5, 1220.0}).toStdString(), "%.1f");
    // Large non-round ticks need no decimals.
    EXPECT_EQ(axisLabelSpec(general, evenTicks(31791.2, 5)).toStdString(), "%.0f");
    // Other modes and degenerate tick lists use the format's own spec.
    EXPECT_EQ(axisLabelSpec({NumberFormatMode::Decimals, 3}, evenTicks(4.905988, 5)).toStdString(),
              "%.3f");
    NumberFormat custom{NumberFormatMode::Custom, 2, QStringLiteral("%.1f m")};
    EXPECT_EQ(axisLabelSpec(custom, evenTicks(4.905988, 5)).toStdString(), "%.1f m");
    EXPECT_EQ(axisLabelSpec(general, {}).toStdString(), "%g");
    EXPECT_EQ(axisLabelSpec(general, {1.0, 1.0}).toStdString(), "%g");
}

/**
 * @brief Require hand-drawn ticks (profile plots) labeled as a chart axis labels them: General at
 *        one decimal count for the axis, every other mode through NumberFormat::format.
 */
TEST(NumberFormat, AxisTickLabelsShareOneDecimalCount)
{
    const QList<double> ticks{0.0, 0.25, 0.5, 0.75, 1.0};
    EXPECT_EQ(
        axisTickLabels({NumberFormatMode::General, 2}, ticks).join(QLatin1Char('|')).toStdString(),
        "0.00|0.25|0.50|0.75|1.00");
    EXPECT_EQ(
        axisTickLabels({NumberFormatMode::Decimals, 3}, ticks).join(QLatin1Char('|')).toStdString(),
        "0.000|0.250|0.500|0.750|1.000");
    EXPECT_TRUE(axisTickLabels({NumberFormatMode::General, 2}, {}).isEmpty());
}

/**
 * @brief Require round tick steps (1, 2, 2.5 or 5 x 10^n) giving at most six steps per span.
 * The curve editor's padded storage range -0.625..13.125 and area -2284..47963 and the pattern
 * editor's zoomed factor range -0.34..1.61 read on round values; empty spans give no step.
 */
TEST(NumberFormat, RoundTickStepSplitsASpanIntoRoundSteps)
{
    EXPECT_DOUBLE_EQ(roundTickStep(13.125 + 0.625), 2.5);       // 0, 2.5 .. 12.5
    EXPECT_DOUBLE_EQ(roundTickStep(47963.0 + 2284.0), 10000.0); // 0, 10000 .. 40000
    EXPECT_DOUBLE_EQ(roundTickStep(1.61 + 0.34), 0.5);          // 0, 0.5, 1, 1.5
    EXPECT_DOUBLE_EQ(roundTickStep(24.0), 5.0);
    EXPECT_DOUBLE_EQ(roundTickStep(1.0), 0.2);
    EXPECT_DOUBLE_EQ(roundTickStep(1.0, 4), 0.25);
    EXPECT_DOUBLE_EQ(roundTickStep(0.0), 0.0);
    EXPECT_DOUBLE_EQ(roundTickStep(-1.0), 0.0);
    EXPECT_DOUBLE_EQ(roundTickStep(std::numeric_limits<double>::infinity()), 0.0);
    // Never more than six steps, never fewer than two.
    for (double span = 0.013; span < 1e7; span *= 1.37) {
        const double step = roundTickStep(span);
        EXPECT_LE(span / step, 6.0 + 1e-9) << span;
        EXPECT_GT(span / step, 2.0) << span;
    }
}

/**
 * @brief Require round ticks inside a range: an elevation range 1213.2517..1227.8154 reads
 * 1215, 1217.5 .. 1227.5 (no 1213.25, 1216.17), a 0.1 step has no float noise, empty ranges none.
 */
TEST(NumberFormat, RoundTicksLieOnStepMultiplesInsideTheRange)
{
    EXPECT_EQ(roundTicks(1213.2517, 1227.8154, 5), (QList<double>{1215.0, 1220.0, 1225.0}));
    EXPECT_EQ(roundTicks(1213.2517, 1227.8154),
              (QList<double>{1215.0, 1217.5, 1220.0, 1222.5, 1225.0, 1227.5}));
    EXPECT_EQ(roundTicks(0.0, 0.5), (QList<double>{0.0, 0.1, 0.2, 0.3, 0.4, 0.5}));
    EXPECT_EQ(roundTicks(-0.34, 1.61), (QList<double>{0.0, 0.5, 1.0, 1.5}));
    EXPECT_TRUE(roundTicks(1.0, 1.0).isEmpty());
    EXPECT_TRUE(roundTicks(2.0, 1.0).isEmpty());
}

/**
 * @brief Require hour axes (tidal curve, unit hydrograph) to step 1, 2, 3, 6, 12 or 24 h, with
 * decimal steps below an hour and whole days of 1, 2 or 5 x 10^n beyond (owner, 2026-12-06).
 */
TEST(NumberFormat, RoundHourStepKeepsToClockHours)
{
    EXPECT_DOUBLE_EQ(roundHourStep(26.4), 6.0); // a tidal day padded 5%: 4.4 h per interval
    EXPECT_DOUBLE_EQ(roundHourStep(6.0), 1.0);
    EXPECT_DOUBLE_EQ(roundHourStep(12.0), 2.0);
    EXPECT_DOUBLE_EQ(roundHourStep(15.0), 3.0);    // 2.5 h per interval: 3, not 2.5
    EXPECT_DOUBLE_EQ(roundHourStep(30.0), 6.0);    // 5 h: 6, not 5
    EXPECT_DOUBLE_EQ(roundHourStep(60.0), 12.0);   // 10 h: 12, not 10
    EXPECT_DOUBLE_EQ(roundHourStep(100.0), 24.0);  // 16.7 h: a day
    EXPECT_DOUBLE_EQ(roundHourStep(300.0), 120.0); // 2.1 days: 5 days
    EXPECT_DOUBLE_EQ(roundHourStep(2.0), 0.5);     // 20 min: half hours
    EXPECT_DOUBLE_EQ(roundHourStep(0.0), 0.0);
    EXPECT_DOUBLE_EQ(roundHourStep(-1.0), 0.0);
}
