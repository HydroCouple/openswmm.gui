/**
 * @file      test_control_actions.cpp
 * @brief     The Control actions tab (screens 21 and 22c, G23), on runs with rules, API calls and
 *            a rule added on the way.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Run A records modulated controls and is driven through the API; run B does neither; run C is of
 * a model without controls. The project, the CSV and light and dark captures go to
 * tests/output/control_actions for review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "control_actions_fixture.h"
#include "dialog_a11y_checks.h"

#include "history/controlactionsmodel.h"
#include "ui/panels/controlactionspanel.h"
#include "ui/theme/thememanager.h"

#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QSignalSpy>
#include <QTableView>
#include <QTest>
#include <QTextBrowser>
#include <QToolButton>

using namespace openswmmvis::history;
using openswmmvis::ui::ControlActionsPanel;
using openswmmvis::ui::ThemeManager;

namespace
{

const QString kOutput = QStringLiteral(CONTROL_ACTIONS_OUTPUT);

template <typename T> T *child(QWidget &parent, const char *name)
{
    T *w = parent.findChild<T *>(QLatin1String(name));
    if (!w)
        qFatal("no child %s", name);
    return w;
}

/// "01:45:00 OR2 Rule OR2-THROTTLE Setting 1 → 0.5"
QString rowText(const ControlActionsModel &model, int row)
{
    QStringList cells;
    for (int column = 0; column < ControlActionsModel::ColumnCount; ++column)
        cells << model.index(row, column).data().toString();
    return cells.join(QLatin1Char(' '));
}

QStringList rows(const ControlActionsModel &model)
{
    QStringList out;
    for (int row = 0; row < model.rowCount(); ++row)
        out << rowText(model, row);
    return out;
}

} // namespace

class TestControlActions : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void aRunSaysWhatItsControlsDid();
    void filtersLeaveRowsOutOfTheCountsAndTheCsv();
    void daysShowOnceThereIsMoreThanOne();
    void panelFiltersAndPicks();
    void ruleChangesShowTheirText();
    void aRunWithoutActionsSaysSo();
    void aHundredThousandRowsStayQuick();
    void accessibilityAndCapture();

private:
    State mState;
    ControlRecord mA, mB, mC;
};

void TestControlActions::initTestCase()
{
    using control_actions_fixture::controls;
    scenario_fixture::Builder b(kOutput + QStringLiteral("/project"),
                                QStringLiteral(SCENARIO_TEST_MODEL),
                                QStringLiteral("site_drainage_model.gpkg"));
    QVERIFY2(b.save(b.outputToProject() + controls(true)), qPrintable(b.error()));
    QVERIFY2(!b.commit(QStringLiteral("Rules for the pump")).isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.run(false, control_actions_fixture::drive), qPrintable(b.error()));
    QVERIFY2(b.save({{QStringLiteral("^RECORD_MODULATED_CONTROLS YES"),
                      QStringLiteral("RECORD_MODULATED_CONTROLS NO")}}),
             qPrintable(b.error()));
    QVERIFY2(!b.commit(QStringLiteral("Record less")).isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.run(), qPrintable(b.error()));
    QVERIFY2(b.save({{QStringLiteral("^\\[CONTROLS\\]\\n[^\\[]*"), QString()}}),
             qPrintable(b.error()));
    QVERIFY2(!b.commit(QStringLiteral("No rules")).isEmpty(), qPrintable(b.error()));
    QVERIFY2(b.run(), qPrintable(b.error()));
    mState = engine::readState(b.project());
    QVERIFY2(mState.ok(), qPrintable(mState.error));
    QCOMPARE(mState.runs.size(), 3);
    ControlRecord *records[] = {&mA, &mB, &mC};
    for (int i = 0; i < 3; ++i) {
        const Result r = engine::readControlRecord(b.project(), mState.runs[i].id, records[i]);
        QVERIFY2(r.ok(), qPrintable(r.error));
    }
    ControlRecord none;
    QVERIFY(engine::readControlRecord(b.project(), QStringLiteral("no such run"), &none).ok());
    QVERIFY(none.actions.isEmpty() && none.ruleChanges.isEmpty());
    QVERIFY(!engine::readControlRecord(kOutput, {}, &none).ok());
}

void TestControlActions::aRunSaysWhatItsControlsDid()
{
    ControlActionsModel model;
    model.setRecord(mState, mState.runs[1].id, mB);
    QVERIFY2(model.heading().startsWith(QStringLiteral("Run B · Baseline, R2 · ")),
             qPrintable(model.heading()));
    const QStringList b = rows(model);
    QVERIFY2(b == QStringList({QStringLiteral("01:45:00 OR2 Rule OR2-THROTTLE Setting 1 → 0.5"),
                               QStringLiteral("02:15:00 PUMP1 Rule PUMP1-ON Setting 0 → 1")}),
             qPrintable(b.join(QStringLiteral("; "))));
    QVERIFY(!model.hasModulated());
    QVERIFY(model.ruleChangesTitle().isEmpty());

    // Run A: also W1 following its time series, the API's calls and the rule added on the way.
    model.setRecord(mState, mState.runs[0].id, mA);
    const QStringList a = rows(model);
    const QString all = a.join(QLatin1Char('\n'));
    QVERIFY2(a.contains(QStringLiteral("01:30:00 W1 API — Status Open → Closed")), qPrintable(all));
    QVERIFY2(a.contains(QStringLiteral("02:20:00 OR2 API — Target setting 0.5 → 0.4")),
             qPrintable(all));
    QVERIFY2(!a.filter(QStringLiteral("OR2 Rule NIGHT-THROTTLE Setting")).isEmpty(),
             qPrintable(all));
    QVERIFY2(!a.filter(QStringLiteral("W1 Rule W1-GATE Time series")).isEmpty(), qPrintable(all));
    QVERIFY(model.hasModulated());
    QCOMPARE(model.links(),
             QStringList({QStringLiteral("OR2"), QStringLiteral("PUMP1"), QStringLiteral("W1")}));
    QCOMPARE(model.rules(),
             QStringList({QStringLiteral("NIGHT-THROTTLE"), QStringLiteral("OR2-THROTTLE"),
                          QStringLiteral("PUMP1-ON"), QStringLiteral("W1-GATE")}));
    QCOMPARE(model.ruleChanges().size(), 1);
    QCOMPARE(model.ruleChangesTitle(), QStringLiteral("1 rule was changed during this run"));
    QCOMPARE(model.ruleChangeText(model.ruleChanges().first()),
             QStringLiteral("NIGHT-THROTTLE added 01:50:00"));

    // Ticks: ascending, one per time.
    const QVector<QDateTime> times = model.times();
    QVERIFY(times.size() > 3 && times.size() <= model.rowCount());
    QVERIFY(std::is_sorted(times.cbegin(), times.cend()));
    QCOMPARE(std::adjacent_find(times.cbegin(), times.cend()), times.cend());
}

void TestControlActions::filtersLeaveRowsOutOfTheCountsAndTheCsv()
{
    ControlActionsModel model;
    model.setRecord(mState, mState.runs[0].id, mA);
    const int total = model.totalCount();
    QCOMPARE(model.countText(), QStringLiteral("%1 actions").arg(total));
    QCOMPARE(model.sourceText(), QStringLiteral("rules %1 · API 2").arg(total - 2));

    model.setSourceFilter(QStringLiteral("api"));
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(model.countText(), QStringLiteral("2 of %1 actions").arg(total));
    QCOMPARE(model.sourceText(), QStringLiteral("rules 0 · API 2"));
    QCOMPARE(model.toCsv(),
             QStringLiteral("Date and time,Link,Source,Rule,Action,Before,After\n"
                            "1998-01-01 01:30:00,W1,API,,Status,Open,Closed\n"
                            "1998-01-01 02:20:00,OR2,API,,Target setting,0.5,0.4\n"));
    QString error;
    QVERIFY2(ControlActionsPanel::exportTo(model, kOutput + QStringLiteral("/api.csv"), &error),
             qPrintable(error));
    QCOMPARE(scenario_fixture::readText(kOutput + QStringLiteral("/api.csv")), model.toCsv());
    QVERIFY(!ControlActionsPanel::exportTo(model, kOutput + QStringLiteral("/no/dir.csv"), &error));
    QVERIFY(!error.isEmpty());

    model.setLinkFilter(QStringLiteral("OR2"));
    QCOMPARE(model.rowCount(), 1);
    model.setSourceFilter({});
    model.setRuleFilter(QStringLiteral("OR2-THROTTLE"));
    QVERIFY(model.rowCount() >= 1);
    model.setRuleFilter({});
    model.setLinkFilter({});
    model.setSearch(QStringLiteral(" pump1-on "));
    QCOMPARE(rows(model),
             QStringList({QStringLiteral("02:15:00 PUMP1 Rule PUMP1-ON Setting 0 → 1")}));
    // Another run starts without filters.
    model.setRecord(mState, mState.runs[1].id, mB);
    QCOMPARE(model.rowCount(), 2);
}

void TestControlActions::daysShowOnceThereIsMoreThanOne()
{
    ControlRecord two = mB;
    two.actions.last().at = two.actions.last().at.addDays(1).addMSecs(1); // a step 1 ms late
    ControlActionsModel model;
    model.setRecord(mState, mState.runs[1].id, two);
    QCOMPARE(model.index(0, ControlActionsModel::Time).data().toString(),
             QStringLiteral("01/01 01:45:00"));
    QCOMPARE(model.index(1, ControlActionsModel::Time).data().toString(),
             QStringLiteral("01/02 02:15:00"));
}

void TestControlActions::panelFiltersAndPicks()
{
    ControlActionsModel model;
    ControlActionsPanel panel(&model);
    panel.resize(1040, 300);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    model.setRecord(mState, mState.runs[0].id, mA);
    auto *link = child<QComboBox>(panel, "controlActionsLink");
    auto *view = child<QTableView>(panel, "controlActionsTable");
    auto *empty = child<QLabel>(panel, "controlActionsEmpty");
    QCOMPARE(link->count(), 4); // All, OR2, PUMP1, W1
    QVERIFY(view->isVisible() && !empty->isVisible());

    link->setCurrentText(QStringLiteral("PUMP1"));
    QCOMPARE(model.rowCount(), 1);
    QSignalSpy picked(&panel, &ControlActionsPanel::actionPicked);
    const QRect cell = view->visualRect(model.index(0, ControlActionsModel::Rule));
    QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, cell.center());
    QCOMPARE(picked.count(), 1);
    QCOMPARE(picked.first().at(0).toString(), QStringLiteral("PUMP1"));
    QCOMPARE(picked.first().at(1).toDateTime().toString(QStringLiteral("yyyy-MM-dd hh:mm:ss")),
             QStringLiteral("1998-01-01 02:15:00"));
    QCOMPARE(picked.first().at(2).toString(), QStringLiteral("0 → 1"));

    child<QLineEdit>(panel, "controlActionsSearch")->setText(QStringLiteral("nothing like it"));
    QVERIFY(!view->isVisible() && empty->isVisible());
    QCOMPARE(empty->text(), QStringLiteral("No action matches the filters."));
    QVERIFY(!child<QToolButton>(panel, "controlActionsExport")->isEnabled());

    // The same run read again (it had not finished before): the filters start over on both sides.
    model.setRecord(mState, mState.runs[0].id, mA);
    QCOMPARE(link->currentIndex(), 0);
    QVERIFY(child<QLineEdit>(panel, "controlActionsSearch")->text().isEmpty());
    QCOMPARE(model.rowCount(), model.totalCount());
}

void TestControlActions::ruleChangesShowTheirText()
{
    ControlRecord changed = mA;
    changed.ruleChanges.push_back(
        {mA.ruleChanges.first().at.addSecs(1200), QStringLiteral("swmm_control_set_rule"),
         QStringLiteral("PUMP1-ON"), QStringLiteral("RULE PUMP1-ON\nIF NODE J8 DEPTH > 3"),
         QStringLiteral("RULE PUMP1-ON\nIF NODE J8 DEPTH > 2 <b>")});
    ControlActionsModel model;
    ControlActionsPanel panel(&model);
    panel.resize(1040, 300);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    model.setRecord(mState, mState.runs[0].id, changed);
    QCOMPARE(child<QLabel>(panel, "controlActionsBannerTitle")->text(),
             QStringLiteral("2 rules were changed during this run"));
    QCOMPARE(child<QLabel>(panel, "controlActionsBannerText")->text(),
             QStringLiteral("NIGHT-THROTTLE added 01:50:00 · PUMP1-ON changed 02:10:00"));
    child<QToolButton>(panel, "controlActionsShowChanges")->click();
    auto *dialog = panel.findChild<QDialog *>(QStringLiteral("ruleChangesDialog"));
    QVERIFY(dialog);
    QTRY_VERIFY(dialog->isVisible());
    const QString text = child<QTextBrowser>(*dialog, "ruleChangesText")->toPlainText();
    for (const char *line : {"swmm_control_add_rule", "THEN ORIFICE OR2 SETTING = 0.3",
                             "IF NODE J8 DEPTH > 3", "IF NODE J8 DEPTH > 2 <b>"})
        QVERIFY2(text.contains(QLatin1String(line)), qPrintable(text));
    swmmvis_test::assertDialogA11y(dialog);
    QVERIFY(dialog->grab().save(kOutput + QStringLiteral("/rule-changes.png")));
    dialog->close();
}

void TestControlActions::aRunWithoutActionsSaysSo()
{
    QVERIFY(mC.actions.isEmpty());
    ControlActionsModel model;
    ControlActionsPanel panel(&model);
    panel.show();
    panel.setMessage(QStringLiteral("No run yet"));
    auto *empty = child<QLabel>(panel, "controlActionsEmpty");
    QCOMPARE(empty->text(), QStringLiteral("No run yet"));
    model.setRecord(mState, mState.runs[2].id, mC);
    panel.setMessage({});
    QVERIFY(empty->text().startsWith(QStringLiteral("Run C has no control actions")));
    QVERIFY(!child<QComboBox>(panel, "controlActionsLink")->isVisible());
    QVERIFY(!child<QLabel>(panel, "controlActionsNote")->isVisible());
}

void TestControlActions::aHundredThousandRowsStayQuick()
{
    ControlRecord many;
    for (int i = 0; i < 100000; ++i) {
        ControlAction a = mA.actions[i % mA.actions.size()];
        a.at = mA.actions.first().at.addSecs(i);
        many.actions.push_back(a);
    }
    ControlActionsModel model;
    ControlActionsPanel panel(&model);
    panel.resize(1040, 300);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QElapsedTimer timer;
    timer.start();
    model.setRecord(mState, mState.runs[0].id, many);
    child<QLineEdit>(panel, "controlActionsSearch")->setText(QStringLiteral("pump"));
    panel.grab();
    qInfo() << "100000 actions shown and searched in" << timer.elapsed() << "ms";
    QVERIFY(timer.elapsed() < 3000);
}

void TestControlActions::accessibilityAndCapture()
{
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        ControlActionsModel model;
        model.setRecord(mState, mState.runs[0].id, mA);
        ControlActionsPanel panel(&model);
        swmmvis_test::assertMnemonicsUnique(&panel);
        for (const char *name : {"controlActionsLink", "controlActionsSource", "controlActionsRule",
                                 "controlActionsSearch", "controlActionsTable"})
            QVERIFY2(!child<QWidget>(panel, name)->accessibleName().isEmpty(), name);
        panel.resize(1040, 330);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        child<QTableView>(panel, "controlActionsTable")->selectRow(2);
        QVERIFY(panel.grab().save(kOutput + (mode == ThemeManager::Mode::Light
                                                 ? QStringLiteral("/control-actions.png")
                                                 : QStringLiteral("/control-actions-dark.png"))));
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

QTEST_MAIN(TestControlActions)
#include "test_control_actions.moc"
