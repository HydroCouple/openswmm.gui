#include "core/enginestring.h"
#include "core/delimitedexport.h"
#include "project/projectserializer.h"
#include "layers/gisvectorlayer.h"
#include "layers/swmmresultslayer.h"
#include "map/mapcanvas.h"
#include "map/spatialreferencesystem.h"
#include "ui/dialogs/simoptions/qualitypage.h"
#include "ui/dialogs/simoptions/performancepage.h"
#include <QSpinBox>
#include "ui/dialogs/simoptions/datespage.h"
#include "ui/dialogs/simoptions/twodpage.h"
#include "amr_tree_deck.h"
#include "ui/dialogs/simoptions/filespage.h"
#include "ui/dialogs/simoptions/titlenotespage.h"
#include <QTextEdit>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QJsonDocument>
/**
 * @file      test_simulationoptions_roundtrip.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Baseline: opening the Simulation Options dialog and pressing Apply
 *         with NO edits must write nothing.
 *
 * This is the safety net for the dialog restructure
 * (workplans/SIMULATION_OPTIONS_AND_PROCESS_GATING_PLAN_2026-09-04.md §3.4,
 * EXECUTION_PLAN_… P0/P3): every page's read()/write() pair must be the
 * identity on an unedited model. Two independent assertions per deck:
 *
 *   1. `wroteAnyChanges()` is false after Apply — the dialog's own dirty count
 *      (writeIfChanged's numeric-aware compare) saw nothing to write.
 *   2. The model serialized BEFORE the dialog existed and AFTER Apply is
 *      equal after line/whitespace normalization in every [OPTIONS]-class section — [OPTIONS],
 *      [REPORT], [FILES], [EVENTS], [2D_OPTIONS], [TITLE] — so a write the
 *      dirty count missed (e.g. a value re-formatted to the same number)
 *      still fails here, with a readable diff of the offending section.
 *
 * Decks: a 1D DYNWAVE deck, a 2D deck, and an FV variant derived from the 1D
 * deck (there is no FV fixture yet). All outputs go next to the fixtures
 * (reviewable, CLAUDE.md §4.1).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "layers/swmmmodellayer.h"
#include "project/openswmmvisworkspace.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/simulationoptionsdialog.h"
#include "ui/dialogs/wateragesourcesdialog.h"
#include "ui/dialogs/pluginstablemodel.h"
#include "simulation/runpathresolver.h"
#include "ui/dialogs/nodecompoundeditdialog.h"
#include "ui/dialogs/linkcompoundeditdialog.h"
#include "ui/dialogs/subcatchcompoundeditdialog.h"
#include "ui/dialogs/groundwaterexchangedialog.h"
#include "ui/dialogs/streeteditordialog.h"
#include "ui/dialogs/inleteditordialog.h"
#include "ui/dialogs/hydrographgroupeditor.h"
#include "curve/curveregistry.h"
#include "ui/dialogs/curveeditordialog.h"
#include "pattern/patternregistry.h"
#include "ui/dialogs/patterneditordialog.h"
#include "timeseries/timeseriesregistry.h"
#include "ui/dialogs/timeserieseditordialog.h"
#include "transect/transectregistry.h"
#include "ui/dialogs/transecteditordialog.h"
#include "street/streetregistry.h"
#include "inlet/inletregistry.h"
#include <QListView>
#include <QCheckBox>
#include <QComboBox>
#include "ui/dialogs/simoptions/hydraulicspage.h"
#include "ui/dialogs/simoptions/enginecapabilities.h"
#include <QLineEdit>
#include <QTableView>
#include <QUndoStack>

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_water_age.h>

#include <QApplication>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QSettings>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QLabel>
#include <QObject>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QString>
#include <QStringList>
#include <QTest>
#include <QTimer>

#include <memory>

namespace
{

/** @brief Read the fixture/output root used by option round-trip cases.
 * @return Owned SWMMVIS_GUI_TEST_DATA value or dot fallback; no I/O. */
QString dataDir()
{
    return qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."));
}

/** @brief Form a fixture/output path beneath the configured data root.
 * @param[in] name Controlled relative filename; no sanitization or reservation.
 * @return Owned joined path without checking existence or creating parents. */
QString fixture(const QString &name)
{
    return QDir(dataDir()).filePath(name);
}

/** @brief Load an unparented model layer with exclusive RAII ownership.
 * @param[in] path Existing model filename copied into the layer.
 * @return Owning loaded layer, or null after load refusal and automatic cleanup.
 * Warnings/errors are discarded; no simulation is started. */
std::unique_ptr<SWMMModelLayer> openLayer(const QString &path)
{
    auto layer = std::make_unique<SWMMModelLayer>(path, nullptr);
    QList<QString> warnings, errors;
    if (!layer->loadModel(warnings, errors))
        return nullptr;
    return layer;
}

/** @brief Load a project window whose workspace lifetime follows the returned window.
 * @param[in] path Existing model filename copied into the window.
 * @param[out] error Optional joined load diagnostics set only on load refusal;
 * unchanged on success.
 * @return Owning loaded window or null after refusal and window/workspace cleanup.
 * Parents the created workspace to the window; no engine alias ownership escapes
 * independently and no save or simulation is invoked. */
std::unique_ptr<SWMMVisProjectWindow> openProjectWindow(const QString &path, QString *error)
{
    auto *workspace = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
    auto window = std::make_unique<SWMMVisProjectWindow>(workspace, path, nullptr);
    workspace->setParent(window.get());
    QList<QString> warnings, errors;
    if (!window->loadModel(warnings, errors)) {
        if (error)
            *error = errors.join(QStringLiteral("; "));
        return nullptr;
    }
    return window;
}

/** @brief Read fixture/writer text as owned UTF-8.
 * @param[in] path Filename borrowed for synchronous text-mode read.
 * @return Decoded text, empty for empty/open-refused file; partial reads have no
 * separate status. Input bytes are unchanged. */
QString readAll(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    return QString::fromUtf8(f.readAll());
}

//! Sections the dialog owns — the only ones whose text must be unchanged.
//! Object sections ([JUNCTIONS] …) are deliberately excluded so an engine
//! writer quirk elsewhere cannot fail this test.
const QStringList kOwnedSections = {
    QStringLiteral("TITLE"), QStringLiteral("OPTIONS"), QStringLiteral("REPORT"),
    QStringLiteral("FILES"), QStringLiteral("EVENTS"),  QStringLiteral("2D_OPTIONS"),
};

//! Section name → its normalized body (trimmed lines, comments/blank removed).
/** @brief Extract normalized bodies of sections owned by the options dialog.
 * @param[in] text Full input/writer text, unchanged.
 * @return Owned map for TITLE/OPTIONS/REPORT/FILES/EVENTS/2D_OPTIONS, combining
 * repeated section rows in encounter order.
 * Uppercases bracketed section names, drops blanks/leading-semicolon comments and
 * simplifies internal whitespace. This is normalized line equality, not original
 * byte equality, and it is not a full quoted-token/comment parser. */
QMap<QString, QStringList> ownedSections(const QString &text)
{
    QMap<QString, QStringList> out;
    QString current;
    for (const QString &raw : text.split('\n')) {
        const QString line = raw.trimmed();
        if (line.startsWith('[')) {
            current = line.mid(1, line.indexOf(']') - 1).toUpper();
            continue;
        }
        if (current.isEmpty() || line.isEmpty() || line.startsWith(';'))
            continue;
        if (kOwnedSections.contains(current))
            out[current] << line.simplified();
    }
    return out;
}

//! Copy \p src to \p dst with FLOW_ROUTING rewritten (FV variant).
/** @brief Overwrite a copied deck with column-zero FLOW_ROUTING assignments replaced.
 * @param[in] src Source filename read through readAll.
 * @param[in] dst Destination, truncated if already present; parent must exist.
 * @param[in] routing Raw replacement keyword inserted without validation.
 * @return False for empty/unreadable source or output-open refusal, otherwise true
 * even if no routing line matched or an unchecked write failed.
 * Uses a multiline regular expression; does not parse or run the produced deck. */
bool writeRoutingVariant(const QString &src, const QString &dst, const QString &routing)
{
    QString text = readAll(src);
    if (text.isEmpty())
        return false;
    text.replace(QRegularExpression(QStringLiteral("^FLOW_ROUTING\\s+\\S+"),
                                    QRegularExpression::MultilineOption),
                 QStringLiteral("FLOW_ROUTING         %1").arg(routing));
    QFile f(dst);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return false;
    f.write(text.toUtf8());
    return true;
}

} // namespace

class TestSimulationOptionsRoundTrip : public QObject
{
    Q_OBJECT

private:
    //! The whole contract for one deck.
    /** @brief Require an unedited dialog Apply to preserve dirty state and normalized owned-section text.
     * @param[in] deck Existing model filename loaded into an exclusively owned layer.
     * @param[in] stem Controlled prefix for retained _before/_after .inp snapshots.
     * Serializes before/after, directly invokes onApply and compares every owned
     * section in order, reporting first differences. Uses real engine/dialog without
     * a project window; does not test byte identity, notes persistence or simulation. */
    void roundTrip(const QString &deck, const QString &stem)
    {
        auto layer = openLayer(deck);
        QVERIFY2(layer, qPrintable(QStringLiteral("cannot open %1").arg(deck)));
        SWMM_Engine e = layer->engine();
        QVERIFY(e);

        // 1. Serialize BEFORE the dialog touches anything.
        const QString before = fixture(stem + QStringLiteral("_before.inp"));
        QCOMPARE(swmm_model_write(e, before.toUtf8().constData()), 0);

        // 2. Open the dialog exactly as SWMMVis::onSimulationOptions does
        //    (no project window: notes/HTML persistence is guarded on it).
        SimulationOptionsDialog dlg(e, layer.get(), QStringLiteral("6.0.0"),
                                    /*projectWindow*/ nullptr, /*parent*/ nullptr);
        QVERIFY(!dlg.wroteAnyChanges());

        // 3. Apply with no edits. onApply is a private slot; the meta-call is
        //    how the OK/Apply buttons reach it.
        QVERIFY(QMetaObject::invokeMethod(&dlg, "onApply", Qt::DirectConnection));

        // 4a. The dialog's own dirty count saw nothing.
        QVERIFY2(!dlg.wroteAnyChanges(),
                 "Apply with no edits reported changes — some page's write() "
                 "is not the identity of its read()");

        // 4b. The owned sections are textually unchanged.
        const QString after = fixture(stem + QStringLiteral("_after.inp"));
        QCOMPARE(swmm_model_write(e, after.toUtf8().constData()), 0);
        const auto a = ownedSections(readAll(before));
        const auto b = ownedSections(readAll(after));
        for (const QString &sec : kOwnedSections) {
            const QStringList la = a.value(sec), lb = b.value(sec);
            if (la == lb)
                continue;
            // Readable diff: the first differing / missing lines of each side.
            QStringList onlyBefore, onlyAfter;
            for (const QString &l : la)
                if (!lb.contains(l))
                    onlyBefore << l;
            for (const QString &l : lb)
                if (!la.contains(l))
                    onlyAfter << l;
            QFAIL(qPrintable(
                QStringLiteral(
                    "[%1] changed by an unedited Apply on %2\n  before-only: %3\n  after-only:  %4")
                    .arg(sec, QFileInfo(deck).fileName(),
                         onlyBefore.mid(0, 6).join(QStringLiteral(" | ")),
                         onlyAfter.mid(0, 6).join(QStringLiteral(" | ")))));
        }
    }

private slots:
    void fileIoImportedPrecisionAndTinyEdit()
    {
        auto layer = openLayer(fixture("mini_2d.inp"));
        QVERIFY(layer);
        auto engine = layer->engine();
        const QMap<QString, QString> values{{"MINIMUM_STEP","0.001"}, {"FV_CFL","0.025"},
            {"QUALITY_STEP","0.001"}, {"DRY_DAYS","1.2345"}, {"ROUTING_STEP","0.123456789"}};
        auto read = [&](const QString& key, bool ext = false) {
            return openswmmvis::readEngineString([&](char* b,int n) {
                return ext ? swmm_options_get_ext(engine,key.toUtf8().constData(),b,n)
                           : swmm_options_get(engine,key.toUtf8().constData(),b,n);
            });
        };
        QMap<QString,QString> expected;
        for (auto it=values.begin(); it!=values.end(); ++it) {
            QCOMPARE(swmm_options_set(engine,it.key().toUtf8().constData(),it.value().toUtf8().constData()),0);
            expected[it.key()] = read(it.key());
        }
        QCOMPARE(swmm_options_set_ext(engine,"LIMITER_EPSILON","0"),0);
        SimulationOptionsDialog dialog(engine,layer.get(),"6.0.0",nullptr,nullptr);
        dialog.findChild<openswmmvis::ui::HydraulicsPage*>()->write();
        dialog.findChild<openswmmvis::ui::QualityPage*>()->write();
        dialog.findChild<openswmmvis::ui::DatesPage*>()->write();
        for (auto it=expected.begin(); it!=expected.end(); ++it) QCOMPARE(read(it.key()),it.value());
        auto* page = dialog.findChild<openswmmvis::ui::TwoDPage*>();
        QVERIFY(page);
        bool edited=false;
        for (auto* spin:page->findChildren<QDoubleSpinBox*>())
            if(spin->property("optionKey").toString()=="LIMITER_EPSILON") {spin->setValue(1e-9);edited=true;}
        QVERIFY(edited);
        page->write();
        QCOMPARE(read("LIMITER_EPSILON",true).toDouble(),1e-9);
        page->write(); // The applied draft becomes the next baseline.
        QCOMPARE(read("LIMITER_EPSILON",true).toDouble(),1e-9);
        auto *performance = dialog.findChild<openswmmvis::ui::PerformancePage*>();
        QVERIFY(performance);
        auto *threads = performance->findChild<QSpinBox*>();
        QVERIFY(threads);
        const int count = threads->value() == 1 ? 2 : 1;
        threads->setValue(count);
        QCOMPARE(performance->write(), 1);
        QCOMPARE(read("THREADS").toInt(), count);
        QCOMPARE(performance->write(), 0);
    }

    void fileIoLongStringsAndBuiltinWriterSelection()
    {
        auto layer = openLayer(fixture("mini_2d.inp"));
        QVERIFY(layer);
        auto engine=layer->engine();
        const QString notes=QString(5000,'x')+QString::fromUtf8(" 洪水");
        QCOMPARE(swmm_title_set(engine,notes.toUtf8().constData()),0);
        QStringList names;for(int i=0;i<50;++i) names<<QString("node_%1").arg(i,4,10,QChar('0'));
        QCOMPARE(swmm_options_set(engine,"RPT_NODES",names.join(' ').toUtf8().constData()),0);
        const QString pluginArgs(6000, 'a');
        QCOMPARE(swmm_plugin_set(engine,"org.hydrocouple.openswmm.plugins.geopackage",pluginArgs.toUtf8().constData()),0);
        {
            SimulationOptionsDialog dialog(engine,layer.get(),"6.0.0",nullptr,nullptr);
            auto* title=dialog.findChild<openswmmvis::ui::TitleNotesPage*>();
            QCOMPARE(title->findChild<QTextEdit*>()->toPlainText(),notes);
            auto* files=dialog.findChild<openswmmvis::ui::FilesPage*>();
            auto* plugins = files->findChild<PluginsTableModel*>();
            QVERIFY(plugins); QCOMPARE(plugins->argsAt(0), pluginArgs);
            bool complete=false;
            for(auto* edit:files->findChildren<QLineEdit*>())
                if(edit->text().contains("node_0049")) complete=true;
            QVERIFY(complete);
            int writers=0;
            for(auto* combo:files->findChildren<QComboBox*>())
                if(combo->property("optionKey").toString().startsWith("IO_") &&
                   combo->property("optionKey").toString().endsWith("_WRITER")) {
                    QVERIFY(!combo->currentData().toString().isEmpty());
                    combo->setCurrentIndex(0);++writers;
                }
            QCOMPARE(writers,3);files->write();
        }
        SimulationOptionsDialog reopened(engine,layer.get(),"6.0.0",nullptr,nullptr);
        QCOMPARE(reopened.findChild<PluginsTableModel*>()->argsAt(0), pluginArgs);
        for(auto* combo:reopened.findChild<openswmmvis::ui::FilesPage*>()->findChildren<QComboBox*>())
            if(combo->property("optionKey").toString().startsWith("IO_") &&
               combo->property("optionKey").toString().endsWith("_WRITER"))
                QVERIFY(combo->currentData().toString().isEmpty());
    }

    void fileIoQuotedExportAndFailure()
    {
        const QString root=fixture("ui_file_io");QVERIFY(QDir().mkpath(root));
        QStandardItemModel model(1,1);
        model.setHeaderData(0,Qt::Horizontal,"label,header");
        model.setData(model.index(0,0),"a,\"b\"\nnext");
        QString error;const QString path=root+"/quoted.csv";
        QVERIFY2(openswmmvis::exportDelimitedModel(model,path,',',error),qPrintable(error));
        QFile file(path);QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(file.readAll()),QString("\"label,header\"\n\"a,\"\"b\"\"\nnext\"\n"));
        QVERIFY(!openswmmvis::exportDelimitedModel(model,root,',',error));
        QVERIFY(!error.isEmpty());
    }

    void fileIoProjectDisplayCalibrationAndPaths()
    {
        QSettings priorSettings;
        QMap<QString,QVariant> priorValues;
        for (const auto& key : priorSettings.allKeys()) priorValues[key] = priorSettings.value(key);
        const auto restoreSettings = qScopeGuard([&] {
            QSettings settings; settings.clear();
            for (auto it=priorValues.begin(); it!=priorValues.end(); ++it) settings.setValue(it.key(),it.value());
        });

        const QString root=fixture("ui_file_io");QVERIFY(QDir().mkpath(root));
        QString error;auto window=openProjectWindow(fixture("mini_2d.inp"),&error);
        QVERIFY2(window,qPrintable(error));
        const QString observations=QDir(root).absoluteFilePath("observed.csv");
        window->setCalibrationEntries(QJsonArray{QJsonObject{{"kind","Link"},{"name","C1"},
            {"attribute","depth"},{"path",observations},{"column","observed"}}});
        auto* custom=SpatialReferenceSystem::fromWktOrProj(
            "+proj=aeqd +lat_0=47.1234 +lon_0=-122.1234 +datum=WGS84 +units=m +no_defs",window->canvas());
        QVERIFY(custom);window->canvas()->setCanvasSRS(custom,true);
        const auto wkt=custom->toWkt();
        const QString vectorPath=QDir(root).absoluteFilePath("points.geojson");
        {QFile file(vectorPath);QVERIFY(file.open(QIODevice::WriteOnly));
         file.write(R"({"type":"FeatureCollection","features":[{"type":"Feature","properties":{"id":1},"geometry":{"type":"Point","coordinates":[0,0]}}]})");}
        auto* vector=new GISVectorLayer(QString());QSignalSpy opened(vector,&GISVectorLayer::openFinished);
        vector->openAsync(vectorPath);QVERIFY(opened.wait(10000));QVERIFY(opened.first().first().toBool());
        auto symbol=vector->symbol();symbol.markerSize=9.25;symbol.markerFill=Qt::cyan;vector->setSymbol(symbol);
        vector->setFilterExpression("id = 1");window->canvas()->addLayer(vector,false);
        QCOMPARE(swmm_options_set_ext(window->modelLayer()->engine(),"IO_OUTPUT_PATH","results/custom.out"),0);
        QCOMPARE(swmm_options_set_ext(window->modelLayer()->engine(),"IO_OUTPUT_WRITER","BUILTIN"),0);
        const QString portableModel=QDir(root).absoluteFilePath("portable.inp");
        QCOMPARE(swmm_model_write(window->modelLayer()->engine(),portableModel.toUtf8().constData()),0);
        auto portable=openProjectWindow(portableModel,&error);QVERIFY2(portable,qPrintable(error));
        QCOMPARE(QDir::cleanPath(openswmmvis::resolveRunOutputPathFromSettings(portableModel,
                    openswmmvis::RunOutputKind::Out)),
                 QFileInfo(fixture("mini_2d.inp")).absoluteDir().filePath("results/custom.out"));
        const QString output=QDir(root).absoluteFilePath("results.out"), report=QDir(root).absoluteFilePath("results.rpt");
        QCOMPARE(swmm_engine_run(fixture("mini_2d.inp").toUtf8().constData(),report.toUtf8().constData(),output.toUtf8().constData(),nullptr),0);
        auto* results=new SWMMResultsLayer(output,window->modelLayer());
        QList<QString> warnings,errors;QVERIFY(results->openResults(warnings,errors));
        results->setName("Retained results name");results->setVisible(false);results->setOpacity(.37);
        window->canvas()->addLayer(results,false);
        const QString project=QDir(root).absoluteFilePath("saved.oswp");
        QVERIFY2(ProjectSerializer::saveToFile(project,window.get(),&error),qPrintable(error));
        auto restored=openProjectWindow(fixture("mini_2d.inp"),&error);QVERIFY2(restored,qPrintable(error));
        QVERIFY(restored->calibrationEntries().isEmpty());
        QStringList restoreWarnings;
        QVERIFY2(ProjectSerializer::applyFromFile(project,restored.get(),&error,&restoreWarnings),qPrintable(error));
        QCOMPARE(restored->calibrationEntries().size(),1);
        QCOMPARE(restored->calibrationEntries().first().toObject().value("path").toString(),observations);
        QCOMPARE(restored->canvas()->canvasSRS()->toWkt(),wkt);
        auto findVector=[&]() -> GISVectorLayer* {
            for(auto* item:restored->canvas()->layers())
                if(auto* layer=qobject_cast<GISVectorLayer*>(item)) return layer;
            return nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(findVector(),10000);
        QCOMPARE(findVector()->filterExpression(),QString("id = 1"));
        QCOMPARE(findVector()->symbol().markerSize,9.25);
        QCOMPARE(findVector()->symbol().markerFill,QColor(Qt::cyan));
        bool resultRestored=false;
        for(auto* item:restored->canvas()->layers())
            if(auto* layer=qobject_cast<SWMMResultsLayer*>(item)) {
                QCOMPARE(layer->name(),QString("Retained results name"));
                QVERIFY(!layer->isVisible());QCOMPARE(layer->opacity(),.37);resultRestored=true;
            }
        QVERIFY(resultRestored);
        const auto value=openswmmvis::readEngineString([&](char*b,int n){
            return swmm_options_get_ext(restored->modelLayer()->engine(),"IO_OUTPUT_PATH",b,n);});
        QCOMPARE(value,QFileInfo(fixture("mini_2d.inp")).absoluteDir().filePath("results/custom.out"));
    }



    /** @brief Require a project's empty output and report paths to leave a model without
     * paths unchanged, and still clear a path the model holds (GUI issue #24).
     * A model copy of its own keys the per-model settings; they are restored afterwards. */
    void fileIoEmptyProjectPathsLeaveTheModelAlone()
    {
        QSettings priorSettings;
        QMap<QString, QVariant> priorValues;
        for (const auto &key : priorSettings.allKeys())
            priorValues[key] = priorSettings.value(key);
        const auto restoreSettings = qScopeGuard([&] {
            QSettings settings;
            settings.clear();
            for (auto it = priorValues.begin(); it != priorValues.end(); ++it)
                settings.setValue(it.key(), it.value());
        });

        const QString root = fixture("ui_file_io_empty_paths");
        QVERIFY(QDir().mkpath(root));
        const QString model = QDir(root).absoluteFilePath("model.inp");
        QFile::remove(model);
        QVERIFY(QFile::copy(fixture("mini_2d.inp"), model));
        const auto option = [](SWMMVisProjectWindow *window, const char *key) {
            return openswmmvis::readEngineString(
                [&](char *b, int n) {
                    return swmm_options_get_ext(window->modelLayer()->engine(), key, b, n);
                },
                QStringLiteral("<unset>"));
        };

        QString error;
        auto window = openProjectWindow(model, &error);
        QVERIFY2(window, qPrintable(error));
        QCOMPARE(option(window.get(), "IO_OUTPUT_PATH"), QStringLiteral("<unset>"));
        const QString project = QDir(root).absoluteFilePath("saved.oswp");
        QVERIFY2(ProjectSerializer::saveToFile(project, window.get(), &error), qPrintable(error));
        QFile saved(project);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        const QJsonObject config = QJsonDocument::fromJson(saved.readAll())
                                       .object()
                                       .value("sessions")
                                       .toArray()
                                       .first()
                                       .toObject()
                                       .value("outputConfiguration")
                                       .toObject();
        QVERIFY(config.contains("IO_OUTPUT_PATH") && config.contains("IO_REPORT_PATH"));
        QCOMPARE(config.value("IO_OUTPUT_PATH").toString(), QString());
        QCOMPARE(config.value("IO_REPORT_PATH").toString(), QString());

        // Reading the project back adds no empty path options: the model saves as it was.
        auto restored = openProjectWindow(model, &error);
        QVERIFY2(restored, qPrintable(error));
        QStringList warnings;
        QVERIFY2(ProjectSerializer::applyFromFile(project, restored.get(), &error, &warnings),
                 qPrintable(error));
        QCOMPARE(option(restored.get(), "IO_OUTPUT_PATH"), QStringLiteral("<unset>"));
        QCOMPARE(option(restored.get(), "IO_REPORT_PATH"), QStringLiteral("<unset>"));
        const QString written = QDir(root).absoluteFilePath("restored.inp");
        QCOMPARE(swmm_model_write(restored->modelLayer()->engine(), written.toUtf8().constData()),
                 0);
        QVERIFY(!readAll(written).contains("IO_OUTPUT_PATH"));
        QVERIFY(!readAll(written).contains("IO_REPORT_PATH"));

        // A path the model holds is still cleared by the project's empty one.
        auto holding = openProjectWindow(model, &error);
        QVERIFY2(holding, qPrintable(error));
        QCOMPARE(
            swmm_options_set_ext(holding->modelLayer()->engine(), "IO_OUTPUT_PATH", "old/run.out"),
            0);
        QVERIFY2(ProjectSerializer::applyFromFile(project, holding.get(), &error, &warnings),
                 qPrintable(error));
        QCOMPARE(option(holding.get(), "IO_OUTPUT_PATH"), QString());
    }

    /** @brief Require native implicit-FV edits to remain pending until Apply and participate in one undo/redo command.
     * Checks cancel preservation, scientific volume tolerance 2e-11, implicit LTS
     * disablement, unchanged mesh/celerity controls and rejection of a later NaN edit.
     * Skips without the native implicit engine capability; does not run hydraulics. */
    void nativeImplicitPendingApplyCancelUndoAndScientificTolerance()
    {
        auto layer = openLayer(fixture("gw_exchange_fixture.inp"));
        QVERIFY(layer);
        auto e = layer->engine();
        const auto caps = openswmmvis::ui::probeEngineCapabilities(e, QStringLiteral("6.0.0"));
        if (!caps.implicitFv)
            QSKIP("The loaded engine does not advertise native implicit finite-volume support.");
        const auto original = layer->getOption("FV_TIME_INTEGRATION");
        const auto length = layer->getOption("FV_CELL_LENGTH");
        const auto cells = layer->getOption("FV_MIN_CELLS");
        const auto celerity = layer->getOption("FV_SLOT_CELERITY");
        auto combo = [](QWidget *parent, const char *key) -> QComboBox * {
            for (auto *w : parent->findChildren<QComboBox *>())
                if (w->property("optionKey").toString() == QLatin1String(key))
                    return w;
            return nullptr;
        };
        {
            SimulationOptionsDialog dialog(e, layer.get(), QStringLiteral("6.0.0"), nullptr,
                                           nullptr);
            auto *integrator = combo(&dialog, "FV_TIME_INTEGRATION");
            QVERIFY(integrator);
            const int be = integrator->findData(QStringLiteral("BACKWARD_EULER"));
            QVERIFY(be >= 0);
            integrator->setCurrentIndex(be);
            QCOMPARE(layer->getOption("FV_TIME_INTEGRATION"), original);
            dialog.reject();
            QCOMPARE(layer->getOption("FV_TIME_INTEGRATION"), original);
        }
        QUndoStack undo;
        SimulationOptionsDialog dialog(e, layer.get(), QStringLiteral("6.0.0"), nullptr, nullptr);
        dialog.setUndoStack(&undo);
        auto *routing = combo(&dialog, "FLOW_ROUTING");
        QVERIFY(routing);
        routing->setCurrentIndex(routing->findData(QStringLiteral("FV")));
        auto *integrator = combo(&dialog, "FV_TIME_INTEGRATION");
        QVERIFY(integrator);
        integrator->setCurrentIndex(integrator->findData(QStringLiteral("BACKWARD_EULER")));
        auto *tolerance = dialog.findChild<QLineEdit *>(QStringLiteral("FV_IMPLICIT_VOLUME_ATOL"));
        QVERIFY(tolerance);
        tolerance->setText(QStringLiteral("2e-11"));
        auto *page = dialog.findChild<openswmmvis::ui::HydraulicsPage *>();
        QVERIFY(page);
        QString warning;
        QVERIFY2(page->validate(&warning), qPrintable(warning));
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
        QCOMPARE(layer->getOption("FV_TIME_INTEGRATION"), QStringLiteral("BACKWARD_EULER"));
        QCOMPARE(layer->getOption("FV_IMPLICIT_VOLUME_ATOL").toDouble(), 2e-11);
        QCOMPARE(layer->getOption("FV_LTS"), QStringLiteral("NO"));
        QCOMPARE(layer->getOption("FV_CELL_LENGTH"), length);
        QCOMPARE(layer->getOption("FV_MIN_CELLS"), cells);
        QCOMPARE(layer->getOption("FV_SLOT_CELERITY"), celerity);
        QCOMPARE(undo.count(), 1);
        undo.undo();
        QCOMPARE(layer->getOption("FV_TIME_INTEGRATION"), original);
        undo.redo();
        QCOMPARE(layer->getOption("FV_TIME_INTEGRATION"), QStringLiteral("BACKWARD_EULER"));
        QCOMPARE(layer->getOption("FV_IMPLICIT_VOLUME_ATOL").toDouble(), 2e-11);
        tolerance->setText(QStringLiteral("nan"));
        QVERIFY(!page->validate(&warning));
        QCOMPARE(layer->getOption("FV_IMPLICIT_VOLUME_ATOL").toDouble(), 2e-11);
    }

    /** @brief Require null-engine capability probing and a schema-less hydraulics page to omit BACKWARD_EULER support. */
    void nativeImplicitAbsentSchemaDoesNotAdvertiseSupport()
    {
        auto caps = openswmmvis::ui::probeEngineCapabilities(nullptr, QStringLiteral("6.0.0"));
        QVERIFY(!caps.implicitFv);
        openswmmvis::ui::SimOptionsContext context(nullptr, nullptr, nullptr, caps);
        openswmmvis::ui::HydraulicsPage page(context);
        page.read();
        for (auto *combo : page.findChildren<QComboBox *>())
            if (combo->property("optionKey").toString() == QStringLiteral("FV_TIME_INTEGRATION"))
                QCOMPARE(combo->findData(QStringLiteral("BACKWARD_EULER")), -1);
    }

    /** @brief Register twelve editor families for both engine-close and layer-destruction invalidation paths. */
    void modelEditorOwnerLifetime_data()
    {
        QTest::addColumn<QString>("family");
        QTest::addColumn<bool>("destroyOwner");
        for (const QString &family :
             {QStringLiteral("node"), QStringLiteral("link"), QStringLiteral("subcatchment"),
              QStringLiteral("groundwater"), QStringLiteral("simulation"), QStringLiteral("street"),
              QStringLiteral("inlet"), QStringLiteral("hydrograph"), QStringLiteral("curve"),
              QStringLiteral("pattern"), QStringLiteral("timeseries"),
              QStringLiteral("transect")}) {
            QTest::newRow(qPrintable(family + "-close-engine")) << family << false;
            QTest::newRow(qPrintable(family + "-delete-layer")) << family << true;
        }
    }

    /** @brief Require each real model editor to disable, hide and reject when its engine owner closes or dies.
     * Checks engineAboutToClose still exposes the live handle independently of dialog
     * connections, then processes 350 ms of delayed callbacks after invalidation.
     * Constructs actual registries/providers for data editors with RAII ownership. */
    void modelEditorOwnerLifetime()
    {
        QFETCH(QString, family);
        QFETCH(bool, destroyOwner);
        auto layer = openLayer(fixture("gw_exchange_fixture.inp"));
        QVERIFY(layer);
        std::unique_ptr<QDialog> dialog;
        const auto engine = layer->engine();
        if (family == "node") {
            NodeCompoundEditRef ref;
            ref.engine = engine;
            ref.layer = layer.get();
            ref.nodeName = "J1";
            dialog = std::make_unique<NodeCompoundEditDialog>(ref);
        } else if (family == "link") {
            LinkCompoundEditRef ref;
            ref.engine = engine;
            ref.layer = layer.get();
            ref.linkName = "C1";
            dialog = std::make_unique<LinkCompoundEditDialog>(ref);
        } else if (family == "subcatchment" || family == "groundwater") {
            SubcatchCompoundEditRef ref;
            ref.engine = engine;
            ref.layer = layer.get();
            ref.subName = "S1";
            if (family == "groundwater")
                dialog = std::make_unique<GroundwaterExchangeDialog>(ref);
            else
                dialog = std::make_unique<SubcatchCompoundEditDialog>(ref);
        } else if (family == "simulation") {
            dialog = std::make_unique<SimulationOptionsDialog>(engine, layer.get());
        } else if (family == "curve") {
            auto *reg =
                qobject_cast<openswmmvis::curve::CurveRegistry *>(layer->ensureCurveRegistry());
            QVERIFY(reg);
            dialog = std::make_unique<openswmmvis::ui::CurveEditorDialog>(reg, nullptr);
        } else if (family == "pattern") {
            auto *reg = qobject_cast<openswmmvis::pattern::PatternRegistry *>(
                layer->ensurePatternRegistry());
            QVERIFY(reg);
            dialog = std::make_unique<openswmmvis::ui::PatternEditorDialog>(reg, nullptr);
        } else if (family == "timeseries") {
            auto *reg = qobject_cast<openswmmvis::timeseries::TimeseriesRegistry *>(
                layer->ensureTimeseriesRegistry());
            QVERIFY(reg);
            dialog = std::make_unique<openswmmvis::ui::TimeseriesEditorDialog>(reg, nullptr);
        } else if (family == "transect") {
            auto *reg = qobject_cast<openswmmvis::transect::TransectRegistry *>(
                layer->ensureTransectRegistry());
            QVERIFY(reg);
            dialog =
                std::make_unique<openswmmvis::ui::TransectEditorDialog>(reg, layer.get(), nullptr);
        } else if (family == "street") {
            auto *reg =
                qobject_cast<openswmmvis::street::StreetRegistry *>(layer->ensureStreetRegistry());
            QVERIFY(reg);
            QVERIFY(reg->create("LifetimeStreet"));
            dialog = std::make_unique<openswmmvis::ui::StreetEditorDialog>(reg, layer.get());
        } else if (family == "inlet") {
            auto *reg =
                qobject_cast<openswmmvis::inlet::InletRegistry *>(layer->ensureInletRegistry());
            QVERIFY(reg);
            QVERIFY(reg->create("LifetimeInlet"));
            dialog =
                std::make_unique<openswmmvis::ui::InletEditorDialog>(reg, layer.get(), nullptr);
        } else {
            QVERIFY(layer->applyHydrographAddGroup("LifetimeUH", QString(), 0));
            dialog = std::make_unique<HydrographGroupEditor>(layer.get());
        }
        dialog->show();
        QVERIFY(dialog->isEnabled());
        bool sawLiveEngine = false;
        QObject closeObserver;
        SWMMModelLayer *owner = layer.get();
        // A dialog may disconnect all of its layer callbacks while invalidating.
        // Observe the engine contract independently of those recipient connections.
        connect(owner, &SWMMModelLayer::engineAboutToClose, &closeObserver,
                [&] { sawLiveEngine = owner->engine() == engine; });
        if (destroyOwner)
            layer.reset();
        else
            layer->closeEngine();
        QVERIFY(sawLiveEngine);
        QVERIFY(!dialog->isEnabled());
        QVERIFY(!dialog->isVisible());
        QCOMPARE(dialog->result(), int(QDialog::Rejected));
        // Includes pending preview/debounce callbacks after the engine is gone.
        QTest::qWait(350);
        QVERIFY(!dialog->isEnabled());
    }

    /** @brief Register street/inlet registry destruction and inlet undo-stack destruction cases. */
    void nestedRegistryAndUndoLifetime_data()
    {
        QTest::addColumn<QString>("owner");
        QTest::newRow("street-registry") << QStringLiteral("street");
        QTest::newRow("inlet-registry") << QStringLiteral("inlet");
        QTest::newRow("inlet-undo-stack") << QStringLiteral("undo");
    }

    /** @brief Require nested editor dependency destruction to hide/disable the editor and clear its provider selection/model.
     * Checks null current provider, empty name and zero provider rows, then lets
     * 350 ms of delayed callbacks drain; static combo choices are outside the check. */
    void nestedRegistryAndUndoLifetime()
    {
        QFETCH(QString, owner);
        std::unique_ptr<QDialog> dialog;
        auto streets = std::make_unique<openswmmvis::street::StreetRegistry>();
        auto inlets = std::make_unique<openswmmvis::inlet::InletRegistry>();
        auto undo = std::make_unique<QUndoStack>();
        QVERIFY(streets->create("Street"));
        QVERIFY(inlets->create("Inlet"));
        if (owner == "street")
            dialog = std::make_unique<openswmmvis::ui::StreetEditorDialog>(streets.get(), nullptr);
        else
            dialog = std::make_unique<openswmmvis::ui::InletEditorDialog>(inlets.get(), nullptr,
                                                                          undo.get());
        dialog->show();
        if (owner == "street")
            streets.reset();
        else if (owner == "inlet")
            inlets.reset();
        else
            undo.reset();
        QVERIFY(!dialog->isEnabled());
        QVERIFY(!dialog->isVisible());
        // Check the provider list, not QComboBox's internal popup QListViews:
        // static inlet-type choices legitimately remain present in a disabled editor.
        QListView *providerList = nullptr;
        if (owner == "street") {
            auto *editor = qobject_cast<openswmmvis::ui::StreetEditorDialog *>(dialog.get());
            QVERIFY(editor);
            providerList = editor->listView();
            QVERIFY(!editor->currentProvider());
            QVERIFY(editor->nameEdit()->text().isEmpty());
        } else {
            auto *editor = qobject_cast<openswmmvis::ui::InletEditorDialog *>(dialog.get());
            QVERIFY(editor);
            providerList = editor->listView();
            QVERIFY(!editor->currentProvider());
            QVERIFY(editor->nameEdit()->text().isEmpty());
        }
        QVERIFY(providerList);
        QVERIFY(providerList->model());
        QCOMPARE(providerList->model()->rowCount(), 0);
        QTest::qWait(350);
    }
    /*! Point QSettings at a scratch store under the test data directory.
     *
     *  The dialog keeps a per-project "is the 2D module on" preference in
     *  QSettings, and consults it while deciding whether the 2D checkbox
     *  carries a real user intent. Without this redirect the test reads
     *  whatever the developer's machine happens to have stored for these
     *  fixture paths, so "Apply with no edits writes nothing" became a
     *  question about local history rather than about the dialog — which is
     *  exactly how the long-standing IGNORE_2D red hid for so long. Must run
     *  before any QSettings is constructed.
     */
    /** @brief Redirect process Qt settings to retained round-trip-test INI storage before dialog construction.
     * Sets test organization/application names and a user-scope path under dataDir.
     * mkpath is unchecked and prior process settings are not restored by this suite. */
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("openswmm-test"));
        QCoreApplication::setApplicationName(QStringLiteral("test_simulationoptions_roundtrip"));
        // IniFormat is mandatory: setPath() is ignored for NativeFormat on macOS.
        QSettings::setDefaultFormat(QSettings::IniFormat);
        const QString scratch =
            QDir(dataDir()).filePath(QStringLiteral("simopts_roundtrip_settings"));
        QDir().mkpath(scratch);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, scratch);
    }

    /** @brief Require no-edit Apply round-trip identity on the typed-selection 1D DYNWAVE fixture. */
    void dynwave1D()
    {
        roundTrip(fixture(QStringLiteral("typed_selection_fixture.inp")),
                  QStringLiteral("simopts_roundtrip_dynwave"));
    }

    /** @brief Require no-edit Apply round-trip identity on the mini_2d fixture. */
    void twoD()
    {
        roundTrip(fixture(QStringLiteral("mini_2d.inp")), QStringLiteral("simopts_roundtrip_2d"));
    }

    /** @brief The same identity with the key in the deck: mini_2d at FULL_SWE order 2 under
     *  ORDER2_TIME_SCHEME HANCOCK, generated in simopts_roundtrip_hancock_out/. Skips on an
     *  engine without the key. */
    void twoDHancock()
    {
        QFile source(fixture(QStringLiteral("mini_2d.inp")));
        QVERIFY(source.open(QIODevice::ReadOnly));
        QByteArray text = source.readAll();
        const QByteArray section("[2D_OPTIONS]\n");
        QVERIFY(text.contains(section));
        text.replace(section, section + "MOMENTUM_EQUATION FULL_SWE\nRECONSTRUCTION_ORDER 2\n"
                                        "ORDER2_TIME_SCHEME HANCOCK\n");
        const QString dir = fixture(QStringLiteral("simopts_roundtrip_hancock_out"));
        QVERIFY(QDir().mkpath(dir));
        const QString deck = QDir(dir).filePath(QStringLiteral("mini_2d_hancock.inp"));
        QFile out(deck);
        QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(out.write(text), text.size());
        out.close();
        {
            auto probe = openLayer(deck);
            char value[32] = {};
            if (!probe ||
                swmm_options_get_ext(probe->engine(), "ORDER2_TIME_SCHEME", value, sizeof value) !=
                    0 ||
                value[0] == '\0')
                QSKIP("The linked engine predates ORDER2_TIME_SCHEME.");
            QCOMPARE(QString::fromLatin1(value), QStringLiteral("HANCOCK"));
        }
        roundTrip(deck, QStringLiteral("simopts_roundtrip_2d_hancock"));
    }

    /** @brief The same identity with wind from two series and every WIND key off its default,
     *  generated in simopts_roundtrip_wind_out/. Skips on an engine without the keys. */
    void twoDWind()
    {
        QFile source(fixture(QStringLiteral("mini_2d.inp")));
        QVERIFY(source.open(QIODevice::ReadOnly));
        QByteArray text = source.readAll();
        const QByteArray section("[2D_OPTIONS]\n");
        QVERIFY(text.contains(section));
        text.replace(section, section + "WIND_STRESS YES\nWIND_SPEED_SERIES WSPD\n"
                                        "WIND_DIRECTION_SERIES WDIR\nWIND_SPEED_UNITS KNOTS\n"
                                        "WIND_DRAG CONSTANT\nWIND_CD 0.00123456789\n"
                                        "WIND_CD_MAX 0.0031\nWIND_MIN_DEPTH 0.0123456789\n"
                                        "WIND_AIR_DENSITY 1.2\nWIND_WATER_DENSITY 998.2\n");
        text += "\n[TIMESERIES]\nWSPD 0:00 10\nWSPD 1:00 20\nWDIR 0:00 270\nWDIR 1:00 300\n";
        const QString dir = fixture(QStringLiteral("simopts_roundtrip_wind_out"));
        QVERIFY(QDir().mkpath(dir));
        const QString deck = QDir(dir).filePath(QStringLiteral("mini_2d_wind.inp"));
        QFile out(deck);
        QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(out.write(text), text.size());
        out.close();
        {
            auto probe = openLayer(deck);
            char value[32] = {};
            if (!probe ||
                swmm_options_get_ext(probe->engine(), "WIND_STRESS", value, sizeof value) != 0 ||
                value[0] == '\0')
                QSKIP("The linked engine predates WIND_STRESS.");
            QCOMPARE(QString::fromLatin1(value), QStringLiteral("YES"));
        }
        roundTrip(deck, QStringLiteral("simopts_roundtrip_2d_wind"));
    }

    /** @brief AMR: the Adaptive Mesh tab's six keys, edited on a mesh with a refinement tree,
     *  reach the engine on Apply, survive a save and reopen, and an unedited Apply of the saved
     *  model writes nothing. The deck is generated in amr_options_out/. Skips on an engine
     *  without the keys. */
    void amrKeysPersist()
    {
        const QString dir = fixture(QStringLiteral("amr_options_out"));
        QVERIFY(QDir().mkpath(dir));
        const QString deck = QDir(dir).filePath(QStringLiteral("amr_tree_roundtrip.inp"));
        QVERIFY(writeAmrTreeDeck(deck));
        auto layer = openLayer(deck);
        QVERIFY(layer);
        SWMM_Engine e = layer->engine();
        auto get = [](SWMM_Engine engine, const char *key) {
            char value[64] = {};
            return swmm_options_get_ext(engine, key, value, sizeof value) == 0
                       ? QString::fromLatin1(value).trimmed()
                       : QString();
        };
        if (get(e, "AMR").isEmpty())
            QSKIP("The linked engine predates [2D_OPTIONS] AMR.");
        SimulationOptionsDialog dlg(e, layer.get(), QStringLiteral("6.0.0"), nullptr, nullptr);
        auto editor = [&](const char *key) -> QWidget * {
            for (QWidget *w : dlg.findChildren<QWidget *>())
                if (w->property("optionKey")
                        .toString()
                        .split(QLatin1Char(','))
                        .contains(QLatin1String(key)))
                    return w;
            return nullptr;
        };
        auto *mode = qobject_cast<QComboBox *>(editor("AMR"));
        auto *terrainTol = qobject_cast<QDoubleSpinBox *>(editor("AMR_TERRAIN_TOL"));
        auto *terrainRatio = qobject_cast<QDoubleSpinBox *>(editor("AMR_TERRAIN_RATIO"));
        auto *surfaceTol = qobject_cast<QDoubleSpinBox *>(editor("AMR_SURFACE_TOL"));
        auto *interval = qobject_cast<QSpinBox *>(editor("AMR_INTERVAL"));
        auto *minLevel = qobject_cast<QSpinBox *>(editor("AMR_MIN_LEVEL"));
        QVERIFY(mode && terrainTol && terrainRatio && surfaceTol && interval && minLevel);
        // The engine's defaults, shown as read.
        QCOMPARE(mode->currentData().toString(), QStringLiteral("OFF"));
        QCOMPARE(terrainTol->value(), 0.05);
        QCOMPARE(terrainRatio->value(), 0.25);
        QCOMPARE(surfaceTol->value(), 0.002);
        QCOMPARE(interval->value(), 1);
        QCOMPARE(minLevel->value(), 0);

        mode->setCurrentIndex(mode->findData(QStringLiteral("DYNAMIC")));
        QCOMPARE(mode->currentData().toString(), QStringLiteral("DYNAMIC"));
        terrainTol->setValue(0.07);
        terrainRatio->setValue(0.3);
        surfaceTol->setValue(0.005);
        interval->setValue(2);
        minLevel->setValue(1);
        QVERIFY(QMetaObject::invokeMethod(&dlg, "onApply", Qt::DirectConnection));
        QVERIFY(dlg.wroteAnyChanges());
        auto expectSaved = [&](SWMM_Engine engine) {
            QCOMPARE(get(engine, "AMR"), QStringLiteral("DYNAMIC"));
            QCOMPARE(get(engine, "AMR_TERRAIN_TOL").toDouble(), 0.07);
            QCOMPARE(get(engine, "AMR_TERRAIN_RATIO").toDouble(), 0.3);
            QCOMPARE(get(engine, "AMR_SURFACE_TOL").toDouble(), 0.005);
            QCOMPARE(get(engine, "AMR_INTERVAL").toInt(), 2);
            QCOMPARE(get(engine, "AMR_MIN_LEVEL").toInt(), 1);
        };
        expectSaved(e);
        const QString saved = QDir(dir).filePath(QStringLiteral("amr_tree_saved.inp"));
        QCOMPARE(swmm_model_write(e, saved.toUtf8().constData()), 0);
        auto restored = openLayer(saved);
        QVERIFY(restored);
        expectSaved(restored->engine());
        roundTrip(saved, QStringLiteral("amr_options_out/amr_tree_saved"));
    }

    /** @brief Preserve theta precision and save/reload the physical-time smoothing interval. */
    void momentumSmoothingReferencePersists()
    {
        auto layer = openLayer(fixture(QStringLiteral("mini_2d.inp")));
        QVERIFY(layer);
        QCOMPARE(swmm_options_set_ext(layer->engine(), "THETA", "0.999999"), 0);
        SimulationOptionsDialog dlg(layer->engine(), layer.get(), QStringLiteral("6.0.0"),
                                    nullptr, nullptr);
        auto *spin = dlg.findChild<QDoubleSpinBox *>(QStringLiteral("thetaReferenceStepSpin"));
        QVERIFY(spin);
        auto *theta = dlg.findChild<QDoubleSpinBox *>(QStringLiteral("momentumThetaSpin"));
        QVERIFY(theta);
        QCOMPARE(theta->value(), 0.999999);
        QVERIFY(spin->property("engineSupported").toBool());
        QCOMPARE(spin->value(), 0.0);
        spin->setValue(0.125);
        QVERIFY(QMetaObject::invokeMethod(&dlg, "onApply", Qt::DirectConnection));
        QVERIFY(dlg.wroteAnyChanges());
        char value[64] = {};
        QCOMPARE(swmm_options_get_ext(layer->engine(), "THETA_REFERENCE_STEP", value,
                                      sizeof(value)), 0);
        QCOMPARE(QString::fromLatin1(value), QStringLiteral("0.125"));
        const QString path = fixture(QStringLiteral("momentum_smoothing_saved.inp"));
        QCOMPARE(swmm_model_write(layer->engine(), path.toUtf8().constData()), 0);
        auto restored = openLayer(path);
        QVERIFY(restored);
        QCOMPARE(swmm_options_get_ext(restored->engine(), "THETA_REFERENCE_STEP", value,
                                      sizeof(value)), 0);
        QCOMPARE(QString::fromLatin1(value), QStringLiteral("0.125"));
        roundTrip(path, QStringLiteral("momentum_smoothing_saved"));
        QCOMPARE(swmm_options_set_ext(restored->engine(), "THETA", "0.99999999"), 0);
        // A no-edit Apply must also preserve values beyond the spin box's
        // displayed precision/range, rather than silently disabling smoothing.
        for (const char *reference : {"1e-8", "7200", "0.123456789"}) {
            QCOMPARE(swmm_options_set_ext(restored->engine(), "THETA_REFERENCE_STEP", reference), 0);
            QCOMPARE(swmm_model_write(restored->engine(), path.toUtf8().constData()), 0);
            roundTrip(path, QStringLiteral("momentum_smoothing_precise"));
        }
    }

    /** @brief XSECT_GEOMETRY: EXACT chosen in the dialog survives a save and reopen into a new
     *  dialog (simulations run from the saved file), and LEGACY chosen back saves no line, as
     *  models did before the option existed. Skipped when the attached engine predates the key. */
    void xsectGeometryEditPersists()
    {
        auto layer = openLayer(fixture(QStringLiteral("typed_selection_fixture.inp")));
        QVERIFY(layer);
        if (layer->getOption("XSECT_GEOMETRY").isEmpty())
            QSKIP("The attached engine predates XSECT_GEOMETRY: the editor stays disabled and is "
                  "not written.");
        auto editor = [](QWidget *parent) -> QComboBox * {
            for (auto *w : parent->findChildren<QComboBox *>())
                if (w->property("optionKey").toString() == QLatin1String("XSECT_GEOMETRY"))
                    return w;
            return nullptr;
        };
        SimulationOptionsDialog dlg(layer->engine(), layer.get(), QStringLiteral("6.0.0"), nullptr,
                                    nullptr);
        auto *geometry = editor(&dlg);
        QVERIFY(geometry);
        geometry->setCurrentIndex(geometry->findData(QStringLiteral("EXACT")));
        QVERIFY(QMetaObject::invokeMethod(&dlg, "onApply", Qt::DirectConnection));
        QVERIFY(dlg.wroteAnyChanges());
        QCOMPARE(layer->getOption("XSECT_GEOMETRY"), QStringLiteral("EXACT"));

        const QString path = fixture(QStringLiteral("xsect_geometry_saved.inp"));
        QCOMPARE(swmm_model_write(layer->engine(), path.toUtf8().constData()), 0);
        auto restored = openLayer(path);
        QVERIFY(restored);
        QCOMPARE(restored->getOption("XSECT_GEOMETRY"), QStringLiteral("EXACT"));
        {
            SimulationOptionsDialog reopened(restored->engine(), restored.get(),
                                             QStringLiteral("6.0.0"), nullptr, nullptr);
            auto *reread = editor(&reopened);
            QVERIFY(reread);
            QCOMPARE(reread->currentData().toString(), QStringLiteral("EXACT"));
            reread->setCurrentIndex(reread->findData(QStringLiteral("LEGACY")));
            QVERIFY(QMetaObject::invokeMethod(&reopened, "onApply", Qt::DirectConnection));
        }
        roundTrip(path, QStringLiteral("xsect_geometry_saved"));
        const QString legacy = fixture(QStringLiteral("xsect_geometry_saved_legacy.inp"));
        QCOMPARE(swmm_model_write(restored->engine(), legacy.toUtf8().constData()), 0);
        QVERIFY2(!readAll(legacy).contains(QStringLiteral("XSECT_GEOMETRY")),
                 "a LEGACY model saved an XSECT_GEOMETRY line");
    }

    /** @brief FV_LTS_CROWN_TIER: the checkbox reads the engine default (YES), is enabled only under
     * FV routing with local time stepping on, writes NO through Apply, and NO survives a save and
     * reopen into a new dialog. Skipped when the attached engine predates the key. */
    void fvLtsCrownTierEditPersists()
    {
        const QString variant = fixture(QStringLiteral("fv_crown_tier_variant.inp"));
        QVERIFY(writeRoutingVariant(fixture(QStringLiteral("typed_selection_fixture.inp")), variant,
                                    QStringLiteral("FV")));
        auto layer = openLayer(variant);
        QVERIFY(layer);
        char value[64] = {};
        if (swmm_options_get(layer->engine(), "FV_LTS_CROWN_TIER", value, sizeof(value)) != 0)
            QSKIP("The attached engine predates FV_LTS_CROWN_TIER: the editor stays disabled and "
                  "is not written.");
        QCOMPARE(QString::fromLatin1(value), QStringLiteral("YES"));
        auto editor = [](QWidget *parent, const char *key) -> QWidget * {
            for (QWidget *w : parent->findChildren<QWidget *>())
                if (w->property("optionKey").toString() == QLatin1String(key))
                    return w;
            return nullptr;
        };
        SimulationOptionsDialog dlg(layer->engine(), layer.get(), QStringLiteral("6.0.0"), nullptr,
                                    nullptr);
        auto *crown = qobject_cast<QCheckBox *>(editor(&dlg, "FV_LTS_CROWN_TIER"));
        auto *lts = qobject_cast<QCheckBox *>(editor(&dlg, "FV_LTS"));
        auto *routing = qobject_cast<QComboBox *>(editor(&dlg, "FLOW_ROUTING"));
        QVERIFY(crown && lts && routing);
        QVERIFY(crown->property("engineSupported").toBool());
        QVERIFY(crown->isChecked());
        QVERIFY2(crown->isEnabled(), "not editable under FV routing with LTS on");
        lts->setChecked(false);
        QVERIFY2(!crown->isEnabled(), "editable with local time stepping off");
        lts->setChecked(true);
        routing->setCurrentIndex(routing->findData(QStringLiteral("DYNWAVE")));
        QVERIFY2(!crown->isEnabled(), "editable under DYNWAVE routing");
        routing->setCurrentIndex(routing->findData(QStringLiteral("FV")));
        QVERIFY(crown->isEnabled());

        crown->setChecked(false);
        QVERIFY(QMetaObject::invokeMethod(&dlg, "onApply", Qt::DirectConnection));
        QVERIFY(dlg.wroteAnyChanges());
        QCOMPARE(layer->getOption("FV_LTS_CROWN_TIER"), QStringLiteral("NO"));
        QCOMPARE(layer->getOption("FV_LTS"), QStringLiteral("YES"));

        const QString path = fixture(QStringLiteral("fv_crown_tier_saved.inp"));
        QCOMPARE(swmm_model_write(layer->engine(), path.toUtf8().constData()), 0);
        auto restored = openLayer(path);
        QVERIFY(restored);
        QCOMPARE(restored->getOption("FV_LTS_CROWN_TIER"), QStringLiteral("NO"));
        SimulationOptionsDialog reopened(restored->engine(), restored.get(),
                                         QStringLiteral("6.0.0"), nullptr, nullptr);
        auto *reread = qobject_cast<QCheckBox *>(editor(&reopened, "FV_LTS_CROWN_TIER"));
        QVERIFY(reread);
        QVERIFY(!reread->isChecked());
        roundTrip(path, QStringLiteral("fv_crown_tier_saved"));
    }

    /** @brief Require no-edit Apply identity on a retained FV variant of the typed-selection fixture.
     * Creates the routing-token variant before invoking the shared roundTrip gate. */
    void finiteVolume()
    {
        const QString variant = fixture(QStringLiteral("simopts_roundtrip_fv_variant.inp"));
        QVERIFY(writeRoutingVariant(fixture(QStringLiteral("typed_selection_fixture.inp")), variant,
                                    QStringLiteral("FV")));
        roundTrip(variant, QStringLiteral("simopts_roundtrip_fv"));
    }

    //! A real edit must still be detected — guards against the test passing
    //! because writeToEngine silently writes nothing.
    /** @brief Require a behind-dialog engine routing-step change to be counted when Apply restores the widget value.
     * Serves as a positive control against a write path that silently writes nothing. */
    void editIsDetected()
    {
        auto layer = openLayer(fixture(QStringLiteral("typed_selection_fixture.inp")));
        QVERIFY(layer);
        SimulationOptionsDialog dlg(layer->engine(), layer.get(), QStringLiteral("6.0.0"), nullptr,
                                    nullptr);
        // Flip a key on the engine behind the dialog's back, then Apply: the
        // dialog writes its (stale) widget value back and must count it.
        QCOMPARE(swmm_options_set(layer->engine(), "ROUTING_STEP", "17"), 0);
        QVERIFY(QMetaObject::invokeMethod(&dlg, "onApply", Qt::DirectConnection));
        QVERIFY(dlg.wroteAnyChanges());
    }

    /** @brief Register accepted edit, accepted no-op, canceled edit and duplicate-refusal/cancel child-dialog interactions. */
    void nestedWaterAgeEditorTracksOwningProject_data()
    {
        QTest::addColumn<QString>("action");
        QTest::addColumn<bool>("expectDirty");
        QTest::newRow("accept-edit") << QStringLiteral("edit") << true;
        QTest::newRow("accept-no-op") << QStringLiteral("no-op") << false;
        QTest::newRow("cancel-edit") << QStringLiteral("cancel") << false;
        QTest::newRow("refuse-duplicate-then-cancel") << QStringLiteral("duplicate") << false;
    }

    /** @brief Require the real nested water-age editor to dirty only its owning project exactly when an edit commits.
     * Copies two retained decks, opens separate projects and drives the modal child
     * through a zero-delay timer. Checks duplicate override refusal, cancel/no-op
     * preservation, accepted GW source age hours, zero overrides and isolation from
     * the other project. Rejecting the outer options dialog must preserve an already
     * committed child edit; disk bytes remain unchanged because no Save is performed. */
    void nestedWaterAgeEditorTracksOwningProject()
    {
        QFETCH(QString, action);
        QFETCH(bool, expectDirty);
        const QString output =
            qEnvironmentVariable("SWMMVIS_OPTIONS_CHILD_TEST_OUTPUT",
                                 QDir(dataDir()).filePath(QStringLiteral("options_child_output")));
        const QString caseDir = QDir(output).filePath(QString::fromLatin1(QTest::currentDataTag()));
        QVERIFY(QDir().mkpath(caseDir));
        const QString ownerPath = QDir(caseDir).filePath(QStringLiteral("owner.inp"));
        const QString otherPath = QDir(caseDir).filePath(QStringLiteral("other.inp"));
        for (const auto &path : {ownerPath, otherPath}) {
            if (QFile::exists(path))
                QVERIFY(QFile::remove(path));
            QVERIFY(QFile::copy(fixture(QStringLiteral("typed_selection_fixture.inp")), path));
        }
        const QString ownerFileBefore = readAll(ownerPath);
        QString error;
        auto owner = openProjectWindow(ownerPath, &error);
        QVERIFY2(owner, qPrintable(error));
        auto other = openProjectWindow(otherPath, &error);
        QVERIFY2(other, qPrintable(error));
        SWMM_Engine engine = owner->modelLayer()->engine();
        QVERIFY(engine && other->modelLayer()->engine() != engine);
        QCOMPARE(swmm_water_age_set_global_source(engine, SWMM_AGE_SRC_GW, 4.0), SWMM_OK);
        int overrideCount = -1;
        QCOMPARE(swmm_water_age_override_count(engine, &overrideCount), SWMM_OK);
        QCOMPARE(overrideCount, 0);
        double otherAgeBefore = 0.0;
        QCOMPARE(swmm_water_age_get_global_source(other->modelLayer()->engine(), SWMM_AGE_SRC_GW,
                                                  &otherAgeBefore),
                 SWMM_OK);
        owner->setHasChanges(false);
        other->setHasChanges(false);

        SimulationOptionsDialog outer(engine, owner->modelLayer(), QStringLiteral("6.0.0"),
                                      owner.get(), nullptr);
        auto *launch = outer.findChild<QPushButton *>(QStringLiteral("qt_editAgeSourcesBtn"));
        QVERIFY(launch && launch->isEnabled());
        QVERIFY(!owner->hasChanges());
        QVERIFY(!other->hasChanges());
        bool handledChild = false;
        bool invalidRefused = false;
        bool childWrote = false;
        int childResult = -1;
        QString interactionError;
        QTimer::singleShot(0, &outer, [&] {
            auto *child = qobject_cast<OpenSWMMVis::WaterAgeSourcesDialog *>(
                QApplication::activeModalWidget());
            if (!child) {
                interactionError =
                    QStringLiteral("Water Age Sources was not the active modal dialog");
                if (auto *modal = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                    modal->reject();
                return;
            }
            const auto dismissOnFailure = qScopeGuard([child] {
                if (child->isVisible())
                    child->reject();
            });
            auto *spin = child->findChild<QDoubleSpinBox *>(
                QStringLiteral("wa_globalSpin_%1").arg(SWMM_AGE_SRC_GW));
            auto *buttons = child->findChild<QDialogButtonBox *>();
            if (!spin || !buttons) {
                interactionError = QStringLiteral("Water Age Sources controls are missing");
                return;
            }
            if (action != QStringLiteral("no-op"))
                spin->setValue(8.0);
            if (action == QStringLiteral("duplicate")) {
                auto *add = child->findChild<QPushButton *>(QStringLiteral("wa_addBtn"));
                if (!add) {
                    interactionError = QStringLiteral("Override Add button is missing");
                    return;
                }
                add->click();
                add->click();
                buttons->button(QDialogButtonBox::Ok)->click();
                auto *validation = child->findChild<QLabel *>(QStringLiteral("wa_validationError"));
                invalidRefused = child->isVisible() && !child->wroteAnyChanges() &&
                                 child->lastWriteCount() == 0 && validation &&
                                 !validation->text().isEmpty();
                if (child->isVisible())
                    buttons->button(QDialogButtonBox::Cancel)->click();
            } else {
                buttons
                    ->button(action == QStringLiteral("cancel") ? QDialogButtonBox::Cancel
                                                                : QDialogButtonBox::Ok)
                    ->click();
            }
            childWrote = child->wroteAnyChanges();
            childResult = child->result();
            handledChild = true;
        });
        launch->click(); // Real Quality-page launch, including the child's modal event loop.
        QVERIFY2(interactionError.isEmpty(), qPrintable(interactionError));
        QVERIFY(handledChild);
        if (action == QStringLiteral("duplicate"))
            QVERIFY(invalidRefused);
        QCOMPARE(childWrote, expectDirty);
        QCOMPARE(childResult,
                 int(action == QStringLiteral("cancel") || action == QStringLiteral("duplicate")
                         ? QDialog::Rejected
                         : QDialog::Accepted));
        // This assertion precedes outer Apply/OK/Cancel: the child has already
        // committed, and the project must warn about those unsaved edits now.
        QCOMPARE(owner->hasChanges(), expectDirty);
        QVERIFY(!other->hasChanges());
        double age = 0.0;
        QCOMPARE(swmm_water_age_get_global_source(engine, SWMM_AGE_SRC_GW, &age), SWMM_OK);
        QCOMPARE(age, expectDirty ? 8.0 : 4.0);
        QCOMPARE(swmm_water_age_override_count(engine, &overrideCount), SWMM_OK);
        QCOMPARE(overrideCount, 0);

        outer.reject();
        QCOMPARE(owner->hasChanges(), expectDirty);
        QVERIFY(!other->hasChanges());
        QCOMPARE(swmm_water_age_get_global_source(engine, SWMM_AGE_SRC_GW, &age), SWMM_OK);
        QCOMPARE(age, expectDirty ? 8.0 : 4.0);
        QCOMPARE(
            swmm_water_age_get_global_source(other->modelLayer()->engine(), SWMM_AGE_SRC_GW, &age),
            SWMM_OK);
        QCOMPARE(age, otherAgeBefore);
        QCOMPARE(readAll(ownerPath), ownerFileBefore); // No Save is implied by either dialog.
    }
};

QTEST_MAIN(TestSimulationOptionsRoundTrip)
#include "test_simulationoptions_roundtrip.moc"
