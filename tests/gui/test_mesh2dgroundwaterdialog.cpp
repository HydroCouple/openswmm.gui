/**
 * @file      test_mesh2dgroundwaterdialog.cpp
 * @brief     Tests for mesh2dgroundwaterdialog.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * GG1 (2026-09-07): this dialog is no longer a preview. The two-zone kernel
 * landed in the engine, so the dialog now edits [2D_AQUIFER_OPTIONS], the
 * per-scope [2D_AQUIFER] rows and the [2D_AQUIFER_NODE] beds against a live
 * engine, and carries a read-only state page.
 *
 * Two contracts survive that change, and they are what these tests hold:
 *
 *   1. WITHOUT an engine nothing is editable. The dialog is reachable from the
 *      mesh toolbar before a model is open, and a field that accepted values
 *      with nowhere to write them would discard them silently.
 *   2. The soil and closure vocabularies are INP tokens AND the wire order of
 *      the engine's enums, so they are asserted against the engine's own
 *      SWMM_GW2D_SOIL_* / SWMM_GW2D_CLOSURE_* codes rather than against
 *      whatever the dialog happens to return.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include <QtTest>
#include <limits>

#include "ui/dialogs/mesh2dgroundwaterdialog.h"
#include "ui/dialogs/mesh2daquifermodel.h"
#include "ui/dialogs/mesh2dgwsourcemodel.h"
#include "ui/dialogs/mesh2dsectionrowmodel.h"
#include "ui/hydrothermalstate.h"
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_gw2d.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_infrastructure.h>
#include <openswmm/engine/openswmm_gw_transport.h>
#include <openswmm/engine/openswmm_pollutants.h>

#include <QAbstractSpinBox>
#include <QApplication>
#include <QAccessible>
#include <QCheckBox>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QSpinBox>
#include <QScrollArea>
#include <QTableView>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QTemporaryDir>
#include <QComboBox>
#include <QTabWidget>
#include <QUndoStack>
#include <QScopeGuard>

#include <cmath>

using openswmmvis::ui::Mesh2DGroundwaterDialog;
using openswmmvis::ui::Mesh2DAquiferModel;
using openswmmvis::ui::Mesh2DAquiferNodeModel;
using openswmmvis::ui::Mesh2DAquiferBoundaryModel;

namespace
{
struct Engine {
    /**
     * @brief Allocate one native engine handle for a groundwater-dialog fixture.
     * @param[in] building True uses swmm_engine_new for programmatic model building, false uses
     * swmm_engine_create for subsequently opening a saved model, default true.
     * @note Stores owning handle, possibly null on allocation failure; individual tests check
     * success where required. Engine must outlive borrowed dialogs/models, instance must not be
     * copied because handle ownership is unique by convention; no file IO until caller
     * opens/writes a model.
     */
    explicit Engine(bool building = true)
        : handle(building ? swmm_engine_new() : swmm_engine_create())
    {
    }
    SWMM_Engine handle;
    /**
     * @brief Destroy the owned native engine when present.
     * @note All dialogs/callbacks borrowing handle must already be destroyed or detached; may
     * release native model/file resources, no explicit fixture-file deletion or handle ownership
     * transfer.
     */
    ~Engine()
    {
        if (handle)
            swmm_engine_destroy(handle);
    }
};
/*! Review screenshot of \p widget when SWMMVIS_REVIEW_CAPTURE_DIR is set; no-op otherwise. */
void reviewCapture(QWidget *widget, const QString &name)
{
    const QString dir = qEnvironmentVariable("SWMMVIS_REVIEW_CAPTURE_DIR");
    if (dir.isEmpty() || !widget)
        return;
    QDir().mkpath(dir);
    widget->grab().save(dir + QLatin1Char('/') + name + QStringLiteral(".png"));
}
} // namespace

class ClosingOwner : public QWidget
{
    Q_OBJECT
signals:
    /**
     * @brief Announce that the fixture owner is about to invalidate its borrowed native engine.
     * @note No arguments; connected dialog must synchronously disable engine callbacks before
     * destruction. Signal emission itself does not destroy engine or owner, Qt connection/thread
     * semantics apply.
     */
    void engineAboutToClose();
};

namespace
{
QStringList visibleTabs(const Mesh2DGroundwaterDialog &dialog)
{
    const auto *tabs = dialog.findChild<QTabWidget *>();
    QStringList titles;
    for (int i = 0; i < tabs->count(); ++i)
        if (tabs->isTabVisible(i))
            titles << tabs->tabText(i);
    return titles;
}
bool openTab(const Mesh2DGroundwaterDialog &dialog, const QString &title)
{
    auto *tabs = dialog.findChild<QTabWidget *>();
    for (int i = 0; i < tabs->count(); ++i)
        if (tabs->tabText(i) == title) {
            tabs->setCurrentIndex(i);
            return tabs->isTabVisible(i);
        }
    return false;
}
} // namespace

class TestMesh2DGroundwaterDialog : public QObject
{
    Q_OBJECT

private slots:
    /**
     * @brief Verify chemistry layering remains editable with water-only heat and diffusion
     * safety follows dispersion.
     * @note Real build-mode engine/dialog, toggles dispersion to enable/disable C_DIFF while
     * chemistry stays available; does not Apply or write files.
     */
    void layerChemistryAndSoluteDiffusionControlsWorkWithoutPorousHeat()
    {
        Engine e;
        Mesh2DGroundwaterDialog dialog(e.handle);
        auto *chemistry = dialog.findChild<QComboBox *>("gwTransport_UNSAT_TRANSPORT");
        auto *heat = dialog.findChild<QComboBox *>("gwTransport_THERMAL_MODEL");
        auto *dispersion = dialog.findChild<QCheckBox *>("gwTransport_DISPERSION");
        auto *safety = dialog.findChild<QDoubleSpinBox *>("gwTransport_C_DIFF");
        QVERIFY(chemistry && heat && dispersion && safety);
        heat->setCurrentIndex(heat->findData("WATER_ONLY"));
        QVERIFY(chemistry->isEnabled());
        dispersion->setChecked(true);
        QVERIFY(safety->isEnabled());
        dispersion->setChecked(false);
        QVERIFY(!safety->isEnabled());
        QVERIFY(chemistry->isEnabled());
    }

    /**
     * @brief Verify thermal-only mode exposes only options/state pages and every advertised
     * option key can be read natively.
     * @note Public composite thermal BC keys included, UI-only KIND/DEPTH keys excluded; every
     * groundwater/ transport option getter returns SWMM_OK. No option edits or saved-model
     * writes.
     */
    void thermalOptionsShortcutLimitsPagesAndExposesReadableOptionKeys()
    {
        Engine e;
        Mesh2DGroundwaterDialog dialog(e.handle);
        dialog.showPart(Mesh2DGroundwaterDialog::Part::Settings);
        QCOMPARE(visibleTabs(dialog),
                 (QStringList{"Soil and flow", "Pipes and nodes", "Time stepping", "Transport",
                              "Soil heat"}));
        const auto keys = Mesh2DGroundwaterDialog::configurationOptionKeys();
        QVERIFY(keys.contains(QStringLiteral("GW_TRANSPORT:THERMAL_MODEL")));
        QVERIFY(keys.contains(QStringLiteral("GW_TRANSPORT:SURFACE_THERMAL_BC")));
        QVERIFY(keys.contains(QStringLiteral("GW_TRANSPORT:DEEP_THERMAL_BC")));
        QVERIFY(!keys.contains(QStringLiteral("GW_TRANSPORT:SURFACE_THERMAL_BC_KIND")));
        QVERIFY(!keys.contains(QStringLiteral("GW_TRANSPORT:DEEP_THERMAL_BC_DEPTH")));
        for (const auto &key : keys) {
            const bool transport = key.startsWith(QStringLiteral("GW_TRANSPORT:"));
            const QByteArray name =
                (transport ? key.mid(QStringLiteral("GW_TRANSPORT:").size()) : key).toUtf8();
            char value[1024]{};
            const int status =
                transport
                    ? swmm_gw_transport_option_get(e.handle, name.constData(), value, sizeof value)
                    : swmm_gw2d_option_get(e.handle, name.constData(), value, sizeof value);
            QCOMPARE(status, SWMM_OK);
        }
    }

    /**
     * @brief Verify thermal controls have accessible names/help and activation status stays
     * synchronized with visible text.
     * @note Checks 16 named controls, four descriptions, then switches to porous equilibrium and
     * compares live status accessible description. Borrowed interfaces/widgets remain
     * dialog-owned, GUI thread only.
     */
    void thermalControlsExposeAccessibleNamesAndLiveStatusDescription()
    {
        Engine engine;
        Mesh2DGroundwaterDialog dialog(engine.handle);

        const QStringList controlNames = {QStringLiteral("gwTransport_THERMAL_MODEL"),
                                          QStringLiteral("gwTransport_CONDUCTION"),
                                          QStringLiteral("gwTransport_THERMAL_MIXING"),
                                          QStringLiteral("gwTransport_LATERAL_CONDUCTION"),
                                          QStringLiteral("gwTransport_SOIL_ET_HEAT"),
                                          QStringLiteral("gwTransport_THERMAL_LAYERS"),
                                          QStringLiteral("gwTransport_THERMAL_MAX_STEP"),
                                          QStringLiteral("gwTransport_WATER_THERMAL_CONDUCTIVITY"),
                                          QStringLiteral("gwTransport_AIR_THERMAL_CONDUCTIVITY"),
                                          QStringLiteral("gwTransport_SURFACE_THERMAL_RESISTANCE"),
                                          QStringLiteral("gwTransport_C_DIFF"),
                                          QStringLiteral("gwTransport_SURFACE_THERMAL_BC_KIND"),
                                          QStringLiteral("gwTransport_SURFACE_THERMAL_BC_VALUE"),
                                          QStringLiteral("gwTransport_DEEP_THERMAL_BC_KIND"),
                                          QStringLiteral("gwTransport_DEEP_THERMAL_BC_VALUE"),
                                          QStringLiteral("gwTransport_DEEP_THERMAL_BC_DEPTH")};
        for (const auto &name : controlNames) {
            auto *control = dialog.findChild<QWidget *>(name);
            QVERIFY2(control, qPrintable(QStringLiteral("Missing thermal control %1").arg(name)));
            QVERIFY2(
                !control->accessibleName().trimmed().isEmpty(),
                qPrintable(QStringLiteral("Thermal control %1 has no accessible name").arg(name)));
        }

        for (const auto &name : {QStringLiteral("gwTransport_THERMAL_LAYERS"),
                                 QStringLiteral("gwTransport_SOIL_ET_HEAT"),
                                 QStringLiteral("gwTransport_SURFACE_THERMAL_BC_VALUE"),
                                 QStringLiteral("gwTransport_DEEP_THERMAL_BC_VALUE")}) {
            auto *control = dialog.findChild<QWidget *>(name);
            QVERIFY(control);
            QVERIFY2(
                !control->accessibleDescription().trimmed().isEmpty(),
                qPrintable(
                    QStringLiteral("Thermal control %1 has no accessible description").arg(name)));
        }

        auto *status = dialog.findChild<QLabel *>(QStringLiteral("gwThermalActivationStatus"));
        QVERIFY(status);
        QCOMPARE(status->accessibleName(), QStringLiteral("Porous soil heat run status"));
        QCOMPARE(status->accessibleDescription(), status->text());
        QVERIFY(!status->accessibleDescription().isEmpty());

        auto *model = dialog.findChild<QComboBox *>(QStringLiteral("gwTransport_THERMAL_MODEL"));
        QVERIFY(model);
        const int porousIndex = model->findData(QStringLiteral("POROUS_EQUILIBRIUM"));
        QVERIFY(porousIndex >= 0);
        model->setCurrentIndex(porousIndex);
        QCOMPARE(status->accessibleDescription(), status->text());
        QVERIFY(!status->accessibleDescription().isEmpty());
    }

    /**
     * @brief Verify porous-heat capability requires both API availability and a recognized
     * thermal-model token.
     * @note WATER_ONLY/POROUS_EQUILIBRIUM accepted only with support, UNKNOWN refuses; pure
     * helper assertions.
     */
    void porousSoilHeatCapabilityRequiresKnownOption()
    {
        QVERIFY(
            openswmmvis::ui::porousSoilHeatOptionIsSupported(true, QStringLiteral("WATER_ONLY")));
        QVERIFY(openswmmvis::ui::porousSoilHeatOptionIsSupported(
            true, QStringLiteral("POROUS_EQUILIBRIUM")));
        QVERIFY(!openswmmvis::ui::porousSoilHeatOptionIsSupported(
            false, QStringLiteral("POROUS_EQUILIBRIUM")));
        QVERIFY(!openswmmvis::ui::porousSoilHeatOptionIsSupported(true, QStringLiteral("UNKNOWN")));
    }

    /**
     * @brief Verify AUTO groundwater ET displays faithfully and an explicit NONE selection
     * reaches native options on Apply.
     * @note Sets real engine option, applies dialog synchronously, reads back NONE; in-memory
     * fixture only.
     */
    void automaticEtDisplaysAndCanBeExplicitlyDisabled()
    {
        Engine e;
        QCOMPARE(swmm_gw2d_option_set(e.handle, "GW_ET", "AUTO"), SWMM_OK);
        Mesh2DGroundwaterDialog dialog(e.handle);
        auto *et = dialog.findChild<QComboBox *>("gwDetailedEt");
        QVERIFY(et);
        QCOMPARE(et->currentData().toString(), QString("AUTO"));
        et->setCurrentIndex(et->findData("NONE"));
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
        char value[80]{};
        swmm_gw2d_option_get(e.handle, "GW_ET", value, sizeof value);
        QCOMPARE(QString::fromUtf8(value), QString("NONE"));
    }

    /**
     * @brief Verify the capillary column box follows the engine default (on) and applies off.
     */
    void capillaryColumnIsOnByDefaultAndCanBeSwitchedOff()
    {
        Engine e;
        Mesh2DGroundwaterDialog dialog(e.handle);
        auto *capillary = dialog.findChild<QCheckBox *>("gwCapillaryColumn");
        QVERIFY(capillary);
        QVERIFY(capillary->isChecked());
        capillary->setChecked(false);
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection));
        char value[80]{};
        swmm_gw2d_option_get(e.handle, "CAPILLARY_DIFF", value, sizeof value);
        QCOMPARE(QString::fromUtf8(value), QString("NO"));
    }

    /**
     * @brief Verify LID bottom routing/footprint edits remain staged, validate atomically and
     * share undoable node-bed state.
     * @note Uses real storage/LID layers and exact footprint 12.3456789012345; commit/restore
     * toggles bottom mode without stray node rows. External footprint changes or unavailable
     * mesh receiver refuse, variable footprint cannot auto-fill. Apply creates one undo command,
     * undo/redo restores mode, edit callback count 2. Optional GROUNDWATER_DIALOG_TEST_OUTPUT
     * writes lid-bottom-review.png; no project Save.
     */
    void lidBottomAndFootprintAreStagedAtomicAndShareTheNodeBedView()
    {
        Engine e;
        QCOMPARE(swmm_node_add(e.handle, "LID", SWMM_NODE_STORAGE), SWMM_OK);
        QCOMPARE(swmm_lid_add(e.handle, "Stack", 8), SWMM_OK);
        const SWMM_LidNodeLayer layers[] = {
            {0, {6, .1}}, {1, {12, .45, .2, .08, 2, 10, 3}}, {3, {.5, 0}}};
        QCOMPARE(swmm_lid_node_layers_set(e.handle, 0, layers, 3), SWMM_OK);
        QCOMPARE(swmm_node_set_storage_functional(e.handle, 0, 0, 1, 12.3456789012345), SWMM_OK);
        QCOMPARE(swmm_node_set_lid(e.handle, 0, 0, 25), SWMM_OK);
        Mesh2DGroundwaterDialog dialog(e.handle);
        dialog.focusNode("LID");
        auto *model = dialog.findChild<Mesh2DAquiferNodeModel *>();
        auto *destination = dialog.findChild<QComboBox *>("lidBottomDestination");
        QVERIFY(destination && destination->isEnabled());
        destination->setCurrentIndex(1);
        int mode = -1;
        QCOMPARE(swmm_node_get_lid_bottom(e.handle, 0, &mode), SWMM_OK);
        QCOMPARE(mode, 0);
        dialog.findChild<QPushButton *>("lidUseFootprint")->click();
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(model->index(0, Mesh2DAquiferNodeModel::ColArea).data().toDouble(),
                 12.3456789012345);
        QCOMPARE(model->index(0, Mesh2DAquiferNodeModel::ColBottom).data(Qt::EditRole).toInt(), 1);
        QVERIFY(model->validateCommit(e.handle).isEmpty());
        QVERIFY(model->commit(e.handle, false).isEmpty());
        swmm_node_get_lid_bottom(e.handle, 0, &mode);
        QCOMPARE(mode, 1);
        QVERIFY(model->restoreLoaded(e.handle).isEmpty());
        swmm_node_get_lid_bottom(e.handle, 0, &mode);
        QCOMPARE(mode, 0);
        int count = -1;
        swmm_gw2d_node_count(e.handle, &count);
        QCOMPARE(count, 0);
        QCOMPARE(swmm_node_set_storage_functional(e.handle, 0, 0, 1, 13), SWMM_OK);
        QVERIFY(!model->commit(e.handle).isEmpty());
        swmm_node_get_lid_bottom(e.handle, 0, &mode);
        QCOMPARE(mode, 0);
        model->load(e.handle);
        QVERIFY(model->setBottomDestination("LID", 2));
        QVERIFY(!model->commit(e.handle).isEmpty()); // no active reviewed mesh receiver
        swmm_node_get_lid_bottom(e.handle, 0, &mode);
        QCOMPARE(mode, 0);
        QCOMPARE(swmm_node_set_storage_functional(e.handle, 0, 1, 2, 0), SWMM_OK);
        model->load(e.handle);
        QVERIFY(!model->useLidFootprint("LID").isEmpty());
        QCOMPARE(model->rowCount(), 0);
        QUndoStack undo;
        int edits = 0;
        dialog.setNodeUndoStack(&undo, [] { return true; }, [&] { ++edits; });
        dialog.updateBottomConnection();
        destination->setCurrentIndex(1);
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(undo.count(), 1);
        swmm_node_get_lid_bottom(e.handle, 0, &mode);
        QCOMPARE(mode, 1);
        undo.undo();
        swmm_node_get_lid_bottom(e.handle, 0, &mode);
        QCOMPARE(mode, 0);
        undo.redo();
        swmm_node_get_lid_bottom(e.handle, 0, &mode);
        QCOMPARE(mode, 1);
        QCOMPARE(edits, 2);
        const QString out = qEnvironmentVariable("SWMMVIS_GROUNDWATER_DIALOG_TEST_OUTPUT");
        if (!out.isEmpty()) {
            QDir().mkpath(out);
            dialog.resize(1100, 720);
            dialog.show();
            QTest::qWait(30);
            QVERIFY(dialog.grab().save(out + "/lid-bottom-review.png"));
        }
    }
    /**
     * @brief Verify first aquifer creation and mesh-connected LID bottom can commit together in
     * one dialog Apply.
     * @note Temporary native quad/LID deck, sets aquifer MESH mode and footprint/bottom
     * destination, dismisses warnings via timer; one applied signal, bottom mode 2 and one
     * aquifer row. No external fixture mutation.
     */
    void firstAquiferAndMeshBottomCanBeAppliedTogether()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile file(dir.filePath("new-bottom.inp"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"([OPTIONS]
FLOW_UNITS CMS
FLOW_ROUTING DYNWAVE
[STORAGE]
LID 0 .325 0 FUNCTIONAL 0 0 10 0 0
[2D_OPTIONS]
GROUNDWATER AUTO
[2D_VERTICES]
0 0 0
2 0 0
2 2 0
0 2 0
[2D_QUADS]
0 1 2 3 .03
[2D_AQUIFER_OPTIONS]
MODE PER_SUBCATCH
[LID_CONTROLS]
Stack NODE
Stack SURFACE 75 .1
Stack MEDIA 150 .45 .2 .08 5 10 75
Stack AGGREGATE 100 .4 100
Stack BOTTOM 0 1
[LID_NODES]
LID Stack .2
)");
        file.close();
        Engine e(false);
        QCOMPARE(swmm_engine_open(e.handle, file.fileName().toUtf8().constData(), nullptr, nullptr,
                                  nullptr),
                 SWMM_OK);
        Mesh2DGroundwaterDialog dialog(e.handle);
        dialog.focusNode("LID");
        auto *aquifer = dialog.findChild<Mesh2DAquiferModel *>();
        aquifer->appendRow();
        auto *mode = dialog.findChild<QComboBox *>("gwMode");
        QCOMPARE(mode->currentData().toString(), QString("PER_SUBCATCH"));
        mode->setCurrentIndex(mode->findData("MESH"));
        dialog.findChild<QPushButton *>("lidUseFootprint")->click();
        dialog.findChild<QComboBox *>("lidBottomDestination")->setCurrentIndex(2);
        QSignalSpy applied(&dialog, &Mesh2DGroundwaterDialog::applied);
        QTimer dismiss;
        connect(&dismiss, &QTimer::timeout, [] {
            for (auto *w : QApplication::topLevelWidgets())
                if (auto *m = qobject_cast<QMessageBox *>(w))
                    m->accept();
        });
        dismiss.start(20);
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(applied.count(), 1);
        int bottom = -1;
        QCOMPARE(swmm_node_get_lid_bottom(e.handle, 0, &bottom), SWMM_OK);
        QCOMPARE(bottom, 2);
        int count = 0;
        QCOMPARE(swmm_gw2d_row_count(e.handle, &count), SWMM_OK);
        QCOMPARE(count, 1);
    }
    /**
     * @brief Verify unchanged Apply emits no write/applied notification for a high-precision
     * safety option.
     * @note C_GW set to .123456789012345; readback accepts engine's existing serialization
     * precision, assertion does not demand a specific preserved decimal string. In-memory engine
     * only.
     */
    void noOpApplyDoesNotDirtyOrRoundOptions()
    {
        Engine e;
        QCOMPARE(swmm_gw2d_option_set(e.handle, "C_GW", "0.123456789012345"), SWMM_OK);
        Mesh2DGroundwaterDialog dialog(e.handle);
        QSignalSpy writes(&dialog, &Mesh2DGroundwaterDialog::changesMayHaveBeenApplied);
        QSignalSpy applied(&dialog, &Mesh2DGroundwaterDialog::applied);
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(writes.count(), 0);
        QCOMPARE(applied.count(), 0);
        char value[128]{};
        swmm_gw2d_option_get(e.handle, "C_GW", value, sizeof value);
        QVERIFY(QString::fromUtf8(value).startsWith("0.123457") ||
                QString::fromUtf8(value).startsWith("0.123456789"));
    }
    void groundwaterClockChoicesAreStagedAndGated()
    {
        Engine engine;
        Mesh2DGroundwaterDialog dialog(engine.handle);
        auto *clock = dialog.findChild<QComboBox *>("gwClock");
        auto *base = dialog.findChild<QDoubleSpinBox *>("gwClock_GW_BASE_STEP");
        auto *automatic = dialog.findChild<QCheckBox *>("gwClock_GW_BASE_STEP_auto");
        auto *binds = dialog.findChild<QCheckBox *>("gwBindsSurfaceDt");
        QVERIFY(clock && base && automatic && binds);
        QCOMPARE(clock->currentData().toString(), QStringLiteral("SHARED"));
        // A new model leaves the base interval to the engine.
        QVERIFY(automatic->isChecked());
        QCOMPARE(base->value(), base->minimum());
        QCOMPARE(base->specialValueText(), QStringLiteral("Automatic"));
        QVERIFY(!base->isEnabled());
        QVERIFY(!automatic->isEnabled());
        QVERIFY(!binds->isEnabled());
        clock->setCurrentIndex(clock->findData("INDEPENDENT"));
        QVERIFY(automatic->isEnabled());
        QVERIFY(!base->isEnabled());
        QVERIFY(binds->isEnabled());
        QVERIFY(!binds->isChecked());
        automatic->setChecked(false);
        QVERIFY(base->isEnabled());
        QCOMPARE(base->value(), 1.);
        base->setValue(.125);
        char value[64]{};
        QCOMPARE(swmm_gw2d_option_get(engine.handle, "GW_CLOCK", value, sizeof value), SWMM_OK);
        QCOMPARE(QByteArray(value), QByteArray("SHARED"));
        dialog.reject();
        QCOMPARE(swmm_gw2d_option_get(engine.handle, "GW_BASE_STEP", value, sizeof value), SWMM_OK);
        QCOMPARE(QByteArray(value), QByteArray("AUTO"));
        Mesh2DGroundwaterDialog unavailable(nullptr);
        QVERIFY(!unavailable.findChild<QComboBox *>("gwClock")->isEnabled());
    }

    void groundwaterClockOptionsApplySaveAndReopen()
    {
        const QString output =
            QFileInfo(QStringLiteral(__FILE__)).absolutePath() + "/data/gw_clock_options";
        QVERIFY(QDir().mkpath(output));
        const QString seed = QDir(output).filePath("seed.inp");
        QFile file(seed);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("[OPTIONS]\nFLOW_UNITS CMS\nFLOW_ROUTING DYNWAVE\n"
                   "[JUNCTIONS]\nJ1 0 3\n[OUTFALLS]\nO1 -1 FREE\n"
                   "[CONDUITS]\nC1 J1 O1 10 .013 0 0 0\n"
                   "[XSECTIONS]\nC1 CIRCULAR 1 0 0 0 1\n");
        file.close();
        Engine engine(false);
        QCOMPARE(
            swmm_engine_open(engine.handle, seed.toUtf8().constData(), nullptr, nullptr, nullptr),
            SWMM_OK);
        Mesh2DGroundwaterDialog dialog(engine.handle, nullptr,
                                      Mesh2DGroundwaterDialog::Page::Options);
        auto *clock = dialog.findChild<QComboBox *>("gwClock");
        clock->setCurrentIndex(clock->findData("INDEPENDENT"));
        dialog.findChild<QCheckBox *>("gwClock_GW_BASE_STEP_auto")->setChecked(false);
        // A maximum below the base is valid and must remain selectable.
        const QMap<QString, double> values{{"GW_BASE_STEP", .125},
                                           {"GW_MAX_STEP", .0625},
                                           {"GW_BUDGET_FRACTION", 1.},
                                           {"GW_HEAD_TOLERANCE", .015625}};
        for (auto it = values.cbegin(); it != values.cend(); ++it)
            dialog.findChild<QDoubleSpinBox *>("gwClock_" + it.key())->setValue(it.value());
        dialog.findChild<QCheckBox *>("gwBindsSurfaceDt")->setChecked(true);
        dialog.show();
        QApplication::processEvents();
        QVERIFY(openTab(dialog, "Time stepping"));
        auto *scroll =
            qobject_cast<QScrollArea *>(dialog.findChild<QTabWidget *>()->currentWidget());
        QVERIFY(scroll);
        scroll->ensureWidgetVisible(dialog.findChild<QLabel *>("gwClockStatus"));
        QApplication::processEvents();
        QVERIFY(dialog.grab().save(QDir(output).filePath("independent-controls.png")));
        QSignalSpy applied(&dialog, &Mesh2DGroundwaterDialog::applied);
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(applied.count(), 1);
        const QString saved = QDir(output).filePath("independent.inp");
        QCOMPARE(swmm_model_write(engine.handle, saved.toUtf8().constData()), SWMM_OK);
        Engine reopened(false);
        QCOMPARE(swmm_engine_open(reopened.handle, saved.toUtf8().constData(), nullptr, nullptr,
                                  nullptr),
                 SWMM_OK);
        char value[128]{};
        QCOMPARE(swmm_gw2d_option_get(reopened.handle, "GW_CLOCK", value, sizeof value), SWMM_OK);
        QCOMPARE(QByteArray(value), QByteArray("INDEPENDENT"));
        for (auto it = values.cbegin(); it != values.cend(); ++it) {
            QCOMPARE(swmm_gw2d_option_get(reopened.handle, it.key().toUtf8().constData(), value,
                                          sizeof value),
                     SWMM_OK);
            QCOMPARE(QString::fromUtf8(value).toDouble(), it.value());
        }
        QCOMPARE(swmm_gw2d_option_get(reopened.handle, "GW_BINDS_SURFACE_DT", value, sizeof value),
                 SWMM_OK);
        QCOMPARE(QByteArray(value), QByteArray("YES"));
        Mesh2DGroundwaterDialog restored(reopened.handle);
        QCOMPARE(restored.findChild<QComboBox *>("gwClock")->currentData().toString(),
                 QStringLiteral("INDEPENDENT"));
        QCOMPARE(restored.findChild<QDoubleSpinBox *>("gwClock_GW_BASE_STEP")->value(), .125);
        QVERIFY(!restored.findChild<QCheckBox *>("gwClock_GW_BASE_STEP_auto")->isChecked());
        QVERIFY(restored.findChild<QCheckBox *>("gwBindsSurfaceDt")->isChecked());
        QSignalSpy writes(&restored, &Mesh2DGroundwaterDialog::changesMayHaveBeenApplied);
        restored.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(writes.count(), 0);
    }

    void implicitStepAndLayerSpacingApplyAndReturn()
    {
        Engine engine;
        Mesh2DGroundwaterDialog dialog(engine.handle, nullptr,
                                       Mesh2DGroundwaterDialog::Page::Options);
        auto *clock = dialog.findChild<QComboBox *>("gwClock");
        auto *spacing = dialog.findChild<QComboBox *>("gwLayerSpacing");
        if (clock->findData("IMPLICIT") < 0)
            QSKIP("This engine has no GW_SOLVER option.");
        QVERIFY(spacing);
        QCOMPARE(spacing->currentData().toString(), QStringLiteral("EQUAL"));
        clock->setCurrentIndex(clock->findData("IMPLICIT"));
        spacing->setCurrentIndex(spacing->findData("MOVING"));
        // Only the longest step belongs to the shared step.
        auto *longest = dialog.findChild<QDoubleSpinBox *>("gwClock_GW_MAX_STEP");
        QVERIFY(longest->isEnabled());
        QCOMPARE(longest->value(), 300.);
        QVERIFY(!dialog.findChild<QDoubleSpinBox *>("gwClock_GW_HEAD_TOLERANCE")->isEnabled());
        QVERIFY(!dialog.findChild<QCheckBox *>("gwBindsSurfaceDt")->isEnabled());
        const QString output =
            QFileInfo(QStringLiteral(__FILE__)).absolutePath() + "/data/gw_clock_options";
        QVERIFY(QDir().mkpath(output));
        dialog.show();
        QVERIFY(openTab(dialog, "Time stepping"));
        QApplication::processEvents();
        QVERIFY(dialog.grab().save(QDir(output).filePath("implicit-controls.png")));
        const auto apply = [&] {
            dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        };
        const auto option = [&](const char *key) {
            char value[64]{};
            swmm_gw2d_option_get(engine.handle, key, value, sizeof value);
            return QByteArray(value);
        };
        apply();
        QCOMPARE(option("GW_SOLVER"), QByteArray("IMPLICIT"));
        QCOMPARE(option("GW_CLOCK"), QByteArray("SHARED"));
        QCOMPARE(option("SIGMA_LAYERS"), QByteArray("MOVING"));
        Mesh2DGroundwaterDialog again(engine.handle);
        QCOMPARE(again.findChild<QComboBox *>("gwClock")->currentData().toString(),
                 QStringLiteral("IMPLICIT"));
        clock->setCurrentIndex(clock->findData("SHARED"));
        apply();
        QCOMPARE(option("GW_SOLVER"), QByteArray("CLOCK"));
    }

    void automaticBaseIntervalAppliesSavesAndReopens()
    {
        const QString output =
            QFileInfo(QStringLiteral(__FILE__)).absolutePath() + "/data/gw_clock_options";
        QVERIFY(QDir().mkpath(output));
        const QString seed = QDir(output).filePath("automatic-seed.inp");
        QFile file(seed);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("[OPTIONS]\nFLOW_UNITS CMS\nFLOW_ROUTING DYNWAVE\n"
                   "[JUNCTIONS]\nJ1 0 3\n[OUTFALLS]\nO1 -1 FREE\n"
                   "[CONDUITS]\nC1 J1 O1 10 .013 0 0 0\n"
                   "[XSECTIONS]\nC1 CIRCULAR 1 0 0 0 1\n"
                   "[2D_AQUIFER_OPTIONS]\nGW_CLOCK INDEPENDENT\nGW_BASE_STEP 0.5\n");
        file.close();
        Engine engine(false);
        QCOMPARE(
            swmm_engine_open(engine.handle, seed.toUtf8().constData(), nullptr, nullptr, nullptr),
            SWMM_OK);
        Mesh2DGroundwaterDialog dialog(engine.handle, nullptr,
                                       Mesh2DGroundwaterDialog::Page::Options);
        auto *base = dialog.findChild<QDoubleSpinBox *>("gwClock_GW_BASE_STEP");
        auto *automatic = dialog.findChild<QCheckBox *>("gwClock_GW_BASE_STEP_auto");
        QVERIFY(!automatic->isChecked());
        QCOMPARE(base->value(), .5);
        automatic->setChecked(true);
        QVERIFY(!base->isEnabled());
        QSignalSpy applied(&dialog, &Mesh2DGroundwaterDialog::applied);
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(applied.count(), 1);
        char value[64]{};
        QCOMPARE(swmm_gw2d_option_get(engine.handle, "GW_BASE_STEP", value, sizeof value), SWMM_OK);
        QCOMPARE(QByteArray(value), QByteArray("AUTO"));
        // Unchecking brings back the last typed interval.
        automatic->setChecked(false);
        QCOMPARE(base->value(), .5);
        automatic->setChecked(true);
        const QString saved = QDir(output).filePath("automatic.inp");
        QCOMPARE(swmm_model_write(engine.handle, saved.toUtf8().constData()), SWMM_OK);
        QFile written(saved);
        QVERIFY(written.open(QIODevice::ReadOnly));
        QVERIFY(!written.readAll().contains("GW_BASE_STEP"));
        Engine reopened(false);
        QCOMPARE(swmm_engine_open(reopened.handle, saved.toUtf8().constData(), nullptr, nullptr,
                                  nullptr),
                 SWMM_OK);
        Mesh2DGroundwaterDialog restored(reopened.handle);
        QVERIFY(restored.findChild<QCheckBox *>("gwClock_GW_BASE_STEP_auto")->isChecked());
        QSignalSpy writes(&restored, &Mesh2DGroundwaterDialog::changesMayHaveBeenApplied);
        restored.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(writes.count(), 0);
    }

    void checkMarginAppliesSavesAndReopens()
    {
        const QString output =
            QFileInfo(QStringLiteral(__FILE__)).absolutePath() + "/data/gw_clock_options";
        QVERIFY(QDir().mkpath(output));
        const QString seed = QDir(output).filePath("margin-seed.inp");
        QFile file(seed);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("[OPTIONS]\nFLOW_UNITS CMS\nFLOW_ROUTING DYNWAVE\n"
                   "[JUNCTIONS]\nJ1 0 3\n[OUTFALLS]\nO1 -1 FREE\n"
                   "[CONDUITS]\nC1 J1 O1 10 .013 0 0 0\n"
                   "[XSECTIONS]\nC1 CIRCULAR 1 0 0 0 1\n");
        file.close();
        Engine engine(false);
        QCOMPARE(
            swmm_engine_open(engine.handle, seed.toUtf8().constData(), nullptr, nullptr, nullptr),
            SWMM_OK);
        Mesh2DGroundwaterDialog dialog(engine.handle, nullptr,
                                       Mesh2DGroundwaterDialog::Page::Options);
        auto *clock = dialog.findChild<QComboBox *>("gwClock");
        auto *margin = dialog.findChild<QDoubleSpinBox *>("gwClock_GW_CHECK_MARGIN");
        auto *automatic = dialog.findChild<QCheckBox *>("gwClock_GW_CHECK_MARGIN_auto");
        auto *baseAutomatic = dialog.findChild<QCheckBox *>("gwClock_GW_BASE_STEP_auto");
        QVERIFY(clock && margin && automatic && baseAutomatic);
        // Automatic by default, and only editable with the independent clock.
        QVERIFY(automatic->isChecked());
        QVERIFY(!automatic->isEnabled());
        QVERIFY(!margin->isEnabled());
        clock->setCurrentIndex(clock->findData("INDEPENDENT"));
        QVERIFY(automatic->isEnabled());
        QVERIFY(!margin->isEnabled());
        automatic->setChecked(false);
        QVERIFY(margin->isEnabled());
        // The two Automatic boxes are separate.
        QVERIFY(baseAutomatic->isChecked());
        margin->setValue(2.5);
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        char value[64]{};
        QCOMPARE(swmm_gw2d_option_get(engine.handle, "GW_CHECK_MARGIN", value, sizeof value),
                 SWMM_OK);
        QCOMPARE(QString::fromUtf8(value).toDouble(), 2.5);
        QCOMPARE(swmm_gw2d_option_get(engine.handle, "GW_BASE_STEP", value, sizeof value), SWMM_OK);
        QCOMPARE(QByteArray(value), QByteArray("AUTO"));
        const QString saved = QDir(output).filePath("margin.inp");
        QCOMPARE(swmm_model_write(engine.handle, saved.toUtf8().constData()), SWMM_OK);
        Engine reopened(false);
        QCOMPARE(swmm_engine_open(reopened.handle, saved.toUtf8().constData(), nullptr, nullptr,
                                  nullptr),
                 SWMM_OK);
        Mesh2DGroundwaterDialog restored(reopened.handle);
        margin = restored.findChild<QDoubleSpinBox *>("gwClock_GW_CHECK_MARGIN");
        automatic = restored.findChild<QCheckBox *>("gwClock_GW_CHECK_MARGIN_auto");
        QVERIFY(!automatic->isChecked());
        QCOMPARE(margin->value(), 2.5);
        automatic->setChecked(true);
        restored.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(swmm_gw2d_option_get(reopened.handle, "GW_CHECK_MARGIN", value, sizeof value),
                 SWMM_OK);
        QCOMPARE(QByteArray(value), QByteArray("AUTO"));
        // Unchecking brings back the last typed margin.
        automatic->setChecked(false);
        QCOMPARE(margin->value(), 2.5);
    }

    void splitZonesAppliesAndReopens()
    {
        Engine engine;
        Mesh2DGroundwaterDialog dialog(engine.handle, nullptr,
                                       Mesh2DGroundwaterDialog::Page::Options);
        auto *clock = dialog.findChild<QComboBox *>("gwClock");
        auto *split = dialog.findChild<QCheckBox *>("gwSplitZones");
        QVERIFY(clock && split);
        // Off by default, and only editable with the independent clock.
        QVERIFY(!split->isChecked());
        QVERIFY(!split->isEnabled());
        clock->setCurrentIndex(clock->findData("INDEPENDENT"));
        QVERIFY(split->isEnabled());
        split->setChecked(true);
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        char value[64]{};
        QCOMPARE(swmm_gw2d_option_get(engine.handle, "ZONE_CLOCKS", value, sizeof value), SWMM_OK);
        QCOMPARE(QByteArray(value), QByteArray("SPLIT"));
        Mesh2DGroundwaterDialog restored(engine.handle);
        split = restored.findChild<QCheckBox *>("gwSplitZones");
        QVERIFY(split->isChecked());
        split->setChecked(false);
        restored.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(swmm_gw2d_option_get(engine.handle, "ZONE_CLOCKS", value, sizeof value), SWMM_OK);
        QCOMPARE(QByteArray(value), QByteArray("SHARED"));
    }

    void unrelatedEditsPreservePreciseGroundwaterClockOptions()
    {
        Engine engine;
        QCOMPARE(swmm_gw2d_option_set(engine.handle, "GW_CLOCK", "INDEPENDENT"), SWMM_OK);
        QMap<QString, QByteArray> before;
        for (const char *key : {"GW_BASE_STEP", "GW_MAX_STEP", "GW_CHECK_MARGIN",
                                "GW_BUDGET_FRACTION", "GW_HEAD_TOLERANCE"}) {
            QCOMPARE(swmm_gw2d_option_set(engine.handle, key, "0.123456789012345"), SWMM_OK);
            char value[128]{};
            QCOMPARE(swmm_gw2d_option_get(engine.handle, key, value, sizeof value), SWMM_OK);
            before[QString::fromLatin1(key)] = QByteArray(value);
        }
        Mesh2DGroundwaterDialog dialog(engine.handle);
        dialog.findChild<Mesh2DAquiferModel *>()->appendRow();
        QSignalSpy applied(&dialog, &Mesh2DGroundwaterDialog::applied);
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(applied.count(), 1);
        for (auto it = before.cbegin(); it != before.cend(); ++it) {
            char value[128]{};
            QCOMPARE(swmm_gw2d_option_get(engine.handle, it.key().toUtf8().constData(), value,
                                          sizeof value),
                     SWMM_OK);
            QCOMPARE(QByteArray(value), it.value());
        }
    }
    /**
     * @brief Verify adding an aquifer row leaves untouched high-precision groundwater/column
     * option strings exactly unchanged.
     * @note Captures C_GW/C_COL native strings before dialog, Applies row edit, compares exact
     * bytes and initial doubles. No model-file persistence or source mutation.
     */
    void unrelatedRowEditPreservesHighPrecisionSafetyOptions()
    {
        Engine e;
        QCOMPARE(swmm_gw2d_option_set(e.handle, "C_GW", "0.123456789012345"), SWMM_OK);
        QCOMPARE(swmm_gw2d_option_set(e.handle, "C_COL", "0.765432109876543"), SWMM_OK);
        char gw[128]{}, column[128]{};
        QCOMPARE(swmm_gw2d_option_get(e.handle, "C_GW", gw, sizeof gw), SWMM_OK);
        QCOMPARE(swmm_gw2d_option_get(e.handle, "C_COL", column, sizeof column), SWMM_OK);
        const QByteArray originalGw(gw), originalColumn(column);
        QCOMPARE(QString::fromUtf8(gw).toDouble(), .123456789012345);
        QCOMPARE(QString::fromUtf8(column).toDouble(), .765432109876543);
        Mesh2DGroundwaterDialog dialog(e.handle);
        dialog.findChild<Mesh2DAquiferModel *>()->appendRow();
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(swmm_gw2d_option_get(e.handle, "C_GW", gw, sizeof gw), SWMM_OK);
        QCOMPARE(swmm_gw2d_option_get(e.handle, "C_COL", column, sizeof column), SWMM_OK);
        QCOMPARE(QByteArray(gw), originalGw);
        QCOMPARE(QByteArray(column), originalColumn);
    }
    /**
     * @brief Verify invalid conductive node draft refuses before clearing existing aquifer/node
     * rows or emitting writes.
     * @note One Original node bed retained, new aquifer/Invalid row with conductivity but zero
     * thickness fails; aquifer count stays zero, node count one. Queued message dismissal avoids
     * unattended modal hang.
     */
    void invalidNodeDraftDoesNotClearExistingRows()
    {
        Engine e;
        QCOMPARE(swmm_gw2d_node_add(e.handle, "Original", 0, .5, 1, 2), SWMM_OK);
        Mesh2DGroundwaterDialog dialog(e.handle);
        auto *nodes = dialog.findChild<Mesh2DAquiferNodeModel *>();
        auto *aq = dialog.findChild<Mesh2DAquiferModel *>();
        aq->appendRow();
        int row = nodes->appendRow("Invalid", 1);
        QVERIFY(nodes->setData(nodes->index(row, Mesh2DAquiferNodeModel::ColKc), 1.));
        QSignalSpy writes(&dialog, &Mesh2DGroundwaterDialog::changesMayHaveBeenApplied);
        QTimer::singleShot(0, &dialog, [&] {
            if (auto *m = dialog.findChild<QMessageBox *>())
                m->accept();
        });
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        int count = 0;
        swmm_gw2d_node_count(e.handle, &count);
        QCOMPARE(count, 1);
        swmm_gw2d_row_count(e.handle, &count);
        QCOMPARE(count, 0);
        QCOMPARE(writes.count(), 0);
    }
    /**
     * @brief Verify optimistic row commit detects an external native aquifer change instead of
     * replacing it.
     * @note Local Ks draft plus external L=-.25 yields nonempty commit error and retains
     * external value. No threads required: deterministic interleaved edits simulate concurrent
     * editor state.
     */
    void concurrentAquiferEditIsNotOverwritten()
    {
        Engine e;
        QCOMPARE(swmm_gw2d_row_add(e.handle, 0, nullptr, -1, 1, 5, .45, .1, 2), SWMM_OK);
        Mesh2DAquiferModel model;
        model.load(e.handle);
        QVERIFY(model.setData(model.index(0, Mesh2DAquiferModel::ColKs), 2.));
        QCOMPARE(swmm_gw2d_row_set_property(e.handle, 0, "L", -.25), SWMM_OK);
        QVERIFY(!model.commit(e.handle).isEmpty());
        double v = 0;
        swmm_gw2d_row_get_property(e.handle, 0, "L", &v);
        QCOMPARE(v, -.25);
    }
    /**
     * @brief Verify successful scope edits refresh the model baseline to native normalized
     * target representation.
     * @note Tag->cell->global changes followed by Ks edits all commit, preventing self-authored
     * normalization from being mistaken for an external edit. In-memory native/model transaction
     * only.
     */
    void successfulScopeChangeAcceptsNormalizedBaseline()
    {
        Engine e;
        QCOMPARE(swmm_gw2d_row_add(e.handle, 1, "PriorTag", -1, 1, 5, .45, .1, 2), SWMM_OK);
        Mesh2DAquiferModel model;
        model.load(e.handle);
        QVERIFY(model.setData(model.index(0, Mesh2DAquiferModel::ColScope), 2));
        QVERIFY(model.setData(model.index(0, Mesh2DAquiferModel::ColTarget), 1));
        QVERIFY2(model.commit(e.handle).isEmpty(), "First scope change must succeed");
        QVERIFY(model.setData(model.index(0, Mesh2DAquiferModel::ColKs), 2.));
        QVERIFY2(model.commit(e.handle).isEmpty(),
                 "Own normalized previous write must not look like an external edit");
        QVERIFY(model.setData(model.index(0, Mesh2DAquiferModel::ColScope), 0));
        QVERIFY(model.commit(e.handle).isEmpty());
        QVERIFY(model.setData(model.index(0, Mesh2DAquiferModel::ColKs), 3.));
        QVERIFY(model.commit(e.handle).isEmpty());
    }
    /**
     * @brief Verify editing conductivity preserves an explicitly selected native soil
     * characteristic law.
     * @note SOIL_CHAR=1 remains exactly 1 after Ks commit; no implicit reset to inherited
     * choice.
     */
    void explicitSoilLawSurvivesUnrelatedEdit()
    {
        Engine e;
        QCOMPARE(swmm_gw2d_row_add(e.handle, 0, nullptr, -1, 1, 5, .45, .1, 2), SWMM_OK);
        QCOMPARE(swmm_gw2d_row_set_property(e.handle, 0, "SOIL_CHAR", 1), SWMM_OK);
        Mesh2DAquiferModel model;
        model.load(e.handle);
        QVERIFY(model.setData(model.index(0, Mesh2DAquiferModel::ColKs), 2.));
        QVERIFY(model.commit(e.handle).isEmpty());
        double v = 0;
        swmm_gw2d_row_get_property(e.handle, 0, "SOIL_CHAR", &v);
        QCOMPARE(v, 1.);
    }
    /**
     * @brief Verify soil/closure delegate hydration preserves inherited sentinel and editing
     * back restores clean state.
     * @note Creates/deletes real combo editors, currentData=-1, writing unchanged editor keeps
     * model clean; explicit zero dirties, restoring -1 clears dirty. Native rows not committed
     * or rewritten.
     */
    void inheritedChoicesRemainNoOpAndCanBeRestored()
    {
        Engine e;
        QCOMPARE(swmm_gw2d_row_add(e.handle, 0, nullptr, -1, 1, 5, .45, .1, 2), SWMM_OK);
        Mesh2DGroundwaterDialog dialog(e.handle);
        auto *model = dialog.findChild<Mesh2DAquiferModel *>();
        QTableView *view = nullptr;
        for (auto *v : dialog.findChildren<QTableView *>())
            if (v->model() == model)
                view = v;
        QVERIFY(view);
        for (int column : {Mesh2DAquiferModel::ColSoil, Mesh2DAquiferModel::ColClosure}) {
            const auto index = model->index(0, column);
            auto *delegate = view->itemDelegateForColumn(column);
            QStyleOptionViewItem option;
            auto *editor = delegate->createEditor(view, option, index);
            QVERIFY(editor);
            delegate->setEditorData(editor, index);
            auto *combo = qobject_cast<QComboBox *>(editor);
            QVERIFY(combo);
            QCOMPARE(combo->currentData().toInt(), -1);
            delegate->setModelData(editor, model, index);
            QVERIFY(!model->isDirty());
            delete editor;
            QVERIFY(model->setData(index, 0));
            QVERIFY(model->isDirty());
            QVERIFY(model->setData(index, -1));
            QVERIFY(!model->isDirty());
        }
    }
    /**
     * @brief Verify owner preclose disables dialog and makes subsequent Apply/state refresh safe
     * no-ops.
     * @note Emits fixture signal while engine alive, checks no write notification; lifecycle
     * ordering guards later engine invalidation, no file writes.
     */
    void ownerPrecloseDisablesAllEngineCallbacks()
    {
        Engine e;
        ClosingOwner owner;
        Mesh2DGroundwaterDialog dialog(e.handle, &owner);
        emit owner.engineAboutToClose();
        QVERIFY(!dialog.isEnabled());
        QSignalSpy writes(&dialog, &Mesh2DGroundwaterDialog::changesMayHaveBeenApplied);
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply"));
        QCOMPARE(writes.count(), 0);
        QVERIFY(QMetaObject::invokeMethod(&dialog, "refreshState"));
    }

    /**
     * @brief Verify opening/rejecting a draft leaves serialized model identical and initialized
     * engines become read-only.
     * @note Reads gw_exchange fixture, writes before_dialog.inp/after_cancel.inp plus report
     * under review root; exact byte comparison after unapplied row. Native initialize makes
     * stale Apply emit no writes/applied, new dialog Close-only with NoEditTriggers. Original
     * fixture remains read-only.
     */
    void openingAndCancellingDoesNotAuthorGroundwaterOptions()
    {
        const QString output = qEnvironmentVariable(
            "SWMMVIS_GROUNDWATER_DIALOG_TEST_OUTPUT",
            QFileInfo(QString::fromUtf8(__FILE__))
                .absoluteDir()
                .filePath("../../workplans/artifacts/phase_20_parallel/dialogs/output"));
        QVERIFY(QDir().mkpath(output));
        const QString fixture =
            qEnvironmentVariable(
                "SWMMVIS_GUI_TEST_DATA",
                QFileInfo(QString::fromUtf8(__FILE__)).absoluteDir().filePath("data")) +
            QStringLiteral("/gw_exchange_fixture.inp");
        Engine engine(false);
        QVERIFY(engine.handle);
        const auto report = QDir(output).filePath("cancel_fixture.rpt").toUtf8();
        QCOMPARE(swmm_engine_open(engine.handle, fixture.toUtf8().constData(), report.constData(),
                                  nullptr, nullptr),
                 SWMM_OK);
        const QString before = QDir(output).filePath("before_dialog.inp");
        const QString after = QDir(output).filePath("after_cancel.inp");
        QCOMPARE(swmm_model_write(engine.handle, before.toUtf8().constData()), SWMM_OK);
        {
            Mesh2DGroundwaterDialog dlg(engine.handle);
            auto *aquifer = dlg.findChild<Mesh2DAquiferModel *>();
            aquifer->appendRow();
            dlg.reject();
        }
        QCOMPARE(swmm_model_write(engine.handle, after.toUtf8().constData()), SWMM_OK);
        QFile beforeFile(before), afterFile(after);
        QVERIFY(beforeFile.open(QIODevice::ReadOnly));
        QVERIFY(afterFile.open(QIODevice::ReadOnly));
        QCOMPARE(afterFile.readAll(), beforeFile.readAll());

        Mesh2DGroundwaterDialog staleEditor(engine.handle);
        QSignalSpy staleWrites(&staleEditor, &Mesh2DGroundwaterDialog::changesMayHaveBeenApplied);
        QSignalSpy staleApplied(&staleEditor, &Mesh2DGroundwaterDialog::applied);
        QCOMPARE(swmm_engine_initialize(engine.handle), SWMM_OK);
        QTimer::singleShot(0, &staleEditor, [&staleEditor] {
            if (auto *message = staleEditor.findChild<QMessageBox *>())
                message->accept();
        });
        QVERIFY(QMetaObject::invokeMethod(&staleEditor, "onApply", Qt::DirectConnection));
        QCOMPARE(staleWrites.count(), 0);
        QCOMPARE(staleApplied.count(), 0);
        Mesh2DGroundwaterDialog readOnly(engine.handle);
        auto *buttons = readOnly.findChild<QDialogButtonBox *>();
        QCOMPARE(buttons->standardButtons(), QDialogButtonBox::Close);
        for (auto *view : readOnly.findChildren<QTableView *>())
            QCOMPARE(view->editTriggers(), QAbstractItemView::NoEditTriggers);
    }

    /**
     * @brief Verify null-engine dialog explains unavailable model, exposes Close and refuses
     * programmatic Apply.
     * @note State text No model is open, no writes, one rejected signal on Close; no native
     * handle/resources.
     */
    void readOnlyDialogHasCloseWithoutApply()
    {
        Mesh2DGroundwaterDialog dlg(nullptr);
        auto *buttons = dlg.findChild<QDialogButtonBox *>();
        QVERIFY(buttons);
        QCOMPARE(buttons->standardButtons(), QDialogButtonBox::Close);
        auto *state = dlg.findChild<QPlainTextEdit *>();
        QVERIFY(state);
        QCOMPARE(state->toPlainText(), QStringLiteral("No model is open."));
        QSignalSpy rejected(&dlg, &QDialog::rejected);
        QSignalSpy writes(&dlg, &Mesh2DGroundwaterDialog::changesMayHaveBeenApplied);
        QVERIFY(QMetaObject::invokeMethod(&dlg, "onApply", Qt::DirectConnection));
        QCOMPARE(writes.count(), 0);
        buttons->button(QDialogButtonBox::Close)->click();
        QCOMPARE(rejected.count(), 1);
    }

    /**
     * @brief Verify layered unsaturated chemistry and porous-equilibrium heat can be configured
     * simultaneously.
     * @note SIGMA closure, LAYERED chemistry, POROUS_EQUILIBRIUM and three thermal layers
     * survive Apply; warning timer dismisses modal messages. Native option readback only, no
     * file Save.
     */
    void separateChemistryLayersCanBeSavedWithPorousSoilHeat()
    {
        Engine engine;
        QVERIFY(engine.handle);
        QCOMPARE(swmm_gw2d_option_set(engine.handle, "CLOSURE", "SIGMA"), SWMM_OK);
        Mesh2DGroundwaterDialog dialog(engine.handle, nullptr,
                                       Mesh2DGroundwaterDialog::Page::Options);
        auto *chemistry = dialog.findChild<QComboBox *>("gwTransport_UNSAT_TRANSPORT");
        auto *heat = dialog.findChild<QComboBox *>("gwTransport_THERMAL_MODEL");
        auto *layers = dialog.findChild<QSpinBox *>("gwTransport_THERMAL_LAYERS");
        QVERIFY(chemistry && heat && layers);
        chemistry->setCurrentIndex(chemistry->findData("LAYERED"));
        heat->setCurrentIndex(heat->findData("POROUS_EQUILIBRIUM"));
        layers->setValue(3);
        auto *apply = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
        QVERIFY(apply);
        QTimer closeWarning;
        connect(&closeWarning, &QTimer::timeout, [] {
            for (QWidget *widget : QApplication::topLevelWidgets())
                if (auto *box = qobject_cast<QMessageBox *>(widget))
                    box->reject();
        });
        closeWarning.start(20);
        apply->click();
        closeWarning.stop();
        auto option = [&](const char *key) {
            char value[128]{};
            if (swmm_gw_transport_option_get(engine.handle, key, value, sizeof value) != SWMM_OK)
                return QString();
            return QString::fromUtf8(value);
        };
        QCOMPARE(option("UNSAT_TRANSPORT"), QString("LAYERED"));
        QCOMPARE(option("THERMAL_MODEL"), QString("POROUS_EQUILIBRIUM"));
        QCOMPARE(option("THERMAL_LAYERS"), QString("3"));
    }

    /**
     * @brief Verify porous thermal activation enables controls and all configured heat options
     * reach native serialization.
     * @note Eight layers, conduction/lateral enabled, geometric mixing, fixed surface 12.75/deep
     * 8.5 at depth 12, water conductivity .8, surface resistance 1.25 and sensible ET; readback
     * tokens/numbers exact. Water-only starts inactive/conduction disabled, no project-file
     * writes.
     */
    void porousThermalSettingsAreEditableAndRoundTrip()
    {
        Engine engine;
        QVERIFY(engine.handle);
        Mesh2DGroundwaterDialog dialog(engine.handle, nullptr,
                                       Mesh2DGroundwaterDialog::Page::Options);
        auto *model = dialog.findChild<QComboBox *>("gwTransport_THERMAL_MODEL");
        auto *conduction = dialog.findChild<QComboBox *>("gwTransport_CONDUCTION");
        auto *mixing = dialog.findChild<QComboBox *>("gwTransport_THERMAL_MIXING");
        auto *layers = dialog.findChild<QSpinBox *>("gwTransport_THERMAL_LAYERS");
        auto *lateral = dialog.findChild<QCheckBox *>("gwTransport_LATERAL_CONDUCTION");
        auto *surface = dialog.findChild<QComboBox *>("gwTransport_SURFACE_THERMAL_BC_KIND");
        auto *surfaceValue = dialog.findChild<QLineEdit *>("gwTransport_SURFACE_THERMAL_BC_VALUE");
        auto *deep = dialog.findChild<QComboBox *>("gwTransport_DEEP_THERMAL_BC_KIND");
        auto *deepValue = dialog.findChild<QLineEdit *>("gwTransport_DEEP_THERMAL_BC_VALUE");
        auto *deepDepth = dialog.findChild<QDoubleSpinBox *>("gwTransport_DEEP_THERMAL_BC_DEPTH");
        auto *conductivity =
            dialog.findChild<QDoubleSpinBox *>("gwTransport_WATER_THERMAL_CONDUCTIVITY");
        auto *surfaceResistance =
            dialog.findChild<QDoubleSpinBox *>("gwTransport_SURFACE_THERMAL_RESISTANCE");
        auto *et = dialog.findChild<QComboBox *>("gwTransport_SOIL_ET_HEAT");
        QVERIFY(model && conduction && mixing && layers && lateral && surface && surfaceValue &&
                deep && deepValue && deepDepth && conductivity && surfaceResistance && et);
        QCOMPARE(model->currentData().toString(), QString("WATER_ONLY"));
        QVERIFY2(model->isEnabled(), "the engine exposes the porous-soil thermal option");
        QVERIFY(!conduction->isEnabled());
        auto *status = dialog.findChild<QLabel *>("gwThermalActivationStatus");
        QVERIFY(status);
        QVERIFY(status->text().startsWith("Inactive:"));
        model->setCurrentIndex(model->findData("POROUS_EQUILIBRIUM"));
        conduction->setCurrentIndex(conduction->findData("YES"));
        QVERIFY(conduction->isEnabled());
        mixing->setCurrentIndex(mixing->findData("GEOMETRIC"));
        layers->setValue(8);
        lateral->setChecked(true);
        surface->setCurrentIndex(surface->findData("FIXED"));
        surfaceValue->setText("12.75");
        deep->setCurrentIndex(deep->findData("FIXED_TEMP"));
        deepValue->setText("8.5");
        deepDepth->setValue(12.0);
        conductivity->setValue(.8);
        surfaceResistance->setValue(1.25);
        et->setCurrentIndex(et->findData("SENSIBLE_ONLY"));
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        auto option = [&](const char *key) {
            char value[128]{};
            if (swmm_gw_transport_option_get(engine.handle, key, value, sizeof value) != SWMM_OK)
                return QString();
            return QString::fromUtf8(value);
        };
        QCOMPARE(option("THERMAL_MODEL"), QString("POROUS_EQUILIBRIUM"));
        QCOMPARE(option("CONDUCTION"), QString("YES"));
        QCOMPARE(option("THERMAL_MIXING"), QString("GEOMETRIC"));
        QCOMPARE(option("THERMAL_LAYERS"), QString("8"));
        QCOMPARE(option("LATERAL_CONDUCTION"), QString("YES"));
        QCOMPARE(option("SURFACE_THERMAL_BC"), QString("FIXED 12.75"));
        QCOMPARE(option("DEEP_THERMAL_BC"), QString("FIXED_TEMP 8.5 DEPTH 12"));
        QCOMPARE(option("WATER_THERMAL_CONDUCTIVITY").toDouble(), .8);
        QCOMPARE(option("SURFACE_THERMAL_RESISTANCE").toDouble(), 1.25);
        QCOMPARE(option("SOIL_ET_HEAT"), QString("SENSIBLE_ONLY"));
    }

    /**
     * @brief Verify option form fields expose mnemonic buddies and accessible names, including
     * tables/state text.
     * @note At least nine combo/spin fields checked through QAccessible plus named dialog;
     * borrowed interfaces remain Qt-managed, no accessibility ownership transfer or model edits.
     */
    void optionsHaveAccessibleNamesAndKeyboardLabels()
    {
        Engine engine;
        QVERIFY(engine.handle);
        Mesh2DGroundwaterDialog dlg(engine.handle, nullptr, Mesh2DGroundwaterDialog::Page::Options);
        QVERIFY(!dlg.objectName().isEmpty());
        const auto forms = dlg.findChildren<QFormLayout *>();
        QVERIFY(!forms.isEmpty());
        int checked = 0;
        for (auto *form : forms)
            for (int row = 0; row < form->rowCount(); ++row) {
                // The field sits in a cell with its unit and its hint.
                const auto *item = form->itemAt(row, QFormLayout::LabelRole);
                auto *label = qobject_cast<QLabel *>(item ? item->widget() : nullptr);
                if (!label)
                    continue;
                auto *field = label->buddy();
                QVERIFY2(qobject_cast<QComboBox *>(field) ||
                             qobject_cast<QAbstractSpinBox *>(field) ||
                             qobject_cast<QLineEdit *>(field), // a value or a series name
                         qPrintable(label->text()));
                QVERIFY2(label->text().contains('&'), qPrintable(label->text()));
                auto *accessible = QAccessible::queryAccessibleInterface(field);
                QVERIFY(accessible);
                QVERIFY(!accessible->text(QAccessible::Name).isEmpty());
                ++checked;
            }
        QVERIFY(checked >= 9);
        for (auto *view : dlg.findChildren<QTableView *>()) {
            auto *accessible = QAccessible::queryAccessibleInterface(view);
            QVERIFY(accessible);
            QVERIFY(!accessible->text(QAccessible::Name).isEmpty());
        }
        auto *state = dlg.findChild<QPlainTextEdit *>();
        QVERIFY(state);
        QVERIFY(!QAccessible::queryAccessibleInterface(state)->text(QAccessible::Name).isEmpty());
    }

    /**
     * @brief Verify failed validation preserves visible editable draft and successful retry
     * accepts exactly once.
     * @note Conductive node with zero thickness refuses OK without writes/applied/accepted,
     * retains node/Kc; setting thickness 1 then succeeds with one of each signal and clears
     * dirty. Modal dismissal queued.
     */
    /**
     * @brief Phase 4 gate: Edge boundaries opened on selected edges judges them by the rules
     * Apply enforces, stages complete records (hydraulic row plus the concentration every
     * enabled species needs) only on the eligible ones, conserves a total split by length, and
     * Apply writes them as one undo step.
     * @note mini_2d with vertex 1 moved to x=20, so the two exterior edges of cell 1 differ in
     * length; files under workplans/artifacts/process-boundaries-phase4-2026-11-01/targets.
     */
    void targetEdgesStageCompleteRecordsOnEligibleEdges()
    {
        const QString root = QDir::currentPath() +
                             "/workplans/artifacts/process-boundaries-phase4-2026-11-01/targets";
        QDir().mkpath(root);
        QFile source(
            qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QDir::currentPath() + "/tests/gui/data") +
            "/mini_2d.inp");
        QVERIFY(source.open(QIODevice::ReadOnly));
        QByteArray deck = source.readAll();
        QVERIFY(deck.contains("10    0    10.5"));
        deck.replace("10    0    10.5", "20    0    10.5");
        QFile input(root + "/model.inp");
        QVERIFY(input.open(QIODevice::WriteOnly | QIODevice::Truncate));
        input.write(deck);
        input.close();
        Engine engine(false);
        QCOMPARE(swmm_engine_open(engine.handle, input.fileName().toUtf8().constData(), nullptr,
                                  nullptr, nullptr),
                 SWMM_OK);
        QCOMPARE(swmm_pollutant_add(engine.handle, "TSS", 0), SWMM_OK);

        // Eligibility equals what Apply accepts, edge by edge; before any aquifer row exists
        // every exterior edge is excluded as uncovered.
        using Row = Mesh2DAquiferBoundaryModel::Row;
        QList<QPair<int, int>> all;
        for (int cell = 0; cell < 2; ++cell)
            for (int edge = 0; edge < 3; ++edge)
                all.append({cell, edge});
        auto judged = Mesh2DAquiferBoundaryModel::eligibility(engine.handle, all);
        QCOMPARE(judged.eligible.size(), 0);
        QCOMPARE(judged.interior, 2);
        QCOMPARE(judged.uncovered, 4);
        QCOMPARE(swmm_gw2d_row_add(engine.handle, 0, "", -1, .001, 5, .4, .05, 1), SWMM_OK);
        judged = Mesh2DAquiferBoundaryModel::eligibility(engine.handle, all);
        QCOMPARE(judged.eligible.size(), 4);
        QCOMPARE(judged.interior, 2);
        for (const auto &edge : all) {
            Mesh2DAquiferBoundaryModel probe;
            QVERIFY(probe.load(engine.handle).isEmpty());
            probe.stageEdges({Row{edge.first, edge.second, {}, "FLOW", {}, 0.0}});
            QCOMPARE(probe.validateCommit(engine.handle).isEmpty(),
                     judged.eligible.contains(edge));
        }
        QCOMPARE(Mesh2DAquiferBoundaryModel::inflowSpecies(engine.handle), QStringList{"TSS"});

        // Opened on cell 0's three edges: two exterior, one interior.
        const QList<QPair<int, int>> target = {{0, 0}, {0, 1}, {0, 2}};
        Mesh2DGroundwaterDialog dlg(engine.handle, nullptr,
                                    Mesh2DGroundwaterDialog::Page::EdgeBoundaries);
        QUndoStack undo;
        dlg.setNodeUndoStack(&undo, [] { return true; }, {});
        dlg.setTargetEdges(target);
        auto *summary = dlg.findChild<QLabel *>("gwBoundaryTargetSummary");
        auto *setFor = dlg.findChild<QPushButton *>("gwBoundarySetForTargets");
        QVERIFY(summary && setFor);
        QVERIFY2(summary->text().startsWith("Selected edges: 3. Can take an aquifer boundary: 2."),
                 qPrintable(summary->text()));
        QVERIFY2(summary->text().contains("Excluded: 1 interior."), qPrintable(summary->text()));
        QVERIFY(setFor->isEnabled());
        dlg.resize(980, 520);
        dlg.show();
        QTest::qWait(20);
        reviewCapture(&dlg, QStringLiteral("edge-boundaries-targeted"));

        QString preview;
        bool okWithoutConcentration = true;
        QTimer::singleShot(0, &dlg, [&] {
            auto *ask = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(ask && ask->objectName() == "gwBoundarySetDialog");
            const auto close = qScopeGuard([ask] {
                if (ask->isVisible())
                    ask->reject();
            });
            auto *kind = ask->findChild<QComboBox *>("gwBoundarySetKind");
            kind->setCurrentIndex(kind->findData("FLOW"));
            ask->findChild<QDoubleSpinBox *>("gwBoundarySetValue")->setValue(0.6);
            auto *split = ask->findChild<QComboBox *>("gwBoundarySetDistribution");
            split->setCurrentIndex(split->findData("SPLIT"));
            auto *ok = ask->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
            // Inflow carries TSS: no implicit zero concentration.
            okWithoutConcentration = ok->isEnabled();
            ask->findChild<QLineEdit *>("gwBoundarySetConc:TSS")->setText("3");
            preview = ask->findChild<QLabel *>("gwBoundarySetPreview")->text();
            reviewCapture(ask, QStringLiteral("edge-boundaries-set-for-eligible"));
            ok->click();
        });
        setFor->click();
        QVERIFY(!okWithoutConcentration);
        QVERIFY2(preview.contains("Total 0.6 m³/s"), qPrintable(preview));

        auto *model = dlg.findChild<Mesh2DAquiferBoundaryModel *>("gwBoundaryModel");
        QVERIFY(model);
        QCOMPARE(model->rowCount(), 4); // two water rows, two TSS concentrations
        QCOMPARE(swmm_gw2d_boundary_count(engine.handle), 0); // staged, not written
        QTest::qWait(20);
        reviewCapture(&dlg, QStringLiteral("edge-boundaries-staged"));
        // Cell 0: edge 0 runs (20,0)-(10,10), edge 2 runs (0,0)-(20,0).
        const double l0 = std::hypot(10.0, 10.0), l2 = 20.0;
        dlg.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(swmm_gw2d_boundary_count(engine.handle), 2);
        QCOMPARE(swmm_gw_boundary_quality_count(engine.handle), 2);
        double total = 0;
        for (int i = 0; i < 2; ++i) {
            SWMM_GwBoundary b{};
            char series[64]{};
            QCOMPARE(swmm_gw2d_boundary_get(engine.handle, i, &b, series, sizeof series), SWMM_OK);
            QCOMPARE(b.cell, 0);
            QCOMPARE(b.kind, int(SWMM_GW2D_BOUNDARY_FLOW));
            QVERIFY(b.edge == 0 || b.edge == 2);
            QVERIFY(qAbs(b.value - 0.6 * (b.edge == 0 ? l0 : l2) / (l0 + l2)) < 1e-12);
            total += b.value;
        }
        QVERIFY(qAbs(total - 0.6) < 1e-12);
        QCOMPARE(undo.count(), 1);
        undo.undo();
        QCOMPARE(swmm_gw2d_boundary_count(engine.handle), 0);
        QCOMPARE(swmm_gw_boundary_quality_count(engine.handle), 0);
    }

    /**
     * @brief Process lock (plan §5, Phase 4): with [2D_OPTIONS] GROUNDWATER NO the editor opens
     * read-only with the reason; AUTO stays editable; switching off after a draft refuses
     * Apply, keeps the draft and writes nothing.
     */
    void switchedOffGroundwaterIsReadOnlyAndRefusesStaleApply()
    {
        Engine engine;
        QVERIFY(engine.handle);
        QCOMPARE(swmm_node_add(engine.handle, "DraftNode", SWMM_NODE_JUNCTION), SWMM_OK);
        const QString reason = QStringLiteral("2D groundwater is off.");
        const auto bannerSays = [&reason](const QDialog &dlg) {
            for (auto *label : dlg.findChildren<QLabel *>())
                if (label->text().startsWith(reason))
                    return true;
            return false;
        };
        QCOMPARE(swmm_options_set_ext(engine.handle, "GROUNDWATER", "NO"), SWMM_OK);
        {
            Mesh2DGroundwaterDialog dlg(engine.handle, nullptr,
                                        Mesh2DGroundwaterDialog::Page::NodeBeds);
            QCOMPARE(dlg.findChild<QDialogButtonBox *>()->standardButtons(),
                     QDialogButtonBox::Close);
            QVERIFY(bannerSays(dlg));
            dlg.resize(980, 520);
            dlg.show();
            QTest::qWait(20);
            reviewCapture(&dlg, QStringLiteral("aquifer-editor-locked"));
        }
        QCOMPARE(swmm_options_set_ext(engine.handle, "GROUNDWATER", "AUTO"), SWMM_OK);
        Mesh2DGroundwaterDialog dlg(engine.handle);
        auto *buttons = dlg.findChild<QDialogButtonBox *>();
        QVERIFY(buttons->button(QDialogButtonBox::Apply));
        QVERIFY(!bannerSays(dlg));
        auto *nodes = dlg.findChild<Mesh2DAquiferNodeModel *>();
        QVERIFY(nodes);
        const int row = nodes->appendRow(QStringLiteral("DraftNode"), 0);
        QVERIFY(nodes->setData(nodes->index(row, Mesh2DAquiferNodeModel::ColKc), 1.0));
        QVERIFY(nodes->setData(nodes->index(row, Mesh2DAquiferNodeModel::ColDc), 1.0));
        QSignalSpy writes(&dlg, &Mesh2DGroundwaterDialog::changesMayHaveBeenApplied);
        QCOMPARE(swmm_options_set_ext(engine.handle, "GROUNDWATER", "NO"), SWMM_OK);
        dlg.show();
        QString warning;
        QTimer::singleShot(0, &dlg, [&dlg, &warning] {
            if (auto *message = dlg.findChild<QMessageBox *>()) {
                warning = message->text();
                message->accept();
            }
        });
        buttons->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(writes.count(), 0);
        QVERIFY2(warning.startsWith(reason), qPrintable(warning));
        QVERIFY(nodes->isDirty());
        int beds = -1;
        QCOMPARE(swmm_gw2d_node_count(engine.handle, &beds), SWMM_OK);
        QCOMPARE(beds, 0);
        QCOMPARE(swmm_options_set_ext(engine.handle, "GROUNDWATER", "AUTO"), SWMM_OK);
        buttons->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(writes.count(), 1);
        QVERIFY(!nodes->isDirty());
    }

    void failedOkKeepsDialogAndDraftOpen()
    {
        Engine engine;
        QVERIFY(engine.handle);
        QCOMPARE(swmm_node_add(engine.handle, "DraftNode", SWMM_NODE_JUNCTION), SWMM_OK);
        Mesh2DGroundwaterDialog dlg(engine.handle);
        auto *nodes = dlg.findChild<Mesh2DAquiferNodeModel *>();
        QVERIFY(nodes);
        const int row = nodes->appendRow(QStringLiteral("DraftNode"), 0);
        QVERIFY(nodes->setData(nodes->index(row, Mesh2DAquiferNodeModel::ColKc), 1.0));
        // A conductive bed with zero thickness is rejected by the real engine.
        QSignalSpy writes(&dlg, &Mesh2DGroundwaterDialog::changesMayHaveBeenApplied);
        QSignalSpy accepted(&dlg, &QDialog::accepted);
        QSignalSpy applied(&dlg, &Mesh2DGroundwaterDialog::applied);
        dlg.show();
        QTimer::singleShot(0, &dlg, [&dlg] {
            if (auto *message = dlg.findChild<QMessageBox *>())
                message->accept();
        });
        dlg.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        QCOMPARE(accepted.count(), 0);
        QVERIFY(dlg.isVisible());
        QCOMPARE(applied.count(), 0);
        QCOMPARE(writes.count(), 0);
        QVERIFY(nodes->isDirty());
        QCOMPARE(nodes->index(row, Mesh2DAquiferNodeModel::ColNode).data().toString(),
                 QStringLiteral("DraftNode"));
        QCOMPARE(nodes->index(row, Mesh2DAquiferNodeModel::ColKc).data().toDouble(), 1.0);
        QVERIFY(nodes->setData(nodes->index(row, Mesh2DAquiferNodeModel::ColDc), 1.0));
        dlg.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        QCOMPARE(accepted.count(), 1);
        QCOMPARE(applied.count(), 1);
        QCOMPARE(writes.count(), 1);
        QVERIFY(!nodes->isDirty());
    }

    /**
     * @brief Verify hydraulic boundary supply requires explicit chemistry and transaction
     * snapshots restore both tables.
     * @note Copies mini_2d to owned gui_edges output, adds TSS/aquifer, flow .001 alone refuses,
     * concentration 3 permits commit and saved.inp write. Restore removes boundaries, recommit
     * succeeds; interior edge refuses, external flow .002 causes stale-snapshot refusal.
     * Original fixture read-only, no simulation.
     */
    void groundwaterEdgesValidateComposeSaveAndUndo()
    {
        const QString root = QDir::currentPath() +
                             "/workplans/artifacts/gw_transport_completion_2026-10-19/gui_edges";
        QDir().mkpath(root);
        QFile source(
            qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QDir::currentPath() + "/tests/gui/data") +
            "/mini_2d.inp");
        QVERIFY(source.open(QIODevice::ReadOnly));
        QFile input(root + "/model.inp");
        QVERIFY(input.open(QIODevice::WriteOnly));
        input.write(source.readAll());
        input.close();
        Engine engine(false);
        QCOMPARE(swmm_engine_open(engine.handle, input.fileName().toUtf8().constData(), nullptr,
                                  nullptr, nullptr),
                 SWMM_OK);
        QCOMPARE(swmm_pollutant_add(engine.handle, "TSS", 0), SWMM_OK);
        QCOMPARE(swmm_gw2d_row_add(engine.handle, 0, "", -1, .001, 5, .4, .05, 1), SWMM_OK);
        Mesh2DAquiferBoundaryModel model;
        QVERIFY(model.load(engine.handle).isEmpty());
        model.addHydraulic();
        QVERIFY(model.setData(model.index(0, Mesh2DAquiferBoundaryModel::Value), .001));
        QVERIFY(!model.validateCommit(engine.handle)
                     .isEmpty()); // no implicit zero-concentration supply
        model.addChemistry();
        QVERIFY(model.setData(model.index(1, Mesh2DAquiferBoundaryModel::Species), "TSS"));
        QVERIFY(model.setData(model.index(1, Mesh2DAquiferBoundaryModel::Value), 3.));
        QVERIFY2(model.validateCommit(engine.handle).isEmpty(),
                 qPrintable(model.validateCommit(engine.handle)));
        auto transaction = model.transactionCopy();
        const auto saved = model.commit(engine.handle, false);
        QVERIFY2(saved.isEmpty(), qPrintable(saved));
        QCOMPARE(swmm_gw2d_boundary_count(engine.handle), 1);
        QCOMPARE(swmm_gw_boundary_quality_count(engine.handle), 1);
        QCOMPARE(swmm_model_write(engine.handle, (root + "/saved.inp").toUtf8().constData()),
                 SWMM_OK);
        QVERIFY(transaction->restoreLoaded(engine.handle).isEmpty());
        QCOMPARE(swmm_gw2d_boundary_count(engine.handle), 0);
        QVERIFY(transaction->commit(engine.handle, false).isEmpty());
        model.acceptChanges();
        QVERIFY(model.setData(model.index(0, Mesh2DAquiferBoundaryModel::Edge), 1));
        QVERIFY(model.validateCommit(engine.handle).contains("exterior"));
        // A later editor cannot replace a changed hydraulic/chemical snapshot.
        const SWMM_GwBoundary changed{0, 0, SWMM_GW2D_BOUNDARY_FLOW, .002};
        QCOMPARE(swmm_gw2d_boundary_set(engine.handle, &changed, ""), SWMM_OK);
        QVERIFY(model.validateCommit(engine.handle).contains("outside"));
    }

    /**
     * @brief Verify node-bed commit/restore preserves exchange opt-out and AUTO location and
     * detects external flag edits.
     * @note One disabled row and one area edit, flags locate 1/exchange 0/automatic 0 retained;
     * restore area 4. Later external exchange enable blocks pending area 8, preserves external
     * flag and original area.
     */
    void nodeBedApplyAndRestorePreserveOptOutAndAutoLocation()
    {
        Engine engine;
        QCOMPARE(swmm_node_add(engine.handle, "Disabled", SWMM_NODE_JUNCTION), SWMM_OK);
        QCOMPARE(swmm_node_add(engine.handle, "Edited", SWMM_NODE_JUNCTION), SWMM_OK);
        QCOMPARE(swmm_gw2d_node_add(engine.handle, "Disabled", -1, 0, 0, 0), SWMM_OK);
        QCOMPARE(swmm_gw2d_node_set_exchange(engine.handle, 0, 0), SWMM_OK);
        QCOMPARE(swmm_gw2d_node_add(engine.handle, "Edited", 2, 3, 1, 4), SWMM_OK);
        Mesh2DAquiferNodeModel model;
        model.load(engine.handle);
        QCOMPARE(model.index(0, Mesh2DAquiferNodeModel::ColCell).data().toString(),
                 QStringLiteral("AUTO"));
        QCOMPARE(
            model.index(0, Mesh2DAquiferNodeModel::ColExchange).data(Qt::CheckStateRole).toInt(),
            int(Qt::Unchecked));
        QVERIFY(model.setData(model.index(1, Mesh2DAquiferNodeModel::ColArea), 7.));
        QVERIFY(model.commit(engine.handle, false).isEmpty());
        int locate = 0, exchange = 1, automatic = 1;
        QCOMPARE(swmm_gw2d_node_get_flags(engine.handle, 0, &locate, &exchange, &automatic),
                 SWMM_OK);
        QCOMPARE(locate, 1);
        QCOMPARE(exchange, 0);
        QCOMPARE(automatic, 0);
        QVERIFY(model.restoreLoaded(engine.handle).isEmpty());
        double area = 0;
        swmm_gw2d_node_get(engine.handle, 1, nullptr, 0, nullptr, nullptr, nullptr, &area);
        QCOMPARE(area, 4.);
        swmm_gw2d_node_get_flags(engine.handle, 0, &locate, &exchange, &automatic);
        QCOMPARE(exchange, 0);
        model.load(engine.handle);
        QVERIFY(model.setData(model.index(1, Mesh2DAquiferNodeModel::ColArea), 8.));
        QCOMPARE(swmm_gw2d_node_set_exchange(engine.handle, 0, 1), SWMM_OK);
        QVERIFY(!model.commit(engine.handle).isEmpty());
        swmm_gw2d_node_get(engine.handle, 1, nullptr, 0, nullptr, nullptr, nullptr, &area);
        QCOMPARE(area, 4.);
        swmm_gw2d_node_get_flags(engine.handle, 0, &locate, &exchange, &automatic);
        QCOMPARE(exchange, 1);
    }

    /**
     * @brief Verify Space toggles only the node-bed draft and responsive layouts retain
     * reviewable controls.
     * @note Live native exchange stays 1 while draft unchecked; screenshots
     * node-beds-560/1200.png under configured/fallback review output, reject retains native flag
     * 1. GUI paint/events required.
     */
    void nodeBedCheckboxSupportsKeyboardAndReviewedLayouts()
    {
        Engine engine;
        QCOMPARE(swmm_node_add(engine.handle, "ReviewNode", SWMM_NODE_JUNCTION), SWMM_OK);
        QCOMPARE(swmm_gw2d_node_add(engine.handle, "ReviewNode", -1, 0, 0, 0), SWMM_OK);
        Mesh2DGroundwaterDialog dialog(engine.handle);
        auto *model = dialog.findChild<Mesh2DAquiferNodeModel *>();
        QTableView *view = nullptr;
        for (auto *v : dialog.findChildren<QTableView *>())
            if (v->model() == model)
                view = v;
        QVERIFY(view);
        QVERIFY(openTab(dialog, "Node beds"));
        dialog.show();
        view->setFocus();
        view->setCurrentIndex(model->index(0, Mesh2DAquiferNodeModel::ColExchange));
        QTest::keyClick(view, Qt::Key_Space);
        QCOMPARE(
            model->index(0, Mesh2DAquiferNodeModel::ColExchange).data(Qt::CheckStateRole).toInt(),
            int(Qt::Unchecked));
        int exchange = 0;
        swmm_gw2d_node_get_flags(engine.handle, 0, nullptr, &exchange, nullptr);
        QCOMPARE(exchange, 1);
        const auto output = qEnvironmentVariable("SWMMVIS_GROUNDWATER_DIALOG_TEST_OUTPUT",
                                                 QFileInfo(QString::fromUtf8(__FILE__))
                                                     .absoluteDir()
                                                     .filePath("../../tests/output/r5_node_beds"));
        QVERIFY(QDir().mkpath(output));
        for (int width : {560, 1200}) {
            dialog.resize(width, 620);
            QCoreApplication::processEvents();
            QVERIFY(dialog.grab().save(
                QDir(output).filePath(QStringLiteral("node-beds-%1.png").arg(width))));
        }
        dialog.reject();
        swmm_gw2d_node_get_flags(engine.handle, 0, nullptr, &exchange, nullptr);
        QCOMPARE(exchange, 1);
    }

    /**
     * @brief Verify node-bed drafts reject unknown and case-insensitive duplicate node IDs
     * without clearing originals.
     * @note Existing Known row survives Missing/known commits, count 1; infinite area edit
     * refuses locally. In-memory engine only, no saved model writes.
     */
    void nodeBedRejectsUnknownAndDuplicateNamesAtomically()
    {
        Engine engine;
        QCOMPARE(swmm_node_add(engine.handle, "Known", SWMM_NODE_JUNCTION), SWMM_OK);
        QCOMPARE(swmm_gw2d_node_add(engine.handle, "Known", 0, 0, 0, 0), SWMM_OK);
        Mesh2DAquiferNodeModel model;
        model.load(engine.handle);
        const int row = model.appendRow("Missing", 1);
        QVERIFY(!model.commit(engine.handle).isEmpty());
        QVERIFY(model.setData(model.index(row, Mesh2DAquiferNodeModel::ColNode), "known"));
        QVERIFY(!model.commit(engine.handle).isEmpty());
        int count = 0;
        swmm_gw2d_node_count(engine.handle, &count);
        QCOMPARE(count, 1);
        QVERIFY(!model.setData(model.index(0, Mesh2DAquiferNodeModel::ColArea),
                               std::numeric_limits<double>::infinity()));
    }

    /**
     * @brief Verify Escape rejects a shown aquifer draft without emitting applied or creating
     * native rows.
     * @note One local appended row, one rejected signal, native count remains 0. No external
     * state persistence.
     */
    void escapeDiscardsUnappliedRows()
    {
        Engine engine;
        QVERIFY(engine.handle);
        Mesh2DGroundwaterDialog dlg(engine.handle);
        auto *aquifer = dlg.findChild<Mesh2DAquiferModel *>();
        aquifer->appendRow();
        QSignalSpy rejected(&dlg, &QDialog::rejected);
        QSignalSpy applied(&dlg, &Mesh2DGroundwaterDialog::applied);
        dlg.show();
        QTest::keyClick(&dlg, Qt::Key_Escape);
        QCOMPARE(rejected.count(), 1);
        QCOMPARE(applied.count(), 0);
        int count = -1;
        QCOMPARE(swmm_gw2d_row_count(engine.handle, &count), SWMM_OK);
        QCOMPARE(count, 0);
    }

    /**
     * @brief Verify Apply commits while keeping dialog open and subsequent unchanged OK accepts
     * without duplicate applied signal.
     * @note Appended aquifer creates one native row/one applied, clean model; OK accepted once,
     * applied still 1.
     */
    void applyKeepsDialogOpenAndOkAcceptsSuccessfulChanges()
    {
        Engine engine;
        QVERIFY(engine.handle);
        Mesh2DGroundwaterDialog dlg(engine.handle);
        auto *aquifer = dlg.findChild<Mesh2DAquiferModel *>();
        QVERIFY(aquifer);
        aquifer->appendRow();
        auto *buttons = dlg.findChild<QDialogButtonBox *>();
        QVERIFY(buttons);
        QSignalSpy accepted(&dlg, &QDialog::accepted);
        QSignalSpy applied(&dlg, &Mesh2DGroundwaterDialog::applied);
        dlg.show();
        buttons->button(QDialogButtonBox::Apply)->click();
        QVERIFY(dlg.isVisible());
        QCOMPARE(accepted.count(), 0);
        QCOMPARE(applied.count(), 1);
        QVERIFY(!aquifer->isDirty());
        int count = 0;
        QCOMPARE(swmm_gw2d_row_count(engine.handle, &count), SWMM_OK);
        QCOMPARE(count, 1);
        buttons->button(QDialogButtonBox::Ok)->click();
        QCOMPARE(accepted.count(), 1);
        QCOMPARE(applied.count(), 1);
    }

    /**
     * @brief Verify add/remove row buttons cannot hijack Enter as automatic dialog default
     * actions.
     * @note All nonstandard QPushButtons have autoDefault false; standard button behavior
     * outside this assertion.
     */
    void rowActionsCannotBecomeEnterDefault()
    {
        Engine engine;
        QVERIFY(engine.handle);
        Mesh2DGroundwaterDialog dlg(engine.handle);
        auto *buttons = dlg.findChild<QDialogButtonBox *>();
        for (auto *button : dlg.findChildren<QPushButton *>()) {
            if (buttons->standardButton(button) != QDialogButtonBox::NoButton)
                continue;
            QVERIFY2(!button->autoDefault(), qPrintable(button->text()));
        }
    }

    /*! With no engine there is nowhere to write, so every input stays off. */
    void allInputsAreDisabledWithoutAnEngine()
    {
        Mesh2DGroundwaterDialog dlg(nullptr);
        const auto spins = dlg.findChildren<QAbstractSpinBox *>();
        QVERIFY2(!spins.isEmpty(), "expected the parameter fields to exist");
        for (QAbstractSpinBox *s : spins)
            QVERIFY2(!s->isEnabled(),
                     qPrintable(QStringLiteral("spin box '%1' is editable").arg(s->objectName())));

        const auto combos = dlg.findChildren<QComboBox *>();
        QVERIFY2(!combos.isEmpty(), "expected the model/closure selectors");
        for (QComboBox *c : combos)
            QVERIFY2(!c->isEnabled(),
                     qPrintable(QStringLiteral("combo '%1' is editable").arg(c->objectName())));
    }

    /**
     * @brief Phase 3a: the source, transport-row and conduit-link tabs and NODE_ENROLMENT apply
     * through the dialog's one Apply, and the thermal-only view hides the new tabs.
     * @note Building engine without a mesh; warnings are dismissed so a refusal fails rather
     * than blocks.
     */
    void transportRowTabsAndNodeEnrolmentApply()
    {
        Engine engine;
        QVERIFY(engine.handle);
        Mesh2DGroundwaterDialog dialog(engine.handle);
        // Every page belongs to exactly one of the three windows.
        QStringList shown;
        for (const auto part :
             {Mesh2DGroundwaterDialog::Part::Settings, Mesh2DGroundwaterDialog::Part::State,
              Mesh2DGroundwaterDialog::Part::Tables}) {
            dialog.showPart(part);
            shown << visibleTabs(dialog);
        }
        QCOMPARE(shown.size(), dialog.findChild<QTabWidget *>()->count());
        QCOMPARE(QSet<QString>(shown.cbegin(), shown.cend()).size(), shown.size());
        QCOMPARE(visibleTabs(dialog),
                 (QStringList{"Zones", "Concentrations", "Wells", "Edge boundaries", "Node beds",
                              "Conduit links", "Sorption and decay", "Transport parameters"}));

        auto *enrolment = dialog.findChild<QComboBox *>(QStringLiteral("gwNodeEnrolment"));
        QVERIFY(enrolment);
        QCOMPARE(enrolment->currentData().toString(), QStringLiteral("AUTO"));
        enrolment->setCurrentIndex(enrolment->findData(QStringLiteral("ROWS")));
        auto *params = dialog.findChild<openswmmvis::ui::Mesh2DSectionRowModel *>(
            QStringLiteral("gwTransportParams"));
        QVERIFY(params);
        params->appendRow();
        auto *sources = dialog.findChild<openswmmvis::ui::Mesh2DGwSourceModel *>(
            QStringLiteral("gwSources"));
        QVERIFY(sources);
        sources->appendSource();

        QTimer dismiss;
        connect(&dismiss, &QTimer::timeout, [] {
            for (auto *w : QApplication::topLevelWidgets())
                if (auto *m = qobject_cast<QMessageBox *>(w))
                    m->reject();
        });
        dismiss.start(20);
        QSignalSpy applied(&dialog, &Mesh2DGroundwaterDialog::applied);
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(applied.count(), 1);
        char value[32]{};
        QCOMPARE(swmm_gw2d_option_get(engine.handle, "NODE_ENROLMENT", value, sizeof value),
                 SWMM_OK);
        QCOMPARE(QString::fromUtf8(value), QStringLiteral("ROWS"));
        QCOMPARE(swmm_gw_params_count(engine.handle), 1);
        QCOMPARE(swmm_gw_source_count(engine.handle), 1);
        QVERIFY(!params->isDirty());
        QVERIFY(!sources->isDirty());
    }

    /*! Each toolbar entry opens the dialog on its own page. Asserted by tab
     *  TEXT: the Page enum and the tab order are deliberately independent
     *  (Options is built first but is not the default page), so comparing
     *  indices here would only re-state the switch it is meant to check. */
    void opensOnTheRequestedPage()
    {
        Mesh2DGroundwaterDialog params(nullptr, nullptr,
                                       Mesh2DGroundwaterDialog::Page::AquiferProperties);
        auto *tabsA = params.findChild<QTabWidget *>();
        QVERIFY(tabsA);
        QCOMPARE(tabsA->tabText(tabsA->currentIndex()), QStringLiteral("Zones"));
        QCOMPARE(params.windowTitle(), QStringLiteral("Groundwater Tables (experimental)"));

        Mesh2DGroundwaterDialog state(nullptr, nullptr, Mesh2DGroundwaterDialog::Page::State);
        auto *tabsB = state.findChild<QTabWidget *>();
        QVERIFY(tabsB);
        QCOMPARE(tabsB->tabText(tabsB->currentIndex()), QStringLiteral("State"));
        QCOMPARE(visibleTabs(state), QStringList{"State"});
        QCOMPARE(state.windowTitle(), QStringLiteral("Groundwater State (experimental)"));

        Mesh2DGroundwaterDialog beds(nullptr, nullptr, Mesh2DGroundwaterDialog::Page::NodeBeds);
        auto *tabsC = beds.findChild<QTabWidget *>();
        QCOMPARE(tabsC->tabText(tabsC->currentIndex()), QStringLiteral("Node beds"));
        Mesh2DGroundwaterDialog settings(nullptr, nullptr, Mesh2DGroundwaterDialog::Page::Options);
        auto *tabsD = settings.findChild<QTabWidget *>();
        QCOMPARE(tabsD->tabText(tabsD->currentIndex()), QStringLiteral("Soil and flow"));
        QCOMPARE(settings.windowTitle(),
                 QStringLiteral("Groundwater Model Settings (experimental)"));
    }

    /*! The vocabularies are the engine's enums in the engine's order — they go
     *  out as INP tokens and come back as indices, so a reordering here would
     *  silently re-label every existing aquifer row. */
    void vocabulariesMatchTheEngineEnums()
    {
        // openswmm_gw2d.h: RUSSO 0, GARDNER 1, BROOKS_COREY 2, VAN_GENUCHTEN 3.
        QCOMPARE(Mesh2DGroundwaterDialog::soilModelTokens(),
                 (QStringList{QStringLiteral("RUSSO"), QStringLiteral("GARDNER"),
                              QStringLiteral("BROOKS_COREY"), QStringLiteral("VAN_GENUCHTEN")}));
        // openswmm_gw2d.h: AUTO -1, CLOSED_FORM 0, ENSLAVED 1, SIGMA 2. AUTO
        // leads the list because it is the sentinel the engine resolves.
        QCOMPARE(Mesh2DGroundwaterDialog::closureTokens(),
                 (QStringList{QStringLiteral("AUTO"), QStringLiteral("CLOSED_FORM"),
                              QStringLiteral("ENSLAVED"), QStringLiteral("SIGMA")}));
    }

    /**
     * @brief Verify the settings list names every settings page, follows and drives the shown page,
     * and leaves the tables window to its tab row.
     */
    void settingsPagesAreChosenFromTheList()
    {
        Engine engine;
        Mesh2DGroundwaterDialog dialog(engine.handle, nullptr,
                                       Mesh2DGroundwaterDialog::Page::Options);
        auto *list = dialog.findChild<QListWidget *>("gwSettingsPages");
        auto *tabs = dialog.findChild<QTabWidget *>();
        QVERIFY(list && tabs);
        QStringList titles;
        for (int i = 0; i < list->count(); ++i)
            titles << list->item(i)->text();
        QCOMPARE(titles, visibleTabs(dialog));
        QVERIFY(!list->isHidden());
        QVERIFY(tabs->findChild<QTabBar *>()->isHidden());

        list->setCurrentRow(2);
        QCOMPARE(tabs->tabText(tabs->currentIndex()), titles[2]);
        QVERIFY(openTab(dialog, titles[1]));
        QCOMPARE(list->currentRow(), 1);
        reviewCapture(&dialog, "groundwater_settings");

        dialog.showPart(Mesh2DGroundwaterDialog::Part::Tables);
        QVERIFY(list->isHidden());
        QVERIFY(!tabs->findChild<QTabBar *>()->isHidden());
        reviewCapture(&dialog, "groundwater_tables");
    }

    /**
     * @brief Verify choices show names but write the INP tokens, a label dims with its field, and
     * numbers show no trailing zeros.
     */
    void settingsShowNamesAndWriteTokens()
    {
        Engine engine;
        Mesh2DGroundwaterDialog dialog(engine.handle, nullptr,
                                       Mesh2DGroundwaterDialog::Page::Options);
        const auto labelOf = [&dialog](const QWidget *field) -> QLabel * {
            for (auto *label : dialog.findChildren<QLabel *>())
                if (label->buddy() == field)
                    return label;
            return nullptr;
        };
        auto *closure = dialog.findChild<QComboBox *>("gwClosure");
        QCOMPARE(labelOf(closure)->text().remove('&'), QString("Unsaturated zone"));
        QCOMPARE(labelOf(dialog.findChild<QComboBox *>("gwMode"))->text().remove('&'),
                 QString("Aquifer cells"));
        closure->setCurrentIndex(closure->findText("Soil layers"));
        QCOMPARE(closure->currentData().toString(), QString("SIGMA"));
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        char value[80]{};
        QCOMPARE(swmm_gw2d_option_get(engine.handle, "CLOSURE", value, sizeof value), SWMM_OK);
        QCOMPARE(QString::fromUtf8(value), QString("SIGMA"));

        auto *safety = dialog.findChild<QDoubleSpinBox *>("gwTransport_C_DIFF");
        auto *dispersion = dialog.findChild<QCheckBox *>("gwTransport_DISPERSION");
        for (const bool on : {true, false}) {
            dispersion->setChecked(on);
            QCOMPARE(labelOf(safety)->isEnabled(), on);
        }
        safety->setValue(0.5);
        QCOMPARE(safety->text(), QString("0.5").replace('.', safety->locale().decimalPoint()));
    }

    /**
     * @brief Verify the tables window offers Close alone until a row is staged, then Apply, Cancel
     * and OK, and Close again once the rows are applied.
     */
    void tablesFooterFollowsStagedRows()
    {
        Engine engine;
        Mesh2DGroundwaterDialog dialog(engine.handle);
        auto *buttons = dialog.findChild<QDialogButtonBox *>();
        auto *ok = buttons->button(QDialogButtonBox::Ok);
        auto *apply = buttons->button(QDialogButtonBox::Apply);
        auto *close = buttons->button(QDialogButtonBox::Cancel);
        QVERIFY(ok->isHidden() && apply->isHidden());
        QCOMPARE(close->text(), QString("Close"));
        QVERIFY(close->isDefault());

        dialog.findChild<Mesh2DAquiferModel *>()->appendRow();
        QTRY_VERIFY(!apply->isHidden());
        QVERIFY(!ok->isHidden());
        QCOMPARE(close->text(), QString("Cancel"));
        QVERIFY(ok->isDefault());
        int count = -1;
        QCOMPARE(swmm_gw2d_row_count(engine.handle, &count), SWMM_OK);
        QCOMPARE(count, 0); // staged, not written

        QTimer dismiss;
        connect(&dismiss, &QTimer::timeout, [] {
            for (auto *w : QApplication::topLevelWidgets())
                if (auto *m = qobject_cast<QMessageBox *>(w))
                    m->accept();
        });
        dismiss.start(20);
        apply->click();
        QCOMPARE(swmm_gw2d_row_count(engine.handle, &count), SWMM_OK);
        QCOMPARE(count, 1);
        QTRY_VERIFY(apply->isHidden());
        QCOMPARE(close->text(), QString("Close"));
        QVERIFY(close->isDefault());

        dialog.showPart(Mesh2DGroundwaterDialog::Part::Settings);
        QVERIFY(!apply->isHidden());
        QVERIFY(ok->isDefault());
    }

    /**
     * @brief Verify Show on Map appears once a host listens and sends the cells or nodes of the
     * selected rows.
     */
    void showOnMapSendsTheSelectedRows()
    {
        const QString mesh =
            qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QDir::currentPath() + "/tests/gui/data") +
            "/mini_2d.inp";
        Engine engine(false);
        QCOMPARE(swmm_engine_open(engine.handle, mesh.toUtf8().constData(), nullptr, nullptr,
                                  nullptr),
                 SWMM_OK);
        Mesh2DGroundwaterDialog dialog(engine.handle);
        auto *zones = dialog.findChild<QPushButton *>("gwZonesTableShowOnMap");
        auto *beds = dialog.findChild<QPushButton *>("gwNodeBedsTableShowOnMap");
        QVERIFY(zones && beds);
        QVERIFY(zones->isHidden() && beds->isHidden());
        QSignalSpy asked(&dialog, &Mesh2DGroundwaterDialog::showOnMapRequested);
        QVERIFY(!zones->isHidden() && !beds->isHidden());
        QVERIFY(!zones->isEnabled()); // nothing selected

        auto *aquifer = dialog.findChild<Mesh2DAquiferModel *>();
        auto *zoneView = dialog.findChild<QTableView *>("gwZonesTable");
        zoneView->selectRow(aquifer->appendRow());
        QVERIFY(zones->isEnabled());
        zones->click();
        QCOMPARE(asked.count(), 1);
        QCOMPARE(asked.last().at(0).value<QList<int>>(), (QList<int>{0, 1})); // all cells

        QVERIFY(aquifer->setData(aquifer->index(0, Mesh2DAquiferModel::ColScope),
                                 SWMM_GW2D_SCOPE_CELL));
        QVERIFY(aquifer->setData(aquifer->index(0, Mesh2DAquiferModel::ColTarget), 2));
        zones->click();
        QCOMPARE(asked.last().at(0).value<QList<int>>(), QList<int>{1});

        auto *nodes = dialog.findChild<Mesh2DAquiferNodeModel *>();
        dialog.findChild<QTableView *>("gwNodeBedsTable")->selectRow(nodes->appendRow("J1", 0));
        beds->click();
        QCOMPARE(asked.last().at(1).toStringList(), QStringList{"J1"});
    }

    /**
     * @brief Verify rows pasted from a spreadsheet are staged in the zones table, and that the line
     * saying so is shown only while the tables can be edited.
     */
    void zonesPasteFromASpreadsheet()
    {
        Mesh2DGroundwaterDialog closed(nullptr);
        QVERIFY(closed.findChild<QLabel *>("gwZonesTableClipboardHint")->isHidden());

        Engine engine;
        Mesh2DGroundwaterDialog dialog(engine.handle);
        QVERIFY(!dialog.findChild<QLabel *>("gwZonesTableClipboardHint")->isHidden());
        auto *view = dialog.findChild<QTableView *>("gwZonesTable");
        dialog.show();
        dialog.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&dialog));
        view->setFocus();
        QApplication::clipboard()->setText("Cell\t2\t0.002\t4\nTag\tClay\t0.003\t6");
        QTest::keySequence(view, QKeySequence::Paste);
        const auto *model = dialog.findChild<Mesh2DAquiferModel *>();
        QCOMPARE(model->rowCount(), 2);
        const auto at = [model](int row, int column) {
            return model->index(row, column).data().toString();
        };
        QCOMPARE(at(0, Mesh2DAquiferModel::ColTarget), QString("2"));
        QCOMPARE(at(0, Mesh2DAquiferModel::ColKs).toDouble(), .002);
        QCOMPARE(at(1, Mesh2DAquiferModel::ColTarget), QString("Clay"));
        QCOMPARE(at(1, Mesh2DAquiferModel::ColZs).toDouble(), 6.);
        int count = -1;
        QCOMPARE(swmm_gw2d_row_count(engine.handle, &count), SWMM_OK);
        QCOMPARE(count, 0); // staged until Apply
    }
};

QTEST_MAIN(TestMesh2DGroundwaterDialog)
#include "test_mesh2dgroundwaterdialog.moc"
