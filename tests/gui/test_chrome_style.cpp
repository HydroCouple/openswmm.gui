// Interface modernization V2 — the generated chrome stylesheet (ui/theme/chromestyle.h): it
// parses, every color in it is a token of its scheme, light and dark differ, high contrast widens
// the keyboard-focus outline to 3 px, ThemeManager installs it, and each region the plan's V2
// steps style has its rules. Optionally writes a control gallery per scheme for visual review.

/**
 * @file      test_chrome_style.cpp
 * @brief     Tests for the token-generated chrome stylesheet and the ChromeStyle proxy.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QtTest/QtTest>

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QFormLayout>
#include <QFile>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMainWindow>
#include <QMenu>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSlider>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QStatusBar>
#include <QStyleFactory>
#include <QToolBar>
#include <QStyleOptionButton>
#include <QStyleOptionComboBox>
#include <QStyleOptionToolButton>
#include <QTabBar>
#include <QTimeZone>
#include <QTabWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>
#include <tuple>

#include "ui/delegates/datetimedelegate.h"
#include "ui/theme/chromestyle.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"
#include "ui/toolbars/ribbongroup.h"
#include "ui/toolbars/ribbonsplitbutton.h"

using openswmmvis::ui::chromeStyleSheet;
using openswmmvis::ui::ChromeStyle;
using openswmmvis::ui::ThemeColors;
using openswmmvis::ui::ThemeManager;

namespace
{

/*! Every QColor field of @p c (ThemeColors holds QColor members only). */
QList<QColor> tokenList(const ThemeColors &c)
{
    static_assert(sizeof(ThemeColors) % sizeof(QColor) == 0, "ThemeColors holds QColor only");
    const auto *first = reinterpret_cast<const QColor *>(&c);
    return QList<QColor>(first, first + sizeof(ThemeColors) / sizeof(QColor));
}

/*! The four token sets with their names and contrast flags. */
struct Scheme {
    const char *name;
    const ThemeColors &colors;
    bool highContrast;
};
QList<Scheme> schemes()
{
    using namespace openswmmvis::ui;
    return {{"light", lightColors(), false},
            {"dark", darkColors(), false},
            {"hc-light", highContrastLightColors(), true},
            {"hc-dark", highContrastDarkColors(), true}};
}

/*! Warnings collected while a stylesheet is parsed. */
QStringList g_warnings;
void collectWarnings(QtMsgType type, const QMessageLogContext &, const QString &message)
{
    if (type == QtWarningMsg || type == QtCriticalMsg)
        g_warnings << message;
}

/*! Opens blank, frameless editors as views do: a line edit in column 0, a spin box without
 *  buttons (as the run status dock's read-only date editors) in column 1. */
class BlankEditorDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &,
                          const QModelIndex &index) const override
    {
        if (index.column() == 0) {
            auto *edit = new QLineEdit(parent);
            edit->setFrame(false);
            return edit;
        }
        auto *spin = new QSpinBox(parent);
        spin->setFrame(false);
        spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
        spin->setSpecialValueText(QStringLiteral(" "));
        return spin;
    }
    void setEditorData(QWidget *, const QModelIndex &) const override {}
};

/*! Opens button editors as the Properties grid's compound cells do: a bare push button in
 *  column 0, a push button wrapped in a widget with a layout (the "summary — Edit…" editors) in
 *  column 1. Rows are the text height plus 4, as the grid's (QPropertyItemDelegate). */
class ButtonEditorDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        return QStyledItemDelegate::sizeHint(option, index) + QSize(0, 4);
    }
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &,
                          const QModelIndex &index) const override
    {
        if (index.column() == 0)
            return new QPushButton(QStringLiteral("Edit\u2026"), parent);
        auto *wrapper = new QWidget(parent);
        auto *layout = new QHBoxLayout(wrapper);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *button = new QPushButton(QStringLiteral("CIRCULAR (0.2) \u2014 Edit\u2026"), wrapper);
        layout->addWidget(button);
        wrapper->setFocusProxy(button);
        return wrapper;
    }
    void setEditorData(QWidget *, const QModelIndex &) const override {}
};

/** @brief Text pixels in @p area (viewport coordinates) of @p view: pixels clearly off the
 *  background sampled at @p backgroundAt. Glyphs are antialiased, so an exact match with the text
 *  color undercounts them. */
int inkIn(QAbstractItemView &view, const QRect &area, const QPoint &backgroundAt)
{
    const QImage image = view.viewport()->grab().toImage();
    const qreal dpr = image.devicePixelRatio();
    const QRect pixels(area.topLeft() * dpr, area.size() * dpr);
    const int background = qGray(image.pixel(backgroundAt * dpr));
    int ink = 0;
    for (int y = pixels.top(); y <= pixels.bottom(); ++y)
        for (int x = pixels.left(); x <= pixels.right(); ++x)
            ink += qAbs(qGray(image.pixel(x, y)) - background) > 60 ? 1 : 0;
    return ink;
}

} // namespace

class TestChromeStyle : public QObject
{
    Q_OBJECT

private slots:
    void cleanup();

    void sheetParses();
    void sheetUsesOnlyTokenColors();
    void lightAndDarkDiffer();
    void highContrastWidensFocus();
    void themeManagerInstallsTheSheet();
    void sharedControlsAreStyled();
    void regionsAreStyled();
    void errorFieldShowsTheErrorWithoutABox();
    void statusBarIsAnInkBar();
    void statusBarFieldShowsTheBar();
    void statusBarChipsShowTheirText();
    void dialogStatusBarsKeepTheDialogSurface();
    void popupsAndViewsAreStyled();
    void rowColorsFromTheModelSurviveTheSheet();
    void selectedIconsAreTintedWithTheAccent();
    void editorsInItemViewsHideTheCellBeneath();
    void buttonsInItemViewsFitTheirRow();
    void dialogsOpenedFromACellKeepTheirButtons();
    void readOnlyDateCellsShowOneDate();
    void primaryPropertyFillsTheButton();
    void ribbonMenuFacesShowTheChevronUnderTheLabel();
    void toolbarSplitButtonsShowNoDarkMenuSegment();
    void autoSizedColumnsFitTheirSemiboldHeaders();
    void dockTitleButtonsAndTabsAreVisible();
    void checkAndRadioIndicatorsAreWhole();
    void writeGallery();
};

void TestChromeStyle::cleanup()
{
    qApp->setStyleSheet(QString());
    ThemeManager::instance()->setMode(ThemeManager::Mode::System);
    ThemeManager::instance()->setContrastPreference(ThemeManager::Preference::Automatic);
}

/** @brief Polishing widgets under each sheet logs no stylesheet parse warning. */
void TestChromeStyle::sheetParses()
{
    for (const Scheme &scheme : schemes()) {
        g_warnings.clear();
        const QtMessageHandler previous = qInstallMessageHandler(collectWarnings);
        qApp->setStyleSheet(chromeStyleSheet(scheme.colors, scheme.highContrast));
        QWidget host;
        auto *layout = new QVBoxLayout(&host);
        layout->addWidget(new QPushButton(QStringLiteral("Apply")));
        layout->addWidget(new QLineEdit);
        layout->addWidget(new QComboBox);
        layout->addWidget(new QTabBar);
        layout->addWidget(new QTreeWidget);
        host.ensurePolished();
        for (QWidget *child : host.findChildren<QWidget *>())
            child->ensurePolished();
        qInstallMessageHandler(previous);
        const QStringList parse = g_warnings.filter(QStringLiteral("parse"), Qt::CaseInsensitive);
        QVERIFY2(parse.isEmpty(), qPrintable(QStringLiteral("%1: %2").arg(
                                      QLatin1String(scheme.name), parse.join(QLatin1Char('\n')))));
    }
}

/** @brief Every #rrggbb and rgba() in the sheet is one of the scheme's tokens; no named colors. */
void TestChromeStyle::sheetUsesOnlyTokenColors()
{
    static const QRegularExpression hexColor(QStringLiteral("#[0-9a-fA-F]{3,8}\\b"));
    static const QRegularExpression rgbaColor(
        QStringLiteral("rgba?\\(\\s*(\\d+)\\s*,\\s*(\\d+)\\s*,\\s*(\\d+)"));
    static const QRegularExpression named(
        QStringLiteral(":\\s*(white|black|red|green|blue|gray|grey|yellow)\\b"),
        QRegularExpression::CaseInsensitiveOption);
    for (const Scheme &scheme : schemes()) {
        const QString css = chromeStyleSheet(scheme.colors, scheme.highContrast);
        QSet<QRgb> allowed;
        for (const QColor &token : tokenList(scheme.colors))
            allowed.insert(token.rgb());
        QStringList foreign;
        for (auto it = hexColor.globalMatch(css); it.hasNext();) {
            const QString text = it.next().captured(0);
            if (!allowed.contains(QColor(text).rgb()))
                foreign << text;
        }
        for (auto it = rgbaColor.globalMatch(css); it.hasNext();) {
            const auto match = it.next();
            const QColor color(match.captured(1).toInt(), match.captured(2).toInt(),
                               match.captured(3).toInt());
            if (!allowed.contains(color.rgb()))
                foreign << match.captured(0);
        }
        for (auto it = named.globalMatch(css); it.hasNext();)
            foreign << it.next().captured(0);
        QVERIFY2(foreign.isEmpty(),
                 qPrintable(QStringLiteral("%1 uses colors that are not tokens: %2")
                                .arg(QLatin1String(scheme.name), foreign.join(QStringLiteral(", ")))));
    }
}

/** @brief The light and dark sheets are different text. */
void TestChromeStyle::lightAndDarkDiffer()
{
    using namespace openswmmvis::ui;
    QVERIFY(chromeStyleSheet(lightColors(), false) != chromeStyleSheet(darkColors(), false));
    QVERIFY(chromeStyleSheet(highContrastLightColors(), true) !=
            chromeStyleSheet(highContrastDarkColors(), true));
}

/** @brief Focus outlines are 2 px, and 3 px with high contrast (review A-21). */
void TestChromeStyle::highContrastWidensFocus()
{
    for (const Scheme &scheme : schemes()) {
        const QString css = chromeStyleSheet(scheme.colors, scheme.highContrast);
        const QString ring = scheme.colors.focusRing.name(QColor::HexRgb);
        const int width = scheme.highContrast ? 3 : 2;
        const int other = scheme.highContrast ? 2 : 3;
        // Outlined views and tabs, and every boxed control's focus border.
        for (const QString &rule :
             {QStringLiteral("outline: %1px solid %2"), QStringLiteral(":focus { border: %1px solid %2")}) {
            QVERIFY2(css.contains(rule.arg(width).arg(ring)), qPrintable(rule.arg(width).arg(ring)));
            QVERIFY2(!css.contains(rule.arg(other).arg(ring)), qPrintable(rule.arg(other).arg(ring)));
        }
    }
}

/** @brief ThemeManager::apply() installs exactly the generated sheet for the effective scheme. */
void TestChromeStyle::themeManagerInstallsTheSheet()
{
    auto *theme = ThemeManager::instance();
    theme->setContrastPreference(ThemeManager::Preference::Off);
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        theme->setMode(mode);
        theme->apply();
        QCOMPARE(qApp->styleSheet(), chromeStyleSheet(theme->colors(), false));
    }
    theme->setContrastPreference(ThemeManager::Preference::On);
    theme->apply();
    QCOMPARE(qApp->styleSheet(), chromeStyleSheet(theme->colors(), true));
}

/** @brief V2a: buttons, line edits, group boxes, progress bars and sliders carry token rules;
 *  combo boxes and spin boxes carry none (ChromeStyle draws them whole). */
void TestChromeStyle::sharedControlsAreStyled()
{
    const QString css = chromeStyleSheet(openswmmvis::ui::lightColors(), false);
    for (const char *selector :
         {"QPushButton {", "QPushButton:default, QPushButton[chromePrimary=\"true\"] {",
          "QPushButton:disabled {", "QToolButton {",
          "QLineEdit {", "QLineEdit:focus {", "QGroupBox {", "QProgressBar::chunk {",
          "QSlider::handle:horizontal {"})
        QVERIFY2(css.contains(QLatin1String(selector)), selector);
    static const QRegularExpression boxedField(
        QStringLiteral("(^|[\\n,}])\\s*(QComboBox|QAbstractSpinBox|QSpinBox|QDoubleSpinBox)"
                       "(:[a-z-]+)*\\s*[{,]"));
    QVERIFY2(!boxedField.match(css).hasMatch(),
             "a stylesheet box on a combo or spin box makes Qt draw Windows-style arrows");
}

/** @brief V2b: the tab strip, its tabs, the ribbon row, dock titles, dock tabs and document tabs
 *  each have their rules; the current ribbon tab carries the accent top edge, and the strip's
 *  hairline is drawn in the border token. */
void TestChromeStyle::regionsAreStyled()
{
    const ThemeColors &c = openswmmvis::ui::lightColors();
    const QString css = chromeStyleSheet(c, false);
    for (const char *selector :
         {"QToolBar#toolBarTabStrip {", "QTabBar#compactToolbarTabBar::tab {",
          "QTabBar#compactToolbarTabBar::tab:selected {", "QToolBar[ribbonBar=\"true\"] {",
          "QDockWidget::title {", "QMainWindow > QTabBar::tab {",
          "QMainWindow > QTabBar::tab:selected {", "QMdiArea QTabBar::tab {",
          "QMdiArea QTabBar::tab:selected {"})
        QVERIFY2(css.contains(QLatin1String(selector)), selector);
    const qsizetype selected = css.indexOf(QLatin1String("QTabBar#compactToolbarTabBar::tab:selected {"));
    const QString rule = css.mid(selected, css.indexOf(QLatin1Char('}'), selected) - selected);
    QVERIFY2(rule.contains(QStringLiteral("border-top-color: %1").arg(c.accent.name())),
             qPrintable(rule));
    const qsizetype strip = css.indexOf(QLatin1String("QToolBar#toolBarTabStrip {"));
    const QString stripRule = css.mid(strip, css.indexOf(QLatin1Char('}'), strip) - strip);
    QVERIFY2(stripRule.contains(c.border.name()), qPrintable(stripRule));
}

/** @brief V2b: a spin box with the "chromeError" property (the Simulation Options dates page in
 *  a failed-validation state) is drawn by ChromeStyle with the error border over the error fill,
 *  so no stylesheet box (and no bevel arrow) is needed. */
void TestChromeStyle::errorFieldShowsTheErrorWithoutABox()
{
    qApp->setStyle(new ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    auto *theme = ThemeManager::instance();
    theme->setContrastPreference(ThemeManager::Preference::Off);
    theme->setMode(ThemeManager::Mode::Light);
    theme->apply();
    const ThemeColors &c = theme->colors();
    QDoubleSpinBox spin;
    spin.resize(160, 26);
    spin.setFocusPolicy(Qt::NoFocus); // no focus ring over the edge being read
    spin.show(); // polished as in a dialog, so the sheet makes the inner line edit transparent
    QVERIFY(QTest::qWaitForWindowExposed(&spin));
    for (const bool bad : {false, true}) {
        spin.setProperty("chromeError", bad);
        QImage image(spin.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        spin.render(&image);
        const QColor edge = image.pixelColor(spin.width() / 2, 0);
        const QColor fill = image.pixelColor(spin.width() / 2, spin.height() / 2);
        QCOMPARE(edge.rgb(), (bad ? c.error : c.controlBorder).rgb());
        QCOMPARE(fill.rgb(), (bad ? c.bannerErrorBg : c.surfaceRaised).rgb());
    }
}

/** @brief V2c: the status bar is the ink bar in light and dark (D5): bar surface and text tokens,
 *  value labels and chips in the lightest token, separators 1 px wide. */
void TestChromeStyle::statusBarIsAnInkBar()
{
    using namespace openswmmvis::ui;
    for (const ThemeColors *c : {&lightColors(), &darkColors()}) {
        const QString css = chromeStyleSheet(*c, false);
        const qsizetype at = css.indexOf(QLatin1String("QStatusBar {"));
        QVERIFY(at >= 0);
        const QString bar = css.mid(at, css.indexOf(QLatin1Char('}'), at) - at);
        QVERIFY2(bar.contains(c->barSurface.name()) && bar.contains(c->barText.name()),
                 qPrintable(bar));
        for (const char *selector :
             {"QStatusBar QLabel[chromeValue=\"true\"] {", "QStatusBar QToolButton {",
              "QStatusBar QFrame[frameShape=\"5\"] {",
              "QStatusBar QLineEdit[readOnly=\"true\"]"})
            QVERIFY2(css.contains(QLatin1String(selector)), selector);
    }
}

/** @brief V2c: the read-only coordinates field shows the bar through it, focused or not (the
 *  shared read-only and focus rules must not box it). */
void TestChromeStyle::statusBarFieldShowsTheBar()
{
    using namespace openswmmvis::ui;
    auto *theme = ThemeManager::instance();
    theme->setContrastPreference(ThemeManager::Preference::Off);
    for (const ThemeManager::Mode mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        theme->setMode(mode);
        theme->apply();
        const ThemeColors &c = theme->colors();
        QWidget window;
        auto *layout = new QVBoxLayout(&window);
        auto *bar = new QStatusBar(&window);
        layout->addWidget(bar);
        auto *field = new QLineEdit(QStringLiteral("0,0"), bar);
        field->setReadOnly(true);
        field->setMinimumWidth(200);
        bar->addPermanentWidget(field);
        window.resize(400, 40);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        for (const bool focused : {false, true}) {
            if (focused) {
                field->setFocus();
                QTRY_VERIFY(field->hasFocus());
            }
            QImage image(field->size(), QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            field->render(&image, QPoint(), QRegion(), QWidget::DrawWindowBackground |
                                                          QWidget::DrawChildren);
            // Past the text, the field's own pixels: transparent, or the bar when drawn through.
            const QColor pixel = image.pixelColor(field->width() - 4, field->height() / 2);
            QVERIFY2(pixel.alpha() == 0 || pixel.rgb() == c.barSurface.rgb(),
                     qPrintable(QStringLiteral("%1 focus=%2: %3")
                                    .arg(int(mode))
                                    .arg(focused)
                                    .arg(pixel.name(QColor::HexArgb))));
            const QColor edge = image.pixelColor(field->width() / 2, 0);
            QVERIFY2(edge.alpha() == 0 || edge.rgb() == c.barSurface.rgb(),
                     qPrintable(edge.name(QColor::HexArgb)));
        }
    }
}

/** @brief Phase 2 finding 5b: a capture of the status bar without ChromeStyle showed its Engine and
 *  Flow units chips as empty boxes in the light scheme. Under ChromeStyle, as the app runs, a chip
 *  shows the ink bar through its fill (the spec's white at 9 %) and its text stands off that fill,
 *  in both schemes. */
void TestChromeStyle::statusBarChipsShowTheirText()
{
    using namespace openswmmvis::ui;
    const QString output = QStringLiteral(DOCK_CHROME_TEST_OUTPUT);
    QVERIFY(QDir().mkpath(output));
    qApp->setStyle(new ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    auto *theme = ThemeManager::instance();
    theme->setContrastPreference(ThemeManager::Preference::Off);
    for (const ThemeManager::Mode mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        theme->setMode(mode);
        theme->apply();
        const ThemeColors &c = theme->colors();
        const QString scheme = QLatin1String(mode == ThemeManager::Mode::Light ? "light" : "dark");
        QWidget window;
        auto *layout = new QVBoxLayout(&window);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *bar = new QStatusBar(&window);
        layout->addWidget(bar);
        auto *combo = new QComboBox(bar);
        combo->setProperty("chromeChip", true);
        combo->addItem(QStringLiteral("CFS"));
        combo->setFocusPolicy(Qt::NoFocus); // no focus ring over the fill being read
        bar->addPermanentWidget(combo);
        window.resize(300, 40);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const QImage image =
            window.grab(QRect(combo->mapTo(&window, QPoint()), combo->size())).toImage();
        QVERIFY(image.save(
            QDir(output).filePath(QStringLiteral("status_bar_chip_%1.png").arg(scheme))));
        const qreal dpr = image.devicePixelRatio();
        const QColor fill = image.pixelColor(QPoint(3, combo->height() / 2) * dpr);
        QVERIFY2(qAbs(qGray(fill.rgb()) - qGray(c.barSurface.rgb())) < 40,
                 qPrintable(QStringLiteral("%1: chip fill %2 on bar %3")
                                .arg(scheme, fill.name(), c.barSurface.name())));
        // Text pixels in the field, the arrow left out.
        QStyleOptionComboBox option;
        option.initFrom(combo);
        option.frame = combo->hasFrame();
        option.subControls = QStyle::SC_All;
        const QRect field = combo->style()->subControlRect(QStyle::CC_ComboBox, &option,
                                                           QStyle::SC_ComboBoxEditField, combo);
        const QRect pixels(field.topLeft() * dpr, field.size() * dpr);
        int ink = 0;
        for (int y = pixels.top(); y <= pixels.bottom(); ++y)
            for (int x = pixels.left(); x <= pixels.right(); ++x)
                ink += qAbs(qGray(image.pixel(x, y)) - qGray(fill.rgb())) > 60 ? 1 : 0;
        QVERIFY2(ink > 20, qPrintable(QStringLiteral("%1: %2 text pixels").arg(scheme).arg(ink)));
    }
}

/** @brief The ink bar is the main window's status bar (spec section 3, D5); a status bar inside a
 *  dialog (the time series, curve, pattern, transect and inlet editors) keeps the dialog surface
 *  and the text color. Found in the V7 figure recapture. */
void TestChromeStyle::dialogStatusBarsKeepTheDialogSurface()
{
    using namespace openswmmvis::ui;
    qApp->setStyle(new ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    for (const ThemeColors *c : {&lightColors(), &darkColors()}) {
        qApp->setStyleSheet(chromeStyleSheet(*c, false));
        QPalette palette;
        palette.setColor(QPalette::Window, c->surfaceWindow);
        palette.setColor(QPalette::WindowText, c->text);
        qApp->setPalette(palette);
        QDialog dialog;
        auto *layout = new QVBoxLayout(&dialog);
        layout->addStretch(1);
        auto *bar = new QStatusBar(&dialog);
        auto *label = new QLabel(QStringLiteral("3 points"), bar);
        bar->addWidget(label);
        layout->addWidget(bar);
        dialog.resize(400, 120);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        const QImage image = dialog.grab().toImage();
        const QPoint at = QPoint(bar->x() + bar->width() - 20, bar->y() + bar->height() / 2) *
                          image.devicePixelRatio();
        QCOMPARE(image.pixelColor(at).name(), c->surfaceWindow.name());
        QCOMPARE(label->palette().color(label->foregroundRole()).name(), c->text.name());
    }
    qApp->setPalette(QPalette());
}

/** @brief V2d: menus are raised cards, tooltips the ink of the status bar, scroll bars have no
 *  arrows, headers sit on the window surface, and selected tree and list rows are the soft
 *  selection fill with its text (D8). */
void TestChromeStyle::popupsAndViewsAreStyled()
{
    using namespace openswmmvis::ui;
    for (const ThemeColors *c : {&lightColors(), &darkColors()}) {
        const QString css = chromeStyleSheet(*c, false);
        const auto rule = [&css](const char *selector) {
            const qsizetype at = css.indexOf(QLatin1String(selector));
            return at < 0 ? QString() : css.mid(at, css.indexOf(QLatin1Char('}'), at) - at);
        };
        QVERIFY2(rule("QMenu {").contains(c->surfaceRaised.name()), "QMenu");
        QVERIFY2(rule("QToolTip {").contains(c->barSurface.name()), "QToolTip");
        QVERIFY2(rule("QScrollBar::add-line").contains(QLatin1String("height: 0px")),
                 "QScrollBar arrows");
        QVERIFY2(rule("QHeaderView::section {").contains(c->surfaceWindow.name()),
                 "QHeaderView::section");
        const QString selected = rule("QTreeView::item:selected");
        QVERIFY2(selected.contains(c->selectionFill.name()) &&
                     selected.contains(c->selectionText.name()),
                 qPrintable(selected));
    }
}

/** @brief A row color the model gives (Qt::BackgroundRole) is drawn under the sheet in trees and
 *  lists: the property browsers' group rows are light text on their own gray, and data lists show
 *  colors that way. Found in the V7 figure recapture (Preferences → Selection). */
void TestChromeStyle::rowColorsFromTheModelSurviveTheSheet()
{
    using namespace openswmmvis::ui;
    qApp->setStyle(new ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    const QColor fill(QStringLiteral("#6a5acd"));
    for (const ThemeColors *c : {&lightColors(), &darkColors()}) {
        qApp->setStyleSheet(chromeStyleSheet(*c, false));
        QStandardItemModel model(2, 2);
        model.setItem(0, 0, new QStandardItem(QStringLiteral("Group")));
        auto *colored = new QStandardItem;
        colored->setBackground(fill);
        model.setItem(0, 1, colored);
        auto *listRow = new QStandardItem(QStringLiteral("A"));
        listRow->setBackground(fill);
        model.setItem(1, 0, listRow);

        QTreeView tree;
        tree.setModel(&model);
        QListView list;
        list.setModel(&model);
        for (QAbstractItemView *view :
             {static_cast<QAbstractItemView *>(&tree), static_cast<QAbstractItemView *>(&list)}) {
            view->resize(400, 200);
            view->show();
            QVERIFY(QTest::qWaitForWindowExposed(view));
            const QModelIndex index = view == &tree ? model.index(0, 1) : model.index(1, 0);
            const QRect rect = view->visualRect(index);
            const QImage image = view->viewport()->grab().toImage();
            const QPoint at =
                QPoint(rect.right() - 12, rect.center().y()) * image.devicePixelRatio();
            QVERIFY2(
                image.pixelColor(at).name() == fill.name(),
                qPrintable(QStringLiteral("%1: %2").arg(
                    QLatin1String(view->metaObject()->className()), image.pixelColor(at).name())));
            view->hide();
        }
    }
}

/** @brief A pixmap icon drawn as selected is tinted with the accent, as before the soft selection
 *  (D8) made Highlight the pale selection fill: tinted with that, a light shape (the cross-section
 *  picker's tiles) vanishes into its selected row. Found in the V7 figure recapture. */
void TestChromeStyle::selectedIconsAreTintedWithTheAccent()
{
    using namespace openswmmvis::ui;
    const ThemeColors &c = lightColors();
    ChromeStyle style(QStyleFactory::create(QStringLiteral("Fusion")));
    QStyleOption option;
    option.palette.setColor(QPalette::Highlight, c.selectionFill);
    option.palette.setColor(QPalette::Accent, c.accent);
    const QColor fill(QStringLiteral("#cfe0f0"));
    QPixmap shape(16, 16);
    shape.fill(fill);
    const QColor tinted =
        style.generatedIconPixmap(QIcon::Selected, shape, &option).toImage().pixelColor(8, 8);
    // The base style lays the tint over the pixmap at 30 % opacity.
    const auto near = [](int got, int under, int tint) {
        return qAbs(got - qRound(under * 0.7 + tint * 0.3)) <= 2;
    };
    QVERIFY2(near(tinted.red(), fill.red(), c.accent.red()) &&
                 near(tinted.green(), fill.green(), c.accent.green()) &&
                 near(tinted.blue(), fill.blue(), c.accent.blue()),
             qPrintable(tinted.name()));
}

/** @brief An editor open in an item view covers its cell: the cell's own text does not show
 *  through a frameless line edit or a buttonless spin box (the run status dock keeps read-only
 *  date editors open over cells that also paint the date). Found in the V7 figure recapture. */
void TestChromeStyle::editorsInItemViewsHideTheCellBeneath()
{
    using namespace openswmmvis::ui;
    qApp->setStyle(new ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    for (const ThemeColors *c : {&lightColors(), &darkColors()}) {
        qApp->setStyleSheet(chromeStyleSheet(*c, false));
        QStandardItemModel model(1, 2);
        model.setItem(0, 0, new QStandardItem(QStringLiteral("UNDERNEATH")));
        model.setItem(0, 1, new QStandardItem(QStringLiteral("UNDERNEATH")));
        QTreeView tree;
        tree.setModel(&model);
        tree.setItemDelegate(new BlankEditorDelegate(&tree));
        tree.resize(420, 120);
        tree.setColumnWidth(0, 180);
        tree.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tree));
        for (int column : {0, 1}) {
            const QModelIndex index = model.index(0, column);
            const QRect cell = tree.visualRect(index);
            const QPoint backgroundAt(cell.right() - 3, cell.center().y());
            // Control: with no editor open, the cell's own text is there to be measured.
            QVERIFY2(inkIn(tree, cell, backgroundAt) > 0,
                     qPrintable(QStringLiteral("column %1: no cell text to cover").arg(column)));
            tree.openPersistentEditor(index);
            QVERIFY(tree.indexWidget(index));
            QCoreApplication::processEvents();
            // The spin box shows its special-value space selected; a selected space is not text.
            if (auto *line = tree.indexWidget(index)->findChild<QLineEdit *>())
                line->deselect();
            // The blank editor shows its field only.
            const int ink = inkIn(tree, cell, backgroundAt);
            QVERIFY2(ink == 0,
                     qPrintable(QStringLiteral("column %1: %2 text pixels under the editor")
                                    .arg(column)
                                    .arg(ink)));
        }
    }
}

/** @brief A push button open as an editor in a view fits the view's row: the 28 px chrome button
 *  (padding 4, min-height 18) was cut off in the Properties grid, whose rows are the text height
 *  plus 4. Bare and wrapped buttons, focused, in the normal and the wider high-contrast focus
 *  border: the button lies inside its cell and its contents leave the text its height. */
void TestChromeStyle::buttonsInItemViewsFitTheirRow()
{
    using namespace openswmmvis::ui;
    qApp->setStyle(new ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    for (const bool highContrast : {false, true}) {
        qApp->setStyleSheet(chromeStyleSheet(lightColors(), highContrast));
        QStandardItemModel model(1, 2);
        model.setItem(0, 0, new QStandardItem(QStringLiteral("value")));
        model.setItem(0, 1, new QStandardItem(QStringLiteral("value")));
        QTreeView tree;
        tree.setModel(&model);
        tree.setItemDelegate(new ButtonEditorDelegate(&tree));
        tree.resize(520, 120);
        tree.setColumnWidth(0, 180);
        tree.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tree));
        tree.activateWindow();
        QApplication::setActiveWindow(&tree);
        for (int column : {0, 1}) {
            const QModelIndex index = model.index(0, column);
            tree.openPersistentEditor(index);
            QWidget *editor = tree.indexWidget(index);
            QVERIFY(editor);
            auto *button = qobject_cast<QPushButton *>(editor);
            if (!button)
                button = editor->findChild<QPushButton *>();
            QVERIFY(button);
            button->setFocus();
            QCoreApplication::processEvents();
            const QString where = QStringLiteral("%1, column %2")
                                      .arg(highContrast ? QStringLiteral("high contrast")
                                                        : QStringLiteral("normal"))
                                      .arg(column);
            const QRect cell = tree.visualRect(index);
            const QRect drawn(button->mapTo(tree.viewport(), QPoint(0, 0)), button->size());
            QVERIFY2(drawn.top() >= cell.top() && drawn.bottom() <= cell.bottom(),
                     qPrintable(QStringLiteral("%1: a %2 px button in a %3 px row")
                                    .arg(where)
                                    .arg(drawn.height())
                                    .arg(cell.height())));
            QStyleOptionButton option;
            option.initFrom(button);
            option.text = button->text();
            const QRect contents =
                button->style()->subElementRect(QStyle::SE_PushButtonContents, &option, button);
            QVERIFY2(contents.height() >= button->fontMetrics().height(),
                     qPrintable(QStringLiteral("%1: %2 px of contents for %3 px of text")
                                    .arg(where)
                                    .arg(contents.height())
                                    .arg(button->fontMetrics().height())));
            tree.closePersistentEditor(index);
        }
    }
}

/** @brief A dialog opened from a button in a cell is that button's child (the compound editors
 *  run `Dialog dlg(ref, this)`), so a style sheet rule for "a push button in a view" also matched
 *  every push button in the dialog: Close came out 20 px instead of 28 in the cross-section
 *  editor. The dialog's buttons are the size of the same buttons in a dialog with no parent; a
 *  view inside that dialog still fits its in-cell button to the row. */
void TestChromeStyle::dialogsOpenedFromACellKeepTheirButtons()
{
    using namespace openswmmvis::ui;
    qApp->setStyle(new ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    const auto buildDialog = [](QWidget *parent) {
        auto *dialog = new QDialog(parent);
        auto *layout = new QVBoxLayout(dialog);
        auto *model = new QStandardItemModel(1, 2, dialog);
        model->setItem(0, 0, new QStandardItem(QStringLiteral("value")));
        model->setItem(0, 1, new QStandardItem(QStringLiteral("value")));
        auto *tree = new QTreeView(dialog);
        tree->setObjectName(QStringLiteral("innerTree"));
        tree->setModel(model);
        tree->setItemDelegate(new ButtonEditorDelegate(tree));
        tree->setColumnWidth(0, 180);
        layout->addWidget(tree);
        auto *add = new QPushButton(QStringLiteral("Add"), dialog);
        add->setObjectName(QStringLiteral("add"));
        layout->addWidget(add);
        auto *box = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
        layout->addWidget(box);
        dialog->resize(520, 240);
        return dialog;
    };
    for (const bool highContrast : {false, true}) {
        qApp->setStyleSheet(chromeStyleSheet(lightColors(), highContrast));
        const QString scheme =
            highContrast ? QStringLiteral("high contrast") : QStringLiteral("normal");
        QStandardItemModel model(1, 2);
        model.setItem(0, 0, new QStandardItem(QStringLiteral("value")));
        model.setItem(0, 1, new QStandardItem(QStringLiteral("value")));
        QTreeView tree;
        tree.setModel(&model);
        tree.setItemDelegate(new ButtonEditorDelegate(&tree));
        tree.resize(520, 120);
        tree.setColumnWidth(0, 180);
        tree.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tree));
        const QModelIndex index = model.index(0, 1);
        tree.openPersistentEditor(index);
        auto *cellButton = tree.indexWidget(index)->findChild<QPushButton *>();
        QVERIFY(cellButton);

        std::unique_ptr<QDialog> reference(buildDialog(nullptr));
        std::unique_ptr<QDialog> opened(buildDialog(cellButton));
        for (QDialog *dialog : {reference.get(), opened.get()}) {
            dialog->show();
            QVERIFY(QTest::qWaitForWindowExposed(dialog));
        }
        const auto close = [](QDialog *dialog) {
            return dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Close);
        };
        for (const QString &name : {QStringLiteral("Close"), QStringLiteral("Add")}) {
            QPushButton *want = name == QStringLiteral("Close")
                                    ? close(reference.get())
                                    : reference->findChild<QPushButton *>(QStringLiteral("add"));
            QPushButton *got = name == QStringLiteral("Close")
                                   ? close(opened.get())
                                   : opened->findChild<QPushButton *>(QStringLiteral("add"));
            QVERIFY(want && got);
            QVERIFY2(got->height() == want->height(),
                     qPrintable(QStringLiteral("%1: %2 is %3 px in a dialog opened from a cell,"
                                               " %4 px in a dialog with no parent")
                                    .arg(scheme, name)
                                    .arg(got->height())
                                    .arg(want->height())));
        }
        // A view inside the opened dialog still fits its in-cell button to the row.
        auto *inner = opened->findChild<QTreeView *>(QStringLiteral("innerTree"));
        const QModelIndex innerIndex = inner->model()->index(0, 1);
        inner->openPersistentEditor(innerIndex);
        QCoreApplication::processEvents();
        auto *innerButton = inner->indexWidget(innerIndex)->findChild<QPushButton *>();
        QVERIFY(innerButton);
        const QRect cell = inner->visualRect(innerIndex);
        const QRect drawn(innerButton->mapTo(inner->viewport(), QPoint(0, 0)), innerButton->size());
        QVERIFY2(drawn.top() >= cell.top() && drawn.bottom() <= cell.bottom(),
                 qPrintable(QStringLiteral("%1: a %2 px button in a %3 px row of a view in the"
                                           " opened dialog")
                                .arg(scheme)
                                .arg(drawn.height())
                                .arg(cell.height())));
        opened.reset();
        tree.closePersistentEditor(index);
    }
}

/** @brief The Simulation Status date columns (swmmvis.cpp) keep a read-only, frameless, centered
 *  QDateTimeEdit open over each cell; the view still paints the cell's own text (the model's
 *  QDateTime in the locale's short format, left-aligned) beneath it. Only the editor's date may
 *  show: no text pixels in the left quarter of the cell, where the centered date does not reach. */
void TestChromeStyle::readOnlyDateCellsShowOneDate()
{
    using namespace openswmmvis::ui;
    qApp->setStyle(new ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    for (const ThemeColors *c : {&lightColors(), &darkColors()}) {
        qApp->setStyleSheet(chromeStyleSheet(*c, false));
        QStandardItemModel model(1, 1);
        auto *item = new QStandardItem;
        item->setData(QDateTime(QDate(2012, 6, 29), QTime(0, 1), QTimeZone::UTC), Qt::DisplayRole);
        model.setItem(0, 0, item);
        QTreeView tree;
        tree.setModel(&model);
        tree.setItemDelegateForColumn(0, new ReadOnlyDateTimeDelegate(&tree));
        tree.resize(520, 120);
        tree.setColumnWidth(0, 440);
        tree.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tree));
        const QModelIndex index = model.index(0, 0);
        const QRect cell = tree.visualRect(index);
        // The left quarter of the cell, against the background at its right end: neither date
        // reaches either place.
        const auto inkInLeftQuarter = [&] {
            return inkIn(tree, QRect(cell.topLeft(), QSize(cell.width() / 4, cell.height())),
                         QPoint(cell.right() - 3, cell.center().y()));
        };
        // Control: with no editor open, the cell's own date is there to be measured.
        QVERIFY2(inkInLeftQuarter() > 0, "the cell's own date shows no text pixels");
        tree.openPersistentEditor(index);
        QVERIFY(tree.indexWidget(index));
        QCoreApplication::processEvents();
        const int ink = inkInLeftQuarter();
        QVERIFY2(ink == 0, qPrintable(QStringLiteral("%1 text pixels of the cell's own date "
                                                     "beside the editor's")
                                          .arg(ink)));
    }
}

/** @brief Spec §3, Attribute table: a push button with the "chromePrimary" property is filled with
 *  the accent outside a dialog too (where no button is default), and the attribute table's rows
 *  are ruled by a hairline below each row. */
void TestChromeStyle::primaryPropertyFillsTheButton()
{
    using namespace openswmmvis::ui;
    const ThemeColors &c = lightColors();
    const QString css = chromeStyleSheet(c, false);
    const qsizetype ruled = css.indexOf(QLatin1String("QTableView#attributeTableView::item {"));
    QVERIFY(ruled >= 0);
    QVERIFY(css.mid(ruled, css.indexOf(QLatin1Char('}'), ruled) - ruled)
                .contains(QStringLiteral("border-bottom: 1px solid %1").arg(c.border.name())));

    qApp->setStyleSheet(css);
    QPushButton button(QStringLiteral("Apply"));
    button.setProperty("chromePrimary", true);
    button.resize(120, 30);
    button.ensurePolished();
    QImage image(button.size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    button.render(&image);
    // Left of the centered text, inside the rounded border.
    QCOMPARE(image.pixelColor(12, button.height() / 2).rgb(), c.accent.rgb());
}

/** @brief Spec §3, Large face: "a 10 px chevron under the label when the face opens a menu". A
 *  folded group's face draws its chevron centered below the label, not beside it; a split face
 *  (Model › Catchment › Climate) opens its menu from a strip across its whole width below the
 *  icon, with nothing drawn beside the face (no drop-down box). */
void TestChromeStyle::ribbonMenuFacesShowTheChevronUnderTheLabel()
{
    using openswmmvis::ui::RibbonGroup;
    qApp->setStyle(new ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    qApp->setStyleSheet(chromeStyleSheet(openswmmvis::ui::lightColors(), false));
    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::gray);
    QWidget host;
    auto *layout = new QHBoxLayout(&host);
    auto *folded = new RibbonGroup(QStringLiteral("Catchment"), &host);
    auto *split = new RibbonGroup(QStringLiteral("Weather"), &host);
    layout->addWidget(folded);
    layout->addWidget(split);
    QList<QAction *> actions;
    for (const char *name : {"Subcatchment", "Rain Gage", "Climate", "Wind"}) {
        actions << new QAction(QIcon(pixmap), QString::fromLatin1(name), &host);
        actions.last()->setObjectName(QStringLiteral("actionChromeTest%1").arg(actions.size()));
    }
    folded->addAction(actions.at(0));
    folded->addAction(actions.at(1));
    folded->setMode(openswmmvis::ui::RibbonMode::Collapsed);
    QToolButton *splitFace = split->addFamily(QStringLiteral("chromeTestClimate"),
                                              {actions.at(2), actions.at(3)});
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QToolButton *foldedFace = nullptr;
    for (QToolButton *button : folded->findChildren<QToolButton *>())
        if (button->isVisible() && button->text() == QStringLiteral("Catchment"))
            foldedFace = button;
    QVERIFY(foldedFace);

    const auto render = [](QWidget *face) {
        face->clearFocus(); // the focus ring is not what is read
        QImage image(face->size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        face->render(&image, QPoint(), QRegion(), QWidget::DrawChildren); // no window fill
        return image;
    };
    // Folded face: the chevron sits under the label line, centered; right of the label, nothing.
    {
        const QImage image = render(foldedFace);
        const int center = foldedFace->width() / 2;
        const int half = foldedFace->fontMetrics().horizontalAdvance(foldedFace->text()) / 2;
        const int below = 7 + foldedFace->iconSize().height() + 4 +
                          foldedFace->fontMetrics().lineSpacing();
        int chevron = 0;
        for (int y = below; y < image.height(); ++y)
            for (int x = center - 6; x <= center + 6; ++x)
                chevron += image.pixelColor(x, y).alpha() > 0 ? 1 : 0;
        QVERIFY2(chevron > 0, "no chevron under the label");
        for (int y = 0; y < image.height(); ++y)
            for (int x = center + half + 3; x < image.width(); ++x)
                QVERIFY2(image.pixelColor(x, y).alpha() == 0,
                         qPrintable(QStringLiteral("drawn beside the label at %1,%2").arg(x).arg(y)));
    }
    // Split face: the menu strip spans the face under the icon; nothing drawn at its right edge.
    {
        QStyleOptionToolButton option;
        option.initFrom(splitFace);
        option.subControls = QStyle::SC_ToolButton | QStyle::SC_ToolButtonMenu;
        option.features = QStyleOptionToolButton::MenuButtonPopup | QStyleOptionToolButton::HasMenu;
        option.toolButtonStyle = Qt::ToolButtonTextUnderIcon;
        option.iconSize = splitFace->iconSize();
        const QRect strip = splitFace->style()->subControlRect(QStyle::CC_ToolButton, &option,
                                                               QStyle::SC_ToolButtonMenu, splitFace);
        QCOMPARE(strip.left(), 0);
        QCOMPARE(strip.right(), splitFace->width() - 1);
        QCOMPARE(strip.bottom(), splitFace->height() - 1);
        QVERIFY2(strip.top() > 7 + splitFace->iconSize().height() + 4 && strip.height() >= 12,
                 qPrintable(QStringLiteral("strip %1..%2").arg(strip.top()).arg(strip.bottom())));
        const QImage image = render(splitFace);
        for (int y = 0; y < image.height(); ++y)
            for (int x = image.width() - 5; x < image.width(); ++x)
                QVERIFY2(image.pixelColor(x, y).alpha() == 0,
                         qPrintable(QStringLiteral("drawn at the right edge at %1,%2").arg(x).arg(y)));
    }
}

/** @brief A column sized to its contents fits its header as drawn. A header label is painted on
 *  the header's viewport, so in that font, semibold from the sheet; Qt sizes the section from the
 *  header widget's own font, which on macOS is a smaller class font (11 pt against 13 pt). The
 *  theme gives headers the application font, so "Hydrograph Group" is not cut when its cells are
 *  shorter. Found in the V7 figure recapture (node compound editors). */
void TestChromeStyle::autoSizedColumnsFitTheirSemiboldHeaders()
{
    using namespace openswmmvis::ui;
    qApp->setStyle(new ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    auto *theme = ThemeManager::instance();
    theme->setMode(ThemeManager::Mode::Light);
    theme->setContrastPreference(ThemeManager::Preference::Off);
    theme->apply();
    const QStringList headers{QStringLiteral("Constituent / Pollutant"),
                              QStringLiteral("Hydrograph Group"), QStringLiteral("Sewer Area")};
    for (const bool sorting : {false, true}) {
        QStandardItemModel model(1, int(headers.size()));
        model.setHorizontalHeaderLabels(headers);
        for (int i = 0; i < headers.size(); ++i)
            model.setItem(0, i, new QStandardItem(QStringLiteral("UH1")));
        QTableView table;
        table.setModel(&model);
        table.setSortingEnabled(sorting);
        QHeaderView *header = table.horizontalHeader();
        header->setSectionResizeMode(QHeaderView::ResizeToContents);
        header->setStretchLastSection(false);
        table.resize(800, 200);
        table.show();
        QVERIFY(QTest::qWaitForWindowExposed(&table));
        QFont drawn = header->viewport()->font(); // the painter's font in QHeaderView::paintEvent
        drawn.setWeight(QFont::DemiBold);         // the sheet's font-weight: 600
        const QFontMetrics metrics(drawn);
        for (int i = 0; i < headers.size(); ++i) {
            const int needed = metrics.horizontalAdvance(headers.at(i)) + 16; // padding 4px 8px
            const int width = header->sectionSize(i);
            QVERIFY2(width >= needed,
                     qPrintable(
                         QStringLiteral("sorting %1, %2: width %3 < %4 (header %5 pt, drawn %6 pt)")
                             .arg(sorting)
                             .arg(headers.at(i))
                             .arg(width)
                             .arg(needed)
                             .arg(header->font().pointSizeF())
                             .arg(drawn.pointSizeF())));
        }
    }
}

/** @brief Owner 2026-12-06: "The close botton on the docking tools ... are not visible. It is
 *  true for all dockable panels." and "I want to have the same rounded line around the [tabs] so
 *  I know what tabs I am clicking." In a main window with the Properties / Section View /
 *  Analysis Toolbox stack of tabified docks, each title button draws its glyph at the 14 px the
 *  V2b rule gives it, and every dock tab has a line around it, rounded on top, as the tabs of the
 *  toolbox's own tab widget (Tools / History) have. Grabs and measurements go to the evidence
 *  folder. */
/*! The profile toolbars' Save ▾ is a split button outside the ribbon. With no menu-button
 *  rule its menu segment came out as a dark block in the manual's profile captures. Built
 *  as the profile dialogs build it: a toolbar action with an icon and a menu. The block
 *  shows only on a native display; under the offscreen platform this passes either way. */
void TestChromeStyle::toolbarSplitButtonsShowNoDarkMenuSegment()
{
    qApp->setStyle(new ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    qApp->setStyleSheet(chromeStyleSheet(openswmmvis::ui::lightColors(), false));
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::gray);
    QToolBar bar;
    QAction *saveAction = bar.addAction(QIcon(pixmap), QStringLiteral("Save"));
    auto *menu = new QMenu(&bar);
    menu->addAction(QStringLiteral("Revert to saved"));
    saveAction->setMenu(menu);
    auto *save = qobject_cast<QToolButton *>(bar.widgetForAction(saveAction));
    QVERIFY(save);
    save->setPopupMode(QToolButton::MenuButtonPopup);
    save->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    bar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&bar));
    save->clearFocus();

    // Rendered as the manual's capture does: twice the scale, onto a transparent page.
    QPixmap page(save->size() * 2);
    page.setDevicePixelRatio(2.0);
    page.fill(Qt::transparent);
    save->render(&page, QPoint(), QRegion(), QWidget::DrawWindowBackground | QWidget::DrawChildren);
    const QImage image = page.toImage();
    // The menu segment is the button's right end; only its thin chevron may be dark.
    const int segment =
        2 * qMax(8, save->style()->pixelMetric(QStyle::PM_MenuButtonIndicator, nullptr, save));
    int dark = 0;
    int all = 0;
    for (int y = 4; y < image.height() - 4; ++y)
        for (int x = image.width() - segment; x < image.width() - 2; ++x, ++all) {
            const QColor color = image.pixelColor(x, y);
            dark += color.alpha() > 128 && color.lightness() < 90 ? 1 : 0;
        }
    QVERIFY2(all > 0 && dark * 3 < all,
             qPrintable(QStringLiteral("%1 of %2 menu-segment pixels are dark").arg(dark).arg(all)));
}

void TestChromeStyle::dockTitleButtonsAndTabsAreVisible()
{
    const QString output = QStringLiteral(DOCK_CHROME_TEST_OUTPUT);
    QVERIFY(QDir().mkpath(output));
    qApp->setStyle(new ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    auto *theme = ThemeManager::instance();
    theme->setContrastPreference(ThemeManager::Preference::Off);
    QStringList record;
    bool ok = true;
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        theme->setMode(mode);
        theme->apply();
        const ThemeColors &c = theme->colors();
        const QString scheme = QLatin1String(mode == ThemeManager::Mode::Light ? "light" : "dark");

        QMainWindow window;
        window.setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
        window.setCentralWidget(new QWidget);
        auto *inner = new QTabWidget;
        inner->addTab(new QWidget, QStringLiteral("Tools"));
        inner->addTab(new QWidget, QStringLiteral("History"));
        QList<QDockWidget *> docks;
        for (const char *title : {"Properties", "Section View", "Analysis Toolbox"}) {
            auto *dock = new QDockWidget(QString::fromLatin1(title), &window);
            dock->setObjectName(QString::fromLatin1(title).remove(QLatin1Char(' ')));
            dock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable |
                              QDockWidget::DockWidgetFloatable);
            dock->setWidget(docks.size() == 2 ? static_cast<QWidget *>(inner) : new QWidget);
            window.addDockWidget(Qt::RightDockWidgetArea, dock);
            if (!docks.isEmpty())
                window.tabifyDockWidget(docks.first(), dock);
            docks << dock;
        }
        window.resize(900, 520);
        window.show();
        docks.last()->raise();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QApplication::processEvents();
        const QImage image = window.grab().toImage();
        image.save(output + QStringLiteral("/docks_%1.png").arg(scheme));
        const qreal dpr = image.devicePixelRatio();
        const auto toImage = [&](const QWidget *w, const QRect &r) {
            return QRect(w->mapTo(&window, r.topLeft()) * dpr, r.size() * dpr);
        };

        // (a) Title buttons: the box of the pixels at least halfway from the title row to the
        // glyph color.
        const int titleGray = qGray(c.surfaceRaised.rgb());
        const int glyphGray = qGray(c.hintText.rgb());
        for (const char *name : {"qt_dockwidget_closebutton", "qt_dockwidget_floatbutton"}) {
            auto *button = docks.last()->findChild<QAbstractButton *>(QLatin1String(name));
            QVERIFY2(button && button->isVisible(), name);
            const QRect area = toImage(button, button->rect()) & image.rect();
            QRect ink;
            for (int y = area.top(); y <= area.bottom(); ++y)
                for (int x = area.left(); x <= area.right(); ++x)
                    if (qAbs(qGray(image.pixel(x, y)) - titleGray) * 2 >=
                        qAbs(glyphGray - titleGray))
                        ink |= QRect(x, y, 1, 1);
            const QSizeF glyph = QSizeF(ink.size()) / dpr;
            // A 14 px glyph spans 7 (close) to 9 (float) px; the same glyph at 8 px, 4 to 5.
            const bool whole = glyph.width() >= 6.0 && glyph.height() >= 6.0;
            ok = ok && whole;
            record << QStringLiteral("%1 %2: button %3x%4 px at y %8 (size hint %9x%10, title "
                                     "row %11 px), glyph drawn %5x%6 px%7")
                          .arg(scheme, QLatin1String(name))
                          .arg(button->width())
                          .arg(button->height())
                          .arg(glyph.width())
                          .arg(glyph.height())
                          .arg(QLatin1String(whole ? "" : "  <- too small"))
                          .arg(button->y())
                          .arg(button->sizeHint().width())
                          .arg(button->sizeHint().height())
                          .arg(docks.last()->widget()->y());
        }

        // (b) Tabs: the strongest contrast against the tab's own inside on its left and right
        // edges (mid height) and on its top edge (center column, above the text), and whether
        // the top-left corner pixel is cut: closer to the surface around it than to the line.
        const auto lines = [&](const QTabBar *bar, int i) {
            const QRect r = toImage(bar, bar->tabRect(i));
            const int y = r.center().y();
            const int insideX = r.left() + qRound(4 * dpr);
            const int inside = qGray(image.pixel(insideX, y));
            const auto contrast = [&](int x, int yy) {
                return image.rect().contains(x, yy) ? qAbs(qGray(image.pixel(x, yy)) - inside) : 0;
            };
            int left = 0, leftX = r.left(), right = 0, top = 0, topY = r.top();
            for (int x = r.left() - 1; x <= r.left() + qRound(2 * dpr); ++x)
                if (contrast(x, y) > left)
                    left = contrast(x, y), leftX = x;
            for (int x = r.right() - qRound(2 * dpr); x <= r.right() + 1; ++x)
                right = std::max(right, contrast(x, y));
            for (int yy = r.top(); yy <= r.top() + qRound(6 * dpr); ++yy)
                if (contrast(r.center().x(), yy) > top)
                    top = contrast(r.center().x(), yy), topY = yy;
            const int line = qGray(image.pixel(leftX, y));
            const int corner = qAbs(qGray(image.pixel(leftX, topY)) - line);
            return std::tuple{left, right, top, corner * 2 > left};
        };
        constexpr int kLine = 12;
        const auto describe = [&](const QString &what, const QTabBar *bar, bool checked) {
            for (int i = 0; i < bar->count(); ++i) {
                const auto [left, right, top, rounded] = lines(bar, i);
                const bool outlined = left >= kLine && right >= kLine && top >= kLine && rounded;
                if (checked)
                    ok = ok && outlined;
                record << QStringLiteral("%1 %2 tab \"%3\"%4: left %5, right %6, top %7, "
                                         "corner %8%9")
                              .arg(scheme, what, bar->tabText(i))
                              .arg(QLatin1String(i == bar->currentIndex() ? " (current)" : ""))
                              .arg(left)
                              .arg(right)
                              .arg(top)
                              .arg(QLatin1String(rounded ? "rounded" : "square"))
                              .arg(QLatin1String(outlined || !checked ? "" : "  <- no line"));
            }
        };
        describe(QStringLiteral("tab widget (reference)"), inner->tabBar(), false);
        const QTabBar *dockTabs = nullptr;
        for (const QTabBar *bar :
             window.findChildren<QTabBar *>(QString(), Qt::FindDirectChildrenOnly))
            if (bar->isVisible() && bar->count() == 3)
                dockTabs = bar;
        QVERIFY(dockTabs);
        describe(QStringLiteral("dock"), dockTabs, true);
    }
    QFile file(output + QStringLiteral("/docks_measured.txt"));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write(record.join(QLatin1Char('\n')).toUtf8() + '\n');
    QVERIFY2(ok, qPrintable(record.join(QLatin1Char('\n'))));
}

/** @brief Owner 2026-12-08 ("checkboxes in the properties dialog appear truncated"): a check box
 *  or radio button in a form's field column, as the style dialogs lay them out, draws its
 *  indicator whole, focused or not: rendered at 2x, the indicator's left edge is as strong as its
 *  right edge and its top edge as its bottom edge, all inside the button (the owner's screenshot
 *  had the right border and no left one; the keyboard focus ring, drawn outside the 14 px box,
 *  lost its left and top sides the same way). Light and dark, normal and high contrast,
 *  unchecked and checked. */
void TestChromeStyle::checkAndRadioIndicatorsAreWhole()
{
    using namespace openswmmvis::ui;
    qApp->setStyle(new ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    auto *theme = ThemeManager::instance();
    const QString out = QStringLiteral(INDICATOR_TEST_OUTPUT);
    QVERIFY(QDir().mkpath(out));
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        for (const bool highContrast : {false, true}) {
            theme->setMode(mode);
            theme->setContrastPreference(highContrast ? ThemeManager::Preference::On
                                                      : ThemeManager::Preference::Off);
            theme->apply();
            QWidget host;
            auto *root = new QVBoxLayout(&host);
            auto *box = new QGroupBox(QStringLiteral("Classification"), &host);
            auto *form = new QFormLayout(box);
            auto *field = new QLineEdit(box);
            form->addRow(QStringLiteral("Attribute:"), field);
            auto *check = new QCheckBox(QStringLiteral("Logarithmic scale"), box);
            form->addRow(QString(), check);
            auto *radio = new QRadioButton(QStringLiteral("Invert"), box);
            form->addRow(QStringLiteral("Order:"), radio);
            root->addWidget(box);
            host.resize(360, 200);
            host.show();
            QVERIFY(QTest::qWaitForWindowExposed(&host));
            host.activateWindow();
            QApplication::setActiveWindow(&host);
            for (const bool on : {false, true}) {
                check->setChecked(on);
                radio->setChecked(on);
                for (QAbstractButton *focused : {static_cast<QAbstractButton *>(nullptr),
                                                 static_cast<QAbstractButton *>(check),
                                                 static_cast<QAbstractButton *>(radio)}) {
                    if (focused)
                        focused->setFocus(Qt::TabFocusReason);
                    else
                        field->setFocus(Qt::TabFocusReason);
                    QCoreApplication::processEvents();
                    QVERIFY(!focused || focused->hasFocus());
                    QImage image(host.size() * 2, QImage::Format_ARGB32_Premultiplied);
                    image.setDevicePixelRatio(2.0);
                    image.fill(Qt::transparent);
                    host.render(&image);
                    const QString where =
                        QStringLiteral("%1%2 %3%4")
                            .arg(mode == ThemeManager::Mode::Light ? QStringLiteral("light")
                                                                   : QStringLiteral("dark"))
                            .arg(highContrast ? QStringLiteral(" high-contrast") : QString())
                            .arg(on ? QStringLiteral("checked") : QStringLiteral("unchecked"))
                            .arg(focused ? QStringLiteral(" focus-") +
                                               focused->text().section(QLatin1Char(' '), 0, 0)
                                         : QString());
                    image.save(out + QStringLiteral("/%1.png").arg(QString(where).replace(
                                         QLatin1Char(' '), QLatin1Char('-'))));
                    for (QAbstractButton *button : {static_cast<QAbstractButton *>(check),
                                                    static_cast<QAbstractButton *>(radio)}) {
                        QStyleOptionButton option;
                        option.initFrom(button);
                        const QStyle::SubElement element = qobject_cast<QCheckBox *>(button)
                                                               ? QStyle::SE_CheckBoxIndicator
                                                               : QStyle::SE_RadioButtonIndicator;
                        const QRect indicator =
                            button->style()->subElementRect(element, &option, button);
                        // In device pixels: the indicator, and the button that clips it.
                        const QRect drawn(2 * button->mapTo(&host, indicator.topLeft()),
                                          2 * indicator.size());
                        const QRect clip(2 * button->mapTo(&host, QPoint(0, 0)),
                                         2 * button->size());
                        const QString what =
                            QStringLiteral("%1, %2 (indicator %3,%4 %5x%6, button %7x%8)")
                                .arg(where, button->text())
                                .arg(indicator.x())
                                .arg(indicator.y())
                                .arg(indicator.width())
                                .arg(indicator.height())
                                .arg(button->width())
                                .arg(button->height());
                        // Along a line through the indicator's center, 3 px either side of it:
                        // the first and last device pixels that differ from the background (the
                        // first sample), and how far the two outermost pixels at one end are from
                        // their mirror images at the other (a clipped ring leaves the border on
                        // one side and the ring on the other).
                        const auto edges = [&](bool horizontal) -> std::tuple<int, int, int, int> {
                            const QPoint c = drawn.center() + QPoint(1, 1);
                            const int from = horizontal ? drawn.left() - 6 : drawn.top() - 6;
                            const int to = horizontal ? drawn.right() + 6 : drawn.bottom() + 6;
                            const auto at = [&](int t) {
                                return horizontal ? QPoint(t, c.y()) : QPoint(c.x(), t);
                            };
                            const QColor background = image.pixelColor(at(from));
                            const auto difference = [&](int t) {
                                const QColor p = image.pixelColor(at(t));
                                return std::abs(p.red() - background.red()) +
                                       std::abs(p.green() - background.green()) +
                                       std::abs(p.blue() - background.blue());
                            };
                            int first = -1;
                            int last = -1;
                            for (int t = from; t <= to; ++t)
                                if (difference(t) > 24) {
                                    if (first < 0)
                                        first = t;
                                    last = t;
                                }
                            if (first < 0)
                                return {-1, -1, 0, 0};
                            const auto distance = [&](int a, int b) {
                                const QColor p = image.pixelColor(at(a));
                                const QColor q = image.pixelColor(at(b));
                                return std::abs(p.red() - q.red()) +
                                       std::abs(p.green() - q.green()) +
                                       std::abs(p.blue() - q.blue());
                            };
                            return {first, last, distance(first, last),
                                    distance(first + 1, last - 1)};
                        };
                        for (const bool horizontal : {true, false}) {
                            const auto [first, last, outer, inner] = edges(horizontal);
                            const QString side = horizontal ? QStringLiteral("left/right")
                                                            : QStringLiteral("top/bottom");
                            QVERIFY2(first >= 0,
                                     qPrintable(what + QStringLiteral(": no indicator")));
                            QVERIFY2(first >= (horizontal ? clip.left() : clip.top()) &&
                                         last <= (horizontal ? clip.right() : clip.bottom()),
                                     qPrintable(what + QStringLiteral(": %1 edges %2..%3 outside "
                                                                      "the button")
                                                           .arg(side)
                                                           .arg(first)
                                                           .arg(last)));
                            QVERIFY2(outer <= 48 && inner <= 48,
                                     qPrintable(what + QStringLiteral(": the %1 edges differ by %2 "
                                                                      "and %3 (pixels %4..%5)")
                                                           .arg(side)
                                                           .arg(outer)
                                                           .arg(inner)
                                                           .arg(first)
                                                           .arg(last)));
                        }
                    }
                }
            }
        }
    }
}

/** @brief Writes gallery_<scheme>.png of the shared controls when SWMMVIS_CHROME_GALLERY_OUTPUT
 *  names a folder; does nothing otherwise. */
void TestChromeStyle::writeGallery()
{
    const QString output = qEnvironmentVariable("SWMMVIS_CHROME_GALLERY_OUTPUT");
    if (output.isEmpty())
        QSKIP("SWMMVIS_CHROME_GALLERY_OUTPUT not set");
    QVERIFY(QDir().mkpath(output));
    qApp->setStyle(new ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    auto *theme = ThemeManager::instance();
    const struct {
        const char *name;
        ThemeManager::Mode mode;
        ThemeManager::Preference contrast;
    } runs[] = {{"light", ThemeManager::Mode::Light, ThemeManager::Preference::Off},
                {"dark", ThemeManager::Mode::Dark, ThemeManager::Preference::Off},
                {"hc-light", ThemeManager::Mode::Light, ThemeManager::Preference::On},
                {"hc-dark", ThemeManager::Mode::Dark, ThemeManager::Preference::On}};
    for (const auto &run : runs) {
        theme->setMode(run.mode);
        theme->setContrastPreference(run.contrast);
        theme->apply();

        QWidget page;
        page.setAutoFillBackground(true);
        auto *grid = new QVBoxLayout(&page);
        const auto row = [grid](std::initializer_list<QWidget *> widgets) {
            auto *line = new QHBoxLayout;
            for (QWidget *w : widgets)
                line->addWidget(w);
            line->addStretch(1);
            grid->addLayout(line);
        };
        auto *primary = new QPushButton(QStringLiteral("Run"));
        primary->setDefault(true);
        auto *disabled = new QPushButton(QStringLiteral("Disabled"));
        disabled->setEnabled(false);
        auto *flat = new QPushButton(QStringLiteral("Cancel"));
        flat->setFlat(true);
        row({primary, new QPushButton(QStringLiteral("Apply")), flat, disabled});
        auto *hint = new QLineEdit;
        hint->setPlaceholderText(QStringLiteral("Max depth"));
        auto *value = new QLineEdit(QStringLiteral("3.00"));
        auto *readOnly = new QLineEdit(QStringLiteral("648.532"));
        readOnly->setReadOnly(true);
        row({hint, value, readOnly});
        auto *combo = new QComboBox;
        combo->addItems({QStringLiteral("Junctions (11)"), QStringLiteral("Outfalls (1)")});
        auto *editable = new QComboBox;
        editable->setEditable(true);
        editable->addItem(QStringLiteral("1:6,091"));
        auto *spin = new QDoubleSpinBox;
        spin->setValue(4.5);
        auto *offCombo = new QComboBox;
        offCombo->addItem(QStringLiteral("Disabled"));
        offCombo->setEnabled(false);
        row({combo, editable, spin, offCombo});
        auto *visible = new QCheckBox(QStringLiteral("Visible"));
        visible->setChecked(true);
        auto *partial = new QCheckBox(QStringLiteral("Some"));
        partial->setTristate(true);
        partial->setCheckState(Qt::PartiallyChecked);
        auto *replace = new QRadioButton(QStringLiteral("Replace"));
        replace->setChecked(true);
        auto *toggle = new QCheckBox(QStringLiteral("Live rendering"));
        toggle->setProperty("chromeToggle", true);
        toggle->setChecked(true);
        auto *toggleOff = new QCheckBox(QStringLiteral("Show date/time"));
        toggleOff->setProperty("chromeToggle", true);
        row({visible, new QCheckBox(QStringLiteral("Locked")), partial, replace,
             new QRadioButton(QStringLiteral("Add")), toggle, toggleOff});
        auto *tabs = new QTabBar;
        tabs->addTab(QStringLiteral("Layers"));
        tabs->addTab(QStringLiteral("Object Browser"));
        auto *slider = new QSlider(Qt::Horizontal);
        slider->setValue(55);
        slider->setMinimumWidth(160);
        auto *progress = new QProgressBar;
        progress->setValue(62);
        progress->setTextVisible(false);
        progress->setMinimumWidth(160);
        auto *tool = new QToolButton;
        tool->setText(QStringLiteral("Tool"));
        auto *checkedTool = new QToolButton;
        checkedTool->setText(QStringLiteral("Checked"));
        checkedTool->setCheckable(true);
        checkedTool->setChecked(true);
        row({tabs, slider, progress, tool, checkedTool});
        auto *tree = new QTreeWidget;
        tree->setHeaderHidden(true);
        auto *top = new QTreeWidgetItem(tree, {QStringLiteral("SWMM")});
        for (const char *name : {"Junctions 11", "Outfalls 1", "Conduits 11"}) {
            auto *item = new QTreeWidgetItem(top, {QLatin1String(name)});
            item->setCheckState(0, Qt::Checked);
        }
        auto *rasters = new QTreeWidgetItem(tree, {QStringLiteral("Raster Layers")});
        rasters->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
        tree->expandAll();
        tree->setCurrentItem(top->child(0));
        tree->setFixedSize(260, 150);
        auto *table = new QTableWidget(4, 3);
        table->setHorizontalHeaderLabels(
            {QStringLiteral("Name"), QStringLiteral("Node type"), QStringLiteral("Max depth")});
        for (int r = 0; r < 4; ++r) {
            table->setItem(r, 0, new QTableWidgetItem(QStringLiteral("J%1").arg(r + 1)));
            table->setItem(r, 1, new QTableWidgetItem(QStringLiteral("Junction")));
            table->setItem(r, 2, new QTableWidgetItem(QStringLiteral("3.00")));
        }
        table->setAlternatingRowColors(true);
        table->selectRow(1);
        table->setFixedSize(360, 150);
        auto *group = new QGroupBox(QStringLiteral("Group"));
        auto *inside = new QVBoxLayout(group);
        inside->addWidget(new QLabel(QStringLiteral("Card content")));
        row({tree, table, group});
        page.resize(980, 420);
        page.show();
        QTest::qWait(30);
        QPixmap pixmap(page.size() * 2);
        pixmap.setDevicePixelRatio(2.0);
        page.render(&pixmap);
        QVERIFY(pixmap.save(QDir(output).filePath(
            QStringLiteral("gallery_%1.png").arg(QLatin1String(run.name)))));
    }
}

QTEST_MAIN(TestChromeStyle)
#include "test_chrome_style.moc"
