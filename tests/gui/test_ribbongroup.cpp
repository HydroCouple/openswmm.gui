// UI redesign iteration 2 (R2) — ribbon framework unit tests: the pure
// width solver (groups are open or folded, never icon-only; fold priority,
// then trailing-first; non-collapsible clamp; promotion hysteresis), the
// captioned RibbonGroup (defaultAction mirroring, mode switching at constant
// height, measured widths, widget hosts staying rigid, two-row stacks) and the
// last-used RibbonSplitButton (settings restore, promote on trigger AND on
// programmatic toggled(true)).

/**
 * @file      test_ribbongroup.cpp
 * @brief     Tests for ribbongroup.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QtTest/QtTest>

#include <QAction>
#include <QDir>
#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPixmap>
#include <QLayout>
#include <QMainWindow>
#include <QSettings>
#include <QSignalSpy>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include "ui/toolbars/ribboncompactor.h"
#include "ui/toolbars/ribbongroup.h"
#include "ui/toolbars/ribbonlayoutsolver.h"
#include "ui/toolbars/ribbonsplitbutton.h"

using openswmmvis::ui::RibbonFoldPriority;
using openswmmvis::ui::RibbonGroup;
using openswmmvis::ui::RibbonGroupWidths;
using openswmmvis::ui::RibbonMode;
using openswmmvis::ui::RibbonSplitButton;
using openswmmvis::ui::applyRibbonHysteresis;
using openswmmvis::ui::kRibbonRowHeight;
using openswmmvis::ui::solveRibbonModes;

namespace
{

/**
 *
 * @brief Create the deterministic ribbon icon fixture.
 * @return Owned icon backed by a gray 24-by-24-pixel pixmap; requires a GUI
 * application and does not load a resource or write an image.
 *
 */
QIcon testIcon()
{
    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::gray);
    return QIcon(pixmap);
}

/**
 *
 * @brief Allocate a named ribbon action carrying the deterministic test icon.
 * @param parent Borrowed QObject becoming owner; with null parent the caller owns it.
 * @param text Copied action label.
 * @param name Copied QObject identity, not validated for uniqueness.
 * @param checkable Whether the action may hold checked state, default false.
 * @return New parent-owned action pointer; not registered in the global catalog.
 *
 */
QAction *makeAction(QObject *parent, const QString &text, const QString &name,
                    bool checkable = false)
{
    auto *action = new QAction(text, parent);
    action->setObjectName(name);
    action->setIcon(testIcon());
    action->setCheckable(checkable);
    return action;
}

} // namespace

class TestRibbonGroup : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanupTestCase();

    // solver
    void solverFitsAllFull();
    void solverFoldsTrailingFirst();
    void solverFoldsUntilTheRowFits();
    void solverFoldsByPriority();
    void solverNonCollapsibleClamp();
    void solverDegenerateWidths();
    void hysteresisHoldsPromotionsInDeadBand();

    // group
    void geometryFollowsTheSpec();
    void groupMirrorsDefaultAction();
    void groupTracksLateActionIcons();
    void groupIconOverridesTheFoldedFace();
    void groupModeSwitchingKeepsHeight();
    void foldedGroupMenuListsEveryCommand();
    void groupWidthsShrinkAcrossModes();
    void groupWidgetHostIsRigid();
    void aWidgetHostFoldsToItsActionsWhenAsked();
    void groupWidthFollowsAHostedWidget();

    // iteration 3 — honest widths + left-packing + single-tool faces
    void widthForModeRespectsChildMinimumWidth();
    void groupSizePolicyFixedUntilStretchWidget();
    void singleActionGroupNeverCollapses();
    void wrappedLabelFitsRow();
    void largeFacesFillTheContentRow();

    // iteration 4 — vertically stacked label+combo rows in one group
    void stackedComboWrapperFitsRow();
    void actionStackRowsAreIndividualButtons();
    void stackRowsSetTheLabelOffTheIcon();

    // split button
    void splitRestoresLastUsedFromSettings();
    void splitUnknownNameFallsBackToFirst();
    void splitPromotesOnTrigger();
    void splitPromotesOnProgrammaticToggle();

    // compactor (R5)
    void compactorFoldsTrailingGroupWithWidth();
    void compactorLeftPacksWithTrailingSpacer();
    void compactorSkipsSwitchedOffGroups();
    void compactorHysteresisSurvivesGroupSwap();

private:
    void wipeRibbonSettings();

    QVector<RibbonGroupWidths> mThree; // shared solver fixture
};

/**
 *
 * @brief Remove all SWMMVis::Ribbon settings in the current test application namespace without
 * checking sync status.
 *
 */
void TestRibbonGroup::wipeRibbonSettings()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("SWMMVis::Ribbon"));
    settings.remove(QString());
    settings.endGroup();
}

/**
 *
 * @brief Select the isolated ribbongroup-test application identity and create three shared width
 * fixtures of 100 px open and 30 px folded.
 * Clears stored ribbon choices; changes process-global application identity.
 *
 */
void TestRibbonGroup::initTestCase()
{
    QCoreApplication::setOrganizationName(QStringLiteral("openswmm-test"));
    QCoreApplication::setApplicationName(QStringLiteral("ribbongroup-test"));
    const auto directory = qEnvironmentVariable("OPENSWMM_RIBBON_TEST_DIRECTORY",
                                                QCoreApplication::applicationDirPath()) +
                           "/ribbon-group-settings";
    QVERIFY(QDir().mkpath(directory));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory);
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, directory);
    wipeRibbonSettings();

    RibbonGroupWidths g;
    g.full = 100;
    g.collapsed = 30;
    mThree = {g, g, g};
}

/**
 *
 * @brief Clear stored ribbon choices before each test so split-button history does not leak
 * between cases.
 *
 */
void TestRibbonGroup::init()
{
    wipeRibbonSettings();
}

/**
 *
 * @brief Clear the test namespace ribbon settings after the suite.
 *
 */
void TestRibbonGroup::cleanupTestCase()
{
    wipeRibbonSettings();
}

/**
 *
 * @brief Require a 400-pixel width to retain all three 100-pixel groups in Full mode.
 *
 */
void TestRibbonGroup::solverFitsAllFull()
{
    const auto modes = solveRibbonModes(400, mThree, 4);
    QCOMPARE(modes, (QVector<RibbonMode>{RibbonMode::Full, RibbonMode::Full, RibbonMode::Full}));
}

/**
 *
 * @brief Require a 280-pixel width to fold only the last group (no icon-only step in between).
 *
 */
void TestRibbonGroup::solverFoldsTrailingFirst()
{
    // Full row = 308; folding only the trailing group (238) fits 280.
    const auto modes = solveRibbonModes(280, mThree, 4);
    QCOMPARE(modes,
             (QVector<RibbonMode>{RibbonMode::Full, RibbonMode::Full, RibbonMode::Collapsed}));
}

/**
 *
 * @brief Require a 170-pixel width to fold groups from the trailing end until the row fits, the
 * leading group staying open with its labels.
 *
 */
void TestRibbonGroup::solverFoldsUntilTheRowFits()
{
    // Folding the trailing group leaves 238 > 170; folding the middle one too gives
    // 100 + 30 + 30 + 8 = 168, which fits.
    const auto modes = solveRibbonModes(170, mThree, 4);
    QCOMPARE(modes,
             (QVector<RibbonMode>{RibbonMode::Full, RibbonMode::Collapsed, RibbonMode::Collapsed}));
}

/**
 *
 * @brief Fold order D3: a higher fold priority folds first (Import, then Window on Home); equal
 * priorities fold trailing-first; a Never group (Run, Selection) stays open at any width.
 *
 */
void TestRibbonGroup::solverFoldsByPriority()
{
    RibbonGroupWidths g;
    g.full = 100;
    g.collapsed = 30;
    // a Normal · b First · c Early · d Never · e Normal; open row = 500 + 16 = 516.
    QVector<RibbonGroupWidths> groups(5, g);
    groups[1].fold = RibbonFoldPriority::First;
    groups[2].fold = RibbonFoldPriority::Early;
    groups[3].fold = RibbonFoldPriority::Never;
    using M = RibbonMode;
    QCOMPARE(solveRibbonModes(516, groups, 4), (QVector<M>{M::Full, M::Full, M::Full, M::Full,
                                                           M::Full}));
    // b folds first (446) ...
    QCOMPARE(solveRibbonModes(450, groups, 4), (QVector<M>{M::Full, M::Collapsed, M::Full, M::Full,
                                                           M::Full}));
    // ... then c (376) ...
    QCOMPARE(solveRibbonModes(380, groups, 4),
             (QVector<M>{M::Full, M::Collapsed, M::Collapsed, M::Full, M::Full}));
    // ... then the trailing Normal group e (306), then a (236) ...
    QCOMPARE(solveRibbonModes(310, groups, 4),
             (QVector<M>{M::Full, M::Collapsed, M::Collapsed, M::Full, M::Collapsed}));
    QCOMPARE(solveRibbonModes(240, groups, 4),
             (QVector<M>{M::Collapsed, M::Collapsed, M::Collapsed, M::Full, M::Collapsed}));
    // ... and d never folds, even when the row cannot fit.
    QCOMPARE(solveRibbonModes(0, groups, 4),
             (QVector<M>{M::Collapsed, M::Collapsed, M::Collapsed, M::Full, M::Collapsed}));
}

/**
 *
 * @brief Require severe width starvation to fold the outer groups while the noncollapsible middle
 * group stays open with its labels (there is no icon-only mode to fall back to).
 *
 */
void TestRibbonGroup::solverNonCollapsibleClamp()
{
    auto groups = mThree;
    groups[1].collapsible = false;
    const auto modes = solveRibbonModes(10, groups, 4); // can never fit
    QCOMPARE(modes.at(1), RibbonMode::Full);
    QCOMPARE(modes.at(0), RibbonMode::Collapsed);
    QCOMPARE(modes.at(2), RibbonMode::Collapsed);
}

/**
 *
 * @brief Require no groups to yield no modes, zero width to collapse all and negative width to
 * retain one result per group.
 *
 */
void TestRibbonGroup::solverDegenerateWidths()
{
    QCOMPARE(solveRibbonModes(200, {}, 4).size(), 0);
    const auto modes = solveRibbonModes(0, mThree, 4);
    QCOMPARE(modes, (QVector<RibbonMode>{RibbonMode::Collapsed, RibbonMode::Collapsed,
                                         RibbonMode::Collapsed}));
    // Negative width behaves like zero — maximally demoted, no crash.
    QCOMPARE(solveRibbonModes(-50, mThree, 4).size(), 3);
}

/**
 *
 * @brief Require the promotion dead band to keep a group folded at 105 pixels, open it at 140,
 * fold immediately and handle changed group count.
 *
 */
void TestRibbonGroup::hysteresisHoldsPromotionsInDeadBand()
{
    RibbonGroupWidths g;
    g.full = 100;
    g.collapsed = 30;
    const QVector<RibbonGroupWidths> one = {g};

    // 105 px fits Full, but not with 32 fewer — promotion held back.
    QCOMPARE(applyRibbonHysteresis({RibbonMode::Collapsed}, 105, one, 0),
             (QVector<RibbonMode>{RibbonMode::Collapsed}));
    // 140 px sustains Full through the dead band — promotion lands.
    QCOMPARE(applyRibbonHysteresis({RibbonMode::Collapsed}, 140, one, 0),
             (QVector<RibbonMode>{RibbonMode::Full}));
    // Demotions are immediate: no dead band on the way down.
    QCOMPARE(applyRibbonHysteresis({RibbonMode::Full}, 70, one, 0),
             (QVector<RibbonMode>{RibbonMode::Collapsed}));
    // Group-count change falls back to the plain solve.
    QCOMPARE(applyRibbonHysteresis({}, 140, one, 0), (QVector<RibbonMode>{RibbonMode::Full}));
}

/**
 * @brief Interface modernization V3, design spec "Ribbon row": a 96 px row, 26 px icons on large
 * faces, and stack columns of at most two 34 px rows with 18 px icons.
 */
void TestRibbonGroup::geometryFollowsTheSpec()
{
    QCOMPARE(kRibbonRowHeight, 96);
    QCOMPARE(openswmmvis::ui::kRibbonIconFull, 26);
    QCOMPARE(openswmmvis::ui::kRibbonIconStack, 18);
    QCOMPARE(openswmmvis::ui::kRibbonStackRowHeight, 34);
    QCOMPARE(openswmmvis::ui::kRibbonStackRows, 2);
}

/**
 *
 * @brief Require ribbon buttons to retain default-action identity, mirror checked/enabled state
 * and trigger the action once.
 *
 */
void TestRibbonGroup::groupMirrorsDefaultAction()
{
    RibbonGroup group(QStringLiteral("Navigate"));
    QAction *pan = makeAction(&group, QStringLiteral("Pan"), QStringLiteral("actionTestPan"), true);
    QToolButton *button = group.addAction(pan);

    QCOMPARE(button->defaultAction(), pan);
    QCOMPARE(group.buttonForAction(pan), button);

    pan->setChecked(true);
    QVERIFY(button->isChecked());
    pan->setEnabled(false);
    QVERIFY(!button->isEnabled());
    pan->setEnabled(true);

    QSignalSpy spy(pan, &QAction::triggered);
    button->click();
    QCOMPARE(spy.count(), 1);
}

/**
 *
 * @brief Require Full/Collapsed transitions to preserve fixed row height, keep labels on every
 * visible face and leave the commands reachable from the folded face's menu.
 *
 */
void TestRibbonGroup::groupModeSwitchingKeepsHeight()
{
    QWidget host;
    auto *group = new RibbonGroup(QStringLiteral("Project"), &host);
    QAction *a = makeAction(group, QStringLiteral("New"), QStringLiteral("actionTestNew"));
    QAction *b = makeAction(group, QStringLiteral("Open"), QStringLiteral("actionTestOpen"));
    QToolButton *buttonA = group->addAction(a);
    group->addAction(b);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    QCOMPARE(group->height(), kRibbonRowHeight);
    QCOMPARE(buttonA->toolButtonStyle(), Qt::ToolButtonTextUnderIcon);
    QCOMPARE(buttonA->iconSize().width(), openswmmvis::ui::kRibbonIconFull);

    group->setMode(RibbonMode::Collapsed);
    QVERIFY(!buttonA->isVisible());
    QToolButton *popup = nullptr;
    const auto toolButtons = group->findChildren<QToolButton *>();
    for (QToolButton *tb : toolButtons) {
        if (tb->isVisible() && tb->text() == QStringLiteral("Project"))
            popup = tb;
    }
    QVERIFY2(popup, "collapsed popup button not visible");
    QVERIFY(popup->menu());
    QCOMPARE(popup->menu()->actions().size(), 2);
    QCOMPARE(popup->menu()->actions().first(), a);
    QCOMPARE(group->height(), kRibbonRowHeight);
    // The folded face is a large face like the others: icon over its caption, with a chevron.
    QCOMPARE(popup->toolButtonStyle(), Qt::ToolButtonTextUnderIcon);
    QCOMPARE(popup->iconSize().width(), openswmmvis::ui::kRibbonIconFull);
    QCOMPARE(popup->popupMode(), QToolButton::InstantPopup);
    QVERIFY(!popup->icon().isNull());

    group->setMode(RibbonMode::Full);
    QVERIFY(buttonA->isVisible());
    QCOMPARE(buttonA->toolButtonStyle(), Qt::ToolButtonTextUnderIcon);
    QCOMPARE(group->height(), kRibbonRowHeight);
}

/**
 * @brief A folded group's menu lists every command of the group, large faces, stack rows and
 * split-family members alike, in order, each with its text and icon (design spec: "its menu
 * lists every command with icon and text").
 */
void TestRibbonGroup::foldedGroupMenuListsEveryCommand()
{
    QWidget host;
    auto *group = new RibbonGroup(QStringLiteral("Catchment"), &host);
    QList<QAction *> expected;
    const auto make = [group, &expected](const QString &text) {
        QAction *action = makeAction(group, text, QStringLiteral("action") + text);
        expected.append(action);
        return action;
    };
    group->addAction(make(QStringLiteral("Edit")));
    group->addStack({make(QStringLiteral("Subcatchment")), make(QStringLiteral("Rain Gage"))});
    group->addStack({make(QStringLiteral("Snowpack"))});
    group->addFamily(QStringLiteral("climateTest"),
                     {make(QStringLiteral("Temperature")), make(QStringLiteral("Wind"))});
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    group->setMode(RibbonMode::Collapsed);
    QToolButton *folded = nullptr;
    for (QToolButton *button : group->findChildren<QToolButton *>())
        if (button->isVisible()) {
            QVERIFY2(!folded, "more than one face is visible on a folded group");
            folded = button;
        }
    QVERIFY(folded);
    QCOMPARE(folded->text(), QStringLiteral("Catchment"));
    QVERIFY(folded->menu());
    QCOMPARE(folded->menu()->actions(), expected);
    for (QAction *action : folded->menu()->actions()) {
        QVERIFY(!action->text().isEmpty());
        QVERIFY(!action->icon().isNull());
    }
}

/** @brief Icons set or replaced after registration reach regular and collapsed plugin commands. */
void TestRibbonGroup::groupTracksLateActionIcons()
{
    QObject owner;
    auto *first = new QAction("USGS sites", &owner);
    auto *second = new QAction("DEM", &owner);
    RibbonGroup group("Data");
    auto *firstButton = group.addAction(first);
    group.addAction(second);
    group.setMode(RibbonMode::Collapsed);
    QToolButton *collapsed = nullptr;
    for (auto *button : group.findChildren<QToolButton *>())
        if (button->menu())
            collapsed = button;
    QVERIFY(collapsed);
    QVERIFY(collapsed->icon().isNull());
    const auto icon = testIcon();
    first->setIcon(icon);
    QCOMPARE(firstButton->icon().cacheKey(), icon.cacheKey());
    QCOMPARE(collapsed->icon().cacheKey(), icon.cacheKey());
    QPixmap terrain(24, 24);
    terrain.fill(Qt::darkGreen);
    const QIcon terrainIcon(terrain);
    second->setIcon(terrainIcon);
    first->setIcon(QIcon{});
    QCOMPARE(collapsed->icon().cacheKey(), terrainIcon.cacheKey());
    delete first;
    QCOMPARE(group.groupActions(), QList<QAction *>{second});
    second->setIcon(QIcon{});
    QVERIFY(collapsed->icon().isNull());
}

/** @brief A group icon, when set, is what the folded face shows (the mock's folded Import draws
 *  the import glyph); its commands' icons no longer replace it, and clearing it brings back the
 *  first command's icon. */
void TestRibbonGroup::groupIconOverridesTheFoldedFace()
{
    QObject owner;
    auto *first = new QAction("SWMM Output", &owner);
    first->setIcon(testIcon());
    RibbonGroup group("Import");
    group.addStack({first});
    group.setMode(RibbonMode::Collapsed);
    QToolButton *collapsed = nullptr;
    for (auto *button : group.findChildren<QToolButton *>())
        if (button->menu())
            collapsed = button;
    QVERIFY(collapsed);
    QCOMPARE(collapsed->icon().cacheKey(), first->icon().cacheKey());
    QPixmap tray(24, 24);
    tray.fill(Qt::darkBlue);
    const QIcon groupIcon(tray);
    group.setGroupIcon(groupIcon);
    QCOMPARE(collapsed->icon().cacheKey(), groupIcon.cacheKey());
    QPixmap other(24, 24);
    other.fill(Qt::darkRed);
    first->setIcon(QIcon(other));
    QCOMPARE(collapsed->icon().cacheKey(), groupIcon.cacheKey());
    group.setGroupIcon(QIcon{});
    QCOMPARE(collapsed->icon().cacheKey(), first->icon().cacheKey());
}

/**
 *
 * @brief Require the measured four-action width to shrink from Full to Collapsed and match the
 * reported group widths.
 *
 */
void TestRibbonGroup::groupWidthsShrinkAcrossModes()
{
    RibbonGroup group(QStringLiteral("Zoom"));
    for (int i = 0; i < 4; ++i) {
        group.addAction(makeAction(&group, QStringLiteral("Long Command %1").arg(i),
                                   QStringLiteral("actionTestWide%1").arg(i)));
    }
    const int full = group.widthForMode(RibbonMode::Full);
    const int collapsed = group.widthForMode(RibbonMode::Collapsed);
    QVERIFY2(full > collapsed,
             qPrintable(QStringLiteral("full %1 !> collapsed %2").arg(full).arg(collapsed)));

    const RibbonGroupWidths widths = group.groupWidths();
    QCOMPARE(widths.full, full);
    QCOMPARE(widths.collapsed, collapsed);
    QVERIFY(widths.collapsible);
}

/**
 *
 * @brief Require a widget-hosting group to report equal widths in every mode and refuse
 * collapsing into a popup.
 *
 */
void TestRibbonGroup::groupWidgetHostIsRigid()
{
    RibbonGroup group(QStringLiteral("Timeline"));
    group.addAction(makeAction(&group, QStringLiteral("Play"), QStringLiteral("actionTestPlay")));
    group.addWidget(new QComboBox(&group), 1);

    QVERIFY(!group.isCollapsible());
    const RibbonGroupWidths widths = group.groupWidths();
    QCOMPARE(widths.full, widths.collapsed);
    QVERIFY(!widths.collapsible);

    // A fold request keeps the group open — member widgets can't live
    // inside a popup menu.
    group.setMode(RibbonMode::Collapsed);
    QCOMPARE(group.mode(), RibbonMode::Full);
}

/**
 * @brief A widget host asked to fold to its actions folds like an action group (Terrain › 3D
 * Display: its spin box and slider are also in the 3D view's terrain popover, so at narrow widths
 * the folded face lists Hillshade and Elevation Tint); unasked it stays rigid.
 */
void TestRibbonGroup::aWidgetHostFoldsToItsActionsWhenAsked()
{
    RibbonGroup group(QStringLiteral("3D Display"));
    auto *picker = new QComboBox(&group);
    group.addWidget(picker);
    QAction *hillshade =
        makeAction(&group, QStringLiteral("Hillshade"), QStringLiteral("actionTestHillshade"));
    QAction *tint =
        makeAction(&group, QStringLiteral("Elevation Tint"), QStringLiteral("actionTestTint"));
    group.addStack({hillshade, tint});
    QVERIFY(!group.groupWidths().collapsible);

    group.foldToActions();
    const RibbonGroupWidths widths = group.groupWidths();
    QVERIFY(widths.collapsible);
    QVERIFY(widths.collapsed < widths.full);

    group.setMode(RibbonMode::Collapsed);
    QCOMPARE(group.mode(), RibbonMode::Collapsed);
    QVERIFY(!picker->isVisibleTo(&group));
    QToolButton *face = nullptr;
    for (QToolButton *button : group.findChildren<QToolButton *>())
        if (button->isVisibleTo(&group))
            face = button;
    QVERIFY(face);
    QCOMPARE(face->text(), QStringLiteral("3D Display"));
    QVERIFY(face->menu());
    QCOMPARE(face->menu()->actions(), (QList<QAction *>{hillshade, tint}));

    group.setMode(RibbonMode::Full);
    QVERIFY(picker->isVisibleTo(&group));
}

/**
 * @brief A group hosting a picker follows the picker when its size hint grows after the group was
 * measured (Mesh 2D › Mesh: the active-mesh combo sizes to the mesh file name once a project is
 * open), so the faces beside it keep their width and their labels.
 */
void TestRibbonGroup::groupWidthFollowsAHostedWidget()
{
    QWidget host;
    auto *layout = new QHBoxLayout(&host);
    layout->setSizeConstraint(QLayout::SetFixedSize);
    auto *group = new RibbonGroup(QStringLiteral("Mesh"), &host);
    layout->addWidget(group);
    auto *picker = new QWidget(group);
    auto *rows = new QVBoxLayout(picker);
    auto *combo = new QComboBox(picker);
    combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    combo->addItem(QStringLiteral("(none)"));
    rows->addWidget(combo);
    group->addWidget(picker);
    QToolButton *burn = group->addAction(
        makeAction(group, QStringLiteral("Burn Channels"), QStringLiteral("actionTestBurn")));
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    const int before = group->groupWidths().full;

    combo->addItem(QStringLiteral("BellingeSWMM_v021_nopervious_with_a_long_name.2dm"));
    combo->setCurrentIndex(1);
    QTRY_VERIFY2(group->groupWidths().full > before + 100,
                 qPrintable(QStringLiteral("%1 -> %2").arg(before).arg(group->groupWidths().full)));
    QTRY_COMPARE(group->width(), group->groupWidths().full);
    QTRY_COMPARE(burn->width(), burn->sizeHint().width());
}

/**
 *
 * @brief Require group Full width to include an explicit 200-pixel child minimum.
 *
 */
void TestRibbonGroup::widthForModeRespectsChildMinimumWidth()
{
    // An explicit setMinimumWidth is invisible to a raw sizeHint but the
    // inner layout clamps the widget back up to it — the group must
    // advertise at least that much or its children overlap when starved
    // (the analysis 1D/2D combos regression).
    RibbonGroup group(QStringLiteral("Results"));
    auto *combo = new QComboBox(&group);
    combo->setMinimumWidth(200);
    group.addWidget(combo);

    const int full = group.widthForMode(RibbonMode::Full);
    QVERIFY2(full >= 200, qPrintable(QStringLiteral("group width %1 ignores the 200 px "
                                                    "child minimum")
                                         .arg(full)));
}

/**
 *
 * @brief Require groups to stay horizontally Fixed until a positive-stretch child changes the
 * policy to Expanding.
 *
 */
void TestRibbonGroup::groupSizePolicyFixedUntilStretchWidget()
{
    // Fixed by default so the host toolbar can't inflate groups with
    // leftover width; a stretch>0 member widget (the timeline slider)
    // flips the group to Expanding so IT absorbs the slack instead.
    RibbonGroup group(QStringLiteral("Playback"));
    QCOMPARE(group.sizePolicy().horizontalPolicy(), QSizePolicy::Fixed);

    group.addWidget(new QComboBox(&group), 0);
    QCOMPARE(group.sizePolicy().horizontalPolicy(), QSizePolicy::Fixed);

    group.addWidget(new QComboBox(&group), 1);
    QCOMPARE(group.sizePolicy().horizontalPolicy(), QSizePolicy::Expanding);
}

/**
 *
 * @brief Require a single-action group to stay open with its label when asked to fold, while a
 * two-action group can fold.
 *
 */
void TestRibbonGroup::singleActionGroupNeverCollapses()
{
    // One lone tool must never turn into a caption-titled dropdown — its
    // labeled face is about as narrow as a folded one would be.
    RibbonGroup one(QStringLiteral("Edit"));
    one.addAction(
        makeAction(&one, QStringLiteral("Edit Existing"), QStringLiteral("actTestEditOne")));
    QVERIFY(!one.groupWidths().collapsible);
    one.setMode(RibbonMode::Collapsed);
    QCOMPARE(one.mode(), RibbonMode::Full);

    RibbonGroup two(QStringLiteral("Zoom"));
    two.addAction(makeAction(&two, QStringLiteral("In"), QStringLiteral("actTestZoomIn")));
    two.addAction(makeAction(&two, QStringLiteral("Out"), QStringLiteral("actTestZoomOut")));
    QVERIFY(two.groupWidths().collapsible);
    two.setMode(RibbonMode::Collapsed);
    QCOMPARE(two.mode(), RibbonMode::Collapsed);
}

/**
 *
 * @brief Require a two-line action face to be narrower than its single-line peer, both to reserve
 * the same two label lines, and the face to fit the fixed ribbon row with caption.
 *
 */
void TestRibbonGroup::wrappedLabelFitsRow()
{
    // ArcGIS-style two-line faces: an iconText with '\n' renders as two
    // centered lines — narrower than the one-line face — and still inside
    // the fixed row (icon + two lines + caption budget). Every large face
    // reserves two label lines (design spec: labels start under the icon),
    // so a one-line face is as tall as a two-line one.
    RibbonGroup group(QStringLiteral("Analysis"));
    QAction *flat = makeAction(&group, QStringLiteral("Flow Balance Downstream"),
                               QStringLiteral("actTestFlat"));
    QAction *wrapped = makeAction(&group, QStringLiteral("Flow Balance Downstream"),
                                  QStringLiteral("actTestWrapped"));
    wrapped->setIconText(QStringLiteral("Flow Balance\nDownstream"));
    QToolButton *flatButton = group.addAction(flat);
    QToolButton *wrappedButton = group.addAction(wrapped);

    QVERIFY2(wrappedButton->sizeHint().width() < flatButton->sizeHint().width(),
             "wrapping did not narrow the face");
    QCOMPARE(wrappedButton->sizeHint().height(), flatButton->sizeHint().height());

    // Two label lines + the 0.85x caption line must fit the fixed row.
    QFont captionFont = group.font();
    captionFont.setPointSizeF(captionFont.pointSizeF() * 0.85);
    const int captionH = QFontMetrics(captionFont).height();
    QVERIFY2(wrappedButton->sizeHint().height() + captionH + 6 <= kRibbonRowHeight,
             qPrintable(QStringLiteral("button %1 + caption %2 overflow the "
                                       "%3 px row")
                            .arg(wrappedButton->sizeHint().height())
                            .arg(captionH)
                            .arg(kRibbonRowHeight)));
    QCOMPARE(group.sizeHint().height(), kRibbonRowHeight);
}

/**
 * @brief Design spec, Large face: every large face, a split family's and the folded one included,
 * fills the 72 px content row from the group's 6 px top padding (so icons line up across
 * one- and two-line labels), and is as wide as its widest label line plus its 6 px sides, at
 * least 50, so Qt draws every label whole.
 */
void TestRibbonGroup::largeFacesFillTheContentRow()
{
    QWidget host;
    auto *group = new RibbonGroup(QStringLiteral("Catchment"), &host);
    QAction *one = makeAction(group, QStringLiteral("Execute"), QStringLiteral("actionTestOne"));
    QAction *two = makeAction(group, QStringLiteral("Zoom to Selection"),
                              QStringLiteral("actionTestTwo"));
    QAction *narrow = makeAction(group, QStringLiteral("Go"), QStringLiteral("actionTestNarrow"));
    QAction *rain = makeAction(group, QStringLiteral("Rain"), QStringLiteral("actionTestRain"));
    QAction *wind = makeAction(group, QStringLiteral("Wind"), QStringLiteral("actionTestWind"));
    QList<QToolButton *> faces = {group->addAction(one),
                                  group->addAction(two, QStringLiteral("Zoom to\nSelection")),
                                  group->addAction(narrow)};
    faces << group->addFamily(QStringLiteral("testClimate"), {rain, wind});
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    constexpr int kContentRow = 72; // 96 row - 6 / 4 padding - 14 caption
    const auto checkFace = [group](QToolButton *face) {
        QCOMPARE(face->height(), kContentRow);
        QCOMPARE(face->mapTo(group, QPoint(0, 0)).y(), 6);
        int label = 0; // whole pixels at or above the laid-out width, so the label is not elided
        for (const QString &line : face->text().split(QLatin1Char('\n')))
            label = qMax(label, qCeil(QFontMetricsF(face->font()).horizontalAdvance(line)));
        QCOMPARE(face->sizeHint().width(), qMax(label + 12, openswmmvis::ui::kRibbonFaceMinWidth));
    };
    for (QToolButton *face : std::as_const(faces)) {
        checkFace(face);
        if (QTest::currentTestFailed())
            return;
    }
    QCOMPARE(faces.at(2)->sizeHint().width(), openswmmvis::ui::kRibbonFaceMinWidth);

    group->setMode(RibbonMode::Collapsed);
    QToolButton *folded = nullptr;
    for (QToolButton *button : group->findChildren<QToolButton *>())
        if (button->isVisible() && button->text() == QStringLiteral("Catchment"))
            folded = button;
    QVERIFY(folded);
    QTRY_COMPARE(folded->height(), kContentRow);
    checkFace(folded);
}

/**
 * @brief A stack column is at most two real buttons, not a dropdown: each row is bound to its own
 * action with an 18 px icon beside its label, the column fits the 72 px content row of the spec,
 * and the rows fold into the group's menu in order.
 */
void TestRibbonGroup::actionStackRowsAreIndividualButtons()
{
    RibbonGroup group(QStringLiteral("Nodes"));
    QAction *junction = makeAction(&group, QStringLiteral("Junction"),
                                   QStringLiteral("actionJunction"), /*checkable*/ true);
    QAction *outfall = makeAction(&group, QStringLiteral("Outfall"),
                                  QStringLiteral("actionOutfall"), true);
    QAction *storage = makeAction(&group, QStringLiteral("Storage"),
                                  QStringLiteral("actionStorage"), true);
    QAction *divider = makeAction(&group, QStringLiteral("Flow Divider"),
                                  QStringLiteral("actionDivider"), true);
    const auto rows = group.addStack({junction, outfall});
    group.addStack({storage, divider});

    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows[0]->defaultAction(), junction);
    QCOMPARE(rows[1]->defaultAction(), outfall);
    QCOMPARE(group.buttonForAction(outfall), rows[1]);
    QCOMPARE(rows[0]->toolButtonStyle(), Qt::ToolButtonTextBesideIcon);
    QCOMPARE(rows[0]->iconSize(), QSize(openswmmvis::ui::kRibbonIconStack,
                                        openswmmvis::ui::kRibbonIconStack));
    QCOMPARE(rows[0]->height(), openswmmvis::ui::kRibbonStackRowHeight);

    // Checked state belongs to the action, so the row mirrors a tool switch.
    junction->setChecked(true);
    QVERIFY(rows[0]->isChecked());

    auto *column = rows[0]->parentWidget();
    QCOMPARE(column->objectName(), QStringLiteral("ribbonStackColumn"));
    QVERIFY2(column->sizeHint().height() <= 72,
             qPrintable(QStringLiteral("two rows take %1 px").arg(column->sizeHint().height())));
    QCOMPARE(group.sizeHint().height(), kRibbonRowHeight);

    // A third row never joins a column: callers pair the commands.
    QObject extras;
    QCOMPARE(group.addStack({makeAction(&extras, QStringLiteral("A"), QStringLiteral("actA")),
                             makeAction(&extras, QStringLiteral("B"), QStringLiteral("actB")),
                             makeAction(&extras, QStringLiteral("C"), QStringLiteral("actC"))})
                 .size(),
             2);

    const auto widths = group.groupWidths();
    QVERIFY(widths.collapsible);
    QVERIFY2(widths.collapsed < widths.full,
             qPrintable(QStringLiteral("collapsed %1 !< full %2")
                            .arg(widths.collapsed)
                            .arg(widths.full)));
    group.setMode(RibbonMode::Collapsed);
    group.setMode(RibbonMode::Full);
    QCOMPARE(rows[0]->toolButtonStyle(), Qt::ToolButtonTextBesideIcon);

    QCOMPARE(group.groupActions().mid(0, 4),
             (QList<QAction *>{junction, outfall, storage, divider}));
}

/**
 * @brief Design spec, Stack row: the label starts about 7 px after the 18 px icon (Qt's own
 * layout leaves 2 px). Reads the rendered row: blank columns between the icon's last column and
 * the label's first.
 */
void TestRibbonGroup::stackRowsSetTheLabelOffTheIcon()
{
    QWidget host;
    auto *group = new RibbonGroup(QStringLiteral("Nodes"), &host);
    QPixmap square(18, 18);
    square.fill(Qt::black);
    auto *junction = new QAction(QIcon(square), QStringLiteral("Junction"), group);
    QToolButton *row = group->addStack({junction}).first();
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    row->clearFocus(); // the focus ring is not what is read
    QImage image(row->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::white);
    row->render(&image, QPoint(), QRegion(), QWidget::DrawChildren); // no window background
    // The style may fill the row; ink is what is darker than that fill, in the middle rows the
    // icon and the label share (clear of the row's edges).
    const int paper = image.pixelColor(2, image.height() / 2).lightness();
    const auto columnInked = [&image, paper](int x) {
        for (int y = image.height() / 2 - 6; y <= image.height() / 2 + 6; ++y)
            if (paper - image.pixelColor(x, y).lightness() > 60)
                return true;
        return false;
    };
    int x = 2; // inside the row's frame, where the fill was read
    while (x < image.width() && !columnInked(x))
        ++x; // left edge of the icon
    while (x < image.width() && columnInked(x))
        ++x; // past the icon
    const int iconEnd = x;
    while (x < image.width() && !columnInked(x))
        ++x; // the label's first column
    const int gap = x - iconEnd;
    QVERIFY2(iconEnd > 0 && x < image.width() && gap >= 6 && gap <= 9,
             qPrintable(QStringLiteral("icon ends at %1, label starts at %2").arg(iconEnd).arg(x)));
}

/**
 *
 * @brief Require a two-row label/combo wrapper to fit row height, report at least its 260-pixel
 * child width and remain noncollapsible.
 *
 */
void TestRibbonGroup::stackedComboWrapperFitsRow()
{
    // Iteration 4 — the Analysis "Results Layers" group stacks two
    // label+combo rows in a 2x2 grid wrapper so each combo gets the full
    // group width. The wrapper must fit the fixed row height and the
    // group must report at least the wrapper's minimum width (the combos'
    // 260 px minimum flows through the grid layout).
    RibbonGroup group(QStringLiteral("Results Layers"));

    auto *stack = new QWidget(&group);
    auto *grid = new QGridLayout(stack);
    grid->setContentsMargins(6, 0, 4, 0);
    grid->setHorizontalSpacing(4);
    grid->setVerticalSpacing(2);
    grid->addWidget(new QLabel(QStringLiteral("1D results:"), stack), 0, 0);
    auto *combo1D = new QComboBox(stack);
    combo1D->setMinimumWidth(260);
    grid->addWidget(combo1D, 0, 1);
    grid->addWidget(new QLabel(QStringLiteral("2D results:"), stack), 1, 0);
    auto *combo2D = new QComboBox(stack);
    combo2D->setMinimumWidth(260);
    grid->addWidget(combo2D, 1, 1);
    stack->setMinimumWidth(stack->sizeHint().width());
    group.addWidget(stack);

    QCOMPARE(group.sizeHint().height(), kRibbonRowHeight);
    QVERIFY2(stack->sizeHint().height() <= kRibbonRowHeight - 22, // caption + margins budget
             qPrintable(QStringLiteral("stacked rows %1 px overflow the "
                                       "content budget of the %2 px row")
                            .arg(stack->sizeHint().height())
                            .arg(kRibbonRowHeight)));
    QVERIFY2(group.widthForMode(RibbonMode::Full) >= 260,
             "group under-reports the stacked combos' minimum width");
    QVERIFY(!group.isCollapsible()); // widget host stays rigid
}

/**
 *
 * @brief Require a stored action objectName to choose the split-button face while both actions
 * remain in its menu.
 *
 */
void TestRibbonGroup::splitRestoresLastUsedFromSettings()
{
    QWidget host;
    QAction *a =
        makeAction(&host, QStringLiteral("Select"), QStringLiteral("actionTestSelect"), true);
    QAction *b = makeAction(&host, QStringLiteral("Select By Region"),
                            QStringLiteral("actionTestSelectRegion"), true);

    QSettings settings;
    settings.beginGroup(QStringLiteral("SWMMVis::Ribbon"));
    settings.setValue(QStringLiteral("LastUsed/select"), QStringLiteral("actionTestSelectRegion"));
    settings.endGroup();

    RibbonSplitButton button(QStringLiteral("select"), {a, b}, &host);
    QCOMPARE(button.defaultAction(), b);
    QVERIFY(button.menu());
    QCOMPARE(button.menu()->actions().size(), 2);
}

/**
 *
 * @brief Require an unknown saved split-action name to fall back to the first supplied action.
 *
 */
void TestRibbonGroup::splitUnknownNameFallsBackToFirst()
{
    QWidget host;
    QAction *a = makeAction(&host, QStringLiteral("A"), QStringLiteral("actA"));
    QAction *b = makeAction(&host, QStringLiteral("B"), QStringLiteral("actB"));

    QSettings settings;
    settings.beginGroup(QStringLiteral("SWMMVis::Ribbon"));
    settings.setValue(QStringLiteral("LastUsed/fam"), QStringLiteral("doesNotExist"));
    settings.endGroup();

    RibbonSplitButton button(QStringLiteral("fam"), {a, b}, &host);
    QCOMPARE(button.defaultAction(), a);
}

/**
 *
 * @brief Require triggering the second action to promote its split-button face and persist that
 * action name.
 *
 */
void TestRibbonGroup::splitPromotesOnTrigger()
{
    QWidget host;
    QAction *a = makeAction(&host, QStringLiteral("Junction"), QStringLiteral("actJunction"));
    QAction *b = makeAction(&host, QStringLiteral("Outfall"), QStringLiteral("actOutfall"));
    RibbonSplitButton button(QStringLiteral("addNode"), {a, b}, &host);
    QCOMPARE(button.defaultAction(), a);

    b->trigger();
    QCOMPARE(button.defaultAction(), b);

    QSettings settings;
    settings.beginGroup(QStringLiteral("SWMMVis::Ribbon"));
    QCOMPARE(settings.value(QStringLiteral("LastUsed/addNode")).toString(),
             QStringLiteral("actOutfall"));
    settings.endGroup();
}

/**
 *
 * @brief Require programmatic checked-state changes to promote the corresponding split face and
 * retain its checked indicator.
 *
 */
void TestRibbonGroup::splitPromotesOnProgrammaticToggle()
{
    // The tool-sync path: Esc returns to Select by CHECKING the action
    // programmatically (no trigger). The face must follow and show the
    // checked state.
    QWidget host;
    QAction *a = makeAction(&host, QStringLiteral("Select"), QStringLiteral("selA"), true);
    QAction *b =
        makeAction(&host, QStringLiteral("Select By Region"), QStringLiteral("selB"), true);
    RibbonSplitButton button(QStringLiteral("selectFam"), {a, b}, &host);
    QCOMPARE(button.defaultAction(), a);

    b->setChecked(true);
    QCOMPARE(button.defaultAction(), b);
    QVERIFY(button.isChecked());

    a->setChecked(true);
    b->setChecked(false);
    QCOMPARE(button.defaultAction(), a);
    QVERIFY(button.isChecked());
}

/**
 *
 * @brief Require real toolbar resizing to fold the trailing group first, never show an icon-only
 * face, retain its five popup actions and restore Full when wide.
 * The local factory borrows the toolbar, copies caption/prefix and creates the
 * requested actionCount of group-owned actions; it returns a toolbar-owned group.
 * The popup lookup returns a borrowed visible C-caption button or nullptr.
 *
 */
void TestRibbonGroup::compactorFoldsTrailingGroupWithWidth()
{
    using openswmmvis::ui::RibbonCompactor;

    // Host the bar in a QMainWindow exactly like the app does — a
    // standalone QToolBar's overflow machinery doesn't re-layout the way
    // the QMainWindow-managed one does. Short captions keep caption
    // width out of the arithmetic; the trailing group gets five actions
    // so folding it is a big step.
    QMainWindow window;
    auto *barPtr = new QToolBar(&window);
    window.addToolBar(barPtr);
    QToolBar &bar = *barPtr;
    auto makeGroup = [this, &bar](const QString &caption, int actionCount, const QString &prefix) {
        auto *group = new RibbonGroup(caption, &bar);
        for (int i = 0; i < actionCount; ++i)
            group->addAction(makeAction(group, QStringLiteral("%1 Command %2").arg(prefix).arg(i),
                                        prefix + QString::number(i)));
        bar.addWidget(group);
        return group;
    };
    RibbonGroup *g1 = makeGroup(QStringLiteral("A"), 3, QStringLiteral("a"));
    RibbonGroup *g2 = makeGroup(QStringLiteral("B"), 3, QStringLiteral("b"));
    RibbonGroup *g3 = makeGroup(QStringLiteral("C"), 5, QStringLiteral("c"));

    const int f1 = g1->widthForMode(RibbonMode::Full);
    const int f2 = g2->widthForMode(RibbonMode::Full);
    const int f3 = g3->widthForMode(RibbonMode::Full);
    const int col2 = g2->widthForMode(RibbonMode::Collapsed);
    const int col3 = g3->widthForMode(RibbonMode::Collapsed);

    new RibbonCompactor(&bar, {g1, g2, g3});

    // Every visible face on the bar keeps its label, whatever the width.
    const auto iconOnlyFaces = [&bar]() {
        QStringList out;
        for (QToolButton *button : bar.findChildren<QToolButton *>())
            if (button->isVisibleTo(&bar) &&
                (button->toolButtonStyle() == Qt::ToolButtonIconOnly || button->text().isEmpty()))
                out << (button->objectName().isEmpty() ? button->text() : button->objectName());
        return out.join(QStringLiteral(", "));
    };

    // Wide: everything Full.
    window.resize(f1 + f2 + f3 + 120, 220);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QTRY_COMPARE(g3->mode(), RibbonMode::Full);
    QTRY_COMPARE(g1->mode(), RibbonMode::Full);
    QCOMPARE(iconOnlyFaces(), QString());

    // Slightly too narrow for three open groups: the TRAILING group folds
    // first, the leading ones stay Full. (f3 - col3 is large, so the
    // 20 px shave plus toolbar overhead still fits {Full, Full, Collapsed}.)
    window.resize(f1 + f2 + f3 - 20, 220);
    QTRY_COMPARE(g3->mode(), RibbonMode::Collapsed);
    QCOMPARE(g1->mode(), RibbonMode::Full);
    QCOMPARE(g2->mode(), RibbonMode::Full);
    QTRY_COMPARE(iconOnlyFaces(), QString());

    // Much narrower: the middle group folds too, the leading group keeps
    // its labels; the folded faces still reach every action. The toolbar's
    // own relayout (un-hiding the shrunken group) is asynchronous, so
    // the visibility probe retries.
    window.resize(f1 + col2 + col3 + 80, 220);
    QTRY_COMPARE(g2->mode(), RibbonMode::Collapsed);
    QCOMPARE(g3->mode(), RibbonMode::Collapsed);
    QCOMPARE(g1->mode(), RibbonMode::Full);
    QTRY_COMPARE(iconOnlyFaces(), QString());
    const auto findPopup = [g3]() -> QToolButton * {
        const auto buttons = g3->findChildren<QToolButton *>();
        for (QToolButton *tb : buttons)
            if (tb->isVisible() && tb->text() == QStringLiteral("C"))
                return tb;
        return nullptr;
    };
    QTRY_VERIFY2(findPopup() != nullptr, "collapsed popup face not visible");
    QToolButton *popup = findPopup();
    QVERIFY(popup->menu());
    QCOMPARE(popup->menu()->actions().size(), 5);
    QSignalSpy spy(popup->menu()->actions().first(), &QAction::triggered);
    popup->menu()->actions().first()->trigger();
    QCOMPARE(spy.count(), 1);

    // Wide again: promotions land (the huge width holds through the
    // 32 px dead band) and the row returns to Full.
    window.resize(f1 + f2 + f3 + 120, 220);
    QTRY_COMPARE(g3->mode(), RibbonMode::Full);
    QCOMPARE(g1->mode(), RibbonMode::Full);
}

/**
 *
 * @brief Require an expanding trailing spacer to absorb slack without inflating measured group
 * widths and still allow trailing-first demotion.
 * The local factory borrows the toolbar, copies caption/prefix and creates three
 * group-owned actions, returning the toolbar-owned group.
 *
 */
void TestRibbonGroup::compactorLeftPacksWithTrailingSpacer()
{
    using openswmmvis::ui::RibbonCompactor;

    // The app appends an Expanding zero-min spacer to each bar so the
    // Fixed-width groups pack left and leftover width pools at the end.
    // The spacer must neither inflate the groups nor trip the solver
    // (its one extra inter-item spacing is discounted by objectName).
    QMainWindow window;
    auto *bar = new QToolBar(&window);
    window.addToolBar(bar);
    auto makeGroup = [bar](const QString &caption, const QString &prefix) {
        auto *group = new RibbonGroup(caption, bar);
        for (int i = 0; i < 3; ++i)
            group->addAction(makeAction(group, QStringLiteral("%1 Command %2").arg(prefix).arg(i),
                                        prefix + QString::number(i)));
        bar->addWidget(group);
        return group;
    };
    RibbonGroup *g1 = makeGroup(QStringLiteral("A"), QStringLiteral("a"));
    RibbonGroup *g2 = makeGroup(QStringLiteral("B"), QStringLiteral("b"));
    auto *spacer = new QWidget(bar);
    spacer->setObjectName(QStringLiteral("ribbonBarSpacer"));
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    spacer->setMinimumSize(0, 0);
    bar->addWidget(spacer);

    const int f1 = g1->widthForMode(RibbonMode::Full);
    const int f2 = g2->widthForMode(RibbonMode::Full);

    new RibbonCompactor(bar, {g1, g2});

    // Plenty of slack: both Full, and NOT inflated by the leftover —
    // each group's on-screen width equals its measured Full width while
    // the spacer soaks up the rest.
    window.resize(f1 + f2 + 300, 220);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QTRY_COMPARE(g1->mode(), RibbonMode::Full);
    QTRY_COMPARE(g2->mode(), RibbonMode::Full);
    QTRY_COMPARE(g1->width(), f1);
    QTRY_COMPARE(g2->width(), f2);
    QVERIFY2(spacer->width() > 100, qPrintable(QStringLiteral("spacer %1 px did not absorb the "
                                                              "leftover")
                                                   .arg(spacer->width())));

    // Starved: folding still engages with the spacer present.
    window.resize(f1 + f2 - 40, 220);
    QTRY_COMPARE(g2->mode(), RibbonMode::Collapsed);
    QCOMPARE(g1->mode(), RibbonMode::Full);
}

QTEST_MAIN(TestRibbonGroup)
/**
 * @brief A group whose toolbar action is switched off (a contextual group out of context, such as
 * a Mesh 2D process group) takes no row width: the visible groups keep their labels when they
 * fit without it, lose them when it returns, and get them back when it leaves again.
 */
void TestRibbonGroup::compactorSkipsSwitchedOffGroups()
{
    QMainWindow window;
    auto *bar = new QToolBar(&window);
    window.addToolBar(bar);
    QAction *slotA = nullptr, *slotB = nullptr, *slotC = nullptr;
    const auto make = [bar](const QString &caption, int n, const QString &prefix, QAction **slot) {
        auto *group = new RibbonGroup(caption, bar);
        for (int i = 0; i < n; ++i)
            group->addAction(makeAction(group, QStringLiteral("%1 Command %2").arg(prefix).arg(i),
                                        prefix + QString::number(i)));
        *slot = bar->addWidget(group);
        return group;
    };
    RibbonGroup *a = make(QStringLiteral("A"), 3, QStringLiteral("a"), &slotA);
    RibbonGroup *b = make(QStringLiteral("B"), 3, QStringLiteral("b"), &slotB);
    RibbonGroup *c = make(QStringLiteral("C"), 6, QStringLiteral("c"), &slotC);
    const int fa = a->widthForMode(RibbonMode::Full);
    const int fb = b->widthForMode(RibbonMode::Full);
    const int collapsedC = c->widthForMode(RibbonMode::Collapsed);
    slotC->setVisible(false);
    new openswmmvis::ui::RibbonCompactor(bar, {a, b, c});

    window.resize(fa + fb + 800, 220);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const auto available = [bar] {
        const QMargins m = bar->layout()->contentsMargins();
        return bar->contentsRect().width() - m.left() - m.right();
    };
    const int spacing = bar->layout()->spacing();
    // 40 px of slack for A and B: enough to promote (32 px dead band), too
    // little to hold C even collapsed.
    const int target = fa + fb + spacing + 40;
    window.resize(window.width() - (available() - target), 220);
    QTRY_COMPARE(available(), target);
    QVERIFY2(collapsedC + spacing > 40, "fixture: C must not fit in the slack");

    QTRY_COMPARE(a->mode(), RibbonMode::Full);
    QTRY_COMPARE(b->mode(), RibbonMode::Full);
    QTest::qWait(50);
    QCOMPARE(b->mode(), RibbonMode::Full); // C is out of context: no demotion

    slotC->setVisible(true); // C back in context: something must give
    QTRY_VERIFY(b->mode() != RibbonMode::Full || c->mode() == RibbonMode::Collapsed);
    QVERIFY(b->mode() != RibbonMode::Full);

    slotC->setVisible(false); // and out again: A and B get their labels back
    QTRY_COMPARE(b->mode(), RibbonMode::Full);
    QCOMPARE(a->mode(), RibbonMode::Full);
}

/**
 * @brief Swapping one switched-off group for another of the same width (the Mesh 2D process
 * picker) leaves the other groups' modes alone. The hysteresis compares against each group's
 * current mode: a stale or reset seed would promote B, which is folded inside the dead band.
 */
void TestRibbonGroup::compactorHysteresisSurvivesGroupSwap()
{
    QMainWindow window;
    auto *bar = new QToolBar(&window);
    window.addToolBar(bar);
    QAction *slotA = nullptr, *slotB = nullptr, *slotC = nullptr, *slotD = nullptr;
    // Labels come from \a text, object names from \a name: C and D share their
    // text so they measure the same.
    const auto make = [bar](const QString &caption, int n, const QString &text,
                            const QString &name, QAction **slot) {
        auto *group = new RibbonGroup(caption, bar);
        for (int i = 0; i < n; ++i)
            group->addAction(makeAction(group, QStringLiteral("%1 Command %2").arg(text).arg(i),
                                        name + QString::number(i)));
        *slot = bar->addWidget(group);
        return group;
    };
    RibbonGroup *a = make(QStringLiteral("A"), 3, QStringLiteral("a"), QStringLiteral("a"), &slotA);
    RibbonGroup *b = make(QStringLiteral("B"), 3, QStringLiteral("b"), QStringLiteral("b"), &slotB);
    RibbonGroup *c =
        make(QStringLiteral("Process"), 4, QStringLiteral("p"), QStringLiteral("c"), &slotC);
    RibbonGroup *d =
        make(QStringLiteral("Process"), 4, QStringLiteral("p"), QStringLiteral("d"), &slotD);
    slotD->setVisible(false); // C and D take turns, like two process groups
    new openswmmvis::ui::RibbonCompactor(bar, {a, b, c, d});

    const int fa = a->widthForMode(RibbonMode::Full);
    const int fb = b->widthForMode(RibbonMode::Full);
    const int cb = b->widthForMode(RibbonMode::Collapsed);
    const int fc = c->widthForMode(RibbonMode::Full);
    const int cc = c->widthForMode(RibbonMode::Collapsed);
    QCOMPARE(d->widthForMode(RibbonMode::Full), fc);
    QCOMPARE(d->widthForMode(RibbonMode::Collapsed), cc);

    window.resize(fa + fb + fc + 800, 220);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const int spacing = bar->layout()->spacing();
    const auto available = [bar] {
        const QMargins m = bar->layout()->contentsMargins();
        return bar->contentsRect().width() - m.left() - m.right();
    };
    const auto resizeTo = [&](int target) {
        window.resize(window.width() - (available() - target), 220);
        QTRY_COMPARE(available(), target);
    };
    // Narrow: B and C folded. Then 10 px wider than A + B full + C folded:
    // B's promotion is due but lies inside the 32 px dead band, so B holds.
    const int narrow = fa + cb + cc + 2 * spacing;
    const int held = fa + fb + cc + 2 * spacing + 10;
    QVERIFY2(fb - cb >= 22 && fc - cc > 10, "fixture: B and C must have room to fold");
    resizeTo(narrow);
    QTRY_COMPARE(b->mode(), RibbonMode::Collapsed);
    QTRY_COMPARE(c->mode(), RibbonMode::Collapsed);
    resizeTo(held);
    QTest::qWait(50);
    QCOMPARE(a->mode(), RibbonMode::Full);
    QCOMPARE(b->mode(), RibbonMode::Collapsed); // hysteresis holds B
    QCOMPARE(c->mode(), RibbonMode::Collapsed);

    for (int swap = 0; swap < 2; ++swap) {
        QAction *out = swap == 0 ? slotC : slotD;
        QAction *in = swap == 0 ? slotD : slotC;
        RibbonGroup *shown = swap == 0 ? d : c;
        out->setVisible(false);
        in->setVisible(true);
        QTRY_COMPARE(shown->mode(), RibbonMode::Collapsed); // same width, same fit
        QTest::qWait(50);
        QCOMPARE(a->mode(), RibbonMode::Full);
        QCOMPARE(b->mode(), RibbonMode::Collapsed); // a fresh solve would promote it
    }
}

#include "test_ribbongroup.moc"
