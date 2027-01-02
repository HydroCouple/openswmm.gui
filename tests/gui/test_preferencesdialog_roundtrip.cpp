/**
 * @file      test_preferencesdialog_roundtrip.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Round-trip and structural contract for PreferencesDialog
 *         (workplans/OPTIONS_DIALOG_TABBED_RESTRUCTURE_PLAN_2026-09-07.md §6,
 *         HANDOFF_OPTIONS_DIALOG_TABS §5.2).
 *
 * The dialog had no automated test at all before T7, and T7 folds two of its
 * fifteen sidebar rows into a third as tabs. These three tests pin what the
 * fold must not change:
 *
 *   applyWithNoEditsWritesNothing  Apply with no edits is the identity on
 *                                  PreferencesManager's stored keys. A control
 *                                  that a page move left unread would show up
 *                                  here as its key reverting to a default.
 *   structure                      the twelve sidebar rows and the two inner
 *                                  tab sets, in PLAN §3 order.
 *   noScrollAt1280x800             the reason for the fold: no page needs a
 *                                  scrollbar at 1280x800, on any of its tabs.
 *
 * NORMALIZATION (test 9): PreferencesManager writes back defaults for keys a
 * fresh settings store does not carry, so the FIRST Apply against an empty
 * store legitimately differs. The test therefore snapshots AFTER one Apply and
 * compares against a second — from then on Apply must be the identity.
 *
 * QSettings is redirected to a scratch store in initTestCase(), BEFORE anything
 * can call PreferencesManager::instance(): the manager holds a single
 * default-constructed QSettings inside a function-local static, so it binds to
 * the org/app names and format at that first call and never reloads. Without
 * the redirect this test would edit the developer's real preferences.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/theme/reducedmotion.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"
#include "core/preferencesmanager.h"
#include "ui/dialogs/preferencesdialog.h"
#include "plugins/extensionmanager.h"
#include "plugins/extensionpreferences.h"
#include "ui/dialogs/pluginsdialog.h"
#include "ui/dialogs/simoptions/performancepage.h"
#include "ui/dialogs/simoptions/simoptionscontext.h"
#include "simulation/gpudevicepolicy.h"
#include <openswmm/engine/openswmm_engine.h>

#include <QCoreApplication>
#include <QDir>
#include <QComboBox>
#include <QLineEdit>
#include <QDoubleSpinBox>
#include <QGroupBox>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QStandardItemModel>
#include <QListWidget>
#include <QMap>
#include <QObject>
#include <QRadioButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QScopeGuard>
#include <QSpinBox>
#include <QSettings>
#include <QCheckBox>
#include <QStackedWidget>
#include <QString>
#include <QStringList>
#include <QTabWidget>
#include <QTreeView>
#include <QTreeWidget>
#include <QTest>
#include <QVariant>
#include <QWidget>

namespace
{

/*! Artifacts land under tests/gui/data/ so a failure is inspectable
 *  (CLAUDE.md §4.1 — never a system temp dir). */
/** @brief Resolve retained preferences-test settings/artifact storage.
 * @return prefs_roundtrip_artifacts under SWMMVIS_GUI_TEST_DATA or "."; no directory creation here. */
QString settingsDir()
{
    const QString base = qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."));
    return QDir(base).filePath(QStringLiteral("prefs_roundtrip_artifacts"));
}

/*! Every key/value the store holds, flattened. */
/** @brief Copy every key/value from the current test QSettings namespace.
 * @return Flattened independent settings map, without explicitly synchronizing storage first. */
QMap<QString, QVariant> snapshotSettings()
{
    QMap<QString, QVariant> out;
    QSettings s;
    for (const QString &k : s.allKeys())
        out.insert(k, s.value(k));
    return out;
}

/*! Report the first few differing keys rather than just "maps differ". */
/** @brief Describe up to eight differing settings values.
 * @param[in] a Before snapshot.
 * @param[in] b After snapshot.
 * @return Semicolon-separated key/value transitions and an ellipsis after the eighth difference, or empty when compared values match. Missing keys compare as default invalid QVariant values. */
QString describeDiff(const QMap<QString, QVariant> &a, const QMap<QString, QVariant> &b)
{
    QStringList lines;
    QStringList keys = a.keys();
    for (const QString &k : b.keys())
        if (!keys.contains(k))
            keys << k;
    for (const QString &k : keys) {
        if (a.value(k) == b.value(k))
            continue;
        lines
            << QStringLiteral("%1: %2 -> %3").arg(k, a.value(k).toString(), b.value(k).toString());
        if (lines.size() >= 8) {
            lines << QStringLiteral("...");
            break;
        }
    }
    return lines.join(QStringLiteral("; "));
}

} // namespace

class TestPreferencesDialogRoundtrip : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void applyWithNoEditsWritesNothing();
    void structure();
    void noScrollAt1280x800();
    void extensionsSection();
    void meshDefaultsShareIndependentControls();
    void accessibilityChoicesPersistAndApplyLive();
    void themeChoicesAreCards();
    void selectionPensTreeKeepsItsGroupRow();
    void gpuDeviceIsAComputerPreferenceTheEngineFollows();
    void plotDefaultsUseFormatDecimalsAndCustomRows();
    void keyboardPageShowsTheCommandColumn();
    void lockPlanWhileEditingPersists();
    void onlineTerrainPersists();
    void xsectGeometryDefaultPersists();
    void lightingPersists();
    void installedExtensionsWaitForApply();
    void pluginCatalogueSettingsWaitForApply();
    void pluginsSwitchWritesAfterTheClick();
};

/** @brief Redirect INI settings to retained artifacts before preference singleton creation and clear/synchronize the test store. */
void TestPreferencesDialogRoundtrip::initTestCase()
{
    // Must run before ANYTHING calls PreferencesManager::instance(): the
    // manager's QSettings binds to these at that first call. IniFormat is
    // mandatory — setPath is ignored for NativeFormat on macOS, and without it
    // this test would write to the real store (org "hydrocouple", app "SWMMVis
    // Stormwater Management Model").
    QCoreApplication::setOrganizationName(QStringLiteral("openswmm-test"));
    QCoreApplication::setApplicationName(QStringLiteral("test_preferencesdialog_roundtrip"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    const QString dir = settingsDir();
    QDir().mkpath(dir);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir);

    // Start from a known store so a stale artifact from a previous run cannot
    // make the normalization pass look like a real edit.
    {
        QSettings s;
        s.clear();
        s.sync();
    }
}

/*! Test 9 — an Apply with no edits must not change a single stored key. */
/** @brief Verify a second untouched Apply preserves every stored key after the first Apply materializes defaults. */
void TestPreferencesDialogRoundtrip::applyWithNoEditsWritesNothing()
{
    // Normalization pass: the first Apply against a store with absent keys
    // legitimately materializes their defaults.
    {
        PreferencesDialog warm(nullptr);
        QVERIFY(QMetaObject::invokeMethod(&warm, "onApply", Qt::DirectConnection));
    }
    {
        QSettings s;
        s.sync();
    }
    const QMap<QString, QVariant> before = snapshotSettings();
    QVERIFY2(!before.isEmpty(), "the redirected store is empty after an Apply — the redirect or "
                                "writeToManager() is not wired");

    {
        PreferencesDialog dlg(nullptr);
        QVERIFY(QMetaObject::invokeMethod(&dlg, "onApply", Qt::DirectConnection));
    }
    {
        QSettings s;
        s.sync();
    }
    const QMap<QString, QVariant> after = snapshotSettings();

    QVERIFY2(before == after, qPrintable(QStringLiteral("Apply with no edits changed stored "
                                                        "preferences: %1")
                                             .arg(describeDiff(before, after))));
}

/*! Test 10 — the sidebar rows and the two inner tab sets, in PLAN §3 order. */
/** @brief Verify all sidebar labels and the exact rendering/simulation-default tab labels/order. */
void TestPreferencesDialogRoundtrip::structure()
{
    PreferencesDialog dlg(nullptr);
    auto *cats = dlg.findChild<QListWidget *>(QStringLiteral("categories"));
    QVERIFY2(cats, "the sidebar lost its objectName \"categories\"");

    const QStringList expected{
        QStringLiteral("General"),
        QStringLiteral("Selection"),
        // A single "&": addCategory feeds a QListWidgetItem, which takes no
        // mnemonic, so "&&" would render both ampersands (fixed in 30e1c839).
        QStringLiteral("Canvas & CRS"),
        QStringLiteral("Rendering"),
        QStringLiteral("Simulation"),
        QStringLiteral("Simulation Defaults"),
        QStringLiteral("Object Defaults"),
        QStringLiteral("Map Display"),
        QStringLiteral("3D View"), // P4.5 (3D globe viewer P4 sub-plan R8)
        QStringLiteral("Measure Tool"),
        QStringLiteral("Plots"),
        QStringLiteral("Naming"),
        QStringLiteral("Appearance"),
        QStringLiteral("Keyboard"),
        QStringLiteral("AI providers"),
        // A section header, the installed extensions' enable switches, then the offline
        // switch's page (0191a03f8); extension pages follow it.
        QStringLiteral("Extensions"),
        QStringLiteral("Installed"),
        QStringLiteral("Network"),
    };
    QStringList actual;
    for (int i = 0; i < cats->count(); ++i)
        actual << cats->item(i)->text();
    QCOMPARE(actual, expected);
    // The AI providers page's Work offline link leads to the Network page.
    auto *notice = dlg.findChild<QLabel *>(QStringLiteral("aiNotice"));
    QVERIFY(notice);
    cats->setCurrentRow(int(expected.indexOf(QStringLiteral("AI providers"))));
    dlg.resize(1000, 640);
    dlg.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    QVERIFY(dlg.grab().save(QDir(settingsDir()).filePath("ai-providers.png")));
    emit notice->linkActivated(QStringLiteral("network"));
    QCOMPARE(cats->currentItem()->text(), QStringLiteral("Network"));

    // tabText() is the source text: a literal ampersand in a tab label is
    // "&&", since QTabBar reads a single "&" as a mnemonic (30e1c839).
    const struct {
        const char *tabs;
        QStringList titles;
    } kTabSets[] = {
        {"renderingTabs",
         {QStringLiteral("Labels"),
          QStringLiteral("Network Symbols"), // feedback C14 — was "Links && Nodes"
          QStringLiteral("GPU"), QStringLiteral("2D Mesh Edges")}},
        {"simulationDefaultsTabs",
         {QStringLiteral("Processes && Modules"), QStringLiteral("Hydraulics && Schedule"),
          QStringLiteral("Time Steps && Tolerances"), QStringLiteral("Dynamic Wave"),
          // Seven, not PLAN §3's five: the five 2D
          // groups need 1318 px against a 746 px viewport
          // (measured), so they split three ways.
          QStringLiteral("2D Solver"), QStringLiteral("2D Coupling && Rainfall"),
          QStringLiteral("2D Mesh")}},
    };
    for (const auto &set : kTabSets) {
        auto *tabs = dlg.findChild<QTabWidget *>(QLatin1String(set.tabs));
        QVERIFY2(tabs,
                 qPrintable(QStringLiteral("no QTabWidget named %1").arg(QLatin1String(set.tabs))));
        QStringList got;
        for (int i = 0; i < tabs->count(); ++i)
            got << tabs->tabText(i);
        QVERIFY2(got == set.titles,
                 qPrintable(QStringLiteral("%1: %2 != %3")
                                .arg(QLatin1String(set.tabs), got.join(QStringLiteral(" | ")),
                                     set.titles.join(QStringLiteral(" | ")))));
    }
}

namespace
{
/** @brief Extension page factory standing in for a plugin's registered page. */
class FakePreferencesPage final : public OpenSWMM::Sdk::IPreferencesPageFactory
{
public:
    QString id() const override { return QStringLiteral("sources"); }
    QString title() const override { return QStringLiteral("Data sources"); }
    QWidget *create(OpenSWMM::Sdk::ISettings *) override
    {
        return new QLabel(QStringLiteral("sources"));
    }
    void apply() override {}
    void reset() override {}
};
} // namespace

/*! The EXTENSIONS section of the design mockup: a header row that cannot be chosen, then Network
 *  and each extension's page under its own title. */
/** @brief Verify the extension section header, its pages' titles and pages, and that the keyboard and
 *  openAtCategory skip the header. */
void TestPreferencesDialogRoundtrip::extensionsSection()
{
    QObject owner;
    FakePreferencesPage factory;
    auto &registry = openswmmvis::extensionPreferences();
    registry.append({QStringLiteral("ext.test.sources"), &owner, &factory, nullptr});
    const auto unregister = qScopeGuard([&registry] { registry.removeLast(); });

    PreferencesDialog dlg(nullptr);
    auto *cats = dlg.findChild<QListWidget *>(QStringLiteral("categories"));
    auto *pages = dlg.findChild<QStackedWidget *>(QStringLiteral("pages"));
    QVERIFY(cats && pages);
    QStringList rows;
    for (int i = 0; i < cats->count(); ++i)
        rows << cats->item(i)->text();
    const int header = rows.indexOf(QStringLiteral("Extensions"));
    QVERIFY2(header > 0, qPrintable(rows.join(QStringLiteral(" | "))));
    QCOMPARE(rows.mid(header - 1),
             (QStringList{QStringLiteral("AI providers"), QStringLiteral("Extensions"),
                          QStringLiteral("Installed"), QStringLiteral("Network"),
                          QStringLiteral("Data sources")}));
    QCOMPARE(cats->item(header)->flags() & (Qt::ItemIsSelectable | Qt::ItemIsEnabled),
             Qt::ItemFlags{});

    const auto pageOf = [pages](int row) {
        auto *area = qobject_cast<QScrollArea *>(pages->widget(row));
        return area ? area->widget() : nullptr;
    };
    cats->setCurrentRow(header + 1);
    QCOMPARE(pages->currentWidget(), pages->widget(header + 1));
    QVERIFY(pageOf(header + 1)->findChild<QTreeWidget *>(QStringLiteral("installedExtensions")));
    cats->setCurrentRow(header + 2);
    QVERIFY(pageOf(header + 2)->findChild<QCheckBox *>(QStringLiteral("extensionNetworkOffline")));
    cats->setCurrentRow(header + 3);
    QCOMPARE(pageOf(header + 3)->objectName(), QStringLiteral("ext.test.sources"));

    // The keyboard steps over the header, and asking for it by name selects nothing new.
    dlg.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    cats->setFocus();
    cats->setCurrentRow(header - 1);
    QTest::keyClick(cats, Qt::Key_Down);
    QCOMPARE(cats->currentRow(), header + 1);
    QTest::keyClick(cats, Qt::Key_Up);
    QCOMPARE(cats->currentRow(), header - 1);
    dlg.openAtCategory(QStringLiteral("Extensions"));
    QCOMPARE(cats->currentRow(), header - 1);
}

/*! Test 10 — the point of the fold: nothing scrolls at 1280x800. */
/** @brief Verify non-table-dominated preference pages and their first inner tab set require no vertical page scrolling at 1280 by 800 pixels.
 * Keyboard/Object Defaults are intentionally excluded; the body does not assert every nested table has no scrolling. */
void TestPreferencesDialogRoundtrip::noScrollAt1280x800()
{
    PreferencesDialog dlg(nullptr);
    auto *cats = dlg.findChild<QListWidget *>(QStringLiteral("categories"));
    auto *pages = dlg.findChild<QStackedWidget *>(QStringLiteral("pages"));
    QVERIFY(cats && pages);

    dlg.resize(1280, 800);
    dlg.show();
    QTest::qWait(50);

    // Keyboard is a shortcut table and Object Defaults a per-type property
    // grid; both legitimately scroll their tables rather than their page.
    const QStringList tableDominated{
        QStringLiteral("Keyboard"),
        QStringLiteral("Object Defaults"),
    };
    QStringList overflows;
    for (int r = 0; r < cats->count(); ++r) {
        const QString title = cats->item(r)->text();
        if (tableDominated.contains(title))
            continue;
        cats->setCurrentRow(r);
        auto *sa = qobject_cast<QScrollArea *>(pages->widget(r));
        if (!sa)
            continue;
        QWidget *page = sa->widget();
        const QList<QTabWidget *> inner =
            page ? page->findChildren<QTabWidget *>() : QList<QTabWidget *>{};
        const int nTabs = inner.isEmpty() ? 1 : inner.first()->count();
        for (int t = 0; t < nTabs; ++t) {
            if (!inner.isEmpty())
                inner.first()->setCurrentIndex(t);
            QCoreApplication::processEvents();
            QTest::qWait(10);
            if (sa->verticalScrollBar()->maximum() > 0) {
                overflows << (inner.isEmpty() ? title
                                              : QStringLiteral("%1 › %2").arg(
                                                    title, inner.first()->tabText(t)));
            }
        }
    }
    QVERIFY2(overflows.isEmpty(), qPrintable(QStringLiteral("page(s) still scroll at 1280x800: %1")
                                                 .arg(overflows.join(QStringLiteral(", ")))));
}

/** @brief Verify coarsening, optional maximum size and terrain tolerance persist independently across Apply/reopen.
 * Checks every mesh settings page fits without either scrollbar, retains screenshots and resets 2D preferences to defaults. */
void TestPreferencesDialogRoundtrip::meshDefaultsShareIndependentControls()
{
    PreferencesDialog dialog(nullptr);
    auto *maximumMode = dialog.findChild<QComboBox *>("meshMaximumMode");
    auto *maximum = dialog.findChild<QDoubleSpinBox *>("meshMaxCellSizeSpin");
    auto *toleranceMode = dialog.findChild<QComboBox *>("meshToleranceMode");
    auto *tolerance = dialog.findChild<QDoubleSpinBox *>("meshTerrainTolSpin");
    QVERIFY(maximumMode && maximum && toleranceMode && tolerance);
    auto *coarsen = dialog.findChild<QCheckBox *>("meshCoarsenEnabled");
    auto *passes = dialog.findChild<QSpinBox *>("meshCoarsenPassesSpin");
    QVERIFY(coarsen && passes);
    coarsen->setChecked(true);
    passes->setValue(4);
    maximumMode->setCurrentIndex(1);
    maximum->setValue(50);
    toleranceMode->setCurrentIndex(1);
    tolerance->setValue(.1524);
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
    auto settings = PreferencesManager::instance()->twoDDefaults().resolutionSettings();
    QCOMPARE(settings.coarsenPasses, 4);
    QCOMPARE(settings.maximumM.value(), 50.0);
    QCOMPARE(settings.toleranceM.value(), .1524);
    QVERIFY(!settings.breaklineToleranceM);
    maximumMode->setCurrentIndex(0);
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
    PreferencesDialog reopened(nullptr);
    QVERIFY(reopened.findChild<QCheckBox *>("meshCoarsenEnabled")->isChecked());
    QCOMPARE(reopened.findChild<QSpinBox *>("meshCoarsenPassesSpin")->value(), 4);
    QCOMPARE(reopened.findChild<QComboBox *>("meshMaximumMode")->currentIndex(), 0);
    QCOMPARE(reopened.findChild<QDoubleSpinBox *>("meshTerrainTolSpin")->value(), .1524);
    auto *cats = reopened.findChild<QListWidget *>("categories");
    for (int i = 0; i < cats->count(); ++i)
        if (cats->item(i)->text() == "Simulation Defaults")
            cats->setCurrentRow(i);
    auto *tabs = reopened.findChild<QTabWidget *>("simulationDefaultsTabs");
    QVERIFY(tabs);
    for (int i = 0; i < tabs->count(); ++i)
        if (tabs->tabText(i).contains("Mesh"))
            tabs->setCurrentIndex(i);
    reopened.resize(1280, 800);
    reopened.show();
    QTest::qWait(50);
    QVERIFY(reopened.grab().save(QDir(settingsDir()).filePath("mesh-preferences.png")));
    auto *meshCategories = reopened.findChild<QTreeWidget *>("meshSettingsCategories");
    auto *meshPages = reopened.findChild<QStackedWidget *>("meshSettingsPages");
    QVERIFY(meshCategories && meshPages);
    for (int i = 0; i < meshCategories->topLevelItemCount(); ++i) {
        meshCategories->setCurrentItem(meshCategories->topLevelItem(i));
        QCoreApplication::processEvents();
        auto *scroll = qobject_cast<QScrollArea *>(meshPages->currentWidget());
        QVERIFY(scroll);
        QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
        QCOMPARE(scroll->verticalScrollBar()->maximum(), 0);
        QVERIFY(reopened.grab().save(
            QDir(settingsDir()).filePath(QString("mesh-preferences-%1.png").arg(i))));
    }
    PreferencesManager::instance()->setTwoDDefaults(PreferencesManager::TwoDDefaults{});
}

/**
 * @brief Review A-21: High contrast and Reduce motion are saved, applied live on Apply and shown
 *   again on reopen; the test returns both to Automatic.
 */
void TestPreferencesDialogRoundtrip::accessibilityChoicesPersistAndApplyLive()
{
    using openswmmvis::ui::ThemeManager;
    auto *theme = ThemeManager::instance();
    theme->setSystemSettingsReader([] { return openswmmvis::platform::SystemAccessibility{}; });
    const auto choose = [](PreferencesDialog &dialog, const QString &value) {
        for (const char *name : {"highContrastCombo", "reduceMotionCombo"}) {
            auto *combo = dialog.findChild<QComboBox *>(QString::fromLatin1(name));
            QVERIFY(combo);
            combo->setCurrentIndex(combo->findData(value));
        }
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
    };
    {
        PreferencesDialog dialog(nullptr);
        QCOMPARE(dialog.findChild<QComboBox *>("highContrastCombo")->currentData().toString(),
                 QStringLiteral("Automatic"));
        choose(dialog, QStringLiteral("On"));
    }
    QCOMPARE(PreferencesManager::instance()->appearanceHighContrast(), QStringLiteral("On"));
    QCOMPARE(PreferencesManager::instance()->appearanceReduceMotion(), QStringLiteral("On"));
    QVERIFY(theme->highContrast());
    QVERIFY(openswmmvis::ui::motionReduced());
    PreferencesDialog reopened(nullptr);
    QCOMPARE(reopened.findChild<QComboBox *>("highContrastCombo")->currentData().toString(),
             QStringLiteral("On"));
    QCOMPARE(reopened.findChild<QComboBox *>("reduceMotionCombo")->currentData().toString(),
             QStringLiteral("On"));
    choose(reopened, QStringLiteral("Automatic"));
    QVERIFY(!theme->highContrast());
    QVERIFY(!openswmmvis::ui::motionReduced());
}

/**
 * @brief Interface modernization V6 (design spec section 4): Appearance shows the three theme
 *   choices as cards, a miniature window over the choice and its subtitle. Exactly one is chosen;
 *   a click anywhere on a card chooses it; the chosen card has a 2 px accent outline and the
 *   others a 1 px hairline; Apply saves the choice. The High contrast and Reduce motion help is
 *   shown under their combo boxes. The test returns the theme to System.
 */
void TestPreferencesDialogRoundtrip::themeChoicesAreCards()
{
    using openswmmvis::ui::ThemeManager;
    PreferencesManager::instance()->setAppearanceMode(QStringLiteral("System"));
    ThemeManager::instance()->setMode(ThemeManager::Mode::System);
    PreferencesDialog dialog(nullptr);
    dialog.openAtCategory(QStringLiteral("Appearance"));
    dialog.resize(1100, 760);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    const QList<QWidget *> cards =
        dialog.findChildren<QWidget *>(QStringLiteral("appearanceThemeCard"));
    QCOMPARE(cards.size(), 3);
    QStringList titles;
    int chosen = 0;
    for (QWidget *card : cards) {
        auto *radio = card->findChild<QRadioButton *>();
        QVERIFY(radio);
        titles << radio->text();
        chosen += radio->isChecked() ? 1 : 0;
    }
    QCOMPARE(titles, (QStringList{QStringLiteral("&System"), QStringLiteral("&Light"),
                                  QStringLiteral("&Dark")}));
    QCOMPARE(chosen, 1);
    QVERIFY(cards[0]->findChild<QRadioButton *>()->isChecked());

    // A click on the miniature window, away from the radio, chooses the card.
    QTest::mouseClick(cards[2], Qt::LeftButton, {}, QPoint(cards[2]->width() / 2, 24));
    QVERIFY(cards[2]->findChild<QRadioButton *>()->isChecked());
    QVERIFY(!cards[0]->findChild<QRadioButton *>()->isChecked());

    const openswmmvis::ui::ThemeColors &c = ThemeManager::instance()->colors();
    const QImage picked = cards[2]->grab().toImage();
    const QImage other = cards[1]->grab().toImage();
    const int y = picked.height() / 2;
    QCOMPARE(picked.pixelColor(0, y).name(), c.accent.name());
    QCOMPARE(picked.pixelColor(1, y).name(), c.accent.name());
    QCOMPARE(other.pixelColor(0, y).name(), c.border.name());
    QCOMPARE(other.pixelColor(1, y).name(), c.surfaceRaised.name());

    for (const char *name : {"highContrast", "reduceMotion"}) {
        auto *combo =
            dialog.findChild<QComboBox *>(QStringLiteral("%1Combo").arg(QLatin1String(name)));
        auto *help = dialog.findChild<QLabel *>(QStringLiteral("%1Help").arg(QLatin1String(name)));
        QVERIFY(combo && help);
        QVERIFY(help->isVisible());
        QCOMPARE(help->text(), combo->toolTip());
    }

    QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
    QCOMPARE(PreferencesManager::instance()->appearanceMode(), QStringLiteral("Dark"));
    PreferencesManager::instance()->setAppearanceMode(QStringLiteral("System"));
    ThemeManager::instance()->setMode(ThemeManager::Mode::System);
}

/**
 * @brief Interface modernization V7 (found in the figure recapture): on Preferences → Selection the
 *   pens tree draws its group row in the model's own colors (QPropertyModel's class row is light
 *   text on gray, so without them the label vanishes into the row), in light and dark. The test
 *   returns the theme to System.
 */
void TestPreferencesDialogRoundtrip::selectionPensTreeKeepsItsGroupRow()
{
    using openswmmvis::ui::ThemeManager;
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        PreferencesDialog dialog(nullptr);
        dialog.openAtCategory(QStringLiteral("Selection"));
        dialog.resize(1100, 760);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));

        QTreeView *tree = nullptr;
        for (auto *box : dialog.findChildren<QGroupBox *>())
            if (box->title() == QStringLiteral("Selection Pens && Fills"))
                tree = box->findChild<QTreeView *>();
        QVERIFY(tree && tree->isVisible());

        const QModelIndex group = tree->model()->index(0, 1);
        const QColor fill = qvariant_cast<QColor>(group.data(Qt::BackgroundRole));
        QVERIFY(fill.isValid());
        const QImage image = tree->viewport()->grab().toImage();
        const QPoint at = tree->visualRect(group).center() * image.devicePixelRatio();
        QCOMPARE(image.pixelColor(at).name(), fill.name());
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::System);
}

/**
 * @brief The GPU device is a preference of this computer: it is stored, the startup
 *   controller hands it to the engine, and the System / Performance page lists the devices the
 *   engine sees (hidden when there are none) and saves the choice. With
 *   OPENSWMM_GPU_PLUGIN_PATH at the engine's gpu-fakes folder the page lists two CUDA devices,
 *   the second refused.
 */
void TestPreferencesDialogRoundtrip::gpuDeviceIsAComputerPreferenceTheEngineFollows()
{
    if (qEnvironmentVariableIsSet("OPENSWMM_GPU_DEVICE"))
        QSKIP("OPENSWMM_GPU_DEVICE overrides the preference inside the engine");
    auto *prefs = PreferencesManager::instance();
    const auto engineDevice = [] {
        int index = -2;
        return swmm_gpu_get_device(&index) == SWMM_OK ? index : -2;
    };
    QCOMPARE(prefs->gpuDevice(), -1);
    openswmmvis::simulation::followGpuDevicePreference();
    QCOMPARE(engineDevice(), -1);

    prefs->setGpuDevice(1);
    QCOMPARE(prefs->gpuDevice(), 1);
    QCOMPARE(QSettings().value(QStringLiteral("SWMMVis/Preferences/Simulation/GpuDevice")).toInt(),
             1);
    QCOMPARE(engineDevice(), 1);
    prefs->setGpuDevice(-7);
    QCOMPARE(prefs->gpuDevice(), 1);

    openswmmvis::ui::SimOptionsContext ctx(nullptr, nullptr, nullptr, {});
    ctx.backends().refresh(nullptr);
    openswmmvis::ui::PerformancePage page(ctx);
    page.read();
    auto *group = page.findChild<QGroupBox *>(QStringLiteral("gpuDeviceGroup"));
    auto *combo = page.findChild<QComboBox *>(QStringLiteral("gpuDeviceCombo"));
    auto *note = page.findChild<QLabel *>(QStringLiteral("gpuDeviceNote"));
    QVERIFY(group && combo && note);
    const auto &devices = ctx.backends().gpuDevices();
    QCOMPARE(group->isVisibleTo(&page), !devices.isEmpty());
    if (devices.isEmpty()) {
        // Nothing to choose from leaves the choice alone.
        QCOMPARE(combo->count(), 0);
        QCOMPARE(page.write(), 0);
        QCOMPARE(prefs->gpuDevice(), 1);
    } else {
        QCOMPARE(combo->count(), devices.size() + 1);
        QCOMPARE(combo->itemData(0).toInt(), -1);
        auto *items = qobject_cast<QStandardItemModel *>(combo->model());
        QVERIFY(items);
        for (int i = 0; i < devices.size(); ++i) {
            const auto &device = devices.at(i);
            const int row = i + 1;
            QVERIFY2(combo->itemText(row).startsWith(
                         QStringLiteral("%1 %2 · %3").arg(device.backend).arg(device.index).arg(
                             device.name)),
                     qPrintable(combo->itemText(row)));
            QCOMPARE(combo->itemData(row).toInt(), device.index);
            QCOMPARE(items->item(row)->isEnabled(), device.usable);
            if (!device.usable)
                QCOMPARE(combo->itemData(row, Qt::ToolTipRole).toString(), device.reason);
        }
        QCOMPARE(combo->currentData().toInt(), 1);
        QVERIFY2(note->text().contains(QStringLiteral("not saved with the model")),
                 qPrintable(note->text()));

        // A choice this computer does not have is shown, not dropped.
        prefs->setGpuDevice(9);
        page.read();
        QCOMPARE(combo->count(), devices.size() + 2);
        QCOMPARE(combo->currentData().toInt(), 9);
        QVERIFY(combo->currentText().contains(QStringLiteral("not found")));

        combo->setCurrentIndex(0);
        QCOMPARE(page.write(), 0);
        QCOMPARE(prefs->gpuDevice(), -1);
        QCOMPARE(engineDevice(), -1);
    }
    prefs->setGpuDevice(-1);
    QCOMPARE(engineDevice(), -1);
}

/**
 * @brief Plots: per axis a Number format combo (General (%g) first and the default), a Decimals
 *   spin box 0-10 and an editable Custom format combo of printf specs; Apply saves all three and
 *   a reopened dialog shows them. The test returns the Y axis to its defaults.
 */
/** @brief Verify Preferences opened at Keyboard shows the Command column: openAtCategory restores
 *  the layout before that page is laid out, which once froze the stretching column at zero. */
void TestPreferencesDialogRoundtrip::keyboardPageShowsTheCommandColumn()
{
    PreferencesDialog dialog(nullptr);
    dialog.resize(1100, 700);
    dialog.openAtCategory(QStringLiteral("Keyboard"));
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    auto *tree = dialog.findChild<QTreeWidget *>(QStringLiteral("shortcutEditorTree"));
    QVERIFY(tree);
    QTRY_VERIFY(tree->isVisible());
    QCOMPARE(tree->header()->sectionResizeMode(0), QHeaderView::Stretch);
    QTRY_VERIFY(tree->columnWidth(0) > tree->viewport()->width() / 3);
}

void TestPreferencesDialogRoundtrip::plotDefaultsUseFormatDecimalsAndCustomRows()
{
    auto *prefs = PreferencesManager::instance();
    {
        PreferencesDialog dialog(nullptr);
        for (const char *axis : {"X", "Y"}) {
            auto *format =
                dialog.findChild<QComboBox *>(QStringLiteral("plot%1FormatCombo").arg(axis));
            auto *decimals =
                dialog.findChild<QSpinBox *>(QStringLiteral("plot%1DecimalsSpin").arg(axis));
            auto *custom =
                dialog.findChild<QComboBox *>(QStringLiteral("plot%1CustomFormatCombo").arg(axis));
            QVERIFY2(format && decimals && custom, axis);
            QCOMPARE(format->count(), 7);
            QCOMPARE(format->itemText(0), QStringLiteral("General (%g)"));
            QCOMPARE(format->currentText(), QStringLiteral("General (%g)"));
            QCOMPARE(decimals->minimum(), 0);
            QCOMPARE(decimals->maximum(), 10);
            QVERIFY(custom->isEditable());
            QCOMPARE(custom->itemText(0), QStringLiteral("%g"));
            QCOMPARE(custom->currentText(), QStringLiteral("%g"));
        }
        auto *format = dialog.findChild<QComboBox *>(QStringLiteral("plotYFormatCombo"));
        format->setCurrentIndex(format->findText(QStringLiteral("Custom")));
        dialog.findChild<QSpinBox *>(QStringLiteral("plotYDecimalsSpin"))->setValue(3);
        dialog.findChild<QComboBox *>(QStringLiteral("plotYCustomFormatCombo"))
            ->setEditText(QStringLiteral("%.1f m"));
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
    }
    QCOMPARE(prefs->plotYAxisFormatMode(), 6); // NumberFormatMode::Custom
    QCOMPARE(prefs->plotYAxisPrecision(), 3);
    QCOMPARE(prefs->plotYAxisCustomFormat(), QStringLiteral("%.1f m"));
    QCOMPARE(prefs->plotYAxisFormat().format(12.345), QStringLiteral("12.3 m"));
    {
        PreferencesDialog reopened(nullptr);
        QCOMPARE(reopened.findChild<QComboBox *>(QStringLiteral("plotYFormatCombo"))->currentText(),
                 QStringLiteral("Custom"));
        QCOMPARE(reopened.findChild<QSpinBox *>(QStringLiteral("plotYDecimalsSpin"))->value(), 3);
        QCOMPARE(reopened.findChild<QComboBox *>(QStringLiteral("plotYCustomFormatCombo"))
                     ->currentText(),
                 QStringLiteral("%.1f m"));
    }
    prefs->setPlotYAxisFormatMode(5);
    prefs->setPlotYAxisPrecision(2);
    prefs->setPlotYAxisCustomFormat(QStringLiteral("%g"));
}

/** @brief 3D globe viewer P4.5 (P4 sub-plan R8): 3D View › Lock plan view while editing, off by
 *  default, reaches PreferencesManager on Apply and shows again on reopen. */
void TestPreferencesDialogRoundtrip::lockPlanWhileEditingPersists()
{
    PreferencesManager *prefs = PreferencesManager::instance();
    QVERIFY(!prefs->lockPlanWhileEditing());
    PreferencesDialog dialog(nullptr);
    auto *box = dialog.findChild<QCheckBox *>(QStringLiteral("lockPlanWhileEditing"));
    QVERIFY(box);
    QCOMPARE(box->text(), QStringLiteral("Lock plan view while editing"));
    QVERIFY(!box->isChecked());
    box->setChecked(true);
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
    QVERIFY(prefs->lockPlanWhileEditing());
    PreferencesDialog reopened(nullptr);
    auto *again = reopened.findChild<QCheckBox *>(QStringLiteral("lockPlanWhileEditing"));
    QVERIFY(again && again->isChecked());
    again->setChecked(false);
    QVERIFY(QMetaObject::invokeMethod(&reopened, "onApply", Qt::DirectConnection));
    QVERIFY(!prefs->lockPlanWhileEditing());
}

/** @brief Online terrain (2026-12-19): Ask by default; each choice reaches PreferencesManager on
 *  Apply and shows again on reopen, so a "Never" is as easy to take back as it was to give. */
void TestPreferencesDialogRoundtrip::onlineTerrainPersists()
{
    using Choice = PreferencesManager::OnlineTerrain;
    PreferencesManager *prefs = PreferencesManager::instance();
    QVERIFY(prefs->onlineTerrain() == Choice::Ask);
    for (const Choice choice : {Choice::Never, Choice::Always, Choice::Ask}) {
        PreferencesDialog dialog(nullptr);
        auto *combo = dialog.findChild<QComboBox *>(QStringLiteral("onlineTerrain"));
        QVERIFY(combo);
        combo->setCurrentIndex(combo->findData(int(choice)));
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
        QVERIFY(prefs->onlineTerrain() == choice);
        PreferencesDialog reopened(nullptr);
        auto *again = reopened.findChild<QComboBox *>(QStringLiteral("onlineTerrain"));
        QVERIFY(again);
        QCOMPARE(again->currentData().toInt(), int(choice));
    }
}

/*! GUI issue #15: the new-project XSECT_GEOMETRY default, LEGACY, is a Simulation Defaults
 *  choice that persists through Apply and a reopened dialog. */
void TestPreferencesDialogRoundtrip::xsectGeometryDefaultPersists()
{
    PreferencesManager *prefs = PreferencesManager::instance();
    QCOMPARE(prefs->simulationDefaults().xsectGeometry, QStringLiteral("LEGACY"));
    PreferencesDialog dialog(nullptr);
    auto *combo = dialog.findChild<QComboBox *>(QStringLiteral("simXsectGeometryCombo"));
    QVERIFY(combo);
    QCOMPARE(combo->currentData().toString(), QStringLiteral("LEGACY"));
    combo->setCurrentIndex(combo->findData(QStringLiteral("EXACT")));
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
    QCOMPARE(prefs->simulationDefaults().xsectGeometry, QStringLiteral("EXACT"));
    PreferencesDialog reopened(nullptr);
    auto *again = reopened.findChild<QComboBox *>(QStringLiteral("simXsectGeometryCombo"));
    QVERIFY(again);
    QCOMPARE(again->currentData().toString(), QStringLiteral("EXACT"));
    again->setCurrentIndex(again->findData(QStringLiteral("LEGACY")));
    QVERIFY(QMetaObject::invokeMethod(&reopened, "onApply", Qt::DirectConnection));
    QCOMPARE(prefs->simulationDefaults().xsectGeometry, QStringLiteral("LEGACY"));
}

/*! 3D globe viewer P4 sub-plan R30: the sun's azimuth, altitude and the shading strength live on
 *  the 3D View page, default 315 / 45 / 65 %, and round-trip through Apply and Reset. R38 (owner
 *  2026-12-08): the sun's brightness joins them, 50-150 %, default 100 %. */
void TestPreferencesDialogRoundtrip::lightingPersists()
{
    PreferencesManager *prefs = PreferencesManager::instance();
    QCOMPARE(prefs->sunAzimuth(), 315.0);
    QCOMPARE(prefs->sunAltitude(), 45.0);
    QCOMPARE(prefs->shadingStrength(), 0.65);
    QCOMPARE(prefs->sunBrightness(), 1.0);
    PreferencesDialog dialog(nullptr);
    auto *azimuth = dialog.findChild<QDoubleSpinBox *>(QStringLiteral("sunAzimuth"));
    auto *altitude = dialog.findChild<QDoubleSpinBox *>(QStringLiteral("sunAltitude"));
    auto *strength = dialog.findChild<QSpinBox *>(QStringLiteral("shadingStrength"));
    auto *brightness = dialog.findChild<QSpinBox *>(QStringLiteral("sunBrightness"));
    QVERIFY(azimuth && altitude && strength && brightness);
    // All four sit on the 3D View page, in a "Lighting" group.
    auto *group = qobject_cast<QGroupBox *>(azimuth->parentWidget());
    QVERIFY(group);
    QCOMPARE(group->title(), QStringLiteral("Lighting"));
    QCOMPARE(altitude->parentWidget(), group);
    QCOMPARE(strength->parentWidget(), group);
    QCOMPARE(brightness->parentWidget(), group);
    QCOMPARE(azimuth->value(), 315.0);
    QCOMPARE(altitude->value(), 45.0);
    QCOMPARE(strength->value(), 65);
    QCOMPARE(brightness->value(), 100);
    QCOMPARE(azimuth->maximum(), 360.0);
    QCOMPARE(altitude->maximum(), 90.0);
    QCOMPARE(strength->maximum(), 100);
    QCOMPARE(brightness->minimum(), 50);
    QCOMPARE(brightness->maximum(), 150);
    QCOMPARE(brightness->suffix(), QStringLiteral(" %"));

    int changes = 0;
    connect(prefs, &PreferencesManager::preferenceChanged, this,
            [&](const QString &group, const QString &key) {
                if (group == QLatin1String("View3D") && key.startsWith(QLatin1String("Sun")))
                    ++changes;
                if (group == QLatin1String("View3D") && key == QLatin1String("ShadingStrength"))
                    ++changes;
            });
    azimuth->setValue(90.0);
    altitude->setValue(20.0);
    strength->setValue(100);
    brightness->setValue(130);
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
    QCOMPARE(prefs->sunAzimuth(), 90.0);
    QCOMPARE(prefs->sunAltitude(), 20.0);
    QCOMPARE(prefs->shadingStrength(), 1.0);
    QCOMPARE(prefs->sunBrightness(), 1.3);
    QCOMPARE(changes, 4);

    PreferencesDialog reopened(nullptr);
    auto *again = reopened.findChild<QDoubleSpinBox *>(QStringLiteral("sunAzimuth"));
    QVERIFY(again);
    QCOMPARE(again->value(), 90.0);
    QCOMPARE(reopened.findChild<QDoubleSpinBox *>(QStringLiteral("sunAltitude"))->value(), 20.0);
    QCOMPARE(reopened.findChild<QSpinBox *>(QStringLiteral("shadingStrength"))->value(), 100);
    QCOMPARE(reopened.findChild<QSpinBox *>(QStringLiteral("sunBrightness"))->value(), 130);
    QVERIFY(QMetaObject::invokeMethod(&reopened, "onResetToDefaults", Qt::DirectConnection));
    QCOMPARE(again->value(), 315.0);
    QCOMPARE(reopened.findChild<QSpinBox *>(QStringLiteral("sunBrightness"))->value(), 100);
    QVERIFY(QMetaObject::invokeMethod(&reopened, "onApply", Qt::DirectConnection));
    QCOMPARE(prefs->sunAzimuth(), 315.0);
    QCOMPARE(prefs->sunAltitude(), 45.0);
    QCOMPARE(prefs->shadingStrength(), 0.65);
    QCOMPARE(prefs->sunBrightness(), 1.0);
    // Out-of-range values are clamped by the manager, not stored.
    prefs->setSunAltitude(120.0);
    QCOMPARE(prefs->sunAltitude(), 90.0);
    prefs->setShadingStrength(-1.0);
    QCOMPARE(prefs->shadingStrength(), 0.0);
    prefs->setSunBrightness(3.0);
    QCOMPARE(prefs->sunBrightness(), 1.5);
    prefs->setSunBrightness(0.1);
    QCOMPARE(prefs->sunBrightness(), 0.5);
    // R38: the sun popover's Reset puts all four back at once.
    prefs->setSunAzimuth(10.0);
    prefs->resetLighting();
    QCOMPARE(prefs->sunAzimuth(), 315.0);
    QCOMPARE(prefs->sunAltitude(), 45.0);
    QCOMPARE(prefs->shadingStrength(), 0.65);
    QCOMPARE(prefs->sunBrightness(), 1.0);
}

/** @brief Preferences → Extensions → Installed writes an extension's enable switch on Apply only,
 *  and it and Tools → Plugins… show the same switch either way. The conformance fixture is
 *  found through SWMMVIS_GUI_EXTENSION_PATH, so the store keeps no extension directory. */
void TestPreferencesDialogRoundtrip::installedExtensionsWaitForApply()
{
    auto *manager = openswmmvis::ExtensionManager::instance();
    qputenv("SWMMVIS_GUI_EXTENSION_PATH", QByteArray(SDK_CONFORMANCE_DIRECTORY));
    const auto restore = qScopeGuard([manager] {
        qunsetenv("SWMMVIS_GUI_EXTENSION_PATH");
        QSettings().remove(QStringLiteral("extensions/enabled"));
        manager->rescan();
    });
    manager->rescan();
    const QString id = QStringLiteral("org.openswmm.conformance");
    const QString key = QStringLiteral("extensions/enabled/") + id;
    const auto rowOf = [&id](QTreeWidget *tree) -> QTreeWidgetItem * {
        if (!tree)
            return nullptr;
        QList<QTreeWidgetItem *> pending;
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
            pending << tree->topLevelItem(i);
        while (!pending.isEmpty()) {
            auto *item = pending.takeFirst();
            if (item->data(0, Qt::UserRole).toString() == id)
                return item;
            for (int i = 0; i < item->childCount(); ++i)
                pending << item->child(i);
        }
        return nullptr;
    };
    PluginsDialog plugins(nullptr);
    auto *pluginsTree = plugins.findChild<QTreeWidget *>(QStringLiteral("pluginsTree"));
    QVERIFY(rowOf(pluginsTree));

    {
        PreferencesDialog cancelled(nullptr);
        auto *row =
            rowOf(cancelled.findChild<QTreeWidget *>(QStringLiteral("installedExtensions")));
        QVERIFY(row);
        QCOMPARE(row->text(0), QStringLiteral("SDK conformance"));
        QCOMPARE(row->checkState(0), Qt::Checked);
        row->setCheckState(0, Qt::Unchecked);
        QVERIFY(!QSettings().contains(key));
        cancelled.reject();
    }
    QVERIFY(!QSettings().contains(key));
    QVERIFY(rowOf(pluginsTree));
    QCOMPARE(rowOf(pluginsTree)->checkState(0), Qt::Checked);

    PreferencesDialog dialog(nullptr);
    auto *installed = dialog.findChild<QTreeWidget *>(QStringLiteral("installedExtensions"));
    QVERIFY(rowOf(installed));
    rowOf(installed)->setCheckState(0, Qt::Unchecked);
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
    QCOMPARE(QSettings().value(key).toBool(), false);
    QVERIFY(rowOf(installed) && rowOf(pluginsTree));
    QCOMPARE(rowOf(installed)->checkState(0), Qt::Unchecked);
    QCOMPARE(rowOf(installed)->text(3), QStringLiteral("Disabled"));
    QCOMPARE(rowOf(pluginsTree)->checkState(0), Qt::Unchecked);

    // What the Plugins dialog's checkbox calls; the open Installed page follows.
    manager->setEnabled(id, true);
    QCOMPARE(QSettings().value(key).toBool(), true);
    QVERIFY(rowOf(installed) && rowOf(pluginsTree));
    QCOMPARE(rowOf(installed)->checkState(0), Qt::Checked);
    QCOMPARE(rowOf(pluginsTree)->checkState(0), Qt::Checked);
}

/** @brief Preferences → Network writes the plugin catalogue's settings on Apply only. Apply with
 *  nothing changed answers nothing; a choice made here counts as the answer to the first-use
 *  question in Tools → Plugins…; Reset returns both controls. No request is made by any of it. */
void TestPreferencesDialogRoundtrip::pluginCatalogueSettingsWaitForApply()
{
    QSettings().remove(QStringLiteral("registry"));
    const auto restore = qScopeGuard([] { QSettings().remove(QStringLiteral("registry")); });
    const QString own = QStringLiteral("https://plugins.example-utility.org/hydrocouple/index.json");
    const QString check = QStringLiteral("registry/check");
    {
        PreferencesDialog dialog(nullptr);
        auto *policy = dialog.findChild<QComboBox *>(QStringLiteral("registryCheckPolicy"));
        auto *address = dialog.findChild<QLineEdit *>(QStringLiteral("registryIndexUrl"));
        QVERIFY(policy && address);
        QCOMPARE(policy->currentText(), QStringLiteral("Ask before checking"));
        QVERIFY(address->text().isEmpty());
        QCOMPARE(address->placeholderText(),
                 QStringLiteral("https://registry.hydrocouple.org/index.json"));
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
        QVERIFY(!QSettings().contains(check));
        QVERIFY(!QSettings().contains(QStringLiteral("registry/asked")));
        QVERIFY(!QSettings().contains(QStringLiteral("registry/indexUrl")));

        policy->setCurrentIndex(policy->findText(QStringLiteral("Check at most once a day")));
        address->setText(own);
        QVERIFY(!QSettings().contains(check));
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
        QCOMPARE(QSettings().value(check).toString(), QStringLiteral("daily"));
        QCOMPARE(QSettings().value(QStringLiteral("registry/indexUrl")).toString(), own);
        QCOMPARE(QSettings().value(QStringLiteral("registry/asked")).toBool(), true);
    }
    PreferencesDialog reopened(nullptr);
    auto *policy = reopened.findChild<QComboBox *>(QStringLiteral("registryCheckPolicy"));
    auto *address = reopened.findChild<QLineEdit *>(QStringLiteral("registryIndexUrl"));
    QVERIFY(policy && address);
    QCOMPARE(policy->currentText(), QStringLiteral("Check at most once a day"));
    QCOMPARE(address->text(), own);
    QVERIFY(QMetaObject::invokeMethod(&reopened, "onResetToDefaults", Qt::DirectConnection));
    QCOMPARE(policy->currentText(), QStringLiteral("Ask before checking"));
    QVERIFY(address->text().isEmpty());
    QVERIFY(QMetaObject::invokeMethod(&reopened, "onApply", Qt::DirectConnection));
    QCOMPARE(QSettings().value(check).toString(), QStringLiteral("ask"));
    QVERIFY(!QSettings().contains(QStringLiteral("registry/indexUrl")));
    // Nothing above requested the catalogue, so none was kept.
    QVERIFY(!QSettings().contains(QStringLiteral("registry/lastChecked")));
}

/** @brief Tools → Plugins…'s switch writes the setting after the click, not inside it. Writing
 *  rescans the extensions, and the rescan rebuilds the dialog's tree: done inside itemChanged,
 *  that deleted the row whose QTreeWidgetItem::setData was still running (a use after free).
 *  The test's own slot runs after the dialog's in the same emission and reads only settings. */
void TestPreferencesDialogRoundtrip::pluginsSwitchWritesAfterTheClick()
{
    auto *manager = openswmmvis::ExtensionManager::instance();
    qputenv("SWMMVIS_GUI_EXTENSION_PATH", QByteArray(SDK_CONFORMANCE_DIRECTORY));
    const auto restore = qScopeGuard([manager] {
        qunsetenv("SWMMVIS_GUI_EXTENSION_PATH");
        QSettings().remove(QStringLiteral("extensions/enabled"));
        manager->rescan();
    });
    manager->rescan();
    const QString id = QStringLiteral("org.openswmm.conformance");
    const QString key = QStringLiteral("extensions/enabled/") + id;
    const auto rowOf = [&id](QTreeWidget *tree) -> QTreeWidgetItem * {
        if (!tree)
            return nullptr;
        QList<QTreeWidgetItem *> pending;
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
            pending << tree->topLevelItem(i);
        while (!pending.isEmpty()) {
            auto *item = pending.takeFirst();
            if (item->data(0, Qt::UserRole).toString() == id)
                return item;
            for (int i = 0; i < item->childCount(); ++i)
                pending << item->child(i);
        }
        return nullptr;
    };
    PluginsDialog plugins(nullptr);
    auto *tree = plugins.findChild<QTreeWidget *>(QStringLiteral("pluginsTree"));
    QVERIFY(rowOf(tree));
    QCOMPARE(rowOf(tree)->checkState(0), Qt::Checked);
    bool writtenInsideTheClick = true;
    connect(tree, &QTreeWidget::itemChanged, &plugins,
            [&] { writtenInsideTheClick = QSettings().contains(key); });
    rowOf(tree)->setCheckState(0, Qt::Unchecked);
    QVERIFY(!writtenInsideTheClick);
    QTRY_VERIFY(QSettings().contains(key));
    QCOMPARE(QSettings().value(key).toBool(), false);
    QVERIFY(rowOf(tree));
    QCOMPARE(rowOf(tree)->checkState(0), Qt::Unchecked);
}

QTEST_MAIN(TestPreferencesDialogRoundtrip)
#include "test_preferencesdialog_roundtrip.moc"
