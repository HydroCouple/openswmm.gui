/**
 * @file      test_units_change_values.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Flow-units and offset-mode changes through the project window's one change path.
 *
 *         Before 2026-12-16 the status-bar route flipped FLOW_UNITS only, so a CMS model switched
 *         to CFS saved its junction invert and conduit length in feet but kept a 0.6 "ft" pipe,
 *         a 2 "ac" subcatchment and a 10 "in/hr" rain series (workplan
 *         FLOW_UNITS_AND_OFFSET_MODE_CONVERSION_AUDIT_PLAN_2026-12-16 section 1.2). Now
 *         SWMMVisProjectWindow::requestFlowUnitsChange prompts Convert / Keep / Cancel (default
 *         Cancel) and the engine restates every number; the offset toggle prompts before it
 *         switches.
 *
 *         Fixture: tests/gui/data/units_change/cms_half_converted.inp, copied next to the
 *         output under tests/gui/data/out/units_audit/ so the saved file can be reviewed.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "core/unitsystem.h"
#include "layers/swmmmodellayer.h"
#include "project/openswmmvisworkspace.h"
#include "swmmvisprojectwindow.h"
#include "timeseries/timeseriesregistry.h"
#include "ui/dialogs/timeserieseditordialog.h"
#include "ui/panels/timeseriestablemodel.h"
#include "ui/widgets/timeserieseditchartview.h"

#include "map/mapcanvas.h"
#include "map/mapundostack.h"

#include <QAbstractAxis>
#include <QAbstractButton>
#include <QChart>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QMessageBox>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTextStream>
#include <QTimer>
#include <QUndoCommand>
#include <QUndoStack>
#include <QtTest>

#include <memory>

#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_model.h>

namespace
{

// The engine's own factors (UnitConversion.hpp), owner decision D6.
constexpr double kLenSiToUs = 1.0 / 0.3048;
constexpr double kLandAreaSiToUs = 2.2956e-5 / 0.92903e-5;
constexpr double kRainSiToUs = 43200.0 / 1097280.0;

/**
 * @brief Whitespace tokens of the first `section` row whose first token is `id`.
 * @param path Saved .inp.
 * @param section Section name without brackets.
 * @param id First token of the wanted row.
 */
QStringList inpRow(const QString &path, const QString &section, const QString &id)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    QTextStream in(&f);
    bool inSection = false;
    while (!in.atEnd()) {
        const QString line = in.readLine();
        if (line.startsWith('[')) {
            inSection = line.startsWith(QStringLiteral("[%1]").arg(section));
            continue;
        }
        if (!inSection || line.trimmed().isEmpty() || line.startsWith(';'))
            continue;
        const QStringList tok = line.simplified().split(' ');
        if (!tok.isEmpty() && tok.first() == id)
            return tok;
    }
    return {};
}

} // namespace

class TestUnitsChangeValues : public QObject
{
    Q_OBJECT

    struct Project {
        std::unique_ptr<OpenSWMMVisWorkspace> workspace;
        std::unique_ptr<SWMMVisProjectWindow> window;
    };

    /**
     * @brief Copy the CMS fixture into the reviewable output folder.
     * @return Absolute path of the working copy.
     */
    static QString stageFixture(const QString &name = QStringLiteral("cms_half_converted_gui.inp"),
                                const QString &source = QStringLiteral("cms_half_converted.inp"))
    {
        const QString out = QStringLiteral(UNITS_CHANGE_GUI_OUTPUT);
        QDir().mkpath(out);
        const QString dst = QDir(out).filePath(name);
        QFile::remove(dst);
        if (!QFile::copy(QDir(QStringLiteral(UNITS_CHANGE_GUI_DATA)).filePath(source), dst))
            return {};
        QFile(dst).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup |
                                  QFile::ReadOther);
        return dst;
    }

    static Project makeProject(const QString &inp)
    {
        Project p;
        p.workspace.reset(OpenSWMMVisWorkspace::newInstance({}, nullptr));
        p.window = std::make_unique<SWMMVisProjectWindow>(p.workspace.get(), inp);
        return p;
    }

    /** Load a staged copy of the fixture with its units object active. */
    static Project load(const QString &name, bool &ok,
                        const QString &source = QStringLiteral("cms_half_converted.inp"))
    {
        const QString inp = stageFixture(name, source);
        Project p = makeProject(inp);
        UnitSystem::setActiveProject(p.window->unitSystem());
        QList<QString> warnings, errors;
        ok = !inp.isEmpty() && p.window->loadModel(warnings, errors);
        return p;
    }

    /** Press @p buttonName (or Cancel when empty) on the next message box, keeping its text. */
    static void answerNextBox(const QString &buttonName, QString *text, bool *cancelIsDefault,
                              int attempts = 200)
    {
        QTimer::singleShot(10, qApp, [=] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box) {
                if (attempts > 0) // not shown yet
                    answerNextBox(buttonName, text, cancelIsDefault, attempts - 1);
                return;
            }
            if (text)
                *text = box->text() + '\n' + box->informativeText() + '\n' + box->detailedText();
            if (cancelIsDefault)
                *cancelIsDefault = box->defaultButton() == box->button(QMessageBox::Cancel) &&
                                   box->escapeButton() == box->button(QMessageBox::Cancel);
            QAbstractButton *button = buttonName.isEmpty()
                                          ? box->button(QMessageBox::Cancel)
                                          : box->findChild<QAbstractButton *>(buttonName);
            if (button)
                button->click();
            else
                box->reject();
        });
    }

    /** A placeholder undo entry, to see whether a change clears the history. */
    static void pushUndoEntry(SWMMVisProjectWindow *w)
    {
        w->canvas()->undoStack()->push(new QUndoCommand(QStringLiteral("edit before the change")));
    }

private slots:
    /**
     * @brief Section 1.2 of the workplan: switch CMS -> CFS through the project window's
     *        units object (the status-bar route) and save; every number must be restated.
     */
    void cmsToCfsSavesEveryValueRestated()
    {
        const auto restore = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        const QString inp = stageFixture();
        QVERIFY(!inp.isEmpty());

        Project p = makeProject(inp);
        UnitSystem::setActiveProject(p.window->unitSystem());
        QList<QString> warnings, errors;
        QVERIFY2(p.window->loadModel(warnings, errors), qPrintable(errors.join('\n')));
        QCOMPARE(p.window->unitSystem()->flowUnits(), swmm_CMS);
        // L1: the style and label pickers name fields in the project's units.
        const auto fieldName = [&](OpenSWMMVis::SwmmCategory cat, const QString &name) {
            for (const auto &f : p.window->modelLayer()->availableAttributes(cat))
                if (f.name == name)
                    return f.displayName;
            return QString();
        };
        QCOMPARE(fieldName(OpenSWMMVis::CatConduits, QStringLiteral("length")),
                 QStringLiteral("length (m)"));
        QCOMPARE(fieldName(OpenSWMMVis::CatSubcatchments, QStringLiteral("area")),
                 QStringLiteral("area (ha)"));

        // The status-bar combo's path, past the prompt (Convert values).
        pushUndoEntry(p.window.get());
        QString err;
        QVERIFY2(p.window->applyFlowUnitsChange(swmm_CFS, SWMMVisProjectWindow::OptionChange::Convert,
                                                &err),
                 qPrintable(err));
        QCOMPARE(p.window->unitSystem()->flowUnits(), swmm_CFS);
        QCOMPARE(p.window->canvas()->undoStack()->count(), 0);
        QVERIFY(QFile::exists(p.window->lastUnitsChangeReportPath()));
        QCOMPARE(fieldName(OpenSWMMVis::CatConduits, QStringLiteral("length")),
                 QStringLiteral("length (ft)"));
        QCOMPARE(fieldName(OpenSWMMVis::CatJunctions, QStringLiteral("storageArea")),
                 QStringLiteral("junction storage area (ft²)"));
        QCOMPARE(fieldName(OpenSWMMVis::CatSubcatchments, QStringLiteral("area")),
                 QStringLiteral("area (ac)"));
        QVERIFY2(p.window->save(&err), qPrintable(err));

        QStringList row = inpRow(inp, QStringLiteral("OPTIONS"), QStringLiteral("FLOW_UNITS"));
        QVERIFY(row.size() >= 2);
        QCOMPARE(row[1], QStringLiteral("CFS"));

        row = inpRow(inp, QStringLiteral("JUNCTIONS"), QStringLiteral("J1"));
        QVERIFY(row.size() >= 2);
        QVERIFY2(qAbs(row[1].toDouble() - 13.439 * kLenSiToUs) < 1e-9,
                 qPrintable(QStringLiteral("junction invert %1").arg(row[1])));

        row = inpRow(inp, QStringLiteral("CONDUITS"), QStringLiteral("C1"));
        QVERIFY(row.size() >= 4);
        QVERIFY2(qAbs(row[3].toDouble() - 80.55 * kLenSiToUs) < 1e-9,
                 qPrintable(QStringLiteral("conduit length %1").arg(row[3])));

        row = inpRow(inp, QStringLiteral("XSECTIONS"), QStringLiteral("C1"));
        QVERIFY(row.size() >= 3);
        QVERIFY2(qAbs(row[2].toDouble() - 0.6 * kLenSiToUs) < 1e-9,
                 qPrintable(QStringLiteral("circular diameter %1 (expected %2)")
                                .arg(row[2])
                                .arg(0.6 * kLenSiToUs)));

        row = inpRow(inp, QStringLiteral("SUBCATCHMENTS"), QStringLiteral("S1"));
        QVERIFY(row.size() >= 4);
        QVERIFY2(qAbs(row[3].toDouble() - 2.0 * kLandAreaSiToUs) < 1e-9,
                 qPrintable(QStringLiteral("subcatchment area %1 (expected %2)")
                                .arg(row[3])
                                .arg(2.0 * kLandAreaSiToUs)));

        row = inpRow(inp, QStringLiteral("TIMESERIES"), QStringLiteral("TS1"));
        QVERIFY(row.size() >= 3);
        QVERIFY2(qAbs(row.last().toDouble() - 10.0 * kRainSiToUs) < 1e-9,
                 qPrintable(QStringLiteral("rain series value %1 (expected %2)")
                                .arg(row.last())
                                .arg(10.0 * kRainSiToUs)));
    }

    /** Keep values: every authored number is saved as it was, under the new FLOW_UNITS. */
    void keepSavesTheSameNumbers()
    {
        const auto restore = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        bool ok = false;
        Project p = load(QStringLiteral("cms_keep_gui.inp"), ok);
        QVERIFY(ok);
        QString err;
        QVERIFY2(p.window->applyFlowUnitsChange(swmm_CFS, SWMMVisProjectWindow::OptionChange::Keep,
                                                &err),
                 qPrintable(err));
        QVERIFY2(p.window->save(&err), qPrintable(err));
        const QString inp = p.window->modelFilePath();
        QCOMPARE(inpRow(inp, "OPTIONS", "FLOW_UNITS").value(1), QStringLiteral("CFS"));
        QCOMPARE(inpRow(inp, "JUNCTIONS", "J1").value(1).toDouble(), 13.439);
        QCOMPARE(inpRow(inp, "CONDUITS", "C1").value(3).toDouble(), 80.55);
        QCOMPARE(inpRow(inp, "XSECTIONS", "C1").value(2).toDouble(), 0.6);
        QCOMPARE(inpRow(inp, "SUBCATCHMENTS", "S1").value(3).toDouble(), 2.0);
        QCOMPARE(inpRow(inp, "TIMESERIES", "TS1").last().toDouble(), 10.0);
    }

    /** The prompt defaults to Cancel; Cancel changes nothing and keeps the undo history. */
    void cancelChangesNothing()
    {
        const auto restore = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        bool ok = false;
        Project p = load(QStringLiteral("cms_cancel_gui.inp"), ok);
        QVERIFY(ok);
        QFile f(p.window->modelFilePath());
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray before = f.readAll();
        f.close();
        pushUndoEntry(p.window.get());
        QString text;
        bool cancelIsDefault = false;
        answerNextBox({}, &text, &cancelIsDefault);
        QVERIFY(!p.window->requestFlowUnitsChange(swmm_CFS, nullptr));
        QVERIFY2(cancelIsDefault, qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("CMS to CFS")), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("Keep values")), qPrintable(text));
        QCOMPARE(p.window->unitSystem()->flowUnits(), swmm_CMS);
        QCOMPARE(p.window->canvas()->undoStack()->count(), 1);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), before);
    }

    /** Through the prompt, a change emits one unitsChanged and one optionsChanged (plan P1). */
    void oneSignalOfEachPerChange()
    {
        const auto restore = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        bool ok = false;
        Project p = load(QStringLiteral("cms_signals_gui.inp"), ok);
        QVERIFY(ok);
        QSignalSpy units(p.window->unitSystem(), &UnitSystem::unitsChanged);
        QSignalSpy options(p.window->modelLayer(), &SWMMModelLayer::optionsChanged);
        QString text;
        answerNextBox(QStringLiteral("unitsConvertButton"), &text, nullptr);
        QVERIFY(p.window->requestFlowUnitsChange(swmm_CFS, nullptr));
        QVERIFY2(text.contains(QStringLiteral("CMS to CFS")), qPrintable(text));
        QCOMPARE(units.count(), 1);
        QCOMPARE(options.count(), 1);
        QCOMPARE(options.first().first().toStringList(), QStringList{QStringLiteral("FLOW_UNITS")});
        QCOMPARE(p.window->unitSystem()->flowUnits(), swmm_CFS);
    }

    /** Nothing to convert (no flow values in this deck): a same-system change needs no prompt. */
    void sameSystemWithoutFlowsNeedsNoPrompt()
    {
        const auto restore = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        bool ok = false;
        Project p = load(QStringLiteral("cms_noprompt_gui.inp"), ok);
        QVERIFY(ok);
        SWMMModelLayer::UnitsChangeReport dry;
        QVERIFY(p.window->modelLayer()->changeFlowUnits(swmm_LPS, true, true, &dry));
        QCOMPARE(dry.valuesChanged, 0);
        QVERIFY(p.window->requestFlowUnitsChange(swmm_LPS, nullptr));
        QCOMPARE(p.window->unitSystem()->flowUnits(), swmm_LPS);
    }

    /** Offsets: the prompt comes before the switch, Cancel keeps DEPTH, Keep clamps and says so. */
    void offsetPromptComesFirst()
    {
        const auto restore = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        bool ok = false;
        Project p = load(QStringLiteral("cms_offsets_gui.inp"), ok);
        QVERIFY(ok);
        QVERIFY(!p.window->isElevationOffsetMode());
        // Both offsets are 0, below the inverts 13.439 and 12 read as elevations.
        const auto preview = p.window->modelLayer()->previewLinkOffsetKeep(true);
        QCOMPARE(preview.values, 2);
        QCOMPARE(preview.clamped, 2);
        QCOMPARE(preview.clampedLinks, QStringList{QStringLiteral("C1")});

        QString text;
        bool cancelIsDefault = false;
        answerNextBox({}, &text, &cancelIsDefault);
        QVERIFY(!p.window->requestOffsetModeChange(true, nullptr));
        QVERIFY2(cancelIsDefault, qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("C1")), qPrintable(text));
        QVERIFY(!p.window->isElevationOffsetMode());

        // Convert: the option flips and the pipe stays (stored depths unchanged).
        SWMM_Engine e = p.window->modelLayer()->engine();
        pushUndoEntry(p.window.get());
        answerNextBox(QStringLiteral("offsetsConvertButton"), nullptr, nullptr);
        QVERIFY(p.window->requestOffsetModeChange(true, nullptr));
        QVERIFY(p.window->isElevationOffsetMode());
        QCOMPARE(p.window->canvas()->undoStack()->count(), 0);
        double up = -1.0;
        QCOMPARE(swmm_link_get_offset_up(e, 0, &up), SWMM_OK);
        QCOMPARE(up, 0.0);

        // Keep back to DEPTH: the elevation number (the invert) becomes the depth.
        QVERIFY(p.window->applyOffsetModeChange(false, SWMMVisProjectWindow::OptionChange::Keep));
        QVERIFY(!p.window->isElevationOffsetMode());
        QCOMPARE(swmm_link_get_offset_up(e, 0, &up), SWMM_OK);
        QCOMPARE(up, 13.439);
    }

    /**
     * @brief L9: the time series editor names a series' unit from the inputs that use it
     *        (engine swmm_timeseries_get_quantity), in the project's units after a change.
     *        Fixture tests/gui/data/units_change/cms_series_units.inp: TS1 feeds a rain gage,
     *        QTS a junction inflow, SPARE nothing.
     */
    void seriesEditorNamesTheUnitFromItsUsers()
    {
        const auto restore = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        bool ok = false;
        Project p = load(QStringLiteral("cms_series_units_gui.inp"), ok,
                         QStringLiteral("cms_series_units.inp"));
        QVERIFY(ok);
        const auto registry = [&] {
            return qobject_cast<openswmmvis::timeseries::TimeseriesRegistry *>(
                p.window->modelLayer()->ensureTimeseriesRegistry());
        };
        QVERIFY(registry());
        QCOMPARE(registry()->unitLabel(QStringLiteral("TS1")), QStringLiteral("mm/hr"));
        QCOMPARE(registry()->unitLabel(QStringLiteral("QTS")), QStringLiteral("CMS"));
        QCOMPARE(registry()->unitLabel(QStringLiteral("SPARE")), QString());
        QCOMPARE(registry()->unitLabel(QStringLiteral("NO_SUCH_SERIES")), QString());

        // Header "NAME (unit)" for display, the bare name for renaming; the value axis title.
        const auto expectEditor = [&](const QString &series, const QString &unit) {
            QUndoStack stack;
            openswmmvis::ui::TimeseriesEditorDialog dialog(registry(), &stack,
                                                           registry()->findByName(series));
            QCOMPARE(dialog.tableModel()->headerData(1, Qt::Horizontal, Qt::DisplayRole).toString(),
                     unit.isEmpty() ? series : QStringLiteral("%1 (%2)").arg(series, unit));
            QCOMPARE(dialog.tableModel()->headerData(1, Qt::Horizontal, Qt::EditRole).toString(),
                     series);
            const auto axes = dialog.chartView()->chart()->axes(Qt::Vertical);
            QVERIFY(!axes.isEmpty());
            QCOMPARE(axes.first()->titleText(), unit);
        };
        expectEditor(QStringLiteral("QTS"), QStringLiteral("CMS"));
        expectEditor(QStringLiteral("TS1"), QStringLiteral("mm/hr"));
        expectEditor(QStringLiteral("SPARE"), QString());

        // Rebinding the chart (a pick in the series list) retitles the axis.
        {
            QUndoStack stack;
            openswmmvis::ui::TimeseriesEditorDialog dialog(
                registry(), &stack, registry()->findByName(QStringLiteral("QTS")));
            dialog.chartView()->setProvider(registry()->findByName(QStringLiteral("TS1")));
            QCOMPARE(dialog.chartView()->chart()->axes(Qt::Vertical).first()->titleText(),
                     QStringLiteral("mm/hr"));
        }

        QString err;
        QVERIFY2(p.window->applyFlowUnitsChange(swmm_CFS,
                                                SWMMVisProjectWindow::OptionChange::Convert, &err),
                 qPrintable(err));
        QCOMPARE(registry()->unitLabel(QStringLiteral("TS1")), QStringLiteral("in/hr"));
        QCOMPARE(registry()->unitLabel(QStringLiteral("QTS")), QStringLiteral("CFS"));
        expectEditor(QStringLiteral("QTS"), QStringLiteral("CFS"));
    }

    /**
     * @brief P4 / D12: the prompt's rule preview is what the change writes. Each rule's "after"
     *        text in Details is in the saved [CONTROLS] section, with the thresholds restated.
     */
    void rulePreviewMatchesTheSavedRules()
    {
        const auto restore = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        bool ok = false;
        Project p = load(QStringLiteral("cms_rules_gui.inp"), ok, QStringLiteral("cms_rules.inp"));
        QVERIFY(ok);
        QString text;
        answerNextBox(QStringLiteral("unitsConvertButton"), &text, nullptr);
        QVERIFY(p.window->requestFlowUnitsChange(swmm_CFS, nullptr));
        QString err;
        QVERIFY2(p.window->save(&err), qPrintable(err));

        // The saved rules, one simplified line each.
        QFile saved(p.window->modelLayer()->modelFilePath());
        QVERIFY(saved.open(QIODevice::ReadOnly | QIODevice::Text));
        QStringList controls;
        bool inControls = false;
        for (const QString &line : QString::fromUtf8(saved.readAll()).split('\n')) {
            if (line.startsWith('['))
                inControls = line.startsWith(QStringLiteral("[CONTROLS]"));
            else if (inControls && !line.trimmed().isEmpty() && !line.startsWith(';'))
                controls << line.simplified();
        }
        QVERIFY(!controls.isEmpty());

        // Details: "  RULE name\n    before: ...\n    after:  line\n            line".
        QStringList previewed;
        const QStringList lines = text.split('\n');
        for (int i = 0; i < lines.size(); ++i) {
            if (!lines[i].trimmed().startsWith(QStringLiteral("after:")))
                continue;
            previewed << lines[i].trimmed().mid(6).simplified();
            while (i + 1 < lines.size() && lines[i + 1].startsWith(QStringLiteral("            ")))
                previewed << lines[++i].simplified();
        }
        QVERIFY2(previewed.size() >= 3, qPrintable(text));
        for (const QString &line : previewed)
            QVERIFY2(
                controls.contains(line),
                qPrintable(
                    QStringLiteral("previewed \"%1\" not in\n%2").arg(line, controls.join('\n'))));

        // The thresholds, restated with the engine's factors (D6).
        const auto threshold = [&](const QString &prefix) {
            for (const QString &line : controls)
                if (line.startsWith(prefix))
                    return line.section(' ', -1).toDouble();
            return -1.0;
        };
        QVERIFY(qAbs(threshold(QStringLiteral("IF NODE J1 DEPTH >")) - 0.5 * kLenSiToUs) < 1e-9);
        QVERIFY(qAbs(threshold(QStringLiteral("IF LINK C1 FLOW >=")) - 0.2 / 0.02832) < 1e-9);
        QVERIFY(qAbs(threshold(QStringLiteral("IF GAGE RG1 INTENSITY >")) - 12.7 / 25.4) < 1e-9);
        QCOMPARE(threshold(QStringLiteral("AND SIMULATION TIME >")), 1.5);
    }
};

QTEST_MAIN(TestUnitsChangeValues)
#include "test_units_change_values.moc"
