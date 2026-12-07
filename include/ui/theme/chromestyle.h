#ifndef CHROMESTYLE_H
#define CHROMESTYLE_H

/**
 * @file      chromestyle.h
 * @brief     Interface modernization V2 — the application chrome skin: a stylesheet generated from
 *            the design tokens, and a Fusion proxy that draws the parts a stylesheet cannot theme.
 *
 * Interface modernization V2 (workplans/UI_MODERNIZATION_VISUAL_REFRESH_PLAN_2026-12-05.md §5).
 * Two halves, both driven only by ThemeColors:
 *
 *  - chromeStyleSheet() returns the application-wide QSS that ThemeManager::apply() installs:
 *    shared controls, the tab strip and ribbon faces, docks and document tabs, the status bar,
 *    menus, tooltips, scroll bars, headers and item views. Selectors are scoped by object name
 *    where the main window owns the widget and by class for shared controls. Every color in it
 *    is a token of the scheme (some with an alpha), so the chrome-color lint and
 *    test_chrome_style can hold it to the token set.
 *
 *  - ChromeStyle is a QProxyStyle over Fusion for the primitives a stylesheet can only fill with
 *    fixed image files: check box and radio indicators (including the 30 x 16 toggle a check box
 *    becomes with the "chromeToggle" property), chevron arrows, tree branch chevrons, the tab
 *    close glyph and the dock title buttons' icons. It reads the current tokens at paint time,
 *    so a theme flip needs no re-install. Sub-controls the sheet does not style fall through
 *    QStyleSheetStyle to this proxy.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QIcon>
#include <QProxyStyle>
#include <QString>

namespace openswmmvis::ui
{

struct ThemeColors;

/*! Application-wide stylesheet for one scheme.
 * @param[in] c Token set of the scheme being applied.
 * @param[in] highContrast True widens the keyboard-focus outline from 2 to 3 px.
 * @return Complete QSS text. Pure: depends only on the arguments and the platform's fixed-width
 *   font family; no widget or application state is read or changed.
 */
QString chromeStyleSheet(const ThemeColors &c, bool highContrast);

/*! The 6 px dot a contextual ribbon tab (Terrain, Mesh 2D) shows before its label, in the
 *  `flag` token (spec §3, Tab strip). The color is read at paint time, so a theme flip needs no
 *  new icon; the dot is never the only cue (the tab appears only with its content).
 * @return Icon to pass to QTabBar::setTabIcon; any size, the dot fills the smaller side.
 */
QIcon contextualTabFlagIcon();

/*! Fusion proxy that draws indicators, arrows and title-bar glyphs from the current tokens.
 *  Install once on the application (SWMMVisApplication); ThemeManager keeps the tokens current.
 */
class ChromeStyle : public QProxyStyle
{
    Q_OBJECT

public:
    /*! @param[in] base Style to draw everything else with (Fusion); ownership passes to the
     *  proxy, as QProxyStyle documents. Null uses the application's default style. */
    explicit ChromeStyle(QStyle *base = nullptr);

    /*! Draws check box, radio, arrow, branch, header-arrow and tab-close primitives; everything
     *  else goes to the base style. */
    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                       const QWidget *widget = nullptr) const override;
    /*! Draws the combo box arrow alone as a chevron when a stylesheet hands only that part over. */
    void drawComplexControl(ComplexControl control, const QStyleOptionComplex *option,
                            QPainter *painter, const QWidget *widget = nullptr) const override;
    /*! Indicator sizes: 14 px check boxes and radios, 30 x 16 for a "chromeToggle" check box;
     *  5 px around a dock title button's glyph. */
    int pixelMetric(PixelMetric metric, const QStyleOption *option = nullptr,
                    const QWidget *widget = nullptr) const override;
    /*! Dock title buttons have no frame, so Qt keeps their glyph at the small icon size (with a
     *  frame it shrinks it to 5/8); other hints come from the base style. */
    int styleHint(StyleHint hint, const QStyleOption *option = nullptr,
                  const QWidget *widget = nullptr,
                  QStyleHintReturn *returnData = nullptr) const override;
    /*! Dock title bar float and close buttons and the line-edit clear button take themed
     *  project glyphs; other icons come from the base style. */
    QIcon standardIcon(StandardPixmap standardIcon, const QStyleOption *option = nullptr,
                       const QWidget *widget = nullptr) const override;
    /*! A selected pixmap icon is tinted with the accent (the palette's Accent), not with
     *  Highlight, which is the pale selection fill; other modes go to the base style. */
    QPixmap generatedIconPixmap(QIcon::Mode iconMode, const QPixmap &pixmap,
                                const QStyleOption *option) const override;
    /*! Gives popup menus and tooltips a translucent window so their rounded corners do not
     *  show the window color, and marks a push button that an item view holds in its own window
     *  (property chromeInItemView) for the sheet's in-view button rule. */
    void polish(QWidget *widget) override;
    using QProxyStyle::polish;
};

} // namespace openswmmvis::ui

#endif // CHROMESTYLE_H
