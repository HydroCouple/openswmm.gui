// UI redesign P2 — WCAG AA contrast gate over the design tokens
// (include/ui/theme/themetokens.h). Pure math on the two schemes: any
// token edit that drops a text/surface pairing below 4.5:1 (or a
// non-text UI glyph below 3:1) fails here before it ships.

/**
 * @file      test_theme_contrast.cpp
 * @brief     Tests for theme contrast.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QtTest/QtTest>

#include <QColor>

#include "history/lanecolors.h"
#include "ui/theme/themetokens.h"

using openswmmvis::ui::ThemeColors;
using openswmmvis::ui::darkColors;
using openswmmvis::ui::highContrastDarkColors;
using openswmmvis::ui::highContrastLightColors;
using openswmmvis::ui::lightColors;

namespace
{

// WCAG 2.x relative luminance.
/**
 *
 * @brief Convert one normalized sRGB fixture channel through the encoded luminance transfer
 * curve.
 * @param srgb Channel intended in [0,1]; no clamping or finite validation.
 * @return srgb/12.92 through 0.04045, otherwise ((srgb+0.055)/1.055)^2.4.
 * No state mutation; nonphysical inputs follow ordinary double arithmetic.
 *
 */
double channel(double srgb)
{
    return srgb <= 0.04045 ? srgb / 12.92 : std::pow((srgb + 0.055) / 1.055, 2.4);
}

/**
 *
 * @brief Compute relative luminance from fixture QColor RGB channels.
 * @param c Borrowed valid opaque color in the intended sRGB interpretation.
 * @return Weighted linearized RGB (0.2126,0.7152,0.0722); alpha is ignored, so
 * transparency compositing must be resolved before calling for a physical comparison.
 *
 */
double luminance(const QColor &c)
{
    return 0.2126 * channel(c.redF()) + 0.7152 * channel(c.greenF()) + 0.0722 * channel(c.blueF());
}

/**
 *
 * @brief Compute an order-independent fixture luminance contrast ratio.
 * @param a Borrowed first valid opaque sRGB color.
 * @param b Borrowed second valid opaque sRGB color.
 * @return (max(luminance)+0.05)/(min(luminance)+0.05); no alpha compositing,
 * validity checks or color-profile transformation is performed.
 *
 */
double ratio(const QColor &a, const QColor &b)
{
    const double la = luminance(a);
    const double lb = luminance(b);
    const double lighter = std::max(la, lb);
    const double darker = std::min(la, lb);
    return (lighter + 0.05) / (darker + 0.05);
}

} // namespace

class TestThemeContrast : public QObject
{
    Q_OBJECT

private slots:
    /**
     *
     * @brief Register bool dark rows selecting the shipped Light and Dark token schemes.
     *
     */
    void schemes_data();
    /**
     *
     * @brief Run the contrast assertions for the bool dark data row without modifying the global
     * theme.
     *
     */
    void schemes();

private:
    /**
     *
     * @brief Assert the listed palette text/surface and focus-ring contrast thresholds.
     * @param c Borrowed complete opaque token palette, unchanged by this helper.
     * Checks specified text/banner/plot pairs at ratio 4.5 and focus rings at three;
     * this is a mathematical token gate, not a rendered-font/accessibility audit.
     * Each failed macro assertion returns from this helper with a QtTest failure.
     *
     */
    void verifyScheme(const ThemeColors &c);
};

void TestThemeContrast::schemes_data()
{
    QTest::addColumn<bool>("dark");
    QTest::addColumn<bool>("highContrast");
    QTest::newRow("light") << false << false;
    QTest::newRow("dark") << true << false;
    QTest::newRow("high contrast light") << false << true;
    QTest::newRow("high contrast dark") << true << true;
}

#define CHECK_RATIO(fg, bg, minimum)                                                               \
    do {                                                                                           \
        const double r = ratio(fg, bg);                                                            \
        QVERIFY2(r >= (minimum), qPrintable(QStringLiteral("%1 vs %2: %3 < %4")                    \
                                                .arg(QStringLiteral(#fg), QStringLiteral(#bg))     \
                                                .arg(r, 0, 'f', 2)                                 \
                                                .arg(minimum)));                                   \
    } while (false)

void TestThemeContrast::verifyScheme(const ThemeColors &c)
{
    // Text on surfaces — AA normal text.
    CHECK_RATIO(c.text, c.surfaceWindow, 4.5);
    CHECK_RATIO(c.text, c.surfaceRaised, 4.5);
    CHECK_RATIO(c.text, c.surfaceSunken, 4.5);
    CHECK_RATIO(c.hintText, c.surfaceWindow, 4.5);
    CHECK_RATIO(c.hintText, c.surfaceRaised, 4.5);

    // Interaction pairs.
    CHECK_RATIO(c.accentText, c.accent, 4.5);
    CHECK_RATIO(c.selectionText, c.selectionFill, 4.5);
    CHECK_RATIO(c.focusRing, c.surfaceWindow, 3.0);
    CHECK_RATIO(c.focusRing, c.surfaceRaised, 3.0);
    // Hover and checked fills carry text and glyphs; control outlines are boundaries (3:1).
    CHECK_RATIO(c.text, c.accentSoft, 4.5);
    CHECK_RATIO(c.accentInk, c.accentSoft, 4.5);
    CHECK_RATIO(c.controlBorder, c.surfaceWindow, 3.0);
    CHECK_RATIO(c.controlBorder, c.surfaceRaised, 3.0);
    CHECK_RATIO(c.controlBorder, c.surfaceSunken, 3.0);
    // Status bar.
    CHECK_RATIO(c.barText, c.barSurface, 4.5);

    // Semantic status used as text.
    CHECK_RATIO(c.error, c.surfaceWindow, 4.5);
    CHECK_RATIO(c.error, c.surfaceRaised, 4.5);
    CHECK_RATIO(c.warning, c.surfaceWindow, 4.5);
    CHECK_RATIO(c.success, c.surfaceWindow, 4.5);
    CHECK_RATIO(c.info, c.surfaceWindow, 4.5);

    // Banner strips.
    CHECK_RATIO(c.bannerErrorFg, c.bannerErrorBg, 4.5);
    CHECK_RATIO(c.bannerSuccessFg, c.bannerSuccessBg, 4.5);
    CHECK_RATIO(c.bannerInfoFg, c.bannerInfoBg, 4.5);

    // Plot chrome that carries information.
    CHECK_RATIO(c.plotAxis, c.plotBackground, 4.5);
    CHECK_RATIO(c.plotNodeLabel, c.plotBackground, 4.5);

    // Scenario change kinds: chip labels are text, map strokes are graphics.
    CHECK_RATIO(c.changeAddedChipText, c.changeAddedChip, 4.5);
    CHECK_RATIO(c.changeRemovedChipText, c.changeRemovedChip, 4.5);
    CHECK_RATIO(c.changeModifiedChipText, c.changeModifiedChip, 4.5);
    CHECK_RATIO(c.changeMovedChipText, c.changeMovedChip, 4.5);
    CHECK_RATIO(c.changeConflictChipText, c.changeConflictChip, 4.5);
    CHECK_RATIO(c.changeInfoChipText, c.changeInfoChip, 4.5);
    CHECK_RATIO(c.changeAdded, c.surfaceRaised, 3.0);
    CHECK_RATIO(c.changeRemoved, c.surfaceRaised, 3.0);
    CHECK_RATIO(c.changeModified, c.surfaceRaised, 3.0);
    CHECK_RATIO(c.changeMoved, c.surfaceRaised, 3.0);
    CHECK_RATIO(c.changeConflict, c.surfaceRaised, 3.0);
    CHECK_RATIO(c.changeInfo, c.surfaceRaised, 3.0);

    // Scenario lanes in the revision graph: graphics, on the light or dark set of hues.
    const bool darkSurface = c.surfaceRaised.lightnessF() < 0.5;
    for (int lane = 0; lane < 9; ++lane) {
        const QColor laneColor = openswmmvis::history::laneColor(lane, darkSurface);
        CHECK_RATIO(laneColor, c.surfaceRaised, 3.0);
    }
}

void TestThemeContrast::schemes()
{
    QFETCH(bool, dark);
    QFETCH(bool, highContrast);
    if (!highContrast) {
        const ThemeColors &c = dark ? darkColors() : lightColors();
        verifyScheme(c);
        if (QTest::currentTestFailed())
            return;
        // D8 soft selection (interface modernization V2d): a tint of the surface, not a solid
        // accent, carrying the body text; accent-colored text on it uses accentInk.
        QVERIFY2(ratio(c.selectionFill, c.surfaceRaised) < 2.0,
                 qPrintable(QStringLiteral("selectionFill is solid: %1")
                                .arg(ratio(c.selectionFill, c.surfaceRaised), 0, 'f', 2)));
        QCOMPARE(c.selectionText, c.text);
        CHECK_RATIO(c.accentInk, c.selectionFill, 4.5);
        return;
    }
    // Review A-21: the high-contrast sets meet the ordinary gates and the enhanced ones:
    // 7:1 for text, 3:1 for borders and the plot grid as well as focus.
    const ThemeColors &c = dark ? highContrastDarkColors() : highContrastLightColors();
    verifyScheme(c);
    if (QTest::currentTestFailed())
        return;
    for (const QColor &surface : {c.surfaceWindow, c.surfaceRaised, c.surfaceSunken}) {
        CHECK_RATIO(c.text, surface, 7.0);
        CHECK_RATIO(c.hintText, surface, 7.0);
        CHECK_RATIO(c.border, surface, 3.0);
        CHECK_RATIO(c.focusRing, surface, 3.0);
        CHECK_RATIO(c.accent, surface, 7.0);
        CHECK_RATIO(c.error, surface, 7.0);
        CHECK_RATIO(c.warning, surface, 7.0);
        CHECK_RATIO(c.success, surface, 7.0);
    }
    CHECK_RATIO(c.selectionText, c.selectionFill, 7.0);
    CHECK_RATIO(c.accentInk, c.accentSoft, 7.0);
    CHECK_RATIO(c.barText, c.barSurface, 7.0);
    CHECK_RATIO(c.bannerErrorFg, c.bannerErrorBg, 7.0);
    CHECK_RATIO(c.bannerSuccessFg, c.bannerSuccessBg, 7.0);
    CHECK_RATIO(c.bannerInfoFg, c.bannerInfoBg, 7.0);
    CHECK_RATIO(c.plotAxis, c.plotBackground, 7.0);
    CHECK_RATIO(c.plotGrid, c.plotBackground, 3.0);
}

QTEST_APPLESS_MAIN(TestThemeContrast)
#include "test_theme_contrast.moc"
