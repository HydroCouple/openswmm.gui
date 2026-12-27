/**
 * @file      chromestyle.cpp
 * @brief     Interface modernization V2 — the application chrome skin: a stylesheet generated from
 *            the design tokens, and a Fusion proxy that draws the parts a stylesheet cannot theme.
 *
 * Sizes and roles follow workplans/UI_MODERNIZATION_DESIGN_SPEC_2026-12-05.md. Combo boxes and
 * spin boxes carry no stylesheet box on purpose: QStyleSheetStyle draws the arrow of a boxed combo
 * or spin box with QWindowsStyle bevels unless an image file is given, so the proxy draws those
 * controls whole, in the same shape as the stylesheet's line edits.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/theme/chromestyle.h"

#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QIconEngine>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QStyleOption>

#include <tuple>

namespace openswmmvis::ui
{

namespace
{

/*! @return @p color as "#rrggbb". */
QString hex(const QColor &color)
{
    return color.name(QColor::HexRgb);
}

/*! @return @p color with @p share opacity as a stylesheet rgba() (alpha 0–255). */
QString rgba(const QColor &color, qreal share)
{
    return QStringLiteral("rgba(%1, %2, %3, %4)")
        .arg(color.red())
        .arg(color.green())
        .arg(color.blue())
        .arg(qRound(qBound(0.0, share, 1.0) * 255));
}

/*! Opacity of a disabled control relative to its enabled look (spec §1). */
constexpr qreal kDisabledShare = 0.42;

/*! Dynamic property ChromeStyle::polish sets on a push button that an item view holds in its own
 *  window (a cell's editor); the sheet's in-view button rule selects it. */
constexpr char kInItemViewProperty[] = "chromeInItemView";

/*! @return The lightest token of the scheme, the "white" of status-bar values, chips and toggle
 *  knobs: surfaceRaised on light schemes, text on dark ones. */
QColor paperWhite(const ThemeColors &c)
{
    return c.surfaceRaised.lightnessF() >= c.text.lightnessF() ? c.surfaceRaised : c.text;
}

/*! @return The tokens of the scheme in use (the proxy paints from them at draw time). */
const ThemeColors &tokens()
{
    return ThemeManager::instance()->colors();
}

/*! @return Keyboard-focus outline width: 2 px, 3 px with high contrast (spec §1). */
int focusWidth()
{
    return ThemeManager::instance()->highContrast() ? 3 : 2;
}

/*! Stroke a chevron pointing @p arrow inside @p rect, 1.5 px at 24 px scale. */
void drawChevron(QPainter *p, const QRectF &rect, Qt::ArrowType arrow, const QColor &color)
{
    const qreal s = qMin(rect.width(), rect.height());
    if (s <= 0)
        return;
    const QPointF c = rect.center();
    const qreal half = s * 0.25;   // 6 of 24
    const qreal depth = s * 0.125; // 3 of 24
    QPainterPath path;
    switch (arrow) {
    case Qt::UpArrow:
        path.moveTo(c.x() - half, c.y() + depth);
        path.lineTo(c.x(), c.y() - depth);
        path.lineTo(c.x() + half, c.y() + depth);
        break;
    case Qt::LeftArrow:
        path.moveTo(c.x() + depth, c.y() - half);
        path.lineTo(c.x() - depth, c.y());
        path.lineTo(c.x() + depth, c.y() + half);
        break;
    case Qt::RightArrow:
        path.moveTo(c.x() - depth, c.y() - half);
        path.lineTo(c.x() + depth, c.y());
        path.lineTo(c.x() - depth, c.y() + half);
        break;
    case Qt::DownArrow:
    default:
        path.moveTo(c.x() - half, c.y() - depth);
        path.lineTo(c.x(), c.y() + depth);
        path.lineTo(c.x() + half, c.y() - depth);
        break;
    }
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(QPen(color, qMax<qreal>(1.25, s / 16.0), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p->setBrush(Qt::NoBrush);
    p->drawPath(path);
    p->restore();
}

/*! The two project glyphs the proxy hands out as standard icons. */
enum class Glyph { Close, Float };

/*! Paint @p glyph in @p rect with @p color: the 24 px drawings of the starter set (close.svg,
 *  float.svg), 1.5 px strokes, round caps. */
void paintGlyph(QPainter *p, const QRectF &rect, Glyph glyph, const QColor &color)
{
    const qreal k = qMin(rect.width(), rect.height()) / 24.0;
    const QPointF o = rect.topLeft();
    const auto at = [&](qreal x, qreal y) { return o + QPointF(x * k, y * k); };
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(QPen(color, qMax<qreal>(1.0, 1.5 * k), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p->setBrush(Qt::NoBrush);
    if (glyph == Glyph::Close) {
        p->drawLine(at(6, 6), at(18, 18));
        p->drawLine(at(18, 6), at(6, 18));
    } else {
        QPainterPath frame;
        frame.moveTo(at(9, 4.5));
        frame.lineTo(at(6.5, 4.5));
        frame.quadTo(at(4.5, 4.5), at(4.5, 6.5));
        frame.lineTo(at(4.5, 17.5));
        frame.quadTo(at(4.5, 19.5), at(6.5, 19.5));
        frame.lineTo(at(17.5, 19.5));
        frame.quadTo(at(19.5, 19.5), at(19.5, 17.5));
        frame.lineTo(at(19.5, 15));
        p->drawPath(frame);
        QPainterPath arrow;
        arrow.moveTo(at(13, 4.5));
        arrow.lineTo(at(19.5, 4.5));
        arrow.lineTo(at(19.5, 11));
        arrow.moveTo(at(19.5, 4.5));
        arrow.lineTo(at(11, 13));
        p->drawPath(arrow);
    }
    p->restore();
}

/*! Icon engine for a proxy glyph: hint text at rest, text on hover, the disabled share when
 *  disabled; colors are read at paint time so a theme flip needs no new icon. */
class GlyphIconEngine final : public QIconEngine
{
public:
    explicit GlyphIconEngine(Glyph glyph) : mGlyph(glyph) {}
    QIconEngine *clone() const override { return new GlyphIconEngine(mGlyph); }
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override
    {
        const ThemeColors &c = tokens();
        QColor color = mode == QIcon::Active ? c.text : c.hintText;
        if (mode == QIcon::Disabled)
            color.setAlphaF(kDisabledShare);
        paintGlyph(painter, rect, mGlyph, color);
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state,
                         qreal scale) override
    {
        QPixmap pixmap(size * scale);
        pixmap.setDevicePixelRatio(scale);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        paint(&p, QRect(QPoint(0, 0), size), mode, state);
        return pixmap;
    }

private:
    Glyph mGlyph;
};

/*! Icon engine for the contextual-tab dot: a disc in the `flag` token, read at paint time. */
class FlagDotEngine final : public QIconEngine
{
public:
    QIconEngine *clone() const override { return new FlagDotEngine; }
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override
    {
        QColor color = tokens().flag;
        if (mode == QIcon::Disabled)
            color.setAlphaF(kDisabledShare);
        const qreal d = qMin(rect.width(), rect.height());
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(Qt::NoPen);
        painter->setBrush(color);
        painter->drawEllipse(QRectF(QRectF(rect).center() - QPointF(d, d) / 2, QSizeF(d, d)));
        painter->restore();
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state,
                         qreal scale) override
    {
        QPixmap pixmap(size * scale);
        pixmap.setDevicePixelRatio(scale);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        paint(&p, QRect(QPoint(0, 0), size), mode, state);
        return pixmap;
    }
};

/*! @return True when @p widget is a check box drawn as a toggle switch. */
bool isToggle(const QWidget *widget)
{
    return widget && widget->property("chromeToggle").toBool();
}

/*! Paint the outline of a combo box or spin box the way the stylesheet paints a line edit. A
 *  widget with the "chromeChip" property is a chip on the status bar; one with "chromeError" is in
 *  a failed-validation state (a stylesheet box would bring back the bevel arrows). */
void drawFieldFrame(QPainter *p, const QStyleOption *option, const QWidget *widget)
{
    const ThemeColors &c = tokens();
    const bool enabled = option->state & QStyle::State_Enabled;
    const bool focused = (option->state & QStyle::State_HasFocus) && enabled;
    const bool onBar = widget && widget->property("chromeChip").toBool();
    QColor fill = enabled ? c.surfaceRaised : c.surfaceWindow;
    QColor edge = enabled ? c.controlBorder : c.border;
    qreal width = 1.0;
    if (onBar) {
        fill = paperWhite(c);
        fill.setAlphaF(0.09);
        edge = Qt::transparent;
    } else if (widget && widget->property("chromeError").toBool()) {
        // Failed validation: error border on the error banner fill (spec §4, Inputs).
        fill = c.bannerErrorBg;
        edge = c.error;
    }
    if (focused) {
        edge = c.focusRing;
        width = focusWidth();
    }
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(edge.alpha() ? QPen(edge, width) : Qt::NoPen);
    p->setBrush(fill);
    const qreal inset = width / 2.0;
    p->drawRoundedRect(QRectF(option->rect).adjusted(inset, inset, -inset, -inset), 6, 6);
    p->restore();
}

/*! V2a — shared controls: buttons, tool buttons, line edits, check boxes and radios, group
 *  boxes, progress bars and sliders. @p fw is the keyboard-focus width. */
QString sharedControlsSheet(const ThemeColors &c, int fw)
{
    QString css;

    // ── V2a — shared controls ─────────────────────────────────────────────────────────────
    // Keyboard focus on views and tabs keeps the outline of the previous overlay (review A-11,
    // A-21); boxed controls below show it as their border instead, at the same width.
    css += QStringLiteral("QTabBar::tab:focus, QAbstractItemView:focus "
                          "{ outline: %1px solid %2; outline-offset: -%1px; }\n"
                          "QToolBar { spacing: 3px; }\n")
               .arg(fw)
               .arg(hex(c.focusRing));

    // Push buttons: 28 px, radius 6, semibold. The default button is the primary action
    // (accent fill), as is a button with the "chromePrimary" property outside a dialog; the others
    // are outlined. Padding shrinks as the focus border grows so a focused button keeps its size.
    css += QStringLiteral(
               "QPushButton { background-color: %1; color: %2; border: 1px solid %3;"
               " border-radius: 6px; padding: 4px 14px; min-height: 18px; font-weight: 600; }\n"
               "QPushButton:hover { background-color: %4; }\n"
               "QPushButton:pressed, QPushButton:checked { background-color: %4; color: %5;"
               " border-color: %6; }\n"
               "QPushButton:default, QPushButton[chromePrimary=\"true\"] { background-color: %6;"
               " color: %7; border-color: %6; }\n"
               "QPushButton:default:hover, QPushButton[chromePrimary=\"true\"]:hover"
               " { background-color: %5; border-color: %5; }\n"
               "QPushButton:flat { background-color: transparent; border-color: transparent; }\n"
               "QPushButton:flat:hover { background-color: %4; }\n")
               .arg(hex(c.surfaceRaised), hex(c.text), hex(c.controlBorder), hex(c.accentSoft),
                    hex(c.accentInk), hex(c.accent), hex(c.accentText));
    css += QStringLiteral("QPushButton:focus { border: %1px solid %2; padding: %3px %4px; }\n")
               .arg(fw)
               .arg(hex(c.focusRing))
               .arg(5 - fw)
               .arg(15 - fw);
    css += QStringLiteral("QPushButton:disabled { background-color: %1; color: %2;"
                          " border-color: %3; }\n")
               .arg(hex(c.surfaceWindow), rgba(c.text, kDisabledShare), hex(c.border));

    // Tool buttons: flat until hovered; checked takes the soft accent with ink text.
    css += QStringLiteral(
               "QToolButton { background-color: transparent; color: %1;"
               " border: 1px solid transparent; border-radius: 6px; padding: 2px; }\n"
               "QToolButton:hover { background-color: %2; }\n"
               "QToolButton:pressed, QToolButton:checked { background-color: %2; color: %3; }\n"
               "QToolButton:disabled { color: %4; }\n"
               // A split button's menu segment (the profile toolbars' Save ▾) otherwise comes
               // out as a dark block on a native display; the ribbon sets its own below.
               "QToolButton::menu-button { border: none; background: transparent; }\n")
               .arg(hex(c.text), hex(c.accentSoft), hex(c.accentInk),
                    rgba(c.text, kDisabledShare));
    css += QStringLiteral("QToolButton:focus { border: %1px solid %2; padding: %3px; }\n")
               .arg(fw)
               .arg(hex(c.focusRing))
               .arg(3 - fw > 0 ? 3 - fw : 0);

    // Line edits: 26 px, radius 6, control border; focus = focus-ring border. Combo boxes and
    // spin boxes match this shape through ChromeStyle (no box here, see the file comment), so
    // the line edit inside them stays bare.
    css += QStringLiteral(
               "QLineEdit { background-color: %1; color: %2; border: 1px solid %3;"
               " border-radius: 6px; padding: 3px 6px; min-height: 18px; }\n"
               "QLineEdit:disabled { background-color: %4; color: %5; border-color: %6; }\n"
               "QLineEdit[readOnly=\"true\"] { background-color: %4; }\n"
               "QComboBox QLineEdit, QAbstractSpinBox QLineEdit, QLineEdit[frame=\"false\"]"
               " { background-color: transparent; border: none; padding: 0px;"
               " min-height: 0px; border-radius: 0px; }\n")
               .arg(hex(c.surfaceRaised), hex(c.text), hex(c.controlBorder), hex(c.surfaceWindow),
                    rgba(c.text, kDisabledShare), hex(c.border));
    css += QStringLiteral("QLineEdit:focus { border: %1px solid %2; padding: %3px %4px; }\n")
               .arg(fw)
               .arg(hex(c.focusRing))
               .arg(4 - fw)
               .arg(7 - fw);
    css += QStringLiteral("QComboBox QAbstractItemView { background-color: %1; color: %2;"
                          " border: 1px solid %3; selection-background-color: %4;"
                          " selection-color: %2; outline: 0px; }\n")
               .arg(hex(c.surfaceRaised), hex(c.text), hex(c.border), hex(c.accentSoft));

    // Check boxes and radios: ChromeStyle draws the 14 px indicators; the label sits 8 px away.
    css += QStringLiteral("QCheckBox, QRadioButton { spacing: 8px; }\n");

    // Group boxes: card outline, radius 10.
    css += QStringLiteral(
               "QGroupBox { border: 1px solid %1; border-radius: 10px; margin-top: 14px;"
               " padding: 10px 8px 8px 8px; }\n"
               "QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left;"
               " left: 10px; padding: 0px 4px; color: %2; font-weight: 600; }\n")
               .arg(hex(c.border), hex(c.text));

    // Progress and sliders: accent fill on a border-colored track (spec §4). A bar without text
    // is the spec's 6 px track; a bar that shows text ("Stopping…", "%p%") keeps its height, with
    // the accent's text color over the filled part.
    css += QStringLiteral(
               "QProgressBar { background-color: %1; border: none; border-radius: 3px;"
               " text-align: center; color: %2; selection-color: %5; min-height: 6px; }\n"
               "QProgressBar[textVisible=\"false\"] { max-height: 6px; }\n"
               "QProgressBar::chunk { background-color: %3; border-radius: 3px; }\n"
               "QSlider::groove:horizontal { background: %1; height: 4px; border-radius: 2px; }\n"
               "QSlider::sub-page:horizontal { background: %3; border-radius: 2px; }\n"
               "QSlider::handle:horizontal { background: %4; border: 2px solid %3;"
               " width: 12px; height: 12px; margin: -6px 0px; border-radius: 8px; }\n"
               "QSlider::groove:vertical { background: %1; width: 4px; border-radius: 2px; }\n"
               "QSlider::add-page:vertical { background: %3; border-radius: 2px; }\n"
               "QSlider::handle:vertical { background: %4; border: 2px solid %3;"
               " width: 12px; height: 12px; margin: 0px -6px; border-radius: 8px; }\n")
               .arg(hex(c.border), hex(c.text), hex(c.accent), hex(c.surfaceRaised),
                    hex(c.accentText));

    return css;
}

/*! V2b — window regions: the ribbon tab strip, the ribbon row and its faces, dock titles and
 *  dock tabs, and the document tabs over the map (spec §3). @p fw is the keyboard-focus width. */
QString chromeRegionsSheet(const ThemeColors &c, int fw)
{
    QString css;

    // Tab strip: 38 px on the window color with a hairline along its bottom edge. The hairline is
    // the last pixel row of the strip's own background (a hard-stop gradient over the fixed
    // height), not a border: a border would sit outside the tab bar, under the current tab, while
    // the current tab reaches that row and covers it, so it joins the ribbon below.
    css += QStringLiteral(
               "QToolBar#toolBarTabStrip { border: none; padding: 0px; spacing: 2px;"
               " min-height: 38px; max-height: 38px; background: qlineargradient(x1: 0, y1: 0,"
               " x2: 0, y2: 1, stop: 0 %1, stop: 0.97 %1, stop: 0.974 %2, stop: 1 %2); }\n"
               "QToolBar#toolBarTabStrip QToolButton { border-radius: 8px; }\n")
               .arg(hex(c.surfaceWindow), hex(c.border));
    // Tabs 32 high (2 px top edge + 30) under a 6 px gap, 14 px sides. The current tab is raised,
    // outlined on three sides, with a 2 px accent top edge and semibold ink text.
    css += QStringLiteral(
               "QTabBar#compactToolbarTabBar::tab { color: %1; font-weight: 500;"
               " background: transparent; border: 1px solid transparent;"
               " border-top: 2px solid transparent; border-bottom: none;"
               " border-top-left-radius: 8px; border-top-right-radius: 8px;"
               " margin-top: 6px; padding: 0px 13px; height: 30px; }\n"
               "QTabBar#compactToolbarTabBar::tab:first { margin-left: 8px; }\n"
               "QTabBar#compactToolbarTabBar::tab:hover:!selected { color: %2; }\n"
               "QTabBar#compactToolbarTabBar::tab:selected { background: %3; color: %4;"
               " font-weight: 600; border-color: %5; border-top-color: %6; }\n")
               .arg(hex(c.hintText), hex(c.text), hex(c.surfaceRaised), hex(c.accentInk),
                    hex(c.border), hex(c.accent));

    // Ribbon row: raised, hairline below (the bars the tab controller mounts carry
    // ribbonBar=true). Large faces: radius 8, padding 7 / 6 / 0; stack rows: radius 7, padding
    // 0 / 8 (V3). Both boxes count the 1 px border, and a focused face trades padding for the
    // wider focus border so its contents do not move. A face that opens a menu shows a 10 px
    // chevron centered on its second label line (the face lays a one-line label out as two
    // lines); a split face opens its menu from a strip across its foot, around that chevron,
    // with no drop-down box beside it. Both measure from the border box, which focus leaves put.
    css += QStringLiteral(
               "QToolBar[ribbonBar=\"true\"] { background: %1; border: none;"
               " border-bottom: 1px solid %2; }\n"
               "openswmmvis--ui--RibbonGroup QToolButton { border-radius: 8px;"
               " padding: 6px 5px 0px 5px; }\n"
               "openswmmvis--ui--RibbonGroup QToolButton:focus { padding: %3px %4px 0px %4px; }\n"
               "openswmmvis--ui--RibbonGroup QToolButton::menu-indicator"
               " { subcontrol-origin: border; subcontrol-position: bottom center;"
               " width: 10px; height: 10px; bottom: 6px; }\n"
               "openswmmvis--ui--RibbonGroup QToolButton::menu-button { subcontrol-origin: border;"
               " position: absolute; top: 54px; left: 0px; right: 0px; bottom: 0px;"
               " border: none; background: transparent; }\n"
               "openswmmvis--ui--RibbonGroup QToolButton::menu-arrow"
               " { subcontrol-position: top center; width: 10px; height: 10px; top: 2px; }\n"
               "openswmmvis--ui--RibbonGroup QToolButton[ribbonStackRow=\"true\"]"
               " { border-radius: 7px; padding: 0px 7px; }\n"
               "openswmmvis--ui--RibbonGroup QToolButton[ribbonStackRow=\"true\"]:focus"
               " { padding: 0px %5px; }\n")
               .arg(hex(c.surfaceRaised), hex(c.border))
               .arg(7 - fw)
               .arg(6 - fw)
               .arg(8 - fw);

    // Docks: a raised title row with a hairline below; float and close are 24 px buttons with
    // 14 px glyphs (ChromeStyle::standardIcon; the 5 px around the glyph is
    // PM_DockWidgetTitleBarButtonMargin, as a padding here would leave an 8 px button no room
    // for it). Tabs of tabified docks sit above the panel (D7) in a 32 px row, each outlined and
    // rounded on top as the tabs of a tab widget are (owner, 2026-12-06: "so I know what tabs I
    // am clicking"): hint text on the window surface, the current one taller, raised, semibold
    // ink, open at the bottom so it joins the dock's title row.
    css += QStringLiteral(
               "QDockWidget { color: %1; }\n"
               "QDockWidget::title { background: %2; text-align: left; border: none;"
               " border-bottom: 1px solid %3; padding: 6px 4px 6px 9px; }\n"
               "QDockWidget::close-button, QDockWidget::float-button { background: transparent;"
               " border: none; border-radius: 6px; icon-size: 14px; }\n"
               "QDockWidget::close-button:hover, QDockWidget::float-button:hover"
               " { background: %4; }\n"
               "QMainWindow > QTabBar::tab { background: %7; color: %5; border: 1px solid %3;"
               " border-top-left-radius: 7px; border-top-right-radius: 7px; margin-top: 4px;"
               " margin-right: 2px; padding: 0px 9px; height: 26px; }\n"
               "QMainWindow > QTabBar::tab:hover:!selected { color: %1; }\n"
               "QMainWindow > QTabBar::tab:selected { background: %2; color: %6; font-weight: 600;"
               " border-bottom-color: %2; margin-top: 0px; height: 30px; }\n")
               .arg(hex(c.text), hex(c.surfaceRaised), hex(c.border), hex(c.accentSoft),
                    hex(c.hintText), hex(c.accentInk), hex(c.surfaceWindow));

    // Document tabs over the map: 27 px tabs (radius 7 on top) under a 5 px gap; the current tab
    // is raised and outlined so it joins the map page below it.
    css += QStringLiteral(
               "QMdiArea QTabBar::tab { color: %1; background: transparent;"
               " border: 1px solid transparent; border-bottom: none;"
               " border-top-left-radius: 7px; border-top-right-radius: 7px;"
               " margin-top: 5px; padding: 0px 8px 0px 12px; height: 26px; }\n"
               "QMdiArea QTabBar::tab:hover:!selected { color: %2; }\n"
               "QMdiArea QTabBar::tab:selected { background: %3; color: %2; font-weight: 600;"
               " border-color: %4; }\n")
               .arg(hex(c.hintText), hex(c.text), hex(c.surfaceRaised), hex(c.border));
    return css;
}

/*! V2c — the status bar: an ink bar in both schemes (D5). Captions are muted, values white and
 *  semibold (the host sets the fixed-width font of the coordinates); combo boxes are chips
 *  (drawn by the proxy). */
QString statusBarSheet(const ThemeColors &c)
{
    const QColor white = paperWhite(c);
    QString css;
    css += QStringLiteral(
               "QStatusBar { background: %1; color: %2; min-height: 28px; }\n"
               "QStatusBar::item { border: none; }\n"
               "QStatusBar QLabel { color: %2; background: transparent; }\n"
               "QStatusBar QLabel[chromeValue=\"true\"] { color: %3; font-weight: 600; }\n"
               // The read-only and focus selectors outrank the shared line-edit rules, which
               // would otherwise box the coordinates field.
               "QStatusBar QLineEdit, QStatusBar QLineEdit[readOnly=\"true\"],"
               " QStatusBar QLineEdit:focus { background: transparent; border: none; color: %3;"
               " padding: 0px; min-height: 0px; }\n"
               "QStatusBar QComboBox, QStatusBar QComboBox QLineEdit { color: %3; }\n"
               "QStatusBar QComboBox { min-height: 20px; max-height: 20px; }\n")
               .arg(hex(c.barSurface), hex(c.barText), hex(white));
    // Chips: white at 9 % (16 % on hover), radius 6, 20 px; separators white at 16 %.
    css += QStringLiteral(
               "QStatusBar QToolButton { background: %1; color: %2; border: none;"
               " border-radius: 6px; padding: 0px 8px; min-height: 20px; max-height: 20px; }\n"
               "QStatusBar QToolButton:hover { background: %3; }\n"
               "QStatusBar QFrame[frameShape=\"5\"] { background: %3; border: none;"
               " min-width: 1px; max-width: 1px; min-height: 14px; max-height: 14px; }\n")
               .arg(rgba(white, 0.09), hex(white), rgba(white, 0.16));
    // The ink bar is the main window's (spec section 3); a status bar inside a dialog (the data
    // object editors) keeps the dialog surface and the text color.
    css += QStringLiteral("QDialog QStatusBar { background: transparent; color: %1;"
                          " min-height: 0px; }\n"
                          "QDialog QStatusBar QLabel { color: %1; }\n")
               .arg(hex(c.text));
    return css;
}

/*! V2d — menus, tooltips, scroll bars, headers and item views; selection is the soft fill with
 *  ink text (D8). */
QString popupsAndViewsSheet(const ThemeColors &c)
{
    QString css;
    // Menu bar (Windows and Linux; macOS keeps its native one) and popup menus: raised card,
    // radius 10, hairline; rows radius 6 with the soft accent on hover.
    css += QStringLiteral(
               "QMenuBar { background: %1; color: %2; }\n"
               "QMenuBar::item { background: transparent; padding: 4px 9px; border-radius: 6px; }\n"
               "QMenuBar::item:selected { background: %3; }\n"
               "QMenu { background: %4; color: %2; border: 1px solid %5; border-radius: 10px;"
               " padding: 4px; }\n"
               "QMenu::item { background: transparent; padding: 5px 24px 5px 8px;"
               " border-radius: 6px; }\n"
               "QMenu::item:selected { background: %3; color: %2; }\n"
               "QMenu::item:disabled { color: %6; }\n"
               "QMenu::separator { height: 1px; background: %5; margin: 4px 6px; }\n")
               .arg(hex(c.surfaceWindow), hex(c.text), hex(c.accentSoft), hex(c.surfaceRaised),
                    hex(c.border), rgba(c.text, kDisabledShare));
    // Tooltips: the status bar's ink with white text, radius 6.
    css += QStringLiteral("QToolTip { background: %1; color: %2; border: none; border-radius: 6px;"
                          " padding: 4px 8px; }\n")
               .arg(hex(c.barSurface), hex(paperWhite(c)));
    // Scroll bars: a 12 px track with no arrows; the handle is hint text at 45 %, solid on hover.
    css += QStringLiteral(
               "QScrollBar:vertical { background: transparent; width: 12px; margin: 0px; }\n"
               "QScrollBar:horizontal { background: transparent; height: 12px; margin: 0px; }\n"
               "QScrollBar::handle { background: %1; border-radius: 4px; margin: 2px; }\n"
               "QScrollBar::handle:vertical { min-height: 28px; }\n"
               "QScrollBar::handle:horizontal { min-width: 28px; }\n"
               "QScrollBar::handle:hover, QScrollBar::handle:pressed { background: %2; }\n"
               "QScrollBar::add-line, QScrollBar::sub-line { width: 0px; height: 0px;"
               " border: none; background: none; }\n"
               "QScrollBar::add-page, QScrollBar::sub-page { background: none; }\n")
               .arg(rgba(c.hintText, 0.45), hex(c.hintText));
    // Headers on the window color, semibold, hairline below; tables rule rows with hairlines. The
    // attribute table draws no grid and rules each row below instead (spec §3, Attribute table).
    css += QStringLiteral(
               "QHeaderView { background: %1; border: none; }\n"
               "QHeaderView::section { background: %1; color: %2; font-weight: 600; border: none;"
               " border-bottom: 1px solid %3; padding: 4px 8px; }\n"
               "QTableView { gridline-color: %3; }\n"
               "QTableView#attributeTableView::item { border-bottom: 1px solid %3; }\n")
               .arg(hex(c.surfaceWindow), hex(c.text), hex(c.border));
    // Tree and list rows: soft accent on hover, selection fill with its text, both radius 6. No rule
    // for the plain state: one there (even a radius alone) would paint every row itself and drop the
    // row's own color from the model (property-browser group rows, data colors).
    css += QStringLiteral(
               "QTreeView::item:hover, QListView::item:hover { background: %1;"
               " border-radius: 6px; }\n"
               "QTreeView::item:selected, QListView::item:selected { background: %2; color: %3;"
               " border-radius: 6px; }\n")
               .arg(hex(c.accentSoft), hex(c.selectionFill), hex(c.selectionText));
    // An editor open in a view covers its cell: views paint the cell beneath it, so the bare
    // (transparent) line edits of the shared rules would show the cell's text through.
    css += QStringLiteral("QAbstractItemView QLineEdit, QAbstractItemView QLineEdit[frame=\"false\"]"
                          " { background-color: %1; }\n")
               .arg(hex(c.surfaceRaised));
    // A push button open in a view (a cell's "summary — Edit…" button, the property grid's reset
    // button) gets the row's height, the text height plus a few pixels: the 28 px button above was
    // cut off there. In a view it has no vertical padding or minimum, and focus colors its 1 px
    // border instead of widening it (as the bare in-cell line edits, the current row shows where
    // focus is), so the text keeps its height in every scheme. The property grid's reset button
    // (QPropertyModel's editor wrapper) is 20 px wide around a 16 px icon: no padding at all.
    // ChromeStyle::polish sets the property: a "QAbstractItemView QPushButton" selector follows
    // QObject parents across windows and also matched the buttons of a dialog opened from a cell.
    css += QStringLiteral("QPushButton[%2=\"true\"] { padding: 0px 8px; min-height: 0px; }\n"
                          "QPushButton[%2=\"true\"]:focus { border: 1px solid %1;"
                          " padding: 0px 8px; }\n"
                          "QBasePropertyItemEditor > QPushButton[%2=\"true\"],"
                          " QBasePropertyItemEditor > QPushButton[%2=\"true\"]:focus"
                          " { padding: 0px; }\n")
               .arg(hex(c.focusRing), QLatin1StringView(kInItemViewProperty));
    return css;
}

} // namespace

QString chromeStyleSheet(const ThemeColors &c, bool highContrast)
{
    const int fw = highContrast ? 3 : 2; // focus outline width (spec §1)
    return sharedControlsSheet(c, fw) + chromeRegionsSheet(c, fw) + statusBarSheet(c) +
           popupsAndViewsSheet(c);
}

QIcon contextualTabFlagIcon()
{
    return QIcon(new FlagDotEngine);
}

// ── ChromeStyle ───────────────────────────────────────────────────────────────────────────

ChromeStyle::ChromeStyle(QStyle *base) : QProxyStyle(base) {}

void ChromeStyle::drawPrimitive(PrimitiveElement element, const QStyleOption *option,
                                QPainter *painter, const QWidget *widget) const
{
    const ThemeColors &c = tokens();
    const bool enabled = option->state & State_Enabled;
    const auto muted = [enabled](QColor color) {
        if (!enabled)
            color.setAlphaF(color.alphaF() * kDisabledShare);
        return color;
    };

    switch (element) {
    case PE_IndicatorCheckBox:
    case PE_IndicatorItemViewItemCheck: {
        const bool on = option->state & State_On;
        const bool partial = option->state & State_NoChange;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        if (element == PE_IndicatorCheckBox && isToggle(widget)) {
            // 30 x 16 switch, 12 px knob: on = accent, off = control border (spec §4).
            const QRectF track = QRectF(option->rect).adjusted(0.5, 0.5, -0.5, -0.5);
            painter->setPen(Qt::NoPen);
            painter->setBrush(muted(on ? c.accent : c.controlBorder));
            painter->drawRoundedRect(track, track.height() / 2, track.height() / 2);
            const qreal knob = track.height() - 4;
            const qreal x = on ? track.right() - 2 - knob : track.left() + 2;
            painter->setBrush(muted(paperWhite(c)));
            painter->drawEllipse(QRectF(x, track.top() + 2, knob, knob));
            painter->restore();
            return;
        }
        // The exact center: QRect::center() rounds down, which moved the box 1 px up and left,
        // out of the check box's own widget (its left and top edges were clipped).
        const qreal edge = qMin(option->rect.width(), option->rect.height());
        const QRectF square =
            QRectF(QPointF(0, 0), QSizeF(edge, edge))
                .translated(QRectF(option->rect).center() - QPointF(edge, edge) / 2);
        const QRectF box = square.adjusted(0.5, 0.5, -0.5, -0.5);
        // Keyboard focus is a border inside the box (spec 4.3 note 10): the box fills the
        // indicator, so a ring outside it was clipped by the check box's own widget.
        const bool focus = (option->state & State_HasFocus) && element == PE_IndicatorCheckBox;
        const qreal ring = focusWidth();
        const QRectF focusBox = square.adjusted(ring / 2, ring / 2, -ring / 2, -ring / 2);
        if (on || partial) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(muted(c.accent));
            painter->drawRoundedRect(box, 4, 4);
            QPen mark(muted(c.accentText), qMax<qreal>(1.5, edge / 9.0), Qt::SolidLine,
                      Qt::RoundCap, Qt::RoundJoin);
            painter->setPen(mark);
            const QPointF o = box.topLeft();
            const qreal s = box.width();
            if (partial) {
                painter->drawLine(o + QPointF(s * 0.28, s * 0.5), o + QPointF(s * 0.72, s * 0.5));
            } else {
                QPainterPath tick;
                tick.moveTo(o + QPointF(s * 0.26, s * 0.52));
                tick.lineTo(o + QPointF(s * 0.43, s * 0.68));
                tick.lineTo(o + QPointF(s * 0.75, s * 0.33));
                painter->drawPath(tick);
            }
            if (focus) {
                // A light line between the ring and the fill keeps the ring apart from it.
                painter->setBrush(Qt::NoBrush);
                painter->setPen(QPen(c.accentText, 1));
                const qreal gap = ring + 0.5;
                painter->drawRoundedRect(square.adjusted(gap, gap, -gap, -gap), 3, 3);
                painter->setPen(QPen(c.focusRing, ring));
                painter->drawRoundedRect(focusBox, 4, 4);
            }
        } else if (focus) {
            painter->setPen(QPen(c.focusRing, ring));
            painter->setBrush(enabled ? c.surfaceRaised : c.surfaceWindow);
            painter->drawRoundedRect(focusBox, 4, 4);
        } else {
            painter->setPen(QPen(muted(c.controlBorder), 1));
            painter->setBrush(enabled ? c.surfaceRaised : c.surfaceWindow);
            painter->drawRoundedRect(box, 4, 4);
        }
        painter->restore();
        return;
    }
    case PE_IndicatorRadioButton: {
        const bool on = option->state & State_On;
        const qreal edge = qMin(option->rect.width(), option->rect.height());
        // The exact center (QRect::center() rounds down: the circle lost its left and top), and
        // keyboard focus as the circle's own border, as for the check box.
        const QRectF square =
            QRectF(QPointF(0, 0), QSizeF(edge, edge))
                .translated(QRectF(option->rect).center() - QPointF(edge, edge) / 2);
        const bool focus = option->state & State_HasFocus;
        const qreal width = focus ? qreal(focusWidth()) : on ? 1.5 : 1.0;
        const QRectF ring = square.adjusted(focus ? width / 2 : 0.75, focus ? width / 2 : 0.75,
                                            focus ? -width / 2 : -0.75, focus ? -width / 2 : -0.75);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setBrush(enabled ? c.surfaceRaised : c.surfaceWindow);
        painter->setPen(QPen(focus ? c.focusRing : muted(on ? c.accent : c.controlBorder), width));
        painter->drawEllipse(ring);
        if (on) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(muted(c.accent));
            const qreal dot = edge * 6.0 / 14.0;
            painter->drawEllipse(QRectF(ring.center() - QPointF(dot, dot) / 2, QSizeF(dot, dot)));
        }
        painter->restore();
        return;
    }
    case PE_IndicatorArrowDown:
    case PE_IndicatorArrowUp:
    case PE_IndicatorArrowLeft:
    case PE_IndicatorArrowRight: {
        const Qt::ArrowType arrow = element == PE_IndicatorArrowUp     ? Qt::UpArrow
                                    : element == PE_IndicatorArrowLeft  ? Qt::LeftArrow
                                    : element == PE_IndicatorArrowRight ? Qt::RightArrow
                                                                        : Qt::DownArrow;
        const QColor color = option->palette.color(enabled ? QPalette::Active : QPalette::Disabled,
                                                   QPalette::ButtonText);
        const qreal s = qMin<qreal>(qMin(option->rect.width(), option->rect.height()), 16);
        drawChevron(painter,
                    QRectF(QPointF(0, 0), QSizeF(s, s)).translated(QRectF(option->rect).center() -
                                                                    QPointF(s, s) / 2),
                    arrow, color);
        return;
    }
    case PE_IndicatorBranch: {
        // Tree chevrons: 12 px, hint text, no connector lines (spec §3, Docks).
        if (!(option->state & State_Children))
            return;
        const qreal s = 12;
        const QRectF r = QRectF(QPointF(0, 0), QSizeF(s, s))
                             .translated(QRectF(option->rect).center() - QPointF(s, s) / 2);
        drawChevron(painter, r.adjusted(-2, -2, 2, 2),
                    (option->state & State_Open) ? Qt::DownArrow : Qt::RightArrow,
                    muted(c.hintText));
        return;
    }
    case PE_PanelLineEdit:
        // The line edit inside a combo box or spin box: the field (fill included) is drawn by
        // CC_ComboBox / CC_SpinBox below, so its own Base fill would cover the error and disabled
        // fills. Fusion leaves this panel to QCommonStyle, which fills Base.
        if (widget && (qobject_cast<const QComboBox *>(widget->parentWidget()) ||
                       qobject_cast<const QAbstractSpinBox *>(widget->parentWidget())))
            return;
        break;
    case PE_IndicatorHeaderArrow: {
        // Sort indicator: a 10 px chevron in hint text, pointing the way Fusion points it.
        const auto *header = qstyleoption_cast<const QStyleOptionHeader *>(option);
        if (!header || header->sortIndicator == QStyleOptionHeader::None)
            return;
        const qreal s = 10;
        drawChevron(painter,
                    QRectF(QPointF(0, 0), QSizeF(s, s))
                        .translated(QRectF(option->rect).center() - QPointF(s, s) / 2),
                    header->sortIndicator == QStyleOptionHeader::SortUp ? Qt::UpArrow
                                                                        : Qt::DownArrow,
                    muted(c.hintText));
        return;
    }
    case PE_IndicatorTabClose: {
        // 11 px close glyph in a 16 px button; hover fills the button (spec §3, Document tabs).
        const QRectF r = QRectF(option->rect);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        if ((option->state & State_MouseOver) && enabled) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(c.accentSoft);
            painter->drawRoundedRect(r.adjusted(1, 1, -1, -1), 4, 4);
        }
        painter->restore();
        const qreal g = 11.0 * 24.0 / 12.0; // the 24 px drawing's 12 px cross shown 11 px wide
        paintGlyph(painter, QRectF(r.center() - QPointF(g, g) / 2, QSizeF(g, g)), Glyph::Close,
                   muted((option->state & State_MouseOver) ? c.text : c.hintText));
        return;
    }
    default:
        break;
    }
    QProxyStyle::drawPrimitive(element, option, painter, widget);
}

void ChromeStyle::drawComplexControl(ComplexControl control, const QStyleOptionComplex *option,
                                     QPainter *painter, const QWidget *widget) const
{
    if (control == CC_ComboBox) {
        if (const auto *combo = qstyleoption_cast<const QStyleOptionComboBox *>(option)) {
            if (combo->frame && (combo->subControls & SC_ComboBoxFrame))
                drawFieldFrame(painter, option, widget);
            if (combo->subControls & SC_ComboBoxArrow) {
                const QRect arrow = subControlRect(CC_ComboBox, option, SC_ComboBoxArrow, widget);
                const bool onBar = widget && widget->property("chromeChip").toBool();
                QColor color = onBar ? paperWhite(tokens()) : tokens().text;
                if (!(option->state & State_Enabled))
                    color.setAlphaF(kDisabledShare);
                drawChevron(painter,
                            QRectF(QPointF(0, 0), QSizeF(14, 14))
                                .translated(QRectF(arrow).center() - QPointF(7, 7)),
                            Qt::DownArrow, color);
            }
            return;
        }
    }
    if (control == CC_SpinBox) {
        if (const auto *spin = qstyleoption_cast<const QStyleOptionSpinBox *>(option)) {
            if (spin->frame && (spin->subControls & SC_SpinBoxFrame))
                drawFieldFrame(painter, option, widget);
            // A frameless spin box open as an editor in a view covers its cell: the view paints
            // the cell beneath it and the bare inner line edit is transparent.
            if (!spin->frame && widget && widget->parentWidget() &&
                qobject_cast<const QAbstractItemView *>(widget->parentWidget()->parentWidget()))
                painter->fillRect(option->rect, option->palette.base());
            const ThemeColors &c = tokens();
            for (const auto &[part, enabledFlag, arrow] :
                 {std::tuple{SC_SpinBoxUp, QAbstractSpinBox::StepUpEnabled, Qt::UpArrow},
                  std::tuple{SC_SpinBoxDown, QAbstractSpinBox::StepDownEnabled,
                             Qt::DownArrow}}) {
                if (!(spin->subControls & part) || spin->buttonSymbols == QAbstractSpinBox::NoButtons)
                    continue;
                const QRect r = subControlRect(CC_SpinBox, option, part, widget);
                const bool live = (option->state & State_Enabled) &&
                                  (spin->stepEnabled & enabledFlag);
                if (live && (spin->activeSubControls & part) && (option->state & State_MouseOver)) {
                    painter->save();
                    painter->setRenderHint(QPainter::Antialiasing);
                    painter->setPen(Qt::NoPen);
                    painter->setBrush(c.accentSoft);
                    painter->drawRoundedRect(QRectF(r).adjusted(1, 1, -2, -1), 4, 4);
                    painter->restore();
                }
                QColor color = c.hintText;
                if (!live)
                    color.setAlphaF(kDisabledShare);
                const qreal s = qMin<qreal>(qMin(r.width(), r.height()) + 4, 14);
                drawChevron(painter,
                            QRectF(QPointF(0, 0), QSizeF(s, s))
                                .translated(QRectF(r).center() - QPointF(s, s) / 2),
                            arrow, color);
            }
            return;
        }
    }
    QProxyStyle::drawComplexControl(control, option, painter, widget);
}

int ChromeStyle::pixelMetric(PixelMetric metric, const QStyleOption *option,
                             const QWidget *widget) const
{
    switch (metric) {
    case PM_IndicatorWidth:
        return isToggle(widget) ? 30 : 14;
    case PM_IndicatorHeight:
        return isToggle(widget) ? 16 : 14;
    case PM_ExclusiveIndicatorWidth:
    case PM_ExclusiveIndicatorHeight:
        return 14;
    case PM_DockWidgetTitleBarButtonMargin:
        // Qt sizes a dock title button as twice this plus the glyph (QDockWidgetTitleButton), so
        // the 5 px around the 14 px glyph live here, not in the sheet's padding, which that size
        // does not count: 24 px buttons (V2b).
        return 5;
    default:
        break;
    }
    return QProxyStyle::pixelMetric(metric, option, widget);
}

int ChromeStyle::styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                           QStyleHintReturn *returnData) const
{
    if (hint == SH_DockWidget_ButtonsHaveFrame)
        return 0;
    return QProxyStyle::styleHint(hint, option, widget, returnData);
}

QIcon ChromeStyle::standardIcon(StandardPixmap standardIcon, const QStyleOption *option,
                                const QWidget *widget) const
{
    switch (standardIcon) {
    case SP_TitleBarCloseButton:
    case SP_DockWidgetCloseButton:
    case SP_LineEditClearButton:
        return QIcon(new GlyphIconEngine(Glyph::Close));
    case SP_TitleBarNormalButton:
        return QIcon(new GlyphIconEngine(Glyph::Float));
    default:
        break;
    }
    return QProxyStyle::standardIcon(standardIcon, option, widget);
}

QPixmap ChromeStyle::generatedIconPixmap(QIcon::Mode iconMode, const QPixmap &pixmap,
                                         const QStyleOption *option) const
{
    // The base style tints a selected icon with Highlight. Since the soft selection (D8) that is
    // the pale selection fill, so a light shape vanishes into its selected row; tint with the
    // accent, as before.
    if (iconMode == QIcon::Selected && option) {
        QStyleOption accented(*option);
        accented.palette.setColor(QPalette::Normal, QPalette::Highlight,
                                  option->palette.color(QPalette::Normal, QPalette::Accent));
        return QProxyStyle::generatedIconPixmap(iconMode, pixmap, &accented);
    }
    return QProxyStyle::generatedIconPixmap(iconMode, pixmap, option);
}

void ChromeStyle::polish(QWidget *widget)
{
    // Rounded popups (radius 10 menus, radius 6 tooltips) need a translucent window, or the
    // corners outside the radius show the window color. Must precede the native window.
    if (widget && (qobject_cast<QMenu *>(widget) || widget->inherits("QTipLabel")) &&
        !widget->testAttribute(Qt::WA_WState_Created))
        widget->setAttribute(Qt::WA_TranslucentBackground);
    // A push button an item view holds in its own window, for the sheet's in-view button rule.
    // The walk stops at the window: a dialog opened from a cell is the cell button's child.
    // QStyleSheetStyle polishes the base style first and widgets are repolished when reparented,
    // so the sheet reads the current value.
    if (qobject_cast<QPushButton *>(widget)) {
        bool inItemView = false;
        for (const QWidget *w = widget->parentWidget(); w; w = w->parentWidget()) {
            if (qobject_cast<const QAbstractItemView *>(w)) {
                inItemView = true;
                break;
            }
            if (w->isWindow())
                break;
        }
        if (inItemView || widget->property(kInItemViewProperty).isValid())
            widget->setProperty(kInItemViewProperty, inItemView);
    }
    QProxyStyle::polish(widget);
}

} // namespace openswmmvis::ui
