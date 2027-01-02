// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Caleb Buahin
#include "ui/dialogs/simoptions/twodpage.h"
#include "ui/dialogs/simoptions/datespage.h"
#include "ui/dialogs/simulationoptionsdialog.h"
#include "ui/dialogs/simoptions/simoptionscontext.h"
#include "ui/widgets/fractionaltimespan.h"
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_model.h>
#include "ui/theme/thememanager.h"
#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_tables.h>
#include <QComboBox>
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QSpinBox>
#include <QTest>
#include <QTabWidget>
#include <QTimeEdit>
#include <qcustomeditors.h>
#include <algorithm>
#include <cmath>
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
/** Folder of the Wind tab's decks and captures: tests/gui/data/wind_tab_out. */
QDir windDir()
{
    const QDir dir(
        QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", ".")).filePath("wind_tab_out"));
    QDir().mkpath(dir.path());
    return dir;
}
/** Open mini_2d with a wind speed and a direction series added. */
bool openWind(Engine &engine)
{
    QFile source(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", ".")).filePath("mini_2d.inp"));
    QFile deck(windDir().filePath("mini_2d_wind.inp"));
    return source.open(QIODevice::ReadOnly) &&
           deck.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           deck.write(source.readAll() + "\n[TIMESERIES]\n"
                                         "WSPD 01/01/2026 00:00 10\nWSPD 01/01/2026 06:00 53.7\n"
                                         "WSPD 01/01/2026 12:00 20\n"
                                         "WDIR 01/01/2026 00:00 350\nWDIR 01/01/2026 12:00 140\n") >
               0 &&
           (deck.close(), engine.open(deck.fileName())) == 0;
}
/** The Wind tab's editors by object name. */
struct WindTab {
    explicit WindTab(TwoDPage &page)
        : box(page.findChild<QCheckBox *>("windStressBox")),
          from(page.findChild<QComboBox *>("windSourceCombo")),
          speed(page.findChild<QComboBox *>("windSpeedCombo")),
          direction(page.findChild<QComboBox *>("windDirectionCombo")),
          units(page.findChild<QComboBox *>("windUnitsCombo")),
          law(page.findChild<QComboBox *>("windDragCombo")), source(from->parentWidget()),
          drag(page.findChild<QGroupBox *>("windDragGroup")),
          cdMax(page.findChild<QLineEdit *>("windCdMaxEdit")),
          cd(page.findChild<QLineEdit *>("windCdEdit")),
          water(page.findChild<QLineEdit *>("windWaterDensityEdit")),
          air(page.findChild<QLineEdit *>("windAirDensityEdit")),
          minDepth(page.findChild<QDoubleSpinBox *>("windMinDepthSpin")),
          diffusive(page.findChild<QLabel *>("windDiffusiveLabel")),
          missing(page.findChild<QLabel *>("windMissingLabel")),
          peak(page.findChild<QLabel *>("windPeakLabel")),
          program(page.findChild<QLabel *>("windProgramLabel")),
          cpu(page.findChild<QLabel *>("windCpuLabel"))
    {
    }
    static void choose(QComboBox *combo, const char *data)
    {
        QVERIFY2(combo->findData(data) >= 0, data);
        combo->setCurrentIndex(combo->findData(data));
    }
    QCheckBox *box;
    QComboBox *from, *speed, *direction, *units, *law;
    QWidget *source;
    QGroupBox *drag;
    QLineEdit *cdMax, *cd, *water, *air;
    QDoubleSpinBox *minDepth;
    QLabel *diffusive, *missing, *peak, *program, *cpu;
};
bool windShot(TwoDPage &page, const char *name)
{
    page.tabs()->setCurrentIndex(TwoDPage::TabWind);
    page.resize(800, 560);
    page.show();
    QCoreApplication::processEvents();
    return page.grab().save(windDir().filePath(QString("%1.png").arg(name)));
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
    void windTabShowsWhatEachChoiceNeeds()
    {
        Engine engine;
        QVERIFY(openWind(engine));
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        TwoDPage page(context);
        page.read();
        if (get(engine.e, "WIND_STRESS").isEmpty()) {
            QVERIFY(!page.tabs()->isTabVisible(TwoDPage::TabWind));
            QSKIP("The linked engine predates WIND_STRESS.");
        }
        QVERIFY(page.tabs()->isTabVisible(TwoDPage::TabWind));
        const WindTab tab(page);
        // Off by default, with the engine's defaults shown.
        QVERIFY(!tab.box->isChecked());
        QVERIFY(!tab.source->isEnabled() && !tab.drag->isEnabled());
        QVERIFY(tab.cpu->isHidden() && tab.missing->isHidden() && tab.diffusive->isHidden());
        QCOMPARE(tab.cdMax->text().toDouble(), 0.0025);
        QCOMPARE(tab.minDepth->value(), 0.1);
        QCOMPARE(tab.water->text().toDouble(), 1025.);
        QCOMPARE(tab.air->text().toDouble(), 1.225);
        QVERIFY(windShot(page, "1_off"));

        // On without series: say what is missing, refuse Apply.
        tab.box->setChecked(true);
        QVERIFY(tab.source->isEnabled() && !tab.missing->isHidden() && !tab.cpu->isHidden());
        QString warning;
        QVERIFY(!page.validate(&warning));
        QVERIFY2(warning.contains("Choose a wind speed series"), qPrintable(warning));
        QVERIFY(windShot(page, "2_series_not_chosen"));
        tab.choose(tab.speed, "WSPD");
        QVERIFY(!tab.missing->isHidden()); // the direction is still missing
        tab.choose(tab.direction, "WDIR");
        QVERIFY(tab.missing->isHidden());
        warning.clear();
        QVERIFY(page.validate(&warning));
        QCOMPARE(warning, QString());

        // Peak 53.7 at 06:00, halfway from 350 to 140: the short way round, through north, is 65.
        tab.choose(tab.units, "KNOTS");
        QCOMPARE(tab.peak->text(), QString("27.6 m/s from 65° (ENE), pushing water WSW. "
                                           "Coefficient 0.00250, stress 2.34 N/m²."));
        QVERIFY(windShot(page, "3_series"));
        tab.choose(tab.units, "MPH");
        QVERIFY2(tab.peak->text().startsWith("24.0 m/s"), qPrintable(tab.peak->text()));
        // Below the cap Wu's law follows the speed: 0.8 + 0.065 x 24.006 = 2.360.
        QVERIFY2(tab.peak->text().contains("0.00236"), qPrintable(tab.peak->text()));

        // Constant drag swaps the coefficient field and the stress follows it.
        tab.choose(tab.law, "CONSTANT");
        QVERIFY(tab.cdMax->parentWidget()->isHidden() && !tab.cd->parentWidget()->isHidden());
        QVERIFY2(tab.peak->text().contains("0.00130"), qPrintable(tab.peak->text()));
        QVERIFY(windShot(page, "4_constant"));

        // A program sets the wind: no series fields, and nothing is missing.
        tab.choose(tab.from, "PROGRAM");
        QVERIFY(tab.speed->parentWidget()->isHidden() && tab.peak->parentWidget()->isHidden());
        QVERIFY(!tab.program->isHidden());
        QVERIFY(page.validate(&warning));
        QVERIFY(windShot(page, "5_program"));

        // Diffusive wave takes no wind: warned, not refused.
        tab.choose(option<QComboBox>(page, "MOMENTUM_EQUATION"), "DIFFUSIVE_WAVE");
        QVERIFY(!tab.diffusive->isHidden());
        warning.clear();
        QVERIFY(page.validate(&warning));
        QVERIFY2(warning.contains("diffusive-wave"), qPrintable(warning));
        QVERIFY(windShot(page, "6_diffusive"));
        tab.box->setChecked(false);
        QVERIFY(tab.diffusive->isHidden());

        for (auto *edit : {tab.cdMax, tab.cd, tab.water, tab.air}) {
            const QString good = edit->text();
            for (const char *bad : {"-1", "nan", "inf", "abc", ""}) {
                edit->setText(bad);
                QVERIFY2(!page.validate(&warning), bad);
            }
            edit->setText(good);
        }
        tab.water->setText("0");
        QVERIFY(!page.validate(&warning));
    }

    void windSavesAndReopens()
    {
        Engine engine;
        QVERIFY(openWind(engine));
        if (get(engine.e, "WIND_STRESS").isEmpty())
            QSKIP("The linked engine predates WIND_STRESS.");
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        TwoDPage page(context);
        page.read();
        QCOMPARE(page.write(), 0); // an unedited Apply writes nothing
        const WindTab tab(page);
        tab.box->setChecked(true);
        tab.choose(tab.speed, "WSPD");
        tab.choose(tab.direction, "WDIR");
        tab.choose(tab.units, "KNOTS");
        tab.choose(tab.law, "CONSTANT");
        tab.cd->setText("0.0015");
        tab.cdMax->setText("0.003");
        tab.minDepth->setValue(0.25);
        tab.water->setText("1000");
        tab.air->setText("1.2");
        page.write();
        const QList<QPair<const char *, QString>> expected{{"WIND_STRESS", "YES"},
                                                           {"WIND_SPEED_SERIES", "WSPD"},
                                                           {"WIND_DIRECTION_SERIES", "WDIR"},
                                                           {"WIND_SPEED_UNITS", "KNOTS"},
                                                           {"WIND_DRAG", "CONSTANT"},
                                                           {"WIND_CD", "0.0015"},
                                                           {"WIND_CD_MAX", "0.003"},
                                                           {"WIND_MIN_DEPTH", "0.25"},
                                                           {"WIND_WATER_DENSITY", "1000"},
                                                           {"WIND_AIR_DENSITY", "1.2"}};
        for (const auto &[key, value] : expected)
            QCOMPARE(get(engine.e, key), value);

        const auto path = windDir().filePath("wind.inp"), gpkg = windDir().filePath("wind.gpkg");
        QCOMPARE(swmm_model_write(engine.e, path.toUtf8().constData()), 0);
        QFile::remove(gpkg);
        QCOMPARE(swmm_model_write_with_plugin(engine.e, gpkg.toUtf8().constData(),
                                              "org.hydrocouple.openswmm.plugins.geopackage"),
                 0);
        for (const auto &file : {path, gpkg}) {
            Engine reopened;
            QCOMPARE(reopened.open(file), 0);
            SimOptionsContext again(reopened.e, nullptr, nullptr, {});
            TwoDPage reread(again);
            reread.read();
            const WindTab saved(reread);
            QVERIFY(saved.box->isChecked());
            QCOMPARE(saved.from->currentData().toString(), QString("SERIES"));
            QCOMPARE(saved.speed->currentText(), QString("WSPD"));
            QCOMPARE(saved.direction->currentText(), QString("WDIR"));
            QCOMPARE(saved.cd->text(), QString("0.0015"));
            QCOMPARE(reread.write(), 0);
            for (const auto &[key, value] : expected)
                QCOMPARE(get(reopened.e, key), value);
            // Handing the wind to a program clears both names, and reads back as that choice.
            saved.choose(saved.from, "PROGRAM");
            reread.write();
            QCOMPARE(get(reopened.e, "WIND_STRESS"), QString("YES"));
            QCOMPARE(get(reopened.e, "WIND_SPEED_SERIES"), QString());
            QCOMPARE(get(reopened.e, "WIND_DIRECTION_SERIES"), QString());
            reread.read();
            QCOMPARE(saved.from->currentData().toString(), QString("PROGRAM"));
            QCOMPARE(reread.write(), 0);
        }
    }

    void windKeepsASeriesTheModelLacks()
    {
        Engine engine;
        QVERIFY(openWind(engine));
        if (get(engine.e, "WIND_STRESS").isEmpty())
            QSKIP("The linked engine predates WIND_STRESS.");
        for (const auto &[key, value] : {std::pair{"WIND_STRESS", "YES"},
                                         {"WIND_SPEED_SERIES", "GONE"},
                                         {"WIND_DIRECTION_SERIES", "WDIR"}})
            QCOMPARE(swmm_options_set_ext(engine.e, key, value), 0);
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        TwoDPage page(context);
        page.read();
        const WindTab tab(page);
        QCOMPARE(tab.speed->currentData().toString(), QString("GONE"));
        QString warning;
        QVERIFY(page.validate(&warning));
        QVERIFY2(warning.contains("no time series named GONE"), qPrintable(warning));
        QCOMPARE(page.write(), 0);
        QCOMPARE(get(engine.e, "WIND_SPEED_SERIES"), QString("GONE"));
    }

    void windEditSeriesSelectsWhatTheEditorReturns()
    {
        Engine engine;
        QVERIFY(openWind(engine));
        if (get(engine.e, "WIND_STRESS").isEmpty())
            QSKIP("The linked engine predates WIND_STRESS.");
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        TwoDPage page(context);
        page.read();
        const WindTab tab(page);
        tab.box->setChecked(true);
        auto *edit = page.findChild<QPushButton *>("windSpeedComboEdit");
        QVERIFY(edit && !edit->isEnabled()); // no editor without a model layer
        QStringList asked;
        page.setSeriesEditor([&](const QString &name) {
            asked << name;
            swmm_timeseries_add(engine.e, "NEWWIND");
            return QString("NEWWIND");
        });
        QVERIFY(edit->isEnabled());
        tab.choose(tab.direction, "WDIR");
        edit->click();
        QCOMPARE(asked, QStringList{QString()});
        QCOMPARE(tab.speed->currentData().toString(), QString("NEWWIND"));
        QCOMPARE(tab.direction->currentData().toString(), QString("WDIR"));
        QVERIFY(tab.direction->findText("NEWWIND") > 0);
        QCOMPARE(tab.peak->text(), QString("One of these series has no values yet."));
    }

    // The app's theme has a very pale selection color, which the bare Qt style does not show.
    void windArrowStandsOutInTheAppThemes()
    {
        Engine engine;
        QVERIFY(openWind(engine));
        if (get(engine.e, "WIND_STRESS").isEmpty())
            QSKIP("The linked engine predates WIND_STRESS.");
        SimOptionsContext context(engine.e, nullptr, nullptr, {});
        TwoDPage page(context);
        page.read();
        const WindTab tab(page);
        tab.box->setChecked(true);
        tab.choose(tab.speed, "WSPD");
        tab.choose(tab.direction, "WDIR"); // the arrow points to 245 degrees
        auto *theme = ThemeManager::instance();
        const auto restore = qScopeGuard(
            [theme, mode = theme->mode(), palette = qApp->palette(), sheet = qApp->styleSheet()] {
                theme->setMode(mode);
                qApp->setPalette(palette);
                qApp->setStyleSheet(sheet);
            });
        const auto luminance = [](const QColor &c) {
            const auto linear = [](double v) {
                return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
            };
            return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF()) +
                   0.0722 * linear(c.blueF());
        };
        for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
            const bool dark = mode == ThemeManager::Mode::Dark;
            theme->setMode(mode);
            theme->apply();
            QVERIFY(windShot(page, dark ? "8_app_dark" : "7_app_light"));
            const QImage image = page.findChild<QWidget *>("windArrow")->grab().toImage();
            const double scale = image.devicePixelRatio();
            // The shaft crosses the compass center; 10 px to its side is bare disc.
            const double shaft = luminance(image.pixelColor(int(23 * scale), int(26 * scale)));
            const double disc = luminance(image.pixelColor(int(19 * scale), int(17 * scale)));
            const double contrast = (std::max(shaft, disc) + 0.05) / (std::min(shaft, disc) + 0.05);
            QVERIFY2(
                contrast >= 3.0,
                qPrintable(
                    QString("%1 theme: contrast %2").arg(dark ? "dark" : "light").arg(contrast)));
        }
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
