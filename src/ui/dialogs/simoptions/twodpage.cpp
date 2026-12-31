/**
 * @file      twodpage.cpp
 * @brief     Simulation Options → 2D Surface Routing.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/simoptions/twodpage.h"
#include "core/enginestring.h"
#include "assignment/groundwaterassignment.h"
#include "ui/hydrothermalstate.h"

#ifdef OPENSWMM_HAS_2D

#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QStandardItemModel>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHash>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QLocale>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

#include <qcustomeditors.h>

#include <openswmm/engine/openswmm_gw_transport.h> // U5: [GW_*] row count
#include <openswmm/engine/openswmm_gw2d.h>
#include <openswmm/engine/openswmm_infil2d.h> // U1: INFILTRATION AUTO label
#include <openswmm/engine/openswmm_snow2d.h>  // AMR: mesh snow rows
#include <openswmm/engine/openswmm_subcatchments.h> // AMR: [2D_FROZEN_GROUND] rows
#include <openswmm/engine/openswmm_tables.h>        // Wind: the series' points

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/preferencesmanager.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/mesh2dsectionrowmodel.h"
#include "ui/dialogs/simoptions/rainfall2dtags.h"
#include "ui/dialogs/simulationoptionsdialog.h"
#include "ui/theme/themehelpers.h"
#include "ui/util/usernotice.h"
#include "ui/widgets/fractionaltimespan.h"

namespace openswmmvis::ui
{

namespace
{

/** @brief A small compass whose arrow points the way the wind pushes the water. */
class WindArrow final : public QWidget
{
public:
    explicit WindArrow(QWidget *parent) : QWidget(parent) { setFixedSize(46, 46); }
    /** @param degrees Clockwise from north. */
    void setToward(double degrees)
    {
        m_toward = degrees;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(width() / 2.0, height() / 2.0 + 3.0);
        p.setPen(palette().color(QPalette::Mid));
        p.setBrush(palette().color(QPalette::AlternateBase));
        p.drawEllipse(QPointF(0, 0), 17, 17);
        QFont small = font();
        small.setPixelSize(8);
        p.setFont(small);
        p.setPen(palette().color(QPalette::WindowText));
        p.drawText(QRectF(-8, -27, 16, 10), Qt::AlignCenter, TwoDPage::tr("N"));
        p.rotate(m_toward);
        // The palette's Highlight is the pale selection fill in the app theme.
        p.setPen(QPen(ThemeManager::instance()->colors().accentInk, 2.4));
        p.drawLine(QPointF(0, 12), QPointF(0, -10));
        p.drawPolyline(QPolygonF({QPointF(-5, -4), QPointF(0, -11), QPointF(5, -4)}));
    }

private:
    double m_toward = 0.0;
};

/** @brief A series picker outlined in the error color while no series is chosen. */
class SeriesCombo final : public QComboBox
{
public:
    using QComboBox::QComboBox;

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QComboBox::paintEvent(event);
        if (!isEnabled() || !currentData().toString().isEmpty())
            return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(ThemeManager::instance()->colors().error);
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
    }
};

/** @brief Name the nearest of the 16 compass points. */
QString compassPoint(double degrees)
{
    static const char *const names[16] = {QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "N"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "NNE"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "NE"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "ENE"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "E"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "ESE"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "SE"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "SSE"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "S"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "SSW"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "SW"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "WSW"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "W"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "WNW"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "NW"),
                                          QT_TRANSLATE_NOOP("openswmmvis::ui::TwoDPage", "NNW")};
    const int sector = static_cast<int>(std::lround(degrees / 22.5));
    return TwoDPage::tr(names[((sector % 16) + 16) % 16]);
}

/** @brief Read a time series' points as the engine holds them; empty when there is none. */
std::vector<std::pair<double, double>> seriesPoints(SWMM_Engine engine, const QString &name)
{
    std::vector<std::pair<double, double>> points;
    for (int i = 0; engine && !name.isEmpty() && i < swmm_table_count(engine); ++i) {
        int type = -1, count = 0;
        const char *id = swmm_table_id(engine, i);
        if (!id || swmm_table_get_type(engine, i, &type) != SWMM_OK || type != 0 ||
            name.compare(QString::fromUtf8(id), Qt::CaseInsensitive) != 0)
            continue;
        swmm_table_get_point_count(engine, i, &count);
        points.resize(static_cast<std::size_t>(std::max(0, count)));
        for (int k = 0; k < count; ++k)
            swmm_table_get_point(engine, i, k, &points[k].first, &points[k].second);
        break;
    }
    return points;
}

} // namespace

TwoDPage::TwoDPage(SimOptionsContext &ctx, QWidget *parent) : SimOptionsPage(ctx, parent)
{
    buildUi();
    tagWidgets();
}

QString TwoDPage::title() const
{
    return tr("2D Surface Routing");
}

void TwoDPage::setScheduleHooks(ScheduleHooks hooks)
{
    m_schedule = std::move(hooks);
}

void TwoDPage::setSeriesEditor(std::function<QString(const QString &)> editor)
{
    m_seriesEditor = std::move(editor);
    for (QPushButton *button : m_windEditBtn)
        button->setEnabled(bool(m_seriesEditor));
}

bool TwoDPage::transport2DEnabled(int speciesClass) const
{
    return speciesClass >= 0 && speciesClass < 4 && m_transport2DBox[speciesClass] &&
           m_transport2DBox[speciesClass]->isChecked();
}

void TwoDPage::setTransport2DEnabled(int speciesClass, bool on)
{
    if (speciesClass < 0 || speciesClass >= 4)
        return;
    if (QCheckBox *box = m_transport2DBox[speciesClass]) {
        if (!box->isEnabled())
            return;
        QSignalBlocker b(box); // the caller already knows; don't echo back
        box->setChecked(on);
    }
}

void TwoDPage::scheduleChanged()
{
    // Mirror the two project steps this page can follow, then re-estimate.
    if (m_report2DStepSameBox && m_report2DStepSameBox->isChecked() && m_report2DStepEdit &&
        m_schedule.reportStepSeconds)
        setFractionalTimespanSeconds(m_report2DStepEdit, m_schedule.reportStepSeconds());
    if (m_infil2DStepSameBox && m_infil2DStepSameBox->isChecked() && m_infil2DStepEdit &&
        m_schedule.wetStepSeconds)
        setFractionalTimespanSeconds(m_infil2DStepEdit, m_schedule.wetStepSeconds());
    updateOutputSizeEstimate();
}

void TwoDPage::buildUi()
{
    auto *root = new QVBoxLayout(this);

    // T5 — eight stacked groups became five tabs (PLAN §2). The Processes tab
    // is the one §1.3 reserved "after Coupling": its content (the 2D process
    // switches and the subsurface groundwater enables) landed after the plan
    // was written, so the reservation is now real rather than a placeholder.
    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("twoDTabs"));
    root->addWidget(m_tabs, 1);

    auto *t2Hyd = new QWidget(m_tabs);
    auto *t2HydLay = new QVBoxLayout(t2Hyd);
    auto *t2Msh = new QWidget(m_tabs);
    auto *t2MshLay = new QVBoxLayout(t2Msh);
    auto *t2Cpl = new QWidget(m_tabs);
    auto *t2CplLay = new QVBoxLayout(t2Cpl);
    auto *t2Prc = new QWidget(m_tabs);
    auto *t2PrcLay = new QVBoxLayout(t2Prc);
    auto *t2Trn = new QWidget(m_tabs);
    auto *t2TrnLay = new QVBoxLayout(t2Trn);
    m_outputPage = new QWidget(this);
    m_outputPage->setObjectName(QStringLiteral("twoDOutputPage"));
    auto *outputLay = new QVBoxLayout(m_outputPage);

    // The explicit local-inertial marcher is the only 2D integrator (D2
    // retirement of the CVODE/ARKODE stack, 2026-07-29) — no selector, and
    // the marcher settings are always live.
    auto *stepGroup = new QGroupBox(tr("Time stepping"), t2Hyd);
    auto *stepForm = new QFormLayout(stepGroup);

    m_maxTimestepSpin = new QDoubleSpinBox(stepGroup);
    m_maxTimestepSpin->setRange(0.001, 3600.0);
    m_maxTimestepSpin->setDecimals(4);
    m_maxTimestepSpin->setSuffix(QStringLiteral(" s"));
    m_maxTimestepSpin->setToolTip(tr("Upper bound on the marcher's CFL substeps and on the 1D↔2D "
                                     "co-advance sync batch (default 10 s)."));
    stepForm->addRow(tr("Max timestep:"), m_maxTimestepSpin);

    t2HydLay->addWidget(stepGroup);

    m_marcherGroup = new QGroupBox(tr("Explicit marcher"), t2Hyd);
    auto *marchForm = new QFormLayout(m_marcherGroup);

    m_thetaSpin = new QDoubleSpinBox(m_marcherGroup);
    m_thetaSpin->setObjectName(QStringLiteral("momentumThetaSpin"));
    m_thetaSpin->setRange(0.05, 1.0);
    m_thetaSpin->setDecimals(6);
    m_thetaSpin->setSingleStep(0.05);
    m_thetaSpin->setToolTip(tr("θ-weighting of the face discharge in the momentum update. 1.0 is "
                               "the classic Bates (2010) scheme; values below 1 blend in the "
                               "neighbor discharges, damping thin-film checkerboarding on steep "
                               "faces (default 0.8)."));
    marchForm->addRow(tr("Momentum &θ:"), m_thetaSpin);

    m_thetaReferenceStepSpin = new QDoubleSpinBox(m_marcherGroup);
    m_thetaReferenceStepSpin->setObjectName(QStringLiteral("thetaReferenceStepSpin"));
    m_thetaReferenceStepSpin->setRange(0.0, 3600.0);
    m_thetaReferenceStepSpin->setDecimals(6);
    m_thetaReferenceStepSpin->setSingleStep(0.1);
    m_thetaReferenceStepSpin->setSuffix(QStringLiteral(" s"));
    m_thetaReferenceStepSpin->setSpecialValueText(tr("Per-step smoothing"));
    m_thetaReferenceStepSpin->setToolTip(tr(
        "A positive interval makes θ the momentum retained over that many seconds. "
        "Each face step uses θ raised to (step / reference interval), so shortening "
        "the routing step does not apply more smoothing per second. Zero retains "
        "the existing per-step behavior. θ = 1 disables smoothing in either mode."));
    marchForm->addRow(tr("Smoothing reference interval:"), m_thetaReferenceStepSpin);

    m_cflNumberSpin = new QDoubleSpinBox(m_marcherGroup);
    m_cflNumberSpin->setRange(0.05, 1.0);
    m_cflNumberSpin->setDecimals(2);
    m_cflNumberSpin->setSingleStep(0.05);
    m_cflNumberSpin->setToolTip(tr("Courant safety factor α on each cell's stable step "
                                   "dt = α·L/√(g·h) (default 0.7)."));
    marchForm->addRow(tr("CFL number:"), m_cflNumberSpin);

    m_ltsTiersSpin = new QSpinBox(m_marcherGroup);
    m_ltsTiersSpin->setRange(1, 8);
    m_ltsTiersSpin->setToolTip(
        tr("Local-timestepping tiers K: cells march at power-of-two multiples "
           "of the finest step (tier k fires every 2^k substeps). 1 = global "
           "timestep (debug/equivalence mode); raise toward 7–8 for meshes "
           "with extreme cell-size disparity (default 4)."));
    // The window-alignment selector shares the tiers row: the Hydrodynamics tab must not scroll
    // at 1280x800 (gate noScrollAt1280x800).
    m_ltsWindowAlignCombo = new QComboBox(m_marcherGroup);
    m_ltsWindowAlignCombo->setObjectName(QStringLiteral("ltsWindowAlignCombo"));
    m_ltsWindowAlignCombo->addItem(tr("Yes; default"), QStringLiteral("YES"));
    m_ltsWindowAlignCombo->addItem(tr("No"), QStringLiteral("NO"));
    m_ltsWindowAlignCombo->setToolTip(
        tr("How a routing window shorter than a macro cycle is marched with more than one tier "
           "(LTS_WINDOW_ALIGN). Yes runs one tiered cycle whose base step divides the window, so "
           "only the due tiers fire. No runs the global tail steps of earlier releases, which fire "
           "every active face at every step. First-order models only: order 2, momentum physics "
           "and groundwater keep the global steps either way."));
    auto *tiersRow = new QWidget(m_marcherGroup);
    auto *tiersLay = new QHBoxLayout(tiersRow);
    tiersLay->setContentsMargins(0, 0, 0, 0);
    tiersLay->addWidget(m_ltsTiersSpin, 1);
    auto *alignLabel = new QLabel(tr("Window-aligned:"), tiersRow);
    alignLabel->setBuddy(m_ltsWindowAlignCombo);
    tiersLay->addWidget(alignLabel);
    tiersLay->addWidget(m_ltsWindowAlignCombo, 1);
    marchForm->addRow(tr("LTS tiers:"), tiersRow);

    m_hMoveSpin = new QDoubleSpinBox(m_marcherGroup);
    m_hMoveSpin->setRange(0.0, 1.0);
    m_hMoveSpin->setDecimals(4);
    m_hMoveSpin->setSuffix(QStringLiteral(" m"));
    m_hMoveSpin->setToolTip(tr("Movement threshold: cells shallower than this stay in the lazy "
                               "(source-only) set — rain over thin films costs nothing until "
                               "water must move. Raising it shrinks the active set and speeds "
                               "up drainage tails (default 0.003 m)."));
    marchForm->addRow(tr("Movement threshold:"), m_hMoveSpin);

    // MOMENTUM_EQUATION (engine 2026-09-06): the marcher's momentum closure.
    m_momentum2DCombo = new QComboBox(m_marcherGroup);
    m_momentum2DCombo->addItem(tr("Local inertial"), QStringLiteral("LOCAL_INERTIAL"));
    m_momentum2DCombo->addItem(tr("Full shallow-water (HLLC, shock capturing; default)"),
                               QStringLiteral("FULL_SWE"));
    m_momentum2DCombo->addItem(tr("Diffusive wave"), QStringLiteral("DIFFUSIVE_WAVE"));
    m_momentum2DCombo->setToolTip(
        tr("Momentum closure of the explicit 2D marcher. Local inertial: "
           "de Almeida–Bates face update (valid Fr < ~0.5). Full shallow-water: "
           "conservative Godunov/HLLC with the convective term — transcritical "
           "flow, hydraulic jumps and dam breaks; 2–3× the cost. Diffusive "
           "wave: Manning quasi-steady flux, no inertia (Δx²-bound steps)."));
    // FLUX_PRECISION shares the momentum row, as the page must not scroll at 1280x800.
    m_fluxPrecisionCombo = new QComboBox(m_marcherGroup);
    m_fluxPrecisionCombo->setObjectName(QStringLiteral("fluxPrecisionCombo"));
    m_fluxPrecisionCombo->addItem(tr("Double; default"), QStringLiteral("DOUBLE"));
    m_fluxPrecisionCombo->addItem(tr("Single"), QStringLiteral("SINGLE"));
    m_fluxPrecisionCombo->setToolTip(
        tr("Arithmetic of the face fluxes (FLUX_PRECISION), for full shallow-water at order 1 on "
           "the OpenMP and GPU backends. Single is meant for graphics cards that are slow in "
           "double precision, such as GeForce, and changes results slightly. Water volumes stay "
           "in double precision. The CPU solver ignores it."));
    auto *momentumRow = new QWidget(m_marcherGroup);
    auto *momentumLay = new QHBoxLayout(momentumRow);
    momentumLay->setContentsMargins(0, 0, 0, 0);
    m_fluxPrecisionLabel = new QLabel(tr("Flux precision:"), momentumRow);
    m_fluxPrecisionLabel->setBuddy(m_fluxPrecisionCombo);
    momentumLay->addWidget(m_momentum2DCombo, 1);
    momentumLay->addWidget(m_fluxPrecisionLabel);
    momentumLay->addWidget(m_fluxPrecisionCombo);
    marchForm->addRow(tr("Momentum equation:"), momentumRow);

    m_reconOrder2DSpin = new QSpinBox(m_marcherGroup);
    m_reconOrder2DSpin->setRange(1, 2);
    m_reconOrder2DSpin->setToolTip(tr("Full shallow-water only: 1 = first-order Godunov, 2 = MUSCL "
                                      "(Barth–Jespersen) reconstruction (runs in global-dt mode); "
                                      "the time scheme is set beside it."));

    m_order2SchemeCombo = new QComboBox(m_marcherGroup);
    m_order2SchemeCombo->setObjectName(QStringLiteral("order2TimeSchemeCombo"));
    m_order2SchemeCombo->addItem(tr("Single-stage (MUSCL-Hancock); default"),
                                 QStringLiteral("HANCOCK"));
    m_order2SchemeCombo->addItem(tr("Two-stage (SSP-RK2)"), QStringLiteral("RK2"));
    m_order2SchemeCombo->setToolTip(
        tr("How order 2 advances in time (ORDER2_TIME_SCHEME). Single-stage, the engine's "
           "default, takes one Riemann solve per face per step instead of two and runs on every "
           "backend. Groundwater, live exchange and checkpoints treat it as single-stage, as at "
           "order 1; two-stage takes their RK2 paths."));
    // The scheme shares the order's row: a row of its own made this page scroll at 1280x800.
    auto *orderRow = new QWidget(m_marcherGroup);
    auto *orderLay = new QHBoxLayout(orderRow);
    orderLay->setContentsMargins(0, 0, 0, 0);
    m_order2SchemeLabel = new QLabel(tr("Order-2 time scheme:"), orderRow);
    m_order2SchemeLabel->setBuddy(m_order2SchemeCombo);
    orderLay->addWidget(m_reconOrder2DSpin);
    orderLay->addSpacing(12);
    orderLay->addWidget(m_order2SchemeLabel);
    orderLay->addWidget(m_order2SchemeCombo, 1);
    marchForm->addRow(tr("Reconstruction order:"), orderRow);
    connect(m_reconOrder2DSpin, &QSpinBox::valueChanged, this, [this](int) { refreshGates(); });

    auto autoYesNo = [this](QComboBox *combo) {
        combo->addItem(tr("Automatic"), QStringLiteral("AUTO"));
        combo->addItem(tr("Yes"), QStringLiteral("YES"));
        combo->addItem(tr("No"), QStringLiteral("NO"));
    };
    m_frontRebuildCombo = new QComboBox(m_marcherGroup);
    autoYesNo(m_frontRebuildCombo);
    m_frontRebuildCombo->setToolTip(
        tr("Rebuild the wet-front cell lists every step (FRONT_REBUILD). Automatic lets the "
           "solver decide from the mesh size; Yes or No forces it."));
    marchForm->addRow(tr("Wet-front rebuild:"), m_frontRebuildCombo);

    m_lazySourceLandingCombo = new QComboBox(m_marcherGroup);
    m_lazySourceLandingCombo->setObjectName(QStringLiteral("lazySourceLandingCombo"));
    m_lazySourceLandingCombo->addItem(tr("Every step; default"), QStringLiteral("STEP"));
    m_lazySourceLandingCombo->addItem(tr("At rebuilds and refreshes"), QStringLiteral("REBUILD"));
    m_lazySourceLandingCombo->setToolTip(
        tr("When the rain, evaporation and infiltration held for inactive cells land as depth "
           "(LAZY_SOURCE_LANDING). Every step keeps every cell current. At rebuilds defers the "
           "landing to the next wet-front rebuild, state publication or rate refresh, which "
           "removes most of the settlement cost of rain-on-grid runs; water totals are "
           "unchanged and inactive cells' depths may differ by rounding."));
    marchForm->addRow(tr("Held-source landing:"), m_lazySourceLandingCombo);

    m_heatSurfaceCombo = new QComboBox(m_marcherGroup);
    autoYesNo(m_heatSurfaceCombo);
    m_heatSurfaceCombo->setToolTip(
        tr("Surface (evaporative and convective) heat exchange on the 2D surface "
           "(HEAT_SURFACE_EXCHANGE). Automatic follows heat transport."));
    marchForm->addRow(tr("Surface heat exchange:"), m_heatSurfaceCombo);
    m_heatRadiativeCombo = new QComboBox(m_marcherGroup);
    autoYesNo(m_heatRadiativeCombo);
    m_heatRadiativeCombo->setToolTip(
        tr("Radiative heat exchange on the 2D surface (HEAT_RADIATIVE_EXCHANGE). Automatic "
           "follows heat transport."));
    marchForm->addRow(tr("Radiative heat exchange:"), m_heatRadiativeCombo);

    m_froudeMaxSpin = new QDoubleSpinBox(m_marcherGroup);
    m_froudeMaxSpin->setRange(0.1, 5.0);
    m_froudeMaxSpin->setDecimals(2);
    m_froudeMaxSpin->setSingleStep(0.1);
    m_froudeMaxSpin->setToolTip(
        tr("Froude-number cap on face discharge — the supercritical guard for "
           "the local-inertial scheme (default 1.5)."));
    marchForm->addRow(tr("Max Froude number:"), m_froudeMaxSpin);

    m_advection2DBox = new QCheckBox(tr("Convective momentum flux (ADVECTION)"), m_marcherGroup);
    m_advection2DBox->setToolTip(
        tr("Local inertial only: include the convective momentum flux at interior faces "
           "(Stelling–Duinmeijer staggered upwind form). Restores velocity "
           "head on transcritical reaches and correct bore states; off "
           "reproduces the established pure local-inertial results."));
    marchForm->addRow(QString(), m_advection2DBox);
    m_advection2DStatusLabel = new QLabel(m_marcherGroup);
    m_advection2DStatusLabel->setWordWrap(true);
    marchForm->addRow(QString(), m_advection2DStatusLabel);
    connect(m_momentum2DCombo, &QComboBox::currentIndexChanged, this,
            [this](int) { refreshGates(); });

    t2HydLay->addWidget(m_marcherGroup);

    m_momentumPhysicsGroup = new QGroupBox(tr("Optional momentum physics"), m_marcherGroup->parentWidget());
    m_momentumPhysicsGroup->setObjectName("momentumPhysicsGroup");
    auto *physicsForm = new QFormLayout(m_momentumPhysicsGroup);
    m_coriolisCombo = new QComboBox(m_momentumPhysicsGroup);
    m_coriolisCombo->setObjectName("coriolisCombo");
    m_coriolisCombo->addItem(tr("Off"), "OFF");
    m_coriolisCombo->addItem(tr("From latitude"), "LATITUDE");
    m_coriolisCombo->addItem(tr("Specified parameter (advanced)"), "CONSTANT_F");
    physicsForm->addRow(tr("Coriolis effect:"), m_coriolisCombo);
    auto inputRow = [&](const QString &label, QLineEdit *&input, const char *name) {
        auto *row = new QWidget(m_momentumPhysicsGroup);
        auto *form = new QFormLayout(row);
        form->setContentsMargins(0, 0, 0, 0);
        input = new QLineEdit(row);
        input->setObjectName(name);
        form->addRow(label, input);
        physicsForm->addRow(row);
        return row;
    };
    m_coriolisLatitudeRow = inputRow(tr("Latitude (degrees north):"), m_coriolisLatitude,
                                   "coriolisLatitudeEdit");
    m_coriolisLatitude->setPlaceholderText(tr("Required, −90 to 90"));
    m_coriolisLatitude->setToolTip(tr("Signed latitude: positive north, negative south. "
                                     "One constant Coriolis parameter is used across the domain."));
    m_coriolisFRow = inputRow(tr("Coriolis parameter (1/s):"), m_coriolisF, "coriolisFEdit");
    m_coriolisF->setPlaceholderText(tr("For example, 1.0e-4"));
    m_coriolisF->setToolTip(tr("Signed f in inverse seconds. Positive values rotate velocity "
                              "clockwise in a right-handed horizontal coordinate system."));
    m_turbulenceCombo = new QComboBox(m_momentumPhysicsGroup);
    m_turbulenceCombo->setObjectName("turbulenceModelCombo");
    m_turbulenceCombo->addItem(tr("Off"), "NONE");
    m_turbulenceCombo->addItem(tr("Smagorinsky"), "SMAGORINSKY");
    m_turbulenceCombo->addItem(tr("Mixing length (depth)"), "MIXING_LENGTH");
    m_turbulenceCombo->setItemData(2, tr("Shear-based mixing length set by the water depth and capped "
                                         "near boundaries, instead of the cell size, so the eddy "
                                         "viscosity does not shrink as the mesh is refined."),
                                   Qt::ToolTipRole);
    physicsForm->addRow(tr("Horizontal turbulent mixing:"), m_turbulenceCombo);
    m_smagorinskyRow = inputRow(tr("Smagorinsky coefficient Cs:"), m_smagorinskyCs, "smagorinskyCsEdit");
    m_smagorinskyCs->setToolTip(tr("Dimensionless coefficient; 0.10 is a starting value. "
                                 "Investigate 0.05–0.20 and mesh sensitivity. Filter width is "
                                 "the square root of each cell's area. This models horizontal "
                                 "subgrid mixing in the depth-averaged equations."));
    m_mixingLengthRow = inputRow(tr("Mixing-length coefficient c:"), m_mixingLengthCoefficient,
                                 "mixingLengthCoefficientEdit");
    m_mixingLengthCoefficient->setToolTip(tr("Dimensionless; the horizontal mixing length is c times "
                                            "the local water depth, capped at 0.41 times the distance "
                                            "to the nearest mesh boundary. 0.5 is the depth-averaged "
                                            "value reported by Stansby (2003, 2006). Intended for "
                                            "shallow flows."));
    m_eddyViscosityBackgroundRow = inputRow(tr("Background eddy viscosity (m²/s):"),
                                            m_eddyViscosityBackground, "eddyViscosityBackgroundEdit");
    m_eddyViscosityBackground->setPlaceholderText(tr("0 (none)"));
    m_eddyViscosityBackground->setToolTip(tr("Constant horizontal eddy viscosity added to the "
                                           "closure's eddy viscosity. It is a model parameter, not a "
                                           "measured constant: report the value used and test "
                                           "sensitivity. A value suited to one model scale does "
                                           "not transfer to another."));
    m_momentumPhysicsStatus = new QLabel(m_momentumPhysicsGroup);
    m_momentumPhysicsStatus->setWordWrap(true);
    physicsForm->addRow(m_momentumPhysicsStatus);
    t2HydLay->addWidget(m_momentumPhysicsGroup);
    connect(m_coriolisCombo, &QComboBox::currentIndexChanged, this, [this] { refreshGates(); });
    connect(m_turbulenceCombo, &QComboBox::currentIndexChanged, this, [this] { refreshGates(); });
    connect(m_ltsTiersSpin, &QSpinBox::valueChanged, this, [this] { refreshGates(); });

    // The model's own backend request, persisted as [2D_OPTIONS] BACKEND. This
    // page owns the editor; the dialog shows it on System / Performance beside
    // the 1D backend, because where a solver runs is a machine question.
    m_backend2DCombo = new QComboBox(this);
    m_backend2DCombo->setObjectName(QStringLiteral("backend2DCombo"));
    m_backend2DCombo->addItem(tr("Auto (CPU in GUI)"), QStringLiteral("AUTO"));
    m_backend2DCombo->addItem(tr("CPU (built-in marcher)"), QStringLiteral("CPU"));
    m_backend2DCombo->addItem(tr("OpenMP (Kokkos)"), QStringLiteral("OMP"));
    m_backend2DCombo->addItem(tr("CUDA (experimental)"), QStringLiteral("CUDA"));
    m_backend2DCombo->addItem(tr("HIP (experimental)"), QStringLiteral("HIP"));
    m_backend2DCombo->addItem(tr("SYCL (experimental)"), QStringLiteral("SYCL"));
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64) && defined(OPENSWMM_HAS_METAL_FACE_SELECTION)
    m_backend2DCombo->addItem(tr("Apple GPU (Metal face flux)"), QStringLiteral("METAL"));
#endif
    m_backend2DCombo->setToolTip(tr(
        "Which marcher implementation runs the 2D mesh (BACKEND). Auto "
        "uses the built-in CPU marcher for GUI runs. Other engine clients "
        "may automatically select an installed accelerator. A named backend loads that plugin outright, "
        "regardless of mesh size; if it is not installed or has no usable "
        "device the run falls back to CPU with a notice, except that explicit Metal requires "
        "an available GPU and supported surface physics. Pin CPU when a "
        "model measures slower on the accelerator. The OPENSWMM_2D_BACKEND "
        "environment variable overrides this setting when set."));

    // Adaptive Mesh (2D AMR options page plan, 2026-12-20, D1): the AMR keys. The authored mesh
    // is the finest level; Dynamic runs coarser families of its [2D_REFINEMENT] tree where the
    // water allows. The engine stops a Dynamic run it cannot carry, so the tab shows the tree
    // (D2) and lists the settings the engine refuses (D3).
    m_amrTab = new QWidget(m_tabs);
    auto *t2AmrLay = new QVBoxLayout(m_amrTab);
    auto *amrGroup = new QGroupBox(tr("Adaptive mesh"), m_amrTab);
    auto *amrForm = new QFormLayout(amrGroup);
    m_amrModeCombo = new QComboBox(amrGroup);
    m_amrModeCombo->setObjectName(QStringLiteral("amrModeCombo"));
    m_amrModeCombo->addItem(tr("Off; default"), QStringLiteral("OFF"));
    m_amrModeCombo->addItem(tr("Dynamic"), QStringLiteral("DYNAMIC"));
    m_amrModeCombo->setToolTip(
        tr("Adaptive mesh refinement (AMR). Off runs the mesh as authored. Dynamic joins families "
           "of cells of the mesh's refinement tree where the water is absent or calm and the "
           "terrain allows, and splits them back as a front arrives; the authored mesh is the "
           "finest level. Results are written on the authored cells either way. Dynamic runs on "
           "the built-in CPU marcher; an accelerator without adaptive support is skipped."));
    amrForm->addRow(tr("Mode:"), m_amrModeCombo);
    m_amrTreeStatusLabel = new QLabel(amrGroup);
    m_amrTreeStatusLabel->setObjectName(QStringLiteral("amrTreeStatusLabel"));
    m_amrTreeStatusLabel->setWordWrap(true);
    amrForm->addRow(tr("Refinement tree:"), m_amrTreeStatusLabel);
    m_amrConflictsLabel = new QLabel(amrGroup);
    m_amrConflictsLabel->setObjectName(QStringLiteral("amrConflictsLabel"));
    m_amrConflictsLabel->setWordWrap(true);
    amrForm->addRow(m_amrConflictsLabel);
    t2AmrLay->addWidget(amrGroup);

    auto *amrJoinGroup = new QGroupBox(tr("When a family may coarsen"), m_amrTab);
    auto *amrJoinForm = new QFormLayout(amrJoinGroup);
    auto amrSpin = [&](QDoubleSpinBox *&spin, const QString &label, const char *suffix,
                       const QString &tip) {
        spin = new QDoubleSpinBox(amrJoinGroup);
        spin->setRange(0.0, 1.0e6);
        spin->setDecimals(6);
        spin->setSingleStep(0.001);
        if (suffix)
            spin->setSuffix(QLatin1String(suffix));
        spin->setToolTip(tip);
        amrJoinForm->addRow(label, spin);
    };
    amrSpin(m_amrTerrainTolSpin, tr("Terrain tolerance:"), " m",
            tr("The bed-height mismatch a coarsened family may hide outright (AMR_TERRAIN_TOL). "
               "Always meters, whatever the flow units (default 0.05 m)."));
    amrSpin(m_amrTerrainRatioSpin, tr("Terrain ratio:"), nullptr,
            tr("The share of a wet family's mean depth the terrain mismatch may also hide "
               "(AMR_TERRAIN_RATIO, default 0.25)."));
    amrSpin(m_amrSurfaceTolSpin, tr("Surface tolerance:"), " m",
            tr("The spread of the children's water surfaces a family may hide, and the surface "
               "step that splits a coarse cell back (AMR_SURFACE_TOL). Always meters (default "
               "0.002 m)."));
    t2AmrLay->addWidget(amrJoinGroup);

    auto *amrScheduleGroup = new QGroupBox(tr("Schedule"), m_amrTab);
    auto *amrScheduleForm = new QFormLayout(amrScheduleGroup);
    m_amrIntervalSpin = new QSpinBox(amrScheduleGroup);
    m_amrIntervalSpin->setRange(1, 1000000);
    m_amrIntervalSpin->setSuffix(tr(" batches"));
    m_amrIntervalSpin->setToolTip(
        tr("Coupling batches (one per routing step) between adapt checks; the "
           "halo ahead of the front widens with the interval (AMR_INTERVAL, "
           "default 1)."));
    amrScheduleForm->addRow(tr("Adapt every:"), m_amrIntervalSpin);
    m_amrMinLevelSpin = new QSpinBox(amrScheduleGroup);
    m_amrMinLevelSpin->setRange(0, 0);
    m_amrMinLevelSpin->setToolTip(
        tr("The coarsest level a cell may reach (AMR_MIN_LEVEL): 0 is the base of the tree, the "
           "tree's depth keeps the authored mesh (default 0)."));
    amrScheduleForm->addRow(tr("Coarsest level:"), m_amrMinLevelSpin);
    t2AmrLay->addWidget(amrScheduleGroup);
    connect(m_amrModeCombo, &QComboBox::currentIndexChanged, this, [this] { refreshGates(); });
    connect(m_order2SchemeCombo, &QComboBox::currentIndexChanged, this, [this] { refreshGates(); });

    // Not "Mesh": every knob here is a depth below which the solver stops
    // treating a cell as wet. Nothing in it describes the mesh.
    auto *depthGroup = new QGroupBox(tr("Depth thresholds"), t2Msh);
    auto *meshForm = new QFormLayout(depthGroup);

    m_dryDepthSpin = new QDoubleSpinBox(depthGroup);
    m_dryDepthSpin->setRange(0.0, 1.0);
    m_dryDepthSpin->setDecimals(6);
    m_dryDepthSpin->setSuffix(QStringLiteral(" m"));
    meshForm->addRow(tr("Dry depth threshold:"), m_dryDepthSpin);

    m_limiterEpsSpin = new QDoubleSpinBox(depthGroup);
    m_limiterEpsSpin->setRange(0.0, 1.0);
    m_limiterEpsSpin->setDecimals(9);
    meshForm->addRow(tr("Limiter epsilon:"), m_limiterEpsSpin);

    m_fluxDhEpsSpin = new QDoubleSpinBox(depthGroup);
    m_fluxDhEpsSpin->setRange(0.0, 1.0);
    m_fluxDhEpsSpin->setDecimals(6);
    m_fluxDhEpsSpin->setSuffix(QStringLiteral(" m"));
    m_fluxDhEpsSpin->setToolTip(tr("Head-difference regularization for the 2D diffusive-wave flux. "
                                   "0.004 m is the current recommended default from the road/weir "
                                   "performance trials."));
    meshForm->addRow(tr("Flux head epsilon:"), m_fluxDhEpsSpin);

    t2MshLay->addWidget(depthGroup);

    auto *closureGroup = new QGroupBox(tr("Cell closure"), t2Msh);
    auto *closureForm = new QFormLayout(closureGroup);

    m_cellClosureCombo = new QComboBox(closureGroup);
    m_cellClosureCombo->addItem(tr("Flat (η = z̄ + V/A, legacy)"), QStringLiteral("FLAT"));
    m_cellClosureCombo->addItem(tr("VFR (planar-bed volume/free-surface)"), QStringLiteral("VFR"));
    m_cellClosureCombo->setToolTip(
        tr("How the free-surface elevation of a partially wet cell is reconstructed "
           "from its stored volume. Flat overstates the surface on slope/step cells "
           "(water can climb uphill and strand on slopes); VFR (Begnudelli & Sanders) "
           "uses the exact planar-bed relation so a lake at rest stays at rest. "
           "Supported on every backend (serial and Kokkos)."));
    closureForm->addRow(tr("Cell closure:"), m_cellClosureCombo);

    m_faceReconCombo = new QComboBox(closureGroup);
    m_faceReconCombo->addItem(tr("Mean (upwind cell depth, legacy)"), QStringLiteral("MEAN"));
    m_faceReconCombo->addItem(tr("VFR face (edge depth + wetting gate)"),
                              QStringLiteral("VFR_FACE"));
    m_faceReconCombo->setToolTip(
        tr("Effective conveyance depth at a shared edge. Mean uses the upwind cell's "
           "mean depth; VFR face reconstructs the depth at the edge from the upwind "
           "surface and the edge's bed elevations, blocking flow across an edge whose "
           "bed is above the water (kills uphill creep and slope stranding). "
           "Best paired with the VFR cell closure."));
    closureForm->addRow(tr("Face reconstruction:"), m_faceReconCombo);

    m_vfrMinWetFracSpin = new QDoubleSpinBox(closureGroup);
    m_vfrMinWetFracSpin->setRange(0.0001, 0.5);
    m_vfrMinWetFracSpin->setDecimals(4);
    m_vfrMinWetFracSpin->setSingleStep(0.01);
    m_vfrMinWetFracSpin->setToolTip(
        tr("Wetted-area-fraction floor ε that regularizes the VFR closure as a "
           "cell dries (bounds dη/dV). Only used when Cell closure = VFR "
           "(default 0.01)."));
    closureForm->addRow(tr("VFR min wet fraction:"), m_vfrMinWetFracSpin);

    t2MshLay->addWidget(closureGroup);

    auto *coupGroup = new QGroupBox(tr("1D ↔ 2D coupling"), t2Cpl);
    auto *coupForm = new QFormLayout(coupGroup);

    m_couplingCdSpin = new QDoubleSpinBox(coupGroup);
    m_couplingCdSpin->setRange(0.0, 1.0);
    m_couplingCdSpin->setDecimals(4);
    // The engine keeps 0.65 for a non-positive COUPLING_CD (a 0 would shut
    // every map row without its own CD), so 0 reads as that default rather
    // than being clamped — a clamp would rewrite such a model on any Apply.
    m_couplingCdSpin->setSpecialValueText(tr("0.65 (default)"));
    m_couplingCdSpin->setToolTip(
        tr("Discharge coefficient for coupling rows that do not set their own "
           "CD (COUPLING_CD). Under the weir/orifice law it is used only where a "
           "row authors CD; the structure presets govern otherwise."));
    coupForm->addRow(tr("Coupling Cd:"), m_couplingCdSpin);

    m_couplingLawCombo = new QComboBox(coupGroup);
    m_couplingLawCombo->addItem(tr("Orifice (legacy)"), QStringLiteral("ORIFICE"));
    m_couplingLawCombo->addItem(tr("Weir / orifice (regime-aware)"),
                                QStringLiteral("WEIR_ORIFICE"));
    m_couplingLawCombo->setToolTip(
        tr("Exchange law at coupled junctions (COUPLING_LAW). Orifice: one "
           "orifice equation in both directions on each row's CD and AREA. "
           "Weir / orifice: a free weir over the rim when the surface water is "
           "shallow, an orifice when it is deep, their submerged forms when the "
           "sewer is surcharged, and an orifice for sewer-to-surface flow; the "
           "transitions are smooth. Its geometry comes from each node's 2D "
           "coupling structure (manhole diameter, grate area, …)."));
    coupForm->addRow(tr("Exchange law:"), m_couplingLawCombo);

    m_couplingCoeffsCombo = new QComboBox(coupGroup);
    m_couplingCoeffsCombo->addItem(tr("Default (continuous)"), QStringLiteral("DEFAULT"));
    m_couplingCoeffsCombo->addItem(tr("Rubinato et al. 2017"), QStringLiteral("RUBINATO2017"));
    m_couplingCoeffsCombo->addItem(tr("Rubinato et al. 2017 — lower"),
                                   QStringLiteral("RUBINATO2017_LOWER"));
    m_couplingCoeffsCombo->addItem(tr("Rubinato et al. 2017 — upper"),
                                   QStringLiteral("RUBINATO2017_UPPER"));
    m_couplingCoeffsCombo->setToolTip(
        tr("Weir / orifice coefficient preset (COUPLING_COEFFS), overridable per "
           "node. Default: C_w 0.540, submerged weir ⅔·C_w (keeps the free and "
           "submerged weir continuous), orifices 0.167 / 0.160. The Rubinato "
           "presets use the laboratory-calibrated submerged-weir 0.056."));
    coupForm->addRow(tr("Coefficients:"), m_couplingCoeffsCombo);

    m_couplingHeadCombo = new QComboBox(coupGroup);
    m_couplingHeadCombo->addItem(tr("Coupling cell (legacy)"), QStringLiteral("CELL"));
    m_couplingHeadCombo->addItem(tr("Cells around the vertex"), QStringLiteral("VERTEX"));
    m_couplingHeadCombo->addItem(tr("Wet mean over the structure area"),
                                 QStringLiteral("STENCIL_WET_MEAN"));
    m_couplingHeadCombo->setToolTip(
        tr("Which 2D water level drives the exchange and non-FREE outfall tailwater "
           "(COUPLING_HEAD). FREE outfalls discharge without surface backwater or return flow. "
           "The wet mean over the structure area is the "
           "manhole-area average that best matched laboratory data."));
    coupForm->addRow(tr("Surface head:"), m_couplingHeadCombo);

    m_couplingPondCombo = new QComboBox(coupGroup);
    m_couplingPondCombo->addItem(tr("Cell footprint (legacy)"), QStringLiteral("FOOTPRINT"));
    m_couplingPondCombo->addItem(tr("Chamber only"), QStringLiteral("CHAMBER"));
    m_couplingPondCombo->addItem(tr("Tracking the wet footprint"), QStringLiteral("TRACKING"));
    m_couplingPondCombo->setToolTip(
        tr("Above-rim storage of a coupled junction (COUPLING_POND_MODE). Cell "
           "footprint: the pond spreads over the coupling cells — the same water "
           "the mesh holds, stored twice. Chamber only: the pond is the "
           "structure's chamber; ponded water lives on the mesh. Tracking: the "
           "pond area follows the wet area around the node, never losing water "
           "as it changes."));
    coupForm->addRow(tr("Junction pond:"), m_couplingPondCombo);

    m_couplingPondRelaxSpin = new QDoubleSpinBox(coupGroup);
    m_couplingPondRelaxSpin->setRange(0.0, 3600.0);
    m_couplingPondRelaxSpin->setDecimals(1);
    m_couplingPondRelaxSpin->setSuffix(QStringLiteral(" s"));
    m_couplingPondRelaxSpin->setSpecialValueText(tr("5 routing steps"));
    m_couplingPondRelaxSpin->setToolTip(
        tr("How quickly a tracking pond follows the wet area (COUPLING_POND_RELAX)."));
    coupForm->addRow(tr("Pond relaxation:"), m_couplingPondRelaxSpin);

    m_couplingRimBandSpin = new QDoubleSpinBox(coupGroup);
    m_couplingRimBandSpin->setRange(-0.001, 1.0);
    m_couplingRimBandSpin->setDecimals(3);
    m_couplingRimBandSpin->setSingleStep(0.01);
    m_couplingRimBandSpin->setSuffix(QStringLiteral(" m"));
    m_couplingRimBandSpin->setSpecialValueText(tr("Pond default"));
    m_couplingRimBandSpin->setToolTip(
        tr("Height above the rim over which the pond area ramps in smoothly "
           "(COUPLING_RIM_BAND). Pond default: none for the cell footprint "
           "(the legacy step), 0.05 m otherwise."));
    coupForm->addRow(tr("Rim band:"), m_couplingRimBandSpin);

    m_couplingEqualizeCombo = new QComboBox(coupGroup);
    m_couplingEqualizeCombo->addItem(tr("Default (on)"), QStringLiteral("DEFAULT"));
    m_couplingEqualizeCombo->addItem(tr("On"), QStringLiteral("YES"));
    m_couplingEqualizeCombo->addItem(tr("Off"), QStringLiteral("NO"));
    m_couplingEqualizeCombo->setToolTip(
        tr("Cap each junction exchange so one coupling step cannot carry the "
           "sewer and surface levels past each other (COUPLING_EQUALIZE) — "
           "removes drain/spill flip-flopping. Default: on for every junction "
           "exchange law. Off keeps the raw exchange."));
    coupForm->addRow(tr("Head equalization:"), m_couplingEqualizeCombo);

    m_couplingBlowoutEdit = new QCustomTimespanEdit(coupGroup);
    m_couplingBlowoutEdit->setObjectName(QStringLiteral("couplingBlowoutEdit"));
    m_couplingBlowoutEdit->setToolTip(
        tr("How long the lid of a sealed coupled node (SurDepth > 0) stays blown "
           "out before it is capped again (COUPLING_BLOWOUT_DURATION). A node's "
           "own 2D Blowout Duration overrides it; 0 never re-caps. Default 24 h."));
    setFractionalTimespanSeconds(m_couplingBlowoutEdit, 86400.0);
    coupForm->addRow(tr("Lid blowout duration:"), m_couplingBlowoutEdit);

    m_couplingSyncSpin = new QDoubleSpinBox(coupGroup);
    m_couplingSyncSpin->setRange(0.0, 60.0);
    m_couplingSyncSpin->setDecimals(1);
    m_couplingSyncSpin->setSingleStep(5.0);
    m_couplingSyncSpin->setSuffix(QStringLiteral(" s"));
    m_couplingSyncSpin->setSpecialValueText(tr("Every routing step"));
    m_couplingSyncSpin->setToolTip(
        tr("How often 1D↔2D exchange volumes are settled (COUPLING_SYNC). "
           "0 (default) couples every routing step — tightest feedback, "
           "needed for fast fill-and-spill ponds behind weirs/culverts. "
           "A batching interval (clamped to [routing step, 60 s]) advances "
           "the 2D in longer spans and delivers exchange to the 1D spread "
           "over the following span — much faster on large meshes, but the "
           "one-span feedback delay can ring on rapidly filling ponds."));
    coupForm->addRow(tr("Exchange interval:"), m_couplingSyncSpin);

    m_couplingAreaAutoBox =
        new QCheckBox(tr("Derive exchange areas automatically (COUPLING_AREA AUTO)"), coupGroup);
    m_couplingAreaAutoBox->setToolTip(
        tr("Override every coupling point's exchange area with "
           "1.25 × the largest connected conduit area (clamped 0.05–2 m²). "
           "Recommended when the mesh authored default areas much larger than "
           "the pipes they feed — oversized areas drive fill-and-spill churn. "
           "Explicit AREA values in the input are replaced while this is on."));
    coupForm->addRow(QString(), m_couplingAreaAutoBox);

    m_couplingInFloodingBox =
        new QCheckBox(tr("Book 1D-to-2D spill as node flooding (COUPLING_IN_FLOODING)"), coupGroup);
    m_couplingInFloodingBox->setToolTip(
        tr("Report water a node spills onto the 2D surface in the node's flooding totals, as "
           "older versions did. Off (default) books it as 1D-to-2D exchange instead."));
    coupForm->addRow(QString(), m_couplingInFloodingBox);

    t2CplLay->addWidget(coupGroup);

    // U1 (2026-09-07) — Processes group: the 2D process enables of E2
    // ([2D_OPTIONS] INFILTRATION / INFIL_STEP / INFIL_DEFAULT_METHOD /
    // INFIL_DESTINATION, EVAPORATION) beside RAINFALL_MODE. TRANSPORT_* and DISPERSION have the
    // Transport tab: this one is at its height limit (gate noScrollAt1280x800).
    auto *rainfallGroup = new QGroupBox(tr("Processes"), t2Prc);
    auto *rainfallForm = new QFormLayout(rainfallGroup);

    m_rainfall2DModeCombo = new QComboBox(rainfallGroup);
    m_rainfall2DModeCombo->addItem(tr("Natural neighbor (all gages)"),
                                   QStringLiteral("NATURAL_NEIGHBOUR"));
    m_rainfall2DModeCombo->addItem(tr("Nearest neighbor (closest gage)"),
                                   QStringLiteral("NEAREST_NEIGHBOUR"));
    m_rainfall2DModeCombo->addItem(tr("System (uniform gage mean)"), QStringLiteral("SYSTEM"));
    m_rainfall2DModeCombo->addItem(tr("None (no direct rainfall)"), QStringLiteral("NONE"));
    m_rainfall2DModeCombo->setToolTip(
        tr("How raingage rainfall drives the 2D mesh. Natural neighbor spatially "
           "interpolates all located gages onto each cell (inverse-distance "
           "outside the gage hull); Nearest neighbor uses the closest located gage; "
           "System applies one uniform value — the mean "
           "of all gages; None applies no direct rainfall to the mesh."));
    // [2D_RAINFALL]: beside the mode, since the tab must not scroll at 1280x800.
    m_rainfall2DTags = new Rainfall2DTagModel(this);
    m_rainfall2DTags->setObjectName(QStringLiteral("rainfall2DTags"));
    m_rainfall2DTagsBtn = new QPushButton(rainfallGroup);
    m_rainfall2DTagsBtn->setObjectName(QStringLiteral("rainfall2DTagsBtn"));
    m_rainfall2DTagsBtn->setAutoDefault(false);
    m_rainfall2DTagsBtn->setToolTip(
        tr("[2D_RAINFALL] — give the cells of a region tag their own rain gage and factor. "
           "Cells of other regions follow the rainfall mode."));
    const auto nameCount = [this] {
        const int n = m_rainfall2DTags->rowCount();
        m_rainfall2DTagsBtn->setText(n > 0 ? tr("By region (%1)…").arg(n) : tr("By region…"));
    };
    connect(m_rainfall2DTags, &QAbstractItemModel::modelReset, this, nameCount);
    connect(m_rainfall2DTags, &QAbstractItemModel::rowsInserted, this, nameCount);
    connect(m_rainfall2DTags, &QAbstractItemModel::rowsRemoved, this, nameCount);
    nameCount();
    connect(m_rainfall2DTagsBtn, &QPushButton::clicked, this,
            [this] { Rainfall2DTagDialog(m_rainfall2DTags, this).exec(); });
    auto *rainRow = new QWidget(rainfallGroup);
    auto *rainLay = new QHBoxLayout(rainRow);
    rainLay->setContentsMargins(0, 0, 0, 0);
    rainLay->addWidget(m_rainfall2DModeCombo, 1);
    rainLay->addWidget(m_rainfall2DTagsBtn);
    rainfallForm->addRow(tr("Rainfall mode:"), rainRow);

    // ── Infiltration ────────────────────────────────────────────────────
    m_infil2DModeCombo = new QComboBox(rainfallGroup);
    m_infil2DModeCombo->setObjectName(QStringLiteral("infil2DModeCombo"));
    m_infil2DModeCombo->addItem(tr("Automatic (on when per-cell rows exist)"),
                                QStringLiteral("AUTO"));
    m_infil2DModeCombo->addItem(tr("On"), QStringLiteral("YES"));
    m_infil2DModeCombo->addItem(tr("Off (keep rows, run without infiltration)"),
                                QStringLiteral("NO"));
    m_infil2DModeCombo->setToolTip(
        tr("[2D_OPTIONS] INFILTRATION. Automatic is the pre-existing rule — "
           "cells infiltrate when [2D_INFILTRATION_DEFAULTS] / "
           "[2D_INFILTRATION] rows resolve. Off keeps the rows in the model "
           "but books no infiltration this run; On warns when no row "
           "resolves."));
    rainfallForm->addRow(tr("Infiltration:"), m_infil2DModeCombo);

    auto *istepRow = new QWidget(rainfallGroup);
    auto *istepLay = new QHBoxLayout(istepRow);
    istepLay->setContentsMargins(0, 0, 0, 0);
    m_infil2DStepSameBox = new QCheckBox(tr("Same as wet-weather step"), istepRow);
    m_infil2DStepSameBox->setObjectName(QStringLiteral("infil2DStepSameBox"));
    m_infil2DStepSameBox->setToolTip(
        tr("Infiltration rates are recomputed on their own cadence "
           "([2D_OPTIONS] INFIL_STEP, alias of [2D_INFILTRATION_OPTIONS]) "
           "and held between updates. Ticked: the project WET_STEP."));
    m_infil2DStepEdit = new QCustomTimespanEdit(istepRow);
    m_infil2DStepEdit->setObjectName(QStringLiteral("infil2DStepEdit"));
    istepLay->addWidget(m_infil2DStepSameBox);
    istepLay->addWidget(m_infil2DStepEdit, 1);
    rainfallForm->addRow(tr("Infiltration step:"), istepRow);
    connect(m_infil2DStepSameBox, &QCheckBox::toggled, this, [this](bool same) {
        m_infil2DStepEdit->setEnabled(!same);
        if (same && m_schedule.wetStepSeconds)
            setFractionalTimespanSeconds(m_infil2DStepEdit, m_schedule.wetStepSeconds());
    });

    m_infil2DMethodCombo = new QComboBox(rainfallGroup);
    m_infil2DMethodCombo->setObjectName(QStringLiteral("infil2DMethodCombo"));
    m_infil2DMethodCombo->addItem(tr("None (no mesh-wide default)"), QStringLiteral("NONE"));
    m_infil2DMethodCombo->addItem(tr("Horton"), QStringLiteral("HORTON"));
    m_infil2DMethodCombo->addItem(tr("Modified Horton"), QStringLiteral("MOD_HORTON"));
    m_infil2DMethodCombo->addItem(tr("Green-Ampt"), QStringLiteral("GREEN_AMPT"));
    m_infil2DMethodCombo->addItem(tr("Modified Green-Ampt"), QStringLiteral("MOD_GREEN_AMPT"));
    m_infil2DMethodCombo->addItem(tr("Curve Number"), QStringLiteral("CURVE_NUMBER"));
    m_infil2DMethodCombo->addItem(tr("Constant rate"), QStringLiteral("CONSTANT"));
    m_infil2DMethodCombo->setToolTip(
        tr("[2D_OPTIONS] INFIL_DEFAULT_METHOD — the method of the '*' row of "
           "[2D_INFILTRATION_DEFAULTS]. The row carries the parameters: pick "
           "None to drop the mesh-wide default for a run; a method must "
           "match the row (edit the row's parameters with the per-cell "
           "editor)."));
    rainfallForm->addRow(tr("Default method:"), m_infil2DMethodCombo);

    m_infil2DDestCombo = new QComboBox(rainfallGroup);
    m_infil2DDestCombo->setObjectName(QStringLiteral("infil2DDestCombo"));
    m_infil2DDestCombo->addItem(tr("Lost (leaves the model)"), QStringLiteral("LOST"));
    m_infil2DDestCombo->addItem(tr("Subcatchment aquifer (containing subcatchment)"),
                                QStringLiteral("SUBCATCH_AQUIFER"));
    m_infil2DDestCombo->addItem(tr("Obsolete 2D destination — review ownership migration"),
                                QStringLiteral("AQUIFER_2D"));
    m_infil2DDestCombo->setToolTip(
        tr("[2D_OPTIONS] INFIL_DESTINATION — where infiltrated water goes "
           "for every row that does not spell its own DEST column. "
           "Subcatchment aquifer recharges the legacy aquifer of the "
           "subcatchment containing each cell. Aquifer-covered cells compute "
           "their own capacity and skip surface defaults. Use Assign Groundwater "
           "to migrate the obsolete AQUIFER_2D destination."));
    // The memory selector shares the destination row: the Processes tab must not scroll at
    // 1280x800 (gate noScrollAt1280x800).
    m_infilMemoryCombo = new QComboBox(rainfallGroup);
    m_infilMemoryCombo->setObjectName(QStringLiteral("infilMemoryCombo"));
    m_infilMemoryCombo->addItem(tr("What infiltrated; default"), QStringLiteral("APPLIED"));
    m_infilMemoryCombo->addItem(tr("The held offer"), QStringLiteral("OFFER"));
    m_infilMemoryCombo->setToolTip(
        tr("[2D_OPTIONS] INFIL_MEMORY — what advances a cell's infiltration history between "
           "rate refreshes. What infiltrated: the kernel remembers the depth the surface took, "
           "so a cell that dries during a hold keeps its capacity. The held offer: the kernel "
           "remembers the full held rate times the span, the earlier scheme."));
    auto *destRow = new QWidget(rainfallGroup);
    auto *destLay = new QHBoxLayout(destRow);
    destLay->setContentsMargins(0, 0, 0, 0);
    destLay->addWidget(m_infil2DDestCombo, 1);
    auto *memoryLabel = new QLabel(tr("Memory:"), destRow);
    memoryLabel->setBuddy(m_infilMemoryCombo);
    destLay->addWidget(memoryLabel);
    destLay->addWidget(m_infilMemoryCombo, 1);
    rainfallForm->addRow(tr("Destination:"), destRow);

    m_editInfilCellsBtn = new QPushButton(tr("Edit per-cell infiltration…"), rainfallGroup);
    m_editInfilCellsBtn->setObjectName(QStringLiteral("editInfilCellsBtn"));
    m_editInfilCellsBtn->setToolTip(
        tr("Opens Model ▸ Mesh ▸ Assign Infiltration to Selection for the "
           "cells selected on the map (methods, parameters and destination "
           "per cell or per region tag)."));
    connect(m_editInfilCellsBtn, &QPushButton::clicked, this, [this]() {
        QAction *act = nullptr;
        SWMMVisProjectWindow *pw = ctx_.projectWindow();
        if (QWidget *top = pw ? pw->window() : nullptr)
            act = top->findChild<QAction *>(QStringLiteral("actionMeshAssignInfilToSelection"));
        if (!act)
            for (QWidget *w : QApplication::topLevelWidgets())
                if ((act = w->findChild<QAction *>(
                         QStringLiteral("actionMeshAssignInfilToSelection"))))
                    break;
        if (act) {
            act->trigger();
        } else {
            QMessageBox::information(this, tr("Per-cell infiltration"),
                                     tr("Select cells on the map, then use Model ▸ Mesh ▸ Assign "
                                        "Infiltration to Selection…"));
        }
    });
    rainfallForm->addRow(QString(), m_editInfilCellsBtn);

    auto *snowAssignments = new QPushButton(tr("Snow options and assignments…"), rainfallGroup);
    snowAssignments->setObjectName(QStringLiteral("editMeshSnowBtn"));
    snowAssignments->setToolTip(tr(
        "Edit AUTO / enabled / disabled, the snow update interval, shared snowpacks and cell or region overrides."));
    connect(snowAssignments, &QPushButton::clicked, this, &TwoDPage::showSnowAssignmentsRequested);
    rainfallForm->addRow(tr("Snowmelt:"), snowAssignments);

    // ── Evaporation ─────────────────────────────────────────────────────
    m_evap2DCombo = new QComboBox(rainfallGroup);
    m_evap2DCombo->setObjectName(QStringLiteral("evap2DCombo"));
    m_evap2DCombo->addItem(tr("Forced only (API / control forcing)"), QStringLiteral("YES"));
    m_evap2DCombo->addItem(tr("Project climate rate ([EVAPORATION]) on unforced cells"),
                           QStringLiteral("CLIMATE"));
    m_evap2DCombo->addItem(tr("Off"), QStringLiteral("NO"));
    m_evap2DCombo->setToolTip(tr("[2D_OPTIONS] EVAPORATION. Forced only is the pre-existing sink: "
                                 "cells evaporate only where swmm_2d_force_evap* prescribed a "
                                 "rate. Project climate rate applies the [EVAPORATION] rate the "
                                 "1D side uses (Climatology dialog) to every unforced cell. Off "
                                 "books no evaporation."));
    rainfallForm->addRow(tr("Evaporation:"), m_evap2DCombo);
    auto *editEvap = new QPushButton(tr("Edit project evaporation data…"), rainfallGroup);
    editEvap->setAutoDefault(false);
    editEvap->setToolTip(tr(
        "Accepted climate edits apply to the project and remain applied if Simulation Options is canceled."));
    rainfallForm->addRow(editEvap);
    connect(editEvap, &QPushButton::clicked, this, &TwoDPage::showEvaporationSettingsRequested);
    connect(m_evap2DCombo, &QComboBox::currentIndexChanged, this, [this] {
        if (m_gwEtAllocation)
            refreshGates();
    });

    t2PrcLay->addWidget(rainfallGroup);

    // ── Transport (the 2D column of the Models page matrix) ─────────────
    auto *transportGroup = new QGroupBox(tr("Transport"), t2Trn);
    auto *transportForm = new QFormLayout(transportGroup);
    auto *trBox = new QWidget(transportGroup);
    auto *trLay = new QHBoxLayout(trBox);
    trLay->setContentsMargins(0, 0, 0, 0);
    const char *trLabels[4] = {"Pollutants", "MSX species", "Water age", "Temperature"};
    for (int c = 0; c < 4; ++c) {
        m_transport2DBox[c] = new QCheckBox(tr(trLabels[c]), trBox);
        m_transport2DBox[c]->setObjectName(QStringLiteral("transport2DBox_") +
                                           QLatin1String(transport2DKey(c)));
        m_transport2DBox[c]->setToolTip(
            tr("[2D_OPTIONS] %1 — carry this class on the 2D mesh when the "
               "project enables it. Unticking is a real performance lever "
               "(each row costs per-cell memory and a reaction stage); the "
               "1D side is unaffected.")
                .arg(QLatin1String(transport2DKey(c))));
        trLay->addWidget(m_transport2DBox[c]);
        connect(m_transport2DBox[c], &QCheckBox::toggled, this, [this, c](bool) {
            emit transportSelectionChanged();
            if (c == SWMM_TRANSPORT_CLASS_TEMPERATURE)
                refreshGates(); // an Adaptive Mesh conflict
        });
    }
    trLay->addStretch();
    transportForm->addRow(tr("Transport on the mesh:"), trBox);

    // [2D_OPTIONS] DISPERSION. Not the [OPTIONS] key of the same name (Quality page, conduits):
    // this page reads and writes through the extension calls, which resolve the 2D key.
    m_dispersionCoefficient = new QLineEdit(transportGroup);
    m_dispersionCoefficient->setObjectName(QStringLiteral("dispersion2DEdit"));
    m_dispersionCoefficient->setPlaceholderText(tr("0 (off)"));
    m_dispersionCoefficient->setToolTip(
        tr("[2D_OPTIONS] DISPERSION — how fast pollutants, reaction species, water age and "
           "temperature spread between neighboring cells, in addition to being carried by the "
           "flow. One value for the whole mesh, the same in every direction; 0 turns it off. "
           "Conduit dispersion is set separately on the Quality page."));
    transportForm->addRow(tr("Dispersion coefficient (m²/s):"), m_dispersionCoefficient);
    auto *dispersionNote = new QLabel(
        tr("Published estimates scale with depth × shear velocity: about 0.15 (straight "
           "channels) to 0.6 (natural channels) times that product across the flow, and about 6 "
           "times it along the flow. The mesh already spreads pollutants along the flow, by "
           "roughly velocity × cell size ÷ 2, so start from the across-flow value and test "
           "sensitivity."),
        transportGroup);
    dispersionNote->setWordWrap(true);
    transportForm->addRow(QString(), dispersionNote);

    t2TrnLay->addWidget(transportGroup);

    // U5 (2026-09-07, rewired the same day once the G1 two-zone kernel
    // landed) — Groundwater group. This page holds the PROCESS ENABLES; the
    // parameters live in Mesh 2D > Groundwater (2D) > Aquifer Parameters,
    // which edits the same [2D_AQUIFER_OPTIONS] values (CLAUDE.md §5.1 — one
    // model, two views).
    m_gw2DGroup = new QGroupBox(tr("Groundwater (subsurface, experimental)"), t2Prc);
    auto *gwForm = new QFormLayout(m_gw2DGroup);

    // Tri-state, exactly like Infiltration above: Automatic is the default and
    // is never written, so opening this dialog and clicking Apply on a deck
    // that never mentioned the key stays the identity.
    m_gw2DEnableCombo = new QComboBox(m_gw2DGroup);
    m_gw2DEnableCombo->setObjectName(QStringLiteral("gw2DEnableCombo"));
    m_gw2DEnableCombo->addItem(tr("Automatic (on when aquifer rows exist)"),
                               QStringLiteral("AUTO"));
    m_gw2DEnableCombo->addItem(tr("On"), QStringLiteral("YES"));
    m_gw2DEnableCombo->addItem(tr("Off (keep rows, run without groundwater)"),
                               QStringLiteral("NO"));
    m_gw2DEnableCombo->setToolTip(
        tr("[2D_OPTIONS] GROUNDWATER. Turns on the two-zone subsurface column "
           "under every mesh cell: unsaturated + saturated storage, lateral "
           "flow and (with the sections below) subsurface transport. "
           "Automatic is the pre-existing rule — the subsurface runs when "
           "[2D_AQUIFER_OPTIONS] / [2D_AQUIFER] rows are authored. Off keeps "
           "those rows in the model but runs without groundwater; On warns "
           "when no row was authored."));
    gwForm->addRow(tr("Subsurface:"), m_gw2DEnableCombo);

    m_gw2DEtCombo = new QComboBox(m_gw2DGroup);
    m_gw2DEtCombo->setObjectName(QStringLiteral("gw2DEtCombo"));
    m_gw2DEtCombo->addItem(tr("Automatic (depends on aquifer mode)"), QStringLiteral("AUTO"));
    m_gw2DEtCombo->addItem(tr("None"), QStringLiteral("NONE"));
    m_gw2DEtCombo->addItem(tr("Capillary rise (accepted; the same as None)"),
                           QStringLiteral("CAPILLARY_RISE"));
    m_gw2DEtCombo->addItem(tr("Boundary ET (from the unsaturated column)"),
                           QStringLiteral("BOUNDARY_ET"));
    m_gw2DEtCombo->addItem(tr("Both"), QStringLiteral("BOTH"));
    m_gw2DEtCombo->setToolTip(tr(
        "One atmospheric demand is shared by each mesh cell: actual surface evaporation spends it first, and soil ET spends the remainder with one moisture-stress factor. The choice decides only whether soil ET is taken at the top of the unsaturated column (Boundary ET, Both); capillary rise is part of the recharge law under every choice (engine 2026-11-29). Climate or explicit evaporation forcing supplies demand. This shared setting is stored in [2D_AQUIFER_OPTIONS]."));
    gwForm->addRow(tr("Evapotranspiration:"), m_gw2DEtCombo);

    m_gwLinkCombo = new QComboBox(m_gw2DGroup);
    m_gwLinkCombo->setObjectName("gwLinkSeepageCombo");
    m_gwLinkCombo->setProperty("aquiferOptionKey", "LINK_SEEPAGE");
    m_gwLinkCombo->addItem(tr("Automatic (Two way with an active mesh aquifer)"), "DEFAULT");
    m_gwLinkCombo->addItem(tr("One way"), "ONE_WAY");
    m_gwLinkCombo->addItem(tr("Two way"), "TWO_WAY");
    m_gwLinkCombo->addItem(tr("Off"), "NONE");
    gwForm->addRow(tr("Link seepage:"), m_gwLinkCombo);
    m_gwWiltingAuto = new QCheckBox(tr("Automatic wilting suction (150 m / 492 ft)"), m_gw2DGroup);
    m_gwWiltingAuto->setObjectName("gwWiltingAuto");
    gwForm->addRow(m_gwWiltingAuto);
    m_gwWilting = new QDoubleSpinBox(m_gw2DGroup);
    m_gwWilting->setObjectName("gwWiltingSuction");
    m_gwWilting->setProperty("aquiferOptionKey", "WILTING_SUCTION");
    m_gwWilting->setDecimals(9);
    m_gwWilting->setRange(1e-9, 1e9);
    m_gwWilting->setToolTip(tr(
        "Positive suction-head magnitude in project length units. Soil ET applies stress once at its extraction location. The automatic 150 m (492 ft) value retains the former bulk threshold; select a custom value for the modeled vegetation."));
    gwForm->addRow(tr("Wilting suction:"), m_gwWilting);
    m_gwEtAllocation = new QLabel(m_gw2DGroup);
    m_gwEtAllocation->setObjectName("gwEtAllocationLabel");
    m_gwEtAllocation->setWordWrap(true);
    gwForm->addRow(tr("ET allocation:"), m_gwEtAllocation);
    connect(m_gw2DEtCombo, &QComboBox::currentIndexChanged, this, [this] { refreshGates(); });
    connect(m_gwWiltingAuto, &QCheckBox::toggled, this, [this] { refreshGates(); });
    m_gw2DStatusLabel = new QLabel(m_gw2DGroup);
    m_gw2DStatusLabel->setObjectName(QStringLiteral("gw2DStatusLabel"));
    m_gw2DStatusLabel->setWordWrap(true);
    gwForm->addRow(tr("Transport:"), m_gw2DStatusLabel);

    m_gw2DEditBtn =
        new QPushButton(tr("Initial temperatures and sources: Assign Groundwater…"), m_gw2DGroup);
    m_gw2DEditBtn->setObjectName(QStringLiteral("gw2DEditBtn"));
    m_gw2DEditBtn->setEnabled(ctx_.projectWindow() != nullptr);
    connect(m_gw2DEditBtn, &QPushButton::clicked, this,
            &TwoDPage::showGroundwaterAssignmentsRequested);
    m_gw2DEditBtn->setToolTip(tr(
        "Use the mesh toolbar Assign Groundwater action to edit initial temperatures, species and injection/extraction sources."));
    gwForm->addRow(QString(), m_gw2DEditBtn);

    connect(m_gw2DEnableCombo, &QComboBox::currentIndexChanged, this, [this](int) {
        refreshGates();
        emit gateInputsChanged();
    });
    t2PrcLay->addWidget(m_gw2DGroup);

    auto *outGroup = new QGroupBox(tr("Output"), m_outputPage);
    auto *outForm = new QFormLayout(outGroup);

    m_report2DBox = new QCheckBox(tr("Write 2D results to output (REPORT_2D)"), outGroup);
    outForm->addRow(QString(), m_report2DBox);

    auto *outRow = new QWidget(outGroup);
    auto *outRowLay = new QHBoxLayout(outRow);
    outRowLay->setContentsMargins(0, 0, 0, 0);
    m_output2DFileEdit = new QLineEdit(outRow);
    m_output2DFileEdit->setPlaceholderText(tr("<model>.2d.h5 (automatic)"));
    m_output2DFileEdit->setToolTip(
        tr("HDF5 file receiving 2D results ([2D_OPTIONS] OUTPUT_FILE). "
           "Relative paths resolve against the input file's folder. Leave "
           "blank to use <model>.2d.h5 next to the input file."));
    auto *outBrowse = new QPushButton(tr("Browse…"), outRow);
    connect(outBrowse, &QPushButton::clicked, this, [this]() {
        QString start = m_output2DFileEdit->text().trimmed();
        if (start.isEmpty() && ctx_.modelLayer())
            start = QFileInfo(ctx_.modelLayer()->modelFilePath()).absolutePath();
        const QString f = QFileDialog::getSaveFileName(this, tr("2D results file"), start,
                                                       tr("HDF5 results (*.h5);;All files (*)"));
        if (!f.isEmpty())
            m_output2DFileEdit->setText(f);
    });
    outRowLay->addWidget(m_output2DFileEdit, 1);
    outRowLay->addWidget(outBrowse);
    outForm->addRow(tr("2D results file:"), outRow);

    // ── E1 — storage precision / compression / cadence / variable selection ──
    m_output2DPrecisionCombo = new QComboBox(outGroup);
    m_output2DPrecisionCombo->setObjectName(QStringLiteral("output2DPrecisionCombo"));
    m_output2DPrecisionCombo->addItem(tr("Single (float32, half the size)"),
                                      QStringLiteral("FLOAT32"));
    m_output2DPrecisionCombo->addItem(tr("Double (float64, bit-exact)"), QStringLiteral("FLOAT64"));
    m_output2DPrecisionCombo->setToolTip(
        tr("Storage type of every time-varying dataset in the 2D results file "
           "([2D_OPTIONS] OUTPUT_PRECISION). The solver always runs in double; "
           "float32 storage keeps ~7 significant digits, ample for depth, head "
           "and velocity rendering, and halves the file. Choose float64 for "
           "bit-exact regression comparisons."));
    outForm->addRow(tr("Precision:"), m_output2DPrecisionCombo);

    m_output2DCompressionSpin = new QSpinBox(outGroup);
    m_output2DCompressionSpin->setObjectName(QStringLiteral("output2DCompressionSpin"));
    m_output2DCompressionSpin->setRange(0, 9);
    m_output2DCompressionSpin->setSpecialValueText(tr("0 (off)"));
    m_output2DCompressionSpin->setToolTip(
        tr("HDF5 deflate level for the results datasets ([2D_OPTIONS] "
           "OUTPUT_COMPRESSION, 0–9). Levels above 0 also enable the shuffle "
           "filter, which typically halves float32 depth fields again on "
           "mostly-dry meshes. 4 is the default; 0 writes uncompressed chunks."));
    outForm->addRow(tr("Compression:"), m_output2DCompressionSpin);

    auto *stepRow = new QWidget(outGroup);
    auto *stepRowLay = new QHBoxLayout(stepRow);
    stepRowLay->setContentsMargins(0, 0, 0, 0);
    m_report2DStepSameBox = new QCheckBox(tr("Same as reporting step"), stepRow);
    m_report2DStepSameBox->setObjectName(QStringLiteral("report2DStepSameBox"));
    m_report2DStepSameBox->setToolTip(
        tr("Write a 2D frame every REPORT_STEP (the 1D reporting step). "
           "Untick to thin the 2D time axis to a longer multiple of it "
           "([2D_OPTIONS] REPORT_2D_STEP) — the 1D output keeps its own step."));
    m_report2DStepEdit = new QCustomTimespanEdit(stepRow);
    m_report2DStepEdit->setObjectName(QStringLiteral("report2DStepEdit"));
    m_report2DStepEdit->setToolTip(
        tr("2D frame interval ([2D_OPTIONS] REPORT_2D_STEP). Must be a whole "
           "multiple of REPORT_STEP; the engine refuses other values."));
    stepRowLay->addWidget(m_report2DStepSameBox);
    stepRowLay->addWidget(m_report2DStepEdit, 1);
    outForm->addRow(tr("2D report step:"), stepRow);
    connect(m_report2DStepSameBox, &QCheckBox::toggled, this, [this](bool same) {
        m_report2DStepEdit->setEnabled(!same);
        if (same && m_schedule.reportStepSeconds)
            setFractionalTimespanSeconds(m_report2DStepEdit, m_schedule.reportStepSeconds());
        updateOutputSizeEstimate();
    });
    connect(m_report2DStepEdit, &QCustomTimespanEdit::totalSecondsChanged, this,
            [this](qint64) { updateOutputSizeEstimate(); });

    // Variables checklist — one row per engine dataset group, in bit order.
    // The tooltip names the GUI consumers so a user knows what grays out.
    auto *varsBox = new QWidget(outGroup);
    auto *varsLay = new QVBoxLayout(varsBox);
    varsLay->setContentsMargins(0, 0, 0, 0);
    m_report2DVarsList = new QListWidget(varsBox);
    m_report2DVarsList->setObjectName(QStringLiteral("report2DVarsList"));
    m_report2DVarsList->setSelectionMode(QAbstractItemView::NoSelection);
    m_report2DVarsList->setToolTip(
        tr("Dataset groups written to the 2D results file ([2D_OPTIONS] "
           "REPORT_2D_VARIABLES). Unticked groups are absent from the file; "
           "available GUI views depend on the groups present. Some groups "
           "require external post-processing. Depth is always written."));
    struct VarDoc {
        const char *token;
        const char *label;
        const char *tip;
    };
    static const VarDoc kVarDocs[] = {
        {"DEPTH", "Depth & head (per cell)",
         "Mesh2_face_depth / Mesh2_face_head — depth fill, contour bands and "
         "lines, cell depth / HGL plots. Always written."},
        {"VELOCITY", "Velocity (per cell)",
         "Mesh2_face_vx / Mesh2_face_vy — cell-centered velocity components. "
         "When written, flow streaks use them (interpolated through mesh vertices); "
         "otherwise the GUI reconstructs velocity from edge fluxes."},
        {"EDGE_FLUX", "Edge fluxes (per edge)",
         "Mesh2_edge_flux — velocity vectors and velocity magnitude symbology, "
         "edge flow / flux plots, velocity plots."},
        {"NODE_HEAD", "Vertex head & depth (per vertex)",
         "Mesh2_node_head / Mesh2_node_depth — smooth (vertex-interpolated) "
         "depth rendering and flood-extent isolines; without them the GUI "
         "falls back to a coarser cell-average reconstruction."},
        {"SPECIES", "Water quality (per cell × species)",
         "Mesh2_face_species_conc — per-cell concentrations for enabled "
         "species; each written species is a mesh result variable for 2D "
         "symbology, the results tables and export. Use the species list "
         "below to select which species are written."},
        {"RAINFALL", "Rainfall (per cell)",
         "Mesh2_face_rainfall / Mesh2_face_rain_cum — cell rainfall intensity "
         "and cumulative rain-volume plots."},
        {"INFILTRATION", "Infiltration (per cell)",
         "Mesh2_face_infil_rate / Mesh2_face_infil_cum — infiltration-rate "
         "and cumulative-loss plots and color ramps."},
        {"COUPLING", "1D↔2D exchange (per cell)",
         "Mesh2_face_coupling_flux / Mesh2_face_net_source — signed exchange "
         "and net-source rates (m/s), positive into the mesh. Native junction "
         "exchange is averaged over the last completed surface interval."},
        {"GRADIENTS", "Reconstruction gradients (diagnostic)",
         "Mesh2_face_grad_* (4 fields) — solver diagnostics only."},
        {"HEAT", "Heat (per cell)",
         "Mesh2_face_water_temperature and, for the mesh bed and ground column "
         "processes that run, the bed and soil temperatures, energies and heat "
         "budgets (Mesh2_face_bed_*, Mesh2_face_soil_*) — mesh result variables "
         "for 2D symbology and the results tables."},
        {"TURBULENCE", "Turbulent viscosity and strain",
         "Horizontal eddy viscosity (background plus closure) and strain-rate maps; "
         "written when mixing is enabled."},
        {"CONTINUITY", "Continuity error (diagnostic)",
         "Mesh2_face_continuity_err (+ its envelope) — solver diagnostics only."},
        {"ENVELOPES", "Run statistics (once per run)",
         "Per-cell statistics over the whole run, for map rows and the flood-extent envelope: "
         "maximum depth and speed (Mesh2_face_max_depth / _max_velocity), maximum and minimum "
         "water surface elevation (_max_head / _min_head), time-weighted mean depth and "
         "velocity (_mean_depth / _mean_vx / _mean_vy), the velocity at the maximum speed "
         "(_peak_vx / _peak_vy) and the times of maximum depth and speed (_time_max_depth / "
         "_time_max_velocity, hours from the start). One value per cell, negligible size."},
    };
    const int nVars = swmm_2d_output_variable_count();
    for (int i = 0; i < nVars; ++i) {
        const QString token = QString::fromLatin1(swmm_2d_output_variable_name(i));
        const VarDoc *doc = nullptr;
        for (const VarDoc &d : kVarDocs)
            if (token.compare(QLatin1String(d.token), Qt::CaseInsensitive) == 0) {
                doc = &d;
                break;
            }
        auto *item = new QListWidgetItem(doc ? tr("%1  [%2]").arg(tr(doc->label), token) : token,
                                         m_report2DVarsList);
        item->setData(Qt::UserRole, i);
        item->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
        item->setCheckState(Qt::Unchecked);
        if (doc)
            item->setToolTip(tr(doc->tip));
        if (token.compare(QLatin1String("DEPTH"), Qt::CaseInsensitive) == 0) {
            item->setCheckState(Qt::Checked);
            item->setFlags(Qt::ItemIsUserCheckable); // always on, not editable
        }
    }
    m_report2DVarsList->setFixedHeight(m_report2DVarsList->sizeHintForRow(0) * std::max(1, nVars) +
                                       6);

    auto *presetRow = new QWidget(varsBox);
    auto *presetLay = new QHBoxLayout(presetRow);
    presetLay->setContentsMargins(0, 0, 0, 0);
    auto addPreset = [&](const QString &label, const char *preset, const QString &tip) {
        auto *b = new QPushButton(label, presetRow);
        b->setObjectName(QStringLiteral("report2DPreset_") + QLatin1String(preset));
        b->setToolTip(tip);
        connect(b, &QPushButton::clicked, this,
                [this, preset]() { setReportVarsMask(swmm_2d_output_variable_mask(preset)); });
        presetLay->addWidget(b);
    };
    addPreset(tr("Default"), "DEFAULT",
              tr("Everything the GUI renders or plots; drops the solver "
                 "diagnostics (exchange, gradients, continuity)."));
    addPreset(tr("Minimal"), "MINIMAL",
              tr("Depth, vertex head and run maxima only — smallest file that "
                 "still animates depth."));
    addPreset(tr("All"), "ALL", tr("Every dataset group, including diagnostics."));
    presetLay->addStretch();
    varsLay->addWidget(m_report2DVarsList);
    varsLay->addWidget(presetRow);
    outForm->addRow(tr("Variables:"), varsBox);
    connect(m_report2DVarsList, &QListWidget::itemChanged, this,
            [this](QListWidgetItem *) { updateOutputSizeEstimate(); });

    // Species sub-list — pollutants + MSX species; "All" keeps every row the
    // 2D transport solver carries (including age / temperature when enabled).
    auto *spBox = new QWidget(outGroup);
    auto *spLay = new QVBoxLayout(spBox);
    spLay->setContentsMargins(0, 0, 0, 0);
    m_report2DAllSpeciesBox = new QCheckBox(tr("All transported species"), spBox);
    m_report2DAllSpeciesBox->setObjectName(QStringLiteral("report2DAllSpeciesBox"));
    m_report2DAllSpeciesBox->setToolTip(
        tr("Write every species row the 2D transport solver carries "
           "([2D_OPTIONS] REPORT_2D_SPECIES ALL). Untick to keep only the "
           "names ticked below."));
    m_report2DSpeciesList = new QListWidget(spBox);
    m_report2DSpeciesList->setObjectName(QStringLiteral("report2DSpeciesList"));
    m_report2DSpeciesList->setSelectionMode(QAbstractItemView::NoSelection);
    m_report2DSpeciesList->setToolTip(
        tr("Species rows kept in Mesh2_face_species_conc "
           "([2D_OPTIONS] REPORT_2D_SPECIES). Names not in the model are "
           "ignored by the engine."));
    if (SWMM_Engine e = ctx_.engine()) {
        const int nPol = swmm_pollutant_count(e);
        for (int i = 0; i < nPol; ++i) {
            const char *id = swmm_pollutant_id(e, i);
            if (!id || !*id)
                continue;
            auto *it = new QListWidgetItem(QString::fromUtf8(id), m_report2DSpeciesList);
            it->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
            it->setCheckState(Qt::Unchecked);
            it->setToolTip(tr("[POLLUTANTS] %1").arg(QString::fromUtf8(id)));
        }
        const int nSp = swmm_reaction_species_count(e);
        for (int i = 0; i < nSp; ++i) {
            char name[128] = {};
            char units[32] = {};
            int isWall = 0;
            double atol = 0.0, rtol = 0.0;
            if (swmm_reaction_species_get(e, i, name, sizeof(name), &isWall, units, sizeof(units),
                                          &atol, &rtol) != 0)
                continue;
            if (!name[0])
                continue;
            const QString nm = QString::fromUtf8(name);
            if (!m_report2DSpeciesList->findItems(nm, Qt::MatchFixedString).isEmpty())
                continue;
            auto *it = new QListWidgetItem(nm, m_report2DSpeciesList);
            it->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
            it->setCheckState(Qt::Unchecked);
            it->setToolTip(tr("[REACTION_SPECIES] %1").arg(nm));
        }
    }
    m_report2DSpeciesList->setFixedHeight(m_report2DSpeciesList->sizeHintForRow(0) *
                                              std::clamp(m_report2DSpeciesList->count(), 1, 6) +
                                          6);
    spLay->addWidget(m_report2DAllSpeciesBox);
    spLay->addWidget(m_report2DSpeciesList);
    outForm->addRow(tr("Species:"), spBox);
    connect(m_report2DAllSpeciesBox, &QCheckBox::toggled, this, [this](bool all) {
        m_report2DSpeciesList->setEnabled(!all);
        updateOutputSizeEstimate();
    });
    connect(m_report2DSpeciesList, &QListWidget::itemChanged, this,
            [this](QListWidgetItem *) { updateOutputSizeEstimate(); });

    m_output2DSizeLabel = new QLabel(QStringLiteral("—"), outGroup);
    m_output2DSizeLabel->setObjectName(QStringLiteral("output2DSizeLabel"));
    m_output2DSizeLabel->setWordWrap(true);
    m_output2DSizeLabel->setToolTip(
        tr("Rough uncompressed size of the time-varying datasets: frames × "
           "(selected fields × cells / vertices / edges) × bytes per value. "
           "Compression typically shrinks it 2–5×; mesh geometry is not counted."));
    outForm->addRow(tr("Estimated size:"), m_output2DSizeLabel);
    connect(m_output2DPrecisionCombo, &QComboBox::currentIndexChanged, this,
            [this](int) { updateOutputSizeEstimate(); });
    connect(m_output2DCompressionSpin, &QSpinBox::valueChanged, this,
            [this](int) { updateOutputSizeEstimate(); });

    outputLay->addWidget(outGroup);
    outputLay->addStretch();

    t2HydLay->addStretch();
    t2AmrLay->addStretch();
    t2MshLay->addStretch();
    t2CplLay->addStretch();
    t2PrcLay->addStretch();
    t2TrnLay->addStretch();

    m_tabs->addTab(t2Hyd, tr("Hydrodynamics"));
    m_tabs->addTab(m_amrTab, tr("Adaptive Mesh"));
    m_tabs->addTab(t2Msh, tr("Wetting && Drying"));
    m_tabs->addTab(t2Cpl, tr("Coupling"));
    m_tabs->addTab(t2Prc, tr("Processes"));
    m_tabs->addTab(buildWindTab(), tr("Wind"));
    m_tabs->addTab(t2Trn, tr("Transport"));
}

QWidget *TwoDPage::buildWindTab()
{
    m_windTab = new QWidget(m_tabs);
    auto *lay = new QVBoxLayout(m_windTab);

    m_windDiffusiveLabel =
        new QLabel(tr("Wind needs the full shallow-water or local inertial equation. This model "
                      "uses diffusive wave, so the run would stop at the start. Change the "
                      "momentum equation on the Hydrodynamics tab, or turn wind off."),
                   m_windTab);
    m_windDiffusiveLabel->setObjectName(QStringLiteral("windDiffusiveLabel"));
    m_windDiffusiveLabel->setWordWrap(true);
    m_windDiffusiveLabel->setStyleSheet(
        QStringLiteral("QLabel { color: %1; border: 1px solid %1; border-radius: 6px; "
                       "padding: 6px; }")
            .arg(ThemeManager::instance()->colors().warning.name(QColor::HexRgb)));
    lay->addWidget(m_windDiffusiveLabel);

    auto *windGroup = new QGroupBox(tr("Wind on the water surface"), m_windTab);
    auto *windLay = new QVBoxLayout(windGroup);
    m_windBox = new QCheckBox(tr("Wind pushes the 2D water surface"), windGroup);
    m_windBox->setObjectName(QStringLiteral("windStressBox"));
    m_windBox->setToolTip(tr("[2D_OPTIONS] WIND_STRESS. Adds the drag of the wind on the water "
                             "surface to the 2D momentum."));
    windLay->addWidget(m_windBox);

    m_windSourceArea = new QWidget(windGroup);
    auto *form = new QFormLayout(m_windSourceArea);
    form->setContentsMargins(0, 0, 0, 0);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    windLay->addWidget(m_windSourceArea);

    m_windSourceCombo = new QComboBox(m_windSourceArea);
    m_windSourceCombo->setObjectName(QStringLiteral("windSourceCombo"));
    m_windSourceCombo->addItem(tr("Time series (one wind over the whole mesh)"),
                               QStringLiteral("SERIES"));
    m_windSourceCombo->addItem(tr("A program, during the run (per cell, through the API)"),
                               QStringLiteral("PROGRAM"));
    form->addRow(tr("Wind comes from:"), m_windSourceCombo);

    auto seriesRow = [&](const QString &label, QComboBox *&combo, const char *name, int slot,
                         const std::function<QWidget *(QWidget *)> &units) {
        auto *row = new QWidget(m_windSourceArea);
        auto *rowLay = new QHBoxLayout(row);
        rowLay->setContentsMargins(0, 0, 0, 0);
        combo = new SeriesCombo(row);
        combo->setObjectName(QLatin1String(name));
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength(18);
        rowLay->addWidget(combo, 1);
        rowLay->addWidget(units(row));
        QPushButton *button = m_windEditBtn[slot] = new QPushButton(tr("Edit series…"), row);
        button->setObjectName(QLatin1String(name) + QStringLiteral("Edit"));
        button->setAutoDefault(false);
        button->setEnabled(false); // until setSeriesEditor()
        rowLay->addWidget(button);
        form->addRow(label, row);
        connect(combo, &QComboBox::currentIndexChanged, this, [this] {
            updateWindPeak();
            refreshWindTab();
        });
        connect(button, &QPushButton::clicked, this, [this, combo] {
            const QString picked = m_seriesEditor(combo->currentData().toString());
            if (!ctx_.engine())
                return; // the model closed while the editor was open
            // The editor can add, rename and delete series: refill both lists.
            const QString speed = m_windSpeedCombo->currentData().toString();
            const QString direction = m_windDirectionCombo->currentData().toString();
            const bool isSpeed = combo == m_windSpeedCombo;
            fillWindSeries(m_windSpeedCombo, isSpeed && !picked.isEmpty() ? picked : speed);
            fillWindSeries(m_windDirectionCombo,
                           !isSpeed && !picked.isEmpty() ? picked : direction);
            updateWindPeak();
            refreshWindTab();
        });
    };
    seriesRow(tr("Speed at 10 m:"), m_windSpeedCombo, "windSpeedCombo", 0, [this](QWidget *row) {
        m_windUnitsCombo = new QComboBox(row);
        m_windUnitsCombo->setObjectName(QStringLiteral("windUnitsCombo"));
        m_windUnitsCombo->setToolTip(tr("[2D_OPTIONS] WIND_SPEED_UNITS: the units the speed "
                                        "series is written in."));
        m_windUnitsCombo->setAccessibleName(tr("Speed units"));
        m_windUnitsCombo->addItem(tr("m/s"), QStringLiteral("MPS"));
        m_windUnitsCombo->addItem(tr("knots"), QStringLiteral("KNOTS"));
        m_windUnitsCombo->addItem(tr("mph"), QStringLiteral("MPH"));
        m_windUnitsCombo->addItem(tr("ft/s"), QStringLiteral("FPS"));
        m_windUnitsCombo->addItem(tr("km/h"), QStringLiteral("KPH"));
        return m_windUnitsCombo;
    });
    m_windSpeedCombo->setToolTip(tr("[2D_OPTIONS] WIND_SPEED_SERIES: wind speed 10 m above the "
                                    "ground."));
    seriesRow(tr("Direction it blows from:"), m_windDirectionCombo, "windDirectionCombo", 1,
              [](QWidget *row) { return new QLabel(TwoDPage::tr("degrees"), row); });
    m_windDirectionCombo->setToolTip(
        tr("[2D_OPTIONS] WIND_DIRECTION_SERIES: degrees clockwise from map north; 270 blows "
           "from the west and pushes water east."));

    m_windMissingLabel = new QLabel(tr("Choose a speed series and a direction series, or let a "
                                       "program set the wind."),
                                    m_windSourceArea);
    m_windMissingLabel->setObjectName(QStringLiteral("windMissingLabel"));
    m_windMissingLabel->setWordWrap(true);
    m_windMissingLabel->setStyleSheet(theme::errorTextStyle());
    form->addRow(QString(), m_windMissingLabel);

    auto *peakRow = new QWidget(m_windSourceArea);
    auto *peakLay = new QHBoxLayout(peakRow);
    peakLay->setContentsMargins(0, 0, 0, 0);
    m_windArrow = new WindArrow(peakRow);
    m_windArrow->setObjectName(QStringLiteral("windArrow"));
    m_windArrow->setAccessibleName(tr("Arrow showing the way the wind pushes the water"));
    m_windPeakLabel = new QLabel(peakRow);
    m_windPeakLabel->setObjectName(QStringLiteral("windPeakLabel"));
    m_windPeakLabel->setWordWrap(true);
    m_windPeakLabel->setToolTip(tr("The highest value in the speed series, and the direction at "
                                   "that time, whether or not the run reaches it."));
    peakLay->addWidget(m_windArrow);
    peakLay->addWidget(m_windPeakLabel, 1);
    form->addRow(tr("Strongest wind:"), peakRow);

    m_windProgramLabel =
        new QLabel(tr("The surface stays calm until a program sets the wind with "
                      "swmm_2d_force_wind_bulk() or Python force_wind_bulk(). A run started from "
                      "this window has no wind. Not available with the dynamic adaptive mesh."),
                   m_windSourceArea);
    m_windProgramLabel->setObjectName(QStringLiteral("windProgramLabel"));
    m_windProgramLabel->setWordWrap(true);
    form->addRow(QString(), m_windProgramLabel);
    lay->addWidget(windGroup);

    m_windDragGroup = new QGroupBox(tr("Drag and depth"), m_windTab);
    m_windDragGroup->setObjectName(QStringLiteral("windDragGroup"));
    auto *dragForm = new QFormLayout(m_windDragGroup);
    dragForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_windDragCombo = new QComboBox(m_windDragGroup);
    m_windDragCombo->setObjectName(QStringLiteral("windDragCombo"));
    m_windDragCombo->addItem(tr("Wu (1982), rises with wind speed; default"),
                             QStringLiteral("WU1982"));
    m_windDragCombo->addItem(tr("Constant coefficient"), QStringLiteral("CONSTANT"));
    m_windDragCombo->setToolTip(tr("[2D_OPTIONS] WIND_DRAG. Wu (1982): coefficient = "
                                   "(0.8 + 0.065 × speed in m/s) ÷ 1000, up to the largest "
                                   "coefficient."));
    dragForm->addRow(tr("Drag law:"), m_windDragCombo);

    // One line of short number fields, each followed by its note.
    auto numberRow = [this](std::initializer_list<QWidget *> widgets) {
        auto *row = new QWidget(m_windDragGroup);
        auto *rowLay = new QHBoxLayout(row);
        rowLay->setContentsMargins(0, 0, 0, 0);
        for (QWidget *w : widgets)
            rowLay->addWidget(w);
        rowLay->addStretch();
        return row;
    };
    auto number = [this](QLineEdit *&edit, const char *name) {
        edit = new QLineEdit(m_windDragGroup);
        edit->setObjectName(QLatin1String(name));
        edit->setMaximumWidth(100);
        connect(edit, &QLineEdit::textChanged, this, [this] { refreshWindTab(); });
        return edit;
    };
    m_windCdMaxNote = new QLabel(m_windDragGroup);
    dragForm->addRow(tr("Largest coefficient:"),
                     numberRow({number(m_windCdMaxEdit, "windCdMaxEdit"), m_windCdMaxNote}));
    dragForm->addRow(tr("Drag coefficient:"), numberRow({number(m_windCdEdit, "windCdEdit")}));
    m_windMinDepthSpin = new QDoubleSpinBox(m_windDragGroup);
    m_windMinDepthSpin->setObjectName(QStringLiteral("windMinDepthSpin"));
    m_windMinDepthSpin->setRange(0.0, 100.0);
    m_windMinDepthSpin->setDecimals(3);
    m_windMinDepthSpin->setSingleStep(0.01);
    m_windMinDepthSpin->setSuffix(QStringLiteral(" m"));
    m_windMinDepthSpin->setToolTip(tr("[2D_OPTIONS] WIND_MIN_DEPTH. Always meters, whatever the "
                                      "flow units."));
    dragForm->addRow(
        tr("Full wind from depth:"),
        numberRow({m_windMinDepthSpin,
                   new QLabel(tr("fades out in shallower water, to none at the dry depth"),
                              m_windDragGroup)}));
    dragForm->addRow(tr("Density of water:"),
                     numberRow({number(m_windWaterDensityEdit, "windWaterDensityEdit"),
                                new QLabel(tr("kg/m³; 1000 for fresh water"), m_windDragGroup),
                                new QLabel(tr("Air:"), m_windDragGroup),
                                number(m_windAirDensityEdit, "windAirDensityEdit"),
                                new QLabel(tr("kg/m³"), m_windDragGroup)}));
    lay->addWidget(m_windDragGroup);

    m_windCpuLabel =
        new QLabel(tr("With wind on, the 2D surface runs on the CPU solver."), m_windTab);
    m_windCpuLabel->setObjectName(QStringLiteral("windCpuLabel"));
    lay->addWidget(m_windCpuLabel);
    lay->addStretch();

    connect(m_windBox, &QCheckBox::toggled, this, [this] { refreshWindTab(); });
    for (QComboBox *combo : {m_windSourceCombo, m_windUnitsCombo, m_windDragCombo})
        connect(combo, &QComboBox::currentIndexChanged, this, [this] { refreshWindTab(); });
    return m_windTab;
}

void TwoDPage::fillWindSeries(QComboBox *combo, const QString &name)
{
    QSignalBlocker block(combo);
    combo->clear();
    combo->addItem(tr("Choose a time series…"), QString());
    for (const QString &series : timeSeriesNames(ctx_.engine()))
        combo->addItem(series, series);
    int index = name.isEmpty() ? 0 : combo->findData(name, Qt::UserRole, Qt::MatchFixedString);
    if (index < 0) {
        combo->addItem(tr("%1 (not in this model)").arg(name), name);
        index = combo->count() - 1;
    }
    combo->setCurrentIndex(index);
}

void TwoDPage::updateWindPeak()
{
    m_windPeakKnown = false;
    const auto speed = seriesPoints(ctx_.engine(), m_windSpeedCombo->currentData().toString());
    const auto from = seriesPoints(ctx_.engine(), m_windDirectionCombo->currentData().toString());
    if (speed.empty() || from.empty())
        return;
    const auto peak =
        *std::max_element(speed.begin(), speed.end(),
                          [](const auto &a, const auto &b) { return a.second < b.second; });
    m_windPeakSpeed = std::max(0.0, peak.second);
    // The engine's rule: end values are held, and the turn between points takes the shorter arc.
    const auto next = std::lower_bound(from.begin(), from.end(), peak.first,
                                       [](const auto &p, double x) { return p.first < x; });
    if (next == from.begin())
        m_windPeakFrom = from.front().second;
    else if (next == from.end())
        m_windPeakFrom = from.back().second;
    else {
        const auto &a = *(next - 1), &b = *next;
        m_windPeakFrom = a.second + (peak.first - a.first) / (b.first - a.first) *
                                        std::remainder(b.second - a.second, 360.0);
    }
    m_windPeakFrom -= 360.0 * std::floor(m_windPeakFrom / 360.0);
    m_windPeakKnown = true;
}

void TwoDPage::refreshWindTab()
{
    const bool on = m_windBox->isChecked();
    const bool program = m_windSourceCombo->currentData() == QLatin1String("PROGRAM");
    const bool constant = m_windDragCombo->currentData() == QLatin1String("CONSTANT");
    const bool noSpeed = m_windSpeedCombo->currentData().toString().isEmpty();
    const bool noDirection = m_windDirectionCombo->currentData().toString().isEmpty();
    m_windDiffusiveLabel->setVisible(on && m_momentum2DCombo->currentData() ==
                                               QLatin1String("DIFFUSIVE_WAVE"));
    m_windSourceArea->setEnabled(on);
    m_windDragGroup->setEnabled(on);
    m_windCpuLabel->setVisible(on);

    auto *form = qobject_cast<QFormLayout *>(m_windSourceArea->layout());
    form->setRowVisible(m_windSpeedCombo->parentWidget(), !program);
    form->setRowVisible(m_windDirectionCombo->parentWidget(), !program);
    form->setRowVisible(m_windMissingLabel, on && !program && (noSpeed || noDirection));
    form->setRowVisible(m_windPeakLabel->parentWidget(),
                        on && !program && !noSpeed && !noDirection);
    form->setRowVisible(m_windProgramLabel, program);

    auto *dragForm = qobject_cast<QFormLayout *>(m_windDragGroup->layout());
    dragForm->setRowVisible(m_windCdMaxEdit->parentWidget(), !constant);
    dragForm->setRowVisible(m_windCdEdit->parentWidget(), constant);
    bool capOk = false, cdOk = false, airOk = false;
    const double cap = m_windCdMaxEdit->text().trimmed().toDouble(&capOk);
    const double cd = m_windCdEdit->text().trimmed().toDouble(&cdOk);
    const double air = m_windAirDensityEdit->text().trimmed().toDouble(&airOk);
    m_windCdMaxNote->setText(capOk
                                 ? tr("Wu's law stops rising here, at about %1 m/s")
                                       .arg(std::max(0.0, (cap * 1000.0 - 0.8) / 0.065), 0, 'f', 0)
                                 : QString());

    if (!m_windPeakKnown) {
        m_windArrow->setVisible(false);
        m_windPeakLabel->setText(tr("One of these series has no values yet."));
        return;
    }
    // The factors of Options2DHandler.cpp, WIND_SPEED_UNITS.
    static const QHash<QString, double> factors{{QStringLiteral("MPS"), 1.0},
                                                {QStringLiteral("KNOTS"), 1852.0 / 3600.0},
                                                {QStringLiteral("MPH"), 0.44704},
                                                {QStringLiteral("FPS"), 0.3048},
                                                {QStringLiteral("KPH"), 1.0 / 3.6}};
    const double speed =
        m_windPeakSpeed * factors.value(m_windUnitsCombo->currentData().toString(), 1.0);
    const double coefficient = constant ? cd : std::min((0.8 + 0.065 * speed) * 1e-3, cap);
    QString text = tr("%1 m/s from %2° (%3), pushing water %4.")
                       .arg(speed, 0, 'f', 1)
                       .arg(std::lround(m_windPeakFrom) % 360)
                       .arg(compassPoint(m_windPeakFrom), compassPoint(m_windPeakFrom + 180.0));
    if (airOk && (constant ? cdOk : capOk))
        text += QLatin1Char(' ') + tr("Coefficient %1, stress %2 N/m².")
                                       .arg(coefficient, 0, 'f', 5)
                                       .arg(air * coefficient * speed * speed, 0, 'f', 2);
    m_windArrow->setVisible(true);
    static_cast<WindArrow *>(m_windArrow)->setToward(m_windPeakFrom + 180.0);
    m_windPeakLabel->setText(text);
}

void TwoDPage::tagWidgets()
{
    for (int c = 0; c < 4; ++c)
        tagOption(m_transport2DBox[c], transport2DKey(c));
    tagOption(m_dispersionCoefficient, "DISPERSION");
    tagOption(m_maxTimestepSpin, "MAX_TIMESTEP");
    tagOption(m_dryDepthSpin, "DRY_DEPTH");
    tagOption(m_limiterEpsSpin, "LIMITER_EPSILON");
    tagOption(m_fluxDhEpsSpin, "FLUX_DH_EPS");
    tagOption(m_cellClosureCombo, "CELL_CLOSURE");
    tagOption(m_faceReconCombo, "FACE_RECONSTRUCTION");
    tagOption(m_vfrMinWetFracSpin, "VFR_MIN_WET_FRAC");
    tagOption(m_couplingCdSpin, "COUPLING_CD");
    tagOption(m_couplingSyncSpin, "COUPLING_SYNC");
    tagOption(m_couplingLawCombo, "COUPLING_LAW");
    tagOption(m_couplingCoeffsCombo, "COUPLING_COEFFS");
    tagOption(m_couplingHeadCombo, "COUPLING_HEAD");
    tagOption(m_couplingPondCombo, "COUPLING_POND_MODE");
    tagOption(m_couplingPondRelaxSpin, "COUPLING_POND_RELAX");
    tagOption(m_couplingRimBandSpin, "COUPLING_RIM_BAND");
    tagOption(m_couplingEqualizeCombo, "COUPLING_EQUALIZE");
    tagOption(m_couplingBlowoutEdit, "COUPLING_BLOWOUT_DURATION");
    tagOption(m_couplingBlowoutEdit->findChild<QTimeEdit *>(), "COUPLING_BLOWOUT_DURATION");
    tagOption(m_rainfall2DModeCombo, "RAINFALL_MODE");
    tagOption(m_rainfall2DTagsBtn, "2D_RAINFALL");
    tagOption(m_report2DBox, "REPORT_2D");
    tagOption(m_thetaSpin, "THETA");
    tagOption(m_thetaReferenceStepSpin, "THETA_REFERENCE_STEP");
    tagOption(m_cflNumberSpin, "CFL_NUMBER");
    tagOption(m_ltsTiersSpin, "LTS_TIERS");
    tagOption(m_ltsWindowAlignCombo, "LTS_WINDOW_ALIGN");
    tagOption(m_hMoveSpin, "H_MOVE");
    tagOption(m_froudeMaxSpin, "FROUDE_MAX");
    tagOption(m_momentum2DCombo, "MOMENTUM_EQUATION");
    tagOption(m_coriolisCombo, "CORIOLIS");
    tagOption(m_coriolisLatitude, "CORIOLIS_LATITUDE");
    tagOption(m_coriolisF, "CORIOLIS_F");
    tagOption(m_turbulenceCombo, "TURBULENCE_MODEL");
    tagOption(m_smagorinskyCs, "SMAGORINSKY_CS");
    tagOption(m_eddyViscosityBackground, "EDDY_VISCOSITY_BACKGROUND");
    tagOption(m_mixingLengthCoefficient, "MIXING_LENGTH_COEFFICIENT");
    tagOption(m_reconOrder2DSpin, "RECONSTRUCTION_ORDER");
    tagOption(m_order2SchemeCombo, "ORDER2_TIME_SCHEME");
    tagOption(m_fluxPrecisionCombo, "FLUX_PRECISION");
    tagOption(m_advection2DBox, "ADVECTION");
    tagOption(m_backend2DCombo, "BACKEND");
    tagOption(m_couplingAreaAutoBox, "COUPLING_AREA");
    tagOption(m_couplingInFloodingBox, "COUPLING_IN_FLOODING");
    tagOption(m_frontRebuildCombo, "FRONT_REBUILD");
    tagOption(m_lazySourceLandingCombo, "LAZY_SOURCE_LANDING");
    tagOption(m_heatSurfaceCombo, "HEAT_SURFACE_EXCHANGE");
    tagOption(m_heatRadiativeCombo, "HEAT_RADIATIVE_EXCHANGE");
    tagOption(m_output2DFileEdit, "OUTPUT_FILE");
    tagOption(m_output2DPrecisionCombo, "OUTPUT_PRECISION");
    tagOption(m_output2DCompressionSpin, "OUTPUT_COMPRESSION");
    tagOption(m_report2DStepEdit, "REPORT_2D_STEP");
    tagOption(m_report2DStepEdit->findChild<QTimeEdit *>(), "REPORT_2D_STEP");
    tagOption(m_report2DStepSameBox, "REPORT_2D_STEP");
    tagOption(m_report2DVarsList, "REPORT_2D_VARIABLES");
    tagOption(m_report2DSpeciesList, "REPORT_2D_SPECIES");
    tagOption(m_infil2DStepEdit, "INFIL_STEP");
    tagOption(m_infil2DStepEdit->findChild<QTimeEdit *>(), "INFIL_STEP");
    tagOption(m_infil2DStepSameBox, "INFIL_STEP");
    tagOption(m_infil2DModeCombo, "INFILTRATION");
    tagOption(m_infil2DMethodCombo, "INFIL_DEFAULT_METHOD");
    tagOption(m_infil2DDestCombo, "INFIL_DESTINATION");
    tagOption(m_infilMemoryCombo, "INFIL_MEMORY");
    tagOption(m_evap2DCombo, "EVAPORATION");
    tagOption(m_gw2DEnableCombo, "GROUNDWATER");
    tagOption(m_gw2DEtCombo, "GW_ET");
    tagOption(m_gwLinkCombo, "LINK_SEEPAGE");
    tagOption(m_gwWilting, "WILTING_SUCTION");
    tagOption(m_amrModeCombo, "AMR");
    tagOption(m_amrTerrainTolSpin, "AMR_TERRAIN_TOL");
    tagOption(m_amrTerrainRatioSpin, "AMR_TERRAIN_RATIO");
    tagOption(m_amrSurfaceTolSpin, "AMR_SURFACE_TOL");
    tagOption(m_amrIntervalSpin, "AMR_INTERVAL");
    tagOption(m_amrMinLevelSpin, "AMR_MIN_LEVEL");
    tagOption(m_windBox, "WIND_STRESS");
    // The source decides whether the series are named at all, so it edits both keys.
    for (const char *key : {"WIND_SPEED_SERIES", "WIND_DIRECTION_SERIES"})
        tagOption(m_windSourceCombo, key);
    tagOption(m_windSpeedCombo, "WIND_SPEED_SERIES");
    tagOption(m_windDirectionCombo, "WIND_DIRECTION_SERIES");
    tagOption(m_windUnitsCombo, "WIND_SPEED_UNITS");
    tagOption(m_windDragCombo, "WIND_DRAG");
    tagOption(m_windCdEdit, "WIND_CD");
    tagOption(m_windCdMaxEdit, "WIND_CD_MAX");
    tagOption(m_windMinDepthSpin, "WIND_MIN_DEPTH");
    tagOption(m_windAirDensityEdit, "WIND_AIR_DENSITY");
    tagOption(m_windWaterDensityEdit, "WIND_WATER_DENSITY");
}

int TwoDPage::groundwaterRequested() const
{
    const auto mode = m_gw2DEnableCombo->currentData().toString();
    return mode == "NO" ? 0 : mode == "YES" ? 1 : -1;
}

bool TwoDPage::validate(QString *warn)
{
    // Adaptive Mesh (D2, D3): warnings, not refusals. The engine stops such a run at start.
    if (warn && m_amrModeCombo->property("engineSupported").toBool() &&
        m_amrModeCombo->currentData() == QLatin1String("DYNAMIC")) {
        if (!m_amrTreeValid)
            warn->append(tr("2D Surface Routing › Adaptive Mesh: Dynamic needs a valid refinement "
                            "tree (%1); the run will stop at start.\n")
                             .arg(m_amrTreeReason));
        for (const QString &conflict : amrConflicts())
            warn->append(tr("2D Surface Routing › Adaptive Mesh: Dynamic does not run with %1.\n")
                             .arg(conflict));
    }
    auto fail = [&](const QString &text) { if (warn) *warn = text; return false; };
    const QString rainfallProblem = m_rainfall2DTags->validateCommit();
    if (!rainfallProblem.isEmpty())
        return fail(rainfallProblem);
    // A warning only: mesh edits reach the engine at the next save.
    if (const QStringList unused = m_rainfall2DTags->unusedTags(); warn && !unused.isEmpty())
        warn->append(tr("2D Surface Routing › Processes: no mesh cell has the rainfall region "
                        "tag(s) %1; the run will stop at start.\n")
                         .arg(unused.join(QStringLiteral(", "))));
    if (m_dispersionCoefficient->property("engineSupported").toBool()) {
        const QString text = m_dispersionCoefficient->text().trimmed();
        bool number = true;
        const double d = text.isEmpty() ? 0.0 : text.toDouble(&number);
        if (!number || !std::isfinite(d) || d < 0)
            return fail(tr("Enter a finite, nonnegative 2D dispersion coefficient in m²/s."));
    }
    if (m_windBox->property("engineSupported").toBool()) {
        const auto number = [](const QLineEdit *edit, bool zeroOk) {
            bool ok = false;
            const double v = edit->text().trimmed().toDouble(&ok);
            return ok && std::isfinite(v) && (zeroOk ? v >= 0.0 : v > 0.0);
        };
        if (!number(m_windCdMaxEdit, true) || !number(m_windCdEdit, true))
            return fail(tr("Enter a finite, nonnegative wind drag coefficient."));
        if (!number(m_windWaterDensityEdit, false) || !number(m_windAirDensityEdit, true))
            return fail(
                tr("Enter a positive water density and a nonnegative air density in kg/m³."));
        if (m_windBox->isChecked()) {
            // Warnings, as for the adaptive mesh: the engine stops such a run at start.
            if (warn && m_momentum2DCombo->currentData() == QLatin1String("DIFFUSIVE_WAVE"))
                warn->append(tr("2D Surface Routing › Wind: the diffusive-wave equation takes no "
                                "wind; the run will stop at start.\n"));
            if (m_windSourceCombo->currentData() == QLatin1String("SERIES")) {
                const QStringList series = timeSeriesNames(ctx_.engine());
                for (const QComboBox *combo : {m_windSpeedCombo, m_windDirectionCombo}) {
                    const QString name = combo->currentData().toString();
                    if (name.isEmpty())
                        return fail(tr("Choose a wind speed series and a direction series, or let "
                                       "a program set the wind."));
                    if (warn && !series.contains(name, Qt::CaseInsensitive))
                        warn->append(tr("2D Surface Routing › Wind: the model has no time series "
                                        "named %1; the run will stop at start.\n")
                                         .arg(name));
                }
            }
        }
    }
    if (!m_momentumPhysicsGroup->property("engineSupported").toBool()) return true;
    const bool enabled = m_coriolisCombo->currentData() != "OFF" ||
                         m_turbulenceCombo->currentData() != "NONE";
    if (enabled && (m_momentum2DCombo->currentData() != "FULL_SWE" || m_ltsTiersSpin->value() != 1))
        return fail(tr("Coriolis and turbulence closures require full shallow-water equations and one timestep tier."));
    bool ok = false;
    const double latitude = m_coriolisLatitude->text().trimmed().toDouble(&ok);
    if ((!m_coriolisLatitude->text().trimmed().isEmpty() || m_coriolisCombo->currentData() == "LATITUDE") &&
        (!ok || !std::isfinite(latitude) || latitude < -90 || latitude > 90))
        return fail(tr("Enter a finite latitude between −90 and 90 degrees north."));
    const double f = m_coriolisF->text().trimmed().toDouble(&ok);
    if ((!m_coriolisF->text().trimmed().isEmpty() || m_coriolisCombo->currentData() == "CONSTANT_F") &&
        (!ok || !std::isfinite(f)))
        return fail(tr("Enter a finite Coriolis parameter in inverse seconds."));
    const double cs = m_smagorinskyCs->text().trimmed().toDouble(&ok);
    if (!ok || !std::isfinite(cs) || cs < 0)
        return fail(tr("Enter a finite, nonnegative Smagorinsky coefficient."));
    if (m_eddyViscosityBackground->property("engineSupported").toBool()) {
        const QString text = m_eddyViscosityBackground->text().trimmed();
        const double nu = text.isEmpty() ? 0.0 : text.toDouble(&ok);
        if ((!text.isEmpty() && !ok) || !std::isfinite(nu) || nu < 0)
            return fail(tr("Enter a finite, nonnegative background eddy viscosity in m²/s."));
    }
    if (m_mixingLengthCoefficient->property("engineSupported").toBool()) {
        const double c = m_mixingLengthCoefficient->text().trimmed().toDouble(&ok);
        if (!ok || !std::isfinite(c) || c < 0)
            return fail(tr("Enter a finite, nonnegative mixing-length coefficient."));
    }
    return true;
}

void TwoDPage::refreshGates()
{
    const QString momentum = m_momentum2DCombo->currentData().toString();
    const bool localInertial = (momentum == QLatin1String("LOCAL_INERTIAL"));
    if (m_momentumPhysicsGroup) {
        m_coriolisLatitudeRow->setVisible(m_coriolisCombo->currentData() == "LATITUDE");
        m_coriolisFRow->setVisible(m_coriolisCombo->currentData() == "CONSTANT_F");
        m_smagorinskyRow->setVisible(m_turbulenceCombo->currentData() == "SMAGORINSKY");
        m_mixingLengthRow->setVisible(m_turbulenceCombo->currentData() == "MIXING_LENGTH" &&
                                      m_mixingLengthCoefficient->property("engineSupported").toBool());
        m_eddyViscosityBackgroundRow->setVisible(
            m_turbulenceCombo->currentData() != "NONE" &&
            m_eddyViscosityBackground->property("engineSupported").toBool());
        const bool supported = m_momentumPhysicsGroup->property("engineSupported").toBool();
        m_momentumPhysicsStatus->setText(supported
            ? tr("Requires full shallow-water equations, one timestep tier, and uncoupled "
                 "surface hydraulics. Runs on CPU. Walls add no turbulent tangential drag. "
                 "Coriolis is generally relevant to larger water bodies and longer events.")
            : tr("The loaded engine does not support these optional momentum processes."));
    }

    // Preserve the authored ADVECTION value when changing closures: it only
    // controls the local-inertial face law, never the full-SWE flux.
    m_advection2DBox->setEnabled(localInertial);
    m_advection2DBox->setVisible(localInertial);
    m_advection2DStatusLabel->setVisible(!localInertial);
    m_advection2DStatusLabel->setText(
        momentum == QLatin1String("FULL_SWE")
            ? tr("Convective momentum flux is included automatically.")
            : tr("Convective momentum flux is omitted by the diffusive-wave equation."));

    // The time scheme matters only for full shallow-water at order 2. Like ADVECTION, the
    // authored value is kept while the combo is disabled.
    // The aligned LTS cycle needs more than one tier and an engine that knows the key.
    m_ltsWindowAlignCombo->setEnabled(m_ltsWindowAlignCombo->property("engineSupported").toBool() &&
                                      m_ltsTiersSpin->value() > 1);
    m_order2SchemeCombo->setEnabled(m_order2SchemeCombo->property("engineSupported").toBool() &&
                                    momentum == QLatin1String("FULL_SWE") &&
                                    m_reconOrder2DSpin->value() == 2);
    m_fluxPrecisionCombo->setEnabled(momentum == QLatin1String("FULL_SWE") &&
                                     m_reconOrder2DSpin->value() == 1);

    // Adaptive Mesh: list what the engine would refuse; change nothing (D3).
    if (m_amrConflictsLabel) {
        const QStringList conflicts = amrConflicts();
        m_amrConflictsLabel->setVisible(!conflicts.isEmpty());
        m_amrConflictsLabel->setText(
            conflicts.isEmpty() ? QString()
                                : tr("Dynamic does not run with:") + QStringLiteral("\n• ") +
                                      conflicts.join(QStringLiteral("\n• ")));
    }

    if (m_windTab)
        refreshWindTab();

    if (!m_gw2DGroup)
        return;
    // Tri-state: only an explicit "On" is a definite yes. Under Automatic the
    // answer depends on whether aquifer rows exist, which this dialog does not
    // count — so it leaves the destination free and lets the engine validate,
    // rather than guessing and locking a control the user cannot then change.
    const QString mode = m_gw2DEnableCombo->currentData().toString();
    const bool off = (mode == QLatin1String("NO"));
    char configured[80]{}, aquiferMode[80]{};
    const auto e = ctx_.engine();
    if (e) {
        swmm_gw2d_option_get(e, "CONFIGURED", configured, sizeof configured);
        swmm_gw2d_option_get(e, "MODE", aquiferMode, sizeof aquiferMode);
    }
    const auto state =
        groundwaterEtState(m_gw2DEtCombo->currentData().toString(), QString::fromUtf8(aquiferMode),
                           !off, QString::fromUtf8(configured) == "YES");
    m_gw2DEtCombo->setEnabled(!off);
    m_gwLinkCombo->setEnabled(!off);
    m_gwWiltingAuto->setEnabled(state.boundary);
    m_gwWilting->setEnabled(state.boundary && !m_gwWiltingAuto->isChecked());
    m_gwEtAllocation->setText(
        state.reason + " " +
        tr("Surface evaporation spends atmospheric demand first; soil ET uses the remainder. ") +
        openswmmvis::assignment::groundwaterEtForcingStatus(
            e, m_evap2DCombo->currentData().toString()));
    // Aquifer ownership is resolved from coverage. It is independent of
    // the ordinary bank's destination; never synthesize the obsolete token.
    if (m_infil2DDestCombo) {
        const int aq = m_infil2DDestCombo->findData(QStringLiteral("AQUIFER_2D"));
        if (auto *items = qobject_cast<QStandardItemModel *>(m_infil2DDestCombo->model()))
            if (auto *item = items->item(aq))
                item->setEnabled(false);
        m_infil2DDestCombo->setEnabled(true);
        m_infil2DDestCombo->setToolTip(tr(
            "Destination for ordinary surface-bank cells. Aquifer-owned cells compute their receiving capacity from the aquifer. Use Assign Groundwater → Review infiltration ownership to migrate obsolete destinations."));
        if (m_infil2DMethodCombo)
            m_infil2DMethodCombo->setEnabled(true);
    }

    // Name the [GW_*] authoring surface and what a run will do with it.
    int rows = 0;
    if (SWMM_Engine e = ctx_.engine()) {
        rows = std::max(0, swmm_gw_params_count(e)) + std::max(0, swmm_gw_sorption_count(e)) +
               std::max(0, swmm_gw_init_quality_count(e)) +
               std::max(0, swmm_gw_boundary_quality_count(e)) +
               std::max(0, swmm_gw_source_count(e));
    }
    const QString rowSummary =
        rows > 0 ? tr("%1 subsurface transport row(s) configured "
                      "([GW_TRANSPORT_PARAMS], [GW_SORPTION], [GW_INITIAL_QUALITY], "
                      "[GW_BOUNDARY_QUALITY], [GW_SOURCES]). These rows are saved "
                      "with the model.")
                       .arg(rows)
                 : tr("No subsurface transport rows configured.");
    m_gw2DStatusLabel->setText(
        rowSummary +
        tr(" Use Assign Groundwater for initial temperatures, concentrations and sources. "
           "Groundwater temperature transport carries heat with exchanged water. "
           "Porous soil heat storage and conduction are separate, opt-in processes: select POROUS_EQUILIBRIUM in Assign Groundwater and enable the required groundwater and heat-temperature transport parents. "
           "Their boundaries, material mixing and thermal resolution are configured under Assign Groundwater → Transport and thermal settings."));
}

void TwoDPage::readRefinementTree()
{
    // The tree the next run sees. A mesh generated in this session lives in its layer, and the
    // engine model keeps the old topology until the project reopens (swmm2dmeshlayer.h), so
    // the layer is the source then. Otherwise the engine's rows and its own closure check.
    // The layer is chosen as Save chooses the mesh it writes: the active one, else a sole one.
    const SWMM2DMeshLayer *generated = nullptr;
    if (SWMMVisProjectWindow *pw = ctx_.projectWindow(); pw && pw->canvas()) {
        SWMM2DMeshLayer *active = nullptr, *sole = nullptr;
        int count = 0;
        for (OpenSWMMVisLayer *l : pw->canvas()->layers())
            if (auto *ml = qobject_cast<SWMM2DMeshLayer *>(l)) {
                ++count;
                sole = ml;
                if (ml->isActiveMesh() && !active)
                    active = ml;
            }
        SWMM2DMeshLayer *chosen = active ? active : (count == 1 ? sole : nullptr);
        if (chosen && chosen->ownsGeneratedTopology())
            generated = chosen;
    }
    std::vector<int> base, split; // 3 and 4 ints a row
    int quads = 0, engineValid = 1;
    char why[512] = {};
    if (generated) {
        const mesh::MeshResult &m = generated->mesh();
        for (const auto &r : m.refineBase)
            base.insert(base.end(), {r.v1, r.v2, r.v3});
        for (const auto &r : m.refineSplit)
            split.insert(split.end(), {r.node, r.m12, r.m23, r.m31});
        quads = m.quadCount();
    } else if (SWMM_Engine e = ctx_.engine()) {
        int nb = 0, ns = 0;
        if (swmm_2d_refinement_count(e, &nb, &ns) == SWMM_OK && nb > 0) {
            base.resize(3 * static_cast<std::size_t>(nb));
            split.resize(4 * static_cast<std::size_t>(ns));
            if (swmm_2d_refinement_get(e, base.data(), static_cast<int>(base.size()),
                                       split.empty() ? nullptr : split.data(),
                                       static_cast<int>(split.size())) != SWMM_OK ||
                swmm_2d_refinement_check(e, &engineValid, why, sizeof why) != SWMM_OK) {
                base.clear();
                split.clear();
            }
        }
        swmm_2d_quad_count(e, &quads);
    }

    // Base nodes are 0..nb-1; split row i makes nodes nb+4i..nb+4i+3 the children of its node
    // (RefinementForest.hpp), one level below it. The depth is the deepest level.
    const int nb = static_cast<int>(base.size() / 3), ns = static_cast<int>(split.size() / 4);
    std::vector<int> level(static_cast<std::size_t>(nb) + 4 * static_cast<std::size_t>(ns), 0);
    int depth = 0;
    bool rowsInOrder = true;
    for (int i = 0; i < ns && rowsInOrder; ++i) {
        const int node = split[4 * static_cast<std::size_t>(i)];
        rowsInOrder = node >= 0 && node < nb + 4 * i;
        if (!rowsInOrder)
            break;
        for (int k = 0; k < 4; ++k)
            level[static_cast<std::size_t>(nb + 4 * i + k)] = level[node] + 1;
        depth = std::max(depth, level[node] + 1);
    }

    const QString remedy = tr("Generate the mesh with the terrain refinement method "
                              "Hierarchical (refinable) to run Dynamic.");
    m_amrTreeReason.clear();
    if (nb == 0)
        m_amrTreeReason = tr("the mesh has no refinement tree");
    else if (quads > 0)
        m_amrTreeReason = tr("the mesh has quadrilateral cells");
    else if (!rowsInOrder)
        m_amrTreeReason = tr("a split row names a cell that does not exist yet");
    else if (!engineValid)
        m_amrTreeReason = QString::fromUtf8(why).trimmed();
    m_amrTreeValid = m_amrTreeReason.isEmpty();

    const QString rows = (nb == 1 ? tr("1 base cell") : tr("%1 base cells").arg(nb)) +
                         QStringLiteral(", ") +
                         (ns == 1 ? tr("1 split") : tr("%1 splits").arg(ns)) +
                         QStringLiteral(", ") + tr("depth %1").arg(depth);
    m_amrTreeStatusLabel->setText(
        nb == 0 ? tr("None.") + QLatin1Char(' ') + remedy
        : m_amrTreeValid
            ? rows + (generated
                          ? tr(". The engine checks it against the cells when the run starts.")
                          : QStringLiteral("."))
            : rows + tr("; not usable: %1.").arg(m_amrTreeReason) + QLatin1Char(' ') + remedy);
    m_amrMinLevelSpin->setMaximum(depth);
    if (auto *items = qobject_cast<QStandardItemModel *>(m_amrModeCombo->model()))
        if (auto *item = items->item(m_amrModeCombo->findData(QStringLiteral("DYNAMIC"))))
            item->setEnabled(m_amrTreeValid); // D2; a model already saying Dynamic keeps it
}

QStringList TwoDPage::amrConflicts() const
{
    // What the engine refuses under AMR DYNAMIC (SurfaceRouter2D.cpp, initialize and
    // attachSolver), from the drafts in this dialog and the rows the model holds.
    QStringList out;
    if (!m_amrModeCombo || m_amrModeCombo->currentData() != QLatin1String("DYNAMIC"))
        return out;
    if (m_reconOrder2DSpin->value() == 2 &&
        m_order2SchemeCombo->currentData() == QLatin1String("RK2"))
        out << tr("the two-stage RK2 order-2 time scheme (Hydrodynamics, Reconstruction order)");
    if (m_momentumPhysicsGroup->property("engineSupported").toBool() &&
        (m_coriolisCombo->currentData() != QLatin1String("OFF") ||
         m_turbulenceCombo->currentData() != QLatin1String("NONE")))
        out << tr("Coriolis or turbulent mixing (Hydrodynamics, Optional momentum physics)");
    SWMM_Engine e = ctx_.engine();
    if (!e)
        return out;
    auto ext = [e](const char *key) {
        char buf[80] = {};
        swmm_options_get_ext(e, key, buf, sizeof buf);
        return QString::fromUtf8(buf).trimmed();
    };
    using SOD = SimulationOptionsDialog;
    const bool heatTransport =
        m_heatTransportDraft
            ? m_heatTransportDraft()
            : SOD::parseEngineBool(ctx_.option("HEAT_TRANSPORT", QStringLiteral("NO"))) ==
                  Qt::Checked;
    if (heatTransport &&
        (m_transport2DBox[SWMM_TRANSPORT_CLASS_TEMPERATURE]->isChecked() ||
         ext("HEAT_MODEL").compare(QLatin1String("COUPLED"), Qt::CaseInsensitive) == 0))
        out << tr("heat transport on the mesh (Quality & Transport, Heat transport; Transport, "
                  "Temperature)");
    char configured[80] = {};
    swmm_gw2d_option_get(e, "CONFIGURED", configured, sizeof configured);
    if (groundwaterRequested() != 0 && QString::fromUtf8(configured) == QLatin1String("YES"))
        out << tr("2D groundwater (Processes, Groundwater)");
    int snowMode = 0;
    double snowStep = 0.0;
    swmm_snow2d_get_options(e, &snowMode, &snowStep);
    if (SOD::parseEngineBool(ctx_.option("IGNORE_SNOWMELT", QStringLiteral("NO"))) != Qt::Checked &&
        snowMode != 2 && swmm_snow2d_defaults_count(e) + swmm_snow2d_cells_count(e) > 0)
        out << tr("mesh snow (the mesh's snow assignments)");
    int frozen = 0;
    if (swmm_frozen_ground_count(e, 1, &frozen) == SWMM_OK && frozen > 0)
        out << tr("frozen ground on the mesh ([2D_FROZEN_GROUND] rows)");
    return out;
}

unsigned TwoDPage::reportVarsMask() const
{
    unsigned mask = 0u;
    for (int r = 0; r < m_report2DVarsList->count(); ++r) {
        const QListWidgetItem *it = m_report2DVarsList->item(r);
        if (it->checkState() == Qt::Checked)
            mask |= 1u << it->data(Qt::UserRole).toInt();
    }
    return mask;
}

void TwoDPage::setReportVarsMask(unsigned mask)
{
    QSignalBlocker b(m_report2DVarsList);
    for (int r = 0; r < m_report2DVarsList->count(); ++r) {
        QListWidgetItem *it = m_report2DVarsList->item(r);
        const int bit = it->data(Qt::UserRole).toInt();
        const bool isDepth = bit == 0; // DEPTH is bit 0 and always on
        it->setCheckState((isDepth || (mask & (1u << bit))) ? Qt::Checked : Qt::Unchecked);
    }
    updateOutputSizeEstimate();
}

QString TwoDPage::reportSpeciesText() const
{
    if (m_report2DAllSpeciesBox->isChecked())
        return QStringLiteral("ALL");
    QStringList names;
    for (int r = 0; r < m_report2DSpeciesList->count(); ++r) {
        const QListWidgetItem *it = m_report2DSpeciesList->item(r);
        if (it->checkState() == Qt::Checked)
            names << it->text();
    }
    // Nothing ticked means "all" to the engine (empty list = unfiltered);
    // spell it out so the .inp reads as intended.
    return names.isEmpty() ? QStringLiteral("ALL") : names.join(QLatin1Char(' '));
}

void TwoDPage::setReportSpeciesText(const QString &text)
{
    QSignalBlocker b1(m_report2DAllSpeciesBox);
    QSignalBlocker b2(m_report2DSpeciesList);
    const QStringList names =
        text.split(QRegularExpression(QStringLiteral("[\\s,]+")), Qt::SkipEmptyParts);
    const bool all =
        names.isEmpty() || (names.size() == 1 &&
                            names.first().compare(QLatin1String("ALL"), Qt::CaseInsensitive) == 0);
    for (int r = 0; r < m_report2DSpeciesList->count(); ++r)
        m_report2DSpeciesList->item(r)->setCheckState(Qt::Unchecked);
    if (!all) {
        for (const QString &nm : names) {
            auto hits = m_report2DSpeciesList->findItems(nm, Qt::MatchFixedString);
            if (hits.isEmpty()) {
                // Name from the file that the model no longer declares — keep it
                // so the round trip does not silently drop it.
                auto *it = new QListWidgetItem(nm, m_report2DSpeciesList);
                it->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
                it->setToolTip(tr("Not declared in this model"));
                hits << it;
            }
            hits.first()->setCheckState(Qt::Checked);
        }
    }
    m_report2DAllSpeciesBox->setChecked(all);
    m_report2DSpeciesList->setEnabled(!all);
}

void TwoDPage::updateOutputSizeEstimate()
{
    if (!m_output2DSizeLabel)
        return;
    SWMM_Engine e = ctx_.engine();
    if (!e) {
        m_output2DSizeLabel->setText(QStringLiteral("—"));
        return;
    }

    int nCells = 0, nVerts = 0, nQuads = 0;
    swmm_2d_cell_count(e, &nCells);
    swmm_2d_vertex_count(e, &nVerts);
    swmm_2d_quad_count(e, &nQuads);
    if (nCells <= 0) {
        m_output2DSizeLabel->setText(tr("No mesh loaded — nothing to estimate."));
        return;
    }
    const int edgeStride = nQuads > 0 ? 4 : 3;

    const qint64 durationSec = m_schedule.durationSeconds ? m_schedule.durationSeconds() : 0;
    const double stepSec = m_report2DStepSameBox->isChecked()
                               ? (m_schedule.reportStepSeconds ? m_schedule.reportStepSeconds() : 0)
                               : fractionalTimespanSeconds(m_report2DStepEdit);
    if (stepSec <= 0 || durationSec <= 0) {
        m_output2DSizeLabel->setText(tr("Set a positive duration and report step."));
        return;
    }
    const double frames = static_cast<double>(durationSec) / stepSec + 1.0;

    int nSpecies = 0;
    if (m_report2DAllSpeciesBox->isChecked()) {
        nSpecies = swmm_pollutant_count(e);
        for (int r = 0; r < m_report2DSpeciesList->count(); ++r)
            if (!m_report2DSpeciesList->item(r)->toolTip().startsWith(
                    QLatin1String("[POLLUTANTS]")))
                ++nSpecies; // MSX species (the list de-duplicates by name)
    } else {
        for (int r = 0; r < m_report2DSpeciesList->count(); ++r)
            if (m_report2DSpeciesList->item(r)->checkState() == Qt::Checked)
                ++nSpecies;
    }

    // Values per frame by group; bit order matches swmm_2d_output_variable_name.
    const unsigned mask = reportVarsMask();
    auto on = [&](const char *token) { return (mask & swmm_2d_output_variable_mask(token)) != 0u; };
    double perFrame = 1.0; // time
    if (on("DEPTH"))
        perFrame += 2.0 * nCells;
    if (on("VELOCITY"))
        perFrame += 2.0 * nCells;
    if (on("EDGE_FLUX"))
        perFrame += static_cast<double>(nCells) * edgeStride;
    if (on("NODE_HEAD"))
        perFrame += 2.0 * nVerts;
    if (on("SPECIES"))
        perFrame += static_cast<double>(nSpecies) * nCells;
    if (on("RAINFALL"))
        perFrame += 2.0 * nCells;
    if (on("INFILTRATION"))
        perFrame += 2.0 * nCells;
    if (on("COUPLING"))
        perFrame += 2.0 * nCells;
    if (on("GRADIENTS"))
        perFrame += 4.0 * nCells;
    if (on("TURBULENCE"))
        perFrame += 2.0 * nCells;
    if (on("CONTINUITY"))
        perFrame += 1.0 * nCells;
    const double bytesPer = m_output2DPrecisionCombo->currentData().toString().compare(
                                QLatin1String("FLOAT64"), Qt::CaseInsensitive) == 0
                                ? 8.0
                                : 4.0;
    const double bytes = frames * perFrame * bytesPer;

    auto human = [](double b) {
        const char *units[] = {"B", "KB", "MB", "GB", "TB"};
        int u = 0;
        while (b >= 1024.0 && u < 4) {
            b /= 1024.0;
            ++u;
        }
        return QStringLiteral("%1 %2").arg(b, 0, 'f', u == 0 ? 0 : 1).arg(QLatin1String(units[u]));
    };
    m_output2DSizeLabel->setText(tr("≈ %1 uncompressed (%2 frames × %3 values × %4 B)%5")
                                     .arg(human(bytes))
                                     .arg(static_cast<qint64>(frames))
                                     .arg(QLocale().toString(static_cast<qint64>(perFrame)))
                                     .arg(static_cast<int>(bytesPer))
                                     .arg(m_output2DCompressionSpin->value() > 0
                                              ? tr("; deflate level %1 typically 2–5× smaller")
                                                    .arg(m_output2DCompressionSpin->value())
                                              : QString()));
}

void TwoDPage::read()
{
    SWMM_Engine e = ctx_.engine();
    auto getExt = [&](const char *key, const QString &fallback) -> QString {
        if (!e)
            return fallback;
        return openswmmvis::readEngineString([&](char *buf, int size) {
            return swmm_options_get_ext(e, key, buf, size);
        }, fallback).trimmed();
    };
    // Same fallback-on-garbage semantics as the [OPTIONS] pages: never seed 0
    // into a spin box from an unparseable engine string (write() would then
    // persist it as a real edit).
    auto extDouble = [&](const char *key, double fallback) {
        bool okNum = false;
        const double v = getExt(key, QString::number(fallback, 'g', 17)).toDouble(&okNum);
        return okNum ? v : fallback;
    };
    auto extInt = [&](const char *key, int fallback) {
        bool okNum = false;
        const int v = getExt(key, QString::number(fallback)).toInt(&okNum);
        return okNum ? v : fallback;
    };
    using SOD = SimulationOptionsDialog;

    // Iteration 4 — source every missing-key fallback from the 2D preference
    // tabs (Preferences > Simulation Defaults > 2D ...) (same lockstep idiom as the 1D pages): the dialog shows the
    // user-preferred default whenever the project has no value for a key,
    // matching what File→New would synthesize.
    const auto t = PreferencesManager::instance()->twoDDefaults();

    m_maxTimestepSpin->setValue(extDouble("MAX_TIMESTEP", t.maxTimestepSec));
    m_dryDepthSpin->setValue(extDouble("DRY_DEPTH", t.dryDepth));
    m_limiterEpsSpin->setValue(extDouble("LIMITER_EPSILON", t.limiterEpsilon));
    m_fluxDhEpsSpin->setValue(extDouble("FLUX_DH_EPS", t.fluxDhEps));
    m_vfrMinWetFracSpin->setValue(extDouble("VFR_MIN_WET_FRAC", t.vfrMinWetFrac));
    m_couplingCdSpin->setValue(extDouble("COUPLING_CD", t.couplingCd));
    m_couplingSyncSpin->setValue(extDouble("COUPLING_SYNC", t.couplingSync));

    auto selectComboByData = [](QComboBox *c, const QString &data) {
        const int idx = c->findData(data, Qt::UserRole, Qt::MatchFixedString);
        if (idx >= 0)
            c->setCurrentIndex(idx);
    };
    selectComboByData(m_cellClosureCombo, getExt("CELL_CLOSURE", t.cellClosure));
    selectComboByData(m_faceReconCombo, getExt("FACE_RECONSTRUCTION", t.faceReconstruction));
    selectComboByData(m_rainfall2DModeCombo, getExt("RAINFALL_MODE", t.rainfallMode));
    m_rainfall2DTags->load(ctx_.engine());
    m_report2DBox->setChecked(
        SOD::parseEngineBool(getExt("REPORT_2D", t.report2D ? "YES" : "NO")) == Qt::Checked);

    // Explicit-marcher configuration (the only 2D integrator; no INTEGRATOR
    // read/write — the engine default is EXPLICIT).
    m_thetaSpin->setValue(extDouble("THETA", t.theta));
    m_thetaSpin->setProperty("originalText", getExt("THETA", QString::number(t.theta, 'g', 17)));
    m_thetaSpin->setProperty("originalDisplay", m_thetaSpin->value());
    const QString thetaReference = getExt("THETA_REFERENCE_STEP", QString());
    const bool hasThetaReference = !thetaReference.isEmpty();
    m_thetaReferenceStepSpin->setProperty("engineSupported", hasThetaReference);
    m_thetaReferenceStepSpin->setEnabled(hasThetaReference);
    m_thetaReferenceStepSpin->setValue(extDouble("THETA_REFERENCE_STEP", 0.0));
    // Preserve valid engine values outside the editor's displayed precision/range
    // when Apply is used without changing this control.
    m_thetaReferenceStepSpin->setProperty("originalText", thetaReference);
    m_thetaReferenceStepSpin->setProperty("originalDisplay", m_thetaReferenceStepSpin->value());
    m_cflNumberSpin->setValue(extDouble("CFL_NUMBER", t.cflNumber));
    m_ltsTiersSpin->setValue(extInt("LTS_TIERS", t.ltsTiers));
    // An engine that predates LTS_WINDOW_ALIGN reports nothing for it: the editor stays disabled
    // and the key is not written. The row also needs more than one tier (refreshGates).
    const QString windowAlign = getExt("LTS_WINDOW_ALIGN", QString());
    m_ltsWindowAlignCombo->setProperty("engineSupported", !windowAlign.isEmpty());
    m_ltsWindowAlignCombo->setEnabled(!windowAlign.isEmpty() && m_ltsTiersSpin->value() > 1);
    selectComboByData(m_ltsWindowAlignCombo,
                      windowAlign.isEmpty() ? QStringLiteral("YES") : windowAlign.toUpper());
    m_hMoveSpin->setValue(extDouble("H_MOVE", t.hMove));
    m_froudeMaxSpin->setValue(extDouble("FROUDE_MAX", t.froudeMax));
    selectComboByData(m_momentum2DCombo,
                      getExt("MOMENTUM_EQUATION", QStringLiteral("FULL_SWE")));
    m_reconOrder2DSpin->setValue(extInt("RECONSTRUCTION_ORDER", 1));
    // An engine that reports nothing for ORDER2_TIME_SCHEME predates it: hide the scheme and
    // never write the key.
    const QString order2Scheme = getExt("ORDER2_TIME_SCHEME", QString());
    m_order2SchemeCombo->setProperty("engineSupported", !order2Scheme.isEmpty());
    m_order2SchemeLabel->setVisible(!order2Scheme.isEmpty());
    m_order2SchemeCombo->setVisible(!order2Scheme.isEmpty());
    selectComboByData(m_order2SchemeCombo,
                      order2Scheme.isEmpty() ? QStringLiteral("RK2") : order2Scheme.toUpper());
    // The same for FLUX_PRECISION.
    const QString fluxPrecision = getExt("FLUX_PRECISION", QString());
    m_fluxPrecisionCombo->setProperty("engineSupported", !fluxPrecision.isEmpty());
    m_fluxPrecisionLabel->setVisible(!fluxPrecision.isEmpty());
    m_fluxPrecisionCombo->setVisible(!fluxPrecision.isEmpty());
    selectComboByData(m_fluxPrecisionCombo, fluxPrecision.isEmpty() ? QStringLiteral("DOUBLE")
                                                                    : fluxPrecision.toUpper());
    const QString coriolis = getExt("CORIOLIS", QString());
    const bool momentumPhysicsSupported = !coriolis.isEmpty() &&
                                         !getExt("TURBULENCE_MODEL", QString()).isEmpty();
    m_momentumPhysicsGroup->setProperty("engineSupported", momentumPhysicsSupported);
    m_momentumPhysicsGroup->setEnabled(momentumPhysicsSupported);
    selectComboByData(m_coriolisCombo, coriolis.isEmpty() ? "OFF" : coriolis);
    selectComboByData(m_turbulenceCombo, getExt("TURBULENCE_MODEL", "NONE"));
    auto readOptional = [&](QLineEdit *edit, const char *key, const char *fallback) {
        const QString text = getExt(key, fallback);
        edit->setText(text == "UNSET" ? QString() : text);
    };
    readOptional(m_coriolisLatitude, "CORIOLIS_LATITUDE", "UNSET");
    readOptional(m_coriolisF, "CORIOLIS_F", "UNSET");
    readOptional(m_smagorinskyCs, "SMAGORINSKY_CS", "0.1");
    // Per-key probe: an engine with Smagorinsky but no background term leaves it hidden.
    const QString background = getExt("EDDY_VISCOSITY_BACKGROUND", QString());
    m_eddyViscosityBackground->setProperty("engineSupported", !background.isEmpty());
    m_eddyViscosityBackground->setText(background);
    // The MIXING_LENGTH closure ships with its coefficient key; offer it only when present.
    const QString mixingLength = getExt("MIXING_LENGTH_COEFFICIENT", QString());
    m_mixingLengthCoefficient->setProperty("engineSupported", !mixingLength.isEmpty());
    m_mixingLengthCoefficient->setText(mixingLength);
    if (auto *items = qobject_cast<QStandardItemModel *>(m_turbulenceCombo->model()))
        items->item(m_turbulenceCombo->findData("MIXING_LENGTH"))->setEnabled(!mixingLength.isEmpty());

    m_advection2DBox->setChecked(
        SOD::parseEngineBool(getExt("ADVECTION", t.advection ? "YES" : "NO")) == Qt::Checked);
    // No preferences default: the engine's AUTO is the only sensible seed.
    // Mark what is installed before the editors are captured (the mark is part
    // of the item text, and a text that changes after capture reads as an edit).
    ctx_.backends().decorate(m_backend2DCombo, SWMM_BACKEND_SOLVER_2D_SURFACE);
    selectComboByData(m_backend2DCombo, getExt("BACKEND", QStringLiteral("AUTO")));
    m_couplingAreaAutoBox->setChecked(
        getExt("COUPLING_AREA", t.couplingAreaAuto ? "AUTO" : "DEFAULT")
            .compare(QStringLiteral("AUTO"), Qt::CaseInsensitive) == 0);
    m_couplingInFloodingBox->setChecked(
        SOD::parseEngineBool(getExt("COUPLING_IN_FLOODING", QStringLiteral("NO"))) == Qt::Checked);
    selectComboByData(m_frontRebuildCombo, getExt("FRONT_REBUILD", QStringLiteral("AUTO")).toUpper());
    // Keys an older engine does not know: the editor stays disabled and is not written.
    const QString lazyLanding = getExt("LAZY_SOURCE_LANDING", QString());
    m_lazySourceLandingCombo->setProperty("engineSupported", !lazyLanding.isEmpty());
    m_lazySourceLandingCombo->setEnabled(!lazyLanding.isEmpty());
    selectComboByData(m_lazySourceLandingCombo,
                      lazyLanding.isEmpty() ? QStringLiteral("STEP") : lazyLanding.toUpper());
    selectComboByData(m_heatSurfaceCombo,
                      getExt("HEAT_SURFACE_EXCHANGE", QStringLiteral("AUTO")).toUpper());
    selectComboByData(m_heatRadiativeCombo,
                      getExt("HEAT_RADIATIVE_EXCHANGE", QStringLiteral("AUTO")).toUpper());
    // An engine that reports nothing for these keys predates them: show the
    // legacy behavior it runs, not the new-model preference.
    selectComboByData(m_couplingLawCombo, getExt("COUPLING_LAW", QStringLiteral("ORIFICE")));
    selectComboByData(m_couplingCoeffsCombo, getExt("COUPLING_COEFFS", QStringLiteral("DEFAULT")));
    selectComboByData(m_couplingHeadCombo, getExt("COUPLING_HEAD", QStringLiteral("CELL")));
    selectComboByData(m_couplingPondCombo,
                      getExt("COUPLING_POND_MODE", QStringLiteral("FOOTPRINT")));
    m_couplingPondRelaxSpin->setValue(extDouble("COUPLING_POND_RELAX", 0.0));
    {
        const QString band = getExt("COUPLING_RIM_BAND", QStringLiteral("DEFAULT"));
        bool okNum = false;
        const double v = band.toDouble(&okNum);
        m_couplingRimBandSpin->setValue(okNum && v >= 0.0 ? v : m_couplingRimBandSpin->minimum());
    }
    selectComboByData(m_couplingEqualizeCombo,
                      getExt("COUPLING_EQUALIZE", QStringLiteral("DEFAULT")));
    {
        // An engine that reports nothing for the key predates sealed lids.
        const QString blowout = getExt("COUPLING_BLOWOUT_DURATION", QString());
        m_couplingBlowoutEdit->setProperty("engineSupported", !blowout.isEmpty());
        m_couplingBlowoutEdit->setEnabled(!blowout.isEmpty());
        QSignalBlocker block(m_couplingBlowoutEdit);
        setFractionalTimespanSeconds(m_couplingBlowoutEdit,
                                     SOD::parsePreciseStepSeconds(blowout, 86400.0));
    }

    // OUTPUT_FILE has no preferences default — blank means "auto-derive
    // <model>.2d.h5 at run time" (see SimulationRunner / run wiring).
    m_output2DFileEdit->setText(getExt("OUTPUT_FILE", QString()));

    // E1 — output precision / compression / cadence / variables / species.
    // A species list can exceed the 256-byte getExt buffer; read it wide.
    auto getExtWide = [&](const char *key) -> QString {
        if (!e)
            return {};
        std::vector<char> buf(4096, '\0');
        if (swmm_options_get_ext(e, key, buf.data(), static_cast<int>(buf.size())) == 0)
            return QString::fromUtf8(buf.data()).trimmed();
        return {};
    };
    selectComboByData(m_output2DPrecisionCombo,
                      getExt("OUTPUT_PRECISION", QStringLiteral("FLOAT32")));
    m_output2DCompressionSpin->setValue(std::clamp(extInt("OUTPUT_COMPRESSION", 4), 0, 9));
    {
        const double step2d =
            SOD::parsePreciseStepSeconds(getExt("REPORT_2D_STEP", QStringLiteral("0")), 0);
        QSignalBlocker b1(m_report2DStepSameBox);
        QSignalBlocker b2(m_report2DStepEdit);
        m_report2DStepSameBox->setChecked(step2d <= 0);
        m_report2DStepEdit->setEnabled(step2d > 0);
        setFractionalTimespanSeconds(m_report2DStepEdit,
            step2d > 0 ? step2d
                       : (m_schedule.reportStepSeconds ? m_schedule.reportStepSeconds() : 0));
    }
    {
        const QString varsText = getExtWide("REPORT_2D_VARIABLES");
        unsigned mask =
            varsText.isEmpty() ? 0u : swmm_2d_output_variable_mask(varsText.toUtf8().constData());
        if (mask == 0u)
            mask = swmm_2d_output_variable_mask("DEFAULT");
        setReportVarsMask(mask);
    }
    setReportSpeciesText(getExtWide("REPORT_2D_SPECIES"));
    updateOutputSizeEstimate();

    // U1 — Processes group (E2 keys). INFILTRATION is AUTO | YES | NO as
    // stored; the Automatic item's text carries the effective state derived
    // from the rows the engine holds.
    selectComboByData(m_infil2DModeCombo, getExt("INFILTRATION", QStringLiteral("AUTO")));
    {
        int nDefaults = 0;
        swmm_infil2d_defaults_count(e, &nDefaults);
        // No per-cell override count in the C API: scan a bounded prefix
        // when there is no default row (a large mesh with only overrides
        // keeps the plain label).
        int nCells = 0;
        swmm_2d_cell_count(e, &nCells);
        const int scanLimit = 50000;
        bool anyCellRow = false;
        for (int i = 0; nDefaults == 0 && i < nCells && i < scanLimit && !anyCellRow; ++i) {
            SWMM_Infil2DRow row{};
            int isOverride = 0;
            if (swmm_infil2d_get_cell(e, i, &row, &isOverride) == SWMM_OK && isOverride &&
                row.has_method)
                anyCellRow = true;
        }
        const bool rows = nDefaults > 0 || anyCellRow;
        m_infil2DModeCombo->setItemText(m_infil2DModeCombo->findData(QStringLiteral("AUTO")),
                                        (nDefaults == 0 && nCells > scanLimit && !anyCellRow)
                                            ? tr("Automatic (on when per-cell rows exist)")
                                            : (rows ? tr("Automatic — on (per-cell rows exist)")
                                                    : tr("Automatic — off (no per-cell rows)")));
    }
    {
        const double step = SOD::parsePreciseStepSeconds(getExt("INFIL_STEP", QStringLiteral("0")), 0);
        QSignalBlocker b1(m_infil2DStepSameBox);
        QSignalBlocker b2(m_infil2DStepEdit);
        m_infil2DStepSameBox->setChecked(step <= 0);
        m_infil2DStepEdit->setEnabled(step > 0);
        setFractionalTimespanSeconds(m_infil2DStepEdit,
            step > 0 ? step : (m_schedule.wetStepSeconds ? m_schedule.wetStepSeconds() : 0));
    }
    selectComboByData(m_infil2DMethodCombo, getExt("INFIL_DEFAULT_METHOD", QStringLiteral("NONE")));
    selectComboByData(m_infil2DDestCombo, getExt("INFIL_DESTINATION", QStringLiteral("LOST")));
    const QString infilMemory = getExt("INFIL_MEMORY", QString());
    m_infilMemoryCombo->setProperty("engineSupported", !infilMemory.isEmpty());
    m_infilMemoryCombo->setEnabled(!infilMemory.isEmpty());
    selectComboByData(m_infilMemoryCombo,
                      infilMemory.isEmpty() ? QStringLiteral("APPLIED") : infilMemory.toUpper());
    selectComboByData(m_evap2DCombo, getExt("EVAPORATION", QStringLiteral("YES")));
    for (int c = 0; c < 4; ++c) {
        QSignalBlocker b(m_transport2DBox[c]);
        m_transport2DBox[c]->setChecked(
            SOD::parseEngineBool(getExt(transport2DKey(c), QStringLiteral("YES"))) !=
            Qt::Unchecked);
    }
    emit transportSelectionChanged();
    // An engine that reports nothing for the key predates it: the editor stays disabled and the
    // key is not written.
    const QString dispersion = getExt("DISPERSION", QString());
    m_dispersionCoefficient->setProperty("engineSupported", !dispersion.isEmpty());
    m_dispersionCoefficient->setEnabled(!dispersion.isEmpty());
    m_dispersionCoefficient->setText(dispersion);

    // U5 — groundwater process enables. GROUNDWATER reports AS STORED, so
    // AUTO seeds AUTO and an unedited Apply writes nothing.
    selectComboByData(m_gw2DEnableCombo, getExt("GROUNDWATER", QStringLiteral("AUTO")));
    selectComboByData(m_gw2DEtCombo, getExt("GW_ET", QStringLiteral("AUTO")));
    char link[80]{}, wilting[80]{}, effective[80]{};
    swmm_gw2d_option_get(ctx_.engine(), "LINK_SEEPAGE", link, sizeof link);
    swmm_gw2d_option_get(ctx_.engine(), "WILTING_SUCTION", wilting, sizeof wilting);
    swmm_gw2d_option_get(ctx_.engine(), "WILTING_SUCTION_EFFECTIVE", effective, sizeof effective);
    selectComboByData(m_gwLinkCombo, QString::fromUtf8(link));
    m_gwWiltingAuto->setChecked(QString::fromUtf8(wilting) == "AUTO");
    const QString flow = ctx_.option("FLOW_UNITS");
    const bool us = QStringList{"CFS", "GPM", "MGD"}.contains(flow.toUpper());
    m_gwWilting->setSuffix(us ? " ft" : " m");
    m_gwWilting->setValue(QString::fromUtf8(effective).toDouble());

    // Adaptive Mesh. An engine that reports nothing for AMR predates it: the tab is hidden and
    // no AMR key is written.
    const QString amrMode = getExt("AMR", QString());
    m_amrModeCombo->setProperty("engineSupported", !amrMode.isEmpty());
    m_tabs->setTabVisible(m_tabs->indexOf(m_amrTab), !amrMode.isEmpty());
    {
        QSignalBlocker block(m_amrModeCombo);
        selectComboByData(m_amrModeCombo,
                          amrMode.isEmpty() ? QStringLiteral("OFF") : amrMode.toUpper());
    }
    m_amrTerrainTolSpin->setValue(extDouble("AMR_TERRAIN_TOL", 0.05));
    m_amrTerrainRatioSpin->setValue(extDouble("AMR_TERRAIN_RATIO", 0.25));
    m_amrSurfaceTolSpin->setValue(extDouble("AMR_SURFACE_TOL", 0.002));
    m_amrIntervalSpin->setValue(extInt("AMR_INTERVAL", 1));
    readRefinementTree();
    // The tree bounds the level; a saved level beyond it is shown at the bound.
    m_amrMinLevelSpin->setValue(extInt("AMR_MIN_LEVEL", 0));

    // Wind. An engine that reports nothing for WIND_STRESS predates it: the tab is hidden and no
    // WIND key is written.
    const QString wind = getExt("WIND_STRESS", QString());
    m_windBox->setProperty("engineSupported", !wind.isEmpty());
    m_tabs->setTabVisible(m_tabs->indexOf(m_windTab), !wind.isEmpty());
    m_windBox->setChecked(SOD::parseEngineBool(wind) == Qt::Checked);
    const QString speedSeries = getExt("WIND_SPEED_SERIES", QString());
    const QString directionSeries = getExt("WIND_DIRECTION_SERIES", QString());
    selectComboByData(m_windSourceCombo,
                      m_windBox->isChecked() && speedSeries.isEmpty() && directionSeries.isEmpty()
                          ? QStringLiteral("PROGRAM")
                          : QStringLiteral("SERIES"));
    fillWindSeries(m_windSpeedCombo, speedSeries);
    fillWindSeries(m_windDirectionCombo, directionSeries);
    selectComboByData(m_windUnitsCombo, getExt("WIND_SPEED_UNITS", QStringLiteral("MPS")));
    selectComboByData(m_windDragCombo, getExt("WIND_DRAG", QStringLiteral("WU1982")));
    m_windCdMaxEdit->setText(getExt("WIND_CD_MAX", QStringLiteral("0.0025")));
    m_windCdEdit->setText(getExt("WIND_CD", QStringLiteral("0.0013")));
    m_windMinDepthSpin->setValue(extDouble("WIND_MIN_DEPTH", 0.1));
    m_windWaterDensityEdit->setText(getExt("WIND_WATER_DENSITY", QStringLiteral("1025")));
    m_windAirDensityEdit->setText(getExt("WIND_AIR_DENSITY", QStringLiteral("1.225")));
    updateWindPeak();
    refreshGates();
    ctx_.captureEditors(this);
    // The output controls are hosted outside this widget subtree by FilesPage.
    ctx_.captureEditors(m_outputPage);
    // The backend editor is shown in System / Performance's group; capture it
    // alone, so the 1D editor beside it keeps the baseline its page set.
    if (!isAncestorOf(m_backend2DCombo))
        ctx_.captureEditors(m_backend2DCombo);
}

QWidget *TwoDPage::backendEditor() const
{
    return m_backend2DCombo;
}

int TwoDPage::write()
{
    SWMM_Engine e = ctx_.engine();
    int n = 0;
    auto getExt = [&](const char *key) -> QString {
        if (!e)
            return {};
        return openswmmvis::readEngineString([&](char *buf, int size) {
            return swmm_options_get_ext(e, key, buf, size);
        }).trimmed();
    };
    auto setExt = [&](const char *key, const QString &v) -> bool {
        if (!e)
            return false;
        return swmm_options_set_ext(e, key, v.toUtf8().constData()) == 0;
    };
    auto writeIfChanged = [&](const char *key, const QString &nv, const QWidget *owner = nullptr) {
        // [2D_OPTIONS] keys go through swmm_options_set_ext, not the plain
        // setter the context wraps — but they are still option editors and
        // must appear in the reachability comparison, so the key is recorded
        // through the context either way.
        ctx_.recordWrittenKey(key);
        // Numeric-aware compare, same rationale as the [OPTIONS] pages.
        const QString desired = ctx_.valueForWrite(key, nv, owner ? owner : this, true);
        if (SimulationOptionsDialog::optionValueEquals(getExt(key), desired)) return;
        if (setExt(key, desired))
            ++n;
    };
    using SOD = SimulationOptionsDialog;

    writeIfChanged("MAX_TIMESTEP", QString::number(m_maxTimestepSpin->value(), 'g', 17));
    writeIfChanged("DRY_DEPTH", QString::number(m_dryDepthSpin->value(), 'g', 17));
    writeIfChanged("LIMITER_EPSILON", QString::number(m_limiterEpsSpin->value(), 'g', 17));
    writeIfChanged("FLUX_DH_EPS", QString::number(m_fluxDhEpsSpin->value(), 'g', 17));
    writeIfChanged("CELL_CLOSURE", m_cellClosureCombo->currentData().toString());
    writeIfChanged("FACE_RECONSTRUCTION", m_faceReconCombo->currentData().toString());
    writeIfChanged("VFR_MIN_WET_FRAC", QString::number(m_vfrMinWetFracSpin->value(), 'g', 17));
    writeIfChanged("COUPLING_CD", QString::number(m_couplingCdSpin->value(), 'g', 17));
    writeIfChanged("COUPLING_SYNC", QString::number(m_couplingSyncSpin->value(), 'g', 17));
    writeIfChanged("RAINFALL_MODE", m_rainfall2DModeCombo->currentData().toString());
    if (e && m_rainfall2DTags->isDirty()) {
        const QString refused = m_rainfall2DTags->commit(e);
        if (refused.isEmpty()) {
            m_rainfall2DTags->acceptChanges();
            ctx_.recordWrittenKey("2D_RAINFALL");
            ++n;
        } else {
            notifyUser(this, NoticeSeverity::Error,
                       tr("Rainfall by region: the engine refused %1.").arg(refused));
        }
    }
    writeIfChanged("REPORT_2D", SOD::engineBoolString(m_report2DBox->isChecked()), m_outputPage);

    // Explicit-marcher configuration (the only 2D integrator).
    writeIfChanged("THETA",
                   m_thetaSpin->value() == m_thetaSpin->property("originalDisplay").toDouble()
                       ? m_thetaSpin->property("originalText").toString()
                       : QString::number(m_thetaSpin->value(), 'g', 17));
    if (m_thetaReferenceStepSpin->property("engineSupported").toBool())
        writeIfChanged("THETA_REFERENCE_STEP",
                       m_thetaReferenceStepSpin->value() ==
                               m_thetaReferenceStepSpin->property("originalDisplay").toDouble()
                           ? m_thetaReferenceStepSpin->property("originalText").toString()
                           : QString::number(m_thetaReferenceStepSpin->value(), 'g', 17));
    writeIfChanged("CFL_NUMBER", QString::number(m_cflNumberSpin->value(), 'g', 17));
    writeIfChanged("LTS_TIERS", QString::number(m_ltsTiersSpin->value()));
    if (m_ltsWindowAlignCombo->property("engineSupported").toBool())
        writeIfChanged("LTS_WINDOW_ALIGN", m_ltsWindowAlignCombo->currentData().toString());
    writeIfChanged("H_MOVE", QString::number(m_hMoveSpin->value(), 'g', 17));
    writeIfChanged("FROUDE_MAX", QString::number(m_froudeMaxSpin->value(), 'g', 17));
    writeIfChanged("MOMENTUM_EQUATION", m_momentum2DCombo->currentData().toString());
    writeIfChanged("RECONSTRUCTION_ORDER", QString::number(m_reconOrder2DSpin->value()));
    if (m_order2SchemeCombo->property("engineSupported").toBool())
        writeIfChanged("ORDER2_TIME_SCHEME", m_order2SchemeCombo->currentData().toString());
    if (m_fluxPrecisionCombo->property("engineSupported").toBool())
        writeIfChanged("FLUX_PRECISION", m_fluxPrecisionCombo->currentData().toString());
    if (m_amrModeCombo->property("engineSupported").toBool()) {
        writeIfChanged("AMR", m_amrModeCombo->currentData().toString());
        writeIfChanged("AMR_TERRAIN_TOL", QString::number(m_amrTerrainTolSpin->value(), 'g', 17));
        writeIfChanged("AMR_TERRAIN_RATIO",
                       QString::number(m_amrTerrainRatioSpin->value(), 'g', 17));
        writeIfChanged("AMR_SURFACE_TOL", QString::number(m_amrSurfaceTolSpin->value(), 'g', 17));
        writeIfChanged("AMR_INTERVAL", QString::number(m_amrIntervalSpin->value()));
        writeIfChanged("AMR_MIN_LEVEL", QString::number(m_amrMinLevelSpin->value()));
    }
    if (m_windBox->property("engineSupported").toBool()) {
        // A program sets the wind when neither series is named.
        const bool program = m_windSourceCombo->currentData() == QLatin1String("PROGRAM");
        writeIfChanged("WIND_STRESS", SOD::engineBoolString(m_windBox->isChecked()));
        writeIfChanged("WIND_SPEED_SERIES",
                       program ? QString() : m_windSpeedCombo->currentData().toString());
        writeIfChanged("WIND_DIRECTION_SERIES",
                       program ? QString() : m_windDirectionCombo->currentData().toString());
        writeIfChanged("WIND_SPEED_UNITS", m_windUnitsCombo->currentData().toString());
        writeIfChanged("WIND_DRAG", m_windDragCombo->currentData().toString());
        writeIfChanged("WIND_CD_MAX", m_windCdMaxEdit->text().trimmed());
        writeIfChanged("WIND_CD", m_windCdEdit->text().trimmed());
        writeIfChanged("WIND_MIN_DEPTH", QString::number(m_windMinDepthSpin->value(), 'g', 17));
        writeIfChanged("WIND_WATER_DENSITY", m_windWaterDensityEdit->text().trimmed());
        writeIfChanged("WIND_AIR_DENSITY", m_windAirDensityEdit->text().trimmed());
    }
    if (m_momentumPhysicsGroup->property("engineSupported").toBool()) {
        writeIfChanged("CORIOLIS", m_coriolisCombo->currentData().toString());
        writeIfChanged("CORIOLIS_LATITUDE", m_coriolisLatitude->text().trimmed().isEmpty()
                           ? "UNSET" : m_coriolisLatitude->text().trimmed());
        writeIfChanged("CORIOLIS_F", m_coriolisF->text().trimmed().isEmpty()
                           ? "UNSET" : m_coriolisF->text().trimmed());
        writeIfChanged("TURBULENCE_MODEL", m_turbulenceCombo->currentData().toString());
        writeIfChanged("SMAGORINSKY_CS", m_smagorinskyCs->text().trimmed());
        if (m_eddyViscosityBackground->property("engineSupported").toBool())
            writeIfChanged("EDDY_VISCOSITY_BACKGROUND",
                           m_eddyViscosityBackground->text().trimmed().isEmpty()
                               ? "0" : m_eddyViscosityBackground->text().trimmed());
        if (m_mixingLengthCoefficient->property("engineSupported").toBool())
            writeIfChanged("MIXING_LENGTH_COEFFICIENT", m_mixingLengthCoefficient->text().trimmed());
    }

    writeIfChanged("ADVECTION", SOD::engineBoolString(m_advection2DBox->isChecked()));
    // Owner is the editor itself: it is shown on System / Performance, so it
    // is not under this page.
    writeIfChanged("BACKEND", m_backend2DCombo->currentData().toString(), m_backend2DCombo);
    writeIfChanged("COUPLING_AREA", m_couplingAreaAutoBox->isChecked() ? QStringLiteral("AUTO")
                                                                       : QStringLiteral("DEFAULT"));
    writeIfChanged("COUPLING_IN_FLOODING", SOD::engineBoolString(m_couplingInFloodingBox->isChecked()));
    writeIfChanged("FRONT_REBUILD", m_frontRebuildCombo->currentData().toString());
    if (m_lazySourceLandingCombo->property("engineSupported").toBool())
        writeIfChanged("LAZY_SOURCE_LANDING", m_lazySourceLandingCombo->currentData().toString());
    writeIfChanged("HEAT_SURFACE_EXCHANGE", m_heatSurfaceCombo->currentData().toString());
    writeIfChanged("HEAT_RADIATIVE_EXCHANGE", m_heatRadiativeCombo->currentData().toString());
    writeIfChanged("COUPLING_LAW", m_couplingLawCombo->currentData().toString());
    writeIfChanged("COUPLING_COEFFS", m_couplingCoeffsCombo->currentData().toString());
    writeIfChanged("COUPLING_HEAD", m_couplingHeadCombo->currentData().toString());
    writeIfChanged("COUPLING_POND_MODE", m_couplingPondCombo->currentData().toString());
    writeIfChanged("COUPLING_POND_RELAX",
                   QString::number(m_couplingPondRelaxSpin->value(), 'g', 17));
    writeIfChanged("COUPLING_RIM_BAND",
                   m_couplingRimBandSpin->value() < 0.0
                       ? QStringLiteral("DEFAULT")
                       : QString::number(m_couplingRimBandSpin->value(), 'g', 17));
    writeIfChanged("COUPLING_EQUALIZE", m_couplingEqualizeCombo->currentData().toString());
    if (m_couplingBlowoutEdit->property("engineSupported").toBool()) {
        // The engine formats the key as HH:MM:SS; compare in seconds so an
        // untouched value is not rewritten.
        ctx_.recordWrittenKey("COUPLING_BLOWOUT_DURATION");
        const double cur =
            SOD::parsePreciseStepSeconds(getExt("COUPLING_BLOWOUT_DURATION"), 86400.0);
        const double nv = SOD::parsePreciseStepSeconds(
            ctx_.valueForWrite(
                "COUPLING_BLOWOUT_DURATION",
                QString::number(fractionalTimespanSeconds(m_couplingBlowoutEdit), 'g', 17), this,
                true),
            86400.0);
        if (cur != nv && setExt("COUPLING_BLOWOUT_DURATION", QString::number(nv, 'g', 17)))
            ++n;
    }
    // Empty clears the key — InpWriter omits OUTPUT_FILE when unset and the
    // run wiring falls back to <model>.2d.h5.
    writeIfChanged("OUTPUT_FILE", m_output2DFileEdit->text().trimmed(), m_outputPage);

    // E1 — precision / compression / cadence / variables / species.
    auto getExtWide = [&](const char *key) -> QString {
        if (!e)
            return {};
        std::vector<char> buf(4096, '\0');
        if (swmm_options_get_ext(e, key, buf.data(), static_cast<int>(buf.size())) == 0)
            return QString::fromUtf8(buf.data()).trimmed();
        return {};
    };
    writeIfChanged("OUTPUT_PRECISION", m_output2DPrecisionCombo->currentData().toString(),
                   m_outputPage);
    writeIfChanged("OUTPUT_COMPRESSION", QString::number(m_output2DCompressionSpin->value()),
                   m_outputPage);
    {
        // Engine formats the key as HH:MM:SS; compare in seconds so an
        // untouched value is not re-written.
        ctx_.recordWrittenKey("REPORT_2D_STEP");
        const double cur = SOD::parsePreciseStepSeconds(getExt("REPORT_2D_STEP"), 0);
        const double draft = m_report2DStepSameBox->isChecked() ? 0 : fractionalTimespanSeconds(m_report2DStepEdit);
        const double nv = SOD::parsePreciseStepSeconds(
            ctx_.valueForWrite("REPORT_2D_STEP", QString::number(draft, 'g', 17), m_outputPage, true), 0);
        if (cur != nv) {
            if (setExt("REPORT_2D_STEP", QString::number(nv, 'g', 17)))
                ++n;
        }
    }
    {
        // Compare as masks: "DEFAULT" and its expanded token list are equal.
        ctx_.recordWrittenKey("REPORT_2D_VARIABLES");
        const QString curText = getExtWide("REPORT_2D_VARIABLES");
        const unsigned cur = curText.isEmpty()
                                 ? swmm_2d_output_variable_mask("DEFAULT")
                                 : swmm_2d_output_variable_mask(curText.toUtf8().constData());
        const unsigned nv = reportVarsMask();
        if (cur != nv &&
            setExt("REPORT_2D_VARIABLES", QString::fromLatin1(swmm_2d_output_variable_text(nv))))
            ++n;
    }
    {
        ctx_.recordWrittenKey("REPORT_2D_SPECIES");
        const QString cur = getExtWide("REPORT_2D_SPECIES");
        const QString nv = reportSpeciesText();
        const bool curAll =
            cur.isEmpty() || cur.compare(QLatin1String("ALL"), Qt::CaseInsensitive) == 0;
        const bool nvAll = nv.compare(QLatin1String("ALL"), Qt::CaseInsensitive) == 0;
        if (!(curAll && nvAll) && cur.compare(nv, Qt::CaseInsensitive) != 0 &&
            setExt("REPORT_2D_SPECIES", nv))
            ++n;
    }

    // U1 — Processes group (E2 keys).
    writeIfChanged("INFILTRATION", m_infil2DModeCombo->currentData().toString());
    {
        // INFIL_STEP is the alias of [2D_INFILTRATION_OPTIONS] INFIL_STEP;
        // compare in seconds (engine spells HH:MM:SS).
        ctx_.recordWrittenKey("INFIL_STEP");
        const double cur = SOD::parsePreciseStepSeconds(getExt("INFIL_STEP"), 0);
        const double draft = m_infil2DStepSameBox->isChecked() ? 0 : fractionalTimespanSeconds(m_infil2DStepEdit);
        const double nv = SOD::parsePreciseStepSeconds(ctx_.valueForWrite("INFIL_STEP", QString::number(draft, 'g', 17), this, true), 0);
        if (cur != nv) {
            if (setExt("INFIL_STEP", QString::number(nv, 'g', 17)))
                ++n;
        }
    }
    writeIfChanged("INFIL_DEFAULT_METHOD", m_infil2DMethodCombo->currentData().toString());
    writeIfChanged("INFIL_DESTINATION", m_infil2DDestCombo->currentData().toString());
    if (m_infilMemoryCombo->property("engineSupported").toBool())
        writeIfChanged("INFIL_MEMORY", m_infilMemoryCombo->currentData().toString());
    writeIfChanged("EVAPORATION", m_evap2DCombo->currentData().toString());
    for (int c = 0; c < 4; ++c)
        writeIfChanged(transport2DKey(c), SOD::engineBoolString(m_transport2DBox[c]->isChecked()));
    if (m_dispersionCoefficient->property("engineSupported").toBool())
        writeIfChanged("DISPERSION", m_dispersionCoefficient->text().trimmed().isEmpty()
                                         ? QStringLiteral("0")
                                         : m_dispersionCoefficient->text().trimmed());

    // U5 — groundwater process enables. GW_ET writes through the alias into
    // [2D_AQUIFER_OPTIONS], so this and the Mesh 2D aquifer editor set the
    // same value.
    writeIfChanged("GROUNDWATER", m_gw2DEnableCombo->currentData().toString());
    for (const auto key : {"GW_ET", "LINK_SEEPAGE", "WILTING_SUCTION"})
        ctx_.recordWrittenKey(key);
    char oldEt[80]{}, oldLink[80]{}, oldWilting[80]{};
    swmm_gw2d_option_get(e, "GW_ET", oldEt, sizeof oldEt);
    swmm_gw2d_option_get(e, "LINK_SEEPAGE", oldLink, sizeof oldLink);
    swmm_gw2d_option_get(e, "WILTING_SUCTION", oldWilting, sizeof oldWilting);
    const auto et = m_gw2DEtCombo->currentData().toString(),
               link = m_gwLinkCombo->currentData().toString();
    QString wilting = m_gwWiltingAuto->isChecked() ? QString("AUTO")
                                                   : QString::number(m_gwWilting->value(), 'g', 17);
    if (wilting != "AUTO" && QString::fromUtf8(oldWilting) != "AUTO" &&
        std::abs(wilting.toDouble() - QString::fromUtf8(oldWilting).toDouble()) <= 5e-10)
        wilting = QString::fromUtf8(oldWilting);
    if (et != QString::fromUtf8(oldEt) || link != QString::fromUtf8(oldLink) ||
        wilting != QString::fromUtf8(oldWilting)) {
        if (swmm_gw2d_process_options_set(e, et.toUtf8().constData(), link.toUtf8().constData(),
                                          wilting.toUtf8().constData(), 1) == SWMM_OK) {
            ++n;
            if (ctx_.modelLayer())
                emit ctx_.modelLayer()->optionsChanged(
                    {"GW_ET", "LINK_SEEPAGE", "WILTING_SUCTION"});
        }
    }
    ctx_.captureEditors(this);
    ctx_.captureEditors(m_outputPage);
    // The backend editor is shown in System / Performance's group; capture it
    // alone, so the 1D editor beside it keeps the baseline its page set.
    if (!isAncestorOf(m_backend2DCombo))
        ctx_.captureEditors(m_backend2DCombo);
    return n;
}

} // namespace openswmmvis::ui

#endif // OPENSWMM_HAS_2D
