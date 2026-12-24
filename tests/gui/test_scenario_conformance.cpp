/**
 * @file      test_scenario_conformance.cpp
 * @brief     The scenario management mockups' screens, built and captured (HydroCouple/openswmm.gui#20,
 *            S10).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The fixture of tests/gui/data/scenario_fixture opens in SWMMVis and each mocked screen is brought
 * to the mockup's state through the app's own commands, then grabbed at the mockup's size in the
 * light and the dark theme into tests/verification/scenario_mgmt_2026-12-19 (01 the main window,
 * 02 New scenario from a run, 03 Commit revision, 04 Apply patch; phase 3's 15a Side by side and
 * 15b Swipe into tests/verification/scenario_mgmt_2026-12-20). The docks and bars the dialogs'
 * own tests do not reach take the shared accessibility checks: mnemonics, names on icon-only
 * buttons and every control reachable with Tab. The fixture's projects go to
 * tests/output/scenario_conformance.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "core/preferencesmanager.h"
#include "data/scenario_fixture/mockup_fixture.h"
#include "dialog_a11y_checks.h"
#include "history/changesetmodel.h"
#include "history/revisiongraphmodel.h"
#include "history/scenarioservice.h"
#include "layers/modellabelslayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/openswmmvisscene.h"
#include "project/projectserializer.h"
#include "selection/selectionmanager.h"
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/applypatchdialog.h"
#include "ui/dialogs/commitrevisiondialog.h"
#include "ui/dialogs/newscenariodialog.h"
#include "ui/dialogs/switchscenariodialog.h"
#include "ui/panels/changedetailspanel.h"
#include "ui/panels/resultdeltasbar.h"
#include "ui/panels/scenariochangespanel.h"
#include "ui/panels/scenariocomparebar.h"
#include "ui/panels/scenariospanel.h"
#include "ui/panels/sidebysideview.h"
#include "ui/theme/chromestyle.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"
#include "ui/toolbars/compacttoolbarcontroller.h"
#include "ui/widgets/maplegendcard.h"
#include "version.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QStatusBar>
#include <QStyleFactory>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QtTest>

using openswmmvis::history::RevisionGraphModel;
using openswmmvis::history::ScenarioService;
using openswmmvis::history::State;
using openswmmvis::ui::ThemeManager;

namespace
{

const QString kOutput = QStringLiteral(SCENARIO_CONFORMANCE_OUTPUT);
const QString kCaptures = QStringLiteral(SCENARIO_CONFORMANCE_CAPTURES);
const QString kPhase3Captures = QStringLiteral(SCENARIO_PHASE3_CAPTURES);

QString revisionLabel(const State &state, const QString &id)
{
    return state.revisionLabel(id);
}

/// Wait for @p condition, polling the event loop; a failed QTRY would wait three times as long.
template <typename Condition> bool waitFor(Condition condition, int ms = 60000)
{
    return QTest::qWaitFor(condition, ms);
}

bool takesTab(const QWidget *w)
{
    return w->isVisible() && w->isEnabled() && (w->focusPolicy() & Qt::TabFocus) &&
           !w->focusProxy() && !w->objectName().startsWith(QLatin1String("qt_"));
}

/// Every visible, enabled control under @p root that takes Tab focus is in the window's Tab
/// order, and Tab goes through them in one run: it leaves @p root once per round.
void assertTabOrderInOneRun(QWidget *root)
{
    QSet<QWidget *> controls;
    for (QWidget *w : root->findChildren<QWidget *>())
        if (takesTab(w))
            controls.insert(w);
    if (controls.isEmpty())
        return;
    QList<QWidget *> chain;
    QWidget *const start = root->window();
    QWidget *w = start;
    do {
        if (takesTab(w))
            chain << w;
        w = w->nextInFocusChain();
    } while (w && w != start && chain.size() < 100000);
    int found = 0, exits = 0;
    for (int i = 0; i < chain.size(); ++i) {
        const bool in = controls.contains(chain[i]);
        found += in ? 1 : 0;
        if (in && !controls.contains(chain[(i + 1) % chain.size()]))
            ++exits;
    }
    QStringList names;
    for (QWidget *c : std::as_const(controls))
        names << c->objectName() + QLatin1Char('/') + QLatin1String(c->metaObject()->className());
    QVERIFY2(found == controls.size(),
             qPrintable(QStringLiteral("%1: %2 of %3 controls in the Tab order (%4)")
                            .arg(root->objectName())
                            .arg(found)
                            .arg(controls.size())
                            .arg(names.join(QStringLiteral(", ")))));
    QVERIFY2(exits <= 1, qPrintable(QStringLiteral("%1: Tab leaves it %2 times a round (%3)")
                                        .arg(root->objectName())
                                        .arg(exits)
                                        .arg(names.join(QStringLiteral(", ")))));
}

void assertA11y(QWidget *root)
{
    QVERIFY(root);
    swmmvis_test::assertMnemonicsUnique(root);
    swmmvis_test::assertNoStrayAmpersands(root);
    swmmvis_test::assertIconButtonsNamed(root);
    assertTabOrderInOneRun(root);
}

/// Drag @p card by @p by from its middle, as the mouse does.
void drag(QWidget &card, const QPoint &by)
{
    const QPoint from(card.width() / 2, card.height() / 2);
    const auto send = [&card](QEvent::Type type, const QPoint &at, Qt::MouseButton button,
                              Qt::MouseButtons buttons) {
        QMouseEvent event(type, QPointF(at), QPointF(card.mapToGlobal(at)), button, buttons,
                          Qt::NoModifier);
        QCoreApplication::sendEvent(&card, &event);
    };
    send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, from + by, Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, from + by, Qt::LeftButton, Qt::NoButton);
}

} // namespace

class TestScenarioConformance : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void fixtureHasTheMockupsState();
    void mainWindow();
    void sideBySide();
    void swipe();
    void newScenarioFromARun();
    void commitRevision();
    void docksAndBarsAreAccessible();
    void aSwitchAndASaveAddNoChanges();
    void applyPatch();
    void legendsMoveAndStayMoved();
    void cleanupTestCase();

private:
    SWMMVisProjectWindow *windowFor(const QString &path) const;
    /// Grab @p widget in the light and the dark theme as <screen>-built.png and
    /// <screen>-built-dark.png in @p folder; @p paint draws on each grab (a menu open over the
    /// window).
    void capture(QWidget *widget, const QString &screen,
                 const std::function<void(QPixmap &)> &paint = {},
                 const QString &folder = kCaptures);
    QString runOn(const QString &revisionLabel) const;

    mockup_fixture::Fixture mFixture;
    SWMMVis *mWin = nullptr;
    QPointer<SWMMVisProjectWindow> mPw;
};

void TestScenarioConformance::initTestCase()
{
    mFixture = mockup_fixture::build(kOutput + QStringLiteral("/fixture"),
                                     QStringLiteral(SCENARIO_CONFORMANCE_MODEL));
    QVERIFY2(mFixture.ok(), qPrintable(mFixture.error));
    QVERIFY(QDir().mkpath(kCaptures));

    // The app's settings go to the output folder, not the user's, and start from none.
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       kOutput + QStringLiteral("/settings"));
    QSettings().clear();
    // The app's style, installed before the window is built as SWMMVisApplication does: without
    // it Fusion fills the status bar's chips with the light palette's white base under their white
    // text (finding 5b of the phase 2 report was this capture, not the app).
    qApp->setStyle(
        new openswmmvis::ui::ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
    // The fixture's author rather than the login name, for the Commit dialog's Author.
    qputenv("OPENSWMM_AUTHOR", "Ada Modeler");

    mWin = new SWMMVis(nullptr);
    mWin->resize(1440, 940);
    mWin->show();
    QVERIFY(QTest::qWaitForWindowExposed(mWin));
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, mFixture.project)));
    QVERIFY(waitFor([this] {
        mPw = windowFor(mFixture.project);
        return mPw && mPw->scenarioService()->changes()->rowCount() > 0;
    }));
    // Its model has [LABELS]; opening it leaves nothing to save (HydroCouple/openswmm.gui#29).
    QVERIFY(!mPw->hasChanges());
}

SWMMVisProjectWindow *TestScenarioConformance::windowFor(const QString &path) const
{
    const QString wanted = QFileInfo(path).absoluteFilePath();
    for (auto *pw : mWin->findChildren<SWMMVisProjectWindow *>())
        if (!pw->isClosing() && pw->modelLayer() &&
            QFileInfo(pw->modelFilePath()).absoluteFilePath() == wanted) {
            ScenarioService *s = pw->scenarioService();
            if (s->isAvailable() && !s->isBusy() && s->state().ok())
                return pw;
        }
    return nullptr;
}

QString TestScenarioConformance::runOn(const QString &label) const
{
    const State &state = mPw->scenarioService()->state();
    for (const auto &run : state.runs)
        if (revisionLabel(state, run.revisionId) == label)
            return run.id;
    return {};
}

void TestScenarioConformance::capture(QWidget *widget, const QString &screen,
                                      const std::function<void(QPixmap &)> &paint,
                                      const QString &folder)
{
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        QTest::qWait(300); // repaint in the new palette
        QPixmap image = widget->grab();
        if (paint)
            paint(image);
        const QString name =
            screen + (mode == ThemeManager::Mode::Light ? QStringLiteral("-built.png")
                                                        : QStringLiteral("-built-dark.png"));
        QVERIFY2(image.save(QDir(folder).filePath(name)), qPrintable(name));
        qInfo().noquote() << "captured" << name << image.size();
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
    QTest::qWait(100);
}

void TestScenarioConformance::fixtureHasTheMockupsState()
{
    const State &state = mPw->scenarioService()->state();
    QCOMPARE(state.revisions.size(), 6);
    const std::pair<const char *, const char *> messages[] = {
        {"R1", "Imported site_drainage_model.inp"},
        {"R2", "Fixed outfall invert"},
        {"R3", "Calibrated roughness"},
        {"R4", "Upsize C4 and C5 to 3.5 ft"},
        {"R5", "Relief storage at J8"},
        {"R6", "Bioretention on S3 and S5"},
    };
    for (const auto &[label, message] : messages) {
        const auto *r = state.revision(mFixture.revisions.value(QLatin1String(label)));
        QVERIFY2(r, label);
        QCOMPARE(revisionLabel(state, r->id), QLatin1String(label));
        QCOMPARE(r->message.section(QLatin1Char('\n'), 0, 0), QLatin1String(message));
    }
    // Run A on R2, Run B on R3, Run C on R5.
    QCOMPARE(state.runs.size(), 3);
    QVERIFY(!runOn(QStringLiteral("R2")).isEmpty());
    QVERIFY(!runOn(QStringLiteral("R3")).isEmpty());
    QVERIFY(!runOn(QStringLiteral("R5")).isEmpty());

    QCOMPARE(state.status.scenario, QStringLiteral("Alt A"));
    QCOMPARE(revisionLabel(state, state.status.baseRevisionId), QStringLiteral("R5"));
    QVERIFY(state.status.dirty);
    QStringList changed;
    for (const auto &o : mPw->scenarioService()->changes()->objectChanges())
        changed << o.objectKind + QLatin1Char(' ') + o.objectId;
    changed.sort();
    qInfo().noquote() << "working copy:" << changed.join(QStringLiteral(", ")) << "counted"
                      << state.changedObjects() << "added" << state.status.added << "removed"
                      << state.status.removed << "modified" << state.status.modified << "moved"
                      << state.status.moved;
    // For review: every change the engine reports.
    QStringList lines;
    for (const auto &c : state.changes)
        lines << QStringLiteral("%1 %2 %3 %4.%5 [%6] -> [%7]")
                     .arg(c.change, c.objectKind, c.objectId, c.table, c.column, c.oldValue,
                          c.newValue);
    QFile out(kOutput + QStringLiteral("/working_copy_changes.txt"));
    QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
    out.write(lines.join(QLatin1Char('\n')).toUtf8() + '\n');
    out.close();
    QCOMPARE(state.changedObjects(), 6);
    QVERIFY2(changed == QStringList({QStringLiteral("link C12"), QStringLiteral("link C3"),
                                     QStringLiteral("link C6"), QStringLiteral("node J4"),
                                     QStringLiteral("node J7"), QStringLiteral("section TAGS")}),
             qPrintable(changed.join(QStringLiteral(", "))));
}

void TestScenarioConformance::mainWindow()
{
    // The first project with history arranged the panes as the mockup draws them
    // (HydroCouple/openswmm.gui#23): Scenarios down the left, Change details down the right,
    // Changes under the map.
    QVERIFY(mWin->mScenariosDock->isVisible());
    QVERIFY(mWin->mChangesDock->isVisible());
    QVERIFY(mWin->mChangeDetailsDock->isVisible());
    QCOMPARE(mWin->dockWidgetArea(mWin->mScenariosDock), Qt::LeftDockWidgetArea);
    QCOMPARE(mWin->dockWidgetArea(mWin->mChangesDock), Qt::BottomDockWidgetArea);
    QCOMPARE(mWin->dockWidgetArea(mWin->mChangeDetailsDock), Qt::RightDockWidgetArea);
    QCOMPARE(mWin->corner(Qt::BottomLeftCorner), Qt::LeftDockWidgetArea);
    QCOMPARE(mWin->corner(Qt::BottomRightCorner), Qt::RightDockWidgetArea);

    // The History tab and Compare with… on the working copy and its base.
    QVERIFY(mWin->mCompactToolbar);
    mWin->mCompactToolbar->setCurrentTab(QStringLiteral("history"));
    auto *compare = mWin->findChild<QAction *>(QStringLiteral("actionCompareWith"));
    QVERIFY(compare && compare->isEnabled());
    compare->trigger();
    auto *bar = mPw->compareBar();
    QVERIFY(waitFor([bar] { return bar->isVisible(); }, 10000));
    bar->ghostCheck()->setChecked(true);
    mWin->mChangesDock->raise();
    mWin->mChangeDetailsDock->show();
    mWin->mChangeDetailsDock->raise();

    // macOS keeps the menu bar outside the window.
    mWin->menuBar()->hide();
    QTest::qWait(200);
    mPw->canvas()->zoomToFullExtent();
    qInfo().noquote() << "compare:" << bar->targetCombo()->currentText() << "against"
                      << bar->baseCombo()->currentText();

    // C6 picked in the Changes table: Change details shows it with its journal note.
    mPw->scenarioService()->changes()->setSelectedObject(QStringLiteral("link"),
                                                         QStringLiteral("C6"));
    auto *details = mWin->mChangeDetailsDock->findChild<openswmmvis::ui::ChangeDetailsPanel *>();
    QVERIFY(details);
    QVERIFY(
        waitFor([details] { return details->titleLabel()->text() == QLatin1String("C6"); }, 10000));
    QVERIFY(waitFor(
        [details] {
            const QString h = details->historyLabel()->text();
            return !h.isEmpty() && !h.startsWith(QLatin1String("Reading"));
        },
        20000));
    qInfo().noquote() << "details:" << details->reasonLabel()->text() << "|"
                      << details->reasonByLabel()->text() << "|" << details->historyLabel()->text();
    QCOMPARE(details->reasonLabel()->text(),
             QStringLiteral("Bulk edit: deepen C6 to 3.5 ft and reline"));
    // Who wrote the note and when, from the journal entry that names C6 (made today).
    QVERIFY2(details->reasonByLabel()->text().startsWith(
                 QStringLiteral("Ada Modeler · journal, today ")),
             qPrintable(details->reasonByLabel()->text()));
    // R4 changed C5, which shares J6 with C6, and left C6 alone, as the mockup lists it.
    QCOMPARE(details->historyLabel()->text(),
             QStringLiteral("R4 · Upsize C4 and C5 to 3.5 ft (C6 untouched)\n"
                            "R1 · Imported site_drainage_model.inp"));
    // C6 moved only because J7 did: its fields make it modified.
    QCOMPARE(details->chipLabel()->text(), QStringLiteral("Modified"));

    auto *status = mWin->findChild<QLabel *>(QStringLiteral("statusBarScenario"));
    QVERIFY(status);
    // Five objects and the TAGS section (C3's tag), each counted once.
    QCOMPARE(status->text(), QStringLiteral("Alt A · 6 uncommitted changes · base R5"));

    // The run menu open on R2's Run A badge, as the mockup shows it.
    auto *panel = mWin->mScenariosPanel;
    QListView *revisions = panel->revisionView();
    QModelIndex r2;
    for (int row = 0; row < revisions->model()->rowCount(); ++row) {
        const QModelIndex i = revisions->model()->index(row, 0);
        if (i.data(RevisionGraphModel::LabelRole).toString() == QLatin1String("R2"))
            r2 = i;
    }
    QVERIFY(r2.isValid());
    revisions->scrollTo(r2);
    const QRect row = revisions->visualRect(r2);
    QMenu *menu = panel->createRunMenu(runOn(QStringLiteral("R2")), panel);
    menu->popup(revisions->viewport()->mapToGlobal(QPoint(row.right() - 64, row.top() + 24)));
    QVERIFY(waitFor([menu] { return menu->isVisible(); }, 5000));
    QStringList entries;
    for (QAction *a : menu->actions())
        if (!a->isSeparator())
            entries << a->text();
    qInfo().noquote() << "run menu:" << entries.join(QStringLiteral(" | "));

    capture(mWin, QStringLiteral("01-main-window"), [this, menu](QPixmap &image) {
        QPainter p(&image);
        p.drawPixmap(menu->mapToGlobal(QPoint()) - mWin->mapToGlobal(QPoint()), menu->grab());
    });
    menu->close();
    menu->deleteLater();

    // A theme change re-colors the values the field table already shows.
    QTableWidget *fields = details->fieldTable();
    QVERIFY(fields->rowCount() > 0);
    ThemeManager::instance()->setMode(ThemeManager::Mode::Dark);
    const openswmmvis::ui::ThemeColors &dark = ThemeManager::instance()->colors();
    QCOMPARE(fields->item(0, 1)->foreground().color(), dark.changeRemovedChipText);
    QCOMPARE(fields->item(0, 2)->foreground().color(), dark.changeAddedChipText);
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

void TestScenarioConformance::sideBySide()
{
    // Screen 15a (phase 3, S8): the working copy beside its base, read-only; J4 picked on both
    // maps and the cursor mirrored. The mockup draws the maps without the docks.
    auto *bar = mPw->compareBar();
    QVERIFY(bar->isVisible());
    QVERIFY(QDir().mkpath(kPhase3Captures));
    QList<QDockWidget *> docks;
    for (QDockWidget *dock : mWin->findChildren<QDockWidget *>())
        if (dock->isVisible())
            docks << dock;
    for (QDockWidget *dock : std::as_const(docks))
        dock->hide();
    // Offscreen, the GPU path draws nothing: the maps are drawn on the CPU, as the app draws
    // them with GPU drawing off.
    PreferencesManager::instance()->setQsgRenderEnabled(false);
    bar->sideBySideButton()->click();
    QVERIFY(
        waitFor([this] { return mPw->sideBySideView() && mPw->sideBySideView()->rightModel(); }));
    openswmmvis::ui::SideBySideView *view = mPw->sideBySideView();
    assertA11y(bar);
    qInfo().noquote() << "side by side:" << bar->targetCombo()->currentText() << "beside"
                      << bar->baseCombo()->currentText();

    // The whole model on each half, clear of the headers and the strip: the right map framed,
    // the left one follows.
    QTest::qWait(200); // the left map settles at its new size
    MapCanvas *right = view->rightCanvas();
    right->setExtent(right->layerExtentInCanvasCRS(view->rightModel()).scaled(1.3), false);
    mPw->selectionManager()->select(SWMMObjectRef(SWMMObjectRef::Node, QStringLiteral("J4")));
    auto *values = view->strip()->findChild<QLabel *>(QStringLiteral("sideBySideStripValues"));
    QVERIFY(values);
    qInfo().noquote() << "strip:" << values->text();
    QVERIFY2(values->text().contains(QLatin1String("Working copy <b>")),
             qPrintable(values->text()));
    // The cursor below J4 on the left map, mirrored on the right one.
    const MapExtent shown = view->leftVisibleExtent();
    Q_EMIT mPw->canvas()->cursorPositionChanged(shown.xMin() + 0.45 * shown.width(),
                                                shown.yMin() + 0.38 * shown.height());
    QTest::qWait(200);

    // The right map draws the revision's model, not only its changes, with its map labels.
    QVERIFY(openswmmvis::layers::findModelLabelsLayer(mPw->canvas()->layers()));
    QVERIFY(openswmmvis::layers::findModelLabelsLayer(right->layers()));
    QImage drawn(right->size(), QImage::Format_ARGB32_Premultiplied);
    drawn.fill(Qt::transparent);
    {
        QPainter p(&drawn);
        const MapExtent e = right->extent();
        right->mapScene()->render(&p, QRectF(QPointF(), right->size()),
                                  QRectF(e.xMin(), -e.yMax(), e.width(), e.height()),
                                  Qt::IgnoreAspectRatio);
    }
    int painted = 0;
    for (int y = 0; y < drawn.height(); y += 2)
        for (int x = 0; x < drawn.width(); x += 2)
            painted += qAlpha(drawn.pixel(x, y)) > 0 ? 1 : 0;
    QVERIFY2(painted > drawn.width() * drawn.height() / 40, qPrintable(QString::number(painted)));

    capture(mWin, QStringLiteral("15a-side-by-side-compare"), {}, kPhase3Captures);
    // The theme changes laid the window out again: the maps are still in step.
    const MapExtent r = right->extent(), l = view->leftVisibleExtent();
    QVERIFY2(qAbs(r.width() - l.width()) < 0.02 * l.width() &&
                 qAbs(r.xMin() - l.xMin()) < 0.02 * l.width() &&
                 qAbs(r.yMax() - l.yMax()) < 0.02 * l.width(),
             qPrintable(QStringLiteral("%1 %2 %3 / %4 %5 %6")
                            .arg(r.xMin())
                            .arg(r.yMax())
                            .arg(r.width())
                            .arg(l.xMin())
                            .arg(l.yMax())
                            .arg(l.width())));

    // As it was for the screens after this one.
    bar->overlayButton()->click();
    QVERIFY(!mPw->sideBySideView());
    PreferencesManager::instance()->setQsgRenderEnabled(true);
    for (QDockWidget *dock : std::as_const(docks))
        dock->show();
    mWin->mChangesDock->raise();
    mWin->mChangeDetailsDock->raise();
    mPw->scenarioService()->changes()->setSelectedObject(QStringLiteral("link"),
                                                         QStringLiteral("C6"));
    mPw->canvas()->zoomToFullExtent();
}

void TestScenarioConformance::swipe()
{
    // Screen 15b (follow-up F4): the working copy left of the divider and R5 right of it, as one
    // picture, J4 picked. The divider in the middle: on this fixture's framing it splits the
    // network between the added conduit (left) and the old spots (right).
    auto *bar = mPw->compareBar();
    QVERIFY(bar->isVisible());
    QList<QDockWidget *> docks;
    for (QDockWidget *dock : mWin->findChildren<QDockWidget *>())
        if (dock->isVisible())
            docks << dock;
    for (QDockWidget *dock : std::as_const(docks))
        dock->hide();
    PreferencesManager::instance()->setQsgRenderEnabled(false);
    bar->swipeButton()->click();
    QVERIFY(
        waitFor([this] { return mPw->sideBySideView() && mPw->sideBySideView()->rightModel(); }));
    openswmmvis::ui::SideBySideView *view = mPw->sideBySideView();
    assertA11y(bar);
    QTest::qWait(200); // the map settles at its new size
    MapCanvas *left = mPw->canvas();
    left->setExtent(left->layerExtentInCanvasCRS(mPw->modelLayer()).scaled(1.3), false);
    view->setSwipePosition(0.5);
    mPw->selectionManager()->select(SWMMObjectRef(SWMMObjectRef::Node, QStringLiteral("J4")));
    QTest::qWait(200);

    capture(mWin, QStringLiteral("15b-swipe-compare"), {}, kPhase3Captures);
    // The theme changes laid the window out again: still one picture at the divider.
    MapCanvas *right = view->rightCanvas();
    const int d = view->rightPane()->x();
    QCOMPARE(d, qRound(0.5 * left->width()));
    double lx = 0.0, ly = 0.0, rx = 0.0, ry = 0.0;
    left->toMapCoords(d, 300, lx, ly);
    right->toMapCoords(0, 300, rx, ry);
    const double pixel = left->extent().width() / left->width();
    QVERIFY2(qAbs(lx - rx) <= pixel && qAbs(ly - ry) <= pixel,
             qPrintable(QStringLiteral("%1,%2 / %3,%4").arg(lx).arg(ly).arg(rx).arg(ry)));

    // As it was for the screens after this one.
    bar->overlayButton()->click();
    QVERIFY(!mPw->sideBySideView());
    PreferencesManager::instance()->setQsgRenderEnabled(true);
    for (QDockWidget *dock : std::as_const(docks))
        dock->show();
    mWin->mChangesDock->raise();
    mWin->mChangeDetailsDock->raise();
    mPw->scenarioService()->changes()->setSelectedObject(QStringLiteral("link"),
                                                         QStringLiteral("C6"));
    mPw->canvas()->zoomToFullExtent();
}

void TestScenarioConformance::newScenarioFromARun()
{
    using openswmmvis::ui::NewScenarioDialog;
    emit mWin->mScenariosPanel->newScenarioFromRunRequested(runOn(QStringLiteral("R2")));
    NewScenarioDialog *dialog = nullptr;
    QVERIFY(waitFor([this, &dialog] {
        for (auto *d : mWin->findChildren<NewScenarioDialog *>())
            if (d->isVisible())
                dialog = d;
        return dialog != nullptr;
    }));
    QCOMPARE(revisionLabel(mPw->scenarioService()->state(), dialog->startRevision()),
             QStringLiteral("R2"));
    dialog->findChild<QLineEdit *>(QStringLiteral("newScenarioName"))
        ->setText(QStringLiteral("Alt C: detention at J6"));
    dialog->findChild<QPlainTextEdit *>(QStringLiteral("newScenarioDescription"))
        ->setPlainText(QStringLiteral(
            "Test a 0.5 ac-ft detention basin upstream of J6 against the Run A conditions."));
    auto *park = dialog->findChild<QRadioButton *>(QStringLiteral("newScenarioPark"));
    QVERIFY(park && park->isVisibleTo(dialog));
    park->setChecked(true);
    QCOMPARE(dialog->uncommitted(), NewScenarioDialog::Uncommitted::Park);
    // The scenario's name alone, and each changed object counted once.
    QCOMPARE(dialog->findChild<QGroupBox *>(QStringLiteral("newScenarioUncommitted"))->title(),
             QStringLiteral("Alt A has 6 uncommitted changes"));
    QVERIFY(dialog->keepRunAsBaseline());
    QVERIFY(dialog->switchNow());
    QVERIFY(dialog->createButton()->isEnabled());
    // The engine that made Run A, as the run recorded it, then its continuity errors.
    const QString detail =
        dialog->findChild<QLabel *>(QStringLiteral("newScenarioRunDetail"))->text();
    qInfo().noquote() << "run card:" << detail;
    QVERIFY2(detail.startsWith(QLatin1String("Engine ")) &&
                 detail.contains(QStringLiteral(" · continuity error: runoff ")),
             qPrintable(detail));
    dialog->resize(640, dialog->height());
    QTest::qWait(100);
    capture(dialog, QStringLiteral("02-new-scenario-from-run"));
    dialog->reject();
}

void TestScenarioConformance::commitRevision()
{
    using openswmmvis::ui::CommitRevisionDialog;
    auto *commit = mWin->findChild<QAction *>(QStringLiteral("actionCommitRevision"));
    QVERIFY(commit && commit->isEnabled());
    commit->trigger();
    CommitRevisionDialog *dialog = nullptr;
    QVERIFY(waitFor([this, &dialog] {
        for (auto *d : mWin->findChildren<CommitRevisionDialog *>())
            if (d->isVisible())
                dialog = d;
        return dialog != nullptr;
    }));
    // The journal's six entries make the draft; the summary is then written over, as the mockup's.
    auto *hint = dialog->findChild<QLabel *>(QStringLiteral("commitDraftHint"));
    QVERIFY(waitFor([hint] { return hint->isVisible(); }, 20000));
    // C3's entry, the mockup's own words, holds "; ": it is still one edit (swmm_scn_journal).
    QCOMPARE(hint->text(),
             QStringLiteral("Drafted from 6 edits in this session’s journal. Edit freely."));
    auto *subtitle = dialog->findChild<QLabel *>(QStringLiteral("commitSubtitle"));
    QVERIFY(waitFor([subtitle] { return subtitle->text().contains(QLatin1String("R7")); }, 20000));
    qInfo().noquote() << "commit:"
                      << dialog->findChild<QLabel *>(QStringLiteral("commitTitle"))->text() << "|"
                      << subtitle->text();
    dialog->findChild<QLineEdit *>(QStringLiteral("commitSummary"))
        ->setText(QStringLiteral("Reroute J3 into J5 and upsize C6"));
    dialog->findChild<QPlainTextEdit *>(QStringLiteral("commitDetails"))
        ->setPlainText(QStringLiteral("- Drew C12 (J3 to J5, 1.5 ft) and deleted C3\n"
                                      "- Deepened C6 to 3.5 ft and relined it (n 0.05 to 0.04)\n"
                                      "- Lowered the J4 invert by 0.5 ft\n"
                                      "- Moved J7 to the surveyed manhole position"));
    // Every changed object by kind, C6 as modified (its end moved with J7, its fields changed too).
    QStringList rows;
    const QAbstractItemModel *list =
        dialog->findChild<QListView *>(QStringLiteral("commitChanges"))->model();
    for (int row = 0; row < list->rowCount(); ++row)
        rows << list->index(row, 0).data().toString();
    QCOMPARE(rows, QStringList({QStringLiteral("Added C12: Conduit, J3 to J5"),
                                QStringLiteral("Removed C3: Conduit, J3 to J4"),
                                QStringLiteral("Modified C6: Roughness, depth, geometry"),
                                QStringLiteral("Modified J4: Invert elevation"),
                                QStringLiteral("Modified TAGS: Text"),
                                QStringLiteral("Moved J7: 26 ft east-northeast")}));
    QCOMPARE(dialog->findChild<QLabel *>(QStringLiteral("commitAuthor"))->text(),
             QStringLiteral("Ada Modeler"));
    QCOMPARE(dialog->findChild<QLabel *>(QStringLiteral("commitMadeWith"))->text(),
             QStringLiteral("SWMMVis " SWMM_VERSION_FULL " · no agent"));
    auto *runAfter = dialog->findChild<QCheckBox *>(QStringLiteral("commitRunAfter"));
    QVERIFY(runAfter);
    runAfter->setChecked(true);
    dialog->resize(820, dialog->height());
    QTest::qWait(100);
    capture(dialog, QStringLiteral("03-commit-revision"));
    dialog->reject();
}

void TestScenarioConformance::docksAndBarsAreAccessible()
{
    for (QDockWidget *dock : {mWin->mScenariosDock, mWin->mChangesDock, mWin->mControlActionsDock,
                              mWin->mChangeDetailsDock}) {
        dock->show();
        dock->raise();
        QTest::qWait(50);
        assertA11y(dock->widget());
        if (QTest::currentTestFailed())
            return;
    }
    assertA11y(mPw->compareBar());

    // Result deltas: Run C against the run before it.
    auto *deltas = mWin->findChild<QAction *>(QStringLiteral("actionResultDeltas"));
    QVERIFY(deltas && deltas->isEnabled());
    deltas->trigger();
    auto *bar = mPw->resultDeltasBar();
    QVERIFY(waitFor([bar] { return bar->isVisible(); }, 10000));
    assertA11y(bar);
    // Its legend is a card over the map while the bar is shown (issue #26).
    auto *legend = mPw->canvas()->findChild<openswmmvis::ui::MapLegendCard *>(
        QStringLiteral("resultDeltasLegend"));
    QVERIFY(legend && legend->isVisible());
    bar->closeButton()->click();
    QVERIFY(!legend->isVisible());
}

void TestScenarioConformance::aSwitchAndASaveAddNoChanges()
{
    // A project read back from its .oswp adds no empty output paths to the model, so a switch
    // and a save leave no uncommitted changes (HydroCouple/openswmm.gui#24). A fixture of its
    // own keeps the mocked state the other tests and the alpha test use.
    using openswmmvis::ui::SwitchScenarioDialog;
    const mockup_fixture::Fixture own = mockup_fixture::build(
        kOutput + QStringLiteral("/switch_save"), QStringLiteral(SCENARIO_CONFORMANCE_MODEL));
    QVERIFY2(own.ok(), qPrintable(own.error));
    QVERIFY(QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, own.project)));
    QPointer<SWMMVisProjectWindow> pw;
    const auto opened = [this, &own, &pw](const QString &scenario) {
        pw = windowFor(own.project);
        return pw && pw->scenarioService()->state().status.scenario == scenario;
    };
    QVERIFY(waitFor([&opened] { return opened(QStringLiteral("Alt A")); }));
    // Save, then read the history again: what the save wrote is what the state shows.
    const auto saveAndRead = [this, &pw] {
        auto *mdi = mWin->findChild<QMdiArea *>();
        mdi->setActiveSubWindow(qobject_cast<QMdiSubWindow *>(pw->parentWidget()));
        mWin->findChild<QAction *>(QStringLiteral("actionSave"))->trigger();
        ScenarioService *service = pw->scenarioService();
        QSignalSpy read(service, &ScenarioService::stateChanged);
        service->refresh();
        return waitFor([&read, service] { return read.count() > 0 && !service->isBusy(); });
    };

    bool committed = false;
    pw->scenarioService()->commit(QStringLiteral("Settle the mocked changes"),
                                  [&committed](const auto &) { committed = true; });
    QVERIFY(waitFor([&committed] { return committed; }));
    QVERIFY(saveAndRead());
    QVERIFY(!pw->scenarioService()->state().status.dirty);
    QVERIFY(QFileInfo::exists(ProjectSerializer::sidecarPathFor(own.project)));

    // The switch opens the file again, with its .oswp.
    auto *panel = mWin->findChild<openswmmvis::ui::ScenariosPanel *>();
    QVERIFY(panel);
    const QPointer<SWMMVisProjectWindow> before(pw);
    emit panel->switchRequested(QStringLiteral("Alt B"));
    SwitchScenarioDialog *dialog = nullptr;
    QVERIFY(waitFor([this, &dialog] {
        for (auto *d : mWin->findChildren<SwitchScenarioDialog *>())
            if (d->isVisible())
                dialog = d;
        return dialog != nullptr;
    }));
    QCOMPARE(dialog->uncommitted(), SwitchScenarioDialog::Uncommitted::None);
    dialog->accept();
    QVERIFY(waitFor([&before] { return !before; }));
    QVERIFY(waitFor([&opened] { return opened(QStringLiteral("Alt B")); }));
    QVERIFY(saveAndRead());
    QVERIFY2(!pw->scenarioService()->state().status.dirty,
             qPrintable(pw->scenarioService()->statusText()));
}

void TestScenarioConformance::applyPatch()
{
    using openswmmvis::ui::ApplyPatchDialog;
    QVERIFY(
        QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, mFixture.patchProject)));
    QVERIFY(waitFor([this] {
        mPw = windowFor(mFixture.patchProject);
        return mPw && mPw->scenarioService()->state().status.scenario == QLatin1String("Alt B");
    }));

    // History › Apply patch…: the file dialog is answered as a person would.
    bool chose = false;
    QTimer picker;
    picker.setInterval(50);
    connect(&picker, &QTimer::timeout, this, [this, &chose] {
        for (QWidget *w : QApplication::topLevelWidgets())
            if (auto *d = qobject_cast<QFileDialog *>(w); d && d->isVisible() && !chose) {
                // Typed into the file name box: selectFile() leaves a focused box alone.
                auto *name = d->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"));
                if (!name)
                    return;
                name->setText(mFixture.patch);
                static_cast<QDialog *>(d)->accept(); // QFileDialog makes accept() protected
                chose = !d->isVisible();
            }
    });
    picker.start();
    auto *apply = mWin->findChild<QAction *>(QStringLiteral("actionApplyPatch"));
    QVERIFY(apply);
    QVERIFY(waitFor([apply] { return apply->isEnabled(); }, 10000));
    apply->trigger();
    picker.stop();
    QVERIFY(chose);

    ApplyPatchDialog *dialog = nullptr;
    QVERIFY(waitFor([this, &dialog] {
        auto *d = mWin->findChild<ApplyPatchDialog *>();
        dialog = d && d->isVisible() ? d : nullptr;
        return dialog != nullptr;
    }));
    auto *interactive =
        dialog->findChild<QPushButton *>(QStringLiteral("applyPatchModeInteractive"));
    QVERIFY(interactive);
    interactive->click();
    auto *origin = dialog->findChild<QLabel *>(QStringLiteral("applyPatchOrigin"));
    QVERIFY(origin);
    QVERIFY(waitFor([origin, dialog] { return origin->isVisibleTo(dialog); }, 30000));
    qInfo().noquote() << "apply:"
                      << dialog->findChild<QLabel *>(QStringLiteral("applyPatchTitle"))->text()
                      << "|"
                      << dialog->findChild<QLabel *>(QStringLiteral("applyPatchSubtitle"))->text()
                      << "|" << origin->text();
    dialog->resize(1200, 800);
    QTest::qWait(100);
    capture(dialog, QStringLiteral("04-apply-patch"));
    dialog->reject();
}

void TestScenarioConformance::legendsMoveAndStayMoved()
{
    // The compare legend is a card over the map that the user can drag; where it is dropped is
    // kept in the settings, so a window opened later, as a switch opens one, shows it there too
    // (HydroCouple/openswmm.gui#26). A fixture of its own keeps the mocked state the others use;
    // a copy of it is the project opened later (building a second would run its model again).
    using openswmmvis::ui::MapLegendCard;
    const QString key = QStringLiteral("SWMMVis/MapLegends/scenarioChangesLegend");
    const mockup_fixture::Fixture own = mockup_fixture::build(
        kOutput + QStringLiteral("/legend_cards"), QStringLiteral(SCENARIO_CONFORMANCE_MODEL));
    QVERIFY2(own.ok(), qPrintable(own.error));
    const QDir from = QFileInfo(own.project).absoluteDir();
    QDir to(kOutput + QStringLiteral("/legend_cards_later/main"));
    QVERIFY(to.removeRecursively() && QDir().mkpath(to.path()));
    for (const QString &name : from.entryList(QDir::Files)) {
        if (!name.endsWith(QLatin1String(".oswp"))) {
            QVERIFY(QFile::copy(from.filePath(name), to.filePath(name)));
            continue;
        }
        QFile in(from.filePath(name)), out(to.filePath(name)); // the project names its own path
        QVERIFY(in.open(QIODevice::ReadOnly) && out.open(QIODevice::WriteOnly));
        out.write(QString::fromUtf8(in.readAll()).replace(from.path(), to.path()).toUtf8());
    }
    const QString later = to.filePath(QFileInfo(own.project).fileName());
    const auto legendOf = [this](const QString &project) -> MapLegendCard * {
        if (!QMetaObject::invokeMethod(mWin, "openSingleINP", Q_ARG(QString, project)))
            return nullptr;
        QPointer<SWMMVisProjectWindow> pw;
        if (!waitFor(
                [this, &project, &pw] {
                    pw = windowFor(project);
                    return pw &&
                           pw->scenarioService()->state().status.scenario == QLatin1String("Alt A");
                },
                10000))
            return nullptr;
        pw->showCompareBar();
        auto *legend =
            pw->canvas()->findChild<MapLegendCard *>(QStringLiteral("scenarioChangesLegend"));
        return legend && waitFor([legend] { return legend->isVisible(); }, 5000) ? legend : nullptr;
    };
    MapLegendCard *legend = legendOf(own.project);
    QVERIFY(legend);
    const QWidget *map = legend->parentWidget();
    // In its corner at first, 12 px above the map's bottom edge.
    QVERIFY(!legend->placement());
    QCOMPARE(legend->y() + legend->height(), map->height() - 12);

    // Dropped near the top left: the settings keep where.
    const QPoint target(40, 60);
    drag(*legend, target - legend->pos());
    QCOMPARE(legend->pos(), target);
    QVERIFY(legend->placement());
    const QPointF placement = *legend->placement();
    QCOMPARE(QSettings().value(key).toPointF(), placement);

    // A window opened later shows it there.
    legend = legendOf(later);
    QVERIFY(legend);
    map = legend->parentWidget();
    QVERIFY(legend->placement());
    QCOMPARE(*legend->placement(), placement);
    const QSize room = map->size() - legend->size();
    QCOMPARE(legend->pos(),
             QPoint(qRound(placement.x() * room.width()), qRound(placement.y() * room.height())));

    // Reset position, in its context menu: back to its corner, and forgotten.
    bool chose = false;
    QTimer picker;
    picker.setInterval(25);
    connect(&picker, &QTimer::timeout, this, [&chose] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        for (QAction *action : menu ? menu->actions() : QList<QAction *>())
            if (action->text() == QLatin1String("Reset position") && !chose) {
                chose = true;
                menu->setActiveAction(action);
                QTest::keyClick(menu, Qt::Key_Return);
            }
    });
    picker.start();
    QContextMenuEvent menu(QContextMenuEvent::Mouse, QPoint(5, 5),
                           legend->mapToGlobal(QPoint(5, 5)));
    QCoreApplication::sendEvent(legend, &menu);
    picker.stop();
    QVERIFY(chose);
    QVERIFY(!legend->placement());
    QVERIFY(!QSettings().contains(key));
    QCOMPARE(legend->y() + legend->height(), map->height() - 12);
}

void TestScenarioConformance::cleanupTestCase()
{
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
    // Deleting SWMMVis directly crashes in a status-bar units slot during teardown (see
    // test_link_click_selection); hide it and let the process reclaim it.
    if (mWin)
        mWin->hide();
}

QTEST_MAIN(TestScenarioConformance)
#include "test_scenario_conformance.moc"
