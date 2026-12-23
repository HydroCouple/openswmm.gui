// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Caleb Buahin
#include "ui/dialogs/simoptions/twodpage.h"
#include "ui/dialogs/simoptions/datespage.h"
#include "ui/dialogs/simulationoptionsdialog.h"
#include "ui/dialogs/simoptions/simoptionscontext.h"
#include "ui/widgets/fractionaltimespan.h"
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <QComboBox>
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QGroupBox>
#include <QLineEdit>
#include <QSpinBox>
#include <QTest>
#include <QTabWidget>
#include <QTimeEdit>
#include <qcustomeditors.h>
#include <memory>

using namespace openswmmvis::ui;
namespace
{
QString outputDir()
{
    const auto path =
        QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
            .absoluteFilePath("../../verification/coriolis_smagorinsky_2026-10-24/gui-results");
    QDir().mkpath(path);
    return path;
}
struct Engine {
    SWMM_Engine e = swmm_engine_create();
    ~Engine()
    {
        if (e)
            swmm_engine_destroy(e);
    }
    int open(const QString &input = {})
    {
        const auto file =
            input.isEmpty()
                ? QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", ".")).filePath("mini_2d.inp")
                : input;
        const int code =
            swmm_engine_open(e, file.toUtf8().constData(),
                             QDir(outputDir()).filePath("model.rpt").toUtf8().constData(), nullptr,
                             file.endsWith(".gpkg") ? "org.hydrocouple.openswmm.plugins.geopackage"
                             : file.endsWith(".h5") ? "org.hydrocouple.openswmm.plugins.hdf5"
                                                    : nullptr);
        return code ? code : swmm_2d_prepare_for_edit(e);
    }
};
QString get(SWMM_Engine e, const char *key)
{
    char value[256]{};
    swmm_options_get_ext(e, key, value, sizeof value);
    return value;
}
template <class W> W *option(TwoDPage &page, const char *key)
{
    for (auto *w : page.findChildren<W *>())
        if (w->property("optionKey").toString().split(',').contains(key))
            return w;
    return nullptr;
}
}
class Test2DMomentumOptions : public QObject
{
    Q_OBJECT
private slots:
    void fractionalBenchmarkScheduleSurvivesOptionsAndSave()
    {
        Engine engine;
        QCOMPARE(engine.open(), 0);
        for (const char *key : {"REPORT_STEP", "WET_STEP", "DRY_STEP"})
            QCOMPARE(swmm_options_set(engine.e, key, "0.1"), 0);
        QCOMPARE(swmm_options_set(engine.e, "DRY_STEP", "0.123456"), 0);
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        DatesPage dates(context);
        dates.read();
        QCOMPARE(double(dates.reportStepSeconds()), .1);
        QCOMPARE(double(dates.wetStepSeconds()), .1);
        dates.tabs()->setCurrentIndex(DatesPage::TabSteps);
        dates.resize(760, 550);
        dates.show();
        QCoreApplication::processEvents();
        QVERIFY(dates.grab().save(QDir(outputDir()).filePath("fractional-clock.png")));
        TwoDPage page(context);
        page.setScheduleHooks({[&] { return dates.wetStepSeconds(); },
                               [&] { return dates.reportStepSeconds(); },
                               [&] { return dates.durationSeconds(); }});
        QObject::connect(&dates, &DatesPage::scheduleChanged, &page, &TwoDPage::scheduleChanged);
        page.read();
        auto *mirror = page.findChild<QCustomTimespanEdit *>("report2DStepEdit");
        QVERIFY(mirror);
        QCOMPARE(mirror->findChild<QTimeEdit *>()->time().msec(), 100);
        QCustomTimespanEdit *report = nullptr;
        for (auto *edit : dates.findChildren<QCustomTimespanEdit *>())
            if (edit->property("optionKey").toString().split(',').contains("REPORT_STEP"))
                report = edit;
        QVERIFY(report);
        auto *clock = report->findChild<QTimeEdit *>();
        QVERIFY(clock);
        QCOMPARE(clock->displayFormat(), "HH:mm:ss.zzz");
        clock->setTime(QTime(0, 0, 0, 200));
        QCOMPARE(double(dates.reportStepSeconds()), .2);
        QCOMPARE(mirror->findChild<QTimeEdit *>()->time().msec(), 200);
        page.findChild<QCheckBox *>("report2DStepSameBox")->setChecked(false);
        mirror->findChild<QTimeEdit *>()->setTime(QTime(0, 0, 0, 400));
        page.findChild<QCheckBox *>("infil2DStepSameBox")->setChecked(false);
        page.findChild<QCustomTimespanEdit *>("infil2DStepEdit")
            ->findChild<QTimeEdit *>()->setTime(QTime(0, 0, 0, 125));
        dates.write();
        page.write();
        const auto file = QDir(outputDir()).filePath("fractional-options.inp");
        QCOMPARE(swmm_model_write(engine.e, file.toUtf8().constData()), 0);
        Engine reopened;
        QCOMPARE(reopened.open(file), 0);
        char value[256]{};
        QCOMPARE(swmm_options_get(reopened.e, "REPORT_STEP", value, sizeof value), 0);
        QCOMPARE(QString::fromUtf8(value).toDouble(), .2);
        QCOMPARE(swmm_options_get(reopened.e, "WET_STEP", value, sizeof value), 0);
        QCOMPARE(QString::fromUtf8(value).toDouble(), .1);
        QCOMPARE(swmm_options_get(reopened.e, "DRY_STEP", value, sizeof value), 0);
        QCOMPARE(QString::fromUtf8(value).toDouble(), .123456);
        QCOMPARE(get(reopened.e, "REPORT_2D_STEP").toDouble(), .4);
        QCOMPARE(get(reopened.e, "INFIL_STEP").toDouble(), .125);
    }
    void fluxPrecisionRoundTrips()
    {
        Engine engine;
        QCOMPARE(engine.open(), 0);
        if (get(engine.e, "FLUX_PRECISION").isEmpty())
            QSKIP("the engine predates FLUX_PRECISION");
        QCOMPARE(swmm_options_set_ext(engine.e, "MOMENTUM_EQUATION", "FULL_SWE"), 0);
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        TwoDPage page(context);
        page.read();
        auto *combo = page.findChild<QComboBox *>("fluxPrecisionCombo");
        QVERIFY(combo);
        QCOMPARE(combo->currentData().toString(), "DOUBLE");
        auto *order = option<QSpinBox>(page, "RECONSTRUCTION_ORDER");
        QVERIFY(order);
        order->setValue(2);
        QVERIFY(!combo->isEnabled());
        order->setValue(1);
        QVERIFY(combo->isEnabled());
        combo->setCurrentIndex(combo->findData("SINGLE"));
        page.write();
        QCOMPARE(get(engine.e, "FLUX_PRECISION"), "SINGLE");
        const auto file = QDir(outputDir()).filePath("flux-precision.inp");
        QCOMPARE(swmm_model_write(engine.e, file.toUtf8().constData()), 0);
        Engine reopened;
        QCOMPARE(reopened.open(file), 0);
        SimOptionsContext again(reopened.e, nullptr, nullptr, {});
        TwoDPage second(again);
        second.read();
        QCOMPARE(second.findChild<QComboBox *>("fluxPrecisionCombo")->currentData().toString(),
                 "SINGLE");
    }
    void defaultsAndCancel()
    {
        Engine engine;
        QCOMPARE(engine.open(), 0);
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        {
            TwoDPage page(context);
            page.read();
            QCOMPARE(page.findChild<QComboBox *>("coriolisCombo")->currentData().toString(), "OFF");
            QCOMPARE(page.findChild<QComboBox *>("turbulenceModelCombo")->currentData().toString(),
                     "NONE");
            page.findChild<QComboBox *>("turbulenceModelCombo")->setCurrentIndex(1);
        }
        QCOMPARE(get(engine.e, "TURBULENCE_MODEL"), "NONE");
        QCOMPARE(get(engine.e, "CORIOLIS_LATITUDE"), "UNSET");
        QCOMPARE(get(engine.e, "EDDY_VISCOSITY_BACKGROUND").toDouble(), 0.0);
        {
            // A no-edit write leaves the background key exactly as the engine had it.
            TwoDPage page(context);
            page.read();
            QVERIFY(page.findChild<QLineEdit *>("eddyViscosityBackgroundEdit")
                        ->property("engineSupported").toBool());
            page.write();
        }
        QCOMPARE(get(engine.e, "EDDY_VISCOSITY_BACKGROUND"), "0");
    }
    void editsSaveAndReopen()
    {
        Engine engine;
        QCOMPARE(engine.open(), 0);
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        TwoDPage page(context);
        page.read();
        auto *momentum = option<QComboBox>(page, "MOMENTUM_EQUATION");
        QVERIFY(momentum);
        momentum->setCurrentIndex(momentum->findData("FULL_SWE"));
        auto *tiers = option<QSpinBox>(page, "LTS_TIERS");
        QVERIFY(tiers);
        tiers->setValue(1);
        auto *order = option<QSpinBox>(page, "RECONSTRUCTION_ORDER");
        QVERIFY(order);
        order->setValue(2);
        page.findChild<QComboBox *>("coriolisCombo")->setCurrentIndex(1);
        page.findChild<QLineEdit *>("coriolisLatitudeEdit")->setText("-41.123456789");
        page.findChild<QComboBox *>("turbulenceModelCombo")->setCurrentIndex(1);
        page.findChild<QLineEdit *>("smagorinskyCsEdit")->setText("0.123456789");
        auto *background = page.findChild<QLineEdit *>("eddyViscosityBackgroundEdit");
        QVERIFY(background);
        QVERIFY(!background->parentWidget()->isHidden());
        background->setText("0.00123456789");
        QString warning;
        QVERIFY2(page.validate(&warning), qPrintable(warning));
        page.resize(900, 1500);
        page.show();
        QTest::qWait(30);
        page.grab().save(QDir(outputDir()).filePath("momentum-options.png"));
        page.write();
        QCOMPARE(get(engine.e, "CORIOLIS"), "LATITUDE");
        QCOMPARE(get(engine.e, "TURBULENCE_MODEL"), "SMAGORINSKY");
        QCOMPARE(get(engine.e, "SMAGORINSKY_CS").toDouble(), .123456789);
        QCOMPARE(get(engine.e, "EDDY_VISCOSITY_BACKGROUND").toDouble(), .00123456789);
        QCOMPARE(swmm_2d_set_edge_wall_drag(engine.e, 0, 0, .0123456789), 0);
        QCOMPARE(swmm_2d_set_edge_bc_group(engine.e,0,0,"THROAT"),0);
        QCOMPARE(swmm_2d_set_edge_bc_group(engine.e,1,0,"OTHER_WALLS"),0);
        QCOMPARE(swmm_2d_set_edge_wall_drag(engine.e, 0, 1, .01), SWMM_ERR_BADPARAM); // interior
        QCOMPARE(swmm_2d_set_edge_wall_drag(engine.e, 0, 0, -.01), SWMM_ERR_BADPARAM);
        const auto path = QDir(outputDir()).filePath("roundtrip.inp");
        QCOMPARE(swmm_model_write(engine.e, path.toUtf8().constData()), 0);
        QFile written(path); QVERIFY(written.open(QIODevice::ReadOnly));
        const auto authored=written.readAll(); QVERIFY(authored.contains("THROAT"));
        QVERIFY(authored.contains("OTHER_WALLS"));
        Engine reopened;
        QCOMPARE(reopened.open(path), 0);
        double cw=0;
        QCOMPARE(swmm_2d_get_edge_wall_drag(reopened.e,0,0,&cw),0);
        QCOMPARE(cw,.0123456789);
        QCOMPARE(get(reopened.e, "CORIOLIS_LATITUDE").toDouble(), -41.123456789);
        QCOMPARE(get(reopened.e, "TURBULENCE_MODEL"), "SMAGORINSKY");
        QCOMPARE(get(reopened.e, "SMAGORINSKY_CS").toDouble(), .123456789);
        QCOMPARE(get(reopened.e, "EDDY_VISCOSITY_BACKGROUND").toDouble(), .00123456789);
        QCOMPARE(get(reopened.e, "RECONSTRUCTION_ORDER"), "2");
        const auto gpkg = QDir(outputDir()).filePath("roundtrip.gpkg");
        QFile::remove(gpkg);
        QCOMPARE(swmm_model_write_with_plugin(engine.e, gpkg.toUtf8().constData(),
                                              "org.hydrocouple.openswmm.plugins.geopackage"),
                 0);
        Engine spatial;
        QCOMPARE(spatial.open(gpkg), 0);
        QCOMPARE(swmm_2d_get_edge_wall_drag(spatial.e,0,0,&cw),0);
        QCOMPARE(cw,.0123456789);
        const auto again=QDir(outputDir()).filePath("gpkg-wall.inp");
        QCOMPARE(swmm_model_write(spatial.e,again.toUtf8().constData()),0);
        QFile saved(again); QVERIFY(saved.open(QIODevice::ReadOnly));
        const auto gpkgText=saved.readAll(); QVERIFY(gpkgText.contains("THROAT"));
        QVERIFY(gpkgText.contains("OTHER_WALLS"));
        QCOMPARE(get(spatial.e, "CORIOLIS_LATITUDE").toDouble(), -41.123456789);
        QCOMPARE(get(spatial.e, "TURBULENCE_MODEL"), "SMAGORINSKY");
        QCOMPARE(get(spatial.e, "SMAGORINSKY_CS").toDouble(), .123456789);
        QCOMPARE(get(spatial.e, "EDDY_VISCOSITY_BACKGROUND").toDouble(), .00123456789);
        QCOMPARE(get(spatial.e, "RECONSTRUCTION_ORDER"), "2");
    }
    /** @brief COUPLING_BLOWOUT_DURATION reads 24:00:00, an untouched write keeps it, an edit
     *  lands as HH:MM:SS, and the option and a node's BLOWOUT_DURATION survive a save and
     *  reopen as .inp and as .gpkg. */
    void couplingBlowoutDurationSavesAndReopens()
    {
        const QDir out(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                           .absoluteFilePath("output_blowout_duration"));
        QVERIFY(QDir().mkpath(out.path()));
        Engine engine;
        QCOMPARE(engine.open(), 0);
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        TwoDPage page(context);
        page.read();
        auto *edit = page.findChild<QCustomTimespanEdit *>("couplingBlowoutEdit");
        QVERIFY(edit);
        QCOMPARE(option<QCustomTimespanEdit>(page, "COUPLING_BLOWOUT_DURATION"), edit);
        QVERIFY(edit->isEnabled());
        QCOMPARE(fractionalTimespanSeconds(edit), 86400.0);
        page.write();
        QCOMPARE(get(engine.e, "COUPLING_BLOWOUT_DURATION"), "24:00:00");
        setFractionalTimespanSeconds(edit, 6 * 3600.0);
        page.write();
        QCOMPARE(get(engine.e, "COUPLING_BLOWOUT_DURATION"), "06:00:00");

        const int j1 = swmm_node_index(engine.e, "J1");
        QVERIFY(j1 >= 0);
        QCOMPARE(swmm_node_set_2d_coupling_param(engine.e, j1, "BLOWOUT_DURATION", "12:00:00"), 0);
        auto check = [&](SWMM_Engine e) {
            QCOMPARE(get(e, "COUPLING_BLOWOUT_DURATION"), "06:00:00");
            char value[64]{};
            QCOMPARE(swmm_node_get_2d_coupling_param(e, swmm_node_index(e, "J1"),
                                                     "BLOWOUT_DURATION", value, sizeof value),
                     0);
            QCOMPARE(QString::fromUtf8(value), "12:00:00");
        };
        const auto inp = out.filePath("blowout_roundtrip.inp");
        QCOMPARE(swmm_model_write(engine.e, inp.toUtf8().constData()), 0);
        Engine reopened;
        QCOMPARE(reopened.open(inp), 0);
        check(reopened.e);
        const auto gpkg = out.filePath("blowout_roundtrip.gpkg");
        QFile::remove(gpkg);
        QCOMPARE(swmm_model_write_with_plugin(engine.e, gpkg.toUtf8().constData(),
                                              "org.hydrocouple.openswmm.plugins.geopackage"),
                 0);
        Engine spatial;
        QCOMPARE(spatial.open(gpkg), 0);
        check(spatial.e);
        SimOptionsContext spatialContext(spatial.e, nullptr, nullptr, {});
        TwoDPage spatialPage(spatialContext);
        spatialPage.read();
        QCOMPARE(fractionalTimespanSeconds(
                     spatialPage.findChild<QCustomTimespanEdit *>("couplingBlowoutEdit")),
                 6 * 3600.0);
    }
    /** @brief LAZY_SOURCE_LANDING and INFIL_MEMORY read the engine defaults, write an edit
     *  and survive a save and reopen; both editors stay disabled on an engine without the keys. */
    void lazyLandingAndInfilMemorySaveAndReopen()
    {
        Engine engine;
        QCOMPARE(engine.open(), 0);
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        TwoDPage page(context);
        page.read();
        auto *landing = option<QComboBox>(page, "LAZY_SOURCE_LANDING");
        auto *memory = option<QComboBox>(page, "INFIL_MEMORY");
        QVERIFY(landing && memory);
        QCOMPARE(landing->isEnabled(), landing->property("engineSupported").toBool());
        QCOMPARE(memory->isEnabled(), memory->property("engineSupported").toBool());
        if (!landing->property("engineSupported").toBool())
            QSKIP("The linked engine predates LAZY_SOURCE_LANDING and INFIL_MEMORY.");
        QCOMPARE(landing->currentData().toString(), "STEP");
        QCOMPARE(memory->currentData().toString(), "APPLIED");
        landing->setCurrentIndex(landing->findData("REBUILD"));
        memory->setCurrentIndex(memory->findData("OFFER"));
        page.write();
        QCOMPARE(get(engine.e, "LAZY_SOURCE_LANDING"), "REBUILD");
        QCOMPARE(get(engine.e, "INFIL_MEMORY"), "OFFER");
        const auto path = QDir(outputDir()).filePath("lazy-landing-infil-memory.inp");
        QCOMPARE(swmm_model_write(engine.e, path.toUtf8().constData()), 0);
        QFile written(path);
        QVERIFY(written.open(QIODevice::ReadOnly));
        const auto text = written.readAll();
        QVERIFY(text.contains("LAZY_SOURCE_LANDING"));
        QVERIFY(text.contains("INFIL_MEMORY"));
        Engine reopened;
        QCOMPARE(reopened.open(path), 0);
        QCOMPARE(get(reopened.e, "LAZY_SOURCE_LANDING"), "REBUILD");
        QCOMPARE(get(reopened.e, "INFIL_MEMORY"), "OFFER");
    }
    /** @brief A first-order save writes no ORDER2_TIME_SCHEME line; HANCOCK, set on the 2D page,
     *  survives a save and reopen as .inp, .gpkg and an .h5 model container, and the page
     *  reads it back each time. Skips on an engine without the key. */
    void order2TimeSchemeSavesAndReopens()
    {
        Engine engine;
        QCOMPARE(engine.open(), 0);
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        TwoDPage page(context);
        page.read();
        auto *scheme = option<QComboBox>(page, "ORDER2_TIME_SCHEME");
        QVERIFY(scheme);
        if (!scheme->property("engineSupported").toBool())
            QSKIP("The linked engine predates ORDER2_TIME_SCHEME.");
        const QDir out(outputDir());
        const auto rk2 = out.filePath("order2-scheme-rk2.inp");
        QCOMPARE(swmm_model_write(engine.e, rk2.toUtf8().constData()), 0);
        QFile rk2File(rk2);
        QVERIFY(rk2File.open(QIODevice::ReadOnly));
        QVERIFY(!rk2File.readAll().contains("ORDER2_TIME_SCHEME"));

        auto *momentum = option<QComboBox>(page, "MOMENTUM_EQUATION");
        auto *tiers = option<QSpinBox>(page, "LTS_TIERS");
        auto *order = option<QSpinBox>(page, "RECONSTRUCTION_ORDER");
        QVERIFY(momentum && tiers && order);
        momentum->setCurrentIndex(momentum->findData("FULL_SWE"));
        tiers->setValue(1);
        order->setValue(2);
        QVERIFY(scheme->isEnabled());
        scheme->setCurrentIndex(scheme->findData("HANCOCK"));
        page.write();
        QCOMPARE(get(engine.e, "ORDER2_TIME_SCHEME"), "HANCOCK");

        const auto inp = out.filePath("order2-scheme-hancock.inp");
        QCOMPARE(swmm_model_write(engine.e, inp.toUtf8().constData()), 0);
        QFile inpFile(inp);
        QVERIFY(inpFile.open(QIODevice::ReadOnly));
        QVERIFY(inpFile.readAll().contains("ORDER2_TIME_SCHEME"));
        const QList<QPair<QString, const char *>> saves = {
            {inp, nullptr},
            {out.filePath("order2-scheme-hancock.gpkg"),
             "org.hydrocouple.openswmm.plugins.geopackage"},
            {out.filePath("order2-scheme-hancock.h5"), "org.hydrocouple.openswmm.plugins.hdf5"}};
        for (const auto &[path, plugin] : saves) {
            if (plugin) {
                QFile::remove(path);
                QCOMPARE(swmm_model_write_with_plugin(engine.e, path.toUtf8().constData(), plugin),
                         0);
            }
            Engine reopened;
            QCOMPARE(reopened.open(path), 0);
            QCOMPARE(get(reopened.e, "ORDER2_TIME_SCHEME"), "HANCOCK");
            SimOptionsContext reopenedContext(reopened.e, nullptr, nullptr, {});
            TwoDPage reopenedPage(reopenedContext);
            reopenedPage.read();
            auto *reread = option<QComboBox>(reopenedPage, "ORDER2_TIME_SCHEME");
            QVERIFY2(reread, qPrintable(path));
            QCOMPARE(reread->currentData().toString(), "HANCOCK");
            QVERIFY2(reread->isEnabled(), qPrintable(path));
        }
    }
    void mixingLengthSaveAndReopen()
    {
        Engine engine;
        QCOMPARE(engine.open(), 0);
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        TwoDPage page(context);
        page.read();
        auto *momentum = option<QComboBox>(page, "MOMENTUM_EQUATION");
        momentum->setCurrentIndex(momentum->findData("FULL_SWE"));
        option<QSpinBox>(page, "LTS_TIERS")->setValue(1);
        auto *model = page.findChild<QComboBox *>("turbulenceModelCombo");
        model->setCurrentIndex(model->findData("MIXING_LENGTH"));
        QCOMPARE(model->currentData().toString(), "MIXING_LENGTH");
        // The cell-filter coefficient belongs to Smagorinsky; the depth coefficient to mixing length.
        QVERIFY(page.findChild<QLineEdit *>("smagorinskyCsEdit")->parentWidget()->isHidden());
        auto *coefficient = page.findChild<QLineEdit *>("mixingLengthCoefficientEdit");
        QVERIFY(coefficient);
        QVERIFY(!coefficient->parentWidget()->isHidden());
        QCOMPARE(coefficient->text().toDouble(), .5);
        auto *background = page.findChild<QLineEdit *>("eddyViscosityBackgroundEdit");
        QVERIFY(!background->parentWidget()->isHidden());
        coefficient->setText("0.41234567");
        background->setText("0.0005");
        QString warning;
        QVERIFY2(page.validate(&warning), qPrintable(warning));
        coefficient->setText("-1");
        QVERIFY(!page.validate(&warning));
        coefficient->setText("0.41234567");
        page.write();
        QCOMPARE(get(engine.e, "TURBULENCE_MODEL"), "MIXING_LENGTH");
        QCOMPARE(get(engine.e, "MIXING_LENGTH_COEFFICIENT").toDouble(), .41234567);
        QCOMPARE(get(engine.e, "EDDY_VISCOSITY_BACKGROUND").toDouble(), .0005);
        const auto path = QDir(outputDir()).filePath("mixing-length.inp");
        QCOMPARE(swmm_model_write(engine.e, path.toUtf8().constData()), 0);
        Engine reopened;
        QCOMPARE(reopened.open(path), 0);
        QCOMPARE(get(reopened.e, "TURBULENCE_MODEL"), "MIXING_LENGTH");
        QCOMPARE(get(reopened.e, "MIXING_LENGTH_COEFFICIENT").toDouble(), .41234567);
        const auto gpkg = QDir(outputDir()).filePath("mixing-length.gpkg");
        QFile::remove(gpkg);
        QCOMPARE(swmm_model_write_with_plugin(engine.e, gpkg.toUtf8().constData(),
                                              "org.hydrocouple.openswmm.plugins.geopackage"),
                 0);
        Engine spatial;
        QCOMPARE(spatial.open(gpkg), 0);
        QCOMPARE(get(spatial.e, "TURBULENCE_MODEL"), "MIXING_LENGTH");
        QCOMPARE(get(spatial.e, "MIXING_LENGTH_COEFFICIENT").toDouble(), .41234567);
        SimOptionsContext again(reopened.e, nullptr, nullptr, {});
        TwoDPage reread(again);
        reread.read();
        QCOMPARE(reread.findChild<QComboBox *>("turbulenceModelCombo")->currentData().toString(), "MIXING_LENGTH");
        QCOMPARE(reread.findChild<QLineEdit *>("mixingLengthCoefficientEdit")->text().toDouble(), .41234567);
    }
    // [2D_OPTIONS] DISPERSION on the Transport tab: an unedited page writes nothing, an edit
    // survives both file formats, and the [OPTIONS] key of the same name (conduits) is not touched.
    void dispersionSaveAndReopen()
    {
        Engine engine;
        QCOMPARE(engine.open(), 0);
        QCOMPARE(swmm_options_set(engine.e, "DISPERSION", "RWPT"), 0);
        const auto conduit = [](SWMM_Engine e) {
            char value[256]{};
            swmm_options_get(e, "DISPERSION", value, sizeof value);
            return QString(value);
        };
        QCOMPARE(conduit(engine.e), "RWPT");
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        TwoDPage page(context);
        page.read();
        auto *edit = page.findChild<QLineEdit *>("dispersion2DEdit");
        QVERIFY(edit);
        QVERIFY(edit->isEnabled());
        QCOMPARE(edit->text().toDouble(), 0.);
        QVERIFY(page.tabs()->widget(TwoDPage::TabTransport)->isAncestorOf(edit));
        page.write();
        QCOMPARE(get(engine.e, "DISPERSION").toDouble(), 0.);

        QString warning;
        for (const char *bad : {"-0.001", "nan", "inf", "abc"}) {
            edit->setText(bad);
            QVERIFY2(!page.validate(&warning), bad);
        }
        edit->setText("");
        QVERIFY2(page.validate(&warning), qPrintable(warning));
        edit->setText("0.0137");
        QVERIFY2(page.validate(&warning), qPrintable(warning));
        page.write();
        QCOMPARE(get(engine.e, "DISPERSION").toDouble(), .0137);
        QCOMPARE(conduit(engine.e), "RWPT");
        page.tabs()->setCurrentIndex(TwoDPage::TabTransport);
        page.resize(760, 550);
        page.show();
        QCoreApplication::processEvents();
        QVERIFY(page.grab().save(QDir(outputDir()).filePath("transport-tab.png")));

        const auto path = QDir(outputDir()).filePath("dispersion.inp");
        QCOMPARE(swmm_model_write(engine.e, path.toUtf8().constData()), 0);
        const auto gpkg = QDir(outputDir()).filePath("dispersion.gpkg");
        QFile::remove(gpkg);
        QCOMPARE(swmm_model_write_with_plugin(engine.e, gpkg.toUtf8().constData(),
                                              "org.hydrocouple.openswmm.plugins.geopackage"),
                 0);
        for (const auto &file : {path, gpkg}) {
            Engine reopened;
            QCOMPARE(reopened.open(file), 0);
            QCOMPARE(get(reopened.e, "DISPERSION").toDouble(), .0137);
            QCOMPARE(conduit(reopened.e), "RWPT");
            SimOptionsContext again(reopened.e, nullptr, nullptr, {});
            TwoDPage reread(again);
            reread.read();
            auto *field = reread.findChild<QLineEdit *>("dispersion2DEdit");
            QCOMPARE(field->text().toDouble(), .0137);
            // Clearing the field turns dispersion off.
            field->setText("");
            reread.write();
            QCOMPARE(get(reopened.e, "DISPERSION").toDouble(), 0.);
        }
        SimOptionsContext missing(nullptr, nullptr, nullptr, {});
        TwoDPage old(missing);
        old.read();
        QVERIFY(!old.findChild<QLineEdit *>("dispersion2DEdit")->isEnabled());
    }
    void invalidDraftsAndMissingCapability()
    {
        Engine engine;
        QCOMPARE(engine.open(), 0);
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        TwoDPage page(context);
        page.read();
        page.findChild<QComboBox *>("coriolisCombo")->setCurrentIndex(1);
        QString warning;
        QVERIFY(!page.validate(&warning));
        auto *momentum = option<QComboBox>(page, "MOMENTUM_EQUATION");
        QVERIFY(momentum);
        momentum->setCurrentIndex(momentum->findData("FULL_SWE"));
        option<QSpinBox>(page, "LTS_TIERS")->setValue(1);
        QVERIFY(!page.validate(&warning));
        page.findChild<QLineEdit *>("coriolisLatitudeEdit")->setText("91");
        QVERIFY(!page.validate(&warning));
        page.findChild<QLineEdit *>("coriolisLatitudeEdit")->setText("0");
        QVERIFY2(page.validate(&warning), qPrintable(warning));
        auto *background = page.findChild<QLineEdit *>("eddyViscosityBackgroundEdit");
        for (const char *bad : {"-0.001", "nan", "inf", "abc"}) {
            background->setText(bad);
            QVERIFY2(!page.validate(&warning), bad);
        }
        background->setText("");
        QVERIFY2(page.validate(&warning), qPrintable(warning));
        // Hidden when no closure is selected, like the coefficient row.
        page.findChild<QComboBox *>("turbulenceModelCombo")->setCurrentIndex(0);
        QVERIFY(background->parentWidget()->isHidden());
        SimOptionsContext missing(nullptr, nullptr, nullptr, {});
        TwoDPage old(missing);
        old.read();
        QVERIFY(!old.findChild<QGroupBox *>("momentumPhysicsGroup")->isEnabled());
    }
};
QTEST_MAIN(Test2DMomentumOptions)
#include "test_2d_momentum_options.moc"
