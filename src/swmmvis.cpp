#include "core/swmmunits.h"
#include "ui/panels/toolboxpanel.h"
#include "ui/delegates/datetimedelegate.h"
#include "core/displaynumber.h"
#include "ui/dialogs/rooffootprintsdialog.h"
#include "ui/dialogs/traceanalysisdialog.h"
#include "output/tracecontroller.h"
#include "output/particletracecontroller.h"
#include "ui/panels/particletracedock.h"
#include "ui/panels/particletracepanel.h"
/**
 * @file      swmmvis.cpp
 * @brief     SWMMVis is a QMainWindow MDI host that coordinates: - Multiple SWMMVisProjectWindow
 *            sub-windows (one per loaded project). - The shared MapCanvas (inside each project
 *            window). - Dock panels: Layer Tree, Object Browser, Attribute Panel, Attribute Table,
 *            Simulation Status log, and Message Log. - Toolbars for map tools, animation controls,
 *            and editing operations. - Application menus (File, View, Layer, Simulation, Help,
 *            Window).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   MIT
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include <QHBoxLayout>
#include <QPushButton>
#include <QCheckBox>
#include <QFont>
#include <QFontDatabase>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QVBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QGridLayout>
#include <QComboBox>
#include <QToolButton>
#include <QSlider>
#include <QDoubleSpinBox>
#include <QDateTimeEdit>

#include "ui/widgets/cursorwindowslider.h"
#include <QProgressBar>
#include <QProgressDialog>
#include <QStandardItemModel>
#include <QMessageBox>
#include <QHeaderView>
#include <QMetaEnum>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QLoggingCategory>
#include <QEventLoop>
#include <QFutureWatcher>

#include <atomic>
#include <memory>
#include <QtConcurrent/QtConcurrentRun>
#include <QFileInfo>
#include <QSaveFile>
#include <QCloseEvent>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <QGraphicsItem>
#include <QFileDialog>
#include "ui/util/fileopendialog.h"
#include <QDir>
#include <QJsonDocument>
#include <algorithm>  // std::sort — Message Log copy actions
#include <QClipboard> // 2026-06-04 — Message Log copy actions
#include <QCursor>    // Slice PT.1 — exec menu at pointer
#include <QGuiApplication>
#include <QMenu>
#include <QMenuBar>
#include <QToolBar>
#include <QJsonArray>
#include <QJsonObject>
#include <QProxyStyle>
#include <QSet> // Slice RA.4 — writable-extensions set for normalizer
#include <QSettings>
#include <QDateTimeEdit>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleOptionFrame>
#include <QStyleOptionProgressBar>
#include <QStyledItemDelegate>
#include <QtMath>
#include <QTabBar>
#include <QThread>

#include <cmath>

#include <cpl_conv.h> // CPLGetLastErrorMsg — GDAL open-failure detail
#include <cpl_vsi.h>  // VSIUnlink — a profile's Mapterhorn heights live in GDAL's memory

#include "swmmvis.h"
#include "ui/util/usernotice.h"
#include "plugins/extensionstateregistry.h"
#include "plugins/extensionactivityui.h"
#include "plugins/extensionmanager.h"
#include "core/enginestring.h"
#include "project/modelannotations.h"
#include "project/profilesectionstore.h"
#include "project/savedprofilebinding.h"
#include "project/savedprofiles.h"
#include "project/savedprofilesmodel.h"
#include "project/groundwaterrecipestore.h"
#include "ui/dialogs/groundwaterassigndialog.h"
#include "ui/dialogs/surfaceownershipdialog.h"
// Editable feature layers (MESH_DIALOG_TABS_AND_FEATURE_LAYERS_PLAN §6.2).
#include "feature/featurestore.h"
#include "layers/featurelayer.h"
#include "layers/timeserieslayer.h"
#include "timeseries/timeseriesstore.h"
#include "ui/dialogs/timeseriesassignmentdialog.h"
#include "map/featurecommands.h"
#include "map/tools/maptooldrawbox.h"
#include "map/tools/maptoolfeaturedraw.h"
#include "map/tools/maptoolfeatureedit.h"
#include "ui/dialogs/newfeaturelayerdialog.h"
#include "ui/dialogs/onlineterrainrasterdialog.h"
#include "ui/panels/featurelayerpanel.h"
#include "ui/panels/layertreetargets.h"
#include "ui/dialogs/exportlayerdialog.h"
#include "io/containermodeltext.h"
#include "io/meshexport.h"
#include "io/swmmexport.h"
#include "io/vectorexport.h"
#include "ui/mdiworkspacechrome.h"
#include "ui/theme/iconfactory.h"
#include "ui/theme/themehelpers.h"
#include "ui/util/figurecapture.h"
#include "ui/widgets/welcomepage.h"
#include "io/gdaldrivers.h"
#include "ui/dialogs/sublayerselectiondialog.h"
#include <QScreen>

#include "ui/dialogs/dialoglayoutpersistence.h"
#include "ui/dialogs/dialogregistry.h"
#include "ui_swmmvis.h"
#include "version.h"
#include "legacy_version.h"

#include "core/loadprogress.h"
#include "core/unitsystem.h"
#include "ui/widgets/attributepickermenu.h" // Slice PT.1 — picker for plotTimeSeries
#include "core/preferencesmanager.h"
#include "core/swmmdatetime.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h" // #36 — MapUndoStack* → QUndoStack* upcast at dialog calls
#include "map/spatialreferencesystem.h"
#include "map/openswmmvisscene.h"
#include "map/mapextent.h"
#include "project/ioportabilitynormalizer.h"
#include "project/openswmmvisworkspace.h"
#include "project/examplesseeder.h"
#include "project/projectserializer.h"
#include "layers/unavailablelayer.h"
#include "project/saveaspathnormalizer.h"
#include "simulation/runpathresolver.h" // Slice QB.3
#include "layers/swmmmodellayer.h"

// Slice BI-MK.LT — renderer classes used by onLayerKindStyleRequested.
#include "render/colorramp.h"
#include "render/ifeaturerenderer.h"
#include "render/isublayerhost.h"
#include "render/intervalbinner.h"
#include "render/renderers/categorizedrenderer.h"
#include "render/renderers/graduatedrenderer.h"
#include "render/renderers/singlesymbolrenderer.h"
#include "render/timeoverlaystyle.h"
#include "history/scenarioservice.h"
#include "swmmvisprojectwindow.h"
#include "core/crsreproject.h"
#include "ui/dialogs/crsselectiondialog.h"
#include "ui/dialogs/crschangedialog.h"
#include "ui/dialogs/aboutdialog.h"
#include "ui/dialogs/layerstyledialog.h"
#include "ui/dialogs/import/importfeaturelayerdialog.h"
#include "ui/dialogs/meshgenerationdialog.h"
#include "ui/dialogs/channelburndialog.h"
#include "ui/dialogs/pluginsdialog.h"
#include "ui/dialogs/preferencesdialog.h"
// Slice Z.17c — Style Manager dialog.
#include "ui/dialogs/stylemanagerdialog.h"
// Slice Z.18 — Layer Styling dock.
#include "ui/panels/layerstylingdock.h"
#include "ui/dialogs/simulationoptionsdialog.h"
#include "ui/dialogs/climatologydialog.h"
#include "ui/dialogs/heatconfigdialog.h"
#include "ui/dialogs/heatrasterassigndialog.h"
#include "ui/configurationsession.h"
#include "ui/heatconfigurationundo.h"
#include "ui/dialogs/wateragesourcesdialog.h"
#include "ui/dialogs/initialqualitydialog.h"
#include "ui/dialogs/reactionsystemeditordialog.h"
#include "ui/dialogs/mesh2dresultsexportdialog.h"
#include "ui/dialogs/statisticsdashboarddialog.h"
#include "ui/dialogs/tabularresultsdialog.h"
#include "ui/dialogs/userflagsdialog.h"
#include "layers/tabulardatalayer.h"
#include "selection/selectionmanager.h"
#include "plot/profilenetworkadapter.h"
#include "plot/profilerouter.h"
#include "layers/swmmresultslayer.h"

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_model.h> // swmm_model_write_compat (SWMM 5.x runs)
#include <openswmm/engine/openswmm_output.h>

#include <QClipboard>
#include <QDockWidget>
#include <QScopedValueRollback>
#include <QTabWidget>
#include "ui/panels/plotdock.h"
#include <QGuiApplication>
#include <QPainter>
#include <QPrintDialog>
#include <QPrinter>

#include <vector>
#include "ui/dialogs/profileplotdialog.h"
#include "ui/dialogs/meshprofileplotdialog.h"
#include "ui/dialogs/savedprofilesdialog.h"
#include "ui/dialogs/rasterprofileplotdialog.h"
#include "ui/dialogs/comparisonplotdialog.h"
#include "ui/dialogs/rainfallvisualizationdialog.h"
#include "ui/dialogs/plotvariablepickerdialog.h"
#include "plot/gwnetworkexchangesource.h"
#include "plot/reportseries.h"
#include "plot/swmmoutrunlayer.h"
#include "plot/comparisonplotmodel.h"
#include "ui/dialogs/addbasemapdialog.h"
#include "ui/widgets/legendoverlay.h"
#include "ui/models/maptoolsmodel.h"
#include "ui/widgets/maptoolsoverlay.h"
#include "ui/widgets/playbackstrip.h"
#include "ui/dialogs/selectbylocationdialog.h"
#include "ui/widgets/timeoverlay.h"
#include "ui/panels/layertreepanel.h"
#include "ui/panels/legenddock.h"
#include "ui/editors/comprehensiveeditorregistry.h"
#include "ui/editors/dataobjectdraftsession.h"
#include "ui/panels/objectbrowserpanel.h"
#include "ui/panels/propertiespanel.h"
#include "ui/panels/groundwaterfeaturespage.h"
#include "ui/panels/groundwaterpanel.h"
#include "ui/panels/sectionviewpanel.h"
#include "ui/panels/attributetablepanel.h"

#include "selection/selectionops.h"

#include <QApplication> // focusWidget() — Ctrl+C dispatch in onCopyActiveView
#include <QFocusEvent>
#include "plugins/filefilterregistry.h"
#include "selection/selectionmanager.h"
#include "simulation/simulationrunner.h"
#include "simulation/componentexecution.h"
#include "simulation/checkpointmodel.h"
#include "simulation/runpathlease.h"
#include "ui/dialogs/checkpointsdialog.h"
#include "core/swmmdatetime.h"
#include <openswmm/engine/openswmm_surface_ownership.h>
#include <openswmm/engine/openswmm_checkpoint.h>
#include <QCryptographicHash>
#ifdef Q_OS_MACOS
#include "platform/macoswindowutils.h" // App Nap hold while a run streams
#endif
#include "ui/dialogs/statusreportdialog.h" // Slice GUI-2026-05-30 §6
#include "simulation/simulationstatusmodel.h"

#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_nodes.h>   // node id enumeration for coupled-node dropdown
#include <openswmm/engine/openswmm_spatial.h> // node coordinates for Auto-couple
#include <openswmm/engine/openswmm_gw2d.h>    // Remap 2D-aquifer preview
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_subcatchments.h>
#include "map/tools/maptoolidentify.h" // IdentifyResult

#include <functional>
#include <QPointer>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QEvent>
#include <QFrame>
#include <QMdiSubWindow>
#include <QTimer>
#include "layers/openswmmvislayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/wfslayer.h"

#include <ogr_spatialref.h>
#include "layers/gisrasterlayer.h"
#include "layers/swmmresultslayer.h"
#include "output/outputstatsregistry.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "mesh/inpmeshreader.h"
#include "mesh/meshcellgeom.h"
#include "mesh/meshobjectref.h"
#include "ui/dialogs/mesh2dgroundwaterdialog.h"
#include "ui/processlock.h"
#include "ui/dialogs/mesh2dsurfacequalitydialog.h"
#include "ui/dialogs/frozengrounddialog.h"
#include "ui/dialogs/meshsnowdialog.h"
#include "ui/dialogs/assignraingagesdialog.h"
#include "ui/dialogs/meshattributeassigndialog.h"
#include "ui/dialogs/infilassigntoselectiondialog.h"
#include "animation/animationcontroller.h"
#include "ui/toolbars/terraintoolbar.h"
#include "ui/toolbars/viewtoolbar.h"
#include "ui/toolbars/compacttoolbarcontroller.h"
#include "ui/toolbars/mesheditingtoolbar.h"
#include "ui/toolbars/ribbongroup.h"

#include "layers/swmmmodellayer.h"
#include "map/tools/maptoolselect.h"
#include "map/tools/maptoolplotpick.h"
#include "map/tools/maptoolselectprofile.h"
#include "map/tools/maptooladdnode.h"
#include "map/tools/maptooladdvirtualnode.h"
#include "map/tools/maptooladdinletnode.h"

#include <QDesktopServices>
#include <QDockWidget>
#include <QFile>
#include <QStandardPaths>
#include <QUrl>
#include <QSignalBlocker>
#include <QValidator>
#include <QRegularExpression>

namespace swmmunits = openswmmvis::core::units;

// Load-phase profiling (opt-in). Enable with:
//   QT_LOGGING_RULES="openswmm.load.*=true"
// Orchestration-level timings: .oswp JSON parse/dispatch and the sidecar
// apply. Per-layer categories (openswmm.load.model / .results / .raster /
// .vector) carry the fine-grained breakdown. Off by default.
Q_LOGGING_CATEGORY(lcLoadProject, "openswmm.load.project")
// 2D mesh auto-load breakdown (INP/.2dm parse vs scene-geometry build) —
// Mesh Tiled LOD plan Phase 0/1.
Q_LOGGING_CATEGORY(lcLoadMesh, "openswmm.load.mesh")
// GUI-thread tail of a file open (BULK_DELETE_AND_WINDOWS_OPEN_PERF_PLAN
// Phase 0): dock rebinds, warning drains, settings writes, .inp re-reads —
// everything the worker-side categories above cannot see.
Q_LOGGING_CATEGORY(lcLoadGui, "openswmm.load.gui")

namespace
{

// QGIS / ArcGIS-style preset scale list (largest scale → smallest, i.e.
// most-zoomed-in to most-zoomed-out).  Plain numerator-1 denominators.
/**
 * @brief Provide the application map-scale denominator presets in increasing numeric order.
 * @return Borrowed immutable process-lifetime vector from 100 through 25,000,000; no allocation
 * or ownership transfer to the caller after static initialization.
 */
const QVector<double> &kMapScalePresets()
{
    static const QVector<double> presets = {100,    200,     500,     1000,     2000,    2500,
                                            5000,   10000,   25000,   50000,    100000,  250000,
                                            500000, 1000000, 5000000, 10000000, 25000000};
    return presets;
}

// Format a denominator as "1:12,345" using grouping separators that match
// the user's locale (falls back to comma if the locale has none).
/**
 * @brief Format a finite positive map-scale denominator as a localized 1:N display string.
 * @param denom Denominator rounded with llround; callers must keep rounded value in signed
 * 64-bit range, since huge finite inputs are not range-checked here.
 * @return Owned locale-grouped display; nonpositive/nonfinite input gives literal 1:1.
 * Tiny positive inputs can round to zero. Does not affect canvas scale or parse input.
 */
QString formatScaleText(double denom)
{
    if (denom <= 0.0 || !std::isfinite(denom))
        return QStringLiteral("1:1");
    // Round to nearest integer for display — fractional N would be confusing.
    const qlonglong n = static_cast<qlonglong>(std::llround(denom));
    return QStringLiteral("1:%1").arg(QLocale().toString(n));
}

/**
 * @brief Size a status bar value to its text: `box` (the field itself, or the combo holding it)
 * becomes as wide as `edit`'s whole text plus the frame, padding and arrow around it.
 * It grows at once and shrinks only by more than two figures, so a readout that changes as the
 * cursor moves or the map zooms does not make the widgets beside it jitter.
 */
void fitStatusValueToText(QWidget *box, QLineEdit *edit)
{
    QStyleOptionFrame option;
    option.initFrom(edit);
    option.lineWidth = edit->hasFrame()
                           ? edit->style()->pixelMetric(QStyle::PM_DefaultFrameWidth, &option, edit)
                           : 0;
    const QRect area = edit->style()
                           ->subElementRect(QStyle::SE_LineEditContents, &option, edit)
                           .marginsRemoved(edit->textMargins());
    // QLineEdit insets its text 2 px from each side of that area, and scrolls it once the text,
    // 1 px and the text cursor no longer fit.
    const int around = box->width() - (area.width() - 4) + 1 +
                       edit->style()->pixelMetric(QStyle::PM_TextCursorWidth, &option, edit);
    const QFontMetricsF metrics(edit->font());
    const int need = qCeil(metrics.horizontalAdvance(edit->text())) + around;
    const int slack = qCeil(2 * metrics.horizontalAdvance(QLatin1Char('0')));
    if (need > box->minimumWidth() || box->minimumWidth() - need > slack)
        box->setFixedWidth(need);
}

// Parse "1:N", "N", "1 : N" etc. with grouping characters into a positive
// denominator.  Returns 0.0 if the string is not a valid scale.
/**
 * @brief Parse a positive finite denominator from bare N or optional 1: prefix text.
 * @param raw Borrowed input copied/trimmed; removes commas, spaces, nonbreaking/narrow spaces
 * and apostrophes before QString::toDouble. Dot is the decimal separator; grouping removal
 * is permissive and is not a locale-aware numeric grammar.
 * @return Positive finite value, or zero for empty/failed/nonpositive/nonfinite input.
 * Does not clamp to presets or retain the string.
 */
double parseScaleText(const QString &raw)
{
    QString s = raw.trimmed();
    if (s.isEmpty())
        return 0.0;

    // Drop the optional "1:" / "1 :" prefix.
    static const QRegularExpression prefixRe(QStringLiteral("^\\s*1\\s*:\\s*"));
    s.remove(prefixRe);

    // Strip grouping characters (commas, spaces, narrow-no-break, apostrophes).
    s.remove(QChar(','));
    s.remove(QChar(' '));
    s.remove(QChar(0x00A0)); // non-breaking space
    s.remove(QChar(0x202F)); // narrow no-break space
    s.remove(QChar('\''));

    bool ok = false;
    const double n = s.toDouble(&ok);
    return (ok && n > 0.0 && std::isfinite(n)) ? n : 0.0;
}

// QValidator that allows partial typing of "[1[ :]] <digits>[,. <digits>]…".
class MapScaleValidator : public QValidator
{
public:
    /**
     * @brief Construct a validator for permissive partial map-scale typing.
     * @param parent Optional Qt owner; caller owns a parentless validator. No text is validated
     * during construction and no canvas or settings reference is retained.
     */
    explicit MapScaleValidator(QObject *parent = nullptr) : QValidator(parent) {}
    /**
     * @brief Classify scale input against the editor's permissive character grammar without
     * modifying it.
     * @param input Borrowed mutable text inspected only; whitespace-only is Intermediate.
     * The unnamed cursor-position reference is deliberately ignored and unchanged.
     * @return Acceptable for a regex match, otherwise Invalid. Character acceptance does not
     * prove a positive finite denominator: parseScaleText performs semantic validation.
     */
    State validate(QString &input, int & /*pos*/) const override
    {
        if (input.trimmed().isEmpty())
            return Intermediate;
        static const QRegularExpression re(
            QStringLiteral("^\\s*(?:1\\s*:?\\s*)?[\\d ,'\\xA0\\x{202F}]*\\.?\\d*\\s*$"));
        return re.match(input).hasMatch() ? Acceptable : Invalid;
    }
};

/*! A-13: open a dock panel if it is closed, bring it to the front of its tab group and move
 *  the keyboard focus to its first focusable control. A panel shortcut never hides its panel.
 * @param[in,out] dock Required live dock of the main window. */
void focusDockPanel(QDockWidget *dock)
{
    dock->show();
    dock->raise();
    if (dock->isFloating())
        dock->activateWindow();
    QWidget *contents = dock->widget();
    if (!contents)
        return;
    const auto focusable = [dock](QWidget *w) {
        return (w->focusPolicy() & Qt::TabFocus) && w->isEnabled() && w->isVisibleTo(dock);
    };
    QWidget *target = focusable(contents) ? contents : nullptr;
    for (QWidget *w = contents->nextInFocusChain(); !target && w && w != contents;
         w = w->nextInFocusChain())
        if (contents->isAncestorOf(w) && focusable(w))
            target = w;
    (target ? target : contents)->setFocus(Qt::ShortcutFocusReason);
}

} // namespace

SWMMVis::SWMMVis(QWidget *parent) : QMainWindow(parent), ui(new Ui::SWMMVis)
{
    ui->setupUi(this);

    // Feature A — accept drops of .inp / .oswp files anywhere on the window.
    setAcceptDrops(true);

    initializeToolBars();
    initializeStatusBar();
    initializeWelcomeScreen();
    initializeDockWidgets();
    openswmmvis::ui::ensureToolboxPanel(this);
    initializeHistory();
    initializeMenus();
    // After the docks (the actions capture mFeatureLayerPanel) and before
    // registerActions(), which sweeps the catalog by objectName.
    initializeFeatureLayerActions();
    initializeMapTools();
    initializeSettings();
    registerActions();
    initializeDefaultWorkspaceSession();
    initializeExtensions();
    // The time series editor's Geopackage source picks and refreshes
    // observation copies through the native observation-dataset flow.
    openswmmvis::ui::installTimeseriesObservationSource();

    // Allow the window to shrink well below the size implied by the toolbars,
    // dock widgets and central MDI area so it can be snapped/tiled to half the
    // screen. A QMainWindow otherwise derives its minimum from its children;
    // an explicit minimum overrides that layout-computed floor.
    setMinimumSize(480, 360);

    // Dev/testing hook — open a model on startup without touching the UI.
    // Drives screenshot-based rendering verification (the offscreen QPA
    // cannot read back scene-graph pixels, so live-app captures are the only
    // pixel-true evidence on the app's forced OpenGL RHI backend); see
    // workplans/HANDOFF_MESH_LOD_UI_TESTING_2026-07-16.md. No-op unless the
    // env var names an existing file.
    const QString startupInp = qEnvironmentVariable("SWMMVIS_OPEN_ON_STARTUP");
    if (!startupInp.isEmpty() && QFile::exists(startupInp))
        QTimer::singleShot(0, this, [this, startupInp]() {
            // Dispatch on extension, the same way onOpen() does. A .oswp
            // handed to this hook used to be parsed AS an .inp, which yields
            // a model with zero objects and no complaint — and a project is
            // exactly what a figure of the Layers panel needs, since only the
            // project carries the basemap and raster layers.
            if (startupInp.endsWith(QStringLiteral(".oswp"), Qt::CaseInsensitive))
                openProjectFile(startupInp);
            else
                openSingleINP(startupInp);
        });

    // Dev/testing hook — SWMMVIS_CAPTURE_MANIFEST=<json> drives a whole list of
    // user-manual figures to PNG and quits (docs/manual/figures.json). Pairs
    // with SWMMVIS_OPEN_ON_STARTUP above: one launch per model captures every
    // figure that model serves. No-op unless the env var names a manifest.
    if (auto *capture = openswmmvis::ui::FigureCapture::createIfRequested(this, this))
        capture->start();

    // Dev/testing hook (pairs with SWMMVIS_OPEN_ON_STARTUP) — time Flow
    // Balance on an existing output with nobody at the keyboard:
    //   SWMMVIS_TRACE_PERF="out=<.out>;rpt=<.rpt>;seed=<node>;upstream=1;repeat=2"
    // Registers the output as a completed run of the opened model with the
    // same registry calls a finished simulation makes, analyzes the seed,
    // logs per-stage timings under openswmm.trace.perf, repeats on the saved
    // package, then quits. No-op unless the env var is set.
    const QString tracePerf = qEnvironmentVariable("SWMMVIS_TRACE_PERF");
    if (!tracePerf.isEmpty()) {
        QHash<QString, QString> spec;
        for (const auto &pair : tracePerf.split(';', Qt::SkipEmptyParts))
            spec.insert(pair.section('=', 0, 0).trimmed(), pair.section('=', 1).trimmed());
        auto *poll = new QTimer(this);
        poll->setInterval(250);
        auto ready = std::make_shared<int>(0);
        connect(poll, &QTimer::timeout, this, [this, poll, spec, ready]() {
            auto *pw = activeProjectWindow();
            auto *model = pw ? pw->modelLayer() : nullptr;
            if (!model || !model->engine() || swmm_node_count(model->engine()) <= 0 || ++*ready < 4)
                return;
            poll->stop();
            poll->deleteLater();
            using namespace openswmmvis::trace;
            const QString out = spec.value("out"), rpt = spec.value("rpt"),
                          seed = spec.value("seed");
            const bool upstream = spec.value("upstream", "1") != "0";
            auto remaining = std::make_shared<int>(qMax(1, spec.value("repeat", "1").toInt()));
            auto *registry = pw->statsRegistry();
            QElapsedTimer timer;
            timer.start();
            const QString runId =
                registry->beginRun(out, Snapshot::capture(model, nullptr).toJson(), rpt);
            registry->finishRun(runId, true, false);
            qCInfo(lcTracePerf).noquote()
                << QStringLiteral("trace.perf run=%1 stage=hookRegisterRun ms=%2")
                       .arg(runId)
                       .arg(timer.restart());
            auto *output = findOrCreateResultsLayer(pw, out, rpt);
            QList<QString> warnings, errors;
            if (!output || !output->openResults(warnings, errors)) {
                qWarning().noquote()
                    << "SWMMVIS_TRACE_PERF: cannot open" << out << errors.join('\n');
                QTimer::singleShot(0, qApp, &QCoreApplication::quit);
                return;
            }
            pw->setActiveResultsLayer(output);
            qCInfo(lcTracePerf).noquote()
                << QStringLiteral("trace.perf run=%1 stage=hookOpenResults ms=%2")
                       .arg(runId)
                       .arg(timer.restart());
            auto *controller = TraceController::forProject(pw);
            auto wall = std::make_shared<QElapsedTimer>();
            auto launch = std::make_shared<std::function<void()>>();
            *launch = [pw, output, seed, upstream, wall]() {
                wall->start();
                TraceAnalysisDialog::showFor(pw, upstream, false, seed, output);
            };
            connect(controller, &TraceController::finished, this,
                    [this, wall, remaining, launch](const QString &id, bool cancelled) {
                        qCInfo(lcTracePerf).noquote()
                            << QStringLiteral("trace.perf run=%1 stage=wall ms=%2 cancelled=%3")
                                   .arg(id)
                                   .arg(wall->elapsed())
                                   .arg(cancelled);
                        if (--*remaining > 0)
                            QTimer::singleShot(1000, this, [launch]() { (*launch)(); });
                        else
                            QTimer::singleShot(1500, qApp, &QCoreApplication::quit);
                    });
            (*launch)();
        });
        poll->start();
    }
}

SWMMVis::~SWMMVis()
{
    openswmmvis::ui::setNoticeSink({}); // the Message Log goes with this window
    mRunControllerShuttingDown = true;
    openswmmvis::ExtensionManager::instance()->shutdown();
    // Keep the controller and projects alive until the native workers publish
    // their real outcomes. Deleting a runner merely joins its worker and would
    // discard the watcher's queued finished signal, leaving a live operation in
    // the application registry after this window disappears.
    for (const auto &operationId : mRunAttemptOwners.keys())
        requestRunCancellation(operationId);
    QList<QPointer<SimulationRunner>> runners;
    for (auto *runner : std::as_const(mActiveRunners))
        runners.append(runner);
    for (const auto &runner : runners) {
        if (!runner || mActiveRunners.value(runner->jobId()) != runner)
            continue;
        if (auto *registry = openswmmvis::ExtensionStateRegistry::instance()) {
            const auto state = registry->operation(runner->property("extensionRunAttemptId").toUuid());
            if (state.operationId.isNull() || state.isTerminal() ||
                state.phase == OpenSWMM::Sdk::ProcessPhase::Queued)
                continue; // A finish callback itself may have reentered native window deletion.
        }
        QEventLoop drain;
        connect(runner, &SimulationRunner::finished, &drain, &QEventLoop::quit);
        drain.exec(QEventLoop::ExcludeUserInputEvents);
    }
    // A reentrant teardown can also interrupt accepted preparation before it
    // owns a runner. No native worker was dispatched for those reservations.
    for (const auto &operationId : mRunAttemptOwners.keys()) {
        if (auto *registry = openswmmvis::ExtensionStateRegistry::instance()) {
            registry->finishOperation(operationId, OpenSWMM::Sdk::ProcessPhase::Cancelled);
            registry->retireOperation(operationId);
        }
        releaseRunAttempt(operationId);
    }
    // Project destruction updates the active units and shared controls. Finish
    // it while those controls still exist, before QWidget deletes children.
    const auto projects = findChildren<SWMMVisProjectWindow *>();
    for (auto *project : projects)
        delete project;
    // QWidget's destructor hides the children after this body; the MDI area
    // then announces a sub-window change, and its handlers (rebuildWindowMenu,
    // onActiveSubWindowChanged) would read the freed ui. Nothing needs them now.
    disconnect(ui->mdiAreaCentral, nullptr, this, nullptr);
    mMenuWindow = nullptr;
    delete ui;
}

// ── Drag-and-drop of project / model files (Feature A) ──────────────────────

QStringList SWMMVis::acceptableDropPaths(const QMimeData *mime) const
{
    QStringList paths;
    if (!mime || !mime->hasUrls())
        return paths;

    for (const QUrl &url : mime->urls()) {
        if (!url.isLocalFile())
            continue;
        const QString path = url.toLocalFile();
        if (!QFileInfo(path).isFile())
            continue;
        if (path.endsWith(QStringLiteral(".inp"), Qt::CaseInsensitive) ||
            path.endsWith(QStringLiteral(".oswp"), Qt::CaseInsensitive))
            paths << path;
    }
    return paths;
}

void SWMMVis::dragEnterEvent(QDragEnterEvent *event)
{
    if (!acceptableDropPaths(event->mimeData()).isEmpty())
        event->acceptProposedAction();
    else
        event->ignore();
}

void SWMMVis::dragMoveEvent(QDragMoveEvent *event)
{
    if (!acceptableDropPaths(event->mimeData()).isEmpty())
        event->acceptProposedAction();
    else
        event->ignore();
}

void SWMMVis::dropEvent(QDropEvent *event)
{
    const QStringList paths = acceptableDropPaths(event->mimeData());
    if (paths.isEmpty()) {
        event->ignore();
        return;
    }
    event->acceptProposedAction();

    // onOpenProject() routes .oswp vs .inp and de-dups already-open windows.
    for (const QString &path : paths)
        onOpenProject(path);
}

// ── Logging ───────────────────────────────────────────────────────────────

void SWMMVis::onLogMessage(const QString &message,
                           OpenSWMMVisLogMessage::LogMessageType messageType)
{
    QString name = QString::fromStdString(std::string(
        QMetaEnum::fromType<OpenSWMMVisLogMessage::LogMessageType>().valueToKey(messageType)));

    mLogMessagesModel->appendRow(QList<QStandardItem *>()
                                 << new QStandardItem(QDateTime::currentDateTime().toString(
                                        "MM/dd/yyyy hh:mm:ss"))
                                 << new QStandardItem(name) << new QStandardItem(message));

    // Bounded. A warning-heavy run appended forever, and on macOS every
    // rowsInserted makes the accessibility bridge rebuild the view's whole
    // element array (quadratic in rows; a prior capture held 4.5 GB of
    // QMacAccessibilityElement). Trim the oldest rows in ONE batch so the
    // trim itself is a single rowsRemoved, not two thousand.
    constexpr int kLogRowCap = 20000, kLogRowTrim = 2000;
    if (mLogMessagesModel->rowCount() > kLogRowCap)
        mLogMessagesModel->removeRows(0, kLogRowTrim);

    // Perf-plan Phase B2: scrollToBottom() forces a full view relayout, and
    // adoptOpenEngine drains every engine diagnostic through this slot — a
    // messy model paid one relayout PER warning row.  Coalesce to one scroll
    // per event-loop turn; the burst still ends pinned to the newest row.
    if (!mLogScrollPending) {
        mLogScrollPending = true;
        QTimer::singleShot(0, this, [this] {
            mLogScrollPending = false;
            if (ui && ui->treeViewMessageLogs)
                ui->treeViewMessageLogs->scrollToBottom();
        });
    }
}

void SWMMVis::beginFileOpen(const QString &path)
{
    const QString name = QFileInfo(path).fileName();
    onLogMessage(tr("Opening %1 …").arg(name), OpenSWMMVisLogMessage::LogMessageType::Information);
    statusBar()->showMessage(tr("Opening %1…").arg(name));
    onSetProgressBarBusy(true);
}

void SWMMVis::endFileOpen(const QString &path, bool ok, const QString &summary, qint64 elapsedMs,
                          const QString &errorDetail)
{
    onSetProgressBarBusy(false);
    statusBar()->clearMessage();

    const QString name = QFileInfo(path).fileName();
    if (ok) {
        const QString msg = summary.isEmpty()
                                ? tr("Opened %1 (%2 ms)").arg(name).arg(elapsedMs)
                                : tr("Opened %1 (%2, %3 ms)").arg(name, summary).arg(elapsedMs);
        onLogMessage(msg, OpenSWMMVisLogMessage::LogMessageType::Information);
    } else {
        const QString msg = errorDetail.isEmpty()
                                ? tr("Failed to open %1").arg(name)
                                : tr("Failed to open %1: %2").arg(name, errorDetail);
        onLogMessage(msg, OpenSWMMVisLogMessage::LogMessageType::Error);
    }
}

// ── Initialization ────────────────────────────────────────────────────────

void SWMMVis::initializeDefaultWorkspaceSession()
{
    if (!mProject)
        mProject = OpenSWMMVisWorkspace::newInstance(QString(), this);
    // (Workspace-init chatter removed — Message Log is for modeling
    // events only, not GUI-lifecycle noise.)
}

// ── Active-window helpers ─────────────────────────────────────────────────

SWMMVisProjectWindow *SWMMVis::activeProjectWindow() const
{
    // Prefer the cached value so a focus-on-dock click doesn't make
    // toolbar actions ("Add Vector", etc.) think there's no active project.
    // Fall back to the MDI area's notion only if the cache is stale (e.g.
    // before onActiveSubWindowChanged has fired for the first time).
    if (mActiveProjectWindow)
        return mActiveProjectWindow;
    QMdiSubWindow *sub = ui->mdiAreaCentral->activeSubWindow();
    return qobject_cast<SWMMVisProjectWindow *>(sub);
}

MapCanvas *SWMMVis::activeCanvas() const
{
    if (auto *w = activeProjectWindow())
        return w->canvas();
    return nullptr;
}

namespace
{

/// Published GUI documentation (docs/ built by doxygen, .github/workflows/documentation.yml).
constexpr const char *kGuiDocsUrl = "https://www.hydrocouple.org/openswmm.gui/";

/**
 * @brief URL of a published manual page from its doxygen `@page` name.
 * @param[in] page Page name as written after `@page` in docs/manual (e.g. "user_manual").
 * @return Absolute URL under kGuiDocsUrl.
 * @details docs/Doxyfile sets CREATE_SUBDIRS with CREATE_SUBDIRS_LEVEL 8, so doxygen files
 * each page under d<x>/d<yy>/ taken from bytes 14 and 15 of the MD5 of its name.
 */
QString manualPageUrl(const char *page)
{
    const QByteArray name(page);
    const QByteArray md5 = QCryptographicHash::hash(name, QCryptographicHash::Md5);
    return QStringLiteral("%1d%2/d%3/%4.html")
        .arg(QString::fromUtf8(kGuiDocsUrl))
        .arg(uchar(md5.at(14)) & 0xf, 0, 16)
        .arg(uchar(md5.at(15)), 2, 16, QLatin1Char('0'))
        .arg(QString::fromUtf8(name));
}

/// The user manual opened by Help > Help and the Welcome page's "User Manual" link.
QString userManualUrl() { return manualPageUrl("user_manual"); }

/**
 * @brief Proxy style that forces tab-close buttons to render on the
 * RIGHT side of the tab. macOS's native Qt style defaults to
 * LEFT (Safari convention); the SWMM GUI preference is RIGHT so
 * the close affordance matches the platform-neutral / Windows
 * feel the rest of the app uses.
 */
class TabCloseRightStyle : public QProxyStyle
{
public:
    /**
     * @brief Create a proxy style forcing MDI close buttons to the right side.
     * @param base Base style passed to QProxyStyle, which manages it under Qt's proxy-style
     * ownership contract. Caller must follow Qt style-sharing/lifetime rules; no clone here.
     */
    explicit TabCloseRightStyle(QStyle *base) : QProxyStyle(base) {}
    /**
     * @brief Override only tab-close position and forward all other style hints to the proxy
     * base.
     * @param hint Requested Qt style hint; SH_TabBar_CloseButtonPosition returns RightSide.
     * @param opt Optional borrowed style option forwarded unchanged for other hints.
     * @param w Optional borrowed widget context forwarded unchanged.
     * @param r Optional borrowed output structure forwarded to base; not retained.
     * @return RightSide for the close-position hint, otherwise base result. No widget mutation.
     */
    int styleHint(QStyle::StyleHint hint, const QStyleOption *opt, const QWidget *w,
                  QStyleHintReturn *r) const override
    {
        if (hint == QStyle::SH_TabBar_CloseButtonPosition)
            return QTabBar::RightSide;
        return QProxyStyle::styleHint(hint, opt, w, r);
    }
};

/**
 * @brief Set visibility of the MDI tab corresponding to a known subwindow's insertion-order
 * index.
 * @param area Optional borrowed MDI area; null is inert.
 * @param sub Optional borrowed subwindow; absent membership is inert.
 * @param visible Requested tab visibility only, without changing the subwindow itself.
 * No-op without internal tab bar or valid index. Relies on nonreorderable tab order matching
 * subWindowList; does not remove widgets, acquire ownership or save settings.
 */
void setSubWindowTabVisible(QMdiArea *area, QMdiSubWindow *sub, bool visible)
{
    if (!area || !sub)
        return;
    auto *tabBar = area->findChild<QTabBar *>();
    if (!tabBar)
        return;
    const int idx = area->subWindowList().indexOf(sub);
    if (idx >= 0 && idx < tabBar->count())
        tabBar->setTabVisible(idx, visible);
}

/**
 * @brief Item delegate that paints a QProgressBar in the Progress
 * column of the Simulation Status tree view. Reads the percent
 * value from Qt::UserRole (an integer 0–100 carried by the
 * model) and falls back to a blank cell if that role isn't set
 * (e.g. for the warning child rows).
 */
class ProgressBarDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    /**
     * @brief Paint the default cell background and an optional bounded horizontal progress
     * indicator.
     * @param painter Required borrowed painter, used synchronously by Qt style drawing.
     * @param option Borrowed view geometry/palette/state; copied before text suppression.
     * @param index Borrowed model cell; Qt::UserRole must convert to int to draw progress.
     * Missing/nonconvertible role leaves background only; percent clamps to 0..100. Uses a
     * maximum 14-pixel band and process-static Fusion style, with app-style fallback. Does
     * not modify model data, own painter/index or install a real widget in the cell.
     */
    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        // Paint the default cell background first (selection color,
        // alternating rows, grid lines) using the real index so the
        // styling the view expects is applied.
        QStyleOptionViewItem bgOpt = option;
        bgOpt.text.clear(); // don't draw any text
        QStyledItemDelegate::paint(painter, bgOpt, index);

        // Child (warning) rows don't carry a progress value; skip.
        const QVariant pctVar = index.data(Qt::UserRole);
        if (!pctVar.isValid() || !pctVar.canConvert<int>())
            return;
        const int pct = qBound(0, pctVar.toInt(), 100);

        QStyleOptionProgressBar bar;
        // Constrain to a horizontal band — on macOS the native QProgressBar
        // minimum height can push the cell to render tall/square, which
        // looked "vertical". Clamping to 14 px tall keeps the bar horizontal
        // and sits comfortably inside a normal tree-view row.
        QRect r = option.rect.adjusted(4, 0, -4, 0);
        const int barH = qMin(r.height() - 4, 14);
        const int yOff = (r.height() - barH) / 2;
        bar.rect = QRect(r.left(), r.top() + yOff, r.width(), barH);
        bar.minimum = 0;
        bar.maximum = 100;
        bar.progress = pct;
        bar.text = QStringLiteral("%1%").arg(pct);
        bar.textVisible = true;
        bar.textAlignment = Qt::AlignCenter;
        bar.palette = option.palette;
        bar.direction = option.direction;
        bar.fontMetrics = option.fontMetrics;
        // State_Horizontal tells the style to orient the chunk horizontally
        // (some platform styles otherwise default to vertical for tall rects).
        bar.state = QStyle::State_Enabled | QStyle::State_Active | QStyle::State_Horizontal;

        // Use the Fusion style to paint — its progress-chunk is the standard
        // blue used by the bottom status-bar QProgressBar, and it renders
        // the same way on every platform (macOS native would otherwise draw
        // an aqua/teal gradient that doesn't match).
        static QStyle *fusion = QStyleFactory::create(QStringLiteral("Fusion"));
        QStyle *style = fusion ? fusion : QApplication::style();
        style->drawControl(QStyle::CE_ProgressBar, &bar, painter);
    }
};

} // anonymous namespace

void SWMMVis::initializeWelcomeScreen()
{
    // Theme-track the MDI backdrop and give the welcome tab an opaque
    // background, so the model sub-window Qt leaves restored in the viewport
    // cannot show through it. See mdiworkspacechrome.h.
    openswmmvis::ui::installMdiWorkspaceChrome(ui->mdiAreaCentral, ui->welcomeWidget);
    // File > Close holds the platform's Close key; each tab's own Close keeps only the menu entry.
    openswmmvis::ui::releaseSubWindowCloseShortcuts(ui->mdiAreaCentral);

    // Force the MDI's internal tab bar to render close-X on the RIGHT
    // (macOS defaults to LEFT via the native style hint). The application style (ChromeStyle
    // over Fusion, installed before this window is built) already puts it on the right; only a
    // style that does not gets the proxy, which must never wrap the application style itself
    // (QProxyStyle takes ownership of its base).
    auto *tabBar = ui->mdiAreaCentral->findChild<QTabBar *>();
    if (tabBar && tabBar->style()->styleHint(QStyle::SH_TabBar_CloseButtonPosition, nullptr,
                                             tabBar) != QTabBar::RightSide) {
        tabBar->setStyle(new TabCloseRightStyle(tabBar->style()));
        // Tabs that already exist (the welcome tab is added during
        // setupUi, before this style swap) carry their close button in
        // the LEFT slot. QTabBarPrivate::closeTab() looks the clicked
        // button up only on the side the hint reports at click time —
        // RightSide from here on — so a left-slot button no longer maps
        // to any tab and its clicks are silently dropped (welcome tab
        // X did nothing). Migrate existing buttons to the right slot.
        for (int i = 0; i < tabBar->count(); ++i) {
            QWidget *btn = tabBar->tabButton(i, QTabBar::LeftSide);
            if (btn && !tabBar->tabButton(i, QTabBar::RightSide)) {
                tabBar->setTabButton(i, QTabBar::LeftSide, nullptr);
                tabBar->setTabButton(i, QTabBar::RightSide, btn);
            }
        }
    }

    // Welcome sub-window lifecycle (simplified from the previous
    // delete-on-close + reparent scheme, which was brittle — reopen via
    // Help → Show Welcome sometimes failed the tab-close button because
    // the reparent path left welcomeWidget in an ambiguous parent
    // state). New scheme: the sub-window is KEPT alive (not destroyed
    // on close) and we just toggle its visibility. Closing via the tab
    // X hides the sub (Qt's default for close() when WA_DeleteOnClose
    // is false). NOTE: QMdiArea does NOT drop the tab of a hidden sub
    // (tabs are only removed when a sub leaves the area), so every
    // hide/show of the sub also toggles its tab via
    // setSubWindowTabVisible. Reopen = show() + tab visible.
    if (QMdiSubWindow *sub = welcomeSubWindow()) {
        sub->setAttribute(Qt::WA_DeleteOnClose, false);
        sub->installEventFilter(this);
        sub->setWindowTitle(tr("Welcome"));
        sub->setWindowIcon(openswmmvis::ui::IconFactory::icon(QStringLiteral("Welcome")));
    }

    // The page is a view (ui/widgets/welcomepage.h); this window stays its controller and feeds
    // it the same data, wiring its requests to the same handlers.
    using openswmmvis::ui::WelcomePage;
    namespace ex = openswmmvis::project::examples;
    mWelcomePage = new WelcomePage(ui->welcomeWidget);
    ui->welcomeWidget->layout()->addWidget(mWelcomePage);
    connect(mWelcomePage, &WelcomePage::newProjectRequested, this, &SWMMVis::onNewProject);
    connect(mWelcomePage, &WelcomePage::openRequested, this, [this] { onOpenProject(); });
    connect(mWelcomePage, &WelcomePage::recentFileRequested, this,
            [this](const QString &path) { onOpenProject(path); });
    connect(mWelcomePage, &WelcomePage::clearRecentFilesRequested, this,
            &SWMMVis::onClearRecentFiles);
    connect(mWelcomePage, &WelcomePage::exampleRequested, this,
            [this](const ex::ExampleInfo &info) { openExampleCopy(info); });
    connect(mWelcomePage, &WelcomePage::linkRequested, this,
            [](const QUrl &url) { QDesktopServices::openUrl(url); });

    // Persist "show welcome on startup" toggle and honor it at launch.
    mShowWelcomeScreenOnStartUp =
        mSettings.value(QStringLiteral("SWMMVis::ShowWelcomeOnStartup"), true).toBool();
    mWelcomePage->setShowOnStartup(mShowWelcomeScreenOnStartUp);
    connect(mWelcomePage, &WelcomePage::showOnStartupToggled, this, [this](bool on) {
        mShowWelcomeScreenOnStartUp = on;
        mSettings.setValue(QStringLiteral("SWMMVis::ShowWelcomeOnStartup"), on);
    });
    if (!mShowWelcomeScreenOnStartUp) {
        if (QMdiSubWindow *sub = welcomeSubWindow()) {
            sub->hide(); // hide without triggering the close event
            setSubWindowTabVisible(ui->mdiAreaCentral, sub, false);
        }
    }

    // Learn SWMM links
    mWelcomePage->setLearnLinks({
        {tr("User Manual"), QUrl(userManualUrl())},
        {tr("GUI Reference"), QUrl(QString::fromUtf8(kGuiDocsUrl))},
        {tr("Engine API Reference"),
         QUrl(QStringLiteral("https://www.hydrocouple.org/openswmm.engine"))},
        {tr("Report an Engine Issue"),
         QUrl(QStringLiteral("https://github.com/HydroCouple/openswmm.engine/issues"))},
        {tr("Report a GUI Issue"),
         QUrl(QStringLiteral("https://github.com/HydroCouple/openswmm.gui/issues"))},
        {tr("Email Support"), QUrl(QStringLiteral("mailto:support@hydrocouple.org"))},
    });

    // Example Projects. The seeder mirrors the read-only install payload into
    // the per-user data dir at startup (see SWMMVisApplication's ctor) and
    // hands back whichever dir to scan; discovery understands both
    // directory-per-example bundles (with an optional example.json manifest)
    // and legacy flat .inp files. Every click routes through openExampleCopy()
    // — the baseline is never opened in place. The page groups them by the
    // manifest "category" under collapsible headers (the uncategorized group
    // leads, expanded; named categories follow alphabetically, collapsed).
    mWelcomePage->setExamples(
        ex::discoverExamples(ex::preferredExamplesDir(QCoreApplication::applicationVersion())));
}

void SWMMVis::openExampleCopy(const openswmmvis::project::examples::ExampleInfo &info)
{
    namespace ex = openswmmvis::project::examples;

    const QString chosen = QFileDialog::getExistingDirectory(
        this, tr("Choose a folder to copy \"%1\" into").arg(info.displayName),
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
    if (chosen.isEmpty())
        return;

    const QString exampleName = QFileInfo(info.sourceRoot).fileName();
    const QString destRoot =
        chosen + QLatin1Char('/') +
        (info.isDirectory ? exampleName : QFileInfo(info.sourceRoot).completeBaseName());
    // The path to open inside the copy mirrors openPath's name.
    const QString destOpenPath =
        info.isDirectory ? destRoot + QLatin1Char('/') + QFileInfo(info.openPath).fileName()
                         : destRoot + QLatin1Char('/') + QFileInfo(info.sourceRoot).fileName();

    if (QFileInfo::exists(destRoot)) {
        QMessageBox box(this);
        box.setIcon(QMessageBox::Question);
        box.setWindowTitle(tr("Example copy already exists"));
        box.setText(tr("\"%1\" already exists.").arg(destRoot));
        box.setInformativeText(tr("Open the existing copy, or replace it with "
                                  "a fresh copy of the example?"));
        auto *openBtn = box.addButton(tr("Open Existing"), QMessageBox::AcceptRole);
        auto *replaceBtn = box.addButton(tr("Replace"), QMessageBox::DestructiveRole);
        box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(openBtn);
        box.exec();
        if (box.clickedButton() == openBtn) {
            onOpenProject(destOpenPath);
            return;
        }
        if (box.clickedButton() != replaceBtn)
            return;
        if (!QDir(destRoot).removeRecursively()) {
            QMessageBox::warning(this, tr("Replace failed"),
                                 tr("Could not remove \"%1\".").arg(destRoot));
            return;
        }
    }

    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    QString err;
    bool ok = false;
    if (info.isDirectory) {
        ok = ex::copyDirectoryRecursively(info.sourceRoot, destRoot, &err);
    } else {
        ok = QDir().mkpath(destRoot) && QFile::copy(info.sourceRoot, destOpenPath);
        if (!ok)
            err = tr("Could not copy %1").arg(info.sourceRoot);
    }
    QGuiApplication::restoreOverrideCursor();

    if (!ok) {
        QMessageBox::warning(this, tr("Copy failed"), err);
        return;
    }
    onOpenProject(destOpenPath);
}

void SWMMVis::initializeToolBars()
{
    // Iteration 2 (R3) — the Analysis bar moved out of the .ui and is rebuilt
    // here with the SAME objectName, so saved window state (saveState version
    // 2) keeps restoring. Created before the init functions below fill its
    // ribbon groups; the compact-toolbar controller mounts it onto the window
    // in registerActions().
    //
    // The playback strip (which replaced the Animation tab) sits directly
    // under the map, above the bottom panels, where Composer keeps its time
    // bar: the MDI area and the strip share the central widget. It is not a
    // main-window toolbar, so saved window layouts never move it; it is shown
    // only while the active map has results (updateContextualTabs).
    mPlaybackStrip = new openswmmvis::ui::PlaybackStrip(this);
    {
        QWidget *mdi = takeCentralWidget(); // setCentralWidget would delete it
        auto *central = new QWidget(this);
        central->setObjectName(QStringLiteral("centralWithPlayback"));
        auto *column = new QVBoxLayout(central);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(0);
        column->addWidget(mdi, 1);
        column->addWidget(mPlaybackStrip, 0);
        setCentralWidget(central);
    }
    mToolBarAnalysis = new QToolBar(tr("Analysis"), this);
    mToolBarAnalysis->setObjectName(QStringLiteral("toolBarAnalysis"));

    initializeAnimationToolBar();
    initializeTerrainToolBar();
    initializeMeshEditingToolBar();
    initializeAnalysisLayerCombos();
}

void SWMMVis::applyEditSessionToActions(bool active)
{
    // Gated on the "Edit Existing" toggle: operations that mutate features
    // that already exist in the model. Adding new features is governed by
    // applyProjectOpenToActions and is available whenever a project is open.
    static const QStringList kEditOnlyActions = {
        QStringLiteral("actionMoveNode"),
        QStringLiteral("actionEditVertex"),
        QStringLiteral("actionDeleteSelected"),
    };
    for (const QString &name : kEditOnlyActions)
        if (auto *act = findChild<QAction *>(name))
            act->setEnabled(active);
}

void SWMMVis::applyProjectOpenToActions(bool open)
{
    // Add-feature actions are available whenever a project is open; they
    // do not require an edit session. actionGenerateMesh is intentionally
    // omitted — it produces a separate .2dm artifact and is reachable
    // even before a project is bound.
    static const QStringList kProjectOnlyActions = {
        QStringLiteral("actionSelectByLocation"),
        QStringLiteral("actionAddJunction"),
        QStringLiteral("actionAddVirtualJunction"),
        QStringLiteral("actionAddInletJunction"),
        QStringLiteral("actionAddOutfall"),
        QStringLiteral("actionAddStorage"),
        QStringLiteral("actionAddLidNode"),
        QStringLiteral("actionAddFlowDivider"),
        QStringLiteral("actionAddPipe"),
        QStringLiteral("actionAddPump"),
        QStringLiteral("actionAddOrifice"),
        QStringLiteral("actionAddWeir"),
        QStringLiteral("actionAddOutlet"),
        QStringLiteral("actionAddSubcatchment"),
        QStringLiteral("actionRainGauge"),
        QStringLiteral("actionAddText"),
        // Feature layers: every one writes into the project's own
        // .features.gpkg, derived from the model path.
        QStringLiteral("actionNewFeatureLayer"),
        QStringLiteral("actionFeatureDrawPoint"),
        QStringLiteral("actionFeatureDrawLine"),
        QStringLiteral("actionFeatureDrawPolygon"),
        QStringLiteral("actionFeatureAddPart"),
        QStringLiteral("actionFeatureAddHole"),
        QStringLiteral("actionFeatureEditVertex"),
        QStringLiteral("actionFeatureMove"),
    };
    for (const QString &name : kProjectOnlyActions)
        if (auto *act = findChild<QAction *>(name))
            act->setEnabled(open);
}

void SWMMVis::initializeTerrainToolBar()
{
    mTerrainToolbar = new TerrainToolbar(tr("Terrain"), this);
    addToolBar(Qt::TopToolBarArea, mTerrainToolbar);

    // Trace Profile Path over the active DEM — the raster peer of the mesh
    // toolbar's actionMeshProfile. Icon-only (the QAction text is left empty),
    // checkable, and its objectName matches SWMMVisProjectWindow::toolActionKeys()
    // so the canvas active-tool sync keeps it checked/unchecked in step.
    auto *actTerrainProfile =
        new QAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("TerrainProfile")), QString(),
                    mTerrainToolbar);
    actTerrainProfile->setObjectName(QStringLiteral("actionTerrainProfile"));
    actTerrainProfile->setCheckable(true);
    actTerrainProfile->setToolTip(
        tr("Draw a polyline over the active terrain raster to plot its ground "
           "elevation profile; without one, on a map on the Earth, Mapterhorn's online "
           "terrain can be plotted. Click to add vertices, double-click or Enter to "
           "finish, right-click to undo, Esc to cancel."));
    connect(actTerrainProfile, &QAction::toggled, this, [this, actTerrainProfile](bool checked) {
        auto *pw = activeProjectWindow();
        if (!pw) {
            actTerrainProfile->setChecked(false);
            return;
        }
        if (checked)
            pw->activateTerrainProfileTool();
        else
            pw->activateSelectTool();
    });
    // Iteration 4 — lives in the toolbar's captioned "Profile" group ahead
    // of the trailing spacer (a raw addAction would float it far right).
    mTerrainToolbar->addProfileAction(actTerrainProfile);
    connect(mTerrainToolbar->saveOnlineAction(), &QAction::triggered, this,
            &SWMMVis::onSaveOnlineTerrain);
    connect(mTerrainToolbar, &TerrainToolbar::onlineTerrainRequested, this,
            &SWMMVis::onUseOnlineTerrainAsDem);
}

void SWMMVis::openTerrainProfilePlotFor(const QVector<QPointF> &scenePolyline)
{
    auto *pw = activeProjectWindow();
    if (!pw)
        return;
    if (scenePolyline.size() < 2)
        return;

    GISRasterLayer *raster = mTerrainToolbar ? mTerrainToolbar->activeTerrain() : nullptr;
    // No terrain raster on a map on the Earth (owner 2026-12-21): Mapterhorn's heights, asked for
    // as the online terrain preference says; with Never, the message below.
    const openswmmvis::scene::TerrainDisplayModel *ground = pw->terrainDisplay();
    const PreferencesManager::OnlineTerrain use = PreferencesManager::instance()->onlineTerrain();
    const bool agreed = use == PreferencesManager::OnlineTerrain::Always ||
                        ground->heightSource() == openswmmvis::scene::HeightSource::Online;
    if (!raster && ground->onlineAvailable() && agreed)
        return openOnlineTerrainProfilePlotFor(pw, scenePolyline);
    if (!raster && ground->onlineAvailable() && use == PreferencesManager::OnlineTerrain::Ask) {
        auto *ask = new QMessageBox(
            QMessageBox::Question, tr("Terrain Profile"),
            tr("There is no terrain raster. Plot the ground from Mapterhorn, a free worldwide "
               "elevation service? The area around the line is requested from "
               "tiles.mapterhorn.com."),
            QMessageBox::Yes | QMessageBox::No, this);
        ask->setObjectName(QStringLiteral("onlineTerrainProfileQuestion"));
        ask->setAttribute(Qt::WA_DeleteOnClose);
        const QPointer<SWMMVisProjectWindow> project(pw);
        connect(ask, &QMessageBox::buttonClicked, this,
                [this, ask, project, scenePolyline](QAbstractButton *button) {
                    if (project && ask->standardButton(button) == QMessageBox::Yes)
                        openOnlineTerrainProfilePlotFor(project, scenePolyline);
                });
        ask->open();
        return;
    }
    if (!raster) {
        QMessageBox::information(
            this, tr("No terrain raster"),
            tr("Pick a DEM in the Terrain toolbar's \"Terrain\" selector before "
               "tracing a ground profile."));
        return;
    }

    const double vertFactor = mTerrainToolbar->verticalToModelFactor();
    auto *view =
        new RasterProfilePlotDialog(raster, vertFactor, scenePolyline, pw, mTerrainProfilesDock);
    view->setWindowTitle(tr("Terrain — %1").arg(raster->name()));

    // Keep the ground line in model vertical units when the user corrects the
    // DEM unit / conversion factor after the tab is already open. Guarded on
    // the toolbar still pointing at THIS tab's raster — the factor is a
    // property of that DEM, so once the user switches terrain it no longer
    // describes the profile this tab is showing. (The traced profile stays
    // bound to the raster it was traced against; trace again for the new one.)
    connect(mTerrainToolbar, &TerrainToolbar::verticalUnitChanged, view,
            [this, view, raster](const QString &) {
                if (!mTerrainToolbar || mTerrainToolbar->activeTerrain() != raster)
                    return;
                view->setVerticalFactor(mTerrainToolbar->verticalToModelFactor());
            });

    mTerrainProfilesDock->addView(view, tr("%1 — %2").arg(pw->windowTitle(), view->windowTitle()),
                                  pw);
}

void SWMMVis::openOnlineTerrainProfilePlotFor(SWMMVisProjectWindow *pw,
                                              const QVector<QPointF> &scenePolyline)
{
    // Around the line, at the export's default detail, held in GDAL's memory while the plot is
    // open: nothing beside the project, nothing on the map.
    using namespace openswmmvis::scene;
    double xMin = scenePolyline.first().x(), xMax = xMin;
    double yMin = -scenePolyline.first().y(), yMax = yMin;
    for (const QPointF &point : scenePolyline) {
        xMin = std::min(xMin, point.x());
        xMax = std::max(xMax, point.x());
        yMin = std::min(yMin, -point.y());
        yMax = std::max(yMax, -point.y());
    }
    const QString wkt = pw->canvas()->canvasSRS()->toWkt();
    const SpatialReferenceSystem srs(wkt, nullptr);
    const GeoFrame frame(&srs);
    const auto warn = [this](const QString &text) {
        auto *box = new QMessageBox(QMessageBox::Warning, tr("Terrain Profile"), text,
                                    QMessageBox::Ok, this);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->open();
    };
    // A margin beyond the ends, for the heights between pixels there.
    const MapExtent around = grownByMeters(MapExtent(xMin, yMin, xMax, yMax), 100.0, frame);
    const OnlineRasterPlan plan = planOnlineRaster(around, frame, 12);
    if (!plan.problem.isEmpty())
        return warn(plan.problem);
    const QString path = QStringLiteral("/vsimem/mapterhorn_profile_%1.tif")
                             .arg(QUuid::createUuid().toString(QUuid::Id128));
    auto *download = new OnlineTerrainRaster(pw); // goes with the project, without finished()
    statusBar()->showMessage(tr("Downloading the profile's terrain from Mapterhorn…"));
    connect(download, &OnlineTerrainRaster::finished, this,
            [this, pw, download, path, scenePolyline, warn](bool saved,
                                                            const QString &message) {
                download->deleteLater();
                statusBar()->clearMessage();
                if (!saved)
                    return warn(message);
                // Mapterhorn's heights are in meters.
                const double toModel =
                    UnitSystem::instance()->isSI() ? 1.0 : 1.0 / swmmunits::kFtToM;
                auto *view = new RasterProfilePlotDialog(path, toModel, scenePolyline, pw,
                                                         mTerrainProfilesDock);
                view->setWindowTitle(tr("Terrain — Mapterhorn"));
                connect(view, &QObject::destroyed, this,
                        [path] { VSIUnlink(path.toUtf8().constData()); });
                mTerrainProfilesDock->addView(
                    view, tr("%1 — %2").arg(pw->windowTitle(), view->windowTitle()), pw);
            });
    download->start(plan, wkt, 0.0, path);
}

/**
 * @brief Open the groundwater settings, tables or state window on a requested page.
 * @param[in] page Mesh2DGroundwaterDialog::Page value.
 * @param[in] edges Zero-based (cell, local edge) pairs of the active mesh; the Edge boundaries
 *   page opens on them (eligibility counts, Set for Eligible Edges…). Empty opens as before.
 * @details Missing project yields a null-engine editor. For a live target wires dirty-state
 * notification and guarded node/edge undo against engine/mesh revisions, invalidating context
 * on engine close/destruction or mesh revision change.
 */
void SWMMVis::openSurfaceQualityDialog(const QList<QPair<int, int>> &edges)
{
    auto *pw = activeProjectWindow();
    SWMM_Engine engine = (pw && pw->modelLayer()) ? pw->modelLayer()->engine() : nullptr;
    openswmmvis::ui::Mesh2DSurfaceQualityDialog dlg(engine, this, pw ? pw->unitSystem() : nullptr);
    if (pw && pw->modelLayer()) {
        connect(pw->modelLayer(), &SWMMModelLayer::engineAboutToClose, &dlg,
                &openswmmvis::ui::Mesh2DSurfaceQualityDialog::invalidateContext);
        connect(pw->modelLayer(), &QObject::destroyed, &dlg,
                &openswmmvis::ui::Mesh2DSurfaceQualityDialog::invalidateContext);
        connect(&dlg, &openswmmvis::ui::Mesh2DSurfaceQualityDialog::changesMayHaveBeenApplied, pw,
                [pw] { pw->setHasChanges(true); });
        // The edge table's Inflow Quality column follows a successful Apply.
        connect(&dlg, &openswmmvis::ui::Mesh2DSurfaceQualityDialog::applied, pw->modelLayer(),
                &SWMMModelLayer::markEdited);
    }
    if (!edges.isEmpty())
        dlg.setTargetEdges(edges);
    dlg.exec();
}

/**
 * @brief Open the frozen-ground editor ([FROZEN_GROUND] and [2D_FROZEN_GROUND] rows).
 * @details A missing project yields a read-only editor. For a live project the editor marks
 * the project changed before it writes, marks the model edited after a successful Apply, and
 * closes when the engine closes.
 */
void SWMMVis::openFrozenGroundDialog()
{
    auto *pw = activeProjectWindow();
    SWMM_Engine engine = (pw && pw->modelLayer()) ? pw->modelLayer()->engine() : nullptr;
    openswmmvis::ui::FrozenGroundDialog dlg(engine, this);
    if (pw && pw->modelLayer()) {
        connect(pw->modelLayer(), &SWMMModelLayer::engineAboutToClose, &dlg,
                &openswmmvis::ui::FrozenGroundDialog::invalidateContext);
        connect(pw->modelLayer(), &QObject::destroyed, &dlg,
                &openswmmvis::ui::FrozenGroundDialog::invalidateContext);
        connect(&dlg, &openswmmvis::ui::FrozenGroundDialog::changesMayHaveBeenApplied, pw,
                [pw] { pw->setHasChanges(true); });
        connect(&dlg, &openswmmvis::ui::FrozenGroundDialog::applied, pw->modelLayer(),
                &SWMMModelLayer::markEdited);
    }
    dlg.exec();
}

void SWMMVis::showGroundwaterPanel(int part)
{
    mGroundwaterPanel->show(); // binds the dock to the project before the part is filled
    mGroundwaterPanel->raise();
    constexpr int kPanelWidth = 404; // as drawn: three values side by side
    if (!mGroundwaterPanel->isFloating() && mGroundwaterPanel->width() < kPanelWidth)
        resizeDocks({mGroundwaterPanel}, {kPanelWidth}, Qt::Horizontal);
    mGroundwaterPanel->showPart(static_cast<openswmmvis::ui::GroundwaterPanel::Part>(part));
}

void SWMMVis::openGroundwaterDialog(int page, const QList<QPair<int, int>> &edges)
{
    auto *pw = activeProjectWindow();
    SWMM_Engine engine = (pw && pw->modelLayer()) ? pw->modelLayer()->engine() : nullptr;
    using Page = openswmmvis::ui::Mesh2DGroundwaterDialog::Page;
    openswmmvis::ui::Mesh2DGroundwaterDialog dlg(engine, this, static_cast<Page>(page),
                                                 pw ? pw->unitSystem() : nullptr);
    // V4: the State tab also lists the saved run's aquifer ledgers (active
    // 2D results file) and plots chosen terms on that run.
    const SWMM2DResultsLayer *results = pw ? pw->active2DResultsLayer() : nullptr;
    dlg.setSavedResultsFile(results && results->source() ? results->source()->sourcePath()
                                                         : QString());
    connect(&dlg, &openswmmvis::ui::Mesh2DGroundwaterDialog::plotLedgerRequested, this,
            [this](const QVector<openswmmvis::plot::ResultDescriptor> &terms) {
                openComparisonPlotFor2DResults(openswmmvis::plot::ObjectRef::forSystem(),
                                               terms);
            });
    if (pw) {
        if (pw->modelLayer()) {
            QPointer<SWMMModelLayer> owner = pw->modelLayer();
            QList<QPair<QPointer<SWMM2DMeshLayer>, quint64>> geometry;
            for (auto *layer : pw->canvas()->layers())
                if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer)) {
                    geometry.append({mesh, mesh->geomRevision()});
                    connect(mesh, &SWMM2DMeshLayer::meshEditsChanged, &dlg,
                            [mesh, &dlg, revision = mesh->geomRevision()] {
                                if (mesh->geomRevision() != revision)
                                    (&dlg)->invalidateContext();
                            });
                }
            dlg.setNodeUndoStack(
                pw->canvas()->undoStack(),
                [owner, engine, geometry] {
                    if (!owner || owner->engine() != engine)
                        return false;
                    for (const auto &item : geometry)
                        if (!item.first || item.first->geomRevision() != item.second)
                            return false;
                    return true;
                },
                [owner] {
                    if (owner)
                        owner->markEdited();
                });
            connect(pw->modelLayer(), &SWMMModelLayer::engineAboutToClose, &dlg,
                    &openswmmvis::ui::Mesh2DGroundwaterDialog::invalidateContext);
            connect(pw->modelLayer(), &QObject::destroyed, &dlg,
                    &openswmmvis::ui::Mesh2DGroundwaterDialog::invalidateContext);
        }
        connect(&dlg, &openswmmvis::ui::Mesh2DGroundwaterDialog::changesMayHaveBeenApplied, pw,
                [pw] { pw->setHasChanges(true); });
        // R7: source and node-bed edits move the map's groundwater markers.
        connect(&dlg, &openswmmvis::ui::Mesh2DGroundwaterDialog::changesMayHaveBeenApplied, pw,
                [pw] {
                    for (auto *layer : pw->canvas()->layers())
                        if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer))
                            mesh->refreshGroundwaterMarkers();
                });
    }
    if (pw)
        connect(&dlg, &openswmmvis::ui::Mesh2DGroundwaterDialog::showOnMapRequested, pw,
                [pw](const QList<int> &cells, const QStringList &nodes,
                     const QStringList &conduits) {
                    QSet<SWMMObjectRef> refs;
                    for (auto *layer : pw->canvas()->layers())
                        if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer);
                            mesh && mesh->isActiveMesh())
                            for (int cell : cells)
                                refs.insert(mesh::MeshObjectRef::cell(mesh->sourcePath(), cell));
                    for (const QString &node : nodes)
                        refs.insert({SWMMObjectRef::Node, node});
                    for (const QString &conduit : conduits)
                        refs.insert({SWMMObjectRef::Link, conduit});
                    pw->selectionManager()->select(refs);
                    pw->canvas()->zoomToSelection();
                });
    // Every view of the aquifer (the edge table's summary columns, map markers)
    // follows a successful Apply, as the node Properties route already does.
    if (pw && pw->modelLayer())
        connect(&dlg, &openswmmvis::ui::Mesh2DGroundwaterDialog::applied, pw->modelLayer(),
                &SWMMModelLayer::markEdited);
    dlg.setTargetEdges(edges);
    dlg.exec();
}

static void showSpatialAssignment(SWMMVisProjectWindow *pw, SWMM2DMeshLayer *mesh,
                                  const QString &target, const QList<int> &cells)
{
    if (!pw || !pw->modelLayer())
        return;
    if (!mesh || !pw->canvas()->layers().contains(mesh)) {
        QMessageBox::information(pw, SWMMVis::tr("Assign groundwater"),
                                 SWMMVis::tr("Choose an active 2D mesh in this project first."));
        return;
    }
    auto *store = GroundwaterRecipeStore::forOwner(pw);
    if (!store->loadError().isEmpty()) {
        QMessageBox::warning(pw, SWMMVis::tr("Assignment history"), store->loadError());
        return;
    }
    auto *dialog = new openswmmvis::ui::GroundwaterAssignDialog(
        pw->modelLayer(), mesh, pw->canvas(), pw->selectionManager(), pw->unitSystem(), pw);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    QObject::connect(dialog, &openswmmvis::ui::GroundwaterAssignDialog::applied, pw,
            [pw] { pw->setHasChanges(true); });
    QObject::connect(dialog->assignmentEvents(), &openswmmvis::ui::GroundwaterAssignmentEvents::changed,
            pw, [pw, store](const QJsonObject &recipe, bool) {
                pw->setHasChanges(true);
                QString error;
                if (!store->append(recipe, &error))
                    QMessageBox::warning(pw, SWMMVis::tr("Assignment history"), error);
            });
    if (!target.isEmpty())
        dialog->selectTarget(target);
    if (!cells.isEmpty())
        dialog->setInitialCells(cells);
    dialog->show();
}

// Slice §V.VB — Mesh Editing toolbar peer of TerrainToolbar.  Docked in
// the top toolbar area; the compact-toolbar controller re-homes it onto
// its own tab-scoped row (setOwnRow) during finalize(), which also keeps
// it from cramming the ribbon groups horizontally.
void SWMMVis::initializeMeshEditingToolBar()
{
    mMeshEditingToolbar = new MeshEditingToolbar(tr("Mesh Editing"), this);
    addToolBar(Qt::TopToolBarArea, mMeshEditingToolbar);

    // Iteration 3: mirror the mesh hover-Z into the status-bar readout
    // so the elevation is visible whatever ribbon tab is current.
    connect(mMeshEditingToolbar, &MeshEditingToolbar::hoverElevationChanged, this,
            &SWMMVis::onMeshHoverElevation);

    connect(mMeshEditingToolbar, &MeshEditingToolbar::editVertexToggled, this, [this](bool on) {
        auto *pw = activeProjectWindow();
        if (!pw)
            return;
        if (on)
            pw->activateMeshSelectVertexTool();
        else
            pw->activateSelectTool();
    });
    connect(mMeshEditingToolbar, &MeshEditingToolbar::editEdgeToggled, this, [this](bool on) {
        auto *pw = activeProjectWindow();
        if (!pw)
            return;
        if (on)
            pw->activateMeshSelectEdgeTool();
        else
            pw->activateSelectTool();
    });

    // Node ids + [COORDINATES] for the Auto-couple action. Raw map units —
    // the same CRS the mesh vertices carry, so coincidence needs no
    // conversion. Nodes without coordinates are skipped.
    mMeshEditingToolbar->setNodeLocator([this]() -> QVector<QPair<QString, QPointF>> {
        auto *pw = activeProjectWindow();
        if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine())
            return {};
        SWMM_Engine e = pw->modelLayer()->engine();
        QVector<QPair<QString, QPointF>> out;
        const int nNodes = swmm_node_count(e);
        out.reserve(nNodes);
        for (int i = 0; i < nNodes; ++i) {
            const char *id = swmm_node_id(e, i);
            if (!id || id[0] == '\0')
                continue;
            double x = 0.0, y = 0.0;
            if (swmm_spatial_get_node_coord(e, i, &x, &y) != 0)
                continue;
            out.append({QString::fromUtf8(id), QPointF(x, y)});
        }
        return out;
    });
    mMeshEditingToolbar->setSurfaceOwnershipReview([this] {
        auto *pw = activeProjectWindow();
        auto *mesh = mMeshEditingToolbar ? mMeshEditingToolbar->activeMesh() : nullptr;
        if (!pw || !pw->modelLayer() || !mesh || !pw->canvas()->layers().contains(mesh))
            return;
        auto *dialog = new openswmmvis::ui::SurfaceOwnershipDialog(
            pw->modelLayer(), mesh, pw->canvas(), pw->selectionManager(), pw);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog, &openswmmvis::ui::SurfaceOwnershipDialog::applied, pw,
                [pw] { pw->setHasChanges(true); });
        connect(dialog, &openswmmvis::ui::SurfaceOwnershipDialog::sourceEditorRequested, pw,
                [pw](const QString &id) {
                    pw->selectionManager()->select({{SWMMObjectRef::Subcatchment, id}},
                                                   SelectionManager::Replace);
                });
        connect(dialog, &openswmmvis::ui::SurfaceOwnershipDialog::groundwaterEditorRequested, pw,
                [this, dialog] {
                    dialog->close();
                    if (auto *action = findChild<QAction *>("actionAssignGroundwater"))
                        action->trigger();
                });
        dialog->show();
    });
    // Remap's 2D-aquifer preview inputs — only when [2D_OPTIONS] GROUNDWATER
    // is YES, or AUTO with [2D_AQUIFER] rows (the engine's own rule).
    mMeshEditingToolbar->setGwPreviewSource([this]() -> std::optional<mesh::GwPreviewInput> {
        auto *pw = activeProjectWindow();
        if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine())
            return std::nullopt;
        SWMM_Engine e = pw->modelLayer()->engine();
        char gw[32] = {};
        const QString mode = swmm_options_get_ext(e, "GROUNDWATER", gw, sizeof(gw)) == 0
                                 ? QString::fromUtf8(gw).trimmed().toUpper()
                                 : QStringLiteral("AUTO");
        char configured[16] = {};
        swmm_gw2d_option_get(e, "CONFIGURED", configured, sizeof configured);
        if (mode == QLatin1String("NO") ||
            (mode != QLatin1String("YES") && QString::fromUtf8(configured) != QLatin1String("YES")))
            return std::nullopt;

        mesh::GwPreviewInput in;
        const int nNodes = swmm_node_count(e);
        for (int i = 0; i < nNodes; ++i) {
            const char *id = swmm_node_id(e, i);
            double x = 0.0, y = 0.0;
            if (!id || swmm_spatial_get_node_coord(e, i, &x, &y) != 0)
                continue;
            in.nodes.append({QString::fromUtf8(id), QPointF(x, y)});
        }
        char seep[32] = {};
        const bool seepOn = !(swmm_gw2d_option_get(e, "LINK_SEEPAGE", seep, sizeof(seep)) == 0 &&
                              QString::fromUtf8(seep).trimmed().toUpper() == QLatin1String("NONE"));
        for (int j = 0; seepOn && j < swmm_link_count(e); ++j) {
            int type = -1, n1 = -1, n2 = -1;
            double rate = 0.0;
            if (swmm_link_get_type(e, j, &type) != 0 || type != SWMM_LINK_CONDUIT)
                continue;
            if (swmm_link_get_seep_rate(e, j, &rate) != 0 || rate <= 0.0)
                continue;
            swmm_link_get_from_node(e, j, &n1);
            swmm_link_get_to_node(e, j, &n2);
            double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            if (swmm_spatial_get_node_coord(e, n1, &x1, &y1) != 0 ||
                swmm_spatial_get_node_coord(e, n2, &x2, &y2) != 0)
                continue;
            mesh::GwPreviewInput::Conduit cd;
            cd.id = QString::fromUtf8(swmm_link_id(e, j));
            cd.path.append(QPointF(x1, y1));
            int nvx = 0;
            if (swmm_spatial_get_link_vertex_count(e, j, &nvx) == 0 && nvx > 0) {
                std::vector<double> vx(nvx), vy(nvx);
                if (swmm_spatial_get_link_vertices(e, j, vx.data(), vy.data(), nvx) == 0)
                    for (int k = 0; k < nvx; ++k)
                        cd.path.append(QPointF(vx[k], vy[k]));
            }
            cd.path.append(QPointF(x2, y2));
            in.seepingConduits.append(cd);
        }
        for (int s = 0; s < swmm_subcatch_count(e); ++s) {
            mesh::GwPreviewInput::Subcatch sc;
            sc.id = QString::fromUtf8(swmm_subcatch_id(e, s));
            int aq = -1;
            sc.lumpedGw = swmm_subcatch_get_aquifer(e, s, &aq) == 0 && aq >= 0;
            int np = 0;
            if (!sc.lumpedGw && swmm_spatial_get_subcatch_polygon_count(e, s, &np) == 0 && np > 0) {
                std::vector<double> px(np), py(np);
                if (swmm_spatial_get_subcatch_polygon(e, s, px.data(), py.data(), np) == 0)
                    for (int k = 0; k < np; ++k)
                        sc.polygon.append(QPointF(px[k], py[k]));
            }
            in.subcatchments.append(sc);
        }
        return in;
    });
    // ── Select 2D Cells and the mesh profile tool ───────────────────────────
    // The cell tool sits in the toolbar's Select group beside Edges and
    // Vertices; it stays OUT of their exclusive group so it toggles freely.
    // objectNames match SWMMVisProjectWindow::toolActionKeys() so the
    // active-tool checked-state sync keeps them in step.
    QAction *actPick2DCells = mMeshEditingToolbar->pickCellsAction();
    connect(actPick2DCells, &QAction::toggled, this, [this, actPick2DCells](bool checked) {
        auto *pw = activeProjectWindow();
        if (!pw) {
            actPick2DCells->setChecked(false);
            return;
        }
        if (checked)
            pw->activatePick2DCellsTool();
        else
            pw->activateSelectTool();
    });
    // Labeled face in the Profile group (plan: labels whenever feasible).
    // Same glyph as the Analysis tab's "2D Profile" (themed, unlike a raw
    // QIcon from the resource path).
    auto *actMeshProfile =
        new QAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Profile2D")),
                    tr("Mesh Pro&file"), mMeshEditingToolbar);
    actMeshProfile->setObjectName(QStringLiteral("actionMeshProfile"));
    actMeshProfile->setCheckable(true);
    actMeshProfile->setToolTip(
        tr("Draw a polyline across the 2D mesh to plot a bed/terrain elevation "
           "profile. For water depth + envelope, use the Analysis toolbar's Plot "
           "Profile. Click to add vertices, double-click or Enter to finish, "
           "right-click to undo, Esc to cancel."));
    connect(actMeshProfile, &QAction::toggled, this, [this, actMeshProfile](bool checked) {
        auto *pw = activeProjectWindow();
        if (!pw) {
            actMeshProfile->setChecked(false);
            return;
        }
        if (checked)
            pw->activateMeshProfileTool();
        else
            pw->activateSelectTool();
    });
    // Iteration 4 — the profile plotter stands in its own "Profile" group,
    // apart from the contextually-resizing cell-selection cluster.
    mMeshEditingToolbar->addProfileAction(actMeshProfile);

    // ── Cell Data ────────────────────────────────────────────────────────
    // Bulk per-cell parameter assignment from GIS sources; complements the
    // toolbar's cell editor, which prescribes one value to a hand-picked
    // selection. Created here (before registerActions) so the catalog sweep
    // adopts them and themes their icons.
    /**
     * @brief Open a modal bulk mesh-attribute assignment dialog. Argument `src`: Raster or Vector
     * source kind. Returns: no value; resolves active mesh or first project mesh, prompts if
     * none,
     * passes canvas/selection/depth units. Project/mesh are borrowed and must survive the modal
     * operation.
     */
    auto openAssignDialog = [this](openswmmvis::ui::MeshAttributeAssignDialog::Source src) {
        auto *pw = activeProjectWindow();
        if (!pw)
            return;
        SWMM2DMeshLayer *mesh = mMeshEditingToolbar ? mMeshEditingToolbar->activeMesh() : nullptr;
        if (!mesh && pw->canvas()) {
            for (OpenSWMMVisLayer *l : pw->canvas()->layers())
                if (auto *ml = qobject_cast<SWMM2DMeshLayer *>(l)) {
                    mesh = ml;
                    break;
                }
        }
        if (!mesh) {
            QMessageBox::information(this, tr("Assign 2D Cell Data"),
                                     tr("This project has no 2D mesh layer to assign to."));
            return;
        }
        openswmmvis::ui::MeshAttributeAssignDialog dlg(
            mesh, pw->canvas(), pw->selectionManager(), src,
            pw->unitSystem() ? pw->unitSystem()->depthLabel() : QStringLiteral("m"), this);
        dlg.exec();
    };

    auto *actAssignRaster = new QAction(tr("From Raster…"), this);
    actAssignRaster->setObjectName(QStringLiteral("actionMeshAssignFromRaster"));
    actAssignRaster->setToolTip(tr("Assign a 2D cell parameter by sampling a raster at each cell "
                                   "centroid."));
    connect(actAssignRaster, &QAction::triggered, this, [openAssignDialog]() {
        openAssignDialog(openswmmvis::ui::MeshAttributeAssignDialog::Source::Raster);
    });

    auto *actAssignVector = new QAction(tr("From Shapefile…"), this);
    actAssignVector->setObjectName(QStringLiteral("actionMeshAssignFromVector"));
    actAssignVector->setToolTip(
        tr("Assign a 2D cell parameter from a polygon layer's attribute field, "
           "matched by the cell centroid."));
    connect(actAssignVector, &QAction::triggered, this, [openAssignDialog]() {
        openAssignDialog(openswmmvis::ui::MeshAttributeAssignDialog::Source::Vector);
    });
    mMeshEditingToolbar->addCellDataActions({actAssignRaster, actAssignVector});

    // GUI plan §3.5(4) — the whole-row infiltration form for the cells picked
    // on the map. Placed in the Mesh 2D tab's Infiltration process group
    // (enabled while cells are selected) and mirrored into Model ▸ Mesh, so
    // the capability stays menu-reachable.
    auto *actAssignInfil = new QAction(tr("Assign Infiltration to Selection…"), this);
    actAssignInfil->setObjectName(QStringLiteral("actionMeshAssignInfilToSelection"));
    actAssignInfil->setToolTip(
        tr("Assign an infiltration method, its parameters and its destination "
           "to the selected 2D cells — or to the region tag they share — as "
           "one undo entry."));
    connect(actAssignInfil, &QAction::triggered, this, [this]() {
        auto *pw = activeProjectWindow();
        if (!pw)
            return;
        SWMM2DMeshLayer *mesh = mMeshEditingToolbar ? mMeshEditingToolbar->activeMesh() : nullptr;
        if (!mesh) {
            QMessageBox::information(this, tr("Assign Infiltration to Selection"),
                                     tr("Pick an active 2D mesh on the Mesh 2D tab first."));
            return;
        }
        openswmmvis::ui::InfilAssignToSelectionDialog::showFor(
            mesh, pw->canvas(), pw->selectionManager(),
            pw->unitSystem() ? pw->unitSystem()->depthLabel() : QStringLiteral("m"), this);
    });

    auto *roofDelivery = new QAction(tr("Deliver Roof Runoff to Cells…"), this);
    roofDelivery->setObjectName(QStringLiteral("actionRoofDelivery"));
    roofDelivery->setToolTip(tr("Send the runoff of the selected subcatchments straight onto the "
                                "2D mesh cells around each building."));
    connect(roofDelivery, &QAction::triggered, this, [this] {
        auto *pw = activeProjectWindow();
        if (!pw || !pw->selectionManager())
            return;
        QStringList names;
        for (const SWMMObjectRef &ref : pw->selectionManager()->selection())
            if (ref.objectType == SWMMObjectRef::Subcatchment)
                names << ref.name;
        names.sort();
        if (names.isEmpty())
            QMessageBox::information(this, tr("Deliver Roof Runoff to Cells"),
                                     tr("Select the roof subcatchments first."));
        else
            pw->showRoofDelivery(names);
    });

    auto *roofsFromBuildings = new QAction(tr("Create Roof Subcatchments from Buildings…"), this);
    roofsFromBuildings->setObjectName(QStringLiteral("actionRoofsFromBuildings"));
    roofsFromBuildings->setToolTip(tr("Make one subcatchment per building polygon, delivering its "
                                      "runoff to the 2D mesh cells around the building."));
    connect(roofsFromBuildings, &QAction::triggered, this, [this] {
        auto *pw = activeProjectWindow();
        if (pw && pw->modelLayer())
            openswmmvis::ui::RoofFootprintsDialog(pw->modelLayer(), pw->canvas(), this).exec();
    });

    auto *assignGroundwater = new QAction(tr("Assign Groundwater…"), this);
    assignGroundwater->setObjectName(QStringLiteral("actionAssignGroundwater"));
    assignGroundwater->setToolTip(
        tr("Preview and assign groundwater values using selected cells, feature layers or rasters. "
           "2D groundwater is experimental until it has been validated."));
    // Phase 3b: one spatial assignment dialog serves groundwater and mesh surface-quality rows.
    const auto openSpatialAssignment = [this](const QString &target) {
        showSpatialAssignment(activeProjectWindow(),
                              mMeshEditingToolbar ? mMeshEditingToolbar->activeMesh() : nullptr,
                              target, {});
    };
    connect(assignGroundwater, &QAction::triggered, this, [this, openSpatialAssignment] {
        // While the dock is open: for the cells selected on the map, or those of its zone.
        if (mGroundwaterPanel->toggleViewAction()->isChecked() && mGroundwaterPanel->mesh())
            showSpatialAssignment(activeProjectWindow(), mGroundwaterPanel->mesh(),
                                  QStringLiteral("KS"), mGroundwaterPanel->workingCells());
        else
            openSpatialAssignment({});
    });
    if (ui->menuModel)
        ui->menuModel->addAction(assignGroundwater);
    auto *assignSurfaceQuality = new QAction(tr("Assign Surface Quality…"), this);
    assignSurfaceQuality->setObjectName(QStringLiteral("actionAssignSurfaceQuality"));
    assignSurfaceQuality->setToolTip(
        tr("Preview and assign land-use coverages, initial buildup, curb length or initial "
           "concentrations to mesh cells from the selection, feature layers or rasters."));
    connect(assignSurfaceQuality, &QAction::triggered, this,
            [openSpatialAssignment] { openSpatialAssignment(QStringLiteral("SQ_COVERAGE")); });
    if (ui->menuModel)
        ui->menuModel->addAction(assignSurfaceQuality);

    auto *assignSnow = new QAction(tr("Assign snow…"), this);
    assignSnow->setObjectName("actionMeshSnow");
    assignSnow->setToolTip(
        tr("Assign shared snowpacks to mesh cells, region tags or the whole mesh."));
    connect(assignSnow, &QAction::triggered, this, [this] {
        auto *pw = activeProjectWindow();
        auto *mesh = mMeshEditingToolbar ? mMeshEditingToolbar->activeMesh() : nullptr;
        if (!pw || !pw->modelLayer())
            return;
        if (!mesh || !pw->canvas()->layers().contains(mesh)) {
            mesh = nullptr;
            for (auto *layer : pw->canvas()->layers())
                if (auto *candidate = qobject_cast<SWMM2DMeshLayer *>(layer)) {
                    if (mesh) {
                        QMessageBox::information(pw, tr("Mesh snow"),
                                                 tr("Select the mesh layer to assign snow."));
                        return;
                    }
                    mesh = candidate;
                }
        }
        if (!mesh) {
            QMessageBox::information(pw, tr("Mesh snow"),
                                     tr("Add a mesh to the project before assigning snow."));
            return;
        }
        openswmmvis::ui::MeshSnowDialog dialog(pw->modelLayer(), mesh, pw->canvas(),
                                               pw->selectionManager(), pw);
        dialog.exec();
    });
    if (ui->menuModel)
        ui->menuModel->addAction(assignSnow);

    // ── Groundwater (2D) ─────────────────────────────────────────────────
    // G1 (2026-09-07): the two-zone kernel is in the engine, so this editor
    // is live — [2D_AQUIFER_OPTIONS], the per-scope [2D_AQUIFER] rows, the
    // [2D_AQUIFER_NODE] beds, and a read-only state/diagnostics page.
    using GroundwaterPart = openswmmvis::ui::GroundwaterPanel::Part;
    using GroundwaterFeatures = openswmmvis::ui::GroundwaterFeaturesPage;

    auto *actGWParams = new QAction(tr("Groundwater Panel"), this);
    actGWParams->setObjectName(QStringLiteral("actionMesh2DGWParams"));
    actGWParams->setCheckable(true); // checked while the dock is open
    actGWParams->setToolTip(tr("Aquifer zones on the map: soil, thickness and water table. "
                               "2D groundwater is experimental until it has been validated."));
    connect(actGWParams, &QAction::triggered, this, [this, actGWParams] {
        if (!mGroundwaterPanel->visibleRegion().isEmpty() &&
            mGroundwaterPanel->part() == GroundwaterPart::Zones)
            mGroundwaterPanel->close();
        else
            showGroundwaterPanel(int(GroundwaterPart::Zones));
        actGWParams->setChecked(mGroundwaterPanel->toggleViewAction()->isChecked());
    });

    auto *actGWSettings = new QAction(tr("Groundwater Model Settings…"), this);
    actGWSettings->setObjectName(QStringLiteral("actionMesh2DGWSettings"));
    actGWSettings->setToolTip(tr("Groundwater settings that are the same for every cell. "
                                 "2D groundwater is experimental until it has been validated."));
    connect(actGWSettings, &QAction::triggered, this, [this] {
        openGroundwaterDialog(int(openswmmvis::ui::Mesh2DGroundwaterDialog::Page::Options));
    });

    auto *actGWInit = new QAction(tr("State && Diagnostics…"), this);
    actGWInit->setObjectName(QStringLiteral("actionMesh2DGWInitCond"));
    actGWInit->setToolTip(tr("Live two-zone groundwater state: water table, water balance, "
                             "resolved closures and the LTS tier histogram."));
    connect(actGWInit, &QAction::triggered, this, [this] {
        openGroundwaterDialog(int(openswmmvis::ui::Mesh2DGroundwaterDialog::Page::State));
    });

    // ── Surface Quality (2D) ─────────────────────────────────────────────
    // S7 GUI half (2026-10-30): [2D_COVERAGES], [2D_LOADINGS], [2D_CURB_LENGTH]
    // and [2D_INITIAL_QUALITY] rows on the mesh surface.
    auto *actSurfaceQuality = new QAction(tr("Surface Quality…"), this);
    actSurfaceQuality->setObjectName(QStringLiteral("actionMesh2DSurfaceQuality"));
    actSurfaceQuality->setToolTip(tr("Mesh surface quality: land-use coverages, initial buildup, "
                                     "curb length and initial concentrations."));
    connect(actSurfaceQuality, &QAction::triggered, this, [this] {
        // Opened on the boundary inflow of the edges selected on the map, when there are any.
        openSurfaceQualityDialog(mMeshEditingToolbar ? mMeshEditingToolbar->selectedEdges()
                                                     : QList<QPair<int, int>>{});
    });

    // Groundwater pages for edge boundaries and node beds: the same editor,
    // opened on the page the selection is about.
    auto *actGWEdges = new QAction(tr("Aquifer Edge Boundaries…"), this);
    actGWEdges->setObjectName(QStringLiteral("actionMesh2DGWEdgeBoundaries"));
    actGWEdges->setToolTip(tr("Aquifer head / flow boundaries and their chemistry or heat terms "
                              "on mesh edges."));
    connect(actGWEdges, &QAction::triggered, this, [this]() {
        // Opened on the edges selected on the map, when there are any.
        showGroundwaterPanel(int(GroundwaterPart::Features));
        mGroundwaterPanel->features()->focusEdges(
            mMeshEditingToolbar ? mMeshEditingToolbar->selectedEdges() : QList<QPair<int, int>>{});
    });
    auto *actGWNodeBeds = new QAction(tr("Aquifer Node Beds…"), this);
    actGWNodeBeds->setObjectName(QStringLiteral("actionMesh2DGWNodeBeds"));
    actGWNodeBeds->setToolTip(tr("Node-to-aquifer exchange beds."));
    connect(actGWNodeBeds, &QAction::triggered, this, [this] {
        showGroundwaterPanel(int(GroundwaterPart::Features));
        mGroundwaterPanel->features()->setKind(GroundwaterFeatures::NodeBeds);
    });

    // Heat properties sampled from rasters onto 2D cells, nodes or conduits —
    // the dialog the Heat Configuration editor also opens.
    auto *actHeatRaster = new QAction(tr("Heat Properties from Raster…"), this);
    actHeatRaster->setObjectName(QStringLiteral("actionMeshHeatFromRaster"));
    actHeatRaster->setToolTip(tr("Assign heat properties to 2D cells, nodes or conduits by "
                                 "sampling a raster."));
    connect(actHeatRaster, &QAction::triggered, this, [this] {
        auto *pw = activeProjectWindow();
        if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine())
            return;
        OpenSWMMVis::HeatRasterAssignDialog assignment(pw->modelLayer(), pw->canvas(), this);
        assignment.exec();
    });

    // Process groups on the Mesh 2D tab (process-aware editing plan §4.2):
    // the picker shows one process's configurators at a time.
    using Process = MeshEditingToolbar::Process;
    mMeshEditingToolbar->addProcessActions(
        Process::Infiltration, {actAssignInfil, mMeshEditingToolbar->reviewOwnershipAction()});
    mMeshEditingToolbar->setCommandNeeds(actAssignInfil, MeshEditingToolbar::Needs::Cells);
    // The panel's own button first and large; edge boundaries and node beds are parts of it.
    mMeshEditingToolbar->addProcessActions(Process::Groundwater, {actGWParams});
    mMeshEditingToolbar->addProcessActions(Process::Groundwater,
                                           {assignGroundwater, actGWSettings, actGWInit});
    mMeshEditingToolbar->addProcessActions(Process::SurfaceQuality,
                                           {actSurfaceQuality, assignSurfaceQuality});
    mMeshEditingToolbar->addProcessActions(Process::Snow, {assignSnow});
    mMeshEditingToolbar->addProcessActions(Process::Heat, {actHeatRaster});

    // Process locks (plan §5, Phase 4): a process switched off is read-only.
    // Commands that only write its records are disabled with the reason; its
    // editors (Aquifer…, Edge Boundaries…, Node Beds…, Surface Quality…) open
    // read-only, and State && Diagnostics… stays an inspector. Snow and heat
    // are set up first and switched on afterwards, so they never lock.
    mMeshEditingToolbar->setCommandProcess(assignGroundwater, Process::Groundwater);
    mMeshEditingToolbar->setCommandProcess(assignSurfaceQuality, Process::SurfaceQuality);
    const auto processLock = [this](Process process) -> QString {
        auto *pw = activeProjectWindow();
        SWMM_Engine engine = pw && pw->modelLayer() ? pw->modelLayer()->engine() : nullptr;
        using openswmmvis::ui::LockableProcess;
        switch (process) {
        case Process::Groundwater:
            return openswmmvis::ui::processLockReason(engine, LockableProcess::Groundwater2D);
        case Process::SurfaceQuality:
            return openswmmvis::ui::processLockReason(engine, LockableProcess::SurfaceQuality);
        case Process::Snow:
        case Process::Heat:
        case Process::SurfaceFlow:
        case Process::Infiltration:
            break;
        }
        return {};
    };
    mMeshEditingToolbar->setProcessLockProvider(processLock);
    // Picker status: short, so the closed picker never cuts it off; the
    // tooltip (the lock reason) says where to switch the process on.
    mMeshEditingToolbar->setProcessStatusProvider([this, processLock](Process process) -> QString {
        if (!processLock(process).isEmpty())
            return tr("off");
        auto *pw = activeProjectWindow();
        SWMMModelLayer *model = pw ? pw->modelLayer() : nullptr;
        if (!model || !model->engine())
            return {};
        if (process == Process::SurfaceQuality &&
            model->dataObjectCount(SWMMModelLayer::DataPollutants) == 0)
            return tr("no pollutants");
        const auto isOn = [model](const char *key, const char *fallback) {
            return SimulationOptionsDialog::parseEngineBool(model->getOption(
                       QByteArray(key), QString::fromLatin1(fallback))) == Qt::Checked;
        };
        if ((process == Process::Snow && isOn("IGNORE_SNOWMELT", "NO")) ||
            (process == Process::Heat && !isOn("HEAT_TRANSPORT", "NO")))
            return tr("off");
        return {};
    });

    // "Edit in Table" — the bulk editing route that replaced the ribbon's
    // inline value editors.
    connect(mMeshEditingToolbar, &MeshEditingToolbar::editInTableRequested, this,
            [this](SWMM2DMeshLayer *mesh, int meshKind) {
                onTabularView();
                if (mAttributeTablePanel)
                    mAttributeTablePanel->showMeshTable(mesh, meshKind);
            });
}

void SWMMVis::initializeAnalysisLayerCombos()
{
    // Two selectors on the Analysis toolbar: the active 1D results layer and
    // the active 2D results layer. Choosing one makes it the target of every
    // analysis / visualization tool (Comparison plot, Profile, Tabular, color-
    // by-result, animation, 2D cell picking). "— none —" returns to model
    // editing. This replaces the old "first results layer found" guess.
    //
    // The combos lead the toolbar so the run selection reads
    // left-to-right ahead of the analysis tools that act on it —
    // iteration 2 (R3): they live in the leading "Results Layers" ribbon
    // group; the Report/Plots/Network groups are appended by
    // initializeCompactToolbar() once every action exists.
    mGroupResultsLayers = new openswmmvis::ui::RibbonGroup(tr("Results Layers"), this);

    // Iteration 4: the 1D and 2D selector rows stack vertically inside one
    // wrapper widget so each combo gets the full group width instead of
    // sharing one row — long run names stay readable. Interface
    // modernization V3: two 34 px rows, the labels hint-colored in a 74 px
    // column (design spec, inline editors).
    auto *stack = new QWidget(this);
    auto *grid = new QGridLayout(stack);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(4);
    grid->setRowMinimumHeight(0, openswmmvis::ui::kRibbonStackRowHeight);
    grid->setRowMinimumHeight(1, openswmmvis::ui::kRibbonStackRowHeight);

    mLabelActiveResults1D = new QLabel(tr("1D results"), stack);
    mLabelActiveResults1D->setForegroundRole(QPalette::Mid); // hint token
    mLabelActiveResults1D->setMinimumWidth(74);
    mComboActiveResults1D = new QComboBox(stack);
    mComboActiveResults1D->setMinimumWidth(260);
    mComboActiveResults1D->setToolTip(
        tr("Active 1D results layer for analysis (plots, tables, color-by-result, "
           "animation). Pick a run to analyze its elements; choose \"— none —\" to "
           "return to model editing."));
    grid->addWidget(mLabelActiveResults1D, 0, 0);
    grid->addWidget(mComboActiveResults1D, 0, 1);

    mLabelActiveResults2D = new QLabel(tr("2D results"), stack);
    mLabelActiveResults2D->setForegroundRole(QPalette::Mid); // hint token
    mLabelActiveResults2D->setMinimumWidth(74);
    mComboActiveResults2D = new QComboBox(stack);
    mComboActiveResults2D->setMinimumWidth(260);
    mComboActiveResults2D->setToolTip(
        tr("Active 2D results layer for analysis (mesh-cell depth / velocity plots, "
           "mesh profiles, animation). Pick a run, or \"— none —\" to return to "
           "mesh editing."));
    grid->addWidget(mLabelActiveResults2D, 1, 0);
    grid->addWidget(mComboActiveResults2D, 1, 1);

    stack->setMinimumWidth(stack->sizeHint().width());
    mGroupResultsLayers->addWidget(stack);

    // (Iteration 3: the live-render toggle moved to the Results tab's
    // Display group — see initializeAnimationToolBar — where the other
    // during-run display controls live.)
    mToolBarAnalysis->addWidget(mGroupResultsLayers);

    // User picks → set the active layer on the current project window. The
    // stored item data is the layer pointer (quintptr) or 0 for "— none —".
    connect(mComboActiveResults1D, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
        auto *pw = activeProjectWindow();
        if (!pw)
            return;
        auto *layer = reinterpret_cast<SWMMResultsLayer *>(
            mComboActiveResults1D->itemData(idx).value<quintptr>());
        pw->setActiveResultsLayer(layer);
    });
    connect(mComboActiveResults2D, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
        auto *pw = activeProjectWindow();
        if (!pw)
            return;
        auto *layer = reinterpret_cast<SWMM2DResultsLayer *>(
            mComboActiveResults2D->itemData(idx).value<quintptr>());
        pw->setActive2DResultsLayer(layer);
    });

    refreshActiveResultsCombos();
}

void SWMMVis::bindTimeOverlay(MapCanvas *canvas)
{
    if (!mCheckBoxAnimationTime)
        return;
    if (mActiveTimeOverlay)
        disconnect(mActiveTimeOverlay->style(), nullptr, mCheckBoxAnimationTime, nullptr);
    mActiveTimeOverlay = openswmmvis::ui::TimeOverlay::forCanvas(canvas);
    QSignalBlocker block(mCheckBoxAnimationTime);
    if (!mActiveTimeOverlay) {
        mCheckBoxAnimationTime->setChecked(false);
        return;
    }
    auto *style = mActiveTimeOverlay->style();
    mCheckBoxAnimationTime->setChecked(style->isShown());
    // The box's Hide and a project restore change the same flag.
    connect(style, &OpenSWMM::Render::TimeOverlayStyle::shownChanged, mCheckBoxAnimationTime,
            [this](bool on) {
                QSignalBlocker b(mCheckBoxAnimationTime);
                mCheckBoxAnimationTime->setChecked(on);
            });
    if (mAnimationController)
        mActiveTimeOverlay->setDateTime(mAnimationController->currentDateTime());
}

void SWMMVis::refreshActiveResultsCombos()
{
    if (!mComboActiveResults1D || !mComboActiveResults2D)
        return;

    auto *pw = activeProjectWindow();

    // Repopulate without firing the `activated`-driven setters (we use
    // currentIndexChanged-free `activated`, but block anyway for safety).
    QSignalBlocker b1(mComboActiveResults1D);
    QSignalBlocker b2(mComboActiveResults2D);

    mComboActiveResults1D->clear();
    mComboActiveResults2D->clear();
    mComboActiveResults1D->addItem(tr("— none —"), QVariant::fromValue<quintptr>(0));
    mComboActiveResults2D->addItem(tr("— none —"), QVariant::fromValue<quintptr>(0));

    if (!pw) {
        mComboActiveResults1D->setEnabled(false);
        mComboActiveResults2D->setEnabled(false);
        return;
    }

    // 1D: registry is the single source of truth for loaded .out layers.
    int sel1D = 0;
    if (auto *reg = pw->statsRegistry()) {
        const auto ids = reg->identities();
        for (const openswmmvis::OutputIdentity &id : ids) {
            if (!id.layer)
                continue;
            mComboActiveResults1D->addItem(
                id.shortLabel, QVariant::fromValue<quintptr>(reinterpret_cast<quintptr>(id.layer)));
            mComboActiveResults1D->setItemData(mComboActiveResults1D->count() - 1, id.tooltipPath,
                                               Qt::ToolTipRole);
            if (id.layer == pw->activeResultsLayer())
                sel1D = mComboActiveResults1D->count() - 1;
        }
    }
    mComboActiveResults1D->setCurrentIndex(sel1D);
    mComboActiveResults1D->setEnabled(mComboActiveResults1D->count() > 1);

    // 2D: the registry only tracks 1D layers, so enumerate the canvas for
    // SWMM2DResultsLayer instances directly.
    int sel2D = 0;
    if (auto *canvas = pw->canvas()) {
        for (OpenSWMMVisLayer *l : canvas->layers()) {
            auto *r2d = qobject_cast<SWMM2DResultsLayer *>(l);
            if (!r2d)
                continue;
            mComboActiveResults2D->addItem(
                r2d->name(), QVariant::fromValue<quintptr>(reinterpret_cast<quintptr>(r2d)));
            if (r2d == pw->active2DResultsLayer())
                sel2D = mComboActiveResults2D->count() - 1;
        }
    }
    mComboActiveResults2D->setCurrentIndex(sel2D);
    mComboActiveResults2D->setEnabled(mComboActiveResults2D->count() > 1);
}

void SWMMVis::initializeAnimationToolBar()
{
    mAnimationController = new AnimationController(this);

    // The playback strip (workplans/MAP_TOOL_WHEEL_AND_PLAYBACK_STRIP_2026-12-02.md), left to
    // right: Skip Back · Play/Pause · Stop · Skip Forward · Cycle | timeline | animation time |
    // Window | Speed | Show Legend · Show date/time · Live rendering · Set Style. Every option of
    // the former Animation tab; Pause keeps its menu entry, Play shows the pause symbol while
    // playing.
    using openswmmvis::ui::IconFactory;
    mPlaybackStrip->addButton(ui->actionSkipBack);
    // One transport button: Play, and Pause while frames advance, by timed playback or by
    // following a live run (Pause keeps its menu entry and shortcut).
    mPlaybackStrip->addTransportButton(
        ui->actionPlay, IconFactory::icon(QStringLiteral("Pause")), tr("Pause"), [this]() {
            if (mAnimationController->isPlaying() || mAnimationController->isFollowingLive())
                ui->actionPause->trigger();
            else
                ui->actionPlay->trigger();
        });
    mPlaybackStrip->addButton(ui->actionStop);
    mPlaybackStrip->addButton(ui->actionSkipForward);

    // Cycle toggle. Checked (the default) wraps playback to the start of the
    // range on reaching the end; unchecked restores the legacy pause-at-end
    // behavior.
    mCheckBoxAnimationCycle =
        mPlaybackStrip->addToggle(QStringLiteral("animationCycle"), tr("Cycle"),
                                  IconFactory::icon(QStringLiteral("PlaybackCycle")));
    mCheckBoxAnimationCycle->setChecked(true);
    mCheckBoxAnimationCycle->setToolTip(
        tr("Cycle\nRestart the animation from the beginning when it reaches the end."));
    mCheckBoxAnimationCycle->setStatusTip(tr("Cycle animation playback (restart at the end)"));
    mAnimationController->setLooping(mCheckBoxAnimationCycle->isChecked());
    connect(mCheckBoxAnimationCycle, &QCheckBox::toggled, this,
            [this](bool checked) { mAnimationController->setLooping(checked); });

    // Issue 1 — single-thumb scrubber. The thumb is the current time (cursor);
    // the look-back window is a non-interactive band painted ending at the
    // cursor, its width driven solely by the "Window:" spin box below. Dragging
    // the thumb moves only the cursor (no second handle), so there is no
    // two-handle feedback round-trip — the source of the old lag.
    mAnimationSlider = new openswmmvis::ui::CursorWindowSlider(this);
    mAnimationSlider->setMinimumWidth(240);
    // Stretch to fill the strip's free width (the cursor + window band read
    // more precisely on a wide track); vertically FIXED at the widget's
    // minimum height so the thumb keeps its proportions.
    mAnimationSlider->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    mAnimationSlider->setContentsMargins(8, 0, 8, 0);
    mAnimationSlider->setToolTip(
        tr("Animation time (thumb). The shaded band is the look-back window — "
           "set its width with the Window box. Drag the thumb or click the "
           "track to scrub."));
    mAnimationSlider->setStatusTip(tr("Animation Time"));
    mAnimationSlider->setAccessibleName(tr("Animation timeline"));
    mPlaybackStrip->addWidget(mAnimationSlider);

    mDateTimeEditAnimationTime = new QDateTimeEdit(this);
    mDateTimeEditAnimationTime->setAccessibleName(tr("Animation time"));
    mDateTimeEditAnimationTime->setDisplayFormat(QStringLiteral("MM/dd/yyyy hh:mm:ss.zzz"));
    // Simulation times are UTC-labeled wall clocks; a local-zone editor
    // would convert them and show the clock shifted by the UTC offset.
    mDateTimeEditAnimationTime->setTimeSpec(Qt::UTC);
    mDateTimeEditAnimationTime->setButtonSymbols(QAbstractSpinBox::NoButtons);
    mDateTimeEditAnimationTime->setKeyboardTracking(false);
    mDateTimeEditAnimationTime->setToolTip(
        tr("Animation time\nType a date and time and press Enter to jump to it."));
    mDateTimeEditAnimationTime->setStatusTip(tr("Animation Time"));
    mPlaybackStrip->addWidget(mDateTimeEditAnimationTime);
    // Named while the Control actions tab marks its run's actions on the slider (screen 21).
    mLabelAnimationMarks = mPlaybackStrip->addCaption(tr("Ticks: control actions"));
    mLabelAnimationMarks->setObjectName(QStringLiteral("animationMarks"));
    updateControlActionTicks();
    // Typing a time jumps there (held, like a scrub), clamped to the loaded run.
    connect(mDateTimeEditAnimationTime, &QDateTimeEdit::editingFinished, this, [this]() {
        const QDateTime start = mAnimationController->driverStartTime();
        const QDateTime end = mAnimationController->driverEndTime();
        QDateTime wanted = mDateTimeEditAnimationTime->dateTime();
        if (!start.isValid() || !end.isValid() || !wanted.isValid() ||
            wanted == mAnimationController->currentDateTime())
            return;
        wanted = std::clamp(wanted, start, end);
        if (mScrubCoalesceTimer)
            mScrubCoalesceTimer->stop();
        mPendingSeekTime = {};
        mAnimationController->pause();
        mAnimationController->seekToTime(wanted);
    });

    mLabelAnimationWindow = mPlaybackStrip->addCaption(
        tr("Window"), IconFactory::icon(QStringLiteral("PlaybackWindow")));
    mSpinAnimationWindow = new QDoubleSpinBox(this);
    mSpinAnimationWindow->setAccessibleName(tr("Look-back window"));
    mSpinAnimationWindow->setDecimals(1);
    mSpinAnimationWindow->setRange(0.0, 1.0e6);
    mSpinAnimationWindow->setSingleStep(1.0);
    mSpinAnimationWindow->setSuffix(tr(" min"));
    mSpinAnimationWindow->setToolTip(
        tr("Look-back window: each output shows its latest frame within this "
           "span at or before the cursor (0 = latest at-or-before)."));
    mLabelAnimationWindow->setBuddy(mSpinAnimationWindow);
    mLabelAnimationWindow->setToolTip(mSpinAnimationWindow->toolTip());
    mPlaybackStrip->addWidget(mSpinAnimationWindow);

    // Speed selector.
    mLabelAnimationSpeed = mPlaybackStrip->addCaption(tr("Speed"));
    mComboAnimationSpeed = new QComboBox(this);
    mComboAnimationSpeed->setAccessibleName(tr("Playback speed"));
    mComboAnimationSpeed->setToolTip(tr("Animation playback speed multiplier"));
    mComboAnimationSpeed->setStatusTip(tr("Animation playback speed multiplier"));
    struct SpeedEntry {
        double value;
        const char *label;
    };
    static constexpr SpeedEntry kSpeeds[] = {
        {0.25, "0.25×"}, {0.5, "0.5×"}, {1.0, "1×"}, {2.0, "2×"}, {4.0, "4×"}, {8.0, "8×"},
    };
    for (const auto &e : kSpeeds)
        mComboAnimationSpeed->addItem(tr(e.label), e.value);
    mLabelAnimationSpeed->setBuddy(mComboAnimationSpeed);
    mPlaybackStrip->addWidget(mComboAnimationSpeed);

    mPlaybackStrip->addSeparator();
    mPlaybackStrip->addButton(ui->actionShowLegend);
    // The map's date/time box: one per map, styled from its right-click Properties.
    mCheckBoxAnimationTime =
        mPlaybackStrip->addToggle(QStringLiteral("showAnimationTime"), tr("Show date/time"),
                                  IconFactory::icon(QStringLiteral("PlaybackClock")));
    mCheckBoxAnimationTime->setToolTip(
        tr("Show date/time\nShow the animation date and time in a box on the map. Drag it to move "
           "it; right-click it to change its look."));
    connect(mCheckBoxAnimationTime, &QCheckBox::toggled, this, [this](bool checked) {
        if (!mActiveTimeOverlay) {
            // No map: keep the checkbox truthful.
            QSignalBlocker block(mCheckBoxAnimationTime);
            mCheckBoxAnimationTime->setChecked(false);
            return;
        }
        mActiveTimeOverlay->style()->setShown(checked);
    });
    mCheckBoxLiveRendering =
        mPlaybackStrip->addToggle(QStringLiteral("liveRendering"), tr("Live rendering"),
                                  IconFactory::icon(QStringLiteral("PlaybackLive")));
    mCheckBoxLiveRendering->setToolTip(
        tr("Live rendering\nFollow incoming 1D and 2D results selected in Analysis. "
           "Drag the timeline to hold the map while results keep streaming; drag to its "
           "end or press Play to follow again. Pause or Stop to review available history; "
           "enable again to return to the newest live time."));
    mAnimationController->setLiveRenderingEnabled(
        PreferencesManager::instance()->liveResultsEnabled());
    mCheckBoxLiveRendering->setChecked(mAnimationController->liveRenderingEnabled());
    connect(mCheckBoxLiveRendering, &QCheckBox::toggled, this, [this](bool checked) {
        if (mScrubCoalesceTimer)
            mScrubCoalesceTimer->stop();
        mPendingSeekTime = {};
        PreferencesManager::instance()->setLiveResultsEnabled(checked);
        mAnimationController->setLiveRenderingEnabled(checked);
    });
    connect(mAnimationController, &AnimationController::liveRenderingChanged, this,
            [this](bool enabled) {
                QSignalBlocker block(mCheckBoxLiveRendering);
                mCheckBoxLiveRendering->setChecked(enabled);
                mCheckBoxLiveRendering->update();
            });
    mPlaybackStrip->addButton(ui->actionSetStyle);

    // Restore cross-launch default speed from PreferencesManager and push it
    // into the controller before the first play().
    const double prefSpeed = PreferencesManager::instance()->animationSpeed();
    int idx = mComboAnimationSpeed->findData(prefSpeed);
    if (idx < 0)
        idx = mComboAnimationSpeed->findData(1.0);
    mComboAnimationSpeed->setCurrentIndex(idx);
    mAnimationController->setSpeed(mComboAnimationSpeed->currentData().toDouble());

    connect(mComboAnimationSpeed, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int i) {
                const double speed = mComboAnimationSpeed->itemData(i).toDouble();
                if (speed <= 0.0)
                    return;
                mAnimationController->setSpeed(speed);
                PreferencesManager::instance()->setAnimationSpeed(speed);
            });

    auto syncPlaybackActions = [this]() {
        QSignalBlocker bPlay(ui->actionPlay);
        QSignalBlocker bPause(ui->actionPause);
        ui->actionPlay->setChecked(mAnimationController->isPlaying());
        ui->actionPause->setChecked(!mAnimationController->isPlaying() &&
                                    !mAnimationController->isStopped());
    };
    // Wire toolbar actions to controller.
    // actionPlay is checkable (toggle); use triggered(bool) so both check and
    // uncheck transitions are caught. Checked = playing, unchecked = paused.
    connect(ui->actionPlay, &QAction::triggered, this, [this, syncPlaybackActions](bool checked) {
        if (checked)
            mAnimationController->play();
        else
            mAnimationController->pause();
        syncPlaybackActions(); // Also reconcile Play when there is no usable driver.
    });
    // Dedicated Pause button — pauses playback regardless of actionPlay
    // state, and stays checked while the controller is paused (so the
    // user can see "paused" at a glance). actionPlay's check state is
    // updated by the playStateChanged handler below, keeping the two
    // toggles consistent.
    connect(ui->actionPause, &QAction::triggered, this,
            [this, syncPlaybackActions]() {
                mAnimationController->pause();
                syncPlaybackActions();
            });
    connect(ui->actionStop, &QAction::triggered, this, [this]() {
        if (mScrubCoalesceTimer)
            mScrubCoalesceTimer->stop();
        mPendingSeekTime = {};
        mAnimationController->stop();
        QSignalBlocker block(mAnimationSlider);
        mAnimationSlider->setCursorNorm(0);
    });
    connect(ui->actionSkipBack, &QAction::triggered, mAnimationController,
            &AnimationController::stepBackward);
    connect(ui->actionSkipForward, &QAction::triggered, mAnimationController,
            &AnimationController::stepForward);

    // Keep actionPlay / actionPause check states in sync with the
    // controller so stop() / seek-to-end / a Pause click each leave the
    // toolbar reflecting reality without a feedback loop.
    connect(mAnimationController, &AnimationController::playStateChanged, this,
            [syncPlaybackActions](bool) { syncPlaybackActions(); });
    syncPlaybackActions();

    // The strip's transport button shows Pause while frames advance: timed playback, or a live
    // run being followed (isPlaying() is false then). A run going live or ending shows up on
    // the next frame or period signal; setAdvancing ignores repeats.
    const auto syncTransportFace = [this]() {
        mPlaybackStrip->setAdvancing(mAnimationController->isPlaying() ||
                                     mAnimationController->isFollowingLive());
    };
    connect(mAnimationController, &AnimationController::playStateChanged, this,
            [syncTransportFace](bool) { syncTransportFace(); });
    connect(mAnimationController, &AnimationController::liveRenderingChanged, this,
            [syncTransportFace](bool) { syncTransportFace(); });
    connect(mAnimationController, &AnimationController::liveHeldChanged, this,
            [syncTransportFace](bool) { syncTransportFace(); });
    connect(mAnimationController, &AnimationController::totalPeriodsChanged, this,
            [syncTransportFace](int) { syncTransportFace(); });
    connect(mAnimationController, &AnimationController::currentTimeChanged, this,
            [syncTransportFace](const QDateTime &) { syncTransportFace(); });
    syncTransportFace();

    // Only the Analysis-selected result layers share the controller clock.
    connect(mAnimationController, &AnimationController::currentTimeChanged, this,
            [this](const QDateTime &dt) {
                QSignalBlocker b(mDateTimeEditAnimationTime);
                mDateTimeEditAnimationTime->setDateTime(dt);
                if (mActiveTimeOverlay)
                    mActiveTimeOverlay->setDateTime(dt);
            });

    // ── Sync window: range slider ↔ span box ↔ controller cursor/window ──
    // All controls share the controller's cursor (currentTime) and windowMs as
    // the single source of truth; programmatic updates are guarded against
    // feedback with QSignalBlocker, mirroring the single-slider wiring above.
    /**
     * @brief Read current animation driver duration. Takes no arguments. Returns: signed
     * start-to-end milliseconds when both timestamps are valid, otherwise zero; caller handles
     * nonpositive duration.
     */
    auto driverSpanMs = [this]() -> qint64 {
        const QDateTime s = mAnimationController->driverStartTime();
        const QDateTime e = mAnimationController->driverEndTime();
        return (s.isValid() && e.isValid()) ? s.msecsTo(e) : 0;
    };
    /**
     * @brief Map a time into normalized driver range. Argument `dt`: borrowed timestamp. Returns:
     * [0,1] cursor fraction or zero for invalid/nonpositive span; does not seek the controller.
     */
    auto normTime = [this, driverSpanMs](const QDateTime &dt) -> qreal {
        const qint64 span = driverSpanMs();
        if (span <= 0 || !dt.isValid())
            return 0.0;
        return std::clamp(
            double(mAnimationController->driverStartTime().msecsTo(dt)) / double(span), 0.0, 1.0);
    };
    /**
     * @brief Map a normalized cursor to driver time. Argument `v`: numeric fraction clamped
     * [0,1].
     * Returns: start plus truncated fractional milliseconds, or driver start unchanged when
     * span/start is invalid; does not change controller state.
     */
    auto denormTime = [this, driverSpanMs](qreal v) -> QDateTime {
        const QDateTime s = mAnimationController->driverStartTime();
        const qint64 span = driverSpanMs();
        if (span <= 0 || !s.isValid())
            return s;
        return s.addMSecs(static_cast<qint64>(std::clamp(v, 0.0, 1.0) * double(span)));
    };
    // Screen readers hear the slider as the time it points at (review A-01).
    mAnimationSlider->setValueFormatter([denormTime](qreal v) {
        const QDateTime t = denormTime(v);
        return t.isValid() ? t.toString(QStringLiteral("MM/dd/yyyy hh:mm:ss")) : QString();
    });
    // Push the controller's cursor + window into the single slider (no echo):
    // the thumb goes to the cursor, the band width = window / span. The band is
    // a decoration; only the thumb is interactive.
    /**
     * @brief Hydrate animation slider cursor/window from controller state without signal echo.
     * Takes no arguments and returns no value; ignores missing slider, nonpositive span or
     * invalid
     * time, clamps normalized window to [0,1].
     */
    auto syncCursorFromState = [this, driverSpanMs, normTime]() {
        if (!mAnimationSlider || mAnimationSlider->isDragging() || mPendingSeekTime.isValid())
            return;
        const qint64 spanMs = driverSpanMs();
        if (spanMs <= 0)
            return;
        const QDateTime t = mAnimationController->currentDateTime();
        if (!t.isValid())
            return;
        const qreal wN =
            std::clamp(double(mAnimationController->windowMs()) / double(spanMs), 0.0, 1.0);
        QSignalBlocker b(mAnimationSlider);
        mAnimationSlider->setWindowNorm(wN);
        mAnimationSlider->setCursorNorm(normTime(t)); // clamped to [0,1] inside
    };

    // Slider (user) → controller: the thumb is the cursor, so a scrub only
    // seeks. The window is owned by the Window spin box; scrubbing never
    // changes it, so there is no two-handle round-trip (Issue 1).
    //
    // 2026-07-19 — coalesce scrub seeks (slider lag fix). cursorChanged
    // fires on every drag pixel, and each seekToTime() used to run the
    // full synchronous data path (1D fetch + 2D nearest-frame scan +
    // loadFrame_) on the GUI thread — the drag stuttered because seeks
    // outran the frame cost. Drags now just record the pending time and
    // restart a ~40 ms single-shot timer (trailing edge — same idiom as
    // MapCanvas::m_refreshTimer); the seek runs when the hand pauses or
    // the timer lapses. cursorReleased seeks immediately so the final
    // frame always lands exactly where the thumb was dropped.
    mScrubCoalesceTimer = new QTimer(this);
    mScrubCoalesceTimer->setSingleShot(true);
    mScrubCoalesceTimer->setInterval(40);

    /**
     * @brief Apply and clear the most recent valid coalesced seek. Takes no arguments and returns
     * no value; blocks slider signals while the controller fans out time changes. An invalid
     * pending time is ignored.
     */
    auto seekPending = [this]() {
        if (!mPendingSeekTime.isValid())
            return;
        // Block the slider while the controller fans the seek back out
        // through currentTimeChanged (which re-sets the thumb).
        QSignalBlocker b(mAnimationSlider);
        const QDateTime time = mPendingSeekTime;
        mPendingSeekTime = {};
        mAnimationController->scrubToTime(time);
    };
    connect(mScrubCoalesceTimer, &QTimer::timeout, this, seekPending);

    connect(mAnimationSlider, &openswmmvis::ui::CursorWindowSlider::cursorChanged, this,
            [this, denormTime](qreal cursor) {
                // Hold the clock immediately, before the coalesced seek: an
                // incoming packet must not move the thumb during a drag. A
                // live run keeps streaming results while the map is held.
                mAnimationController->beginScrub();
                const QDateTime t = denormTime(cursor);
                if (!t.isValid())
                    return;
                mPendingSeekTime = t;
                mScrubCoalesceTimer->start(); // restart → trailing-edge coalesce
            });

    connect(mAnimationSlider, &openswmmvis::ui::CursorWindowSlider::cursorReleased, this,
            [this, seekPending](qreal cursor) {
                mScrubCoalesceTimer->stop();
                // Dropped at the end of a held live run: follow the newest
                // frame, even one that arrived after the drag's last seek.
                if (cursor >= 1.0 && mAnimationController->isLiveHeld())
                    mPendingSeekTime = mAnimationController->driverEndTime();
                seekPending(); // land exactly on the drop position
            });

    // Span box (user) → controller window.
    connect(mSpinAnimationWindow, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double minutes) { mAnimationController->setWindowSec(minutes * 60.0); });

    // Controller window → span box + slider band (no echo).
    connect(mAnimationController, &AnimationController::windowChanged, this,
            [this, syncCursorFromState](qint64 ms) {
                QSignalBlocker b(mSpinAnimationWindow);
                mSpinAnimationWindow->setValue(double(ms) / 60000.0);
                syncCursorFromState();
            });

    // Controller cursor time → slider thumb.
    connect(mAnimationController, &AnimationController::currentTimeChanged, this,
            [syncCursorFromState](const QDateTime &) { syncCursorFromState(); });

    // Run loaded / range changed → refresh span-box max (run duration) + slider.
    connect(mAnimationController, &AnimationController::totalPeriodsChanged, this,
            [this, driverSpanMs, syncCursorFromState](int) {
                const qint64 span = driverSpanMs();
                QSignalBlocker b(mSpinAnimationWindow);
                mSpinAnimationWindow->setMaximum(span > 0 ? double(span) / 60000.0 : 1.0e6);
                syncCursorFromState();
            });

    // Default look-back window: 10 minutes. Set after the controls are wired so
    // windowChanged fans the value out to the span box + slider band.
    mAnimationController->setWindowSec(600.0);
}

void SWMMVis::initializeMapTools()
{
    // All tool actions are checkable — the activeToolChanged handler below
    // keeps exactly one checked at a time to show which tool is active.
    const QStringList toolActionNames = {
        QStringLiteral("actionPan"),
        QStringLiteral("actionZoomIn"),
        QStringLiteral("actionZoomOut"),
        QStringLiteral("actionSelect"),
        QStringLiteral("actionSelectByPolygon"),
        QStringLiteral("actionMeasure"),
        QStringLiteral("actionPlotProfile"),
        QStringLiteral("actionPlotProfile2D"),
        QStringLiteral("actionAddJunction"),
        QStringLiteral("actionAddVirtualJunction"),
        QStringLiteral("actionAddInletJunction"),
        QStringLiteral("actionAddOutfall"),
        QStringLiteral("actionAddStorage"),
        QStringLiteral("actionAddLidNode"),
        QStringLiteral("actionAddFlowDivider"),
        QStringLiteral("actionAddPipe"),
        QStringLiteral("actionAddPump"),
        QStringLiteral("actionAddOrifice"),
        QStringLiteral("actionAddWeir"),
        QStringLiteral("actionAddOutlet"),
        QStringLiteral("actionRainGauge"),
        QStringLiteral("actionAddSubcatchment"),
        QStringLiteral("actionAddText"),
    };
    for (const QString &name : toolActionNames) {
        if (auto *act = findChild<QAction *>(name))
            act->setCheckable(true);
    }

    // Tools live on each SWMMVisProjectWindow; toolbar actions delegate to the active window.
    connect(ui->actionPan, &QAction::triggered, this, [this]() {
        if (auto *w = activeProjectWindow())
            w->activatePanTool();
    });
    connect(ui->actionZoomIn, &QAction::triggered, this, [this]() {
        if (auto *w = activeProjectWindow())
            w->activateZoomInTool();
    });
    connect(ui->actionZoomOut, &QAction::triggered, this, [this]() {
        if (auto *w = activeProjectWindow())
            w->activateZoomOutTool();
    });
    // "Edit Existing" toggle — must be the first button in the editing
    // toolbar. Governs operations that modify already-placed features
    // (move/edit-vertex/delete); adding new features is governed by
    // applyProjectOpenToActions and stays available whenever a project
    // is open.
    ui->actionEditExisting->setEnabled(false); // disabled until a project opens
    connect(ui->actionEditExisting, &QAction::toggled, this, [this](bool active) {
        if (auto *pw = activeProjectWindow())
            pw->setEditSessionActive(active);
        applyEditSessionToActions(active);
    });

    connect(ui->actionSelect, &QAction::triggered, this, [this]() {
        if (auto *w = activeProjectWindow())
            w->activateSelectTool();
    });
    connect(ui->actionSelectByPolygon, &QAction::triggered, this, [this]() {
        if (auto *w = activeProjectWindow())
            w->activateSelectByPolygonTool();
    });
    connect(ui->actionMeasure, &QAction::triggered, this, [this]() {
        if (auto *w = activeProjectWindow())
            w->activateMeasureTool();
    });
    // Owner 2026-12-09: Identify on the ribbon (Home > Navigate) and the tool wheel. Made here,
    // before registerActions(), so the catalog sweep adopts it and themes its icon; the object
    // name matches SWMMVisProjectWindow::toolActionKeys() so it stays checked while it is live.
    auto *actIdentify = new QAction(tr("&Identify"), this);
    actIdentify->setObjectName(QStringLiteral("actionIdentify"));
    actIdentify->setCheckable(true);
    actIdentify->setToolTip(tr("Identify: click the map or the 3D view to show what lies under "
                               "the pointer in Properties, without selecting it."));
    actIdentify->setStatusTip(tr("Identify the objects under the pointer"));
    connect(actIdentify, &QAction::triggered, this, [this]() {
        if (auto *w = activeProjectWindow())
            w->activateIdentifyTool();
    });
    if (ui->menuView) {
        // Right after Measure in the View menu.
        const auto acts = ui->menuView->actions();
        const int i = acts.indexOf(ui->actionMeasure);
        QAction *before = (i >= 0 && i + 1 < acts.size()) ? acts[i + 1] : nullptr;
        ui->menuView->insertAction(before, actIdentify);
    }
    connect(ui->actionPlotProfile, &QAction::triggered, this, &SWMMVis::onPlotProfileTriggered);
    // 2D surface profile is its own Analysis action (it used to be a
    // dropdown override on Plot Profile). Created here — before
    // registerActions() — so the catalog sweep adopts it, themes its icon
    // and puts it on the ribbon / Analysis menu; the objectName matches
    // SWMMVisProjectWindow::toolActionKeys() so the active-tool sync keeps
    // it checked while the trace tool is live.
    auto *actPlotProfile2D = new QAction(tr("Plot &2D Profile"), this);
    actPlotProfile2D->setObjectName(QStringLiteral("actionPlotProfile2D"));
    actPlotProfile2D->setCheckable(true);
    actPlotProfile2D->setToolTip(
        tr("Draw a polyline across the 2D mesh to plot a surface profile: "
           "terrain plus the active 2D results layer's animated water depth "
           "and maximum-depth envelope. Click to add vertices, double-click "
           "or Enter to finish, right-click to undo, Esc to cancel."));
    actPlotProfile2D->setStatusTip(tr("Plot a 2D-surface longitudinal profile"));
    connect(actPlotProfile2D, &QAction::triggered, this, [this]() {
        auto *pw = activeProjectWindow();
        if (!pw)
            return;
        if (!pw->hasMeshLayer()) {
            QMessageBox::information(
                this, tr("No 2D mesh"),
                tr("Load or generate a 2D mesh before plotting a 2D profile."));
            return;
        }
        pw->activateAnalysisMeshProfileTool();
    });
    if (ui->menuAnalysis) {
        // Right after Plot Profile in the Analysis menu.
        const auto acts = ui->menuAnalysis->actions();
        const int i = acts.indexOf(ui->actionPlotProfile);
        QAction *before = (i >= 0 && i + 1 < acts.size()) ? acts[i + 1] : nullptr;
        ui->menuAnalysis->insertAction(before, actPlotProfile2D);
    }

    auto *savedSections = new QAction(tr("Saved 2D Sections…"), this);
    savedSections->setObjectName(QStringLiteral("actionSaved2DSections"));
    savedSections->setStatusTip(tr("Open, rename or delete the project's saved 2D sections"));
    if (ui->menuAnalysis)
        ui->menuAnalysis->addAction(savedSections);
    connect(savedSections, &QAction::triggered, this, [this] {
        showSavedProfiles(activeProjectWindow(), ProfileSection::ProfileKind::Section);
    });

    // Review G-01 — the saved profiles: the project's (both kinds) and the model's [PROFILES].
    auto *savedProfiles = new QAction(tr("Saved Profiles…"), this);
    savedProfiles->setObjectName(QStringLiteral("actionSavedProfiles"));
    savedProfiles->setStatusTip(tr("Open, rename, duplicate or delete the saved profiles"));
    if (ui->menuAnalysis)
        ui->menuAnalysis->insertAction(savedSections, savedProfiles);
    connect(savedProfiles, &QAction::triggered, this,
            [this] { showSavedProfiles(activeProjectWindow()); });

    // Rainfall Visualization — compare every rain gage's series (inline
    // [TIMESERIES] and rain files) on one chart. Programmatic like
    // actPlotProfile2D above; also reachable from the object browser's
    // Rain Gages context menu and the gage property editor's Plot button.
    auto *actRainfallViz = new QAction(tr("Rainfall &Visualization…"), this);
    actRainfallViz->setObjectName(QStringLiteral("actionRainfallVisualization"));
    actRainfallViz->setStatusTip(tr("Visualize and compare rain gage rainfall series"));
    connect(actRainfallViz, &QAction::triggered, this, &SWMMVis::openRainfallVisualization);
    if (ui->menuAnalysis) {
        const auto acts = ui->menuAnalysis->actions();
        const int i = acts.indexOf(actPlotProfile2D);
        QAction *before = (i >= 0 && i + 1 < acts.size()) ? acts[i + 1] : nullptr;
        ui->menuAnalysis->insertAction(before, actRainfallViz);
    }

    // Export 2D Results — hand the active 2D run's depth / water surface /
    // velocity fields to GIS, for chosen time steps and for the run maxima
    // (workplans/MESH2D_RESULTS_EXPORT_PLAN_2026-09-09.md). Programmatic like
    // the two above, and created before registerActions() so the catalog
    // sweep adopts it.
    auto *actExport2DResults = new QAction(tr("Export 2D &Results…"), this);
    actExport2DResults->setObjectName(QStringLiteral("actionExport2DResults"));
    actExport2DResults->setToolTip(tr("Export the 2D results to Shapefile, GeoPackage "
                                      "or GeoTIFF rasters"));
    actExport2DResults->setStatusTip(tr("Export 2D depth, water surface and velocity "
                                        "fields — chosen time steps and the run maxima "
                                        "— to Shapefile, GeoPackage or GeoTIFF"));
    connect(actExport2DResults, &QAction::triggered, this, &SWMMVis::onExport2DResults);
    if (ui->menuAnalysis) {
        const auto acts = ui->menuAnalysis->actions();
        const int i = acts.indexOf(actRainfallViz);
        QAction *before = (i >= 0 && i + 1 < acts.size()) ? acts[i + 1] : nullptr;
        ui->menuAnalysis->insertAction(before, actExport2DResults);
    }
    // Slice GUI-2026-05-30 §6 — Analysis toolbar Report action opens the
    // two-panel Report Viewer over the active project's .rpt sibling.
    connect(ui->actionReport, &QAction::triggered, this, &SWMMVis::onShowReport);
    // Slice GUI-2026-05-30 §5 — Plot Timeseries entry point on the Analysis
    // toolbar.  Uses the current canvas selection when one exists; otherwise
    // arms a one-shot map pick + offers a System Variable side path.
    connect(ui->actionPlotTimeSeries, &QAction::triggered, this, &SWMMVis::onPlotTimeSeries);
    connect(ui->actionZoomExtent, &QAction::triggered, this, [this]() {
        if (auto *w = activeProjectWindow())
            w->zoomToFullExtent();
    });
    connect(ui->actionZoomToSelection, &QAction::triggered, this, [this]() {
        if (auto *canvas = activeCanvas())
            canvas->zoomToSelection();
    });
    connect(ui->actionSelectUpstream, &QAction::triggered, this, &SWMMVis::onSelectUpstream);
    connect(ui->actionSelectDownstream, &QAction::triggered, this, &SWMMVis::onSelectDownstream);

    connect(ui->mdiAreaCentral, &QMdiArea::subWindowActivated, this,
            &SWMMVis::onActiveSubWindowChanged);

    // Disable all edit-session-gated actions at startup (no project open yet).
    applyEditSessionToActions(false);
}

void SWMMVis::initializeStatusBar()
{
    /**
     * @brief Append a status-bar-owned sunken vertical separator. Takes no arguments and returns
     * the separator; called during one-time status UI construction.
     */
    auto addSep = [this]() {
        QFrame *sep = new QFrame(ui->statusBar);
        sep->setFrameShape(QFrame::VLine);
        sep->setFrameShadow(QFrame::Sunken);
        ui->statusBar->addPermanentWidget(sep);
        return sep;
    };

    // Interface modernization V2c (spec §3, Status bar): text slightly smaller than body (11.5 of
    // 12.5); short captions without colons; the combo boxes are chips (ChromeStyle draws them).
    QFont barFont = ui->statusBar->font();
    barFont.setPointSizeF(barFont.pointSizeF() * 11.5 / 12.5);
    ui->statusBar->setFont(barFont);

    // Engine version — first permanent widget so it appears leftmost on the right side.
    ui->statusBar->addPermanentWidget(new QLabel(tr("Engine"), ui->statusBar));
    mComboBoxEngineVersion = new QComboBox(ui->statusBar);
    mComboBoxEngineVersion->setProperty("chromeChip", true);
    mComboBoxEngineVersion->setAccessibleName(tr("Engine version"));
    mComboBoxEngineVersion->addItem(tr("SWMMVis %1").arg(QLatin1String(SWMM_VERSION_FULL)),
                                    QLatin1String(SWMM_VERSION));
    mComboBoxEngineVersion->addItem(
        tr("SWMM %1 (Legacy)").arg(QLatin1String(OPENSWMM_LEGACY_FULL_VERSION)),
        QLatin1String(LEGACY_SWMM_VERSION));
#ifdef SWMMVIS_HAVE_ENGINE_524
    // Stock EPA SWMM 5.2.4, run through openswmm-legacy-worker-5.2.4 (built and
    // bundled by cmake/EngineVersions.cmake). Same "5." family as the legacy
    // engine above, so the SWMM 5 compat write and capability gating apply.
    mComboBoxEngineVersion->addItem(tr("SWMM 5.2.4 (EPA)"), QStringLiteral("5.2.4"));
#endif
    mComboBoxEngineVersion->setToolTip(
        tr("Select which SWMM engine version to use when running simulations"));
    mComboBoxEngineVersion->setEnabled(false);
    connect(mComboBoxEngineVersion, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) {
                if (auto *pw = activeProjectWindow())
                    pw->setEngineVersion(mComboBoxEngineVersion->currentData().toString());
            });
    ui->statusBar->addPermanentWidget(mComboBoxEngineVersion);
    addSep();

    // Flow units
    ui->statusBar->addPermanentWidget(new QLabel(tr("Flow units"), ui->statusBar));
    mComboBoxFlowUnits = new QComboBox(ui->statusBar);
    mComboBoxFlowUnits->setProperty("chromeChip", true);
    mComboBoxFlowUnits->setAccessibleName(tr("Flow units"));
    mComboBoxFlowUnits->addItem("CFS", static_cast<int>(swmm_CFS));
    mComboBoxFlowUnits->addItem("GPM", static_cast<int>(swmm_GPM));
    mComboBoxFlowUnits->addItem("MGD", static_cast<int>(swmm_MGD));
    mComboBoxFlowUnits->addItem("CMS", static_cast<int>(swmm_CMS));
    mComboBoxFlowUnits->addItem("LPS", static_cast<int>(swmm_LPS));
    mComboBoxFlowUnits->addItem("MLD", static_cast<int>(swmm_MLD));
    connect(mComboBoxFlowUnits, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &SWMMVis::onFlowUnitsChanged);
    connect(UnitSystem::instance(), &UnitSystem::unitsChanged, this,
            [this](swmm_FlowUnitsProperty u) {
                // Reflect engine-driven changes in the combo without re-firing the slot
                const int idx = mComboBoxFlowUnits->findData(static_cast<int>(u));
                if (idx >= 0 && idx != mComboBoxFlowUnits->currentIndex()) {
                    QSignalBlocker block(mComboBoxFlowUnits);
                    mComboBoxFlowUnits->setCurrentIndex(idx);
                }
            });
    ui->statusBar->addPermanentWidget(mComboBoxFlowUnits);
    addSep();

    // Scenario of a GeoPackage project (scenario management, design screen 01). Shown only
    // while the active project has history (updateHistoryStatus).
    mScenarioStatusCaption = new QLabel(tr("Scenario"), ui->statusBar);
    ui->statusBar->addPermanentWidget(mScenarioStatusCaption);
    mScenarioStatusLabel = new QLabel(ui->statusBar);
    mScenarioStatusLabel->setObjectName(QStringLiteral("statusBarScenario"));
    mScenarioStatusLabel->setAccessibleName(tr("Scenario"));
    mScenarioStatusLabel->setTextFormat(Qt::PlainText);
    ui->statusBar->addPermanentWidget(mScenarioStatusLabel);
    mScenarioStatusSeparator = addSep();
    for (QWidget *w : {static_cast<QWidget *>(mScenarioStatusCaption),
                       static_cast<QWidget *>(mScenarioStatusLabel),
                       static_cast<QWidget *>(mScenarioStatusSeparator)})
        w->setVisible(false);

    // Progress: a stage label ("Parsing 2D mesh…") followed by the bar.
    // Both are driven exclusively through applyProgressBarState(), which
    // arbitrates between simulation runs, project opens, plugin scopes and the plain busy
    // spinner. The bar starts indeterminate only because that is the state
    // the busy path wants; determinate producers set their own range.
    mProgressLabel = new QLabel(ui->statusBar);
    mProgressLabel->setTextFormat(Qt::PlainText);
    mProgressLabel->setVisible(false);
    ui->statusBar->addPermanentWidget(mProgressLabel);

    mProgressBar = new QProgressBar(ui->statusBar);
    mProgressBar->setAccessibleName(tr("Progress"));
    mProgressBar->setRange(0, 0);
    mProgressBar->setValue(0);
    mProgressBar->setToolTip("Progress");
    mProgressBar->setMaximumWidth(100);
    mProgressBar->setVisible(false);
    ui->statusBar->addPermanentWidget(mProgressBar);
    // Cancels the running flow balance / travel time analyses (watchTraceController); shown
    // only while one runs, beside the bar that reports it.
    mCancelAnalysisButton = new QToolButton(ui->statusBar);
    mCancelAnalysisButton->setObjectName(QStringLiteral("statusBarCancelAnalysis"));
    mCancelAnalysisButton->setText(tr("Cancel analysis"));
    mCancelAnalysisButton->setToolTip(tr("Cancel the running flow balance / travel time analysis"));
    mCancelAnalysisButton->setAutoRaise(true);
    mCancelAnalysisButton->setVisible(false);
    connect(mCancelAnalysisButton, &QToolButton::clicked, this, [this] {
        for (auto it = mRunningTraceAnalyses.cbegin(); it != mRunningTraceAnalyses.cend(); ++it) {
            if (it.value())
                it.value()->cancel();
            if (const auto entry = mExtensionProgress.find(it.key());
                entry != mExtensionProgress.end())
                entry->stage = tr("Cancelling");
        }
        mCancelAnalysisButton->setEnabled(false);
        applyProgressBarState();
    });
    ui->statusBar->addPermanentWidget(mCancelAnalysisButton);
    // Shown with the bar only (applyProgressBarState), so an idle bar leaves one rule, not two.
    QFrame *progressSep = addSep();
    progressSep->setObjectName(QStringLiteral("statusBarProgressSeparator"));
    progressSep->setVisible(false);

    // Offset mode (LINK_OFFSETS option). Disabled until a project is active;
    // toggling rebinds via activeProjectWindow().
    // Layout: "Offset Mode: Depth [toggle] Elevation". The toggle is checked
    // (knob right) for ELEVATION, matching isElevationOffsetMode, so the
    // label on each side names the position the knob sits at. DEPTH is the
    // SWMM default (legacy DefOptions) and is the unchecked/left position.
    // The flanking labels are static and the active side reads as the value
    // via updateOffsetModeLabels(). The switch is the token toggle (ChromeStyle).
    ui->statusBar->addPermanentWidget(new QLabel(tr("Offsets"), ui->statusBar));
    mLabelOffsetDepth = new QLabel("Depth", ui->statusBar);
    ui->statusBar->addPermanentWidget(mLabelOffsetDepth);
    mCheckBoxLevelOffsetMode = new QCheckBox(ui->statusBar);
    mCheckBoxLevelOffsetMode->setAccessibleName(tr("Link offset mode"));
    mCheckBoxLevelOffsetMode->setProperty("chromeToggle", true);
    mCheckBoxLevelOffsetMode->setEnabled(false);
    connect(mCheckBoxLevelOffsetMode, &QCheckBox::toggled, this, [this](bool on) {
        auto *pw = activeProjectWindow();
        if (!pw) {
            updateOffsetModeLabels(on);
            return;
        }
        // Prompt first, then switch (plan section 2.2); Cancel leaves the mode as it was. The
        // optionsChanged listener refreshes the views when the mode changes.
        pw->requestOffsetModeChange(on, this);
        const bool elev = pw->isElevationOffsetMode();
        QSignalBlocker block(mCheckBoxLevelOffsetMode);
        mCheckBoxLevelOffsetMode->setChecked(elev);
        updateOffsetModeLabels(elev);
    });
    ui->statusBar->addPermanentWidget(mCheckBoxLevelOffsetMode);
    mLabelOffsetElevation = new QLabel("Elevation", ui->statusBar);
    ui->statusBar->addPermanentWidget(mLabelOffsetElevation);
    addSep();

    // Coordinates — sized to the readout ("1134303.9654, 6130946.7148  Z: 38.000 m (terrain)");
    // a fixed 320 px scrolled the leading figures of a longer one out of view.
    ui->statusBar->addPermanentWidget(new QLabel(tr("Coordinates"), ui->statusBar));
    mLineEditCoordinates = new QLineEdit("0,0", ui->statusBar);
    mLineEditCoordinates->setAccessibleName(tr("Cursor coordinates"));
    QFont figures = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    figures.setPointSizeF(barFont.pointSizeF()); // values in fixed-width figures
    mLineEditCoordinates->setFont(figures);
    mLineEditCoordinates->setReadOnly(true);
    connect(mLineEditCoordinates, &QLineEdit::textChanged, this,
            [this] { fitStatusValueToText(mLineEditCoordinates, mLineEditCoordinates); });
    // Not Expanding: without a box, spare width would read as a gap before "Scale".
    mLineEditCoordinates->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    ui->statusBar->addPermanentWidget(mLineEditCoordinates);
    addSep();

    // Map scale — editable combo with GIS-style presets.  The combo is wired
    // bidirectionally in onActiveSubWindowChanged() once an active canvas
    // exists: typing/picking calls MapCanvas::setScaleDenominator(); the
    // canvas's scaleChanged() signal repopulates the edit text.
    ui->statusBar->addPermanentWidget(new QLabel(tr("Scale"), ui->statusBar));
    mComboBoxMapScale = new QComboBox(ui->statusBar);
    mComboBoxMapScale->setProperty("chromeChip", true);
    mComboBoxMapScale->setAccessibleName(tr("Map scale"));
    mComboBoxMapScale->setEditable(true);
    mComboBoxMapScale->setInsertPolicy(QComboBox::NoInsert);
    mComboBoxMapScale->setToolTip(tr("Map scale — pick a preset or type 1:N"));
    mComboBoxMapScale->setEnabled(false); // enabled once a canvas binds
    for (double d : kMapScalePresets())
        mComboBoxMapScale->addItem(formatScaleText(d), d);
    mComboBoxMapScale->setEditText(QString());
    mComboBoxMapScale->lineEdit()->setValidator(new MapScaleValidator(mComboBoxMapScale));
    // Preset click → activated(QString); typed entry → editingFinished().
    // Both route through the same parse-and-apply slot.
    connect(mComboBoxMapScale, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        if (idx < 0)
            return;
        onMapScaleEntered(mComboBoxMapScale->itemText(idx));
    });
    connect(mComboBoxMapScale->lineEdit(), &QLineEdit::editingFinished, this,
            [this]() { onMapScaleEntered(mComboBoxMapScale->currentText()); });
    // The canvas writes any scale ("1:123,456,789"), not only a preset: fit that text.
    connect(mComboBoxMapScale, &QComboBox::editTextChanged, this,
            [this] { fitStatusValueToText(mComboBoxMapScale, mComboBoxMapScale->lineEdit()); });
    ui->statusBar->addPermanentWidget(mComboBoxMapScale);
    addSep();

    // CRS button: a chip with no caption; its name and tooltip say what it is.
    mToolButtonCoordinateReferenceSystem = new QToolButton(ui->statusBar);
    mToolButtonCoordinateReferenceSystem->setObjectName(QStringLiteral("statusBarCrsButton"));
    mToolButtonCoordinateReferenceSystem->setAccessibleName(tr("Coordinate reference system"));
    mToolButtonCoordinateReferenceSystem->setToolTip(
        tr("Project coordinate reference system. Click to change it."));
    // On the ink bar the globe is one tone, the white of the bar's values (plan section 4.5).
    mToolButtonCoordinateReferenceSystem->setIcon(openswmmvis::ui::IconFactory::icon(
        QStringLiteral("Globe"), openswmmvis::ui::IconFactory::Surface::Bar));
    mToolButtonCoordinateReferenceSystem->setText(QStringLiteral("EPSG:4326"));
    mToolButtonCoordinateReferenceSystem->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(mToolButtonCoordinateReferenceSystem, &QToolButton::clicked, this,
            &SWMMVis::onCRSButtonClicked);
    ui->statusBar->addPermanentWidget(mToolButtonCoordinateReferenceSystem);
    updateOffsetModeLabels(false); // DEPTH until a project says otherwise
}

void SWMMVis::updateOffsetModeLabels(bool elevation)
{
    // The active side carries chromeValue (white, semibold on the ink bar); re-polish so the
    // stylesheet reads the changed property.
    const auto mark = [](QLabel *label, bool active) {
        if (!label)
            return;
        label->setProperty("chromeValue", active);
        label->style()->unpolish(label);
        label->style()->polish(label);
    };
    mark(mLabelOffsetElevation, elevation);
    mark(mLabelOffsetDepth, !elevation);
}

void SWMMVis::initializeDockWidgets()
{
    // Tabs of tabified docks sit above the panel (interface modernization D7).
    setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
    initializeLayersDockWidget();
    initializeObjectBrowserDockWidget();
    initializePropertiesPanelDockWidget();
    initializeSimulationStatusDockWidget();
    initializeMessageLogDockWidget();
    initializeLegendDockWidget();
    initializePlotDocks();
    logInheritedThreadEnvironment();
}

void SWMMVis::logInheritedThreadEnvironment()
{
    // Thread-count environment variables inherited from the launching shell
    // (conda, HPC modules, IDEs) silently cap or force the engine's OpenMP /
    // Kokkos teams. Make them visible once at startup; never unset them —
    // the user may have set them on purpose.
    // (THREAD_LIMITS_AND_OVERSUBSCRIPTION_PLAN step 7.)
    SWMM_ThreadInfo ti{};
    swmm_get_thread_info(&ti);
    const struct {
        const char *name;
        QString effect;
    } vars[] = {
        {"OMP_NUM_THREADS", tr("caps the OpenMP thread limit for every solver; [OPTIONS] THREADS "
                               "above it oversubscribes")},
        {"OMP_THREAD_LIMIT", tr("hard-caps every OpenMP team regardless of THREADS")},
        {"OPENSWMM_2D_THREADS",
         tr("forces the 2D Kokkos backend thread count, overriding THREADS")},
        {"SWMM_DW_THREADS", tr("forces the dynamic-wave thread count, overriding THREADS")},
    };
    for (const auto &v : vars) {
        if (!qEnvironmentVariableIsSet(v.name))
            continue;
        onLogMessage(tr("Environment variable %1=%2 is set: it %3 "
                        "(this machine has %4 logical processors; the OpenMP "
                        "limit in this process is %5).")
                         .arg(QString::fromLatin1(v.name), qEnvironmentVariable(v.name), v.effect)
                         .arg(ti.logical_cpus)
                         .arg(ti.omp_max_threads),
                     OpenSWMMVisLogMessage::Warning);
    }
}

void SWMMVis::initializeLegendDockWidget()
{
    // Slice BB Phase 8.6.11 / 8.6.16 — dockable Legend / per-class style editor.
    // Created free-standing from code (no .ui placeholder); docks to the
    // right side by default so it lives next to the Attribute panel and
    // leaves the left edge for the Layers / Object Browser panels.
    mLegendDock = new openswmmvis::ui::LegendDock(this);
    addDockWidget(Qt::RightDockWidgetArea, mLegendDock);
    mLegendDock->hide(); // user reveals via the View menu / View toolbar.

    // Slice Z.18 — always-open layer-styling editor. Default-hidden so
    // a first-time launch UX matches the legacy single-modal workflow;
    // the user opens it via View → Layer Styling Dock and from then on
    // the dock state persists across sessions through Qt's saveState/
    // restoreState plumbing further down the ctor (objectName set in
    // the dock ctor is what makes that work).
    mLayerStylingDock = new openswmmvis::ui::LayerStylingDock(this);
    addDockWidget(Qt::RightDockWidgetArea, mLayerStylingDock);
    mLayerStylingDock->hide();

    // Particle Tracer (PARTICLE_TRACER_PLAN_2026-12-09.md): one panel per project, the active
    // project's shown; opened from Analysis > 2D > Particle Tracking or View > Panels.
    mParticleTraceDock = new openswmmvis::particles::ParticleTraceDock(this);
    addDockWidget(Qt::RightDockWidgetArea, mParticleTraceDock);
    tabifyDockWidget(mLayerStylingDock, mParticleTraceDock);
    mParticleTraceDock->hide();
    connect(mParticleTraceDock, &openswmmvis::particles::ParticleTraceDock::panelCreated, this,
            &SWMMVis::watchParticleTracePanel);
}

void SWMMVis::initializeLayersDockWidget()
{
    // The .ui defines `dockWidgetSWMMLayers` with a placeholder QTreeView. Replace
    // the dock's central content with the LayerTreePanel widget — the panel
    // brings its own toolbar, tree, model, and context menu. The canvas binding
    // is set later by onActiveSubWindowChanged() each time the active project
    // changes (initially null → empty tree).
    mLayerTreePanel = new LayerTreePanel(nullptr, this);

    auto *contents = new QWidget(ui->dockWidgetSWMMLayers);
    auto *lay = new QVBoxLayout(contents);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addWidget(mLayerTreePanel);
    ui->dockWidgetSWMMLayers->setWidget(contents);

    // Right-click "Properties…" / double-click on a layer row → open the
    // unified LayerStyleDialog (Slice U-3). Replaces the legacy
    // LayerPropertiesDialog so every layer gets the same multitab dialog.
    // "Repair Data Source…" on a layer whose file was missing or unreadable:
    // pick the file again; the layer reopens in place with its saved style.
    connect(mLayerTreePanel, &LayerTreePanel::repairDataSourceRequested, this,
            [this](UnavailableLayer *layer) { repairDataSource(layer); });
    connect(mLayerTreePanel, &LayerTreePanel::zoomToLayerFailed, this,
            [this](const QString &message) {
                statusBar()->showMessage(message, 10000);
                onLogMessage(message, OpenSWMMVisLogMessage::LogMessageType::Warning);
            });
    connect(mLayerTreePanel, &LayerTreePanel::layerPropertiesRequested, this,
            [this](OpenSWMMVisLayer *layer, const QString &routingId) {
                if (!layer)
                    return;
                openswmmvis::ui::LayerStyleDialog dlg(layer, routingId, this,
                                                      activeCanvas() ? activeCanvas()->undoStack()
                                                                     : nullptr); // #36
                dlg.setTerrainDisplay(activeProjectWindow()
                                          ? activeProjectWindow()->terrainDisplay()
                                          : nullptr); // I2
                dlg.exec();
                if (auto *c = activeCanvas())
                    c->invalidate(MapCanvas::Raster | MapCanvas::Scene,
                                  QStringLiteral("layer-style-apply"));
            });

    // Right-click "Open Attribute Table" on a layer, object-type or mesh
    // sublayer row → raise the Attribute Table dock and switch it to what the
    // row stands for (FEATURE_LAYER_ROLES_AND_FIELDS_PLAN_2026-09-30.md §7).
    connect(mLayerTreePanel, &LayerTreePanel::attributeTableRequested, this,
            [this](const openswmmvis::ui::AttributeTableTarget &target) {
                if (!mAttributeTablePanel || !target.isValid())
                    return;
                onTabularView(); // show + raise the dock, focus the table
                using K = openswmmvis::ui::AttributeTableTarget::Kind;
                switch (target.kind) {
                case K::Layer:
                    mAttributeTablePanel->showLayerSource(target.layer);
                    break;
                case K::ModelCategory: {
                    auto *pw = activeProjectWindow();
                    auto *model = qobject_cast<SWMMModelLayer *>(target.layer);
                    if (!model && pw)
                        model = pw->modelLayer();
                    mAttributeTablePanel->showModelCategory(
                        model, target.category, qobject_cast<SWMMResultsLayer *>(target.layer));
                    break;
                }
                case K::MeshTable:
                    mAttributeTablePanel->showMeshTable(
                        qobject_cast<SWMM2DMeshLayer *>(target.layer),
                        static_cast<int>(target.meshTable));
                    break;
                case K::None:
                    break;
                }
            });
    // Right-click Export entries (§8): the host owns the dialogs, the
    // project paths and the worker.
    connect(mLayerTreePanel, &LayerTreePanel::exportRequested, this,
            &SWMMVis::onExportLayerRequested);

    // Slice S1 — Layer-row "Set Style…" now routes to the unified
    // LayerStyleDialog instead of the legacy SymbologyDialog. Same dialog
    // every other "Properties…" entry point opens.
    connect(mLayerTreePanel, &LayerTreePanel::layerStyleRequested, this,
            [this](OpenSWMMVisLayer *layer) {
                if (!layer)
                    return;
                openswmmvis::ui::LayerStyleDialog dlg(layer, QString(), this,
                                                      activeCanvas() ? activeCanvas()->undoStack()
                                                                     : nullptr); // #36
                dlg.setTerrainDisplay(activeProjectWindow()
                                          ? activeProjectWindow()->terrainDisplay()
                                          : nullptr); // I2
                dlg.exec();
                if (auto *c = activeCanvas())
                    c->invalidate(MapCanvas::Raster | MapCanvas::Scene,
                                  QStringLiteral("layer-style-apply"));
            });

    // Slice BI-MK.LT — right-click on a kind sub-row's Style submenu. The
    // signal carries (layer, kindOrdinal, rendererId) where rendererId is
    // "single" / "graduated" / "categorized" (or empty for "open dialog").
    // BI-MK.1 dialog isn't shipped yet, so for v1 we install a default-
    // configured renderer of the matching class and let canvas paint /
    // legend pick it up; the user can later tune attribute / ramp via
    // the dialog when BI-MK.1 lands.
    connect(mLayerTreePanel, &LayerTreePanel::layerKindStyleRequested, this,
            &SWMMVis::onLayerKindStyleRequested);

    // Slice PT.1 — kind-row "Plot timeseries…" → build a SWMMObjectRef
    // from kindOrdinal + name and route to the existing AT.2 picker
    // (openTimeSeriesPlotFor pops the variable menu + opens Comparison
    // Plot Dialog).
    connect(mLayerTreePanel, &LayerTreePanel::plotKindObjectRequested, this,
            [this](int kindOrd, const QString &name, SWMMResultsLayer *results) {
                if (name.isEmpty())
                    return;
                SWMMObjectRef ref;
                ref.name = name;
                const auto cat = static_cast<SWMMModelLayer::Category>(kindOrd);
                switch (cat) {
                case SWMMModelLayer::CatJunctions:
                case SWMMModelLayer::CatOutfalls:
                case SWMMModelLayer::CatStorage:
                case SWMMModelLayer::CatDividers:
                    ref.objectType = SWMMObjectRef::Node;
                    break;
                case SWMMModelLayer::CatConduits:
                case SWMMModelLayer::CatPumps:
                case SWMMModelLayer::CatOrifices:
                case SWMMModelLayer::CatWeirs:
                case SWMMModelLayer::CatOutlets:
                    ref.objectType = SWMMObjectRef::Link;
                    break;
                case SWMMModelLayer::CatSubcatchments:
                    ref.objectType = SWMMObjectRef::Subcatchment;
                    break;
                case SWMMModelLayer::CatRainGages:
                    ref.objectType = SWMMObjectRef::RainGage;
                    break;
                default:
                    ref.objectType = SWMMObjectRef::Unknown;
                    break;
                }
                if (results)
                    openTimeSeriesPlotForOnLayer(ref, results);
                else
                    openTimeSeriesPlotFor(ref);
            });

    // Right-click on a SWMM Output layer → "Plot Time Series…" — pops an
    // object picker (type + id from the .out itself) then the variable
    // picker, anchored to that specific results layer.
    connect(mLayerTreePanel, &LayerTreePanel::plotTimeSeriesFromOutputLayerRequested, this,
            &SWMMVis::onPlotTimeSeriesFromOutputLayer);

    // Layer-tree "Set as Active Results Layer" → route to the active project
    // window so the chosen layer becomes the analysis target. Connected once
    // (the panel is a shared dock retargeted per tab); the handler resolves the
    // current window at click time.
    connect(mLayerTreePanel, &LayerTreePanel::setActiveResultsLayerRequested, this,
            [this](SWMMResultsLayer *layer) {
                if (auto *pw = activeProjectWindow())
                    pw->setActiveResultsLayer(layer);
            });
    connect(mLayerTreePanel, &LayerTreePanel::setActive2DResultsLayerRequested, this,
            [this](SWMM2DResultsLayer *layer) {
                if (auto *pw = activeProjectWindow())
                    pw->setActive2DResultsLayer(layer);
            });
}

void SWMMVis::onPlotTimeSeriesFromOutputLayer(SWMMResultsLayer *layer)
{
    if (!layer)
        return;
    SWMM_Output out = layer->outputHandle();
    if (!out) {
        // .out not open yet — try to open it transparently. SWMMResultsLayer's
        // openResults() returns warnings/errors lists.
        QList<QString> warnings, errors;
        if (!layer->openResults(warnings, errors) || !(out = layer->outputHandle())) {
            QMessageBox::warning(
                this, tr("Plot Time Series"),
                tr("Could not open the results file:\n%1").arg(layer->resultsFilePath()));
            return;
        }
    }

    // Object picker: cascading combos for Type → Object id → Variable.
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Plot Time Series — %1").arg(layer->name()));
    auto *form = new QFormLayout(&dlg);

    auto *classCombo = new QComboBox(&dlg);
    classCombo->addItem(tr("Node"), int(SWMMObjectRef::Node));
    classCombo->addItem(tr("Link"), int(SWMMObjectRef::Link));
    classCombo->addItem(tr("Subcatchment"), int(SWMMObjectRef::Subcatchment));
    form->addRow(tr("Type:"), classCombo);

    auto *idCombo = new QComboBox(&dlg);
    auto *varCombo = new QComboBox(&dlg);
    form->addRow(tr("Object:"), idCombo);
    form->addRow(tr("Variable:"), varCombo);

    auto refreshObjects = [&]() {
        idCombo->clear();
        const auto t = static_cast<SWMMObjectRef::ObjectType>(classCombo->currentData().toInt());
        switch (t) {
        case SWMMObjectRef::Node: {
            const int n = swmm_output_get_node_count(out);
            for (int i = 0; i < n; ++i)
                idCombo->addItem(QString::fromUtf8(swmm_output_get_node_id(out, i)));
            break;
        }
        case SWMMObjectRef::Link: {
            const int n = swmm_output_get_link_count(out);
            for (int i = 0; i < n; ++i)
                idCombo->addItem(QString::fromUtf8(swmm_output_get_link_id(out, i)));
            break;
        }
        case SWMMObjectRef::Subcatchment: {
            const int n = swmm_output_get_subcatch_count(out);
            for (int i = 0; i < n; ++i)
                idCombo->addItem(QString::fromUtf8(swmm_output_get_subcatch_id(out, i)));
            break;
        }
        default:
            break;
        }
    };
    using PA = openswmmvis::plot::PlotAttribute;
    auto refreshVariables = [&]() {
        varCombo->clear();
        const auto t = static_cast<SWMMObjectRef::ObjectType>(classCombo->currentData().toInt());
        switch (t) {
        case SWMMObjectRef::Node:
            varCombo->addItem(tr("Depth"), int(PA::NodeDepth));
            varCombo->addItem(tr("Head"), int(PA::NodeHead));
            varCombo->addItem(tr("Volume"), int(PA::NodeVolume));
            varCombo->addItem(tr("Lateral inflow"), int(PA::NodeLateralInflow));
            varCombo->addItem(tr("Total inflow"), int(PA::NodeTotalInflow));
            varCombo->addItem(tr("Overflow"), int(PA::NodeOverflow));
            break;
        case SWMMObjectRef::Link:
            varCombo->addItem(tr("Flow"), int(PA::LinkFlow));
            varCombo->addItem(tr("Depth"), int(PA::LinkDepth));
            varCombo->addItem(tr("Velocity"), int(PA::LinkVelocity));
            varCombo->addItem(tr("Volume"), int(PA::LinkVolume));
            varCombo->addItem(tr("Capacity"), int(PA::LinkCapacity));
            break;
        case SWMMObjectRef::Subcatchment:
            varCombo->addItem(tr("Rainfall"), int(PA::SubcatchRainfall));
            varCombo->addItem(tr("Snow depth"), int(PA::SubcatchSnowDepth));
            varCombo->addItem(tr("Evaporation"), int(PA::SubcatchEvap));
            varCombo->addItem(tr("Infiltration"), int(PA::SubcatchInfil));
            varCombo->addItem(tr("Runoff"), int(PA::SubcatchRunoff));
            varCombo->addItem(tr("Groundwater flow"), int(PA::SubcatchGwFlow));
            varCombo->addItem(tr("Groundwater elevation"), int(PA::SubcatchGwElev));
            varCombo->addItem(tr("Soil moisture"), int(PA::SubcatchSoilMoisture));
            break;
        default:
            break;
        }
        // Y2b-2 (amendment D-Y4): the run's species, labeled/united by
        // the descriptor authorities and carried BY NAME (QString data —
        // the accept path below tells the two apart by variant type).
        // V0: labels and units from the run's species catalog; R4: node and
        // link loads (QStringList data {key, label, units}) beside each pollutant.
        if (t == SWMMObjectRef::Node || t == SWMMObjectRef::Link ||
            t == SWMMObjectRef::Subcatchment) {
            using RefKind = openswmmvis::plot::ObjectRef::Kind;
            const openswmmvis::plot::SwmmOutRunLayer run(layer);
            const auto kind = t == SWMMObjectRef::Node   ? RefKind::Node
                              : t == SWMMObjectRef::Link ? RefKind::Link
                                                         : RefKind::Subcatch;
            for (const auto &d : run.resultDescriptorsForKind(kind)) {
                const QString units = d.unitLabel(run.unitSystem());
                const QString text =
                    units.isEmpty() ? d.label() : QStringLiteral("%1 (%2)").arg(d.label(), units);
                if (d.isSpecies())
                    varCombo->addItem(text, d.species);
                else if (d.isMeshVariable()) {
                    varCombo->addItem(text,
                                      QStringList{d.variableKey, d.variableLabel, d.variableUnits});
                    varCombo->setItemData(varCombo->count() - 1, d.variableNote, Qt::ToolTipRole);
                }
            }
        }
    };
    connect(classCombo, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, [&](int) {
        refreshObjects();
        refreshVariables();
    });
    refreshObjects();
    refreshVariables();

    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(bb);

    if (dlg.exec() != QDialog::Accepted)
        return;
    if (idCombo->currentText().isEmpty() || !varCombo->currentData().isValid())
        return;

    SWMMObjectRef ref;
    ref.objectType = static_cast<SWMMObjectRef::ObjectType>(classCombo->currentData().toInt());
    ref.name = idCombo->currentText();
    const QVariant varData = varCombo->currentData();
    const QStringList keyed = varData.typeId() == QMetaType::QStringList ? varData.toStringList()
                                                                        : QStringList();
    const auto descriptor =
        keyed.size() == 3
            ? openswmmvis::plot::ResultDescriptor::forMeshVariable(keyed[0], keyed[1], keyed[2])
        : varData.typeId() == QMetaType::QString
            ? openswmmvis::plot::ResultDescriptor::forSpecies(varData.toString())
            : openswmmvis::plot::ResultDescriptor::forAttribute(static_cast<PA>(varData.toInt()));
    openComparisonPlotForDescriptorOnLayer(ref, descriptor, layer);
}

void SWMMVis::onLayerKindStyleRequested(OpenSWMMVisLayer *layer, int kindOrdinal,
                                        const QString &rendererId)
{
    if (kindOrdinal < 0 || kindOrdinal >= SWMMModelLayer::NumCategories)
        return;
    const auto cat = static_cast<SWMMModelLayer::Category>(kindOrdinal);

    auto *swmm = qobject_cast<SWMMModelLayer *>(layer);
    auto *results = qobject_cast<SWMMResultsLayer *>(layer);
    if (!swmm && !results)
        return;

    using namespace OpenSWMM::Render;

    // Slice CTX.2 — smart Style submenu. Whether the user picked
    // Single/Graduated/Categorized, the rule is:
    //   1. If the kind's CURRENT renderer matches the requested class,
    //      keep its tuning intact and just open the dialog scoped to
    //      that kind + tab. Picking the same class twice no longer
    //      destroys the user's settings.
    //   2. If the class differs (or no class was requested), install
    //      sensible defaults for the new class, THEN open the dialog.
    // Slice OUT.3 — same logic now applies to SWMMResultsLayer kind
    // rows; default attribute candidates come from the output-layer
    // candidate helper (NodeDepth / LinkFlow / SubcatchRunoff).
    IFeatureRenderer *cur = swmm ? swmm->kindRenderer(cat) : results->kindRenderer(cat);
    const QString currentClass = cur ? cur->rendererId() : QString();

    if (!rendererId.isEmpty() && rendererId != currentClass) {
        // Sensible-defaults config for the new renderer class.
        std::unique_ptr<IFeatureRenderer> next;
        if (rendererId == QStringLiteral("single")) {
            if (swmm)
                swmm->resetKindRendererToDefaults(cat);
            else
                results->resetKindRendererToDefaults(cat);
            if (auto *cv = activeCanvas())
                cv->invalidate(MapCanvas::Scene, QStringLiteral("symbology-apply"));
            // Fall through to open the dialog scoped to the kind.
        } else if (rendererId == QStringLiteral("graduated")) {
            auto g = std::make_unique<GraduatedRenderer>();
            if (swmm) {
                switch (cat) {
                case SWMMModelLayer::CatJunctions:
                case SWMMModelLayer::CatOutfalls:
                case SWMMModelLayer::CatStorage:
                case SWMMModelLayer::CatDividers:
                    g->setClassifyAttribute(QStringLiteral("maxDepth"));
                    break;
                case SWMMModelLayer::CatConduits:
                    g->setClassifyAttribute(QStringLiteral("geom1"));
                    break;
                case SWMMModelLayer::CatPumps:
                case SWMMModelLayer::CatOrifices:
                case SWMMModelLayer::CatWeirs:
                case SWMMModelLayer::CatOutlets:
                    g->setClassifyAttribute(QStringLiteral("maxFlow"));
                    break;
                case SWMMModelLayer::CatSubcatchments:
                    g->setClassifyAttribute(QStringLiteral("area"));
                    break;
                case SWMMModelLayer::CatRainGages:
                    g->setClassifyAttribute(QStringLiteral("recordingInterval"));
                    break;
                default:
                    break;
                }
            } else {
                // Output layer: pick the scope's primary result variable
                // (matches the per-kind renderer defaults in OUT.1).
                switch (cat) {
                case SWMMModelLayer::CatJunctions:
                case SWMMModelLayer::CatOutfalls:
                case SWMMModelLayer::CatStorage:
                case SWMMModelLayer::CatDividers:
                    g->setClassifyAttribute(QStringLiteral("NodeDepth"));
                    break;
                case SWMMModelLayer::CatConduits:
                case SWMMModelLayer::CatPumps:
                case SWMMModelLayer::CatOrifices:
                case SWMMModelLayer::CatWeirs:
                case SWMMModelLayer::CatOutlets:
                    g->setClassifyAttribute(QStringLiteral("LinkFlow"));
                    break;
                case SWMMModelLayer::CatSubcatchments:
                    g->setClassifyAttribute(QStringLiteral("SubcatchRunoff"));
                    break;
                default:
                    break;
                }
            }
            g->setRamp(RasterColorRamp::viridis(0.0, 1.0));
            IntervalBinner b;
            b.setMethod(BinMethod::EqualInterval);
            b.setBinCount(5);
            g->setBinner(b);
            next = std::move(g);
        } else if (rendererId == QStringLiteral("categorized")) {
            auto c = std::make_unique<CategorizedRenderer>();
            c->setClassifyAttribute(QStringLiteral("tag"));
            next = std::move(c);
        }

        if (next) {
            if (swmm)
                swmm->setKindRenderer(cat, std::move(next));
            else
                results->setKindRenderer(cat, std::move(next));
            if (auto *cv = activeCanvas())
                cv->invalidate(MapCanvas::Scene, QStringLiteral("symbology-apply"));
        }
    }
    // If rendererId matches currentClass, we preserve the tuning and
    // fall through directly to the dialog — that's the CTX.2 fix.

    // Slice S1 — open the unified LayerStyleDialog scoped to the kind's
    // tab (routingId = "<model|results>.<kindName>"). Replaces the legacy
    // SymbologyDialog so renderer-class swap + per-kind editing share
    // the same UI surface as every other styling entry point.
    auto kindRoutingId = [&]() -> QString {
        const auto cat = static_cast<SWMMModelLayer::Category>(kindOrdinal);
        const QString prefix = swmm ? QStringLiteral("model.") : QStringLiteral("results.");
        switch (cat) {
        case SWMMModelLayer::CatJunctions:
            return prefix + QStringLiteral("junctions");
        case SWMMModelLayer::CatOutfalls:
            return prefix + QStringLiteral("outfalls");
        case SWMMModelLayer::CatStorage:
            return prefix + QStringLiteral("storage");
        case SWMMModelLayer::CatDividers:
            return prefix + QStringLiteral("dividers");
        case SWMMModelLayer::CatConduits:
            return prefix + QStringLiteral("conduits");
        case SWMMModelLayer::CatPumps:
            return prefix + QStringLiteral("pumps");
        case SWMMModelLayer::CatOrifices:
            return prefix + QStringLiteral("orifices");
        case SWMMModelLayer::CatWeirs:
            return prefix + QStringLiteral("weirs");
        case SWMMModelLayer::CatOutlets:
            return prefix + QStringLiteral("outlets");
        case SWMMModelLayer::CatSubcatchments:
            return prefix + QStringLiteral("subcatchments");
        case SWMMModelLayer::CatRainGages:
            return prefix + QStringLiteral("raingages");
        default:
            return QString();
        }
    }();

    openswmmvis::ui::LayerStyleDialog dlg(layer, kindRoutingId, this,
                                          activeCanvas() ? activeCanvas()->undoStack()
                                                         : nullptr); // #36
    dlg.setTerrainDisplay(activeProjectWindow() ? activeProjectWindow()->terrainDisplay()
                                                : nullptr); // I2
    dlg.exec();
    if (auto *cv = activeCanvas())
        cv->invalidate(MapCanvas::Scene, QStringLiteral("layer-style-apply"));
}

void SWMMVis::initializeObjectBrowserDockWidget()
{
    mObjectBrowserPanel = new ObjectBrowserPanel(this);

    auto *dock = new QDockWidget(tr("Object Browser"), this);
    dock->setObjectName(QStringLiteral("dockWidgetObjectBrowser"));
    dock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    dock->setWidget(mObjectBrowserPanel);
    addDockWidget(Qt::LeftDockWidgetArea, dock);
    // Tabify with the Layers dock so they share screen real estate by default.
    if (ui->dockWidgetSWMMLayers)
        tabifyDockWidget(ui->dockWidgetSWMMLayers, dock);

    // Right-click "Plot Time Series…" — shared by Object Browser and the
    // map canvas's Select-tool context menu. Both routes funnel through
    // openTimeSeriesPlotFor().
    connect(mObjectBrowserPanel, &ObjectBrowserPanel::plotTimeSeriesRequested, this,
            &SWMMVis::openTimeSeriesPlotFor);
    // When multiple .out layers are loaded, the Object Browser shows a
    // "Plot Time Series ▸ <layer>" submenu; this signal carries the user's
    // results-layer choice so we plot against that one explicitly.
    connect(mObjectBrowserPanel, &ObjectBrowserPanel::plotTimeSeriesForLayerRequested, this,
            &SWMMVis::openTimeSeriesPlotForOnLayer);
    // Right-click "Rainfall Visualization…" on a rain gage — the picked
    // gage opens as the only visible series; the stats table's checkboxes
    // toggle the rest on.
    connect(mObjectBrowserPanel, &ObjectBrowserPanel::rainfallVisualizationRequested, this,
            &SWMMVis::openRainfallVisualizationFor);
    // Right-click "Open in Attribute Table" on a data category header —
    // raise the dock and switch it to that category's bulk-edit table.
    connect(mObjectBrowserPanel, &ObjectBrowserPanel::openDataAttributeTableRequested, this,
            [this](SWMMModelLayer::DataCategory category) {
                if (!mAttributeTablePanel)
                    return;
                onTabularView(); // show + raise the dock, focus the table
                mAttributeTablePanel->showDataCategory(category);
            });

    // Slice S — per-object visibility no longer goes through the panel's
    // signals. The virtualized SWMMObjectTreeModel's setData() calls the
    // layer's setObjectVisibleAt / setCategoryVisible directly, so the
    // previous objectVisibilityChanged / objectsVisibilityChanged bridges
    // are gone.
}

void SWMMVis::openTimeSeriesPlotFor(const SWMMObjectRef &ref)
{
    // Slice PT.1 — was: forward to openComparisonPlotFor (default
    // attribute only). Now: pop AttributePickerMenu first so the user
    // picks WHICH variable to plot. Used by both ObjectBrowserPanel
    // and MapToolSelect's right-click → "Plot Time Series" entry.

    using openswmmvis::plot::ObjectRef;

    // Map SWMMObjectRef kind → plot::ObjectRef::Kind.
    ObjectRef::Kind kind = ObjectRef::Kind::Unknown;
    switch (ref.objectType) {
    case SWMMObjectRef::Node:
        kind = ObjectRef::Kind::Node;
        break;
    case SWMMObjectRef::Link:
        kind = ObjectRef::Kind::Link;
        break;
    case SWMMObjectRef::Subcatchment:
        kind = ObjectRef::Kind::Subcatch;
        break;
    default:
        break;
    }
    if (kind == ObjectRef::Kind::Unknown) {
        // Non-plottable kind — fall back to the existing path which
        // shows a friendly "no plot available" tooltip via the dialog.
        openComparisonPlotFor(ref);
        return;
    }

    const auto units = UnitSystem::instance() && UnitSystem::instance()->isSI()
                           ? openswmmvis::plot::UnitSystem::SI
                           : openswmmvis::plot::UnitSystem::US;
    // Y2b-2 follow-up (amendment D-Y4): offer the run's species alongside
    // the fixed attributes — read from the layer the plot will actually
    // target (the project window's active 1D results layer).
    // V0 / R4: the run's species catalog (kind, units, 2D-only marked) and
    // node/link loads.
    openswmmvis::results::RunSpeciesCatalog catalog;
    int flowUnits = -1;
    if (auto *pw = activeProjectWindow())
        if (auto *rl = pw->activeResultsLayer()) {
            catalog = openswmmvis::ui::AttributePickerMenu::runCatalog(
                rl, pw->active2DResultsLayer());
            flowUnits = rl->flowUnits();
        }
    QMenu *menu = openswmmvis::ui::AttributePickerMenu::createForObjectKind(kind, units, this,
                                                                            catalog, flowUnits);
    if (!menu) {
        openComparisonPlotFor(ref);
        return;
    }
    // V3: the node's aquifer exchange, read from the active 2D results' file.
    if (kind == ObjectRef::Kind::Node)
        if (auto *pw = activeProjectWindow())
            openswmmvis::ui::AttributePickerMenu::appendGroundwaterExchange(
                menu, pw->active2DResultsLayer(), ref.name);

    if (auto *pw = activeProjectWindow(); pw && pw->activeResultsLayer())
        openswmmvis::ui::AttributePickerMenu::appendReportSeries(
            menu, openswmmvis::plot::SwmmOutRunLayer(pw->activeResultsLayer()),
            ObjectRef(kind, ref.name));

    menu->setTitle(tr("Plot %1 …").arg(ref.name));
    // Pop at the cursor so the menu lands on the user's pointer
    // (works for ObjectBrowserPanel right-click + MapToolSelect both).
    QAction *picked = menu->exec(QCursor::pos());
    menu->deleteLater();

    if (!picked)
        return; // user canceled

    // descriptorFrom tells fixed / species / "All attributes" apart —
    // attributeFrom would read a species action as the sentinel. An
    // INVALID descriptor is the sentinel; the handler fans out across
    // the run's full descriptor list, species included.
    openComparisonPlotForDescriptor(ref,
                                    openswmmvis::ui::AttributePickerMenu::descriptorFrom(picked));
}

void SWMMVis::openTimeSeriesPlotForOnLayer(const SWMMObjectRef &ref, SWMMResultsLayer *layer)
{
    // Same flow as openTimeSeriesPlotFor() but plots against \p layer
    // specifically (skipping the implicit first-found pick). Used by the
    // Object Browser's "Plot Time Series ▸ <layer>" submenu when more
    // than one .out is loaded.
    using openswmmvis::plot::ObjectRef;

    if (!layer) {
        openTimeSeriesPlotFor(ref);
        return;
    }

    ObjectRef::Kind kind = ObjectRef::Kind::Unknown;
    switch (ref.objectType) {
    case SWMMObjectRef::Node:
        kind = ObjectRef::Kind::Node;
        break;
    case SWMMObjectRef::Link:
        kind = ObjectRef::Kind::Link;
        break;
    case SWMMObjectRef::Subcatchment:
        kind = ObjectRef::Kind::Subcatch;
        break;
    default:
        break;
    }
    if (kind == ObjectRef::Kind::Unknown) {
        openComparisonPlotForOnLayer(ref, layer);
        return;
    }

    const auto units = UnitSystem::instance() && UnitSystem::instance()->isSI()
                           ? openswmmvis::plot::UnitSystem::SI
                           : openswmmvis::plot::UnitSystem::US;
    auto *catalogWindow = activeProjectWindow();
    QMenu *menu = openswmmvis::ui::AttributePickerMenu::createForObjectKind(
        kind, units, this,
        openswmmvis::ui::AttributePickerMenu::runCatalog(
            layer, catalogWindow ? catalogWindow->active2DResultsLayer() : nullptr),
        layer->flowUnits());
    if (!menu) {
        openComparisonPlotForOnLayer(ref, layer);
        return;
    }
    // V3: the node's aquifer exchange, read from the active 2D results' file.
    if (kind == ObjectRef::Kind::Node)
        if (auto *pw = activeProjectWindow())
            openswmmvis::ui::AttributePickerMenu::appendGroundwaterExchange(
                menu, pw->active2DResultsLayer(), ref.name);

    openswmmvis::ui::AttributePickerMenu::appendReportSeries(
        menu, openswmmvis::plot::SwmmOutRunLayer(layer), ObjectRef(kind, ref.name));

    menu->setTitle(tr("Plot %1 (%2) …").arg(ref.name, layer->name()));
    QAction *picked = menu->exec(QCursor::pos());
    menu->deleteLater();

    if (!picked)
        return;

    // Y2b-2 follow-up: descriptor dispatch — species picks route by NAME,
    // the invalid sentinel fans out (fixed set + this run's species).
    openComparisonPlotForDescriptorOnLayer(
        ref, openswmmvis::ui::AttributePickerMenu::descriptorFrom(picked), layer);
}

void SWMMVis::initializePlotDocks()
{
    // Allow dragging plots beside one another; the .ui's ForceTabbedDocks
    // otherwise confines every bottom panel to a single tab stack.
    setDockOptions(dockOptions() & ~QMainWindow::ForceTabbedDocks);
    using openswmmvis::ui::PlotDock;
    mTimeSeriesDock = new PlotDock(tr("Time Series"), QStringLiteral("dockWidgetTimeSeries"), this);
    mProfiles1DDock = new PlotDock(tr("1D Profiles"), QStringLiteral("dockWidgetProfiles1D"), this);
    mProfiles2DDock = new PlotDock(tr("2D Profiles"), QStringLiteral("dockWidgetProfiles2D"), this);
    mTerrainProfilesDock =
        new PlotDock(tr("Terrain Profiles"), QStringLiteral("dockWidgetTerrainProfiles"), this);
    for (auto *dock : {mTimeSeriesDock, mProfiles1DDock, mProfiles2DDock, mTerrainProfilesDock}) {
        addDockWidget(Qt::BottomDockWidgetArea, dock);
        if (dock != mTimeSeriesDock)
            tabifyDockWidget(mTimeSeriesDock, dock);
        dock->hide();
        connect(dock, &PlotDock::viewSelected, this,
                [this, dock](openswmmvis::ui::PlotPanelView *view) {
                    auto *owner = qobject_cast<SWMMVisProjectWindow *>(dock->contextFor(view));
                    // The cached project survives dock focus and Welcome.
                    // Compare the document actually selected in the workspace.
                    if (owner && !owner->isClosing() &&
                        ui->mdiAreaCentral->currentSubWindow() != owner)
                        ui->mdiAreaCentral->setActiveSubWindow(owner);
                });
    }
    // Use the full bottom width on first launch. Existing saved layouts are
    // restored afterwards, and users can split any of these panels again.
    for (QDockWidget *peer :
         {ui->dockWidgetSimulationStatus, ui->dockWidgetLogs,
          findChild<QDockWidget *>(QStringLiteral("dockWidgetAttributeTable"))}) {
        if (peer)
            tabifyDockWidget(mTimeSeriesDock, peer);
    }
    if (auto *table = findChild<QDockWidget *>(QStringLiteral("dockWidgetAttributeTable")))
        resizeDocks({table}, {400}, Qt::Vertical);
}

void SWMMVis::wireComparisonPlot(openswmmvis::ui::ComparisonPlotDialog *view)
{
    connect(view, &openswmmvis::ui::ComparisonPlotDialog::addFromMapToggled, this,
            [this, view](bool on) { onAddFromMapToggled(on, view); });
    connect(view, &openswmmvis::ui::PlotPanelView::closed, this, [this, view] {
        if (mPlotPickTarget == view)
            cancelPlotPick();
        if (mComparisonPlot == view)
            mComparisonPlot.clear();
        for (auto it = mProfileComparisons.begin(); it != mProfileComparisons.end(); ++it)
            if (it.value() == view)
                it.value().clear();
    });
    if (mAnimationController) {
        connect(mAnimationController, &AnimationController::currentTimeChanged, view->model(),
                &openswmmvis::plot::ComparisonPlotModel::setAnimationTime);
        view->model()->setAnimationTime(mAnimationController->currentDateTime());
    }
}

openswmmvis::ui::ComparisonPlotDialog *SWMMVis::ensureComparisonPlotDialog()
{
    // A map-pick callback supplies its explicit destination for this call only.
    if (mComparisonRouteTarget)
        return mComparisonRouteTarget;
    if (!mComparisonPlot) {
        mComparisonPlot = new openswmmvis::ui::ComparisonPlotDialog(mTimeSeriesDock);
        wireComparisonPlot(mComparisonPlot);
        mTimeSeriesDock->addView(mComparisonPlot, tr("Comparison"));
    }
    return mComparisonPlot;
}

void SWMMVis::wireTimeSeriesLayer(SWMMVisProjectWindow *owner, TimeSeriesLayer *layer)
{
    if (!owner || !layer)
        return;
    disconnect(layer, &TimeSeriesLayer::plotRequested, this, nullptr);
    disconnect(layer, &TimeSeriesLayer::useInModelRequested, this, nullptr);
    const QPointer<SWMMVisProjectWindow> project(owner);
    const QPointer<TimeSeriesLayer> source(layer);
    connect(layer, &TimeSeriesLayer::plotRequested, this,
            [this, project, source](const QStringList &ids) {
        if (!project || project->isClosing() || !source ||
            !project->canvas()->layers().contains(source))
            return;
        auto *plot = ensureComparisonPlotDialog();
        plot->addTimeSeriesLayerSeries(source, ids);
        mTimeSeriesDock->reveal(plot);
    });
    connect(layer, &TimeSeriesLayer::useInModelRequested, this,
            [this, project, source](const QString &id) {
        if (!project || project->isClosing() || !source || !source->dataset() ||
            !project->canvas()->layers().contains(source))
            return;
        auto *dialog = new openswmmvis::ui::TimeSeriesAssignmentDialog(
            project, source->dataset(), id, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->open();
    });
}

void SWMMVis::wireTimeSeriesLayers(SWMMVisProjectWindow *owner)
{
    if (!owner || !owner->canvas())
        return;
    if (!owner->findChild<QObject *>(QStringLiteral("nativeTimeSeriesUiRoutes"),
                                     Qt::FindDirectChildrenOnly)) {
        auto *context = new QObject(owner);
        context->setObjectName(QStringLiteral("nativeTimeSeriesUiRoutes"));
        const QPointer<SWMMVis> self(this);
        const QPointer<SWMMVisProjectWindow> project(owner);
        connect(owner->canvas(), &MapCanvas::layerAdded, context,
                [self, project](OpenSWMMVisLayer *base) {
            if (self && project)
                if (auto *layer = qobject_cast<TimeSeriesLayer *>(base))
                    self->wireTimeSeriesLayer(project, layer);
        });
    }
    for (auto *base : owner->canvas()->layers())
        if (auto *layer = qobject_cast<TimeSeriesLayer *>(base))
            wireTimeSeriesLayer(owner, layer);
}

openswmmvis::ui::RainfallVisualizationDialog *SWMMVis::ensureRainfallVisualizationDialog()
{
    // Find-or-create the shared dialog (same singleton-raise pattern as
    // ensureComparisonPlotDialog; FindDirectChildrenOnly keeps any future
    // nested instances out of the lookup).
    auto *dlg = findChild<openswmmvis::ui::RainfallVisualizationDialog *>(
        QString(), Qt::FindDirectChildrenOnly);
    auto *pw = activeProjectWindow();
    SWMMModelLayer *layer = pw ? pw->modelLayer() : nullptr;
    if (!dlg) {
        dlg = new openswmmvis::ui::RainfallVisualizationDialog(layer, this);
        dlg->setAttribute(Qt::WA_DeleteOnClose);
    } else if (layer) {
        dlg->setLayer(layer);
    }
    return dlg;
}

void SWMMVis::openRainfallVisualization()
{
    auto *pw = activeProjectWindow();
    if (!pw || !pw->modelLayer()) {
        onLogMessage(tr("Rainfall Visualization: open a SWMM project first."),
                     OpenSWMMVisLogMessage::LogMessageType::Warning);
        return;
    }
    auto *dlg = ensureRainfallVisualizationDialog();
    dlg->show();
    dlg->raise();
    dlg->activateWindow();
}

void SWMMVis::openRainfallVisualizationFor(const SWMMObjectRef &ref)
{
    openRainfallVisualization();
    // Re-find rather than trusting a return value: openRainfallVisualization
    // early-returns (no dialog) when no project is open.
    if (auto *dlg = findChild<openswmmvis::ui::RainfallVisualizationDialog *>(
            QString(), Qt::FindDirectChildrenOnly))
        dlg->setFocusGage(ref.name);
}

void SWMMVis::openComparisonPlotFor(const SWMMObjectRef &ref)
{
    openComparisonPlotForOnLayer(ref, nullptr);
}

void SWMMVis::openComparisonPlotForOnLayer(const SWMMObjectRef &ref, SWMMResultsLayer *preferred)
{
    auto *pw = activeProjectWindow();
    if (!pw || !pw->canvas())
        return;

    // Use the caller-supplied layer when given (Object Browser's results
    // submenu route); otherwise target the project window's ACTIVE 1D results
    // layer (chosen via the Analysis-toolbar combo or the layer-tree "Set as
    // Active Results Layer" action) rather than guessing the first one found.
    SWMMResultsLayer *resultsLayer = preferred;
    if (!resultsLayer)
        resultsLayer = pw->activeResultsLayer();
    if (!resultsLayer) {
        QMessageBox::information(
            this, tr("No active results layer"),
            tr("Pick a results layer in the Analysis toolbar's \"1D results\" "
               "selector, or run a simulation / add a SWMM Output (.out) layer."));
        return;
    }

    auto *dlg = ensureComparisonPlotDialog();

    const int runIdx = dlg->ensureRunSourceForLayer(resultsLayer);

    // Map SWMMObjectRef::ObjectType → ObjectRef::Kind + pick a default attribute.
    using PA = openswmmvis::plot::PlotAttribute;
    openswmmvis::plot::ObjectRef::Kind kind = openswmmvis::plot::ObjectRef::Kind::Unknown;
    PA defaultAttr = PA::Unknown;
    switch (ref.objectType) {
    case SWMMObjectRef::Node:
        kind = openswmmvis::plot::ObjectRef::Kind::Node;
        defaultAttr = PA::NodeDepth;
        break;
    case SWMMObjectRef::Link:
        kind = openswmmvis::plot::ObjectRef::Kind::Link;
        defaultAttr = PA::LinkFlow;
        break;
    case SWMMObjectRef::Subcatchment:
        kind = openswmmvis::plot::ObjectRef::Kind::Subcatch;
        defaultAttr = PA::SubcatchRunoff;
        break;
    default:
        // Other object kinds aren't plottable through .out.
        break;
    }

    if (kind != openswmmvis::plot::ObjectRef::Kind::Unknown && defaultAttr != PA::Unknown) {
        openswmmvis::plot::ObjectRef objRef(kind, ref.name);
        dlg->addSeries(runIdx, objRef, defaultAttr);
    }

    mTimeSeriesDock->reveal(dlg);
}

void SWMMVis::openComparisonPlotForAttribute(const SWMMObjectRef &ref,
                                             openswmmvis::plot::PlotAttribute attribute)
{
    openComparisonPlotForDescriptorOnLayer(
        ref, openswmmvis::plot::ResultDescriptor::forAttribute(attribute), nullptr);
}

void SWMMVis::openComparisonPlotForAttributeOnLayer(const SWMMObjectRef &ref,
                                                    openswmmvis::plot::PlotAttribute attribute,
                                                    SWMMResultsLayer *preferred)
{
    openComparisonPlotForDescriptorOnLayer(
        ref, openswmmvis::plot::ResultDescriptor::forAttribute(attribute), preferred);
}

void SWMMVis::openComparisonPlotForDescriptor(const SWMMObjectRef &ref,
                                              const openswmmvis::plot::ResultDescriptor &descriptor)
{
    openComparisonPlotForDescriptorOnLayer(ref, descriptor, nullptr);
}

void SWMMVis::openComparisonPlotForDescriptorOnLayer(
    const SWMMObjectRef &ref, const openswmmvis::plot::ResultDescriptor &descriptor,
    SWMMResultsLayer *preferred)
{
    auto *pw = activeProjectWindow();
    if (!pw || !pw->canvas())
        return;

    // V3: a node's aquifer exchange is read from the saved 2D results
    // (groundwater_node_exchange_cum), never from a .out. (R4 pollutant
    // loads are also keyed descriptors, but they are .out series.)
    if (openswmmvis::plot::GwNetworkExchangeSource::isExchangeDescriptor(descriptor) &&
        ref.objectType == SWMMObjectRef::Node) {
        openComparisonPlotFor2DResults(openswmmvis::plot::ObjectRef::forNode(ref.name),
                                       {descriptor});
        return;
    }

    // Honor the caller-supplied results layer when given (e.g. Object
    // Browser's "Plot Time Series ▸ <layer>" submenu); otherwise target the
    // project window's ACTIVE 1D results layer.
    SWMMResultsLayer *resultsLayer = preferred;
    if (!resultsLayer)
        resultsLayer = pw->activeResultsLayer();
    if (!resultsLayer) {
        QMessageBox::information(
            this, tr("No active results layer"),
            tr("Pick a results layer in the Analysis toolbar's \"1D results\" "
               "selector, or run a simulation / add a SWMM Output (.out) layer."));
        return;
    }

    auto *dlg = ensureComparisonPlotDialog();
    const int runIdx = dlg->ensureRunSourceForLayer(resultsLayer);

    using PA = openswmmvis::plot::PlotAttribute;
    using PKind = openswmmvis::plot::ObjectRef::Kind;
    PKind kind = PKind::Unknown;
    switch (ref.objectType) {
    case SWMMObjectRef::Node:
        kind = PKind::Node;
        break;
    case SWMMObjectRef::Link:
        kind = PKind::Link;
        break;
    case SWMMObjectRef::Subcatchment:
        kind = PKind::Subcatch;
        break;
    default:
        break;
    }
    if (kind == PKind::Unknown) {
        mTimeSeriesDock->reveal(dlg);
        return;
    }

    openswmmvis::plot::ObjectRef objRef(kind, ref.name);

    namespace reportseries = openswmmvis::plot::reportseries;
    if (!descriptor.isValid() || reportseries::isGroupKey(descriptor.variableKey)) {
        // "All attributes" sentinel — fan out across everything THIS run
        // can plot for the kind: the fixed set plus its species (Y2b-2),
        // or across one unit hydrograph group or land use.
        const openswmmvis::plot::SwmmOutRunLayer probe(resultsLayer);
        const auto all = reportseries::choicesOf(probe, objRef, descriptor.variableKey);
        QVector<QPair<openswmmvis::plot::ObjectRef, openswmmvis::plot::ResultDescriptor>> items;
        for (const auto &d : all)
            items.append({objRef, d});
        dlg->addSeriesBatch(runIdx, items);
    } else {
        dlg->addSeries(runIdx, objRef, descriptor);
    }

    mTimeSeriesDock->reveal(dlg);
}

void SWMMVis::openComparisonPlotForSystemAttribute(openswmmvis::plot::PlotAttribute attribute)
{
    if (attribute == openswmmvis::plot::PlotAttribute::Unknown)
        return;
    if (!openswmmvis::plot::isSystemAttribute(attribute))
        return;

    auto *pw = activeProjectWindow();
    if (!pw || !pw->canvas())
        return;

    // Target the active 1D results layer rather than the first one found.
    SWMMResultsLayer *resultsLayer = pw->activeResultsLayer();
    if (!resultsLayer) {
        QMessageBox::information(
            this, tr("No active results layer"),
            tr("Pick a results layer in the Analysis toolbar's \"1D results\" "
               "selector, or run a simulation / add a SWMM Output (.out) layer."));
        return;
    }

    auto *dlg = ensureComparisonPlotDialog();
    const int runIdx = dlg->ensureRunSourceForLayer(resultsLayer);
    dlg->addSeries(runIdx, openswmmvis::plot::ObjectRef::forSystem(), attribute);

    mTimeSeriesDock->reveal(dlg);
}

void SWMMVis::openComparisonPlotFor2DResults(
    const openswmmvis::plot::ObjectRef &ref,
    const QVector<openswmmvis::plot::ResultDescriptor> &descriptors)
{
    auto *pw = activeProjectWindow();
    if (!pw || descriptors.isEmpty())
        return;
    SWMM2DResultsLayer *layer = pw->active2DResultsLayer();
    if (!layer || !layer->source()) {
        QMessageBox::information(this, tr("No active 2D results layer"),
                                 tr("Pick a results layer in the Analysis toolbar's \"2D results\" "
                                    "selector (run a 2D simulation first if none are loaded)."));
        return;
    }
    auto *dlg = ensureComparisonPlotDialog();
    const int runIdx = dlg->ensureRunSourceForMeshLayer(layer);
    if (runIdx < 0) {
        QMessageBox::warning(this, tr("Mesh layer unavailable"),
                             tr("Couldn't attach the 2D mesh layer to the comparison plot."));
        return;
    }
    QVector<QPair<openswmmvis::plot::ObjectRef, openswmmvis::plot::ResultDescriptor>> items;
    for (const auto &d : descriptors)
        items.append({ref, d});
    dlg->addSeriesBatch(runIdx, items);
    mTimeSeriesDock->reveal(dlg);
}

void SWMMVis::cancelPlotPick()
{
    auto target = mPlotPickTarget;
    if (mPlotPickCanvas && mPlotPickCanvas->activeTool() == mPlotPickTool && mPlotPickTool)
        mPlotPickCanvas->setActiveTool(mPrevMapTool ? mPrevMapTool.data() : nullptr);
    if (mPlotPickTool)
        mPlotPickTool->deleteLater();
    mPlotPickTool.clear();
    mPrevMapTool.clear();
    mPlotPickTarget.clear();
    mPlotPickCanvas.clear();
    if (target)
        target->setAddFromMapChecked(false);
}

void SWMMVis::onAddFromMapToggled(bool active, openswmmvis::ui::ComparisonPlotDialog *target)
{
    if (!active) {
        if (!target || target == mPlotPickTarget)
            cancelPlotPick();
        return;
    }
    auto *pw = activeProjectWindow();
    if (!target || !target->isPlotActive() || !pw || !pw->canvas()) {
        if (target)
            target->setAddFromMapChecked(false);
        return;
    }
    if (mPlotPickTarget == target && mPlotPickTool)
        return;
    cancelPlotPick();
    auto *canvas = pw->canvas();
    mPlotPickTarget = target;
    mPlotPickCanvas = canvas;
    mPrevMapTool = canvas->activeTool();
    mPlotPickTool = new OpenSWMMVisMapToolPlotPick(canvas, this);
    if (auto *layer = pw->activeResultsLayer())
        mPlotPickTool->setSpeciesNames(layer->speciesNames());
    connect(
        mPlotPickTool, &OpenSWMMVisMapToolPlotPick::objectPicked, this,
        [this](const SWMMObjectRef &ref, const openswmmvis::plot::ResultDescriptor &descriptor) {
            if (!mPlotPickTarget)
                return;
            QScopedValueRollback<QPointer<openswmmvis::ui::ComparisonPlotDialog>> route(
                mComparisonRouteTarget, mPlotPickTarget);
            openComparisonPlotForDescriptor(ref, descriptor);
        });
    connect(mPlotPickTool, &OpenSWMMVisMapToolPlotPick::objectPickedFromLayer, this,
            [this](const SWMMObjectRef &ref, const openswmmvis::plot::ResultDescriptor &descriptor,
                   SWMMResultsLayer *layer) {
                if (!mPlotPickTarget)
                    return;
                QScopedValueRollback<QPointer<openswmmvis::ui::ComparisonPlotDialog>> route(
                    mComparisonRouteTarget, mPlotPickTarget);
                openComparisonPlotForDescriptorOnLayer(ref, descriptor, layer);
            });
    connect(mPlotPickTool, &OpenSWMMVisMapToolPlotPick::plotSystemRequested, this,
            [this](openswmmvis::plot::PlotAttribute attribute) {
                if (!mPlotPickTarget)
                    return;
                QScopedValueRollback<QPointer<openswmmvis::ui::ComparisonPlotDialog>> route(
                    mComparisonRouteTarget, mPlotPickTarget);
                openComparisonPlotForSystemAttribute(attribute);
            });
    connect(mPlotPickTool, &OpenSWMMVisMapToolPlotPick::cancelled, this, &SWMMVis::cancelPlotPick);
    connect(mPlotPickTool, &OpenSWMMVisMapToolPlotPick::timeSeriesPicked, this,
            [this](TimeSeriesLayer *layer, const QStringList &ids) {
        if (mPlotPickTarget && layer)
            mPlotPickTarget->addTimeSeriesLayerSeries(layer, ids);
    });
    canvas->setActiveTool(mPlotPickTool);
    statusBar()->showMessage(tr("Click an object on the map to plot. Esc cancels."), 5000);
}

void SWMMVis::openComparisonPlotForCells(SWMM2DResultsLayer *layer, const QVector<int> &triIdxList,
                                         const QVector<openswmmvis::plot::ResultDescriptor> &attrs)
{
    if (!layer || triIdxList.isEmpty() || attrs.isEmpty())
        return;

    auto *pw = activeProjectWindow();
    if (!pw)
        return;

    auto *dlg = ensureComparisonPlotDialog();

    const int runIdx = dlg->ensureRunSourceForMeshLayer(layer);
    if (runIdx < 0) {
        QMessageBox::warning(this, tr("Mesh layer unavailable"),
                             tr("Couldn't attach the 2D mesh layer to the comparison plot."));
        return;
    }

    // Warn on large selections (per CF.3 edge case: 500-cell threshold).
    const int total = triIdxList.size() * attrs.size();
    if (total > 500) {
        const auto choice =
            QMessageBox::question(this, tr("Many series"),
                                  tr("This will create %1 series (%2 cells × %3 attributes). "
                                     "Continue?")
                                      .arg(total)
                                      .arg(triIdxList.size())
                                      .arg(attrs.size()));
        if (choice != QMessageBox::Yes)
            return;
    }

    dlg->addCellDescriptorSeries(runIdx, triIdxList, attrs);
    mTimeSeriesDock->reveal(dlg);
}

void SWMMVis::openMeshEdgeFluxPlotFor(SWMM2DMeshLayer *mesh, int triIdx, int edgeLocal,
                                      openswmmvis::plot::PlotAttribute attr)
{
    Q_UNUSED(mesh); // triIdx/edgeLocal index the shared engine mesh; the
                    // results layer's source carries the per-edge flux feed.
    auto *pw = activeProjectWindow();
    if (!pw)
        return;

    SWMM2DResultsLayer *layer = pw->active2DResultsLayer();
    if (!layer || !layer->source()) {
        QMessageBox::information(this, tr("No active 2D results layer"),
                                 tr("Pick a results layer in the Analysis toolbar's \"2D results\" "
                                    "selector (run a 2D simulation first if none are loaded)."));
        return;
    }
    if (!layer->hasEdgeFluxData()) {
        QMessageBox::information(this, tr("Edge flow/flux unavailable"),
                                 tr("This run has no per-edge flux data. Re-run with the current "
                                    "engine to enable edge flow / flux plotting."));
        return;
    }

    auto *dlg = ensureComparisonPlotDialog();

    const int runIdx = dlg->ensureRunSourceForMeshLayer(layer);
    if (runIdx < 0) {
        QMessageBox::warning(this, tr("Mesh layer unavailable"),
                             tr("Couldn't attach the 2D mesh layer to the comparison plot."));
        return;
    }

    // Add the single requested edge series — flow Q (m³/s) or unit-width flux q
    // (m²/s) — for the picked edge; it lands on its own chart row.
    const auto edgeRef = openswmmvis::plot::ObjectRef::forMesh2DEdge(triIdx, edgeLocal);
    dlg->addSeries(runIdx, edgeRef, attr);
    mTimeSeriesDock->reveal(dlg);
}

void SWMMVis::openMeshVertexSeriesFor(SWMM2DMeshLayer *mesh, const QVector<int> &vertexIdxList,
                                      const QVector<openswmmvis::plot::PlotAttribute> &attrs)
{
    Q_UNUSED(mesh); // vertex indices reference the shared engine mesh; the
                    // results layer's source carries the depth feed.
    auto *pw = activeProjectWindow();
    if (!pw || vertexIdxList.isEmpty() || attrs.isEmpty())
        return;

    SWMM2DResultsLayer *layer = pw->active2DResultsLayer();
    if (!layer || !layer->source()) {
        QMessageBox::information(this, tr("No active 2D results layer"),
                                 tr("Pick a results layer in the Analysis toolbar's \"2D results\" "
                                    "selector before plotting vertex time series."));
        return;
    }

    auto *dlg = ensureComparisonPlotDialog();

    const int runIdx = dlg->ensureRunSourceForMeshLayer(layer);
    if (runIdx < 0) {
        QMessageBox::warning(this, tr("Mesh layer unavailable"),
                             tr("Couldn't attach the 2D mesh layer to the comparison plot."));
        return;
    }

    // Warn on large multi-selections.
    const int total = vertexIdxList.size() * attrs.size();
    if (total > 500) {
        const auto choice = QMessageBox::question(
            this, tr("Many series"),
            tr("This will create %1 series (%2 vertices × %3 attributes). Continue?")
                .arg(total)
                .arg(vertexIdxList.size())
                .arg(attrs.size()));
        if (choice != QMessageBox::Yes)
            return;
    }

    using openswmmvis::plot::ObjectRef;
    using openswmmvis::plot::ResultDescriptor;
    QVector<QPair<ObjectRef, ResultDescriptor>> items;
    for (int v : vertexIdxList)
        for (const auto attr : attrs)
            items.append({ObjectRef::forMesh2DVertex(v), ResultDescriptor::forAttribute(attr)});
    dlg->addSeriesBatch(runIdx, items);
    mTimeSeriesDock->reveal(dlg);
}

ProfilePlotDialog *SWMMVis::openProfilePlotFor(const ProfileRouter::Path &path)
{
    return openProfilePlotIn(activeProjectWindow(), path);
}

ProfilePlotDialog *SWMMVis::openProfilePlotIn(SWMMVisProjectWindow *pw,
                                              const ProfileRouter::Path &path)
{
    if (!pw)
        return nullptr;
    SWMMModelLayer *model = pw->modelLayer();
    if (!model) {
        QMessageBox::information(this, tr("No model loaded"),
                                 tr("Open a SWMM model before plotting a profile."));
        return nullptr;
    }
    if (path.nodes.size() < 2)
        return nullptr;

    auto *view = new ProfilePlotDialog(model, mAnimationController, path, pw, mProfiles1DDock);
    connect(view, &ProfilePlotDialog::plotAttributeRequested, this,
            [this, view](const SWMMObjectRef &ref,
                         const openswmmvis::plot::ResultDescriptor &descriptor) {
                openComparisonPlotOverlayForProfile(view, ref, descriptor);
            });
    connect(view, &openswmmvis::ui::PlotPanelView::closed, this, [this, view] {
        if (auto comparison = mProfileComparisons.take(view))
            mTimeSeriesDock->closeView(comparison);
    });
    const QString start = QString::fromUtf8(swmm_node_id(model->engine(), path.nodes.first()));
    const QString end = QString::fromUtf8(swmm_node_id(model->engine(), path.nodes.last()));
    view->setWindowTitle(tr("%1 → %2").arg(start, end));
    connect(view, &ProfilePlotDialog::savedProfilesRequested, pw,
            [this, pw] { showSavedProfiles(pw); });
    mProfiles1DDock->addView(view, tr("%1 — %2").arg(pw->windowTitle(), view->windowTitle()), pw);
    // The project file lists the saved profiles open, to reopen them.
    connect(view->savedBinding(), &openswmmvis::project::SavedProfileBinding::bindingChanged, pw,
            [this, pw] { updateOpenProfiles(pw); });
    connect(view, &openswmmvis::ui::PlotPanelView::closed, pw, [this, pw] {
        QTimer::singleShot(0, pw, [this, pw] { updateOpenProfiles(pw); });
    });
    updateOpenProfiles(pw);
    return view;
}

MeshProfilePlotDialog *SWMMVis::openMeshProfileDialog(const QVector<QPointF> &scenePolyline,
                                                      SWMM2DResultsLayer *results,
                                                      const QString &title,
                                                      SWMMVisProjectWindow *owner,
                                                      const ProfileSection::Definition *definition,
                                                      bool quiet)
{
    auto *pw = owner ? owner : activeProjectWindow();
    if (!pw || scenePolyline.size() < 2)
        return nullptr;
    if (definition) {
        for (auto *view : mProfiles2DDock->findChildren<MeshProfilePlotDialog *>()) {
            if (mProfiles2DDock->contextFor(view) == pw &&
                view->savedBinding()->savedId() == definition->id) {
                mProfiles2DDock->reveal(view);
                return view;
            }
        }
    }
    SWMM2DMeshLayer *mesh = nullptr;
    const bool savedMesh =
        definition && definition->primarySourceId.startsWith(QStringLiteral("mesh:"));
    QString savedMeshPath;
    if (savedMesh)
        for (const auto &source : definition->sources)
            if (source.id == definition->primarySourceId)
                savedMeshPath = source.path;
    QList<SWMM2DResultsLayer *> sources;
    if (auto *canvas = pw->canvas()) {
        for (auto *layer : canvas->layers()) {
            if (auto *candidate = qobject_cast<SWMM2DMeshLayer *>(layer); candidate && !mesh) {
                if (!savedMesh ||
                    (!savedMeshPath.isEmpty() &&
                     QFileInfo(candidate->sourcePath()).absoluteFilePath() ==
                         QFileInfo(savedMeshPath).absoluteFilePath()) ||
                    definition->primarySourceId == QStringLiteral("mesh:") + candidate->layerId())
                    mesh = candidate;
            }
            if (auto *source = qobject_cast<SWMM2DResultsLayer *>(layer))
                sources.append(source);
        }
    }
    // A saved result section must never fall back to a different authored mesh.
    if (definition && !savedMesh)
        mesh = nullptr;
    if (!mesh && !results) {
        if (!quiet)
            QMessageBox::information(
                pw, tr("No section geometry"),
                tr("Load the section's 2D results or mesh before opening it."));
        return nullptr;
    }
    auto *dlg = new MeshProfilePlotDialog(mesh, results, mAnimationController, scenePolyline, pw,
                                          mProfiles2DDock);
    dlg->setResultSources(sources);
    connect(dlg, &MeshProfilePlotDialog::savedProfilesRequested, pw,
            [this, pw] { showSavedProfiles(pw); });
    if (definition) {
        QString error;
        if (!dlg->openSaved(definition->id, &error)) {
            delete dlg;
            if (!quiet)
                QMessageBox::warning(pw, tr("Open section"), error);
            return nullptr;
        }
    }
    if (!title.isEmpty())
        dlg->setWindowTitle(title);
    const QString tabTitle = definition ? definition->title : dlg->windowTitle();
    mProfiles2DDock->addView(dlg, tr("%1 — %2").arg(pw->windowTitle(), tabTitle), pw);
    // The project file lists the saved profiles open, to reopen them.
    connect(dlg->savedBinding(), &openswmmvis::project::SavedProfileBinding::bindingChanged, pw,
            [this, pw] { updateOpenProfiles(pw); });
    connect(dlg, &openswmmvis::ui::PlotPanelView::closed, pw, [this, pw] {
        QTimer::singleShot(0, pw, [this, pw] { updateOpenProfiles(pw); });
    });
    updateOpenProfiles(pw);
    return dlg;
}

bool SWMMVis::openSavedMeshProfile(SWMMVisProjectWindow *pw, const QString &id, bool quiet)
{
    if (!pw)
        return false;
    const auto definitions =
        ProfileSectionStore::forOwner(pw)->definitions(ProfileSection::ProfileKind::Section);
    for (const auto &definition : definitions) {
        if (definition.id != id)
            continue;
        QString primaryPath;
        for (const auto &source : definition.sources)
            if (source.id == definition.primarySourceId)
                primaryPath = source.path;
        SWMM2DResultsLayer *primary = nullptr;
        if (pw->canvas() && !primaryPath.isEmpty()) {
            for (auto *layer : pw->canvas()->layers()) {
                auto *candidate = qobject_cast<SWMM2DResultsLayer *>(layer);
                if (!candidate || !candidate->source())
                    continue;
                const QString path = candidate->source()->sourcePath();
                if (!path.isEmpty() && QFileInfo(path).absoluteFilePath() ==
                                           QFileInfo(primaryPath).absoluteFilePath()) {
                    primary = candidate;
                    break;
                }
            }
        }
        const bool bedOnly = definition.primarySourceId.startsWith(QStringLiteral("mesh:"));
        if (!bedOnly && !primary) {
            if (!quiet)
                QMessageBox::information(
                    pw, tr("Section source unavailable"),
                    tr("Load the saved section’s result file before opening this section:\n%1")
                        .arg(primaryPath));
            return false;
        }
        // Never substitute another run's water levels when a saved source is unavailable.
        return openMeshProfileDialog(definition.scenePolyline, primary, definition.title, pw,
                                     &definition, quiet) != nullptr;
    }
    return false;
}

void SWMMVis::showSavedProfiles(SWMMVisProjectWindow *pw,
                                std::optional<ProfileSection::ProfileKind> kind)
{
    if (!pw || pw->isClosing())
        return;
    using openswmmvis::project::ModelProfile;
    using openswmmvis::ui::SavedProfilesDialog;
    auto *dialog = pw->findChild<SavedProfilesDialog *>(QString(), Qt::FindDirectChildrenOnly);
    if (!dialog) {
        // The model's [PROFILES], read and written live (the model may be reloaded meanwhile).
        const QPointer<SWMMVisProjectWindow> owner(pw);
        openswmmvis::project::ModelProfilesAccess model;
        model.read = [owner] {
            const SWMM_Engine engine =
                owner && owner->modelLayer() ? owner->modelLayer()->engine() : nullptr;
            return engine ? openswmmvis::project::readProfiles(engine) : QList<ModelProfile>{};
        };
        model.write = [owner](const QList<ModelProfile> &profiles, QString *error) {
            const SWMM_Engine engine =
                owner && owner->modelLayer() ? owner->modelLayer()->engine() : nullptr;
            if (!engine) {
                if (error)
                    *error = tr("The model is closed.");
                return false;
            }
            QString tag;
            openswmmvis::project::readProfiles(engine, &tag);
            if (!openswmmvis::project::writeProfiles(engine, profiles, tag, error))
                return false;
            owner->modelLayer()->markEdited();
            return true;
        };
        const QString chosenProject = pw->property("extensionRestorePath").toString();
        const QString projectFile = chosenProject.isEmpty()
                                        ? ProjectSerializer::sidecarPathFor(pw->modelFilePath())
                                        : chosenProject;
        dialog = new SavedProfilesDialog(ProfileSectionStore::forOwner(pw), model, projectFile, pw);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        const QVariant reopen = pw->property("reopenProfiles");
        dialog->setReopen(!reopen.isValid() || reopen.toBool());
        connect(dialog, &SavedProfilesDialog::openRequested, pw,
                [this, pw](const openswmmvis::project::SavedProfileEntry &entry) {
                    openSavedProfile(pw, entry);
                });
        connect(dialog, &SavedProfilesDialog::reopenChanged, pw, [pw](bool on) {
            pw->setProperty("reopenProfiles", on);
            pw->setHasChanges(true);
        });
    }
    dialog->showKind(kind);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

bool SWMMVis::openSavedProfile(SWMMVisProjectWindow *pw,
                               const openswmmvis::project::SavedProfileEntry &entry, bool quiet)
{
    if (!pw || pw->isClosing())
        return false;
    if (entry.kind == ProfileSection::ProfileKind::Section)
        return openSavedMeshProfile(pw, entry.definitionId, quiet);
    const auto refuse = [&](const QString &why) {
        const QString text = tr("The profile %1 cannot be plotted: %2").arg(entry.name, why);
        if (quiet) // a reopen at project open reports in the log, not in a message box
            onLogMessage(text, OpenSWMMVisLogMessage::LogMessageType::Warning);
        else
            QMessageBox::warning(pw, tr("Saved profiles"), text);
        return false;
    };
    const SWMM_Engine engine = pw->modelLayer() ? pw->modelLayer()->engine() : nullptr;
    if (!engine)
        return refuse(tr("the model is closed."));
    if (!entry.definitionId.isEmpty()) {
        for (auto *view : mProfiles1DDock->findChildren<ProfilePlotDialog *>()) {
            if (mProfiles1DDock->contextFor(view) == pw &&
                view->savedBinding()->savedId() == entry.definitionId) {
                mProfiles1DDock->reveal(view);
                return true;
            }
        }
    }
    ProfileRouter::Path path;
    QString error;
    if (!openswmmvis::project::profilePath(engine, entry.links, &path.nodes, &path.linkIds,
                                           &error))
        return refuse(error);
    auto *view = openProfilePlotIn(pw, path);
    if (!view)
        return false;
    if (entry.definitionId.isEmpty()) {
        view->setWindowTitle(entry.name); // only in the model: opens unsaved, under its name
        return true;
    }
    if (!view->openSaved(entry.definitionId, &error)) {
        mProfiles1DDock->closeView(view);
        return refuse(error);
    }
    return true;
}

void SWMMVis::updateOpenProfiles(SWMMVisProjectWindow *pw)
{
    if (!pw || pw->isClosing())
        return;
    QStringList open;
    for (auto *dock : {mProfiles1DDock, mProfiles2DDock}) {
        QTabWidget *tabs = dock ? dock->tabs() : nullptr;
        for (int i = 0; tabs && i < tabs->count(); ++i) {
            auto *view = qobject_cast<openswmmvis::ui::PlotPanelView *>(tabs->widget(i));
            if (!view || dock->contextFor(view) != pw)
                continue;
            const openswmmvis::project::SavedProfileBinding *binding = nullptr;
            if (auto *network = qobject_cast<ProfilePlotDialog *>(view))
                binding = network->savedBinding();
            else if (auto *section = qobject_cast<MeshProfilePlotDialog *>(view))
                binding = section->savedBinding();
            if (binding && binding->isSaved() && !open.contains(binding->savedId()))
                open.append(binding->savedId());
        }
    }
    // A section still waiting for its source stays listed.
    const QStringList waiting = pw->property("openProfilesPending").toStringList();
    for (const QString &id : waiting)
        if (!open.contains(id))
            open.append(id);
    pw->setProperty("openProfiles", open);
}

void SWMMVis::reopenProfiles(SWMMVisProjectWindow *pw)
{
    if (!pw || pw->isClosing())
        return;
    const QVariant reopen = pw->property("reopenProfiles");
    const QStringList ids = pw->property("openProfiles").toStringList();
    auto *store = ProfileSectionStore::forOwner(pw, false);
    if ((reopen.isValid() && !reopen.toBool()) || ids.isEmpty() || !store)
        return;
    const auto entries = openswmmvis::project::savedProfileEntries(store->definitions(), {});
    QStringList waiting;
    for (const QString &id : ids) {
        const auto it = std::find_if(entries.cbegin(), entries.cend(),
                                     [&id](const auto &entry) { return entry.definitionId == id; });
        if (it == entries.cend())
            continue; // deleted since the project was saved
        if (!openSavedProfile(pw, *it, /*quiet=*/true) &&
            it->kind == ProfileSection::ProfileKind::Section)
            waiting.append(id);
    }
    pw->setProperty("openProfilesPending", waiting);
    updateOpenProfiles(pw);
    if (waiting.isEmpty() || !pw->canvas())
        return;
    // A section waits for its result file or mesh, which may load after the project file is read.
    auto *waiter = new QObject(pw);
    connect(pw->canvas(), &MapCanvas::layerAdded, waiter,
            [this, pw, waiter](OpenSWMMVisLayer *layer) {
                if (!qobject_cast<SWMM2DResultsLayer *>(layer) &&
                    !qobject_cast<SWMM2DMeshLayer *>(layer))
                    return;
                const QStringList before = pw->property("openProfilesPending").toStringList();
                QStringList left = before;
                for (const QString &id : before)
                    if (openSavedMeshProfile(pw, id, /*quiet=*/true))
                        left.removeAll(id);
                pw->setProperty("openProfilesPending", left);
                updateOpenProfiles(pw);
                if (left.isEmpty())
                    waiter->deleteLater();
            });
}

void SWMMVis::openMeshProfilePlotFor(const QVector<QPointF> &scenePolyline)
{
    // Slice US.A1 — Analysis variant: ground + animated depth + envelope from
    // the user's chosen active 2D results layer.
    auto *pw = activeProjectWindow();
    openMeshProfileDialog(scenePolyline, pw ? pw->active2DResultsLayer() : nullptr,
                          tr("2D Mesh Profile"));
}

void SWMMVis::openMeshBedProfilePlotFor(const QVector<QPointF> &scenePolyline)
{
    // Slice US.A1 — mesh-toolbar variant: bed/terrain only (no water surface).
    // The sampler + plot widget already render a ground-only profile when
    // results is null.
    openMeshProfileDialog(scenePolyline, /*results=*/nullptr, tr("2D Mesh Bed Profile"));
}

SWMMResultsLayer *SWMMVis::findOrCreateResultsLayer(SWMMVisProjectWindow *pw,
                                                    const QString &outPath, const QString &rptPath)
{
    if (!pw || !pw->canvas() || !pw->modelLayer())
        return nullptr;
    // Reuse any existing layer pointing at this .out (typical case: same
    // model re-run — the overwrite-confirm path already closed its handle).
    const QString outCanon = QFileInfo(outPath).absoluteFilePath();
    for (OpenSWMMVisLayer *l : pw->canvas()->layers()) {
        if (auto *existing = qobject_cast<SWMMResultsLayer *>(l)) {
            if (QFileInfo(existing->resultsFilePath()).absoluteFilePath() == outCanon) {
                existing->setReportFilePath(rptPath);
                existing->setStaleReason({}); // this run replaces the out-of-date results (D9)
                return existing;
            }
        }
    }
    auto *rl = new SWMMResultsLayer(outPath, pw->modelLayer());
    rl->setName(QFileInfo(outPath).fileName());
    rl->setReportFilePath(rptPath);
    pw->canvas()->addLayer(rl, true);
    return rl;
}

void SWMMVis::tickLive1DResults(int jobId, SWMMVisProjectWindow *pw, const QString &outPath,
                                const QString &rptPath, const QUuid &operationId)
{
    const auto capturedAttempt = operationId.isNull() ? mLatestRunAttempts.value(jobId) : operationId;
    const QPointer<SWMMVis> self(this);
    const QPointer<SWMMVisProjectWindow> owner(pw);
    const auto current = [&] {
        return self && owner && !owner->isClosing() && runAttemptCurrent(jobId, capturedAttempt);
    };
    if (!current())
        return;
    QPointer<SWMMResultsLayer> rl = mLive1DLayers.value(jobId);
    const bool hadData = rl && rl->totalTimeSteps() > 0;

    if (!rl) {
        // First sight of this job: open live. Silently retried next tick
        // while the engine has not flushed the header yet.
        rl = findOrCreateResultsLayer(pw, outPath, rptPath);
        if (!rl || !current())
            return;
        if (rl->isLive()) {
            mLive1DLayers.insert(jobId, rl); // opened by an earlier tick
        } else {
            QList<QString> errs;
            if (!rl->openResultsLive(errs))
                return;
            if (!rl || !current())
                return;
            mLive1DLayers.insert(jobId, rl);
        }
    } else {
        rl->refreshLive();
        if (!rl || !current())
            return;
    }

    // Promote once the file carries data: color ramp, active 1D layer,
    // animation primary — the same promotion the finish handler does, just
    // earlier, so the map/animation/plots follow the run.
    if (!hadData && rl->totalTimeSteps() > 0) {
        rl->autoStretchColorRamp();
        if (!rl || !current())
            return;
        pw->setActiveResultsLayer(rl);
        if (!rl || !current())
            return;
        if (pw == activeProjectWindow())
            mAnimationController->setPrimaryLayer(rl);
    }
}

void SWMMVis::onPlotProfileTriggered()
{
    // Analysis "Plot Profile" = the network (pipe HGL) profile. The 2D
    // surface profile is its own action (actionPlotProfile2D) — the two
    // used to share this button through a dropdown override.
    auto *pw = activeProjectWindow();
    if (!pw)
        return;
    if (!pw->hasModelLayer()) {
        QMessageBox::information(this, tr("No network"),
                                 tr("Load a SWMM network before plotting a profile."));
        if (ui->actionPlotProfile)
            ui->actionPlotProfile->setChecked(false);
        return;
    }
    pw->activateSelectProfileTool();
}

void SWMMVis::openComparisonPlotOverlayForProfile(
    ProfilePlotDialog *profileDlg, const SWMMObjectRef &ref,
    const openswmmvis::plot::ResultDescriptor &descriptor)
{
    if (!profileDlg)
        return;
    auto *pw = profileDlg->projectWindow();
    if (!pw || !pw->canvas())
        return;

    SWMMResultsLayer *resultsLayer = pw->activeResultsLayer();
    if (!resultsLayer) {
        QMessageBox::information(
            profileDlg, tr("No active results layer"),
            tr("Pick a results layer in the Analysis toolbar's \"1D results\" "
               "selector, or run a simulation / add a SWMM Output (.out) layer."));
        return;
    }

    auto *dlg = mProfileComparisons.value(profileDlg).data();
    if (!dlg) {
        dlg = new openswmmvis::ui::ComparisonPlotDialog(mTimeSeriesDock);
        dlg->setObjectName(QStringLiteral("ComparisonPlotDialogProfileOverlay"));
        dlg->setWindowTitle(profileDlg->windowTitle());
        mProfileComparisons.insert(profileDlg, dlg);
        wireComparisonPlot(dlg);
        mTimeSeriesDock->addView(
            dlg, tr("%1 — %2").arg(pw->windowTitle(), profileDlg->windowTitle()), pw);
    }
    const int runIdx = dlg->ensureRunSourceForLayer(resultsLayer);

    using PKind = openswmmvis::plot::ObjectRef::Kind;
    PKind kind = PKind::Unknown;
    switch (ref.objectType) {
    case SWMMObjectRef::Node:
        kind = PKind::Node;
        break;
    case SWMMObjectRef::Link:
        kind = PKind::Link;
        break;
    case SWMMObjectRef::Subcatchment:
        kind = PKind::Subcatch;
        break;
    default:
        break;
    }
    if (kind == PKind::Unknown) {
        mTimeSeriesDock->reveal(dlg);
        return;
    }

    openswmmvis::plot::ObjectRef objRef(kind, ref.name);

    namespace reportseries = openswmmvis::plot::reportseries;
    if (!descriptor.isValid() || reportseries::isGroupKey(descriptor.variableKey)) {
        // "All attributes" sentinel — fan out across everything THIS run
        // can plot for the kind: the fixed set plus its species (Y2b-2),
        // or across one unit hydrograph group or land use.
        const openswmmvis::plot::SwmmOutRunLayer probe(resultsLayer);
        const auto all = reportseries::choicesOf(probe, objRef, descriptor.variableKey);
        QVector<QPair<openswmmvis::plot::ObjectRef, openswmmvis::plot::ResultDescriptor>> items;
        for (const auto &d : all)
            items.append({objRef, d});
        dlg->addSeriesBatch(runIdx, items);
    } else {
        dlg->addSeries(runIdx, objRef, descriptor);
    }

    mTimeSeriesDock->reveal(dlg);
}

// ---------------------------------------------------------------------------
// Editable feature layers — host wiring
// (MESH_DIALOG_TABS_AND_FEATURE_LAYERS_PLAN_2026-09-07 §5.1, §6.2)
//
// The feature stack is layer + store + commands + tools + panel; none of it
// knows where the project keeps its GeoPackage, because only the main window
// does. This is the seam: it owns the path, constructs the dock, and points
// the tools at whichever layer the panel has selected.
// ---------------------------------------------------------------------------

QString SWMMVis::featureGpkgPathFor(SWMMVisProjectWindow *pw) const
{
    if (!pw || !pw->modelLayer())
        return {};
    const QString inp = pw->modelLayer()->modelFilePath();
    if (inp.isEmpty())
        return {}; // unsaved project — PLAN §9 Q5 refuses rather than
                   // scattering an orphan .gpkg in a temp directory
    const QFileInfo fi(inp);
    return fi.absoluteDir().filePath(fi.completeBaseName() + QStringLiteral(".features.gpkg"));
}

void SWMMVis::initializeFeatureLayerDockWidget()
{
    mFeatureLayerPanel = new openswmmvis::ui::FeatureLayerPanel(this);

    mFeatureDock = new QDockWidget(tr("Features"), this);
    mFeatureDock->setObjectName(QStringLiteral("dockWidgetFeatures"));
    mFeatureDock->setWidget(mFeatureLayerPanel);
    addDockWidget(Qt::RightDockWidgetArea, mFeatureDock);
    if (mPropertiesPanel) {
        tabifyDockWidget(mPropertiesPanel, mFeatureDock);
        mPropertiesPanel->raise();
    }

    // The panel never acts on the project itself — it asks. The host owns
    // the GeoPackage path, so creation, import and export land here.
    connect(mFeatureLayerPanel, &openswmmvis::ui::FeatureLayerPanel::newLayerRequested, this,
            &SWMMVis::onNewFeatureLayer);
    // The dock's Export… is the layer tree's Export… on that layer (§8).
    connect(mFeatureLayerPanel, &openswmmvis::ui::FeatureLayerPanel::exportRequested, this,
            [this](FeatureLayer *layer) {
                if (!layer)
                    return;
                openswmmvis::ui::LayerExportTarget t;
                t.kind = openswmmvis::ui::LayerExportTarget::Kind::VectorLayer;
                t.layer = layer;
                onExportLayerRequested(t);
            });
    connect(mFeatureLayerPanel, &openswmmvis::ui::FeatureLayerPanel::message, this,
            [this](const QString &text) {
                if (statusBar())
                    statusBar()->showMessage(text, 6000);
            });
    // Selecting a layer in the panel re-aims every drawing tool at it, so
    // the tools never need to know about the panel.
    connect(mFeatureLayerPanel, &openswmmvis::ui::FeatureLayerPanel::activeLayerChanged, this,
            [this](FeatureLayer *layer) {
                retargetFeatureTools(activeProjectWindow(), layer);
                // A layer switch changes which session is current, so the
                // Edit Mode latch and the session-only actions must follow.
                if (layer)
                    connect(layer, &FeatureLayer::editingChanged, this,
                            &SWMMVis::syncFeatureEditState, Qt::UniqueConnection);
                syncFeatureEditState();
            });
}

void SWMMVis::retargetFeatureTools(SWMMVisProjectWindow *pw, FeatureLayer *layer)
{
    if (!pw)
        return;
    // Tools are parented to the project window (one canvas each), so a
    // direct-children lookup finds this window's instances and no other's.
    const auto aim = [pw, layer](auto *tool) {
        if (tool)
            tool->setTargetLayer(layer);
    };
    aim(pw->findChild<OpenSWMMVisMapToolDrawPoint *>(QString(), Qt::FindDirectChildrenOnly));
    aim(pw->findChild<OpenSWMMVisMapToolDrawLine *>(QString(), Qt::FindDirectChildrenOnly));
    aim(pw->findChild<OpenSWMMVisMapToolDrawPolygon *>(QString(), Qt::FindDirectChildrenOnly));
    aim(pw->findChild<OpenSWMMVisMapToolAddPart *>(QString(), Qt::FindDirectChildrenOnly));
    aim(pw->findChild<OpenSWMMVisMapToolAddHole *>(QString(), Qt::FindDirectChildrenOnly));
    aim(pw->findChild<OpenSWMMVisMapToolEditFeatureVertex *>(QString(),
                                                             Qt::FindDirectChildrenOnly));
    aim(pw->findChild<OpenSWMMVisMapToolMoveFeature *>(QString(), Qt::FindDirectChildrenOnly));
}

void SWMMVis::mirrorActiveTool(SWMMVisProjectWindow *pw, OpenSWMMVisMapTool *tool)
{
    const QHash<OpenSWMMVisMapTool *, QString> keys = pw->toolActionKeys();
    // Uncheck all tool actions, then check the active one. Block each action's signals: this
    // only MIRRORS the active tool into the checked state. The actions' toggled handlers
    // re-activate a tool (see actPick2DCells / Select handlers in initializeMenus), so an
    // unguarded setChecked() emits toggled → activates a tool → emits activeToolChanged →
    // mirrors again → recurses until the stack overflows (crash loading 2D models, which
    // activate the Pick-2D-Cells tool on load).
    for (const QString &name : keys.values())
        if (auto *act = findChild<QAction *>(name)) {
            // A tool action is hooked once it is mirrored; the feature tools join once made.
            connect(act, &QAction::toggled, this, &SWMMVis::keepActiveToolChecked,
                    Qt::UniqueConnection);
            QSignalBlocker b(act);
            act->setChecked(false);
        }
    QAction *current = nullptr;
    if (tool) {
        const QString name = keys.value(tool);
        if (!name.isEmpty())
            if (auto *act = findChild<QAction *>(name)) {
                QSignalBlocker b(act);
                act->setChecked(true);
                current = act;
            }
    }
    // The blocked signals do not reach the map tool wheel's hub: tell it here.
    if (mMapTools)
        mMapTools->setCurrentTool(current);
}

void SWMMVis::keepActiveToolChecked(bool checked)
{
    auto *act = qobject_cast<QAction *>(sender());
    SWMMVisProjectWindow *pw = activeProjectWindow();
    if (checked || !act || !pw)
        return;
    // Re-checked with signals blocked, as the mirror checks; the ribbon faces and the wheel
    // items follow through the action's ActionChanged event. (toolActionKeys() keeps null
    // keys for tools not made yet: a null tool names no action.)
    OpenSWMMVisMapTool *held = pw->canvas()->activeTool();
    if (held && pw->toolActionKeys().value(held) == act->objectName()) {
        QSignalBlocker b(act);
        act->setChecked(true);
    }
}

void SWMMVis::onNewFeatureLayer()
{
    auto *pw = activeProjectWindow();
    if (!pw || !pw->canvas()) {
        QMessageBox::information(this, tr("New Feature Layer"), tr("Open a project first."));
        return;
    }

    const QString gpkg = featureGpkgPathFor(pw);
    if (gpkg.isEmpty()) {
        // PLAN §9 Q5 — refuse until the project has a file, so the layer's
        // .oswp record can store a path relative to something real.
        QMessageBox::information(this, tr("New Feature Layer"),
                                 tr("Save the project before adding a feature layer.\n\n"
                                    "Drawn features are stored in a GeoPackage beside the model "
                                    "file, which does not exist yet."));
        return;
    }

    openswmmvis::ui::NewFeatureLayerDialog dlg(pw->canvas(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;

    QString err;
    if (!openswmmvis::feature::FeatureStore::ensureGeoPackage(gpkg, &err)) {
        QMessageBox::warning(this, tr("New Feature Layer"),
                             tr("Could not create \"%1\":\n%2").arg(gpkg, err));
        return;
    }

    FeatureLayer *layer =
        FeatureLayer::create(gpkg, dlg.layerName(), dlg.geometryType(), dlg.zPolicy(), dlg.schema(),
                             dlg.srsWkt(), dlg.role(), &err, nullptr);
    if (!layer) {
        QMessageBox::warning(this, tr("New Feature Layer"),
                             tr("Could not create the layer:\n%1").arg(err));
        return;
    }

    pw->canvas()->addLayer(layer);
    if (mFeatureLayerPanel) {
        mFeatureLayerPanel->refreshLayerList();
        mFeatureLayerPanel->selectLayer(layer);
    }
    if (mFeatureDock) {
        mFeatureDock->show();
        mFeatureDock->raise();
    }
    if (statusBar())
        statusBar()->showMessage(tr("Added feature layer \"%1\".").arg(layer->name()), 6000);
}

FeatureLayer *SWMMVis::beginMeshSizeZoneDrawing(SWMMVisProjectWindow *pw, double sizeM)
{
    using namespace openswmmvis::feature;
    if (!pw || !pw->canvas() || !pw->modelLayer())
        return nullptr;
    const QString gpkg = featureGpkgPathFor(pw);
    if (gpkg.isEmpty()) {
        QMessageBox::information(this, tr("Draw Size Zone"),
                                 tr("Save the project before drawing a size zone.\n\n"
                                    "Drawn features are stored in a GeoPackage beside the model "
                                    "file, which does not exist yet."));
        return nullptr;
    }
    FeatureLayer *layer = nullptr;
    for (auto *L : pw->canvas()->layers())
        if (auto *fl = qobject_cast<FeatureLayer *>(L);
            fl && fl->role() == FeatureLayerRole::SizeZone && fl->isEditable() &&
            fl->schema().field(QStringLiteral("max_size"))) {
            layer = fl;
            break;
        }
    QString err;
    if (!layer) {
        const SpatialReferenceSystem *srs = pw->canvas()->canvasSRS();
        if (!FeatureStore::ensureGeoPackage(gpkg, &err) ||
            !(layer = FeatureLayer::create(gpkg, tr("Mesh size zones"), GeometryType::Polygon,
                                           ZPolicy{},
                                           featureLayerRoleTemplate(FeatureLayerRole::SizeZone),
                                           srs ? srs->toWkt() : QString(),
                                           FeatureLayerRole::SizeZone, &err, nullptr))) {
            QMessageBox::warning(this, tr("Draw Size Zone"),
                                 tr("Could not create the size zone layer:\n%1").arg(err));
            return nullptr;
        }
        pw->canvas()->addLayer(layer);
        if (mFeatureLayerPanel)
            mFeatureLayerPanel->refreshLayerList();
    }
    // New polygons take the size asked for. Feature sizes are in map (mesh) units, as region
    // sizes are.
    FieldDef sizeField = *layer->schema().field(QStringLiteral("max_size"));
    const auto *modelSRS = pw->modelLayer()->srs();
    const auto unit = modelSRS ? modelSRS->planarLinearUnit()
                               : SpatialReferenceSystem::LinearUnitInfo{};
    sizeField.defaultValue = sizeM / (unit.usable ? unit.metresPerUnit : 1.0);
    if (!layer->setFieldMetadata(sizeField.name, sizeField, &err)) {
        QMessageBox::warning(this, tr("Draw Size Zone"),
                             tr("Could not set the zone size:\n%1").arg(err));
        return nullptr;
    }
    // The mesh recipe uses the layer as a size zone, each polygon with its own size.
    QJsonObject options = pw->meshGenerationOptions();
    QJsonArray recipe;
    for (const auto &value : options.value(QStringLiteral("layers")).toArray())
        if (value.toObject().value(QStringLiteral("source")).toString() != layer->layerId())
            recipe.append(value);
    recipe.append(QJsonObject{{QStringLiteral("source"), layer->layerId()},
                              {QStringLiteral("use"), QStringLiteral("size_zone")}});
    options[QStringLiteral("layers")] = recipe;
    pw->setMeshGenerationOptions(options);
    pw->setHasChanges(true);

    if (mFeatureLayerPanel)
        mFeatureLayerPanel->selectLayer(layer);
    if (mFeatureDock) {
        mFeatureDock->show();
        mFeatureDock->raise();
    }
    layer->setEditing(true);
    syncFeatureEditState();
    if (auto *draw = findChild<QAction *>(QStringLiteral("actionFeatureDrawPolygon")))
        draw->trigger();
    if (statusBar())
        statusBar()->showMessage(
            tr("Draw the size zone: double-click or Enter closes it, Esc cancels."), 10000);
    return layer;
}

void SWMMVis::openMeshPanel(SWMMVisProjectWindow *pw)
{
    if (mMeshPanel && mMeshPanel->projectWindow() == pw) {
        mMeshDock->show();
        mMeshDock->raise();
        return;
    }
    closeMeshPanel();
    if (!mMeshDock) {
        mMeshDock = new QDockWidget(tr("Generate 2D Mesh"), this);
        mMeshDock->setObjectName(QStringLiteral("meshGenerationDock"));
        mMeshDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
        // The panel's own Close button closes it (and saves); no title-bar close that would
        // only hide it.
        mMeshDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
        addDockWidget(Qt::RightDockWidgetArea, mMeshDock);
    }
    auto *panel = new MeshGenerationDialog(pw, mMeshDock);
    panel->setWindowFlags(Qt::Widget);
    mMeshPanel = panel;
    mMeshDock->setWidget(panel);
    panel->show();
    connect(panel, &MeshGenerationDialog::meshApplied, this, [this, pw] {
        onLogMessage(tr("2D mesh generated and applied."));
        // Creating a mesh is what activates the 2D module. The SimulationOptionsDialog
        // persists the same flag under this key; writing it here means the next open of that
        // dialog sees the module already checked.
        if (auto *ml = pw->modelLayer()) {
            QSettings s;
            s.setValue(
                QStringLiteral("SWMMVis/Project/%1/Module2DEnabled").arg(ml->modelFilePath()), true);
        }
    });
    connect(panel, &MeshGenerationDialog::drawZoneRequested, this, [this, pw, panel](double sizeM) {
        if (FeatureLayer *layer = beginMeshSizeZoneDrawing(pw, sizeM))
            panel->useAsSizeZone(layer->layerId());
    });
    // Close (or Esc while floating) ends the panel; reject() has saved the settings.
    connect(panel, &QDialog::finished, this, [this, panel] {
        if (mMeshPanel == panel)
            closeMeshPanel();
    });
    // Its project closing ends it too.
    connect(pw, &SWMMVisProjectWindow::aboutToClose, panel, [this, panel] {
        if (mMeshPanel == panel)
            closeMeshPanel();
    });
    mMeshDock->resize(std::max(mMeshDock->width(), 560), mMeshDock->height());
    mMeshDock->show();
    mMeshDock->raise();
}

void SWMMVis::closeMeshPanel()
{
    MeshGenerationDialog *panel = mMeshPanel.data();
    mMeshPanel = nullptr;
    if (panel) {
        // reject() saves the settings and cancels a run; finished() then finds no panel.
        if (panel->result() == 0 && !panel->isHidden())
            panel->reject();
        panel->deleteLater();
    }
    if (mMeshDock)
        mMeshDock->hide();
}

void SWMMVis::initializeFeatureLayerActions()
{
    // One tool instance per project window, created on first use and
    // parented to that window so it dies with it. Returning the existing
    // one keeps a tool's in-progress rubber band across tab switches.
    const auto toolFor = [](SWMMVisProjectWindow *pw, auto tag) {
        using T = typename decltype(tag)::type;
        if (auto *existing = pw->findChild<T *>(QString(), Qt::FindDirectChildrenOnly))
            return existing;
        return new T(pw->canvas(), pw);
    };

    // Every feature action does the same three things: make sure this
    // window has the tool, aim it at the panel's current layer, and make
    // it current. drawRejected explains a refused hole in the status bar —
    // the tools cannot show UI themselves.
    const auto activate = [this, toolFor](auto tag) {
        auto *pw = activeProjectWindow();
        if (!pw || !pw->canvas())
            return;
        auto *tool = toolFor(pw, tag);
        if (mFeatureLayerPanel)
            tool->setTargetLayer(mFeatureLayerPanel->activeLayer());
        pw->canvas()->setActiveTool(tool);
    };

    struct ToolAction {
        const char *name;
        std::function<void()> run;
    };
    const ToolAction kToolActions[] = {
        {"actionFeatureDrawPoint",
         [activate] { activate(std::type_identity<OpenSWMMVisMapToolDrawPoint>{}); }},
        {"actionFeatureDrawLine",
         [activate] { activate(std::type_identity<OpenSWMMVisMapToolDrawLine>{}); }},
        {"actionFeatureDrawPolygon",
         [activate] { activate(std::type_identity<OpenSWMMVisMapToolDrawPolygon>{}); }},
        {"actionFeatureAddPart",
         [activate] { activate(std::type_identity<OpenSWMMVisMapToolAddPart>{}); }},
        {"actionFeatureAddHole",
         [activate] { activate(std::type_identity<OpenSWMMVisMapToolAddHole>{}); }},
        {"actionFeatureEditVertex",
         [activate] { activate(std::type_identity<OpenSWMMVisMapToolEditFeatureVertex>{}); }},
        {"actionFeatureMove",
         [activate] { activate(std::type_identity<OpenSWMMVisMapToolMoveFeature>{}); }},
    };

    // No icon is assigned here on purpose. registerActions() runs a
    // theme-aware sweep that gives every catalog-registered action the icon
    // named by its catalog row, and it runs AFTER initializeSettings() has
    // applied the color scheme. Constructing an icon now — before the theme
    // exists — is not merely redundant: IconFactory memoizes per
    // (alias, scheme, mode), so an early call caches the wrong entry. Every
    // other in-code action here (actionMeshAssignFromRaster and friends) is
    // built icon-less for the same reason.
    static constexpr struct {
        const char *name;
        const char *text;
        const char *tip;
    } kSpecs[] = {
        {"actionNewFeatureLayer", QT_TR_NOOP("&New Feature Layer…"),
         QT_TR_NOOP("Create an editable layer in the project GeoPackage for "
                    "breaklines, domain outlines, quad regions or any other "
                    "geometry you want to draw.")},
        {"actionFeatureEditMode", QT_TR_NOOP("&Edit Mode"),
         QT_TR_NOOP("Open an edit session on the selected feature layer.\n\n"
                    "Until this is on, the drawing tools and the attribute "
                    "grid are inert, so a stray click cannot move a breakline "
                    "you only meant to look at.")},
        {"actionFeatureDelete", QT_TR_NOOP("&Delete Feature"),
         QT_TR_NOOP("Delete the selected features. Undoable — the features "
                    "come back with their original ids and attributes.")},
        {"actionFeatureDrawPoint", QT_TR_NOOP("Draw &Point"),
         QT_TR_NOOP("Add a point to the selected feature layer.")},
        {"actionFeatureDrawLine", QT_TR_NOOP("Draw &Line"),
         QT_TR_NOOP("Draw a line. Right-click removes the last vertex, "
                    "double-click or Enter finishes, Esc cancels.")},
        {"actionFeatureDrawPolygon", QT_TR_NOOP("Draw Pol&ygon"),
         QT_TR_NOOP("Draw a polygon. Right-click removes the last vertex, "
                    "double-click or Enter closes it, Esc cancels.")},
        {"actionFeatureAddPart", QT_TR_NOOP("Add P&art"),
         QT_TR_NOOP("Add another part to the selected multi-part feature.")},
        {"actionFeatureAddHole", QT_TR_NOOP("Add &Hole"),
         QT_TR_NOOP("Cut a hole in the selected polygon. The hole must lie "
                    "inside it and not overlap another hole.")},
        {"actionFeatureEditVertex", QT_TR_NOOP("Edit &Vertices"),
         QT_TR_NOOP("Move, insert or delete vertices on the selected feature.")},
        {"actionFeatureMove", QT_TR_NOOP("&Move Feature"),
         QT_TR_NOOP("Drag the selected feature to a new position.")},
    };

    for (const auto &spec : kSpecs) {
        auto *act = new QAction(tr(spec.text), this);
        act->setObjectName(QString::fromLatin1(spec.name));
        act->setToolTip(tr(spec.tip));
        // The drawing tools are modal like every other map tool, and Edit
        // Mode is a latch, so both are checkable. Creating a layer and
        // deleting a selection are one-shot commands and are not.
        const bool oneShot = qstrcmp(spec.name, "actionNewFeatureLayer") == 0 ||
                             qstrcmp(spec.name, "actionFeatureDelete") == 0;
        act->setCheckable(!oneShot);
    }

    if (auto *act = findChild<QAction *>(QStringLiteral("actionNewFeatureLayer")))
        connect(act, &QAction::triggered, this, &SWMMVis::onNewFeatureLayer);

    for (const ToolAction &ta : kToolActions)
        if (auto *act = findChild<QAction *>(QString::fromLatin1(ta.name)))
            connect(act, &QAction::triggered, this, ta.run);

    // Edit Mode latches the session on the panel's current layer. The layer
    // owns the flag (the panel, the grid and the tools all read it there),
    // so this only asks — syncFeatureEditState() below reflects the answer
    // back into the checkbox, which keeps them honest if the layer refuses.
    if (auto *act = findChild<QAction *>(QStringLiteral("actionFeatureEditMode")))
        connect(act, &QAction::toggled, this, [this](bool on) {
            if (!mFeatureLayerPanel)
                return;
            if (FeatureLayer *l = mFeatureLayerPanel->activeLayer())
                l->setEditing(on);
            syncFeatureEditState();
        });

    if (auto *act = findChild<QAction *>(QStringLiteral("actionFeatureDelete")))
        connect(act, &QAction::triggered, this, &SWMMVis::onDeleteSelectedFeatures);

    syncFeatureEditState();
}

void SWMMVis::onDeleteSelectedFeatures()
{
    auto *pw = activeProjectWindow();
    if (!pw || !pw->canvas() || !mFeatureLayerPanel)
        return;
    FeatureLayer *layer = mFeatureLayerPanel->activeLayer();
    if (!layer || !layer->isEditing())
        return;

    // Map selection lives on the layer: the ordinary Select tool already
    // calls setSelectedFeatureIds on any GISVectorLayer, and a FeatureLayer
    // is one — so map picks and attribute-grid picks arrive by the same road.
    const QSet<long long> sel = layer->selectedFeatureIds();
    if (sel.isEmpty()) {
        if (statusBar())
            statusBar()->showMessage(tr("Select one or more features to delete."), 4000);
        return;
    }

    QVector<openswmmvis::feature::FeatureId> ids;
    ids.reserve(sel.size());
    for (long long id : sel)
        ids.append(static_cast<openswmmvis::feature::FeatureId>(id));
    // Deterministic order so the undo text and the store's delete sequence
    // do not depend on QSet's hash order.
    std::sort(ids.begin(), ids.end());

    auto *cmd = new openswmmvis::map::DeleteFeaturesCommand(layer, ids, pw->canvas());
    pw->canvas()->undoStack()->push(cmd);
    if (!cmd->lastError().isEmpty()) {
        // Commands cannot show UI from redo(); the pusher surfaces it.
        QMessageBox::warning(this, tr("Delete Features"), cmd->lastError());
        return;
    }
    if (statusBar())
        statusBar()->showMessage(tr("Deleted %n feature(s).", nullptr, ids.size()), 4000);
}

void SWMMVis::syncFeatureEditState()
{
    FeatureLayer *layer = mFeatureLayerPanel ? mFeatureLayerPanel->activeLayer() : nullptr;
    const bool editing = layer && layer->isEditing();

    if (auto *act = findChild<QAction *>(QStringLiteral("actionFeatureEditMode"))) {
        QSignalBlocker block(act); // reflecting state, not asking
        act->setChecked(editing);
        act->setEnabled(layer != nullptr && layer->isEditable());
    }

    // The seven tools and Delete only mean anything inside a session.
    static const QStringList kSessionOnly = {
        QStringLiteral("actionFeatureDrawPoint"),   QStringLiteral("actionFeatureDrawLine"),
        QStringLiteral("actionFeatureDrawPolygon"), QStringLiteral("actionFeatureAddPart"),
        QStringLiteral("actionFeatureAddHole"),     QStringLiteral("actionFeatureEditVertex"),
        QStringLiteral("actionFeatureMove"),        QStringLiteral("actionFeatureDelete"),
    };
    for (const QString &name : kSessionOnly)
        if (auto *act = findChild<QAction *>(name))
            act->setEnabled(editing);
}

void SWMMVis::initializePropertiesPanelDockWidget()
{
    // Property browser (single-object detail view) — right dock.
    mPropertiesPanel = new PropertiesPanel(this);
    mPropertiesPanel->setObjectName(QStringLiteral("dockWidgetPropertiesPanel"));
    addDockWidget(Qt::RightDockWidgetArea, mPropertiesPanel);

    // Slice SP.4 — Section View: engine-accurate cross-section / profile
    // drawing of whatever is selected. Tabbed behind the property browser by
    // default so it costs no screen real estate until asked for; users can
    // tear it out or float it (restoreState overrides this once a layout has
    // been saved).
    mSectionViewPanel = new openswmmvis::ui::SectionViewPanel(this);
    addDockWidget(Qt::RightDockWidgetArea, mSectionViewPanel);
    tabifyDockWidget(mPropertiesPanel, mSectionViewPanel);

    // Groundwater — closed until asked for: while open it colors the mesh cells by zone.
    mGroundwaterPanel = new openswmmvis::ui::GroundwaterPanel(this);
    addDockWidget(Qt::RightDockWidgetArea, mGroundwaterPanel);
    tabifyDockWidget(mPropertiesPanel, mGroundwaterPanel);
    mGroundwaterPanel->hide();
    using GroundwaterPage = openswmmvis::ui::Mesh2DGroundwaterDialog::Page;
    connect(mGroundwaterPanel, &openswmmvis::ui::GroundwaterPanel::tablesRequested, this,
            [this] {
                // The table of what the dock shows; edge boundaries can be set many at a time.
                using Features = openswmmvis::ui::GroundwaterFeaturesPage;
                const auto *features = mGroundwaterPanel->features();
                const bool shown =
                    mGroundwaterPanel->part() == openswmmvis::ui::GroundwaterPanel::Part::Features;
                if (shown && features->kind() == Features::EdgeBoundaries)
                    openGroundwaterDialog(int(GroundwaterPage::EdgeBoundaries),
                                          features->selectedEdges());
                else
                    openGroundwaterDialog(int(shown && features->kind() == Features::NodeBeds
                                                  ? GroundwaterPage::NodeBeds
                                                  : GroundwaterPage::AquiferProperties));
            });
    // While the dock is open a click on the map picks cells, unless another tool was chosen.
    connect(mGroundwaterPanel, &openswmmvis::ui::GroundwaterPanel::cellToolRequested, this,
            [this, taken = false](bool on) mutable {
                auto *pw = activeProjectWindow();
                QAction *pick = mMeshEditingToolbar ? mMeshEditingToolbar->pickCellsAction() : nullptr;
                if (!pw || !pick)
                    return;
                const auto *tool = pw->canvas()->activeTool();
                const QString name = tool ? tool->toolName() : QString();
                if (on && (!tool || name == "Select" || name == "Pan")) {
                    pick->setChecked(true);
                    taken = true;
                } else if (!on && std::exchange(taken, false) && pick->isChecked()) {
                    pick->setChecked(false);
                }
            });
    connect(mGroundwaterPanel, &openswmmvis::ui::GroundwaterPanel::reactionSystemRequested, this,
            [this] {
                onEditReactionSystem();
                mGroundwaterPanel->refresh(); // new species and changed laws
            });
    if (auto *open = findChild<QAction *>(QStringLiteral("actionMesh2DGWParams")))
        connect(mGroundwaterPanel->toggleViewAction(), &QAction::toggled, open,
                &QAction::setChecked);
    mPropertiesPanel->raise();

    // Features — the editable feature-layer dock. Tabbed behind the property
    // browser for the same reason the section view is: it costs no screen
    // real estate until asked for, and restoreState overrides this once a
    // layout has been saved.
    initializeFeatureLayerDockWidget();

    // Attribute table (all objects, tabular grid) — bottom dock.
    mAttributeTablePanel = new AttributeTablePanel(this);
    const auto openGroundwaterCells = [this](SWMM2DMeshLayer *mesh, const QList<int> &cells) {
        if (mesh && mesh->isActiveMesh() && !cells.isEmpty())
            showSpatialAssignment(activeProjectWindow(), mesh, QStringLiteral("KS"), cells);
    };
    connect(mPropertiesPanel, &PropertiesPanel::groundwaterCellsRequested, this, openGroundwaterCells);
    connect(mAttributeTablePanel, &AttributeTablePanel::groundwaterCellsRequested, this, openGroundwaterCells);
    const auto openGroundwaterEdges = [this](SWMM2DMeshLayer *mesh,
                                             const QList<QPair<int, int>> &edges) {
        if (!mesh || !mesh->isActiveMesh() || edges.isEmpty())
            return;
        showGroundwaterPanel(int(openswmmvis::ui::GroundwaterPanel::Part::Features));
        mGroundwaterPanel->features()->focusEdges(edges);
    };
    connect(mPropertiesPanel, &PropertiesPanel::groundwaterEdgesRequested, this, openGroundwaterEdges);
    connect(mAttributeTablePanel, &AttributeTablePanel::groundwaterEdgesRequested, this,
            openGroundwaterEdges);
    const auto openSurfaceQualityEdges = [this](SWMM2DMeshLayer *mesh,
                                                const QList<QPair<int, int>> &edges) {
        if (mesh && mesh->isActiveMesh() && !edges.isEmpty())
            openSurfaceQualityDialog(edges);
    };
    connect(mPropertiesPanel, &PropertiesPanel::surfaceQualityEdgesRequested, this,
            openSurfaceQualityEdges);
    connect(mAttributeTablePanel, &AttributeTablePanel::surfaceQualityEdgesRequested, this,
            openSurfaceQualityEdges);
    auto *tableDock = new QDockWidget(tr("Attribute Table"), this);
    tableDock->setObjectName(QStringLiteral("dockWidgetAttributeTable"));
    tableDock->setWidget(mAttributeTablePanel);
    addDockWidget(Qt::BottomDockWidgetArea, tableDock);

    // Rain gage "Plot Rainfall…" button → shared Rainfall Visualization
    // dialog, focused on the bound gage (same funnel as the Analysis menu
    // and object-browser routes).
    connect(mPropertiesPanel, &PropertiesPanel::rainfallPlotRequested, this,
            [this](const QString &gageId) {
                openRainfallVisualization();
                if (auto *dlg = findChild<openswmmvis::ui::RainfallVisualizationDialog *>(
                        QString(), Qt::FindDirectChildrenOnly))
                    dlg->setFocusGage(gageId);
            });

    // Two-way sync between property browser and attribute table so an edit
    // in either view immediately reflects in the other without a full refresh.
    connect(mPropertiesPanel, &PropertiesPanel::objectEdited, mAttributeTablePanel,
            &AttributeTablePanel::onObjectEditedExternally);
    connect(mAttributeTablePanel, &AttributeTablePanel::objectEdited, mPropertiesPanel,
            &PropertiesPanel::onObjectEditedExternally);

    // Slice SP.4 — an edit in either grid redraws the section. (Edits routed
    // through SWMMModelLayer already reach the panel via attributeChanged;
    // these two panels write the engine directly through property adapters,
    // so they need the explicit hop — same reason the dirty-tracking bridge
    // below exists.)
    connect(mPropertiesPanel, &PropertiesPanel::objectEdited, mSectionViewPanel,
            &openswmmvis::ui::SectionViewPanel::onObjectEditedExternally);
    connect(mAttributeTablePanel, &AttributeTablePanel::objectEdited, mSectionViewPanel,
            &openswmmvis::ui::SectionViewPanel::onObjectEditedExternally);

    // Dirty tracking. Both panels write the engine directly through property
    // adapters, so nothing they do reaches a SWMMModelLayer signal. Route
    // their edit notifications into the layer's markEdited() channel — the
    // pre-run auto-save in onRunSimulation gates on the resulting flag, and
    // without this a value typed in either view is silently dropped from the
    // run. The panels are main-window singletons bound to the active project
    // window, so that is the window whose model was just edited.
    auto markActiveEdited = [this](const QString &) {
        if (auto *pw = activeProjectWindow())
            if (auto *layer = pw->modelLayer())
                layer->markEdited();
    };
    connect(mPropertiesPanel, &PropertiesPanel::objectEdited, this, markActiveEdited);
    connect(mAttributeTablePanel, &AttributeTablePanel::objectEdited, this, markActiveEdited);
}

void SWMMVis::initializeSimulationStatusDockWidget()
{
    mSimStatusModel = new SimulationStatusModel(this);
    auto *checkpoints = new QAction(tr("Checkpoints…"), this);
    checkpoints->setObjectName("actionCheckpoints");
    ui->menuAnalysis->insertAction(ui->actionExecute, checkpoints);
    connect(checkpoints, &QAction::triggered, this, &SWMMVis::showCheckpoints);

    auto *view = ui->treeViewSimulationStatus;
    view->setModel(mSimStatusModel);
    // Right-click → copy the cell's full text (tooltip first: the failure
    // message, solver label, tier shares) — engine error messages are
    // multi-line and the tree view has no copy of its own.
    view->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(view, &QTreeView::customContextMenuRequested, this, [this, view](const QPoint &pos) {
        const QModelIndex idx = view->indexAt(pos);
        if (!idx.isValid())
            return;
        QMenu menu(view);
        QAction *copy = menu.addAction(tr("Copy"));
        if (menu.exec(view->viewport()->mapToGlobal(pos)) != copy)
            return;
        QString text = idx.data(Qt::ToolTipRole).toString();
        if (text.isEmpty())
            text = idx.data(Qt::DisplayRole).toString();
        QApplication::clipboard()->setText(text);
    });
    view->setUniformRowHeights(false);
    view->setWordWrap(true);
    view->setAlternatingRowColors(true);
    view->header()->setStretchLastSection(false);

    // Give Name and Status sensible widths; let Duration stretch.
    view->setColumnWidth(SimulationStatusModel::ColName, 200);
    view->setColumnWidth(SimulationStatusModel::ColStatus, 80);
    view->setColumnWidth(SimulationStatusModel::ColProgress, 120);
    view->setColumnWidth(SimulationStatusModel::ColStartDate, 140);
    view->setColumnWidth(SimulationStatusModel::ColCurrentDate, 140);
    view->setColumnWidth(SimulationStatusModel::ColEndDate, 140);
    view->setColumnWidth(SimulationStatusModel::ColRunoffErr, 90);
    view->setColumnWidth(SimulationStatusModel::ColRoutingErr, 90);
    view->setColumnWidth(SimulationStatusModel::ColTwoDErr, 90);
    view->setColumnWidth(SimulationStatusModel::ColVersion, 90);
    view->setColumnWidth(SimulationStatusModel::Col2DBackend, 150);
    view->setColumnWidth(SimulationStatusModel::ColLtsTiers, 120);
    view->header()->setSectionResizeMode(SimulationStatusModel::ColDuration, QHeaderView::Stretch);

    // Embed a progress bar in the Progress column via a delegate that
    // paints QStyle::CE_ProgressBar keyed off the model's UserRole int.
    view->setItemDelegateForColumn(SimulationStatusModel::ColProgress,
                                   new ProgressBarDelegate(view));

    // Render Sim Start / Sim Current / Sim End as read-only QDateTimeEdit
    // widgets. Uses persistent editors so the widget stays visible the
    // whole time the row exists; dataChanged emissions from the model
    // automatically re-call setEditorData.
    auto *dtDelegate = new openswmmvis::ui::ReadOnlyDateTimeDelegate(view);
    view->setItemDelegateForColumn(SimulationStatusModel::ColStartDate, dtDelegate);
    view->setItemDelegateForColumn(SimulationStatusModel::ColCurrentDate, dtDelegate);
    view->setItemDelegateForColumn(SimulationStatusModel::ColEndDate, dtDelegate);

    connect(mSimStatusModel, &QAbstractItemModel::rowsInserted, view,
            [view, this](const QModelIndex &parent, int first, int last) {
                if (parent.isValid()) {
                    for (int r = first; r <= last; ++r)
                        view->setFirstColumnSpanned(r, parent, true);
                    view->expand(parent);
                    return;
                }
                for (int r = first; r <= last; ++r) {
                    view->openPersistentEditor(
                        mSimStatusModel->index(r, SimulationStatusModel::ColStartDate));
                    view->openPersistentEditor(
                        mSimStatusModel->index(r, SimulationStatusModel::ColCurrentDate));
                    view->openPersistentEditor(
                        mSimStatusModel->index(r, SimulationStatusModel::ColEndDate));
                }
            });
}

void SWMMVis::initializeMessageLogDockWidget()
{
    mLogMessagesModel = new QStandardItemModel(0, 3, this);
    mLogMessagesModel->setHorizontalHeaderLabels({"Time", "Type", "Message"});
    ui->treeViewMessageLogs->setModel(mLogMessagesModel);
    // A-07/A-27: every notifyUser() notice (editor rejections and failures) is kept here too,
    // so it does not vanish with the status message that showed it.
    openswmmvis::ui::setNoticeSink(
        [this](openswmmvis::ui::NoticeSeverity severity, const QString &text) {
            using S = openswmmvis::ui::NoticeSeverity;
            onLogMessage(text, severity == S::Error     ? OpenSWMMVisLogMessage::Error
                               : severity == S::Warning ? OpenSWMMVisLogMessage::Warning
                                                        : OpenSWMMVisLogMessage::Information);
        });

    // 2026-06-04 — right-click copy (selected rows or the entire log).
    // The view's contextMenuPolicy is Qt::ActionsContextMenu (set in
    // swmmvis.ui), so actions added to the widget surface directly as
    // its context menu — no extra menu plumbing needed.
    auto *view = ui->treeViewMessageLogs;
    view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);

    // One tab-separated line per row (Time \t Type \t Message) —
    // pastes cleanly into spreadsheets and plain-text editors alike.
    const auto rowText = [this](int r) {
        QStringList cells;
        for (int c = 0; c < mLogMessagesModel->columnCount(); ++c)
            cells << mLogMessagesModel->index(r, c).data().toString();
        return cells.join(QLatin1Char('\t'));
    };

    // No own Ctrl+C — a second registration alongside the window-context
    // actionCopy makes Qt's shortcut map ambiguous (same trap documented in
    // onCopyActiveView for the Attribute Table). The focus-aware dispatch in
    // onCopyActiveView routes Ctrl+C here when the log view has focus; the
    // objectName is its lookup key.
    auto *copySelected = new QAction(tr("Copy"), view);
    copySelected->setObjectName(QStringLiteral("actionCopyLogRows"));
    connect(copySelected, &QAction::triggered, this, [view, rowText]() {
        if (!view->selectionModel())
            return;
        QModelIndexList rows = view->selectionModel()->selectedRows();
        std::sort(rows.begin(), rows.end(),
                  [](const QModelIndex &a, const QModelIndex &b) { return a.row() < b.row(); });
        QStringList lines;
        for (const QModelIndex &idx : rows)
            lines << rowText(idx.row());
        if (!lines.isEmpty())
            QGuiApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
    });
    view->addAction(copySelected);

    auto *copyAll = new QAction(tr("Copy All"), view);
    connect(copyAll, &QAction::triggered, this, [this, rowText]() {
        QStringList lines;
        lines << QStringLiteral("Time\tType\tMessage");
        for (int r = 0; r < mLogMessagesModel->rowCount(); ++r)
            lines << rowText(r);
        QGuiApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
    });
    view->addAction(copyAll);
}

void SWMMVis::initializeMenus()
{
    connect(ui->actionNew, &QAction::triggered, this, &SWMMVis::onNewProject);
    connect(ui->actionOpen, &QAction::triggered, this, [this] { onOpenProject(); });
    connect(ui->actionSave, &QAction::triggered, this, &SWMMVis::onSaveProject);
    connect(ui->actionSaveAs, &QAction::triggered, this, &SWMMVis::onSaveAs);
    // File > Close closes the current tab as its close button or right-click Close does: a model
    // after its save prompt, Welcome by hiding it. Model tabs have no close button.
    connect(ui->actionClose, &QAction::triggered, this, [this] {
        if (auto *sub = ui->mdiAreaCentral->currentSubWindow(); sub && sub->isVisible())
            sub->close();
    });
    const auto updateClose = [this] {
        auto *sub = ui->mdiAreaCentral->currentSubWindow();
        ui->actionClose->setEnabled(sub && sub->isVisible());
    };
    // Queued: a closing tab signals the change while it is still in the area and visible.
    connect(ui->mdiAreaCentral, &QMdiArea::subWindowActivated, this,
            [this, updateClose] { QTimer::singleShot(0, this, updateClose); });
    updateClose();
    connect(ui->actionExportMap, &QAction::triggered, this, &SWMMVis::onExportMap);
    connect(ui->actionAbout, &QAction::triggered, this, &SWMMVis::onAbout);
    connect(ui->actionHelp, &QAction::triggered, this,
            [] { QDesktopServices::openUrl(QUrl(userManualUrl())); });

    connect(ui->menuOpenRecent, &QMenu::triggered, this, &SWMMVis::onOpenRecentFile);

    connect(ui->actionShowWelcome, &QAction::triggered, this, &SWMMVis::onShowWelcomeScreen);

    connect(ui->actionAddWMSData, &QAction::triggered, this, &SWMMVis::onAddWMSLayer);
    connect(ui->actionAddWFSData, &QAction::triggered, this, &SWMMVis::onAddWFSLayer);
    connect(ui->actionAddBasemap, &QAction::triggered, this, &SWMMVis::onAddBasemapLayer);
    // Hidden 2026-06-04 as a duplicate of the Add WMS/WCS flow; re-enabled
    // 2026-08-09 — the dialog's Local File tab (local raster basemaps) has
    // no other entry point, so the flows have diverged again.
    connect(ui->actionAddVectorData, &QAction::triggered, this, &SWMMVis::onAddVectorLayer);
    connect(ui->actionAddRasterData, &QAction::triggered, this, &SWMMVis::onAddRasterLayer);
    auto *addTimeSeries =
        new QAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("AddTimeSeries")),
                    tr("Time-series layer…"), this);
    addTimeSeries->setObjectName(QStringLiteral("actionAddTimeSeriesLayer"));
    ui->menuImport->insertAction(ui->actionAddRasterData, addTimeSeries);
    connect(addTimeSeries, &QAction::triggered, this, &SWMMVis::onAddTimeSeriesLayer);
    connect(ui->actionAddSWMMOutput, &QAction::triggered, this, &SWMMVis::onAddSWMMResultsLayer);
    connect(ui->actionAddMesh2D, &QAction::triggered, this, &SWMMVis::onAddMesh2DLayer);
    connect(ui->actionAdd2DResults, &QAction::triggered, this, &SWMMVis::onAdd2DResultsLayer);
    connect(ui->actionExecute, &QAction::triggered, this, &SWMMVis::onRunSimulation);

    // Helper: resolve the runner the user wants to act on.  If the
    // Simulation Status dock has a selected row, use that job's runner;
    // otherwise fall back to the single active runner when there's
    // exactly one in flight.  Returns nullptr (and logs / messageboxes
    // an explanation) when no unambiguous target can be chosen.
    auto resolveTargetRunner = [this](const QString &actionLabel) -> SimulationRunner * {
        if (mActiveRunners.isEmpty()) {
            onLogMessage(tr("%1: no simulation is running.").arg(actionLabel),
                         OpenSWMMVisLogMessage::LogMessageType::Information);
            return nullptr;
        }
        // Try the selection in the dock first.
        if (auto *view = ui->treeViewSimulationStatus) {
            const auto rows =
                view->selectionModel() ? view->selectionModel()->selectedRows() : QModelIndexList{};
            for (const QModelIndex &idx : rows) {
                const int row = idx.parent().isValid() ? idx.parent().row() : idx.row();
                const int jobId = mSimStatusModel->jobIdForRow(row);
                if (auto *r = mActiveRunners.value(jobId, nullptr))
                    return r;
            }
        }
        // No (active) selection — only proceed when exactly one runner
        // is in flight so the user can't accidentally hit the wrong one.
        if (mActiveRunners.size() == 1)
            return *mActiveRunners.begin();
        QMessageBox::information(this, tr("%1 simulation").arg(actionLabel),
                                 tr("Multiple simulations are running.\n"
                                    "Select the one you want to %1 in the Simulation Status "
                                    "panel first.")
                                     .arg(actionLabel.toLower()));
        return nullptr;
    };

    // Pause: toggle the paused flag on the *selected* runner. The action
    // is a checkable toggle in the toolbar — its state follows the
    // resolved runner's paused flag.
    ui->actionPauseExecution->setCheckable(true);
    connect(
        ui->actionPauseExecution, &QAction::toggled, this,
        [this, resolveTargetRunner](bool paused) {
            SimulationRunner *runner = resolveTargetRunner(tr("Pause"));
            if (!runner) {
                // Bounce the checked state back so the toolbar reflects reality.
                QSignalBlocker b(ui->actionPauseExecution);
                ui->actionPauseExecution->setChecked(false);
                return;
            }
            if (!runner->supportsPause()) {
                QSignalBlocker b(ui->actionPauseExecution);
                ui->actionPauseExecution->setChecked(false);
                onLogMessage(tr("This component run does not support pausing."), OpenSWMMVisLogMessage::Information);
                return;
            }
            runner->setPaused(paused);
            onLogMessage(
                paused
                    ? tr("Simulation paused — toggle again to resume (%1).")
                          .arg(QFileInfo(runner->inpPath()).fileName())
                    : tr("Simulation resumed (%1).").arg(QFileInfo(runner->inpPath()).fileName()));
        });

    // Stop: pause first, confirm with the user, then either cancel
    // (which still flushes .out / .rpt so partial results are saved
    // and auto-loaded by the finished handler) or resume.
    connect(ui->actionCancelExecution, &QAction::triggered, this, [this, resolveTargetRunner]() {
        const QPointer<SimulationRunner> runner(resolveTargetRunner(tr("Stop")));
        if (!runner)
            return;
        const bool wasPaused = runner->isPaused();
        const bool partialResults = runner->supportsPartialResults();
        if (!wasPaused && runner->supportsPause())
            runner->setPaused(true);

        const QString name = QFileInfo(runner->inpPath()).fileName();
        const auto reply =
            QMessageBox::question(this, tr("Stop simulation"),
                                  (partialResults ? tr("Stop \"%1\" now?\n\n"
                                     "The simulation is paused.  Choosing Yes flushes whatever "
                                     "the engine has produced up to this point to the .out / "
                                     ".rpt files and loads the partial results.  Choosing No "
                                     "resumes the run.") : tr("Stop \"%1\" now?\n\nInterrupted component files will be retained without loading them. Previous results remain available."))
                                      .arg(name),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (!runner)
            return;

        if (reply == QMessageBox::Yes) {
            requestRunCancellation(runner->property("extensionRunAttemptId").toUuid());
            onLogMessage((partialResults ? tr("Stop requested for %1 — partial results will "
                            "be saved to the .out file.") : tr("Stop requested for %1 — previous results will remain available."))
                             .arg(name));
        } else if (!wasPaused) {
            // User aborted the stop — resume since we paused implicitly.
            runner->setPaused(false);
        }
    });
    connect(ui->actionOptions, &QAction::triggered, this, &SWMMVis::onSimulationOptions);
    connect(ui->actionUserFlags, &QAction::triggered, this, &SWMMVis::onUserFlags);

    // Animation toolbar — Show Legend toggles the on-canvas legend
    // overlay for the active project window's canvas. The overlay is
    // a draggable child widget of the canvas; one overlay per canvas
    // (lazily created here and reused on every show / hide cycle).
    ui->actionShowLegend->setCheckable(true);
    connect(ui->actionShowLegend, &QAction::triggered, this, [this](bool checked) {
        auto *c = activeCanvas();
        if (!c) {
            // No active canvas — silently revert the toggle so the
            // toolbar state never lies about what's actually shown.
            QSignalBlocker b(ui->actionShowLegend);
            ui->actionShowLegend->setChecked(false);
            return;
        }
        auto *overlay =
            c->findChild<openswmmvis::ui::LegendOverlay *>(QString(), Qt::FindDirectChildrenOnly);
        if (!overlay) {
            overlay = new openswmmvis::ui::LegendOverlay(c);
            // Slice BB Phase 8.6.16 — sync the toolbar action when the user
            // selects "Hide legend" from the overlay's right-click menu so
            // the action's checked state never drifts from the overlay's
            // visible state. Lambda captures `this` for the action lookup;
            // overlay is the signal source — no dangling reference risk.
            connect(overlay, &openswmmvis::ui::LegendOverlay::hideRequested, this, [this]() {
                QSignalBlocker b(ui->actionShowLegend);
                ui->actionShowLegend->setChecked(false);
            });
        }
        overlay->setVisible(checked);
        if (checked)
            overlay->raise();
    });

    // Animation toolbar — Set Style opens the SymbologyDialog for the
    // currently selected layer (LayerTreePanel selection). When nothing
    // is selected, fall back to the active canvas's top visible layer so
    // a single click on the toolbar still does something useful.
    connect(ui->actionSetStyle, &QAction::triggered, this, [this]() {
        OpenSWMMVisLayer *target = mLayerTreePanel ? mLayerTreePanel->selectedLayer() : nullptr;
        if (!target) {
            if (auto *c = activeCanvas()) {
                for (int i = c->layerCount() - 1; i >= 0; --i) {
                    if (OpenSWMMVisLayer *l = c->layerAt(i); l && l->isVisible()) {
                        target = l;
                        break;
                    }
                }
            }
        }
        if (!target) {
            QMessageBox::information(this, tr("Set Style"),
                                     tr("Select a layer in the Layers panel to edit its style."));
            return;
        }
        // Slice S1 — toolbar/menu fallback also routes to LayerStyleDialog.
        openswmmvis::ui::LayerStyleDialog dlg(target, QString(), this,
                                              activeCanvas() ? activeCanvas()->undoStack()
                                                             : nullptr); // #36
        dlg.setTerrainDisplay(activeProjectWindow() ? activeProjectWindow()->terrainDisplay()
                                                    : nullptr); // I2
        dlg.exec();
        if (auto *c = activeCanvas())
            c->invalidate(MapCanvas::Raster | MapCanvas::Scene,
                          QStringLiteral("layer-style-apply"));
    });

    // Model → Set Project CRS… (added programmatically; menu IA P5 moved
    // it from Tools next to the other model-scoped entries).
    if (ui->menuModel) {
        auto *actSetCRS = ui->menuModel->addAction(
            openswmmvis::ui::IconFactory::icon(QStringLiteral("ProjectCRS")),
            tr("Set Project CRS…"));
        actSetCRS->setObjectName(QStringLiteral("actionSetProjectCRS")); // catalog key
        actSetCRS->setToolTip(tr("Choose or change the project's coordinate reference system"));
        connect(actSetCRS, &QAction::triggered, this, &SWMMVis::onCRSButtonClicked);

        // Select 2D Cells and Mesh Profile live on the Mesh 2D tab (Select and
        // Profile groups); the Model ▸ Mesh submenu below mirrors them.

        // Model → Mesh ▸ mirrors the whole Mesh 2D tab (process-aware
        // editing plan §4.5), section by section, so every ribbon command
        // also has a menu home. Burn Channels and the three Assign commands
        // also stay at the top of the Model menu, where they were before.
        auto *meshMenu = new QMenu(tr("M&esh"), this);
        meshMenu->setObjectName(QStringLiteral("menuModelMesh"));
        if (mMeshEditingToolbar) {
            auto *processMenu = meshMenu->addMenu(tr("&Process"));
            processMenu->setObjectName(QStringLiteral("menuModelMeshProcess"));
            processMenu->addActions(mMeshEditingToolbar->processActions());
            connect(processMenu, &QMenu::aboutToShow, mMeshEditingToolbar,
                    &MeshEditingToolbar::refreshProcessStatus);
        }
        const std::initializer_list<const char *> sections[] = {
            {"actionMeshAutoCouple", "actionMeshRemap", "actionRoofDelivery",
             "actionRoofsFromBuildings", "actionBurnChannels"},
            {"actionPick2DCells", "actionMeshSelectEdge", "actionMeshSelectVertex",
             "actionMeshClearSelection", "actionMeshEditInTable"},
            {"actionMeshAssignInfilToSelection", "actionMeshReviewOwnership"},
            {"actionMesh2DGWParams", "actionAssignGroundwater", "actionMesh2DGWSettings",
             "actionMesh2DGWInitCond", "actionMesh2DGWEdgeBoundaries", "actionMesh2DGWNodeBeds"},
            {"actionMesh2DSurfaceQuality", "actionAssignSurfaceQuality", "actionMeshSnow",
             "actionMeshHeatFromRaster"},
            {"actionMeshAssignFromRaster", "actionMeshAssignFromVector", "actionMeshProfile"},
        };
        for (const auto &section : sections) {
            if (!meshMenu->isEmpty())
                meshMenu->addSeparator();
            for (const char *name : section)
                if (auto *act = findChild<QAction *>(QLatin1String(name)))
                    meshMenu->addAction(act);
        }
        if (!meshMenu->isEmpty())
            ui->menuModel->addMenu(meshMenu);
        if (auto *terrain = findChild<QAction *>(QStringLiteral("actionTerrainProfile"))) {
            // Toolbar shows icon-only (empty text); the menu needs a label.
            if (terrain->text().isEmpty())
                terrain->setText(tr("&Terrain Profile"));
            ui->menuModel->addAction(terrain);
        }
        ui->menuModel->addAction(mTerrainToolbar->saveOnlineAction());
    }

    // ── Slice BM.0 / DA.3 — Data menu + editor-launch wiring ────────────────
    //
    // Inserts a "Data Objects" submenu so the user has a keyboard-
    // accelerated path to each data-object editor without hunting through
    // the Object Browser context menu. 2026-08-31 — these entries (and the
    // ribbon buttons that reuse the same QActions) dispatch through
    // `ObjectBrowserPanel::launchBrowseEditor`, which opens the category's
    // complex MVC editor in review/browse mode: nothing is auto-created,
    // and new objects come from the editor's own Add/New button. Explicit
    // create-mode launches (`launchAddNewEditor`) remain on the Object
    // Browser category-header "Add New…" context-menu action.
    {
        // Helper closure capturing `this`; reused by both the menu and the
        // toolbar so the dispatch path stays consistent.
        auto launchBrowse = [this](SWMMModelLayer::DataCategory dc) {
            if (mObjectBrowserPanel)
                mObjectBrowserPanel->launchBrowseEditor(dc);
        };

        auto *menuData = new QMenu(tr("&Data Objects"), this);
        menuData->setObjectName(QStringLiteral("menuData"));

        struct DataEntry {
            SWMMModelLayer::DataCategory dc;
            const char *menuLabel;
            const char *objectName; // ActionRegistry adoption key
            bool separatorAfter;
        };
        // DA.3 / BM.0.3 ordering: tables first, then quality, then
        // subsurface, then dynamic-behavior (rules + street drainage),
        // and finally unit hydrographs. Streets precede Inlets and both
        // follow Transects because an inlet design is only meaningful
        // against a street cross-section (Inlets plan §2.1).
        static const DataEntry kEntries[] = {
            {SWMMModelLayer::DataTimeSeries, QT_TR_NOOP("Time &Series…"), "actionNewTimeSeries",
             false},
            {SWMMModelLayer::DataCurves, QT_TR_NOOP("&Curves…"), "actionNewCurve", false},
            {SWMMModelLayer::DataPatterns, QT_TR_NOOP("Time &Patterns…"), "actionNewPattern", true},
            {SWMMModelLayer::DataLIDControls, QT_TR_NOOP("&LID Controls…"), "actionNewLidControl",
             false},
            {SWMMModelLayer::DataPollutants, QT_TR_NOOP("Po&llutants…"), "actionNewPollutant",
             false},
            {SWMMModelLayer::DataLandUses, QT_TR_NOOP("L&and Uses…"), "actionNewLandUse", true},
            {SWMMModelLayer::DataAquifers, QT_TR_NOOP("A&quifers…"), "actionNewAquifer", false},
            {SWMMModelLayer::DataSnowpacks, QT_TR_NOOP("S&nowpacks…"), "actionNewSnowpack", true},
            // DA.3 — Control Rules + Unit Hydrographs land in the menu.
            {SWMMModelLayer::DataControls, QT_TR_NOOP("Control &Rules…"), "actionNewControlRule",
             false},
            {SWMMModelLayer::DataTransects, QT_TR_NOOP("&Transects…"), "actionNewTransect", false},
            {SWMMModelLayer::DataStreets, QT_TR_NOOP("St&reets…"), "actionNewStreet", false},
            {SWMMModelLayer::DataInlets, QT_TR_NOOP("&Inlets…"), "actionNewInlet", true},
            {SWMMModelLayer::DataHydrographs, QT_TR_NOOP("Unit &Hydrographs…"),
             "actionNewUnitHydrograph", false},
        };
        for (const auto &e : kEntries) {
            auto *act = menuData->addAction(tr(e.menuLabel));
            act->setObjectName(QString::fromLatin1(e.objectName));
            // Slice BM.0-Add-New — disable gap categories with a tooltip
            // naming the future editor slice (mirrors the Object Browser
            // context-menu behavior).
            if (!ObjectBrowserPanel::hasComplexEditor(e.dc)) {
                act->setEnabled(false);
                act->setToolTip(ObjectBrowserPanel::gapTooltipFor(e.dc));
            } else {
                act->setToolTip(
                    tr("Open the %1 — review or edit existing "
                       "entries; use its Add/New button to "
                       "create new ones")
                        .arg(ComprehensiveEditorRegistry::instance().editorTitle(e.dc)));
            }
            connect(act, &QAction::triggered, this,
                    [launchBrowse, dc = e.dc] { launchBrowse(dc); });
            if (e.separatorAfter)
                menuData->addSeparator();
        }

        // Menu IA (UI redesign P5): the former top-level "Data" menu is a
        // "Model → Data Objects" submenu, placed with the other model
        // authoring entries (before Import Feature Layer).
        if (ui->menuModel) {
            ui->menuModel->insertMenu(ui->actionImportFeatureLayer, menuData);
        } else {
            menuBar()->addMenu(menuData);
        }

        // The former BM.0.4 data strip (seven duplicate QActions appended
        // to the Edit toolbar) is gone — the compact toolbar's Model tab
        // places the Data-menu actions themselves (same objects, one
        // registration) via initializeCompactToolbar().
    }

    // Tools → Preferences… (Slice V). The .ui defines `actionSettings`
    // with PreferencesRole — on macOS, Qt automatically reparents it into
    // the Application menu ("App Name → Preferences"), matching native
    // platform conventions. On Linux / Windows it stays in Tools.
    if (ui->actionSettings) {
        ui->actionSettings->setToolTip(tr("Configure tolerances, default tool, "
                                          "CRS, rendering LOD, selection "
                                          "colors, simulation tick rate, "
                                          "and other application preferences"));
        connect(ui->actionSettings, &QAction::triggered, this, [this]() {
            PreferencesDialog dlg(this);
            dlg.exec();
        });
    }

    // Tools → Plugins… (Slice AA). Read-only listing of every filter
    // the FileFilterRegistry knows about (built-in + engine-discovered).
    if (ui->actionPlugins) {
        connect(ui->actionPlugins, &QAction::triggered, this, [this]() {
            PluginsDialog dlg(this);
            dlg.exec();
        });
    }

    // Tools → Style Manager… (Slice Z.17c). Browse the per-user style
    // library, apply Rule Lists to the currently-selected layer, and
    // import / export styles for sharing between projects. The library
    // lives under QStandardPaths::AppLocalDataLocation/styles.
    if (ui->actionStyleManager) {
        connect(ui->actionStyleManager, &QAction::triggered, this, [this]() {
            OpenSWMMVisLayer *target = mLayerTreePanel ? mLayerTreePanel->selectedLayer() : nullptr;
            auto *dlg = findChild<openswmmvis::ui::StyleManagerDialog *>(
                QStringLiteral("StyleManagerDialog"));
            if (!dlg) {
                dlg = new openswmmvis::ui::StyleManagerDialog(target, this);
                dlg->setAttribute(Qt::WA_DeleteOnClose);
                if (mLayerTreePanel)
                    connect(mLayerTreePanel, &LayerTreePanel::layerSelected, dlg,
                            &openswmmvis::ui::StyleManagerDialog::setLayer);
            }
            dlg->setLayer(target);
            dlg->show();
            dlg->raise();
            dlg->activateWindow();
        });
    }

    // View → Layer Styling Dock (Slice Z.18). Two-way binding between
    // the checkable action and the dock's visibility: clicking the
    // action toggles the dock, and the user closing the dock via its
    // titlebar X reflects back into the action's checked state. Also
    // wire the layer-tree's selection → dock.setLayer so the editor
    // always shows the active layer.
    if (ui->actionLayerStylingDock && mLayerStylingDock) {
        ui->actionLayerStylingDock->setChecked(mLayerStylingDock->isVisible());
        connect(ui->actionLayerStylingDock, &QAction::toggled, this, [this](bool on) {
            if (!mLayerStylingDock)
                return;
            mLayerStylingDock->setVisible(on);
            if (on && mLayerTreePanel)
                mLayerStylingDock->setLayer(mLayerTreePanel->selectedLayer());
        });
        connect(mLayerStylingDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
            if (!ui->actionLayerStylingDock)
                return;
            QSignalBlocker b(ui->actionLayerStylingDock);
            ui->actionLayerStylingDock->setChecked(visible);
        });
        if (mLayerTreePanel) {
            connect(mLayerTreePanel, &LayerTreePanel::layerSelected, this,
                    [this](OpenSWMMVisLayer *layer) {
                        if (mLayerStylingDock && mLayerStylingDock->isVisible())
                            mLayerStylingDock->setLayer(layer);
                    });
        }
    }

    // Layers panel → Object Browser category sync: clicking a SWMM kind
    // sub-row ("Storage", "Conduits", …) focuses the matching category in
    // the Object Browser. Only forwarded for the active project's model
    // layer — kind ordinals are meaningless across projects.
    if (mLayerTreePanel) {
        connect(mLayerTreePanel, &LayerTreePanel::kindSelected, this,
                [this](OpenSWMMVisLayer *layer, int kindOrdinal) {
                    if (!mObjectBrowserPanel)
                        return;
                    SWMMVisProjectWindow *pw = activeProjectWindow();
                    if (!pw || layer != pw->modelLayer())
                        return;
                    mObjectBrowserPanel->selectCategory(
                        static_cast<SWMMModelLayer::Category>(kindOrdinal));
                });
    }

    // View → Panels — a toggle action for every dock so a closed panel
    // stays reachable from the menu/keyboard. The Layer Styling dock keeps
    // its dedicated action above (it carries extra set-layer behavior on
    // open), so it is not repeated here.
    {
        auto *panelsMenu = new QMenu(tr("&Panels"), this);
        panelsMenu->setObjectName(QStringLiteral("menuViewPanels"));
        // objectNames key the toggle actions into the ActionRegistry
        // (catalog ids view.dock.*), which binds their shortcuts.
        struct PanelEntry {
            QDockWidget *dock;
            const char *toggleName;
            const char *focusName; // the panel's "Go to" command (A-13)
        };
        const PanelEntry panelDocks[] = {
            {ui->dockWidgetAnalysisToolBox, "actionToggleDockToolbox", "actionFocusDockToolbox"},
            {ui->dockWidgetSWMMLayers, "actionToggleDockLayers", "actionFocusDockLayers"},
            {findChild<QDockWidget *>(QStringLiteral("dockWidgetObjectBrowser")),
             "actionToggleDockObjectBrowser", "actionFocusDockObjectBrowser"},
            {mPropertiesPanel, "actionToggleDockProperties", "actionFocusDockProperties"},
            {mSectionViewPanel, "actionToggleDockSectionView", "actionFocusDockSectionView"},
            {mGroundwaterPanel, "actionToggleDockGroundwater", "actionFocusDockGroundwater"},
            {findChild<QDockWidget *>(QStringLiteral("dockWidgetAttributeTable")),
             "actionToggleDockAttributeTable", "actionFocusDockAttributeTable"},
            {mFeatureDock, "actionToggleDockFeatures", "actionFocusDockFeatures"},
            {mTimeSeriesDock, "actionToggleDockTimeSeries", "actionFocusDockTimeSeries"},
            {mProfiles1DDock, "actionToggleDockProfiles1D", "actionFocusDockProfiles1D"},
            {mProfiles2DDock, "actionToggleDockProfiles2D", "actionFocusDockProfiles2D"},
            {mTerrainProfilesDock, "actionToggleDockTerrainProfiles",
             "actionFocusDockTerrainProfiles"},
            {mLegendDock, "actionToggleDockLegend", "actionFocusDockLegend"},
            {mParticleTraceDock, "actionToggleDockParticleTracer", "actionFocusDockParticleTracer"},
            {mScenariosDock, "actionToggleDockScenarios", "actionFocusDockScenarios"},
            {mChangesDock, "actionToggleDockChanges", "actionFocusDockChanges"},
            {mControlActionsDock, "actionToggleDockControlActions",
             "actionFocusDockControlActions"},
            {mChangeDetailsDock, "actionToggleDockChangeDetails", "actionFocusDockChangeDetails"},
            {ui->dockWidgetSimulationStatus, "actionToggleDockSimulationStatus",
             "actionFocusDockSimulationStatus"},
            {ui->dockWidgetLogs, "actionToggleDockMessageLogs", "actionFocusDockMessageLogs"},
        };
        auto *goMenu = new QMenu(tr("&Go to Panel"), panelsMenu);
        goMenu->setObjectName(QStringLiteral("menuViewGoToPanel"));
        for (const PanelEntry &e : panelDocks) {
            if (!e.dock)
                continue;
            QAction *toggle = e.dock->toggleViewAction();
            toggle->setObjectName(QString::fromLatin1(e.toggleName));
            panelsMenu->addAction(toggle);
            // The panel's shortcut lives here (catalog view.focus.*): it opens the panel if
            // needed and moves the focus into it, so pressing it never hides the panel.
            QString title = e.dock->windowTitle();
            title.remove(QLatin1Char('&'));
            QAction *go = goMenu->addAction(tr("Go to %1").arg(title));
            go->setObjectName(QString::fromLatin1(e.focusName));
            connect(go, &QAction::triggered, this, [dock = QPointer<QDockWidget>(e.dock)] {
                if (dock)
                    focusDockPanel(dock);
            });
        }
        panelsMenu->addSeparator();
        panelsMenu->addMenu(goMenu);
        ui->menuView->insertMenu(ui->actionLayerStylingDock, panelsMenu);
        ui->menuView->insertSeparator(ui->actionLayerStylingDock);
    }

    // View → Appearance ▸ — System / Light / Dark radio group mirroring the
    // Preferences Appearance page (both write the same preference and drive
    // ThemeManager; preferenceChanged keeps the checkmarks honest when the
    // mode is changed from the dialog).
    {
        using openswmmvis::ui::ThemeManager;
        auto *appearanceMenu = new QMenu(tr("A&ppearance"), this);
        appearanceMenu->setObjectName(QStringLiteral("menuViewAppearance"));
        auto *group = new QActionGroup(appearanceMenu);
        group->setExclusive(true);

        struct ModeEntry {
            ThemeManager::Mode mode;
            const char *label;
        };
        const ModeEntry entries[] = {
            {ThemeManager::Mode::System, QT_TR_NOOP("&System")},
            {ThemeManager::Mode::Light, QT_TR_NOOP("&Light")},
            {ThemeManager::Mode::Dark, QT_TR_NOOP("&Dark")},
        };
        const auto current =
            ThemeManager::modeFromString(PreferencesManager::instance()->appearanceMode());
        for (const auto &e : entries) {
            QAction *act = appearanceMenu->addAction(tr(e.label));
            act->setCheckable(true);
            act->setChecked(e.mode == current);
            group->addAction(act);
            connect(act, &QAction::triggered, this, [mode = e.mode]() {
                PreferencesManager::instance()->setAppearanceMode(ThemeManager::modeToString(mode));
                ThemeManager::instance()->setMode(mode);
            });
        }
        connect(PreferencesManager::instance(), &PreferencesManager::preferenceChanged,
                appearanceMenu, [appearanceMenu](const QString &pGroup, const QString &key) {
                    if (pGroup != QStringLiteral("Appearance") || key != QStringLiteral("Mode"))
                        return;
                    const auto mode = ThemeManager::modeFromString(
                        PreferencesManager::instance()->appearanceMode());
                    const auto acts = appearanceMenu->actions();
                    const ThemeManager::Mode order[] = {ThemeManager::Mode::System,
                                                        ThemeManager::Mode::Light,
                                                        ThemeManager::Mode::Dark};
                    for (int i = 0; i < acts.size() && i < 3; ++i) {
                        QSignalBlocker b(acts[i]);
                        acts[i]->setChecked(order[i] == mode);
                    }
                });
        ui->menuView->addSeparator();
        ui->menuView->addMenu(appearanceMenu);
    }

    auto *addLid = ui->actionAddLidNode;
    connect(addLid, &QAction::triggered, this, [this] {
        if (auto *pw = activeProjectWindow())
            pw->activateAddLidTool();
    });

    // Node add tools.
    if (ui->actionAddJunction)
        connect(ui->actionAddJunction, &QAction::triggered, this, [this]() {
            if (auto *pw = activeProjectWindow())
                pw->activateAddJunctionTool();
        });
    if (ui->actionAddVirtualJunction)
        connect(ui->actionAddVirtualJunction, &QAction::triggered, this, [this]() {
            if (auto *pw = activeProjectWindow())
                pw->activateAddVirtualJunctionTool();
        });
    if (ui->actionAddInletJunction)
        connect(ui->actionAddInletJunction, &QAction::triggered, this, [this]() {
            if (auto *pw = activeProjectWindow())
                pw->activateAddInletJunctionTool();
        });
    if (ui->actionAddOutfall)
        connect(ui->actionAddOutfall, &QAction::triggered, this, [this]() {
            if (auto *pw = activeProjectWindow())
                pw->activateAddOutfallTool();
        });
    if (ui->actionAddStorage)
        connect(ui->actionAddStorage, &QAction::triggered, this, [this]() {
            if (auto *pw = activeProjectWindow())
                pw->activateAddStorageTool();
        });
    if (ui->actionAddFlowDivider)
        connect(ui->actionAddFlowDivider, &QAction::triggered, this, [this]() {
            if (auto *pw = activeProjectWindow())
                pw->activateAddDividerTool();
        });

    // Link add tools (Slice AE).
    if (ui->actionAddPipe)
        connect(ui->actionAddPipe, &QAction::triggered, this, [this]() {
            if (auto *pw = activeProjectWindow())
                pw->activateAddConduitTool();
        });
    if (ui->actionAddPump)
        connect(ui->actionAddPump, &QAction::triggered, this, [this]() {
            if (auto *pw = activeProjectWindow())
                pw->activateAddPumpTool();
        });
    if (ui->actionAddOrifice)
        connect(ui->actionAddOrifice, &QAction::triggered, this, [this]() {
            if (auto *pw = activeProjectWindow())
                pw->activateAddOrificeTool();
        });
    if (ui->actionAddWeir)
        connect(ui->actionAddWeir, &QAction::triggered, this, [this]() {
            if (auto *pw = activeProjectWindow())
                pw->activateAddWeirTool();
        });
    if (ui->actionAddOutlet)
        connect(ui->actionAddOutlet, &QAction::triggered, this, [this]() {
            if (auto *pw = activeProjectWindow())
                pw->activateAddOutletTool();
        });

    // Rain gage + subcatchment tools (Slice AE/AF).
    if (ui->actionRainGauge)
        connect(ui->actionRainGauge, &QAction::triggered, this, [this]() {
            if (auto *pw = activeProjectWindow())
                pw->activateAddGageTool();
        });
    if (ui->actionAddSubcatchment)
        connect(ui->actionAddSubcatchment, &QAction::triggered, this, [this]() {
            if (auto *pw = activeProjectWindow())
                pw->activateAddSubcatchmentTool();
        });
    if (ui->actionAddText)
        connect(ui->actionAddText, &QAction::triggered, this, [this]() {
            if (auto *pw = activeProjectWindow())
                pw->activateAddTextTool();
        });

    // Climatology buttons → tabbed Climatology dialog (Temperature/Evaporation/
    // Wind/Humidity/Snow Melt/Areal Depletion/Adjustments). Solar Radiation is
    // a heat-model input ([RADIATIVE_FLUXES] SHORTWAVE / [SOLAR_RADIATION]),
    // so it opens the Heat Configuration dialog on its Solar tab.
    if (ui->actionTemperature)
        connect(ui->actionTemperature, &QAction::triggered, this,
                [this]() { onClimatology(ClimatologyDialog::TabTemperature); });
    if (ui->actionEvaporation)
        connect(ui->actionEvaporation, &QAction::triggered, this,
                [this]() { onClimatology(ClimatologyDialog::TabEvaporation); });
    if (ui->actionWind)
        connect(ui->actionWind, &QAction::triggered, this,
                [this]() { onClimatology(ClimatologyDialog::TabWind); });
    if (ui->actionSnow)
        connect(ui->actionSnow, &QAction::triggered, this,
                [this]() { onClimatology(ClimatologyDialog::TabSnowMelt); });
    if (ui->actionSolarRadiation)
        connect(ui->actionSolarRadiation, &QAction::triggered, this,
                [this]() { onEditHeatConfig(OpenSWMMVis::HeatConfigDialog::TabSolar); });
    if (ui->actionFrozenGround)
        connect(ui->actionFrozenGround, &QAction::triggered, this,
                &SWMMVis::openFrozenGroundDialog);

    // Water Age Sources editor (Y3b) — the per-pathway initial-age table.
    if (ui->actionEditWaterAgeSources)
        connect(ui->actionEditWaterAgeSources, &QAction::triggered, this,
                &SWMMVis::onEditWaterAgeSources);

    // Initial Quality editor (G-A1) — per-element initial concentrations.
    if (ui->actionEditInitialQuality)
        connect(ui->actionEditInitialQuality, &QAction::triggered, this,
                &SWMMVis::onEditInitialQuality);

    // Reaction System editor (G-B3) — species, kinetics, the .rxn file.
    if (ui->actionEditReactionSystem)
        connect(ui->actionEditReactionSystem, &QAction::triggered, this,
                &SWMMVis::onEditReactionSystem);
    // Heat configuration editor (G4g) — [HEAT_SOURCES], [HEAT_FLUXES],
    // and H6a's radiative / solar / cloud forcing.
    if (ui->actionEditHeatConfig)
        connect(ui->actionEditHeatConfig, &QAction::triggered, this,
                [this]() { onEditHeatConfig(); });

    // Toolbar quick-wins (Phase 2).
    if (ui->actionSearch)
        connect(ui->actionSearch, &QAction::triggered, this, &SWMMVis::onSearch);
    if (ui->actionTabularView)
        connect(ui->actionTabularView, &QAction::triggered, this, &SWMMVis::onTabularView);
    if (ui->actionAddDelimeteredData)
        connect(ui->actionAddDelimeteredData, &QAction::triggered, this,
                &SWMMVis::onAddDelimitedData);
    if (ui->actionSummarizeResults)
        connect(ui->actionSummarizeResults, &QAction::triggered, this,
                &SWMMVis::onSummarizeResults);
    if (ui->actionTabularResults)
        connect(ui->actionTabularResults, &QAction::triggered, this,
                &SWMMVis::onTabularResults);
    if (ui->actionCopy)
        connect(ui->actionCopy, &QAction::triggered, this, &SWMMVis::onCopyActiveView);
    if (ui->actionPrint)
        connect(ui->actionPrint, &QAction::triggered, this, &SWMMVis::onPrintActiveView);
    if (ui->actionInvertSelection)
        connect(ui->actionInvertSelection, &QAction::triggered, this, &SWMMVis::onInvertSelection);
    if (ui->actionSelectByLocation)
        connect(ui->actionSelectByLocation, &QAction::triggered, this,
                &SWMMVis::onSelectByLocation);

    // Network analysis (Phase 3). Mass balance lives in the status report
    // (legacy parity); flow balance / travel time analyze the up/down subnet.
    if (ui->actionShowMassBalance)
        connect(ui->actionShowMassBalance, &QAction::triggered, this, &SWMMVis::onShowReport);
    if (ui->actionFlowBalanceUpstream)
        connect(ui->actionFlowBalanceUpstream, &QAction::triggered, this,
                [this]() { onFlowBalance(/*upstream=*/true); });
    if (ui->actionFlowBalanceDownstream)
        connect(ui->actionFlowBalanceDownstream, &QAction::triggered, this,
                [this]() { onFlowBalance(/*upstream=*/false); });
    if (ui->actionTravelTimeUpstream)
        connect(ui->actionTravelTimeUpstream, &QAction::triggered, this,
                [this]() { onTravelTime(/*upstream=*/true); });
    if (ui->actionTravelTimeDownstream)
        connect(ui->actionTravelTimeDownstream, &QAction::triggered, this,
                [this]() { onTravelTime(/*upstream=*/false); });
    if (ui->actionParticleTracer)
        connect(ui->actionParticleTracer, &QAction::triggered, this, &SWMMVis::onParticleTracer);

    // Slice AU.4 — Generate Mesh tool launches MeshGenerationDialog.
    if (ui->actionGenerateMesh)
        connect(ui->actionGenerateMesh, &QAction::triggered, this, [this]() {
            auto *pw = activeProjectWindow();
            if (!pw) {
                onLogMessage(tr("Generate Mesh: open a SWMM project first."),
                             OpenSWMMVisLogMessage::LogMessageType::Warning);
                return;
            }
            openMeshPanel(pw);
        });

    if (ui->actionBurnChannels)
        connect(ui->actionBurnChannels, &QAction::triggered, this, [this]() {
            auto *pw = activeProjectWindow();
            if (!pw) {
                onLogMessage(tr("Burn Channels: open a SWMM project first."),
                             OpenSWMMVisLogMessage::LogMessageType::Warning);
                return;
            }
            ChannelBurnDialog dialog(pw, this);
            dialog.exec();
        });

    // FEATURE_LAYER_TO_SWMM_IMPORT — Tools → Import Feature Layer…
    // launches the feature-layer → SWMM objects import dialog.
    if (ui->actionImportFeatureLayer)
        connect(ui->actionImportFeatureLayer, &QAction::triggered, this, [this]() {
            auto *pw = activeProjectWindow();
            if (!pw || !pw->modelLayer()) {
                onLogMessage(tr("Import Feature Layer: open a SWMM project "
                                "first."),
                             OpenSWMMVisLogMessage::LogMessageType::Warning);
                return;
            }
            openswmmvis::import::ImportFeatureLayerDialog dlg(pw, this);
            dlg.exec();
        });

    // Model → Assign Rain Gages… — spatial gage/subcatchment binding.
    if (ui->actionAssignRainGages)
        connect(ui->actionAssignRainGages, &QAction::triggered, this, [this]() {
            auto *pw = activeProjectWindow();
            if (!pw || !pw->modelLayer()) {
                onLogMessage(tr("Assign Rain Gages: open a SWMM project first."),
                             OpenSWMMVisLogMessage::LogMessageType::Warning);
                return;
            }
            openswmmvis::ui::AssignRainGagesDialog dlg(pw->modelLayer(), pw->canvas(),
                                                       pw->selectionManager(), this);
            dlg.exec();
        });

    // ---- Window menu (programmatic — .ui has no menuWindow) ----
    // Standard macOS layout: Minimize / Zoom / separator / dynamic list of
    // open project windows (checkmark on the active one) / separator /
    // Bring All to Front.
    mMenuWindow = new QMenu(tr("&Window"), this);
    // Off by default in Qt — without this the Reset Window Positions tooltip,
    // which is where the action's behavior is actually explained, never shows.
    mMenuWindow->setToolTipsVisible(true);

    mActionWindowMinimize = mMenuWindow->addAction(tr("&Minimize"));
    mActionWindowMinimize->setObjectName(QStringLiteral("actionWindowMinimize"));
    mActionWindowMinimize->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_M));
    // Minimize always targets the main window — MDI sub-windows (Welcome
    // + project documents) are deliberately not minimizable.
    connect(mActionWindowMinimize, &QAction::triggered, this, [this]() { showMinimized(); });

    mActionWindowZoom = mMenuWindow->addAction(tr("&Zoom"));
    mActionWindowZoom->setObjectName(QStringLiteral("actionWindowZoom"));
    // Zoom targets the main window too — MDI sub-windows don't have a
    // maximize affordance in this app (their sizing is tabbed-view
    // driven, not user-resizable).
    connect(mActionWindowZoom, &QAction::triggered, this, [this]() {
        if (isMaximized())
            showNormal();
        else
            showMaximized();
    });

    mMenuWindow->addSeparator();
    // The dynamic window list is appended by rebuildWindowMenu(). The
    // separator + Bring All to Front are appended there too so the whole
    // tail-of-menu can be cleared + rebuilt in one pass.

    if (ui->menuHelp)
        ui->menubarMain->insertMenu(ui->menuHelp->menuAction(), mMenuWindow);
    else
        ui->menubarMain->addMenu(mMenuWindow);

    // Keep the menu in sync with the MDI area. subWindowActivated fires on
    // open / close / focus-change so a single connection covers all cases.
    connect(ui->mdiAreaCentral, &QMdiArea::subWindowActivated, this, &SWMMVis::rebuildWindowMenu);

    // ...and with the open-dialog register, so a dialog the user has dragged
    // onto another monitor always has a menu entry to bring it back.
    connect(openswmmvis::ui::DialogRegistry::instance(),
            &openswmmvis::ui::DialogRegistry::openDialogsChanged, this,
            &SWMMVis::rebuildWindowMenu);

    // Rebuild once more as the menu drops down. The register only signals
    // when the SET of open dialogs changes, so without this a dialog that
    // renamed its title bar (profile plots retitle themselves) would show a
    // stale entry. Cheap — the menu holds a handful of actions.
    connect(mMenuWindow, &QMenu::aboutToShow, this, &SWMMVis::rebuildWindowMenu);

    rebuildWindowMenu();

    // Canvas signals are wired per-window in onActiveSubWindowChanged()
}

void SWMMVis::initializeSettings()
{
    // (Settings-I/O chatter removed — Message Log is for modeling
    // events only.)
    onSetProgressBarBusy(true);

    mSettings.beginGroup("SWMMVis::MainWindow");
    // Version 2 (UI redesign P6): the stacked toolBarMain/toolBarEdit rows
    // gave way to the compact-toolbar layout — v1 blobs no longer apply and
    // fail gracefully into the default layout.
    restoreState(
        mSettings.value("SWMMVis::WindowState", saveState(kWindowStateVersion)).toByteArray(),
        kWindowStateVersion);
    if (mCompactToolbar)
        mCompactToolbar->restoreLayout();
    setWindowState(static_cast<Qt::WindowState>(
        mSettings.value("SWMMVis::WindowStateEnum", static_cast<int>(windowState())).toInt()));
    // Clamp like every dialog does: a geometry saved on a monitor that is no
    // longer attached (or is now smaller) otherwise restores the main window
    // off-screen, and unlike a dialog there is nothing left to recover it
    // from. clampToVisibleScreen() is a no-op when the rect is already fine.
    setGeometry(openswmmvis::ui::clampToVisibleScreen(
        mSettings.value("SWMMVis::Geometry", geometry()).toRect()));
    mRecentFiles = mSettings.value("SWMMVis::RecentFiles", mRecentFiles).toStringList();
    mSettings.endGroup();

    onRecentFilesSizeChanged();
    onSetProgressBarBusy(false);
}

void SWMMVis::saveSettings()
{
    for (auto *dock : {mTimeSeriesDock, mProfiles1DDock, mProfiles2DDock, mTerrainProfilesDock})
        if (dock)
            dock->saveLayouts();
    mSettings.beginGroup("SWMMVis::MainWindow");
    mSettings.setValue("SWMMVis::WindowState", saveState(kWindowStateVersion));
    mSettings.setValue("SWMMVis::WindowStateEnum", static_cast<int>(windowState()));
    mSettings.setValue("SWMMVis::Geometry", geometry());
    mSettings.setValue("SWMMVis::RecentFiles", mRecentFiles);
    mSettings.endGroup();
}

// ── Close event ───────────────────────────────────────────────────────────

void SWMMVis::closeEvent(QCloseEvent *event)
{
    // Ask each dirty project sub-window to confirm. SWMMVisProjectWindow::closeEvent
    // shows the Save? prompt and ignores the event if the user cancels.
    const QList<QMdiSubWindow *> windows = ui->mdiAreaCentral->subWindowList();
    for (QMdiSubWindow *w : windows) {
        if (auto *pw = qobject_cast<SWMMVisProjectWindow *>(w)) {
            // Untitled projects live only in memory — quitting must run
            // their close prompt even when pristine, or they vanish silently.
            if (pw->hasChanges() || pw->isUntitled()) {
                if (!pw->close()) {
                    event->ignore();
                    return;
                }
            }
        }
    }

    // Flush save-time engine warnings posted by the prompts above BEFORE we
    // tear anything down. Each "Save before closing?" answered with Save runs
    // saveAs(), which emits saveCompletedWithEngineWarnings over a QUEUED
    // connection (deliberately — a modal must not re-enter auto-save-before-
    // run). A queued emit is a metacall posted to us, delivered only when
    // control next reaches the event loop — and on THIS path control never
    // gets there: we go on to close dialogs, save settings, accept, and the
    // app exits. So the data-loss notice for the very last save a user makes,
    // on the way out, would be posted and never shown: the original silent
    // loss (engine 7d43a1ff) surviving in the quit path.
    //
    // sendPostedEvents delivers exactly those pending metacalls to us now,
    // synchronously, with every window already settled. This is correct
    // whether or not Qt would otherwise have drained the queue before exit —
    // the event is consumed either way, so the modal cannot double-fire.
    QCoreApplication::sendPostedEvents(this, QEvent::MetaCall);

    // Gracefully close every open top-level dialog so their own closeEvent
    // runs (geometry/state persistence) before teardown. This is required
    // for the application to actually quit: QApplication::quitOnLastWindow
    // Closed (default true) only fires once the last *visible* top-level
    // window closes, and our dialogs carry Qt::Window — so any left open
    // (profile plots, editors, property dialogs, …) keep the otherwise
    // windowless process alive and the Dock/genie icon active. Even
    // dialogs parented to a project sub-window appear in topLevelWidgets()
    // and must be closed here; the Qt object tree would only destroy them
    // at app exit, which never arrives while they hold the app open.
    // Snapshot the list first since close() may schedule deletions
    // (WA_DeleteOnClose) that mutate the live widget list.
    const QList<QWidget *> topLevels = QApplication::topLevelWidgets();
    for (QWidget *top : topLevels) {
        if (top == this)
            continue;
        if (auto *dlg = qobject_cast<QDialog *>(top))
            dlg->close();
    }

    // Cancel any in-flight simulation jobs before we let the window close.
    // Each runner executes on a QtConcurrent thread (the runner's private
    // QThreadPool) that blocks in its step / legacy-worker loop until the run
    // completes or it observes the cancel flag. If we close with jobs still
    // running, the event loop ends and pool teardown calls
    // QThreadPool::waitForDone(), which keeps the (now windowless) process
    // alive in the Dock until the simulation finishes on its own — looking
    // like a hang. Canceling lets
    // each worker flush partial output, kill its legacy-worker subprocess, and
    // exit promptly so teardown returns immediately. Un-pause first: a paused
    // step loop parks in a sleep and would never observe the cancel otherwise
    // (mirrors the Stop action).
    for (auto *checkpoints : std::as_const(mCheckpointModels))
        checkpoints->closeProject();
    for (SimulationRunner *runner : std::as_const(mActiveRunners)) {
        runner->setPaused(false);
        requestRunCancellation(runner->property("extensionRunAttemptId").toUuid());
    }

    saveSettings();
    QMainWindow::closeEvent(event);
}

bool SWMMVis::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::FocusIn || event->type() == QEvent::MouseButtonPress) {
        auto *widget = qobject_cast<QWidget *>(watched);
        bool owned = false, chrome = false, floatingDock = false;
        for (QWidget *ancestor = widget; ancestor; ancestor = ancestor->parentWidget()) {
            if (ancestor == this) {
                owned = true;
                break;
            }
            chrome |= qobject_cast<QMenu *>(ancestor) || qobject_cast<QMenuBar *>(ancestor) ||
                      qobject_cast<QToolBar *>(ancestor);
            if (auto *dock = qobject_cast<QDockWidget *>(ancestor))
                floatingDock |= dock->isFloating();
        }
        const auto reason = event->type() == QEvent::FocusIn
                                ? static_cast<QFocusEvent *>(event)->reason()
                                : Qt::MouseFocusReason;
        // Activating the main menu can restore its previous map focus before
        // the menu opens. Keep the floating table as the Copy target through
        // that automatic activation; entering a floating dock or clicking
        // content selects a new target, even if that widget already has focus.
        if (widget && owned && !chrome &&
            (reason != Qt::ActiveWindowFocusReason || floatingDock || !m_copyFocusWidget) &&
            reason != Qt::PopupFocusReason && reason != Qt::MenuBarFocusReason)
            m_copyFocusWidget = widget;
    }
    // Welcome tab close: accept the close, let Qt hide the sub-window
    // (WA_DeleteOnClose is false so nothing is destroyed). QMdiArea's
    // TabbedView hides the corresponding tab when the sub becomes
    // invisible, so the user sees the welcome disappear.
    //
    // After hiding, promote the next visible sub-window to active if
    // any exist — matches the user's expectation that closing the
    // welcome leaves the next project document in front. If no other
    // subs are visible we just leave the MDI blank (nothing to do —
    // Qt handles that automatically).
    if (event->type() == QEvent::Close) {
        if (auto *sub = qobject_cast<QMdiSubWindow *>(watched);
            sub && ui && ui->welcomeWidget && sub->widget() == ui->welcomeWidget) {
            // Eat the close event and hide the sub-window in place; the
            // widget and its content are fully preserved for reuse. The
            // tab must be hidden explicitly — QMdiArea keeps tabs of
            // hidden sub-windows (verified Qt 6.9.3: tabs are only
            // removed when a sub leaves the area).
            QMdiSubWindow *next = nullptr;
            for (QMdiSubWindow *other : ui->mdiAreaCentral->subWindowList()) {
                if (other == sub)
                    continue;
                if (other->isVisible()) {
                    next = other;
                    break;
                }
            }
            sub->hide();
            setSubWindowTabVisible(ui->mdiAreaCentral, sub, false);
            if (next) {
                // Hiding a maximized Welcome breaks Qt's normal maximized
                // state hand-off. This is an exceptional lifecycle change,
                // not ordinary tab selection, so repair only this incoming
                // document rather than forcing every activated tab to zoom.
                next->showMaximized();
                ui->mdiAreaCentral->setActiveSubWindow(next);
            }
            return true; // eat the event — sub-window stays in MDI list
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

// ---------------------------------------------------------------------------
// Welcome sub-window lifecycle helpers
// ---------------------------------------------------------------------------

QMdiSubWindow *SWMMVis::welcomeSubWindow() const
{
    if (!ui || !ui->welcomeWidget || !ui->mdiAreaCentral)
        return nullptr;
    for (QMdiSubWindow *sub : ui->mdiAreaCentral->subWindowList())
        if (sub->widget() == ui->welcomeWidget)
            return sub;
    return nullptr;
}

void SWMMVis::removeWelcomeSubWindow()
{
    // Closing the sub-window triggers WelcomeSubWindow::closeEvent which
    // nulls ui->welcomeWidget, then WA_DeleteOnClose destroys everything.
    if (QMdiSubWindow *sub = welcomeSubWindow())
        sub->close();
}

// ── Slots ─────────────────────────────────────────────────────────────────

void SWMMVis::onNewProject()
{
    // File → New creates a blank untitled project immediately — no
    // dialog interruption — using defaults persisted through
    // PreferencesManager (edit them in Preferences → "Simulation
    // Defaults" / "Dynamic Wave Defaults"). Templates / explicit CRS
    // choice live in a future "New From Template…" entry; NewProjectDialog
    // stays available for that.
    auto *prefs = PreferencesManager::instance();
    auto sim = prefs->simulationDefaults();

    // THREADS persisted default is 0 (engine auto) and File→New keeps it.
    // It used to be maxed to the logical-processor count, which wrote e.g.
    // THREADS 10 into every new deck: an explicit count bypasses the engine's
    // Apple Silicon performance-core clamp (efficiency cores turn every
    // barrier into a straggler wait — engine measurement T=8 unclamped 204 s
    // vs T=4 57 s) and lets the OpenMP team spin against the GUI's own
    // threads. Auto lets the engine size and clamp the team; the user's
    // persisted choice still applies when non-zero.

    // Engine-aware emit: NODE_CONTINUITY + ANDERSON_ACCEL are gated on the
    // refactored engine being the active default.
    QString defaultEngine = prefs->defaultEngineMode();
    if (defaultEngine.isEmpty())
        defaultEngine = QLatin1String(SWMM_VERSION);

    SWMMModelLayer::NewProjectSpec spec;
    spec.name = QStringLiteral("Untitled");
    spec.forNewEngine = (defaultEngine == QLatin1String(SWMM_VERSION));
    spec.sim = sim;
    spec.twoD = prefs->twoDDefaults();
    // Start at today's midnight; end 24 h later. The legacy hard-coded
    // 2002-01-01 + 6 h window was a SWMM5 echo; modern projects almost
    // always re-set this anyway, and "current day at midnight" makes a
    // fresh project self-describing in the timeline.
    const QDate today = QDate::currentDate();
    spec.startDateTime = QDateTime(today, QTime(0, 0));
    spec.endDateTime = spec.startDateTime.addSecs(24 * 3600);

    // The project lives purely in memory (swmm_engine_new) until the first
    // Save As — nothing touches the disk here. CRS resolves from the flow
    // units' ft/m ("Local (ft)"/"Local (m)") inside adoptOpenEngine, so no
    // picker fires.
    openUntitledProject(spec);
}

void SWMMVis::openUntitledProject(const SWMMModelLayer::NewProjectSpec &spec)
{
    auto *window = createProjectWindow(QString());
    window->beginExtensionOpen();
    window->markUntitled(); // before show → title reads "Untitled"

    QList<QString> warnings, errors;
    const bool ok = window->initializeBlankModel(spec, warnings, errors);
    for (const QString &w : warnings)
        onLogMessage(w, OpenSWMMVisLogMessage::LogMessageType::Warning);
    if (!ok) {
        for (const QString &e : errors)
            onLogMessage(e, OpenSWMMVisLogMessage::LogMessageType::Error);
        QMessageBox::critical(this, tr("New Project failed"),
                              errors.isEmpty() ? tr("Could not create a blank project.")
                                               : errors.join(QStringLiteral("\n")));
        window->close();
        return;
    }

    // If the Welcome sub-window was hidden at startup, Qt has no visible
    // maximized predecessor from which to inherit this state. Maximizing at
    // the document-open boundary fixes that one lifecycle edge without
    // interfering with normal Welcome/model tab switching.
    window->showMaximized();
    ui->mdiAreaCentral->setActiveSubWindow(window);
    setWindowTitle(QStringLiteral("SWMMVis — Untitled"));

    // §M.1 re-activation trick (mirrors finalizeSingleINPOpen): null the
    // cached pointer so the same-project guard doesn't block the full panel
    // rebind (object browser, attribute table, properties, toolbars).
    mActiveProjectWindow = nullptr;
    onActiveSubWindowChanged(window);

    // Deliberately skipped vs the file-open path: recent files, .oswp
    // sidecar hydration, results auto-discovery, and the status-bar file
    // spinner — none apply to a pathless in-memory project.
    onLogMessage(tr("New project created (untitled, in memory). "
                    "Save As to give it a path."));
    window->offerOnlineTerrain();
    window->completeExtensionOpen();
}

void SWMMVis::logPortabilityPreflight(SWMMVisProjectWindow *pw, const QString &targetPath,
                                      bool isGpkg)
{
    if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine())
        return;
    SWMM_Engine eng = pw->modelLayer()->engine();
    const openswmmvis::project::PreflightResult pf =
        isGpkg ? openswmmvis::project::IoPortabilityNormalizer ::preflightGpkgSave(eng, targetPath)
               : openswmmvis::project::IoPortabilityNormalizer ::preflightInpSave(eng, targetPath);
    for (const QString &w : pf.warnings) {
        onLogMessage(tr("Portability check: %1").arg(w), OpenSWMMVisLogMessage::Warning);
    }
}

void SWMMVis::onSaveProject()
{
    auto *pw = activeProjectWindow();
    if (!pw) {
        onLogMessage(tr("Save: no active project."),
                     OpenSWMMVisLogMessage::LogMessageType::Warning);
        return;
    }

    if (pw->isUntitled() || !pw->modelLayer() || pw->modelLayer()->modelFilePath().isEmpty()) {
        onSaveAs();
        return;
    }

    // Editors with unapplied changes: Save writes the applied state, so ask.
    const QPointer<SWMMVisProjectWindow> guard(pw);
    if (!openswmmvis::ui::resolveUnappliedChanges(pw->modelLayer(),
                                                  openswmmvis::ui::UnappliedAction::Save, this) ||
        !guard || !pw->modelLayer())
        return;

    // Same portability preview Save As gives. Without this a plain Save of a
    // model holding an unportable reference reported nothing at all. A
    // GeoPackage or HDF5 container gets the container check.
    if (pw->modelLayer())
        logPortabilityPreflight(
            pw, pw->modelLayer()->modelFilePath(),
            openswmmvis::engineInputPluginFor(pw->modelLayer()->modelFilePath()) != nullptr);

    QString err;
    if (!pw->save(&err)) {
        QMessageBox::critical(this, tr("Save failed"), err);
        onLogMessage(err, OpenSWMMVisLogMessage::LogMessageType::Warning);
        return;
    }

    // Slice RB.3 — .oswp sidecar is now created inside
    // SWMMVisProjectWindow::saveAs (Slice RB.1) so every save path —
    // including auto-save-before-run — keeps the sidecar in sync. The
    // previous duplicate write that lived here has been removed.
    onLogMessage(tr("Saved: %1").arg(pw->modelLayer()->modelFilePath()));
}

void SWMMVis::onSaveAs()
{
    auto *pw = activeProjectWindow();
    if (!pw) {
        onLogMessage(tr("Save As: no active project."),
                     OpenSWMMVisLogMessage::LogMessageType::Warning);
        return;
    }
    saveProjectWindowAs(pw);
}

bool SWMMVis::saveProjectWindowAs(SWMMVisProjectWindow *pw)
{
    if (!pw)
        return false;
    // Editors with unapplied changes: Save writes the applied state, so ask.
    const QPointer<SWMMVisProjectWindow> guard(pw);
    if (!openswmmvis::ui::resolveUnappliedChanges(pw->modelLayer(),
                                                  openswmmvis::ui::UnappliedAction::Save, this) ||
        !guard)
        return false;

    const QString suggested = pw->modelLayer() ? pw->modelLayer()->modelFilePath() : QString();
    auto *kFilters = openswmmvis::FileFilterRegistry::instance();

    // Use a QFileDialog instance (not the static helper) so the left-sidebar
    // panel remains interactive under macOS and MDI parent windows.
    QFileDialog dlg(this, tr("Save As"));
    dlg.setAcceptMode(QFileDialog::AcceptSave);
    // Combined filter: ProjectWrite (.oswp) first, then all writable InputRead
    // formats (.inp, .gpkg, …), then All Files. The user picks the target
    // format from one dropdown — no separate submenu actions needed.
    dlg.setNameFilter(kFilters->saveAsFilter());
    dlg.setDirectory(suggested.isEmpty() ? QDir::homePath() : QFileInfo(suggested).absolutePath());
    if (!suggested.isEmpty())
        dlg.selectFile(QFileInfo(suggested).fileName());

    // Slice RA.2 — keep the dialog's default suffix in lockstep with the
    // currently-selected filter. macOS's native dialog will otherwise
    // silently append the *first* filter's extension when the user
    // switches filters mid-flow, producing stacks like `model.inp.oswp`.
    // The normalizer in RA.1 is the correction layer; this is prevention.
    auto applyDefaultSuffixForFilter = [&dlg](const QString &filter) {
        static const QRegularExpression re(QStringLiteral(R"(\*\.([A-Za-z0-9]+))"));
        const auto m = re.match(filter);
        if (m.hasMatch())
            dlg.setDefaultSuffix(m.captured(1));
    };
    connect(&dlg, &QFileDialog::filterSelected, &dlg, applyDefaultSuffixForFilter);

    // Slice RA.3 — restore the user's last Save-As filter for this project
    // so the dialog opens on the format-of-record (per-project memory under
    // SWMMVis/Project/<inpPath>/LastSaveAsFilter). Falls back to the first
    // filter when no preference exists; in that case the default suffix is
    // seeded from `.inp` so existing behavior is preserved.
    const QString prefBase =
        suggested.isEmpty() ? QString()
                            : QStringLiteral("SWMMVis/Project/%1/LastSaveAsFilter").arg(suggested);
    {
        QString restoredFilter;
        if (!prefBase.isEmpty()) {
            QSettings s;
            restoredFilter = s.value(prefBase).toString();
        }
        if (!restoredFilter.isEmpty()) {
            dlg.selectNameFilter(restoredFilter);
            applyDefaultSuffixForFilter(restoredFilter);
        } else {
            dlg.setDefaultSuffix(QStringLiteral("inp"));
        }
    }

    if (pw->modelLayer()) {
        const QString writer = openswmmvis::readEngineString([&](char *b, int n) {
            return swmm_options_get_ext(pw->modelLayer()->engine(), "IO_INPUT_WRITER", b, n);
        });
        for (const auto &entry : kFilters->entriesFor(openswmmvis::FilterKind::InputRead)) {
            if (entry.enabled && entry.canWrite && entry.pluginId == writer) {
                const QString filter = entry.description + " (" + entry.patterns.join(' ') + ")";
                dlg.selectNameFilter(filter); applyDefaultSuffixForFilter(filter); break;
            }
        }
    }

    if (dlg.exec() != QDialog::Accepted)
        return false;
    const QString rawPath = dlg.selectedFiles().value(0);
    if (rawPath.isEmpty())
        return false;

    // Slice RA.3 — persist the chosen filter for next time.
    if (!prefBase.isEmpty()) {
        QSettings s;
        s.setValue(prefBase, dlg.selectedNameFilter());
    }

    // Slice RA.1 / RA.4 — collapse any stacked writable extensions
    // (`model.inp.oswp`, `model.inp.inp`, etc.) and compute the canonical
    // inpPath + isProject flag in one place. The normalizer is a pure
    // function over the dialog string + the writable-extensions set, so
    // tests/gui/test_saveaspathnormalizer.cpp can exercise every edge case
    // without spinning up the dialog.
    const QSet<QString> writableExts = kFilters->saveAsExtensions();
    const auto normalized = openswmmvis::normalizeSaveAsPath(rawPath, writableExts);
    if (normalized.wasNormalized) {
        onLogMessage(
            tr("Save As: collapsed duplicate extensions in "
               "\"%1\" → \"%2\"")
                .arg(QFileInfo(rawPath).fileName(), QFileInfo(normalized.inpPath).fileName()),
            OpenSWMMVisLogMessage::LogMessageType::Information);
    }

    // Reconstruct `path` (the dialog-canonical user choice, post-normalize)
    // and `ext` (the user-intended writable kind) for the existing sidecar
    // logic below. For a .oswp save, `path` is `<stem>.oswp` next to the
    // .inp that the engine will actually write.
    const QString path =
        normalized.isProject
            ? (QFileInfo(normalized.inpPath).absolutePath() + QLatin1Char('/') +
               QFileInfo(normalized.inpPath).completeBaseName() + QStringLiteral(".oswp"))
            : normalized.inpPath;
    const QString ext = QFileInfo(path).suffix().toLower();
    const bool isProject = normalized.isProject;
    const QString inpPath = normalized.inpPath;

    // Meshes can be huge, so copying an external mesh beside the new model is
    // optional. Asked only when the copy would be a separate file.
    bool copyMesh = false;
    const QString meshPath = pw->externalMeshPathForSaveAs();
    const QFileInfo savedModel(inpPath);
    if (!meshPath.isEmpty() &&
        savedModel.suffix().compare(QStringLiteral("inp"), Qt::CaseInsensitive) == 0) {
        const QFileInfo mesh(meshPath);
        const QFileInfo copyPath(savedModel.absoluteDir().filePath(
            savedModel.completeBaseName() + QLatin1Char('.') +
            (mesh.suffix().isEmpty() ? QStringLiteral("2dm") : mesh.suffix())));
        if (copyPath.canonicalFilePath() != mesh.canonicalFilePath()) {
            const QString copyKey = QStringLiteral("SWMMVis/SaveAs/CopyExternalMesh");
            QDialog options(this);
            options.setWindowTitle(tr("Save As Options"));
            auto *layout = new QVBoxLayout(&options);
            auto *intro = new QLabel(tr("The 2D mesh is stored in a separate file:\n%1 (%2)")
                                         .arg(QDir::toNativeSeparators(meshPath),
                                              QLocale().formattedDataSize(mesh.size())),
                                     &options);
            intro->setWordWrap(true);
            auto *copy = new QCheckBox(
                tr("Copy the mesh next to the new project as %1").arg(copyPath.fileName()),
                &options);
            // Without a copy, this save writes unsaved mesh edits into the file
            // the original project uses, so suggest the copy then.
            const bool unsavedEdits = pw->externalMeshHasUnsavedEdits();
            copy->setChecked(unsavedEdits || QSettings().value(copyKey, false).toBool());
            auto *note = new QLabel(&options);
            note->setWordWrap(true);
            const QString sharedReference =
                QDir::toNativeSeparators(savedModel.absoluteDir().relativeFilePath(meshPath));
            const bool replacesFile = copyPath.exists();
            const auto describe = [=] {
                if (!copy->isChecked() && unsavedEdits)
                    note->setText(tr("The mesh has unsaved edits. Without a copy they are "
                                     "saved into %1, which the original project also uses.")
                                      .arg(sharedReference));
                else if (!copy->isChecked())
                    note->setText(tr("Both projects will use %1. Mesh edits saved in either "
                                     "project also change the other's mesh.")
                                      .arg(sharedReference));
                else if (replacesFile)
                    note->setText(tr("%1 already exists and will be replaced. The original "
                                     "mesh file is left unchanged.")
                                      .arg(copyPath.fileName()));
                else
                    note->setText(tr("The original mesh file is left unchanged."));
            };
            describe();
            connect(copy, &QCheckBox::toggled, &options, describe);
            auto *buttons =
                new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &options);
            connect(buttons, &QDialogButtonBox::accepted, &options, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &options, &QDialog::reject);
            layout->addWidget(intro);
            layout->addWidget(copy);
            layout->addWidget(note);
            layout->addWidget(buttons);
            if (options.exec() != QDialog::Accepted || !guard)
                return false;
            copyMesh = copy->isChecked();
            // The edit-driven suggestion is not the user's usual choice.
            if (!unsavedEdits)
                QSettings().setValue(copyKey, copyMesh);
        }
    }

    // Slice IO-12 — pre-flight portability check before the engine writer
    // runs. The engine writer (Slice IO-4) is the authoritative rebase
    // pass; this call gives the GUI an *advance preview* of any
    // cross-volume / missing-file warnings so the user sees them in the
    // log panel alongside the save-success line, instead of having to
    // peek inside the saved file to discover surprises. Non-blocking:
    // warnings are surfaced, but the save proceeds regardless.
    logPortabilityPreflight(pw, inpPath, openswmmvis::engineInputPluginFor(inpPath) != nullptr);

    QString err;
    if (!pw->saveAs(inpPath, &err, copyMesh)) {
        QMessageBox::critical(this, tr("Save As failed"), err);
        return false;
    }
    if (copyMesh)
        onLogMessage(tr("Mesh copied to %1").arg(pw->externalMeshPathForSaveAs()));

    // Slice RB.3 — .oswp sidecar is now created inside
    // SWMMVisProjectWindow::saveAs (Slice RB.1) for every successful
    // built-in (.inp) write. Plugin-backed export formats (.gpkg, …)
    // are standalone — saveAs skips the sidecar when pluginId is
    // non-empty. `ext` and `isProject` retained for the recent-files
    // / log-message logic below.
    (void)ext;
    (void)isProject;

    mRecentFiles.removeAll(inpPath);
    mRecentFiles.prepend(inpPath);
    onRecentFilesSizeChanged();
    saveSettings();
    onLogMessage(tr("Saved As: %1").arg(path));
    return true;
}

void SWMMVis::onExportMap()
{
    auto *pw = activeProjectWindow();
    if (!pw || !pw->canvas()) {
        onLogMessage(tr("Export Map: no active project."),
                     OpenSWMMVisLogMessage::LogMessageType::Warning);
        return;
    }
    auto *kFilters = openswmmvis::FileFilterRegistry::instance();
    const QString path =
        QFileDialog::getSaveFileName(this, tr("Export Map"), QDir::homePath(),
                                     kFilters->filterFor(openswmmvis::FilterKind::MapExportWrite));
    if (path.isEmpty())
        return;

    // PNG only (the filter offers nothing else); SVG / DXF / EMF / .map wait
    // for Slice AP (Print/Export). A different suffix typed by hand still gets
    // the explanation below.
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QStringLiteral("png")) {
        QString error;
        const QPixmap pm = pw->canvas()->captureMap(&error);
        if (pm.isNull()) {
            QMessageBox::warning(this, tr("Export Map"), error);
            return;
        }
        if (!pm.save(path, "PNG")) {
            QMessageBox::critical(this, tr("Export Map failed"),
                                  tr("Could not write PNG to %1").arg(path));
            return;
        }
        onLogMessage(tr("Exported map: %1").arg(path));
    } else {
        QMessageBox::information(this, tr("Export Map"),
                                 tr("Export to %1 is not implemented yet (planned for the "
                                    "Print / Export slice). PNG is supported now.")
                                     .arg(suffix.toUpper()));
    }
}

void SWMMVis::onClearRecentFiles()
{
    mRecentFiles.clear();
    onRecentFilesSizeChanged();
    saveSettings();
}

void SWMMVis::onShowWelcomeScreen()
{
    if (!ui->mdiAreaCentral)
        return;

    // The welcome sub-window is kept in the MDI list always (never removed).
    // Hide-on-close preserves all widget content; restore = show the sub
    // AND its tab (tab visibility is managed by hand — see eventFilter).
    if (QMdiSubWindow *sub = welcomeSubWindow()) {
        setSubWindowTabVisible(ui->mdiAreaCentral, sub, true);
        sub->show();
        ui->mdiAreaCentral->setActiveSubWindow(sub);
    }
}

void SWMMVis::onFlowUnitsChanged(int comboIndex)
{
    if (comboIndex < 0)
        return;
    auto *pw = activeProjectWindow();
    if (!pw || !pw->unitSystem())
        return;
    const int units = mComboBoxFlowUnits->itemData(comboIndex).toInt();
    // The combo shows the model's units again unless the change goes through.
    const auto restore = [this, pw] {
        QSignalBlocker block(mComboBoxFlowUnits);
        const int idx =
            mComboBoxFlowUnits->findData(static_cast<int>(pw->unitSystem()->flowUnits()));
        if (idx >= 0)
            mComboBoxFlowUnits->setCurrentIndex(idx);
    };
    if (projectHasActiveRun(pw)) {
        QMessageBox::information(this, tr("Change Flow Units"),
                                 tr("Stop the running simulation before changing the flow units."));
        restore();
        return;
    }
    pw->requestFlowUnitsChange(units, this);
    restore();
}

bool SWMMVis::projectHasActiveRun(SWMMVisProjectWindow *pw) const
{
    for (const int job : mSimStatusModel ? mSimStatusModel->jobsForModel(pw) : QList<int>{})
        if (mActiveRunners.contains(job))
            return true;
    return false;
}

void SWMMVis::onOpenProject(const QString &path)
{
    QString filePath = path;
    if (filePath.isEmpty()) {
        // Engine input plugins (e.g., DefaultInputPlugin → *.inp,
        // GeoPackagePluginInfo → *.gpkg) contribute filters via the
        // registry's InputRead kind. ProjectRead supplies the GUI-only
        // *.oswp filter. We concatenate the two filter strings, dropping
        // the trailing "All Files (*)" from the first so it appears only
        // once at the end.
        auto *kFilters = openswmmvis::FileFilterRegistry::instance();
        const QString allFiles = QStringLiteral(";;") + tr("All Files (*)");
        QString inputs = kFilters->filterFor(openswmmvis::FilterKind::InputRead);
        inputs.chop(allFiles.size());
        QString projects = kFilters->filterFor(openswmmvis::FilterKind::ProjectWrite);
        projects.chop(allFiles.size());
        const QString combined = inputs + QStringLiteral(";;") + projects + allFiles;
        filePath = openswmmvis::ui::FileOpenDialog::getOpenFileName(
            QStringLiteral("models"), this, tr("Open SWMM Model or Project"),
            mRecentFiles.isEmpty() ? QDir::homePath()
                                   : QFileInfo(mRecentFiles.first()).absolutePath(),
            combined);
    }
    if (filePath.isEmpty())
        return;

    // Recent-file and explicit-path opens also seed the model picker history.
    openswmmvis::ui::FileOpenDialog::rememberSelection(QStringLiteral("models"), {filePath});
    if (filePath.endsWith(QStringLiteral(".oswp"), Qt::CaseInsensitive))
        openProjectFile(filePath);
    else
        openSingleINP(filePath);
}

bool SWMMVis::openModelFile(const QString &path, QString *error)
{
    const auto refuse = [error](const QString &reason) {
        if (error)
            *error = reason;
        return false;
    };
    if (error)
        error->clear();
    if (path.isEmpty())
        return refuse(tr("No file was given to open."));
    const QFileInfo file(path);
    if (!file.isFile())
        return refuse(tr("%1 is not an existing file.").arg(QDir::toNativeSeparators(path)));
    // The model and project filters File > Open lists.
    auto *filters = openswmmvis::FileFilterRegistry::instance();
    const QStringList patterns = filters->patternsFor(openswmmvis::FilterKind::InputRead) +
                                 filters->patternsFor(openswmmvis::FilterKind::ProjectRead);
    if (!QDir::match(patterns, file.fileName()))
        return refuse(tr("%1 is not a model or project file SWMMVis opens (%2).")
                          .arg(QDir::toNativeSeparators(path), patterns.join(QLatin1Char(' '))));
    onOpenProject(file.absoluteFilePath());
    return true;
}

SWMMVisProjectWindow *SWMMVis::createProjectWindow(const QString &filePath, const QUuid &instanceId,
                                                   const QString &projectPath)
{
    auto *window =
        new SWMMVisProjectWindow(mProject, filePath, ui->mdiAreaCentral, instanceId, projectPath);
    connect(window, &SWMMVisProjectWindow::modelLoaded, this, []() {
        openswmmvis::ExtensionManager::instance()->refreshModels();
    });
    watchTraceController(window);

    // Keep the tab tooltips (full paths) in step. windowTitleChanged is the
    // right hook: the title is recomputed from the model path, so it fires on
    // open and again after a Save As moves the model somewhere else. Queued,
    // so QMdiArea's own event filter has already rebuilt the tab text by the
    // time we annotate it.
    connect(
        window, &QWidget::windowTitleChanged, this, [this]() { refreshProjectTabToolTips(); },
        Qt::QueuedConnection);

    connect(window, &SWMMVisProjectWindow::modelLoaded, this, &SWMMVis::onModelLoaded);
    connect(window, &SWMMVisProjectWindow::modelLoadError, this, &SWMMVis::onModelLoadError);

    // Save-time engine warnings — the save-side twin of the open path's
    // routing in finalizeSingleINPOpen. Everything goes to the log panel;
    // the data-loss family ("lost from this save" — the exact phrase the
    // engine's own gate pins, see test_process_components.cpp in the engine
    // repo) additionally gets a modal, because a dropped [REACTION_*] block
    // is destroyed user data, not an advisory. Queued: saveAs is called from
    // inside flows like auto-save-before-run, and a modal must not re-enter
    // them mid-call.
    connect(
        window, &SWMMVisProjectWindow::saveCompletedWithEngineWarnings, this,
        [this](const QStringList &warnings) {
            QStringList dataLoss;
            for (const QString &w : warnings) {
                onLogMessage(w, OpenSWMMVisLogMessage::LogMessageType::Warning);
                if (w.contains(QStringLiteral("lost from this save")))
                    dataLoss.append(w);
            }
            if (!dataLoss.isEmpty())
                QMessageBox::warning(this, tr("Save dropped model data"),
                                     dataLoss.join(QStringLiteral("\n\n")));
        },
        Qt::QueuedConnection);

    // Clear the cached active-window pointer if this window is the one being
    // destroyed — otherwise activeProjectWindow() would return a dangling ptr
    // and the next focus event would try to rebind to dead memory. Routes
    // through onActiveSubWindowChanged so the "all closed" branch fires
    // exactly once when the last project window goes away.
    connect(window, &QObject::destroyed, this, [this](QObject *obj) {
        if (mActiveProjectWindow == static_cast<SWMMVisProjectWindow *>(obj)) {
            mActiveProjectWindow = nullptr;
            onActiveSubWindowChanged(ui->mdiAreaCentral->activeSubWindow());
        }
    });

    // Closing the project window invalidates any progress / status rows
    // that referenced it. aboutToClose() fires before Qt teardown, so the
    // canvas + layers are still alive — but we don't need them; we just
    // drop the per-job state keyed on this window.
    connect(window, &SWMMVisProjectWindow::aboutToClose, this, [this, window]() {
        if (mPlotPickCanvas == window->canvas())
            cancelPlotPick();
        if (mTimeSeriesDock)
            for (auto *view :
                 mTimeSeriesDock->findChildren<openswmmvis::ui::ComparisonPlotDialog *>())
                view->removeProjectSources(window);
        clearSimulationStatusForProject(window);
        // Rebind the docks / toolbars AWAY from this window's canvas
        // while it is still alive. The MDI area does not always
        // activate another window before this one is destroyed
        // (Welcome tab active, or the close arrives as a null
        // activation that the handler below ignores), so the Layers
        // dock kept a pointer to the dying canvas and the next
        // activation flip disconnected from freed memory. Pick the
        // first surviving project window, or null = "all closed".
        if (window != mActiveProjectWindow)
            return;
        SWMMVisProjectWindow *other = nullptr;
        auto windows = ui->mdiAreaCentral->subWindowList(QMdiArea::ActivationHistoryOrder);
        std::reverse(windows.begin(), windows.end());
        for (QMdiSubWindow *sw : windows) {
            auto *cand = qobject_cast<SWMMVisProjectWindow *>(sw);
            if (cand && cand != window && !cand->isClosing()) {
                other = cand;
                break;
            }
        }
        onActiveSubWindowChanged(other);
        QPointer<SWMMVisProjectWindow> survivor(other);
        QTimer::singleShot(0, this, [this, survivor] {
            if (survivor && !survivor->isClosing()) {
                survivor->showMaximized();
                ui->mdiAreaCentral->setActiveSubWindow(survivor);
            }
        });
    });

    // Same treatment when the user removes the output layer itself — the
    // status row reports continuity errors / sim dates pinned to that
    // .out, so they go stale the moment it leaves the canvas. Bind the
    // connection to the project window as the receiver context so it is
    // auto-disconnected when the window is destroyed (avoids a layered
    // teardown-time emit reaching a dangling lambda capture).
    connect(window->canvas(), &MapCanvas::layerRemoved, window,
            [this, window](OpenSWMMVisLayer *layer) {
                if (qobject_cast<SWMMResultsLayer *>(layer))
                    clearSimulationStatusForProject(window);
            });

    // Keep the Window menu label in sync with the dirty `*` marker.
    connect(window, &QWidget::windowTitleChanged, this, &SWMMVis::rebuildWindowMenu);

    // Main-window title tracks the active project — re-sync when that
    // project renames itself (Save As) or flips its dirty `*` marker.
    connect(window, &QWidget::windowTitleChanged, this, [this, window](const QString &) {
        if (window == mActiveProjectWindow)
            syncMainWindowTitle(window);
    });

    // The floating Map tools bar on this window's map (one shared model for every window).
    if (mMapTools && window->canvas())
        new openswmmvis::ui::MapToolsOverlay(window->canvas(), mMapTools);
    // The tab's icon says it holds a model.
    window->setWindowIcon(openswmmvis::ui::IconFactory::icon(QStringLiteral("ModelDocument")));
    ui->mdiAreaCentral->addSubWindow(window);
    return window;
}

void SWMMVis::openSingleINP(const QString &filePath, const QString &projectPath, int sessionIndex)
{
    // Untitled (pathless) projects go through openUntitledProject(); the
    // dedupe below would treat every empty path as "already open"
    // (QFileInfo("") == QFileInfo("") is true).
    if (filePath.isEmpty())
        return;
    // A reload of the working copy comes back with the view it had (reloadProjectWindow).
    const QJsonObject heldView = mHeldViews.take(filePath);

    // Prevent duplicate windows — if this .inp is already open, just focus it.
    const QFileInfo inpFi(filePath);
    for (QMdiSubWindow *sw : ui->mdiAreaCentral->subWindowList()) {
        auto *existing = qobject_cast<SWMMVisProjectWindow *>(sw);
        if (existing && !existing->isClosing() && existing->modelLayer()) {
            const QString existPath = existing->modelLayer()->modelFilePath();
            if (!existPath.isEmpty() && QFileInfo(existPath) == inpFi) {
                ui->mdiAreaCentral->setActiveSubWindow(sw);
                return;
            }
        }
    }

    const QString restorationPath = projectPath.isEmpty()
                                        ? ProjectSerializer::sidecarPathFor(filePath)
                                        : QFileInfo(projectPath).absoluteFilePath();
    QUuid instanceId;
    int restorationIndex = sessionIndex;
    QFile projectFile(restorationPath);
    if (projectFile.open(QIODevice::ReadOnly)) {
        QJsonParseError parseError{};
        const auto projectDocument = QJsonDocument::fromJson(projectFile.readAll(), &parseError);
        if (parseError.error == QJsonParseError::NoError && projectDocument.isObject()) {
            const auto root = projectDocument.object();
            if (root.contains(QStringLiteral("sessions"))) {
                const auto sessions = root.value(QStringLiteral("sessions")).toArray();
                if (projectPath.isEmpty()) {
                    restorationIndex = -1;
                    for (qsizetype index = 0; index < sessions.size(); ++index) {
                        const auto path = sessions.at(index)
                                              .toObject()
                                              .value(QStringLiteral("inpPath"))
                                              .toString();
                        if (!path.isEmpty() && QFileInfo(ProjectSerializer::resolveStoredPath(
                                                   path, restorationPath)) == inpFi) {
                            restorationIndex = int(index);
                            break;
                        }
                    }
                }
                if (restorationIndex >= 0 && restorationIndex < sessions.size())
                    instanceId = QUuid(sessions.at(restorationIndex)
                                           .toObject()
                                           .value(QStringLiteral("instanceId"))
                                           .toString());
            } else if (restorationIndex == 0) {
                instanceId = QUuid(root.value(QStringLiteral("instanceId")).toString());
            }
        }
    }
    auto *window = createProjectWindow(filePath, instanceId, restorationPath);
    window->setProperty("extensionRestorePath", restorationPath);
    window->setProperty("extensionRestoreSessionIndex", restorationIndex);
    if (!heldView.isEmpty())
        window->setProperty("heldView", heldView);
    window->beginExtensionOpen();

    // Non-blocking load: the engine open (full .inp parse — the dominant
    // cost) runs in a worker thread while the event loop keeps the UI
    // responsive and the status-bar progress bar reports real percent.
    // Everything that used to follow the synchronous loadModel() call lives
    // in finalizeSingleINPOpen(), invoked exactly once on completion.
    //
    // The progress model outlives beginFileOpen/endFileOpen deliberately: the
    // sidecar apply, results open and mesh attach all run AFTER endFileOpen,
    // and used to do so with the indicator already torn down.
    beginFileOpen(filePath);
    OpenProgressModel *progress = beginOpenProgress();
    progress->setStage(OpenStage::EngineParse, 0, tr("Parsing model…"));

    onLogMessage(tr("Loading SWMM model (1D network) from %1 on a background "
                    "thread …")
                     .arg(QFileInfo(filePath).fileName()),
                 OpenSWMMVisLogMessage::LogMessageType::Information);
    QElapsedTimer openTimer;
    openTimer.start();
    QPointer<OpenProgressModel> progressGuard(progress);
    connect(
        window, &SWMMVisProjectWindow::modelLoadFinished, this,
        [this, window, filePath, openTimer, progressGuard](bool ok, const QList<QString> &warnings,
                                                           const QList<QString> &errors) {
            finalizeSingleINPOpen(window, filePath, ok, warnings, errors, openTimer.elapsed(),
                                  progressGuard.data());
        },
        static_cast<Qt::ConnectionType>(Qt::SingleShotConnection));
    window->loadModelAsync(progress);
}

void SWMMVis::finalizeSingleINPOpen(SWMMVisProjectWindow *window, const QString &filePath, bool ok,
                                    const QList<QString> &warnings, const QList<QString> &errors,
                                    qint64 elapsedMs, OpenProgressModel *progress)
{
    const QPointer<SWMMVisProjectWindow> owner(window);
    if (!owner || owner->isClosing()) {
        if (progress)
            progress->finishAll();
        return;
    }
    // The worker's three stages are done by the time this fires; close them
    // out unconditionally so a worker that never ticked still advances.
    if (progress) {
        progress->finishStage(OpenStage::EngineParse);
        progress->finishStage(OpenStage::SoaCopy);
        progress->finishStage(OpenStage::GeomCache);
        progress->setStage(OpenStage::CrsFinish, 100, tr("Resolving coordinate system…"));
    }

    // Real warnings first (Phase-0 counts/timing no longer land here — they
    // go to the openswmm.load.model category), then the single success/error
    // summary via endFileOpen (also clears the spinner + status bar).
    {
        QElapsedTimer drainTimer;
        drainTimer.start();
        for (const QString &w : warnings)
            onLogMessage(w, OpenSWMMVisLogMessage::LogMessageType::Warning);
        if (!warnings.isEmpty())
            qCDebug(lcLoadGui) << "warning drain:" << warnings.size() << "rows in"
                               << drainTimer.elapsed() << "ms";
    }

    QString summary;
    if (ok && window && window->modelLayer()) {
        SWMMModelLayer *ml = window->modelLayer();
        summary = tr("nodes=%1 links=%2 subcatch=%3 gages=%4")
                      .arg(ml->cachedNodeCount())
                      .arg(ml->cachedLinkCount())
                      .arg(ml->cachedSubcatchCount())
                      .arg(ml->cachedGageCount());
    }
    const QString errDetail = errors.isEmpty() ? QString() : errors.join(QStringLiteral("; "));
    endFileOpen(filePath, ok, summary, elapsedMs, errDetail);

    if (progress) {
        progress->finishStage(OpenStage::CrsFinish);
        if (!ok) {
            // Failed open: nothing below runs, so retire every remaining
            // stage or the indicator would hang forever.
            progress->finishAll();
        } else {
            progress->setStage(OpenStage::Sidecar, 0, tr("Applying project settings…"));
        }
    }

    if (ok) {
        mRecentFiles.removeAll(filePath);
        mRecentFiles.prepend(filePath);
        onRecentFilesSizeChanged();
        // Perf-plan Phase B2: the per-open settings write (dock state +
        // geometry + recent files — HKCU registry IO on Windows) moves off
        // the open-critical path.  A short defer keeps recent-files fresh
        // without paying registry latency between the user's click and the
        // model appearing; close still writes via the normal shutdown path.
        QTimer::singleShot(3000, this, [this] {
            QElapsedTimer settingsTimer;
            settingsTimer.start();
            saveSettings();
            qCDebug(lcLoadGui) << "saveSettings (deferred post-open):" << settingsTimer.elapsed()
                               << "ms";
        });

        // Slice X — apply the co-located .oswp sidecar if one exists.
        // Hydrates GUI-only state (layer CRS, category / object order,
        // hidden objects, canvas extent, result layers) that can't
        // round-trip through the .inp itself. Missing sidecar is not an error.
        const auto chosenProject = window->property("extensionRestorePath").toString();
        const QString oswp =
            chosenProject.isEmpty() ? ProjectSerializer::sidecarPathFor(filePath) : chosenProject;
        const int sessionIndex = window->property("extensionRestoreSessionIndex").toInt();
        // A reload that keeps the current view applies it over the settings in memory; the
        // file is not written.
        const QJsonObject heldView = window->property("heldView").toJsonObject();
        window->setProperty("heldView", QVariant());
        if (!oswp.isEmpty() && (QFile::exists(oswp) || !heldView.isEmpty())) {
            QElapsedTimer sidecarTimer;
            sidecarTimer.start();
            QString sidecarErr;
            QStringList sidecarWarnings;
            const bool sidecarOk =
                heldView.isEmpty() ? ProjectSerializer::applyFromFile(
                                         oswp, window, &sidecarErr, &sidecarWarnings, sessionIndex)
                                   : applySettingsWithView(window, oswp, heldView, &sidecarErr,
                                                           &sidecarWarnings, sessionIndex);
            if (!owner || owner->isClosing()) {
                if (progress)
                    progress->finishAll();
                return;
            }
            for (const QString &w : std::as_const(sidecarWarnings))
                onLogMessage(w, OpenSWMMVisLogMessage::LogMessageType::Warning);
            qCInfo(lcLoadProject).noquote()
                << QStringLiteral("sidecar apply %1: %2 in %3 ms")
                       .arg(QFileInfo(oswp).fileName(),
                            sidecarOk ? QStringLiteral("ok") : QStringLiteral("FAILED"))
                       .arg(sidecarTimer.elapsed());
            if (!sidecarOk) {
                onLogMessage(tr("Sidecar load failed: %1").arg(sidecarErr),
                             OpenSWMMVisLogMessage::LogMessageType::Warning);
            } else {
                onLogMessage(tr("Applied project settings from %1 (%2 ms).")
                                 .arg(QFileInfo(oswp).fileName())
                                 .arg(sidecarTimer.elapsed()),
                             OpenSWMMVisLogMessage::LogMessageType::Information);
                // The saved profiles open when the project was saved, once the open finishes.
                QTimer::singleShot(0, window, [this, window] { reopenProfiles(window); });
            }
        }
        // Slice RB.4 — when no sibling .oswp exists, optionally create
        // one capturing the canvas's current default state so the user
        // sees the project file in their file manager immediately on
        // open. Gated by Preferences/AutoCreateOswpOnOpen (default true).
        // The lazy-create path (first save → SWMMVisProjectWindow::saveAs)
        // remains the fallback if the preference is disabled.
        else if (!oswp.isEmpty()) {
            QSettings s;
            const bool autoCreate =
                s.value(QStringLiteral("Preferences/AutoCreateOswpOnOpen"), true).toBool();
            if (autoCreate) {
                QString sidecarErr;
                if (ProjectSerializer::saveToFile(oswp, window, &sidecarErr)) {
                    onLogMessage(
                        tr("Created sibling project file: %1").arg(QFileInfo(oswp).fileName()),
                        OpenSWMMVisLogMessage::LogMessageType::Information);
                } else {
                    onLogMessage(tr("Sidecar auto-create failed: %1").arg(sidecarErr),
                                 OpenSWMMVisLogMessage::LogMessageType::Warning);
                }
                if (!owner || owner->isClosing()) {
                    if (progress)
                        progress->finishAll();
                    return;
                }
            }
        }

        if (progress) {
            progress->finishStage(OpenStage::Sidecar);
            progress->setStage(OpenStage::Results, 0, tr("Opening results…"));
        }

        // Auto-discover sibling output files if the sidecar didn't restore any.
        // Check ResultsRead patterns (*.out) and any plugin-registered extensions.
        bool hasResultLayer = false;
        if (window->canvas()) {
            for (OpenSWMMVisLayer *l : window->canvas()->layers())
                if (qobject_cast<SWMMResultsLayer *>(l)) {
                    hasResultLayer = true;
                    break;
                }
        }
        if (!hasResultLayer && window->canvas() && window->modelLayer()) {
            auto *reg = openswmmvis::FileFilterRegistry::instance();
            // Collect all ResultsRead and ResultsWrite patterns (e.g. "*.out").
            QStringList patterns = reg->patternsFor(openswmmvis::FilterKind::ResultsRead);
            patterns += reg->patternsFor(openswmmvis::FilterKind::ResultsWrite);

            const QFileInfo fi(filePath);
            const QString base = fi.completeBaseName();
            const QDir dir = fi.absoluteDir();

            for (const QString &pat : patterns) {
                // Pattern is "*.ext" — build "basename.ext" and check if it exists.
                const QString ext = QString(pat).remove(QStringLiteral("*."));
                const QString candidate = dir.filePath(base + QStringLiteral(".") + ext);
                if (!QFileInfo::exists(candidate))
                    continue;

                auto *rl = new SWMMResultsLayer(candidate, window->modelLayer());
                rl->setName(QFileInfo(candidate).fileName());
                window->canvas()->addLayer(rl, /*pushUndo=*/false);
                QList<QString> rlW, rlE;
                if (rl->openResults(rlW, rlE)) {
                    rl->autoStretchColorRamp();
                    // Make the auto-loaded run this tab's active 1D results
                    // layer (default-only) so every analysis tool + the combo
                    // target it; also drive the transport for immediate scrub.
                    if (!window->activeResultsLayer())
                        window->setActiveResultsLayer(rl);
                    if (mAnimationController)
                        mAnimationController->setPrimaryLayer(rl);
                    onLogMessage(
                        tr("Auto-loaded results: %1").arg(QFileInfo(candidate).fileName()));
                }
                for (const QString &e : rlE)
                    onLogMessage(e, OpenSWMMVisLogMessage::LogMessageType::Warning);
                break; // load first match only
            }
        }

        // ── 2D mesh + previous-run HDF5 results auto-load ─────────────────────
        // Mesh Tiled LOD P1.2 — the .inp/[2D_MESH_FILE] parse and the
        // scene-geometry build (36 s combined on a 5M-triangle mesh) now run
        // on a worker thread; the mesh layer and any prior-run HDF5 results
        // join the canvas when attachMesh2DLayersAsync's completion handler
        // fires. Nothing below this call depends on the mesh being present.
        if (progress)
            progress->finishStage(OpenStage::Results);
        attachMesh2DLayersAsync(window, filePath, progress);

        syncMainWindowTitle(window);
        // See openUntitledProject(): this explicit maximize is needed only
        // when a hidden Welcome window prevented Qt's normal hand-off.
        // Keeping it at the open boundary leaves existing-tab activation to
        // QMdiArea, so selecting Welcome is a plain tab switch.
        window->showMaximized();
        ui->mdiAreaCentral->setActiveSubWindow(window);

        // Re-run the activation handler now that the engine is loaded.
        // addSubWindow() / setActiveSubWindow() can fire subWindowActivated
        // before loadModel() finishes, which sets mActiveProjectWindow and
        // makes the explicit re-call below trip the same-project guard in
        // onActiveSubWindowChanged, leaving status-bar widgets showing
        // pre-load defaults. Null the cache so the guard does not fire and
        // the hydration block (Flow Units / Offset Mode / Map Scale / CRS /
        // Engine Version) actually runs against the now-loaded engine.
        // Required by §M.1 trigger 1 (project open) — see Slice CX.
        mActiveProjectWindow = nullptr;
        onActiveSubWindowChanged(window);

        // Dev/testing hook — SWMMVIS_SNAPSHOT_SIMOPTS=<png> builds the
        // Simulation Options dialog non-modally, grabs it in-process (no
        // screen-recording permission needed), saves, and closes. Lets the
        // list/stack layout be verified without a human opening the menu.
        const QString soSnap = qEnvironmentVariable("SWMMVIS_SNAPSHOT_SIMOPTS");
        if (!soSnap.isEmpty() && window->modelLayer() && window->modelLayer()->engine()) {
            QTimer::singleShot(2500, this, [this, window, soSnap]() {
                auto *dlg = new SimulationOptionsDialog(window->modelLayer()->engine(),
                                                        window->modelLayer(),
                                                        window->engineVersion(), window, this);
                dlg->setAttribute(Qt::WA_DontShowOnScreen);
                dlg->show();
                QTimer::singleShot(600, dlg, [dlg, soSnap]() {
                    dlg->grab().save(soSnap);
                    dlg->close();
                    dlg->deleteLater();
                });
            });
        }
        if (owner && !owner->isClosing())
            owner->completeExtensionOpen();
    } else {
        window->close();
    }
}

void SWMMVis::attachMesh2DLayersAsync(SWMMVisProjectWindow *window, const QString &filePath,
                                      OpenProgressModel *progress)
{
    if (!window || !window->canvas() || !window->modelLayer()) {
        // No canvas/model ⇒ the three mesh stages will never run. Retire them
        // now or the open never reaches 100 and the bar never hides.
        if (progress)
            progress->finishAll();
        return;
    }

    // Worker → GUI handoff record. The layer is fully built (scene geometry,
    // BCs, name) on the worker and moved to the GUI thread before adoption.
    struct MeshOpenOutcome {
        SWMM2DMeshLayer *layer = nullptr; // null ⇒ no mesh (or parse error)
        QString sourcePath;
        QString errorMsg;
        QString warning;
        bool isExternal = false;
        int nVerts = 0;
        int nTris = 0;
        qint64 readMs = 0;
        qint64 buildMs = 0;
    };

    statusBar()->showMessage(tr("Loading 2D mesh from %1 …").arg(QFileInfo(filePath).fileName()));
    onSetProgressBarBusy(true);
    if (progress)
        progress->setStage(OpenStage::MeshParse, 0, tr("Parsing 2D mesh…"));
    onLogMessage(tr("Scanning %1 for a 2D mesh …").arg(QFileInfo(filePath).fileName()),
                 OpenSWMMVisLogMessage::LogMessageType::Information);
    QElapsedTimer meshTimer;
    meshTimer.start();

    // Progress notes from the worker thread — Message Log + status bar so the
    // long parse/build stages of a large mesh visibly advance. onLogMessage
    // appends to a GUI-thread model, hence the queued invoke. `this` is the
    // app-lifetime main window, so the capture cannot dangle.
    auto note = [this](const QString &msg) {
        qCInfo(lcLoadMesh).noquote() << msg; // mirror to opt-in telemetry
        QMetaObject::invokeMethod(
            this,
            [this, msg]() {
                onLogMessage(msg, OpenSWMMVisLogMessage::LogMessageType::Information);
                statusBar()->showMessage(msg);
            },
            Qt::QueuedConnection);
    };

    QPointer<SWMMVisProjectWindow> win(window);
    auto *watcher = new QFutureWatcher<MeshOpenOutcome>(this);
    QPointer<OpenProgressModel> progressGuard(progress);
    connect(
        watcher, &QFutureWatcherBase::finished, this,
        [this, watcher, win, filePath, meshTimer, progressGuard]() {
            // With the mesh here, or none, the project has the ground it will have.
            const auto opened = qScopeGuard([win] {
                if (win)
                    win->offerOnlineTerrain();
            });
            // The worker's parse + Phase-A build are both done by the time this
            // fires, whatever the outcome.
            if (progressGuard) {
                progressGuard->finishStage(OpenStage::MeshParse);
                progressGuard->finishStage(OpenStage::MeshSceneA);
            }
            // result() rethrows a worker exception on the GUI thread; a 2dm parse
            // or layer build that runs out of memory must degrade to a log
            // message, not std::terminate.
            MeshOpenOutcome out;
            try {
                out = watcher->result();
            } catch (const std::exception &e) {
                out.errorMsg =
                    tr("Loading the 2D mesh failed: %1").arg(QString::fromUtf8(e.what()));
            }
            watcher->deleteLater();

            if (!out.warning.isEmpty())
                onLogMessage(out.warning, OpenSWMMVisLogMessage::LogMessageType::Warning);

            if (!out.layer) {
                // No mesh in this model (silent) or a malformed/broken reference
                // (warning — same severity the synchronous path used). Either way
                // Phase B will never run, so close the open out.
                if (progressGuard)
                    progressGuard->finishAll();
                onSetProgressBarBusy(false);
                statusBar()->clearMessage();
                if (!out.errorMsg.isEmpty())
                    onLogMessage(out.errorMsg, OpenSWMMVisLogMessage::LogMessageType::Warning);
                // A previous run's .h5 is still worth reopening: the HDF5
                // source carries its own geometry, so 2D results don't need
                // the mesh layer to have built.
                if (win && win->canvas())
                    maybeLoad2DResults(win.data(), filePath);
                return;
            }

            // Hidden-until-adopted: the window may have closed mid-load.
            if (!win || !win->canvas() || !win->modelLayer()) {
                if (progressGuard)
                    progressGuard->finishAll();
                onSetProgressBarBusy(false);
                statusBar()->clearMessage();
                delete out.layer;
                return;
            }
            SWMMVisProjectWindow *window = win.data();

            SWMM2DMeshLayer *meshLayer = out.layer;
            // Mesh coordinates are in the model CRS; the layer reprojects to
            // canvas CRS when populating the scene. SRS assignment stays on the
            // GUI thread — a QObject child cannot be created cross-thread.
            if (window->modelLayer()->srs())
                meshLayer->setSRS(
                    new SpatialReferenceSystem(*window->modelLayer()->srs(), meshLayer),
                    /*ownsSRS=*/true);
            // Apply the display state the project saved for this mesh (stashed by
            // ProjectSerializer::applySession). Before attachMeshLayer(), whose
            // connections would report the restore as a project change.
            const QJsonArray pendingMeshes = window->pendingMeshLayersRestore();
            for (const QJsonValue &v : pendingMeshes) {
                const QJsonObject entry = v.toObject();
                if (SimulationRunner::sameFilePath(
                        entry.value(QStringLiteral("sourcePath")).toString(),
                        meshLayer->sourcePath()))
                    ProjectSerializer::applyMeshLayerState(entry, meshLayer);
            }
            window->clearPendingMeshLayersRestore();
            window->canvas()->addLayer(meshLayer, /*pushUndo=*/false);
            // A model with no node coordinates (a deck that holds only a 2D mesh)
            // gave the open nothing to frame, so the map is still on its default
            // view, or on a view a project saved from it. Frame the mesh, unless
            // the view already shows it at a usable size.
            if (!window->modelLayer()->extent().isValid()) {
                const MapExtent view = window->canvas()->extent();
                const MapExtent mesh = window->canvas()->layerExtentInCanvasCRS(meshLayer);
                const bool shown = view.isValid() && mesh.isValid() && view.intersects(mesh) &&
                                   (mesh.width() * 100.0 >= view.width() ||
                                    mesh.height() * 100.0 >= view.height());
                if (!shown)
                    window->zoomToFullExtent();
            }
            // Mesh edits must dirty the project, or Run's auto-save is skipped and
            // the engine re-reads the stale .inp.
            //
            // pristine=true: this layer was parsed from the same file the engine
            // opened, so the two meshes agree and a save need not re-push the whole
            // mesh (which costs O(nVerts x nTris) inside the engine) until the user
            // actually edits something. The import and generation paths must NOT
            // pass this — there the engine still holds the old mesh.
            window->attachMeshLayer(meshLayer, /*pristine=*/true);

            // Dev/testing hook — SWMMVIS_SNAPSHOT_MESHSTYLE=<png> opens the mesh
            // layer's style dialog (Symbology tab shows the per-sublayer
            // Swmm2DMeshStylePanel tabs) and grabs it in-process. Verifies the
            // styling UI without a human navigating menus.
            const QString mStyleSnap = qEnvironmentVariable("SWMMVIS_SNAPSHOT_MESHSTYLE");
            if (!mStyleSnap.isEmpty()) {
                QTimer::singleShot(1500, this,
                                   [this, mStyleSnap, ml = QPointer<SWMM2DMeshLayer>(meshLayer)]() {
                                       if (!ml)
                                           return;
                                       auto *dlg = new openswmmvis::ui::LayerStyleDialog(
                                           ml.data(), QStringLiteral("mesh.fill"), this);
                                       dlg->setAttribute(Qt::WA_DontShowOnScreen);
                                       dlg->resize(560, 1380);
                                       dlg->show();
                                       QTimer::singleShot(700, dlg, [dlg, mStyleSnap]() {
                                           dlg->grab().save(mStyleSnap);
                                           dlg->close();
                                           dlg->deleteLater();
                                       });
                                   });
            }

            // Background pyramid (overview) rebuilds — mirror the raster
            // overview-build UX: busy bar + status message + a log line each way.
            // Triggered from the layer-properties "Rebuild pyramid" button.
            connect(meshLayer, &SWMM2DMeshLayer::overviewBuildStarted, this,
                    [this](const QString &name) {
                        onLogMessage(tr("Building mesh pyramid for %1 …").arg(name),
                                     OpenSWMMVisLogMessage::LogMessageType::Information);
                        statusBar()->showMessage(tr("Building mesh pyramid for %1 …").arg(name));
                        onSetProgressBarBusy(true);
                    });
            connect(meshLayer, &SWMM2DMeshLayer::overviewBuildFinished, this,
                    [this, ml = QPointer<SWMM2DMeshLayer>(meshLayer)](bool ok) {
                        onSetProgressBarBusy(false);
                        statusBar()->clearMessage();
                        const QString name = ml ? ml->name() : tr("mesh");
                        onLogMessage(ok ? tr("Mesh pyramid ready: %1").arg(name)
                                        : tr("Mesh pyramid rebuild failed: %1").arg(name),
                                     ok ? OpenSWMMVisLogMessage::LogMessageType::Information
                                        : OpenSWMMVisLogMessage::LogMessageType::Warning);
                    });

            qCInfo(lcLoadMesh).noquote()
                << QStringLiteral("mesh load timing (ms): read=%1 sceneBuild=%2 "
                                  "(verts=%3 tris=%4 source=%5)")
                       .arg(out.readMs)
                       .arg(out.buildMs)
                       .arg(out.nVerts)
                       .arg(out.nTris)
                       .arg(out.sourcePath.isEmpty() ? QStringLiteral("inline") : out.sourcePath);
            endFileOpen(
                out.sourcePath.isEmpty() ? filePath : out.sourcePath, true,
                tr("2D mesh: %1 vertices, %2 triangles, %3")
                    .arg(out.nVerts)
                    .arg(out.nTris)
                    .arg(out.isExternal ? QFileInfo(out.sourcePath).fileName() : tr("inline")),
                meshTimer.elapsed());

            // Progressive load Phase B — the coarse pyramid is on screen; finish
            // the wireframe, spatial index and editing structures on a worker.
            // Busy bar + notes bracket the background stage so the user sees the
            // load is still progressing.
            statusBar()->showMessage(
                tr("2D mesh visible (coarse) — finishing wireframe and spatial "
                   "index in the background …"));
            onSetProgressBarBusy(true);
            if (progressGuard)
                progressGuard->setStage(OpenStage::MeshSceneB, 0, tr("Finishing mesh index…"));
            onLogMessage(tr("2D mesh visible (coarse) — finishing wireframe and "
                            "spatial index in the background …"),
                         OpenSWMMVisLogMessage::LogMessageType::Information);
            QElapsedTimer finishTimer;
            finishTimer.start();
            connect(
                meshLayer, &SWMM2DMeshLayer::sceneGeometryReady, this,
                [this, finishTimer, progressGuard, ml = QPointer<SWMM2DMeshLayer>(meshLayer)]() {
                    if (progressGuard)
                        progressGuard->finishStage(OpenStage::MeshSceneB);
                    onSetProgressBarBusy(false);
                    statusBar()->clearMessage();
                    onLogMessage(tr("2D mesh fully ready: wireframe, spatial "
                                    "index and editing structures built "
                                    "(%1 s).")
                                     .arg(finishTimer.elapsed() / 1000.0, 0, 'f', 1),
                                 OpenSWMMVisLogMessage::LogMessageType::Information);
                    qCInfo(lcLoadMesh).noquote()
                        << QStringLiteral("deferred geometry ready in %1 ms (%2)")
                               .arg(finishTimer.elapsed())
                               .arg(ml ? ml->name() : QStringLiteral("mesh"));
                });
            meshLayer->finishSceneGeometryAsync();
            // finishSceneGeometryAsync() is a no-op when the geometry was already
            // complete (a small mesh builds it in the ctor), and then
            // sceneGeometryReady never fires. Close the stage out here or the
            // indicator waits forever on a signal that is not coming.
            if (meshLayer->sceneGeometryComplete() && progressGuard)
                progressGuard->finishStage(OpenStage::MeshSceneB);

            // Dev/testing hook (pairs with SWMMVIS_OPEN_ON_STARTUP) — press
            // Execute once the mesh lands, so the long-run harness
            // (tests/output/gui_perf_2026-09-09/run_gui_bellinge.sh) can time and
            // watch a GUI run with nobody at the keyboard and without granting the
            // terminal macOS Accessibility (System Events refuses menu clicks and
            // keystrokes otherwise). No-op unless the env var is set.
            if (qEnvironmentVariableIsSet("SWMMVIS_RUN_ON_STARTUP"))
                QTimer::singleShot(1500, this, [this]() { ui->actionExecute->trigger(); });

            // Dev/testing hook (pairs with SWMMVIS_OPEN_ON_STARTUP) — zoom to the
            // full extent once the mesh lands and save an in-process canvas grab.
            // QWidget::grab() runs the real paint pipeline (QSG render +
            // framebuffer composite) without needing macOS screen-recording
            // permission, giving pixel-true evidence of what the app draws on its
            // forced OpenGL backend. No-op unless the env var is set.
            const QString snapPath = qEnvironmentVariable("SWMMVIS_STARTUP_SNAPSHOT");
            if (!snapPath.isEmpty()) {
                MapCanvas *canvas = window->canvas();
                canvas->zoomToFullExtent();
                // Optional SWMMVIS_STARTUP_SNAPSHOT_ZOOM=<factor> zooms into the
                // mesh center by that linear fraction before grabbing — lets the
                // harness evidence zoom-gated detail (wireframe/vertices) that is
                // hidden at full extent.
                const double zf = qEnvironmentVariable("SWMMVIS_STARTUP_SNAPSHOT_ZOOM").toDouble();
                if (zf > 0.0 && zf < 1.0) {
                    const MapExtent e = canvas->extent();
                    const double w = e.width() * zf, h = e.height() * zf;
                    canvas->setExtent(MapExtent(e.centerX() - w / 2.0, e.centerY() - h / 2.0,
                                                e.centerX() + w / 2.0, e.centerY() + h / 2.0));
                }
                // Grab the whole main window (canvas + Message Log dock) so the
                // snapshot also evidences the load-progress notes.
                QTimer::singleShot(2000, this, [this, snapPath]() {
                    grab().save(snapPath);
                    qCInfo(lcLoadMesh).noquote()
                        << QStringLiteral("startup snapshot saved to %1").arg(snapPath);
                });
            }

            // Surface previous-run HDF5 depth results so the user can
            // scrub without re-running.
            maybeLoad2DResults(window, filePath);
        });
    watcher->setFuture(QtConcurrent::run([filePath, note]() -> MeshOpenOutcome {
        MeshOpenOutcome out;
        QElapsedTimer t;
        t.start();
        // A GeoPackage or HDF5 model is read through its .inp text, where the mesh is inline.
        QString textError;
        const QString textPath = openswmmvis::containerModelText(filePath, &textError);
        mesh::InpMeshReadResult meshRead;
        if (textPath.isEmpty())
            meshRead.errorMsg = textError;
        else
            meshRead = mesh::InpMeshReader::read(textPath);
        // The container holds the mesh; the text is only how it was read.
        if (meshRead.hasMesh && textPath != filePath) {
            meshRead.sourcePath = filePath;
            meshRead.isExternal = false;
        }
        out.readMs = t.elapsed();
        out.errorMsg = meshRead.errorMsg;
        out.warning = meshRead.warning;
        if (!meshRead.hasMesh) {
            if (out.errorMsg.isEmpty())
                note(QCoreApplication::translate("SWMMVis", "No 2D mesh sections in this model."));
            return out;
        }

        note(QCoreApplication::translate("SWMMVis",
                                         "2D mesh parsed: %L1 vertices, %L2 triangles (%3 s) — "
                                         "building scene geometry, spatial index and LOD pyramid …")
                 .arg(meshRead.mesh.vertices.size())
                 .arg(meshRead.mesh.triangles.size())
                 .arg(out.readMs / 1000.0, 0, 'f', 1));

        out.sourcePath = meshRead.sourcePath;
        out.isExternal = meshRead.isExternal;

        // Mesh XY are in project-CRS units (no conversion needed): the
        // engine multiplies by 0.3048 itself in SurfaceRouter2D::initialize
        // when SWMM FLOW_UNITS is US.
        t.restart();
        // Progressive load: Phase A only — triangles + LOD pyramid, so the
        // layer can join the canvas and render its coarse levels right away;
        // finishSceneGeometryAsync() (kicked after adoption below) builds
        // the wireframe/spatial-index/editing structures in the background.
        auto *meshLayer = new SWMM2DMeshLayer(std::move(meshRead.mesh), meshRead.sourcePath,
                                              /*parent=*/nullptr,
                                              /*deferHeavyGeometry=*/true);
        out.buildMs = t.elapsed();
        note(QCoreApplication::translate("SWMMVis",
                                         "2D mesh display geometry + LOD pyramid ready (%1 s) — "
                                         "adding layer to the map …")
                 .arg(out.buildMs / 1000.0, 0, 'f', 1));
        // Issue #155 — remember whether the mesh file declared SI. The engine
        // skips its FLOW_UNITS ft→m mesh scaling when it did, which decides
        // how 2D RESULTS coordinates relate to the model's units.
        meshLayer->setMeshUnitsSI(mesh::unitsHeaderIsSI(meshRead.unitsHeader));
        meshLayer->setExternalMesh(meshRead.isExternal);
        meshLayer->setActiveMesh(true);
        // Slice §V.VD.1 — preload any parsed [2D_BOUNDARY_CONDITIONS] into
        // the layer's BC SoA. With the deferred build the BC slots don't
        // exist yet, so size against the triangle count directly.
        if (meshRead.edgeBCs.size() == mesh::edgeSlotCount(meshLayer->triangleCount()))
            meshLayer->edgeBCsMutable() = meshRead.edgeBCs;
        meshLayer->setName(meshRead.sourcePath.isEmpty()
                               ? QStringLiteral("Mesh (inline)")
                               : QFileInfo(meshRead.sourcePath).fileName());
        out.nVerts = meshLayer->vertexCount();
        out.nTris = meshLayer->triangleCount();
        // Hand the fully-built QObject to the GUI thread; only the owning
        // (worker) thread may push it (Qt moveToThread contract).
        meshLayer->moveToThread(qApp->thread());
        out.layer = meshLayer;
        return out;
    }));
}

namespace
{

/**
 * @brief Infer meters per authored mesh coordinate for a 2D source without explicit CRS metadata.
 * @param window Optional borrowed project; absent model/engine or unit-query failure returns one.
 * @return One for SI model or first loaded mesh declaring SI; otherwise 0.3048 for US model.
 * Without a mesh, US flow units alone imply scaling. Uses first mesh rather than active-mesh
 * identity, does not read HDF5 metadata or transform coordinates; caller applies this fallback
 * only where source metadata does not already define its own factor.
 */
double undeclared2DCoordinateScale(SWMMVisProjectWindow *window)
{
    if (!window || !window->modelLayer() || !window->modelLayer()->engine())
        return 1.0;

    int unitSystem = 1; // 0 = US/imperial, 1 = SI/metric
    if (swmm_get_unit_system(window->modelLayer()->engine(), &unitSystem) != 0)
        return 1.0;
    if (unitSystem != 0)
        return 1.0; // SI project: the engine applied no mesh scaling

    // A metric mesh file suppresses the scaling even on a US project — and the
    // engine's own InpWriter emits `;; UNITS: SI (m)` once the mesh has been
    // scaled, so this is the round-trip path, not an exotic one.
    if (window->canvas()) {
        for (OpenSWMMVisLayer *l : window->canvas()->layers()) {
            if (auto *m = qobject_cast<SWMM2DMeshLayer *>(l))
                return m->meshUnitsSI() ? 1.0 : swmmunits::kFtToM;
        }
    }
    // No mesh layer to consult (results loaded without one): FLOW_UNITS alone
    // is the engine's rule in the overwhelmingly common case.
    return swmmunits::kFtToM;
}

} // namespace

void SWMMVis::maybeLoad2DResults(SWMMVisProjectWindow *window, const QString &filePath,
                                 const QString &h5Override)
{
    load2DResultsForAttempt(window, filePath, h5Override, {});
}

void SWMMVis::load2DResultsForAttempt(SWMMVisProjectWindow *window, const QString &filePath,
                                      const QString &h5Override,
                                      const std::function<bool()> &stillCurrent)
{
    const QPointer<SWMMVis> self(this);
    const QPointer<SWMMVisProjectWindow> owner(window);
    const auto valid = [&] {
        return self && owner && !owner->isClosing() && owner->canvas() &&
               (!stillCurrent || stillCurrent());
    };
    if (!valid())
        return;
    // An explicit add (Import ▸ Add 2D Results…) names its own file; the
    // project-open pass resolves one from the model instead.
    const bool explicitAdd = !h5Override.isEmpty();

    // The .h5 comes from [2D_OPTIONS] OUTPUT_FILE; when that is absent or
    // stale, fall back to the entry the project sidecar persisted (stashed
    // on the window by ProjectSerializer::applySession).
    const QJsonArray pending = window->pending2DResultsRestore();
    QString h5Path = h5Override;
    if (!explicitAdd) {
        QElapsedTimer twoDScanTimer;
        twoDScanTimer.start();
        h5Path = SimulationRunner::parseTwoDOutputFile(filePath);
        qCDebug(lcLoadGui) << "parseTwoDOutputFile (GUI-thread .inp scan):"
                           << twoDScanTimer.elapsed() << "ms";
        // A run's own file, left open, is newer than the one the model names.
        const auto ownFile = [](const QString &p) {
            return QFileInfo(p).dir().dirName().endsWith(QLatin1String(".results"));
        };
        const bool named = !h5Path.isEmpty() && QFileInfo::exists(h5Path);
        for (const QJsonValue &v : pending) {
            const QString p = v.toObject().value(QStringLiteral("path")).toString();
            if (!p.isEmpty() && (!named || ownFile(p)) && QFileInfo::exists(p)) {
                h5Path = p;
                break;
            }
        }
    }

    // One results layer per file: re-adding an open .h5 focuses it instead of
    // stacking a duplicate that would fight it for the animation slider.
    if (explicitAdd && window->canvas()) {
        const QString wanted = QFileInfo(h5Path).absoluteFilePath();
        for (OpenSWMMVisLayer *l : window->canvas()->layers()) {
            auto *r2d = qobject_cast<SWMM2DResultsLayer *>(l);
            if (!r2d)
                continue;
            auto *src = dynamic_cast<HDF5Mesh2DSource *>(r2d->source());
            if (!src || QFileInfo(src->path()).absoluteFilePath() != wanted)
                continue;
            window->setActive2DResultsLayer(r2d);
            if (!valid()) return;
            onLogMessage(tr("2D results already loaded: %1").arg(QFileInfo(h5Path).fileName()));
            return;
        }
    }
    if (h5Path.isEmpty()) {
        onLogMessage(tr("2D results auto-load skipped: no [2D_OPTIONS] "
                        "OUTPUT_FILE in %1")
                         .arg(QFileInfo(filePath).fileName()));
    } else if (!QFileInfo::exists(h5Path)) {
        onLogMessage(tr("2D results auto-load skipped: file does not "
                        "exist (resolved: %1)")
                         .arg(h5Path));
    } else {
        auto h5Src = std::make_unique<HDF5Mesh2DSource>();
        if (h5Src->open(h5Path)) {
            // Anchor the HDF5 source's time axis to the engine's
            // simulation start so the global animation slider's
            // QDateTime ticks map to 2D frame indices. Without
            // this, source->simTimeAt() returns invalid for every
            // frame and SWMM2DResultsLayer::setCurrentSimTime
            // silently no-ops on every slider scrub.
            if (window->modelLayer() && window->modelLayer()->engine()) {
                double startOA = 0.0;
                if (swmm_get_start_time(window->modelLayer()->engine(), &startOA) == SWMM_OK &&
                    startOA > 0.0) {
                    // UTC, NOT LocalTime — matches every other SWMM
                    // DateTime conversion in this codebase (see
                    // core/swmmdatetime.h). A LocalTime epoch here
                    // was inconsistent with simulationrunner.cpp's
                    // oaDateToQDateTime() and HDF5Mesh2DSource::
                    // simTimeAt(), both UTC.
                    const QDateTime simStart = openswmmvis::core::swmmDateTimeToQDateTime(startOA);
                    if (simStart.isValid()) {
                        h5Src->setSimulationStart(simStart);
                        onLogMessage(
                            tr("2D layer time anchor: %1").arg(simStart.toString(Qt::ISODate)));
                        if (!valid())
                            return;
                    }
                }
            }

            // Cache the bare source pointer (setSource swallows ownership).
            IMesh2DSource *srcRaw = h5Src.get();
            auto *resLayer = new SWMM2DResultsLayer(QStringLiteral("2D Results"), nullptr);
            const QPointer<SWMM2DResultsLayer> result(resLayer);
            bool adopted = false;
            const auto discardUnadopted = qScopeGuard([&] {
                if (adopted || !result)
                    return;
                if (owner && owner->canvas()) {
                    const int index = owner->canvas()->layers().indexOf(result);
                    if (index >= 0) {
                        const QPointer<OpenSWMMVisLayer> taken(owner->canvas()->takeLayer(index, false));
                        if (taken)
                            taken->deleteLater();
                        return;
                    }
                }
                if (result)
                    result->deleteLater();
            });
            const auto alive = [&] { return valid() && result; };
            resLayer->setAsyncSurface(true); // fit frames off the GUI thread
            if (!alive()) return;
            resLayer->setAsyncOpen(true); // 3D 10M open: build the scene off the GUI thread
            // Tag with the backing .h5 so a later live run REUSES this
            // layer instead of stacking a duplicate (one results layer
            // per file — see the twoDInitialized handler).
            resLayer->setProperty("snoopy_h5_path", QFileInfo(h5Path).absoluteFilePath());
            if (!alive()) return;
            // Issue #155 — set BEFORE setSource so the first geometry
            // build already uses it. A file written by engine 6.0+ carries
            // its own /crs factor and ignores this.
            resLayer->setFallbackCoordinateScale(undeclared2DCoordinateScale(window));
            if (!alive()) return;
            // 3D 10M open (2026-12-23): the layer's scene build finds the peak frame and the
            // ramp's top (scanned here, on the GUI thread, before) and applies them at the
            // adoption, where this line is logged.
            resLayer->setTuneToPeakOnOpen(true);
            const QString h5Name = QFileInfo(h5Path).fileName();
            connect(
                resLayer, &SWMM2DResultsLayer::tunedToPeak, this,
                [this, resLayer, h5Name](int frames, int peakFrame, double peakDepth) {
                    onLogMessage(tr("Loaded 2D results: %1 (%2 frames, "
                                    "peak depth %3 mm at frame %4, "
                                    "peak velocity %5 mm/s)")
                                     .arg(h5Name)
                                     .arg(frames)
                                     .arg(peakDepth * 1000.0, 0, 'f', 2)
                                     .arg(peakFrame)
                                     .arg(resLayer->maxVelocity() * 1000.0, 0, 'f', 3));
                },
                Qt::SingleShotConnection);
            // 3D 10M open (D5-O1, 2026-12-23): a window showing its 3D view takes the mesh's
            // topology from the scene build, before the adoption (asked before setSource: the
            // worker may hand it over before addLayer on a small mesh).
            resLayer->setTopologyHandOver(window->mapRenderer() ==
                                          SWMMVisProjectWindow::MapRenderer::Scene3D);
            resLayer->setSource(std::move(h5Src));
            if (!alive() || result->source() != srcRaw) return;
            // Outputs inherit the model's CRS so the
            // Properties window shows a real CRS and any
            // reprojection logic matches the input.
            if (window->modelLayer() && window->modelLayer()->srs())
                resLayer->setSRS(new SpatialReferenceSystem(*window->modelLayer()->srs(), resLayer),
                                 /*ownsSRS=*/true);
            if (!alive() || result->source() != srcRaw) return;
            window->canvas()->addLayer(resLayer, /*pushUndo=*/false);
            if (!alive() || result->source() != srcRaw) return;

            // Honor the model's DRY_DEPTH so the GUI render
            // threshold (cells AND velocity/flow vectors) matches
            // what the solver considers wet — without this, the GUI
            // default clips shallow runs invisibly. Prefer the live
            // engine handle; when none is attached (opened a model
            // without running), read [2D_OPTIONS] DRY_DEPTH straight
            // from the .inp. Otherwise retain the fixed layer default.
            double engineDry = 0.0;
            const double inpDry =
                SimulationRunner::parseTwoDOption(filePath, QStringLiteral("DRY_DEPTH")).toDouble();
            if (window->modelLayer() && window->modelLayer()->engine() &&
                swmm_2d_get_dry_depth(window->modelLayer()->engine(), &engineDry) == SWMM_OK &&
                engineDry > 0.0) {
                resLayer->setDryDepth(engineDry);
                if (!alive() || result->source() != srcRaw) return;
            } else if (inpDry > 0.0) {
                resLayer->setDryDepth(inpDry);
                if (!alive() || result->source() != srcRaw) return;
            }

            // Apply the project sidecar's persisted settings and
            // sublayer styles (stashed by ProjectSerializer::
            // applySession) before the layer's auto-tune at the
            // adoption, which keeps a maximum depth set here, so the
            // saved values win and the layer reopens looking as it was left.
            const QString h5Canon = QFileInfo(h5Path).absoluteFilePath();
            for (const QJsonValue &pv : pending) {
                const QJsonObject r = pv.toObject();
                const QString rp = r.value(QStringLiteral("path")).toString();
                if (rp.isEmpty() || QFileInfo(rp).absoluteFilePath() != h5Canon)
                    continue;
                if (r.contains(QStringLiteral("name")))
                    resLayer->setName(r.value(QStringLiteral("name")).toString());
                if (!alive() || result->source() != srcRaw) return;
                if (r.contains(QStringLiteral("visible")))
                    resLayer->setVisible(r.value(QStringLiteral("visible")).toBool());
                if (!alive() || result->source() != srcRaw) return;
                if (r.contains(QStringLiteral("opacity")))
                    resLayer->setOpacity(r.value(QStringLiteral("opacity")).toDouble());
                if (!alive() || result->source() != srcRaw) return;
                if (r.value(QStringLiteral("dryDepth")).toDouble() > 0.0)
                    resLayer->setDryDepth(r.value(QStringLiteral("dryDepth")).toDouble());
                if (!alive() || result->source() != srcRaw) return;
                resLayer->restoreWaterDisplayPolicy(
                    r.value(QStringLiteral("waterDisplayPolicy")).toObject());
                if (!alive() || result->source() != srcRaw) return;
                if (r.value(QStringLiteral("maxDepth")).toDouble() > 0.0)
                    resLayer->setMaxDepth(r.value(QStringLiteral("maxDepth")).toDouble());
                if (!alive() || result->source() != srcRaw) return;
                if (r.value(QStringLiteral("maxVelocity")).toDouble() > 0.0)
                    resLayer->setMaxVelocity(r.value(QStringLiteral("maxVelocity")).toDouble());
                if (!alive() || result->source() != srcRaw) return;
                const QJsonObject subs = r.value(QStringLiteral("sublayers")).toObject();
                if (!subs.isEmpty())
                    OpenSWMM::Render::ISublayerHost::loadSublayersFromJson(*resLayer, subs);
                if (!alive() || result->source() != srcRaw) return;
                onLogMessage(tr("2D results style restored from project."));
                if (!alive() || result->source() != srcRaw) return;
                break;
            }
            // Only the project-open pass consumes the sidecar's pending
            // restore; an explicit add must leave it for the auto-load.
            if (!explicitAdd)
                window->clearPending2DResultsRestore();
            if (!alive() || result->source() != srcRaw) return;

            // Make this the tab's active 2D results layer so the 2D
            // analysis combo + cell-pick tool + mesh profile target it.
            // An auto-load only claims the slot when it is still empty;
            // an explicit add is the user naming what they want to look
            // at, so it takes the slot outright (matching the 1D
            // Add SWMM Results behavior).
            if (explicitAdd || !window->active2DResultsLayer())
                window->setActive2DResultsLayer(resLayer);
            if (!alive() || result->source() != srcRaw) return;

            // CF.MVP-fix.1 — register the 2D layer as the
            // animation controller's fallback driver so the
            // play/pause/slider toolbar ticks 2D frames even
            // when no 1D .out results are loaded.
            if (mAnimationController && !mAnimationController->primaryLayer()) {
                mAnimationController->setFallback2DLayer(resLayer);
                if (!alive() || result->source() != srcRaw) return;
            }
            adopted = true;
        } else {
            onLogMessage(tr("Found 2D output file but failed to open: %1").arg(h5Path),
                         OpenSWMMVisLogMessage::LogMessageType::Warning);
        }
    }
}

void SWMMVis::openProjectFile(const QString &oswpPath)
{
    // The project dispatches one async .inp open per layer; each reports its
    // own start / success / failure + busy indicator via openSingleINP. Here
    // we only announce the project itself and time the JSON parse.
    QElapsedTimer parseTimer;
    parseTimer.start();
    onLogMessage(tr("Opening project %1 …").arg(QFileInfo(oswpPath).fileName()),
                 OpenSWMMVisLogMessage::LogMessageType::Information);

    QFile f(oswpPath);
    if (!f.open(QIODevice::ReadOnly)) {
        onLogMessage(QStringLiteral("Cannot open project file: %1").arg(oswpPath),
                     OpenSWMMVisLogMessage::LogMessageType::Error);
        return;
    }

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (doc.isNull() || !doc.isObject()) {
        const QString detail =
            doc.isNull() ? err.errorString() : tr("The project root must be a JSON object.");
        onLogMessage(QStringLiteral("Invalid project file: %1").arg(detail),
                     OpenSWMMVisLogMessage::LogMessageType::Error);
        return;
    }

    mRecentFiles.removeAll(oswpPath);
    mRecentFiles.prepend(oswpPath);
    onRecentFilesSizeChanged();
    saveSettings();

    // Preserve the selected project's session index; a neighboring sidecar may
    // describe another project and must not replace the user's chosen state.
    const auto root = doc.object();
    QList<QPair<QString, int>> inputs;
    if (root.contains(QStringLiteral("sessions"))) {
        if (!root.value(QStringLiteral("sessions")).isArray()) {
            onLogMessage(tr("The project sessions value must be an array."),
                         OpenSWMMVisLogMessage::LogMessageType::Error);
            return;
        }
        const auto sessions = root.value(QStringLiteral("sessions")).toArray();
        for (qsizetype index = 0; index < sessions.size(); ++index) {
            const QString path =
                sessions.at(index).toObject().value(QStringLiteral("inpPath")).toString();
            if (!path.isEmpty())
                inputs.append({path, int(index)});
        }
    } else {
        const auto rootInput = root.value(QStringLiteral("inpPath")).toString();
        if (!rootInput.isEmpty())
            inputs.append({rootInput, 0});
        for (const auto &value : root.value(QStringLiteral("layers")).toArray()) {
            const auto path = value.toObject().value(QStringLiteral("path")).toString();
            if (!path.isEmpty())
                inputs.append({path, 0});
        }
    }
    qCInfo(lcLoadProject).noquote() << QStringLiteral("%1: parsed %2 layer entrie(s) in %3 ms")
                                           .arg(QFileInfo(oswpPath).fileName())
                                           .arg(inputs.size())
                                           .arg(parseTimer.elapsed());
    for (const auto &entry : std::as_const(inputs)) {
        const auto inputPath = ProjectSerializer::resolveStoredPath(entry.first, oswpPath);
        openSingleINP(inputPath, oswpPath, entry.second);
    }
}

void SWMMVis::onOpenRecentFile(QAction *action)
{
    // QMenu::triggered emits the triggered QAction* directly; relying on
    // sender() gives us the menu, not the action, so the path lookup was
    // coming back empty and nothing opened. Take the parameter instead.
    if (!action)
        return;
    const QString path = action->data().toString();
    // Skip non-recent-file entries in the same menu (separator + Clear
    // has its own connection and empty data).
    if (path.isEmpty())
        return;
    onOpenProject(path);
}

/*!
 * \brief Tab tooltips carry the model's full path, because the tab label is
 *        only its base name — two models of the same name from different
 *        folders look identical otherwise.
 */
/*!
 * \brief Main-window title for \a pw: "SWMMVis — <name> — <folder>".
 *
 * The sub-window title is only the base name (plus the dirty `*`), so the
 * folder is what tells two same-named models apart. Appended rather than
 * substituted, so the name still comes first where it is scanned. Three call
 * sites used to build this string independently — the open boundary, the
 * rename/dirty hook and tab activation — which is how they would drift.
 */
void SWMMVis::syncMainWindowTitle(SWMMVisProjectWindow *pw)
{
    if (!pw) {
        setWindowTitle(QStringLiteral("SWMMVis"));
        return;
    }
    const QString path = pw->modelFilePath();
    if (path.isEmpty()) {
        setWindowTitle(QStringLiteral("SWMMVis — %1").arg(pw->windowTitle()));
        return;
    }
    setWindowTitle(
        QStringLiteral("SWMMVis — %1 — %2")
            .arg(pw->windowTitle(), QDir::toNativeSeparators(QFileInfo(path).absolutePath())));
}

void SWMMVis::refreshProjectTabToolTips()
{
    openswmmvis::ui::refreshSubWindowTabToolTips(
        ui->mdiAreaCentral, [](QMdiSubWindow *sub) -> QString {
            auto *pw = qobject_cast<SWMMVisProjectWindow *>(sub);
            return pw ? pw->modelFilePath() : QString();
        });
}

void SWMMVis::onActiveSubWindowChanged(QMdiSubWindow *window)
{
    // Perf-plan Phase 0: this rebind pass runs 3x per file open and touches
    // every dock — time each invocation so the tail is visible in profiles.
    QElapsedTimer rebindTimer;
    rebindTimer.start();
    const auto logRebind = qScopeGuard([&rebindTimer, window] {
        qCDebug(lcLoadGui) << "onActiveSubWindowChanged:" << rebindTimer.elapsed() << "ms"
                           << (window ? window->metaObject()->className() : "null");
    });

    // Closing a tab shifts every later tab's index, so tooltips set against
    // the old positions would name the wrong model. This fires on add, remove
    // and activate alike, which is exactly when the mapping can move.
    refreshProjectTabToolTips();

    auto *pw = qobject_cast<SWMMVisProjectWindow *>(window);

    // The meshing panel belongs to one project: another project becoming active closes it
    // (settings saved). A null window is only focus leaving the MDI area (into the panel).
    if (mMeshPanel && pw && mMeshPanel->projectWindow() != pw)
        closeMeshPanel();

    // Main-window title follows the active MDI tab so macOS / Linux
    // window managers and the Window menu's app-name slot reflect
    // what the user's looking at. Welcome and "no project" both show
    // the bare app name. Project windows show "SWMMVis — <title>"
    // where <title> is the sub-window's title (carries the dirty `*`
    // from Slice A, so the user can see unsaved-changes state at a
    // glance).
    if (pw) {
        syncMainWindowTitle(pw);
    } else if (window) {
        // Welcome or other non-project sub-window active.
        setWindowTitle(QStringLiteral("SWMMVis"));
    }

    // QMdiArea fires subWindowActivated(nullptr) any time focus moves outside
    // the MDI area (e.g. clicking a dock widget) — not just when projects
    // close. Treat null as "all project windows really gone" only if there
    // are no project windows left in the area; otherwise keep the current
    // bindings intact so the Layers dock and status-bar widgets persist
    // through transient focus changes.
    if (!pw) {
        bool anyProjectStillOpen = false;
        for (QMdiSubWindow *sw : ui->mdiAreaCentral->subWindowList()) {
            // A window that has committed to closing is still listed here
            // (until Qt removes it during destruction) but its canvas is
            // about to die — it must not keep the old bindings alive.
            auto *cand = qobject_cast<SWMMVisProjectWindow *>(sw);
            if (cand && !cand->isClosing()) {
                anyProjectStillOpen = true;
                break;
            }
        }
        if (anyProjectStillOpen)
            return; // spurious null — keep existing bindings

        cancelPlotPick();
        for (auto *dock : {mTimeSeriesDock, mProfiles1DDock, mProfiles2DDock, mTerrainProfilesDock})
            if (dock)
                dock->setActiveContext(nullptr);
        if (mParticleTraceDock)
            mParticleTraceDock->setProject(nullptr);
        // Real "all projects closed" — clear bindings.
        setWindowTitle(QStringLiteral("SWMMVis"));
        UnitSystem::setActiveProject(nullptr);
        mCheckBoxLevelOffsetMode->setEnabled(false);
        if (mComboBoxMapScale) {
            QSignalBlocker block(mComboBoxMapScale);
            mComboBoxMapScale->setEditText(QString());
            mComboBoxMapScale->setEnabled(false);
        }
        mComboBoxFlowUnits->setEnabled(false);
        if (mComboBoxEngineVersion)
            mComboBoxEngineVersion->setEnabled(false);
        if (mLayerTreePanel)
            mLayerTreePanel->setCanvas(nullptr);
        if (mLegendDock)
            mLegendDock->setCanvas(nullptr);
        if (mObjectBrowserPanel)
            mObjectBrowserPanel->setProject(nullptr, nullptr, nullptr);
        if (mPropertiesPanel) {
            mPropertiesPanel->setProject(nullptr);
            mPropertiesPanel->setStatsRegistry(nullptr);
            mPropertiesPanel->setActiveResultsLayer(nullptr);
            mPropertiesPanel->clear();
        }
        if (mSectionViewPanel)
            mSectionViewPanel->setResultsLayer(nullptr);
        if (mGroundwaterPanel)
            mGroundwaterPanel->setProject(nullptr, nullptr, nullptr, nullptr);
        if (mAttributeTablePanel)
            mAttributeTablePanel->setProject(nullptr, nullptr, nullptr);
        if (mFeatureLayerPanel)
            mFeatureLayerPanel->setCanvas(nullptr);
        if (mTerrainToolbar) {
            mTerrainToolbar->rebindCanvas(nullptr);
            mTerrainToolbar->setDisplayModel(nullptr);
            mViewToolbar->setDisplayModel(nullptr);
        }
        if (mMeshEditingToolbar) {
            mMeshEditingToolbar->rebindSelectionManager(nullptr);
            mMeshEditingToolbar->rebindCanvas(nullptr);
        }
        bindTimeOverlay(nullptr);
        ui->actionEditExisting->setChecked(false);
        ui->actionEditExisting->setEnabled(false);
        applyEditSessionToActions(false);
        applyProjectOpenToActions(false);
        rebindUndoRedoActions(nullptr);
        updateContextualTabs();
        bindHistory(nullptr);
        mActiveProjectWindow = nullptr;
        return;
    }

    // Same project as before → no rebind needed (avoids redundant model
    // resets that flash the Layers dock empty for a frame).
    if (pw == mActiveProjectWindow)
        return;
    if (mPlotPickCanvas && mPlotPickCanvas != pw->canvas())
        cancelPlotPick();
    mActiveProjectWindow = pw;
    for (auto *dock : {mTimeSeriesDock, mProfiles1DDock, mProfiles2DDock, mTerrainProfilesDock})
        if (dock)
            dock->setActiveContext(pw);
    rebindUndoRedoActions(pw);
    bindHistory(pw);
    updateContextualTabs();

    // Animation toolbar + analysis tools follow the active project tab. Each
    // tab keeps its own ACTIVE 1D / 2D results layer (the user's choice from
    // the Analysis-toolbar combos or the layer-tree action). On switch we adopt
    // this tab's stored choice rather than re-guessing "first results layer"
    // (which used to silently overwrite the user's selection). If the tab has
    // no active layer yet, default to the first one found — default only, so
    // an explicit choice on another tab is never stolen.
    {
        if (!pw->activeResultsLayer() && pw->canvas()) {
            for (OpenSWMMVisLayer *l : pw->canvas()->layers())
                if (auto *rl = qobject_cast<SWMMResultsLayer *>(l)) {
                    pw->setActiveResultsLayer(rl);
                    break;
                }
        }
        if (!pw->active2DResultsLayer() && pw->canvas()) {
            for (OpenSWMMVisLayer *l : pw->canvas()->layers())
                if (auto *r2 = qobject_cast<SWMM2DResultsLayer *>(l)) {
                    pw->setActive2DResultsLayer(r2);
                    break;
                }
        }
        if (mAnimationController) {
            mAnimationController->setPrimaryLayer(pw->activeResultsLayer());
            mAnimationController->setFallback2DLayer(pw->active2DResultsLayer());
        }
        if (mLayerTreePanel) {
            mLayerTreePanel->setActiveResultsLayer(pw->activeResultsLayer());
            mLayerTreePanel->setActive2DResultsLayer(pw->active2DResultsLayer());
            mLayerTreePanel->setActiveTerrain(pw->activeTerrain()); // the "terrain" tag (P3)
        }
    }
    // After the controller follows this tab, so the box starts at this tab's time.
    bindTimeOverlay(pw->canvas());
    // Clicking the legend or the date/time box shows its style in the Properties panel.
    if (auto *canvas = pw->canvas()) {
        QObject::disconnect(canvas, &MapCanvas::overlayStyleSelected, this, nullptr);
        connect(canvas, &MapCanvas::overlayStyleSelected, this,
                [this](QObject *style, const QString &title) {
                    if (mPropertiesPanel)
                        mPropertiesPanel->showStyleObject(style, title);
                });
    }

    // Keep the transport, the Analysis-toolbar combos, and the layer-tree
    // check-state in sync when this tab's active results layer changes. Lambdas
    // can't use Qt::UniqueConnection, so disconnect prior handlers first.
    QObject::disconnect(pw, &SWMMVisProjectWindow::activeResultsLayerChanged, this, nullptr);
    connect(pw, &SWMMVisProjectWindow::activeResultsLayerChanged, this,
            [this, pw](SWMMResultsLayer *layer) {
                if (pw != mActiveProjectWindow)
                    return;
                if (mAnimationController)
                    mAnimationController->setPrimaryLayer(layer);
                if (mLayerTreePanel)
                    mLayerTreePanel->setActiveResultsLayer(layer);
                // The Attribute Table's post-run dynamics columns follow the
                // active run, so switching runs re-reads them from the new
                // .out file instead of the (always-empty) editing engine.
                if (mAttributeTablePanel)
                    mAttributeTablePanel->setResultsSource(layer);
                // The Property Browser's summary rows follow the same run.
                if (mPropertiesPanel)
                    mPropertiesPanel->setActiveResultsLayer(layer);
                // The Section View fills a link's section to the same run's depth.
                if (mSectionViewPanel)
                    mSectionViewPanel->setResultsLayer(layer);
                refreshActiveResultsCombos();
            });
    QObject::disconnect(pw, &SWMMVisProjectWindow::active2DResultsLayerChanged, this, nullptr);
    connect(pw, &SWMMVisProjectWindow::active2DResultsLayerChanged, this,
            [this, pw](SWMM2DResultsLayer *layer) {
                if (pw != mActiveProjectWindow)
                    return;
                if (mAnimationController)
                    mAnimationController->setFallback2DLayer(layer);
                if (mLayerTreePanel)
                    mLayerTreePanel->setActive2DResultsLayer(layer);
                refreshActiveResultsCombos();
            });
    // The Layers dock tags the active terrain's row (3D globe viewer P3).
    QObject::disconnect(pw, &SWMMVisProjectWindow::activeTerrainChanged, this, nullptr);
    connect(pw, &SWMMVisProjectWindow::activeTerrainChanged, this,
            [this, pw](GISRasterLayer *layer) {
                if (pw == mActiveProjectWindow && mLayerTreePanel)
                    mLayerTreePanel->setActiveTerrain(layer);
                // The 3D view's Ground combo chose it (owner 2026-12-10): the Terrain tab follows.
                if (pw == mActiveProjectWindow && mTerrainToolbar &&
                    mTerrainToolbar->activeTerrain() != layer) {
                    const QSignalBlocker block(mTerrainToolbar);
                    mTerrainToolbar->restoreState(pw->activeTerrainLayerPath(),
                                                  pw->terrainNodeOffset(), pw->terrainLinkOffset(),
                                                  pw->terrainVerticalUnit());
                }
            });
    // The unit given back on opening, after the tab took the raster with the unit it detects.
    QObject::disconnect(pw, &SWMMVisProjectWindow::terrainVerticalUnitChanged, this, nullptr);
    connect(pw, &SWMMVisProjectWindow::terrainVerticalUnitChanged, this,
            [this, pw](const QString &unit) {
                if (pw != mActiveProjectWindow || !mTerrainToolbar ||
                    mTerrainToolbar->verticalUnit() == unit)
                    return;
                const QSignalBlocker block(mTerrainToolbar);
                mTerrainToolbar->restoreState(pw->activeTerrainLayerPath(),
                                              pw->terrainNodeOffset(), pw->terrainLinkOffset(),
                                              unit);
            });

    // Loading / closing a 1D results layer changes the available choices and
    // may need an auto-default (first run becomes active; a vanished active
    // layer falls back to another or to null via QPointer).
    if (auto *reg = pw->statsRegistry()) {
        QObject::disconnect(reg, &openswmmvis::OutputStatsRegistry::identitiesChanged, this,
                            nullptr);
        connect(reg, &openswmmvis::OutputStatsRegistry::identitiesChanged, this, [this, pw]() {
            if (pw != mActiveProjectWindow)
                return;
            if (!pw->activeResultsLayer()) {
                const auto ids = pw->statsRegistry()->identities();
                if (!ids.isEmpty() && ids.first().layer)
                    pw->setActiveResultsLayer(ids.first().layer);
            }
            refreshActiveResultsCombos();
        });
    }

    // The 2D results layers aren't tracked by the OutputStatsRegistry, so the
    // 2D combo must refresh when canvas layers are added/removed. (The 1D combo
    // also benefits — a removed .out drops out of the list.)
    if (pw->canvas()) {
        wireTimeSeriesLayers(pw);
        // Lambdas can't use Qt::UniqueConnection — drop prior handlers first so
        // repeated activation of the same tab doesn't stack duplicates.
        // CAUTION: this wipes EVERY (canvas, layerAdded, this) connection —
        // any other layerAdded listener in this class must use a different
        // receiver context (see updateMesh2DTabVisibility, which anchors on
        // mCompactToolbar for exactly that reason).
        QObject::disconnect(pw->canvas(), &MapCanvas::layerAdded, this, nullptr);
        QObject::disconnect(pw->canvas(), &MapCanvas::layerRemoved, this, nullptr);
        connect(pw->canvas(), &MapCanvas::layerAdded, this, [this, pw](OpenSWMMVisLayer *) {
            if (pw == mActiveProjectWindow)
                refreshActiveResultsCombos();
        });
        connect(pw->canvas(), &MapCanvas::layerRemoved, this, [this, pw](OpenSWMMVisLayer *) {
            if (pw == mActiveProjectWindow)
                refreshActiveResultsCombos();
        });

        // Features dock follows the active tab: it lists that canvas's
        // feature layers, and re-aims this window's tools at whichever it
        // settles on (nullptr when the tab has none).
        if (mFeatureLayerPanel) {
            mFeatureLayerPanel->setCanvas(pw->canvas());
            retargetFeatureTools(pw, mFeatureLayerPanel->activeLayer());
        }
    }

    // Repopulate the combos for the newly active tab.
    refreshActiveResultsCombos();

    // Rebind canvas signals to the newly active canvas. UniqueConnection avoids
    // duplicating on repeated activation of the same window.
    connect(pw->canvas(), &MapCanvas::cursorPositionChanged, this,
            &SWMMVis::onCursorPositionChanged, Qt::UniqueConnection);
    connect(pw->canvas(), &MapCanvas::canvasSRSChanged, this, &SWMMVis::onCanvasSRSChanged,
            Qt::UniqueConnection);
    connect(pw->canvas(), &MapCanvas::scaleChanged, this, &SWMMVis::onCanvasScaleChanged,
            Qt::UniqueConnection);

    // Prime the map-scale combo with the canvas's current scale so the
    // statusbar isn't blank until the user's first zoom/pan.
    if (mComboBoxMapScale) {
        mComboBoxMapScale->setEnabled(true);
        onCanvasScaleChanged(pw->canvas()->scaleDenominator());
    }

    // Sync toolbar checked state when the active tool changes.
    // Build mapping once per window connection; lambda captures pw by value so
    // it remains valid after a window switch (pw stays alive in the MDI area).
    QObject::disconnect(pw->canvas(), &MapCanvas::activeToolChanged, this, nullptr);
    connect(pw->canvas(), &MapCanvas::activeToolChanged, this,
            [this, pw](OpenSWMMVisMapTool *tool) {
                if (pw != mActiveProjectWindow)
                    return;
                mirrorActiveTool(pw, tool);
            });

    // Sync immediately to the current active tool of the newly focused window.
    mirrorActiveTool(pw, pw->canvas()->activeTool());

    // Rebind the UnitSystem facade. The facade re-emits unitsChanged on
    // rebind, which refreshes label-bearing dialogs without per-callsite work.
    UnitSystem::setActiveProject(pw->unitSystem());

    // Sync flow units combo to the active project (block signals so this
    // doesn't fire onFlowUnitsChanged and write back to the engine).
    {
        QSignalBlocker b(mComboBoxFlowUnits);
        const int idx =
            mComboBoxFlowUnits->findData(static_cast<int>(pw->unitSystem()->flowUnits()));
        if (idx >= 0)
            mComboBoxFlowUnits->setCurrentIndex(idx);
        mComboBoxFlowUnits->setEnabled(true);
    }

    // Sync offset mode checkbox to the active project's LINK_OFFSETS.
    {
        QSignalBlocker b(mCheckBoxLevelOffsetMode);
        const bool elev = pw->isElevationOffsetMode();
        mCheckBoxLevelOffsetMode->setChecked(elev);
        updateOffsetModeLabels(elev);
        mCheckBoxLevelOffsetMode->setEnabled(true);
    }

    // Sync edit session toggle to the incoming project window's state.
    // Disconnect any prior editSessionChanged connection from this window
    // so repeated tab-switches don't stack handlers.
    QObject::disconnect(pw, &SWMMVisProjectWindow::editSessionChanged, this, nullptr);
    // Qt 6 asserts on Qt::UniqueConnection with non-PMF slots; the
    // disconnect above already de-dupes.
    connect(pw, &SWMMVisProjectWindow::editSessionChanged, this, [this, pw](bool active) {
        if (pw != mActiveProjectWindow)
            return;
        QSignalBlocker b(ui->actionEditExisting);
        ui->actionEditExisting->setChecked(active);
        applyEditSessionToActions(active);
    });
    {
        const bool active = pw->isEditSessionActive();
        QSignalBlocker b(ui->actionEditExisting);
        ui->actionEditExisting->setChecked(active);
        ui->actionEditExisting->setEnabled(true);
        applyEditSessionToActions(active);
        applyProjectOpenToActions(true);
    }

    // Sync engine version combo to the active project.
    if (mComboBoxEngineVersion) {
        QSignalBlocker b(mComboBoxEngineVersion);
        const int idx = mComboBoxEngineVersion->findData(pw->engineVersion());
        mComboBoxEngineVersion->setCurrentIndex(idx >= 0 ? idx : 0);
        mComboBoxEngineVersion->setEnabled(true);
    }

    if (auto *ml = pw->modelLayer())
        connect(ml, &OpenSWMMVisLayer::srsChanged, this, &SWMMVis::onCanvasSRSChanged,
                Qt::UniqueConnection);
    refreshCrsStatus();

    // Bridge the Select-tool's right-click context menu to the same
    // Time Series plot handler used by Object Browser. UniqueConnection
    // keeps repeated tab-switches from stacking duplicates.
    if (auto *st = pw->selectTool()) {
        connect(st, &OpenSWMMVisMapToolSelect::resultsLayerPicked, pw,
                &SWMMVisProjectWindow::setActiveResultsLayer, Qt::UniqueConnection);
        connect(st, &OpenSWMMVisMapToolSelect::plotTimeSeriesRequested, this,
                &SWMMVis::openTimeSeriesPlotFor, Qt::UniqueConnection);
        // Slice AT.2 — attribute submenu picks (Node/Link/Subcatch) and
        // background-hit system-variable picks.
        connect(st, &OpenSWMMVisMapToolSelect::plotAttributeRequested, this,
                &SWMMVis::openComparisonPlotForDescriptor, Qt::UniqueConnection);
        // Two-level submenu — fires when the user picks a specific results
        // layer in addition to the variable (≥2 .out layers loaded).
        connect(st, &OpenSWMMVisMapToolSelect::plotAttributeForLayerRequested, this,
                &SWMMVis::openComparisonPlotForDescriptorOnLayer, Qt::UniqueConnection);
        connect(st, &OpenSWMMVisMapToolSelect::plotSystemRequested, this,
                &SWMMVis::openComparisonPlotForSystemAttribute, Qt::UniqueConnection);
        // Rain-gage right-click → shared Rainfall Visualization dialog
        // focused on that gage (same funnel as the Object Browser route).
        connect(st, &OpenSWMMVisMapToolSelect::rainfallVisualizationRequested, this,
                &SWMMVis::openRainfallVisualizationFor, Qt::UniqueConnection);
        // Map right-click → Delete, routed through the same slot as the Del
        // key and the Features grid so all three share one undo path.
        QObject::disconnect(st, &OpenSWMMVisMapToolSelect::deleteFeaturesRequested, this, nullptr);
        connect(st, &OpenSWMMVisMapToolSelect::deleteFeaturesRequested, this,
                [this](FeatureLayer *layer) {
                    if (layer && mFeatureLayerPanel)
                        mFeatureLayerPanel->selectLayer(layer);
                    onDeleteSelectedFeatures();
                });
    }

    // Slice BC — when MapToolSelectProfile finalizes a path, open the
    // profile plot dialog bound to the active model + animation controller.
    if (auto *pt = pw->selectProfileTool()) {
        connect(pt, &OpenSWMMVisMapToolSelectProfile::resultsLayerPicked, pw,
                &SWMMVisProjectWindow::setActiveResultsLayer, Qt::UniqueConnection);
        connect(pt, &OpenSWMMVisMapToolSelectProfile::profilePathSelected, this,
                &SWMMVis::openProfilePlotFor, Qt::UniqueConnection);
        // Qt 6 asserts on Qt::UniqueConnection with non-PMF slots; disconnect
        // first so repeated tab-switches don't stack duplicate handlers.
        QObject::disconnect(pt, &OpenSWMMVisMapToolSelectProfile::statusMessageChanged, statusBar(),
                            nullptr);
        connect(pt, &OpenSWMMVisMapToolSelectProfile::statusMessageChanged, statusBar(),
                [this](const QString &msg) { statusBar()->showMessage(msg, 5000); });
        // Async routing busy → status-bar progress spinner.  The spinner
        // is the same one used by simulation runs / .inp loads; the
        // accompanying status message tells the user what's running.
        connect(pt, &OpenSWMMVisMapToolSelectProfile::routingBusyChanged, this,
                &SWMMVis::onSetProgressBarBusy, Qt::UniqueConnection);
    }

    // Add-node tool status hints (placement / split-on-conduit / the outfall
    // refusal) — the junction, outfall, storage and divider tools.
    for (OpenSWMMVisMapToolAddNode *nt : pw->addNodeTools()) {
        if (!nt)
            continue;
        QObject::disconnect(nt, &OpenSWMMVisMapToolAddNode::statusMessageChanged, statusBar(),
                            nullptr);
        connect(nt, &OpenSWMMVisMapToolAddNode::statusMessageChanged, statusBar(),
                [this](const QString &msg) { statusBar()->showMessage(msg, 5000); });
    }

    // Virtual-junction tool status hints (D-G3 empty-canvas message etc.).
    if (auto *vt = pw->addVirtualJunctionTool()) {
        QObject::disconnect(vt, &OpenSWMMVisMapToolAddVirtualNode::statusMessageChanged,
                            statusBar(), nullptr);
        connect(vt, &OpenSWMMVisMapToolAddVirtualNode::statusMessageChanged, statusBar(),
                [this](const QString &msg) { statusBar()->showMessage(msg, 5000); });
    }

    // Inlet-junction tool status hints (non-street conduit, empty canvas).
    if (auto *it = pw->addInletJunctionTool()) {
        QObject::disconnect(it, &OpenSWMMVisMapToolAddInletNode::statusMessageChanged, statusBar(),
                            nullptr);
        connect(it, &OpenSWMMVisMapToolAddInletNode::statusMessageChanged, statusBar(),
                [this](const QString &msg) { statusBar()->showMessage(msg, 5000); });
    }

    // Capability gate (§3.6) — an engine without the inlet-junction surface
    // hides the add tool rather than offering a button that cannot work.
    if (auto *act = findChild<QAction *>(QStringLiteral("actionAddInletJunction"))) {
        const bool supported = pw->modelLayer() && pw->modelLayer()->engineSupportsInletJunctions();
        act->setVisible(supported);
        if (!supported)
            act->setToolTip(tr("Requires an engine with inlet-junction support."));
    }

    // Slice CF.3 — Pick 2D Cells tool: project window forwards cellsPicked
    // (cells + attributes chosen from the tool's context menu) here, and we
    // open / focus the Comparison Plot Dialog seeded with them. Queued: the
    // signal is emitted from inside the canvas tool's mouse handler, and
    // openComparisonPlotForCells may exec() a "many series" QMessageBox —
    // the hop lets the press/release pair finish first.
    qRegisterMetaType<QVector<openswmmvis::plot::ResultDescriptor>>(
        "QVector<openswmmvis::plot::ResultDescriptor>");
    connect(pw, &SWMMVisProjectWindow::pick2DCellsPicked, this,
            &SWMMVis::openComparisonPlotForCells,
            static_cast<Qt::ConnectionType>(Qt::QueuedConnection | Qt::UniqueConnection));

    // Trace Profile Path tool: project window forwards the finished polyline.
    // US.A1 — the mesh-toolbar tool draws a BED-ONLY profile; the analysis
    // tool draws ground + animated depth + envelope.
    connect(pw, &SWMMVisProjectWindow::meshProfileTraced, this, &SWMMVis::openMeshBedProfilePlotFor,
            Qt::UniqueConnection);
    connect(pw, &SWMMVisProjectWindow::analysisMeshProfileTraced, this,
            &SWMMVis::openMeshProfilePlotFor, Qt::UniqueConnection);

    // Terrain-toolbar Trace Profile: same polyline, sampled off the active DEM
    // raster instead of the mesh.
    connect(pw, &SWMMVisProjectWindow::terrainProfileTraced, this,
            &SWMMVis::openTerrainProfilePlotFor, Qt::UniqueConnection);

    // Mesh edge-select tool: right-click → plot the edge's flux time series.
    connect(pw, &SWMMVisProjectWindow::meshEdgeFluxRequested, this,
            &SWMMVis::openMeshEdgeFluxPlotFor, Qt::UniqueConnection);

    // Same tool: Ctrl-click boundary path-picking hints → status bar.
    // Qt 6 asserts on Qt::UniqueConnection with non-PMF slots; disconnect
    // first so repeated tab-switches don't stack duplicate handlers.
    QObject::disconnect(pw, &SWMMVisProjectWindow::meshEdgeStatusMessage, statusBar(), nullptr);
    connect(pw, &SWMMVisProjectWindow::meshEdgeStatusMessage, statusBar(),
            [this](const QString &msg) { statusBar()->showMessage(msg, 5000); });

    // Mesh vertex-select tool: right-click → plot interpolated depth/HGL.
    connect(pw, &SWMMVisProjectWindow::meshVertexSeriesRequested, this,
            &SWMMVis::openMeshVertexSeriesFor, Qt::UniqueConnection);

    // MVC live-sync: when the Simulation Options dialog writes through the
    // layer's setOption(), the layer emits optionsChanged({keys}). Refresh
    // the status-bar widgets (Flow Units combo, Offset-Mode checkbox)
    // from the project's mirror of the engine state.
    //
    // Qt::UniqueConnection does NOT work with lambdas — Qt can't compare
    // functor identities and silently stacks duplicates on every
    // tab-switch. Disconnect all prior handlers on this layer from `this`
    // first, then connect exactly one fresh lambda. Without this guard,
    // every tab switch would accumulate another handler and a single
    // FLOW_UNITS change would trigger N refreshes.
    if (auto *layer = pw->modelLayer()) {
        QObject::disconnect(layer, &SWMMModelLayer::optionsChanged, this, nullptr);
        connect(layer, &SWMMModelLayer::optionsChanged, this, [this, pw](const QStringList &keys) {
            if (pw != mActiveProjectWindow)
                return;
            if (keys.contains(QStringLiteral("START_DATE")) ||
                keys.contains(QStringLiteral("START_TIME")) ||
                keys.contains(QStringLiteral("END_DATE")) ||
                keys.contains(QStringLiteral("END_TIME")))
                refreshSimulationDatesForProject(pw);
            if (keys.contains(QStringLiteral("FLOW_UNITS"))) {
                pw->unitSystem()->syncFromEngine(pw->modelLayer()->engine());
                QSignalBlocker b(mComboBoxFlowUnits);
                const int idx =
                    mComboBoxFlowUnits->findData(static_cast<int>(pw->unitSystem()->flowUnits()));
                if (idx >= 0)
                    mComboBoxFlowUnits->setCurrentIndex(idx);
            }
            if (keys.contains(QStringLiteral("LINK_OFFSETS"))) {
                pw->reloadElevationOffsetModeFromEngine();
                QSignalBlocker b(mCheckBoxLevelOffsetMode);
                const bool elev = pw->isElevationOffsetMode();
                mCheckBoxLevelOffsetMode->setChecked(elev);
                updateOffsetModeLabels(elev);
                refreshOffsetModeViews();
            }
        });
        // D4: an ELEVATION-mode edit that set link offsets to 0 is allowed and says so.
        QObject::disconnect(layer, &SWMMModelLayer::linkEndsClamped, this, nullptr);
        connect(layer, &SWMMModelLayer::linkEndsClamped, this,
                [this, pw](const QStringList &links) {
                    if (pw == mActiveProjectWindow)
                        statusBar()->showMessage(SWMMModelLayer::linkEndsClampedText(links), 8000);
                });
    }

    // Rebind the Layers dock to this project's canvas so visibility toggles,
    // ordering, and layer additions reflect the focused tab.
    if (mLayerTreePanel)
        mLayerTreePanel->setCanvas(pw->canvas());

    if (mLegendDock)
        mLegendDock->setCanvas(pw->canvas());

    // Rebind the Object Browser + Attribute Panel to this project's model
    // layer + selection bus + canvas (canvas powers Slice O's zoom-to-object).
    if (mObjectBrowserPanel)
        mObjectBrowserPanel->setProject(pw->modelLayer(), pw->selectionManager(), pw->canvas());

    // Bind the property browser to the engine layer so typed adapters
    // (SWMMJunctionPropertyAdapter, etc.) can be constructed on identify.
    // Also rebind this tab's stats registry + active run so the panel's
    // post-run summary rows read the same source as the Attribute Table's
    // dynamics columns.
    if (mPropertiesPanel) {
        mPropertiesPanel->setProject(pw->modelLayer());
        mPropertiesPanel->setStatsRegistry(pw->statsRegistry());
        mPropertiesPanel->setActiveResultsLayer(pw->activeResultsLayer());
    }

    // Slice SP.4 — same binding for the Section View dock, and its active run (issue #15 7d).
    if (mSectionViewPanel) {
        mSectionViewPanel->setProject(pw->modelLayer());
        mSectionViewPanel->setResultsLayer(pw->activeResultsLayer());
    }
    if (mGroundwaterPanel)
        mGroundwaterPanel->setProject(pw->modelLayer(), pw->canvas(), pw->selectionManager(),
                                      pw->unitSystem());
    if (mParticleTraceDock)
        mParticleTraceDock->setProject(pw);

    // Rebind the Attribute Table to this project. setProject rebuilds the
    // model, so the dynamics source has to be re-applied after it — each tab
    // carries its own active run.
    if (mAttributeTablePanel) {
        mAttributeTablePanel->setProject(pw->modelLayer(), pw->selectionManager(), pw->canvas());
        mAttributeTablePanel->setResultsSource(pw->activeResultsLayer());
    }
    if (mPropertiesPanel && pw->selectionManager()) {
        // The attribute panel listens to selectionChanged via a per-tab
        // connection. Qt::UniqueConnection can't de-dupe lambdas, so
        // disconnect our prior handler from this manager first — every
        // tab switch gets exactly one live connection.
        QObject::disconnect(pw->selectionManager(), &SelectionManager::selectionChanged, this,
                            nullptr);
        const auto showPropertiesSelection = [this, pw](const QSet<SWMMObjectRef> &current, const QSet<SWMMObjectRef> &,
                       const QSet<SWMMObjectRef> &) {
                if (!mPropertiesPanel || pw != mActiveProjectWindow)
                    return;
                if (current.isEmpty()) {
                    mPropertiesPanel->clear();
                    // Slice SP.4 — the Section View follows the same
                    // selection. It rides inside this lambda rather than
                    // taking its own selectionChanged connection because
                    // the disconnect above drops every connection from
                    // `this` to the manager on each tab switch.
                    if (mSectionViewPanel)
                        mSectionViewPanel->clearSelection();
                    return;
                }
                if (current.size() > 1) {
                    mPropertiesPanel->showSelection(pw->canvas(), current.values());
                    if (mSectionViewPanel) mSectionViewPanel->clearSelection();
                    return;
                }
                const SWMMObjectRef first = *current.constBegin();

                // Slice SP.4 — nodes and links get a drawing; everything
                // else clears the pane with an explanatory message (the
                // panel decides, so the rule lives in one place).
                if (mSectionViewPanel)
                    mSectionViewPanel->showObject(static_cast<int>(first.objectType), first.name);

                // Mesh selections work independently of a 1D network.
                // Route every mesh kind before the network-model guard.
                using Kind = SWMMObjectRef::ObjectType;
                if (first.objectType == Kind::MeshCell || first.objectType == Kind::MeshVertex ||
                    first.objectType == Kind::MeshEdge) {
                    if (current.size() == 1)
                        mPropertiesPanel->showMeshObject(pw->canvas(), first,
                                                         pw->unitSystem()
                                                             ? pw->unitSystem()->depthLabel()
                                                             : QStringLiteral("m"));
                    else // several elements: one aggregate (plan Phase 3)
                        mPropertiesPanel->showMeshSelection(pw->canvas(), current.values());
                    return;
                }
                auto *layer = pw->modelLayer();
                if (!layer) {
                    mPropertiesPanel->clear();
                    return;
                }

                // SVBC round B — GIS feature refs are not SWMM network
                // objects either; identifyByName would mis-resolve the
                // encoded name. Feature attributes live in the Attribute
                // Table (a Properties adapter is future work).
                if (first.objectType == SWMMObjectRef::ObjectType::Feature)
                    return;

                // Slice DA.2 — non-spatial Data Object kinds bypass
                // identifyByName (which only handles spatial features
                // with map coordinates) and dispatch straight to the
                // typed property adapter via showDataObject.
                using K = SWMMObjectRef::ObjectType;
                switch (first.objectType) {
                case K::Curve:
                case K::TimeSeries:
                case K::TimePattern:
                case K::LIDControl:
                case K::Pollutant:
                case K::LandUse:
                case K::Aquifer:
                case K::Snowpack:
                case K::Control:
                case K::Transect:
                case K::Hydrograph:
                case K::Street:
                case K::Inlet:
                case K::RainGage:
                    mPropertiesPanel->showDataObject(layer, static_cast<int>(first.objectType),
                                                     first.name);
                    return;
                default:
                    break;
                }

                // Look the ref up by ITS kind: SWMM names are per-type
                // namespaces, and a conduit named after its upstream node
                // would otherwise identify that node (node wins the
                // untyped lookup).
                const QVariantMap attrs = layer->identifyByName(
                    first.name,
                    SWMMModelLayer::kindMaskForObjectType(static_cast<int>(first.objectType)));
                if (!attrs.isEmpty()) {
                    IdentifyResult r;
                    r.layerName = layer->name();
                    r.features = {attrs};
                    mPropertiesPanel->showIdentifyResults({r});
                } else {
                    mPropertiesPanel->clear();
                }
            };
        connect(pw->selectionManager(), &SelectionManager::selectionChanged, this,
                showPropertiesSelection);
        // Owner 2026-12-09: Identify's results fill Properties (the panel's layer combo lists
        // each layer that answered).
        connect(pw->identifyTool(), &OpenSWMMVisMapToolIdentify::identifyResult, mPropertiesPanel,
                &PropertiesPanel::onIdentifyResult, Qt::UniqueConnection);
        showPropertiesSelection(pw->selectionManager()->selection(), {}, {});
    }

    // Slice §V.VB — rebind the Mesh Editing toolbar to the new project's
    // canvas + selection manager. Like TerrainToolbar, this happens on
    // every project-window switch so the toolbar's combo / selection
    // probe always reflect the visible project.
    if (mMeshEditingToolbar) {
        mMeshEditingToolbar->rebindCanvas(pw->canvas());
        mMeshEditingToolbar->rebindSelectionManager(pw->selectionManager());
        // Process status follows option and pollutant edits (queued: data
        // objects can change before a removal lands).
        if (auto *ml = pw->modelLayer()) {
            connect(ml, &SWMMModelLayer::optionsChanged, mMeshEditingToolbar,
                    &MeshEditingToolbar::refreshProcessStatus, Qt::UniqueConnection);
            connect(ml, &SWMMModelLayer::dataObjectsChanged, mMeshEditingToolbar,
                    &MeshEditingToolbar::refreshProcessStatus,
                    static_cast<Qt::ConnectionType>(Qt::QueuedConnection | Qt::UniqueConnection));
        }
    }

    // Rebind the terrain toolbar to the new project's canvas and restore its
    // per-project state.  Disconnect prior signal connections first to avoid
    // stacking lambdas on every tab switch.
    if (mTerrainToolbar) {
        {
            // Intermediate DEM/unit selections during project rebinding are
            // not factor edits: leave existing profile samples unchanged.
            const QSignalBlocker block(mTerrainToolbar);
            mTerrainToolbar->rebindCanvas(pw->canvas());
            mTerrainToolbar->restoreState(pw->activeTerrainLayerPath(), pw->terrainNodeOffset(),
                                          pw->terrainLinkOffset(), pw->terrainVerticalUnit());
        }
        // The 3D Display group edits this document's terrain display (P3).
        mTerrainToolbar->setDisplayModel(pw->terrainDisplay());
        mViewToolbar->setDisplayModel(pw->terrainDisplay());
        if (mLayerStylingDock)
            mLayerStylingDock->setTerrainDisplay(pw->terrainDisplay()); // I2

        QObject::disconnect(mTerrainToolbar, &TerrainToolbar::activeTerrainChanged, this, nullptr);
        QObject::disconnect(mTerrainToolbar, &TerrainToolbar::nodeOffsetChanged, this, nullptr);
        QObject::disconnect(mTerrainToolbar, &TerrainToolbar::linkOffsetChanged, this, nullptr);
        QObject::disconnect(mTerrainToolbar, &TerrainToolbar::verticalUnitChanged, this, nullptr);

        connect(mTerrainToolbar, &TerrainToolbar::activeTerrainChanged, this,
                [this, pw](GISRasterLayer *layer) {
                    if (pw != mActiveProjectWindow)
                        return;
                    pw->setActiveTerrain(layer);
                    // Auto-detected unit was already set in onComboIndexChanged;
                    // propagate it to the project window.
                    pw->setTerrainVerticalUnit(mTerrainToolbar->verticalUnit());
                });
        connect(mTerrainToolbar, &TerrainToolbar::nodeOffsetChanged, this,
                [this, pw](double offset) {
                    if (pw != mActiveProjectWindow)
                        return;
                    pw->setTerrainNodeOffset(offset);
                });
        connect(mTerrainToolbar, &TerrainToolbar::linkOffsetChanged, this,
                [this, pw](double offset) {
                    if (pw != mActiveProjectWindow)
                        return;
                    pw->setTerrainLinkOffset(offset);
                });
        connect(mTerrainToolbar, &TerrainToolbar::verticalUnitChanged, this,
                [this, pw](const QString &unit) {
                    if (pw != mActiveProjectWindow)
                        return;
                    pw->setTerrainVerticalUnit(unit);
                });
    }
}

void SWMMVis::onModelLoaded()
{
    auto *pw = qobject_cast<SWMMVisProjectWindow *>(sender()->parent());
    // The user-facing "Opened <path> (…)" summary is emitted once by
    // finalizeSingleINPOpen (the async completion point); this slot only
    // wires up the Object Browser now that the engine has objects.

    // If this is the active project, populate the Object Browser now that
    // the engine has objects to enumerate. (setProject was called earlier
    // before the engine was ready, so the tree is empty.)
    if (pw && pw == mActiveProjectWindow && mObjectBrowserPanel)
        mObjectBrowserPanel->setProject(pw->modelLayer(), pw->selectionManager(), pw->canvas());

    refreshSimulationDatesForProject(pw);
}

void SWMMVis::refreshOffsetModeViews()
{
    // The Properties panel captures its row labels at bind time and the
    // Attribute Table resolves its headers at render time; both show
    // "… Offset" vs "… Elevation" according to LINK_OFFSETS.
    if (mPropertiesPanel)
        mPropertiesPanel->onOffsetModeChanged();
    if (mAttributeTablePanel)
        mAttributeTablePanel->refreshHeaders();
}

void SWMMVis::refreshSimulationDatesForProject(SWMMVisProjectWindow *pw)
{
    if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine() || !mSimStatusModel)
        return;
    auto *layer = pw->modelLayer();
    const QString inpPath = layer->modelFilePath();
    const int jobId = mSimStatusModel->ensureJobForModel(pw, QFileInfo(inpPath).fileName(), inpPath,
                                                         pw->engineVersion());
    if (jobId < 0 || mActiveRunners.contains(jobId))
        return; // a run owns the dates until it finishes

    const QDateTime start = SimulationOptionsDialog::parseEngineDateTime(
        layer->getOption("START_DATE"), layer->getOption("START_TIME", "00:00:00"));
    const QDateTime end = SimulationOptionsDialog::parseEngineDateTime(
        layer->getOption("END_DATE"), layer->getOption("END_TIME", "00:00:00"));
    if (start.isValid() && end.isValid())
        mSimStatusModel->setSimulationDates(jobId, start, end);
}

void SWMMVis::onModelLoadError(const QString &msg)
{
    onLogMessage(msg, OpenSWMMVisLogMessage::LogMessageType::Error);
    QMessageBox::warning(this, tr("Model Load Error"), msg);
}

void SWMMVis::rebuildWindowMenu()
{
    if (!mMenuWindow)
        return;

    // Strip the dynamic tail (every action after the 3rd — Minimize / Zoom /
    // separator are permanent).
    //
    // The stripped actions are DELETED, not merely removed: removeAction()
    // leaves them parented to the menu, and this rebuild now also runs on
    // DialogRegistry::openDialogsChanged (dialogs opening and closing), not
    // just on MDI sub-window activation — so orphans would accumulate for as
    // long as the app is open.
    // deleteLater(), not delete: a rebuild can in principle be triggered from
    // inside an action's own triggered() handler, and destroying an action
    // mid-emission is a use-after-free.
    const QList<QAction *> all = mMenuWindow->actions();
    for (int i = 3; i < all.size(); ++i) {
        mMenuWindow->removeAction(all[i]);
        all[i]->deleteLater();
    }
    // Cleared above — never leave these dangling for the next rebuild.
    mActionWindowBringAllToFront = nullptr;
    mActionWindowResetPositions = nullptr;

    QMdiSubWindow *active = ui->mdiAreaCentral->activeSubWindow();
    const QList<QMdiSubWindow *> subs = ui->mdiAreaCentral->subWindowList();

    // Window list entries (project sub-windows only — hides the welcome
    // backdrop, which isn't a project).
    int listedCount = 0;
    for (QMdiSubWindow *sub : subs) {
        auto *pw = qobject_cast<SWMMVisProjectWindow *>(sub);
        if (!pw)
            continue;

        QAction *act = mMenuWindow->addAction(sub->windowTitle());
        act->setCheckable(true);
        act->setChecked(sub == active);
        connect(act, &QAction::triggered, this, [this, pw]() {
            ui->mdiAreaCentral->setActiveSubWindow(pw);
            pw->raise();
            pw->setFocus(Qt::ActiveWindowFocusReason);
        });
        ++listedCount;
    }

    if (listedCount > 0)
        mMenuWindow->addSeparator();

    // Open modeless dialogs. These are free-floating top-level windows the
    // user can drag onto any monitor — including one that is later
    // disconnected — so without an entry here a dialog can become genuinely
    // unreachable. Selecting one clamps it back onto a connected screen
    // BEFORE raising, which is what makes this a recovery path rather than
    // just a focus shortcut. Listed most-recently-used first (the register
    // stores oldest-first, so the list is walked in reverse).
    const QList<QPointer<QDialog>> dialogs =
        openswmmvis::ui::DialogRegistry::instance()->openDialogs();
    for (int i = dialogs.size() - 1; i >= 0; --i) {
        QDialog *dlg = dialogs.at(i).data();
        if (!dlg)
            continue;

        QString label = dlg->windowTitle();
        if (label.isEmpty())
            label = dlg->objectName();
        if (label.isEmpty())
            label = tr("Untitled Window");

        QAction *act = mMenuWindow->addAction(label);
        QPointer<QDialog> guard(dlg);
        connect(act, &QAction::triggered, this, [guard]() {
            if (!guard)
                return;
            // Clamp BEFORE raising: if the dialog is sitting on a monitor
            // that has since been unplugged, raising alone changes nothing
            // the user can see. This is what makes the entry a recovery path.
            openswmmvis::ui::ensureWindowOnScreen(guard.data());
            guard->show();
            guard->raise();
            guard->activateWindow();
        });
    }

    if (!dialogs.isEmpty())
        mMenuWindow->addSeparator();

    mActionWindowBringAllToFront = mMenuWindow->addAction(tr("Bring All to Front"));
    connect(mActionWindowBringAllToFront, &QAction::triggered, this, [this]() {
        // Raise every project sub-window, then the main window, then the
        // dialogs last: they are meant to float above the app's windows, so
        // raising them after the main window preserves that relationship in
        // both stacking modes.
        for (QMdiSubWindow *sub : ui->mdiAreaCentral->subWindowList())
            if (qobject_cast<SWMMVisProjectWindow *>(sub))
                sub->raise();
        this->raise();
        this->activateWindow();
        openswmmvis::ui::DialogRegistry::instance()->raiseAllInOrder();
    });

    mMenuWindow->addSeparator();
    mActionWindowResetPositions = mMenuWindow->addAction(tr("Reset Window Positions"));
    mActionWindowResetPositions->setObjectName(QStringLiteral("actionWindowResetPositions"));
    mActionWindowResetPositions->setToolTip(
        tr("Discard saved window positions and gather every open window back "
           "onto this screen."));
    connect(mActionWindowResetPositions, &QAction::triggered, this, &SWMMVis::resetWindowPositions);
}

void SWMMVis::resetWindowPositions()
{
    // Recovery of last resort: forget every stored position, then physically
    // gather what is currently open back onto the main window's screen. Both
    // halves matter — clearing settings alone would leave the windows lost
    // until the next launch, and moving windows alone would let a bad stored
    // rect come back on restart.

    // 1. Saved dialog geometries (Dialogs/<objectName>/geometry). Only the
    //    geometry key is dropped; splitter/header/tab/page/toggle state is
    //    the user's layout work and is not a window-position problem.
    mSettings.beginGroup(QStringLiteral("Dialogs"));
    const QStringList groups = mSettings.childGroups();
    for (const QString &g : groups)
        mSettings.remove(g + QStringLiteral("/geometry"));
    mSettings.endGroup();

    // 2. Saved main-window geometry. Window STATE (dock/toolbar layout) is
    //    deliberately left alone — it is not position data.
    mSettings.beginGroup(QStringLiteral("SWMMVis::MainWindow"));
    mSettings.remove(QStringLiteral("SWMMVis::Geometry"));
    mSettings.endGroup();
    mSettings.sync();

    // 3. Bring the main window itself somewhere visible first, so the screen
    //    resolved below is a sane target for everything else. A maximized or
    //    fullscreen window must be restored down first: setGeometry() on one
    //    only rewrites its NORMAL geometry, so a window maximized onto a
    //    since-disconnected monitor would not visibly move.
    if (isMaximized() || isFullScreen())
        showNormal();
    openswmmvis::ui::ensureWindowOnScreen(this);
    const QScreen *host = this->screen();

    // 4. Gather open dialogs onto that screen and re-raise them in order.
    const QList<QPointer<QDialog>> dialogs =
        openswmmvis::ui::DialogRegistry::instance()->openDialogs();
    for (const QPointer<QDialog> &dlg : dialogs) {
        // Re-checked per iteration: moving/raising a window runs handlers
        // that could in principle close a later one in this snapshot.
        if (!dlg)
            continue;
        openswmmvis::ui::ensureWindowOnScreen(dlg.data(), host);
        dlg->raise();
    }

    onLogMessage(tr("Window positions reset — saved geometry cleared and open "
                    "windows moved onto the current screen."),
                 OpenSWMMVisLogMessage::LogMessageType::Information);
}

void SWMMVis::onRecentFilesSizeChanged()
{
    while (mRecentFiles.size() > 20)
        mRecentFiles.removeLast();

    ui->menuOpenRecent->clear();
    const bool hasFiles = !mRecentFiles.isEmpty();
    ui->menuOpenRecent->setEnabled(hasFiles);

    // Menu entries — label is the short file name for readability, full path
    // lives on the tooltip + the action's data() payload that the dispatcher
    // reads to reopen the file.
    for (int i = 0; i < mRecentFiles.size(); ++i) {
        QFileInfo fi(mRecentFiles[i]);
        QAction *action = new QAction(fi.fileName(), ui->menuOpenRecent);
        action->setToolTip(fi.absoluteFilePath());
        action->setData(fi.absoluteFilePath());
        ui->menuOpenRecent->addAction(action);
    }

    // Standard high-quality-software pattern: separator + Clear at the
    // bottom of the recent-files submenu so the user can purge the list
    // without leaving the menu. The Clear entry has empty data so the
    // generic onOpenRecentFile slot ignores it; we connect it directly
    // to onClearRecentFiles.
    if (hasFiles) {
        ui->menuOpenRecent->addSeparator();
        QAction *clearAct =
            new QAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("ClearRecent")),
                        tr("Clear Recent Files"), ui->menuOpenRecent);
        clearAct->setToolTip(tr("Remove all entries from the recent files list"));
        // Empty data so the menu-level onOpenRecentFile handler skips it
        // (it tries to open whatever is in action->data().toString()).
        connect(clearAct, &QAction::triggered, this, &SWMMVis::onClearRecentFiles);
        ui->menuOpenRecent->addAction(clearAct);
    }

    // Welcome page rows (the page enables its Clear button when there are rows).
    if (mWelcomePage)
        mWelcomePage->setRecentFiles(mRecentFiles);
}

void SWMMVis::onSetProgressBarBusy(bool busy)
{
    // Indeterminate spinner — now reserved for the operations that genuinely
    // have no measurable progress (raster open, tabular open, LOD pyramid
    // rebuild). Project opens report real percent via OpenProgressModel.
    //
    // Ref-counted because these calls nest: attachMesh2DLayersAsync brackets
    // Phase B inside a bracket that a raster open may also have opened. A
    // plain bool let the inner false-edge cancel the outer request.
    if (busy)
        ++mBusyRefCount;
    else
        mBusyRefCount = std::max(0, mBusyRefCount - 1);

    applyProgressBarState();
}

OpenProgressModel *SWMMVis::beginOpenProgress()
{
    const int id = mNextOpenId++;
    auto *model = new OpenProgressModel(this);
    mRunningOpens.insert(id, model);

    connect(model, &OpenProgressModel::progressChanged, this,
            [this](int, const QString &) { applyProgressBarState(); });
    connect(model, &OpenProgressModel::finished, this, [this, id]() { endOpenProgress(id); });

    applyProgressBarState();
    return model;
}

void SWMMVis::endOpenProgress(int openId)
{
    if (auto *model = mRunningOpens.take(openId))
        model->deleteLater();
    applyProgressBarState();
}

void SWMMVis::applyProgressBarState()
{
    if (!mProgressBar)
        return;
    // The separator after the bar follows it on every path below.
    const auto syncSeparator = qScopeGuard([this] {
        if (auto *sep = ui->statusBar->findChild<QFrame *>(
                QStringLiteral("statusBarProgressSeparator"), Qt::FindDirectChildrenOnly))
            sep->setVisible(!mProgressBar->isHidden());
    });

    // Ownership precedence: Simulation > Open > Extension > Busy > None. A run is the
    // longer, explicitly user-initiated task and already owned this widget
    // before opens learned to report percent.
    ProgressOwner owner = ProgressOwner::None;
    if (!mRunningSimProgress.isEmpty())
        owner = ProgressOwner::Simulation;
    else if (!mRunningOpens.isEmpty())
        owner = ProgressOwner::Open;
    else if (!mExtensionProgress.isEmpty())
        owner = ProgressOwner::Extension;
    else if (mBusyRefCount > 0)
        owner = ProgressOwner::Busy;

    // Keep concurrent plugin activity discoverable when a native producer owns the bar.
    QStringList extensionLabels;
    double extensionFraction = 1.;
    bool extensionBusy = false;
    for (const auto &operation : std::as_const(mExtensionProgress)) {
        extensionLabels.append(operation.stage.isEmpty()
                                   ? operation.title
                                   : operation.title + ": " + operation.stage);
        extensionBusy |= operation.fraction < 0.;
        extensionFraction = std::min(extensionFraction, operation.fraction);
    }
    extensionLabels.sort();
    const auto extensionTooltip = extensionLabels.join('\n');

    switch (owner) {
    case ProgressOwner::None:
        mProgressBar->setVisible(false);
        mProgressBar->setRange(0, 0);
        if (mProgressLabel) {
            mProgressLabel->clear();
            mProgressLabel->setVisible(false);
        }
        return;

    case ProgressOwner::Busy:
        mProgressBar->setRange(0, 0); // indeterminate
        mProgressBar->setValue(0);
        mProgressBar->setToolTip(tr("Working…"));
        mProgressBar->setVisible(true);
        if (mProgressLabel) {
            mProgressLabel->clear();
            mProgressLabel->setVisible(false);
        }
        return;

    case ProgressOwner::Extension: {
        const int pct = extensionBusy ? 0 : qBound(0, qRound(extensionFraction * 100.), 100);
        mProgressBar->setRange(0, extensionBusy ? 0 : 100);
        mProgressBar->setValue(extensionBusy ? 0 : pct);
        mProgressBar->setToolTip(extensionTooltip);
        mProgressBar->setVisible(true);
        if (mProgressLabel) {
            mProgressLabel->setText(extensionLabels.size() == 1
                                       ? extensionLabels.first()
                                       : tr("%1 plugin activities").arg(extensionLabels.size()));
            mProgressLabel->setVisible(true);
        }
        return;
    }

    case ProgressOwner::Open: {
        // Show the LAGGARD across concurrent opens (a multi-model .oswp fans
        // out one open per session), same rule as the simulation path below.
        int minPct = 100;
        QString label;
        for (auto *m : std::as_const(mRunningOpens)) {
            if (m->percent() <= minPct) {
                minPct = m->percent();
                label = m->label();
            }
        }
        mProgressBar->setRange(0, 100);
        mProgressBar->setValue(qBound(0, minPct, 100));
        mProgressBar->setToolTip(
            mRunningOpens.size() == 1
                ? tr("Opening: %1%").arg(minPct)
                : tr("%1 files opening — slowest at %2%").arg(mRunningOpens.size()).arg(minPct));
        mProgressBar->setVisible(true);
        if (!extensionTooltip.isEmpty())
            mProgressBar->setToolTip(mProgressBar->toolTip() + '\n' + extensionTooltip);
        if (mProgressLabel) {
            mProgressLabel->setText(label);
            mProgressLabel->setVisible(!label.isEmpty());
        }
        return;
    }

    case ProgressOwner::Simulation: {
        // Track the SLOWEST simulation so the bar reflects the overall
        // "will-all-sims-finish" estimate rather than racing ahead on the
        // fastest one.
        double minFrac = 1.0;
        for (double frac : std::as_const(mRunningSimProgress))
            minFrac = std::min(minFrac, frac);
        const int pct = qBound(0, int(minFrac * 100.0 + 0.5), 100);

        mProgressBar->setRange(0, 100);
        mProgressBar->setValue(pct);
        mProgressBar->setToolTip(mRunningSimProgress.size() == 1
                                     ? tr("Simulation: %1%").arg(pct)
                                     : tr("%1 simulations running — slowest at %2%")
                                           .arg(mRunningSimProgress.size())
                                           .arg(pct));
        mProgressBar->setVisible(true);
        if (!extensionTooltip.isEmpty())
            mProgressBar->setToolTip(mProgressBar->toolTip() + '\n' + extensionTooltip);

        // An open running underneath a simulation keeps its stage text even
        // though it has lost the bar — the user still learns what is
        // happening, and the run keeps its percentage.
        if (mProgressLabel) {
            QString label;
            for (auto *m : std::as_const(mRunningOpens)) {
                if (!m->label().isEmpty()) {
                    label = m->label();
                    break;
                }
            }
            if (label.isEmpty() && !extensionLabels.isEmpty())
                label = extensionLabels.size() == 1
                            ? extensionLabels.first()
                            : tr("%1 plugin activities").arg(extensionLabels.size());
            mProgressLabel->setText(label);
            mProgressLabel->setVisible(!label.isEmpty());
        }
        return;
    }
    }
}

void SWMMVis::updateSimulationProgressBar()
{
    applyProgressBarState();
}

void SWMMVis::checkpointInventory(QStringList &inputs, QStringList &active) const
{
    for (auto *window : ui->mdiAreaCentral->subWindowList()) {
        auto *project = qobject_cast<SWMMVisProjectWindow *>(window);
        if (!project || !project->modelLayer())
            continue;
        const auto path = project->modelLayer()->modelFilePath();
        if (!path.isEmpty())
            inputs << SimulationRunner::runInputPaths(path)
                   << ProjectSerializer::sidecarPathFor(path);
        if (project->canvas())
            for (auto *layer : project->canvas()->layers()) {
                if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer);
                    mesh && !mesh->sourcePath().isEmpty())
                    inputs << mesh->sourcePath();
                if (auto *result = qobject_cast<SWMMResultsLayer *>(layer);
                    result && !result->resultsFilePath().isEmpty())
                    active << result->resultsFilePath();
                if (auto *result = qobject_cast<SWMM2DResultsLayer *>(layer);
                    result && result->source() && !result->source()->sourcePath().isEmpty())
                    active << result->source()->sourcePath();
            }
    }
    for (auto *runner : std::as_const(mActiveRunners)) {
        active << runner->outputPaths();
        inputs << runner->inpPath();
    }
    for (auto *model : std::as_const(mCheckpointModels)) {
        active << model->reservedPaths();
        for (int row = 0; row < model->rowCount(); ++row)
            for (const auto &f : model->files(row))
                inputs << f.path;
    }
    active << RunPathLease::activePaths();
    inputs.removeDuplicates();
    active.removeDuplicates();
}

bool SWMMVis::prepareCheckpointContext(SWMMVisProjectWindow *project, CheckpointModel *model)
{
    QPointer<SWMMVisProjectWindow> pw(project);
    if (!pw || pw->isClosing() || !pw->modelLayer() || pw->engineVersion() != "6.0.0")
        return false;
    QString error;
    if (pw->hasChanges() && !pw->save(&error)) {
        QMessageBox::warning(this, tr("Checkpoint model"), error);
        return false;
    }
    if (!pw || pw->isClosing() || !pw->modelLayer())
        return false;
    auto r = model->context();
    r.engineVersion = pw->engineVersion();
    r.modelPath = pw->modelLayer()->modelFilePath();
    r.projectRevision = QString::number(pw->modelLayer()->editRevision());
    QFile input(r.modelPath);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (r.modelPath.isEmpty() || !input.open(QIODevice::ReadOnly) || !hash.addData(&input)) {
        QMessageBox::warning(this, tr("Checkpoint model"),
                             tr("Save a readable native model before preparing a checkpoint run."));
        return false;
    }
    r.modelSha256 = hash.result();
    r.ownershipToken.clear();
    int count = 0;
    if (swmm_surface_owner_get(pw->modelLayer()->engine(), nullptr, 0, &count) != SWMM_OK)
        return false;
    if (count) {
        int objects = 0, shares = 0, cells = 0, valid = 0;
        char token[128] = {}, diagnostic[4096] = {};
        const auto rc = swmm_surface_owner_preview(pw->modelLayer()->engine(), nullptr, -1, nullptr,
                                                   0, &objects, nullptr, 0, &shares, nullptr, 0,
                                                   &cells, &valid, token, sizeof token, diagnostic,
                                                   sizeof diagnostic, nullptr, nullptr);
        if (rc || !valid) {
            QMessageBox::warning(this, tr("Checkpoint ownership review"),
                                 QString::fromUtf8(diagnostic));
            return false;
        }
        r.ownershipToken = QString::fromUtf8(token);
    }
    QStringList inputs, active;
    checkpointInventory(inputs, active);
    r.protectedInputs = inputs;
    r.activePaths = active;
    model->setContext(r);
    return true;
}

void SWMMVis::showCheckpoints()
{
    QPointer<SWMMVisProjectWindow> pw(activeProjectWindow());
    if (!pw || pw->isClosing() || !pw->modelLayer() || !pw->modelLayer()->engine())
        return;
    if (pw->engineVersion() != "6.0.0") {
        QMessageBox::information(
            this, tr("Checkpoints"),
            tr("Native checkpoints require the linked current engine. Legacy workers do not provide this workflow."));
        return;
    }
    auto *model = mCheckpointModels.value(pw);
    if (!model) {
        const auto path = pw->modelLayer()->modelFilePath();
        if (path.isEmpty()) {
            QMessageBox::information(this, tr("Checkpoints"), tr("Save this project first."));
            return;
        }
        const auto root = QFileInfo(path).absoluteDir().filePath(
            QFileInfo(path).completeBaseName() + ".checkpoints");
        if (!QDir().mkpath(root)) {
            QMessageBox::warning(this, tr("Checkpoints"),
                                 tr("Cannot create the project checkpoint catalog folder."));
            return;
        }
        model = new CheckpointModel(QDir(root).filePath("catalog.json"), this);
        mCheckpointModels.insert(pw, model);
        CheckpointRequest context;
        context.stagingRoot = root;
        context.outputProfile = SimulationRunner::parseTwoDOutputFile(path).isEmpty() ? 1 : 4;
        context.sourceHistory = context.outputProfile == 4;
        model->setContext(context);
        connect(pw->modelLayer(), &SWMMModelLayer::modelEdited, model, [model, pw] {
            auto r = model->context();
            r.projectRevision = pw && pw->modelLayer()
                                    ? QString::number(pw->modelLayer()->editRevision())
                                    : QStringLiteral("closed");
            r.modelSha256.clear();
            model->setContext(r);
        });
        connect(pw->modelLayer(), &SWMMModelLayer::engineAboutToClose, model, [model] {
            auto r = model->context();
            r.modelSha256.clear();
            r.projectRevision = "engine closed";
            model->setContext(r);
        });
        connect(pw, &QObject::destroyed, this, [this, key = pw.data(), model] {
            mCheckpointModels.remove(key);
            if (auto dialog = mCheckpointDialogs.take(key))
                dialog->deleteLater();
            model->closeProject();
            if (!model->busy())
                model->deleteLater();
            else
                connect(model, &CheckpointModel::stateChanged, model, [model] {
                    if (!model->busy())
                        model->deleteLater();
                });
        });
        struct Job {
            int id = -1;
            double start = 0, end = 0;
        };
        auto job = std::make_shared<Job>();
        connect(model, &CheckpointModel::runStarted, this,
                [this, pw, job](const QString &label, const QString &path) {
                    if (!pw || pw->isClosing())
                        return;
                    job->id = mSimStatusModel->addOrReuseJobForModel(pw, label, path, "6.0.0");
                    job->start = job->end = 0;
                    mRunningSimProgress[job->id] = 0;
                    updateSimulationProgressBar();
                    ui->dockWidgetSimulationStatus->show();
                    mSimStatusModel->updateProgress(job->id, 0, {}, qQNaN(), qQNaN());
                });
        connect(model, &CheckpointModel::runTimeline, this,
                [this, pw, job](double start, double end) {
                    job->start = start;
                    job->end = end;
                    if (pw && !pw->isClosing())
                        mSimStatusModel->setSimulationDates(
                            job->id, openswmmvis::core::swmmDateTimeToMilliseconds(start),
                            openswmmvis::core::swmmDateTimeToMilliseconds(end));
                });
        connect(model, &CheckpointModel::runProgress, this, [this, pw, job](double seconds) {
            if (!pw || pw->isClosing())
                return;
            const double span = (job->end - job->start) * swmmunits::kSecPerDay;
            const double fraction = span > 0 ? std::clamp(seconds / span, 0.0, 1.0) : 0;
            mSimStatusModel->updateProgress(
                job->id, fraction,
                openswmmvis::core::swmmDateTimeToMilliseconds(job->start + seconds / swmmunits::kSecPerDay),
                qQNaN(), qQNaN());
            mRunningSimProgress[job->id] = fraction;
            updateSimulationProgressBar();
        });
        connect(model, &CheckpointModel::runSnowLedgerChanged, this,
                [this, pw, job](const QStringList &rows) {
                    if (pw && !pw->isClosing())
                        mSimStatusModel->updateSnowLedger(job->id, rows);
                });
        connect(model, &CheckpointModel::runFinished, this,
                [this, pw, job](const CheckpointResult &result) {
                    mRunningSimProgress.remove(job->id);
                    updateSimulationProgressBar();
                    if (!pw || pw->isClosing())
                        return;
                    mSimStatusModel->finishJob(job->id, result.success, result.errorCode,
                                               result.error, result.runoffError,
                                               result.routingError, result.twoDError);
                    onLogMessage(tr("Checkpoint run accepted %1 s. Files: %2")
                                     .arg(openswmmvis::displayNumber(result.acceptedSeconds),
                                          result.outputPaths.join(", ")));
                });
        connect(model, &CheckpointModel::notice, this,
                [this](const QString &text) { onLogMessage(text); });
    }
    unsigned long caps = 0;
    swmm_checkpoint_capabilities(pw->modelLayer()->engine(), &caps);
    model->setCapabilities(caps);
    auto dialog = mCheckpointDialogs.value(pw);
    if (!dialog) {
        dialog = new CheckpointsDialog(model, this);
        mCheckpointDialogs.insert(pw, dialog);
        dialog->setPreparation([this, pw, model](bool frozenModel) {
            if (!pw || pw->isClosing())
                return false;
            if (!frozenModel) {
                QStringList inputs, active;
                checkpointInventory(inputs, active);
                model->setInventory(inputs, active);
                return true;
            }
            const auto id = mSimStatusModel->ensureJobForModel(
                pw, QFileInfo(pw->modelLayer()->modelFilePath()).fileName(),
                pw->modelLayer()->modelFilePath(), pw->engineVersion());
            if (mActiveRunners.contains(id)) {
                QMessageBox::information(
                    this, tr("Checkpoints"),
                    tr("Stop the ordinary run or wait for it to finish before preparing a checkpoint operation."));
                return false;
            }
            return prepareCheckpointContext(pw, model);
        });
    }
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

void SWMMVis::clearSimulationStatusForProject(SWMMVisProjectWindow *pw)
{
    if (!pw || !mSimStatusModel)
        return;

    const QList<int> removed = mSimStatusModel->clearJobsForModel(pw);
    if (removed.isEmpty())
        return;

    for (int jobId : removed) {
        // Cancel still-running runners — the user has signaled (by closing
        // the project or removing its output) that the run's results are
        // no longer wanted. The finished() lambda still fires later but
        // its model/progress-map writes no-op against the cleared state.
        // Cancellation is asynchronous: retain output reservations until
        // finished(), even after the project's status rows disappear.
        const auto operationId = mLatestRunAttempts.take(jobId);
        requestRunCancellation(operationId);
        if (auto *registry = openswmmvis::ExtensionStateRegistry::instance())
            registry->retireOperation(operationId);
        mRunningSimProgress.remove(jobId);
        mSimulationStarts.remove(jobId);
        mActive2DResultsLayers.remove(jobId);
        mDeferred2DFinish.remove(jobId);
    }

    updateSimulationProgressBar();

    // Mirror the finished-handler logic: when the last runner is gone,
    // drop Pause/Cancel back to their default-disabled state.
    if (mActiveRunners.isEmpty()) {
        if (ui->actionPauseExecution->isChecked()) {
            QSignalBlocker b(ui->actionPauseExecution);
            ui->actionPauseExecution->setChecked(false);
        }
        ui->actionPauseExecution->setEnabled(false);
        ui->actionCancelExecution->setEnabled(false);
    }
}

void SWMMVis::onAbout()
{
    AboutDialog dlg(this);
    dlg.exec();
}

void SWMMVis::onSimulationOptions()
{
    QPointer<SWMMVisProjectWindow> pw(activeProjectWindow());
    if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine()) {
        onLogMessage(tr("Open a SWMM project first to edit simulation options."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }

    SimulationOptionsDialog dlg(pw->modelLayer()->engine(), pw->modelLayer(), pw->engineVersion(),
                                pw, this);
    dlg.exec();
    if (pw && dlg.wroteAnyChanges()) {
        pw->setHasChanges(true);
        // Some option changes (e.g. FLOW_UNITS via this dialog later) want
        // status-bar widgets re-synced — re-run the activate handler.
        onActiveSubWindowChanged(pw);
        // [2D_OPTIONS] INFILTRATION decides the engine's cell ownership, which the
        // mesh panels read; refetch it now rather than at the next model edit.
        if (pw->canvas())
            for (OpenSWMMVisLayer *layer : pw->canvas()->layers())
                if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer))
                    mesh->refreshInfiltrationOwnership();
    }
}

void SWMMVis::onClimatology(int tab)
{
    QPointer<SWMMVisProjectWindow> pw(activeProjectWindow());
    if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine()) {
        onLogMessage(tr("Open a SWMM project first to edit climatology."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }

    const auto engine = pw->modelLayer()->engine();
    const QString anchor = pw->modelLayer()->modelFilePath().isEmpty()
                               ? QString()
                               : QFileInfo(pw->modelLayer()->modelFilePath()).absolutePath();
    OpenSWMMVis::ConfigSnapshot before(swmm_config_snapshot_create(engine));
    const QString beforeIdentity = OpenSWMMVis::configurationIdentity(engine, anchor, {});
    ClimatologyDialog dlg(engine, pw->modelLayer(), this);
    if (!anchor.isEmpty())
        dlg.setProjectAnchor(anchor);
    connect(pw->modelLayer(), &SWMMModelLayer::engineAboutToClose, &dlg,
            &ClimatologyDialog::invalidateEngine);
    connect(pw->modelLayer(), &QObject::destroyed, &dlg, &ClimatologyDialog::invalidateEngine);
    dlg.setCurrentTab(tab);
    if (dlg.exec() == QDialog::Accepted && pw && dlg.wroteAnyChanges()) {
        pw->setHasChanges(true);
        if (pw->modelLayer() && pw->modelLayer()->engine() == engine && pw->canvas())
            OpenSWMMVis::pushConfigurationUndo(
                pw->canvas()->undoStack(), pw->modelLayer(), tr("Edit climatology"),
                std::move(before), beforeIdentity, anchor, {}, [this](const QString &error) {
                    onLogMessage(error, OpenSWMMVisLogMessage::Warning);
                });
    }
}

void SWMMVis::onEditWaterAgeSources()
{
    QPointer<SWMMVisProjectWindow> pw(activeProjectWindow());
    if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine()) {
        onLogMessage(tr("Open a SWMM project first to edit water age sources."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }

    OpenSWMMVis::WaterAgeSourcesDialog dlg(pw->modelLayer()->engine(), this);
    connect(pw->modelLayer(), &SWMMModelLayer::engineAboutToClose, &dlg,
            &OpenSWMMVis::WaterAgeSourcesDialog::invalidateEngine);
    connect(pw->modelLayer(), &QObject::destroyed, &dlg,
            &OpenSWMMVis::WaterAgeSourcesDialog::invalidateEngine);
    connect(pw, &SWMMVisProjectWindow::aboutToClose, &dlg,
            &OpenSWMMVis::WaterAgeSourcesDialog::invalidateEngine);
    connect(&dlg, &OpenSWMMVis::WaterAgeSourcesDialog::changesApplied, pw, [pw] {
        if (pw)
            pw->setHasChanges(true);
    });
    dlg.exec();
    if (pw && dlg.wroteAnyChanges())
        pw->setHasChanges(true);
}

void SWMMVis::onEditInitialQuality()
{
    QPointer<SWMMVisProjectWindow> pw(activeProjectWindow());
    if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine()) {
        onLogMessage(tr("Open a SWMM project first to edit initial quality."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }

    OpenSWMMVis::InitialQualityDialog dlg(pw->modelLayer()->engine(), this);
    connect(&dlg, &OpenSWMMVis::InitialQualityDialog::changesApplied, pw,
            [pw] { pw->setHasChanges(true); });
    connect(pw->modelLayer(), &SWMMModelLayer::engineAboutToClose, &dlg,
            &OpenSWMMVis::InitialQualityDialog::invalidateEngine);
    connect(pw->modelLayer(), &QObject::destroyed, &dlg,
            &OpenSWMMVis::InitialQualityDialog::invalidateEngine);
    connect(pw, &SWMMVisProjectWindow::aboutToClose, &dlg,
            &OpenSWMMVis::InitialQualityDialog::invalidateEngine);
    dlg.exec();
    if (dlg.wroteAnyChanges()) {
        // The Attribute Table surfaces the same [INITIAL_QUALITY] rows as
        // per-constituent columns — reload it so a whole-model edit shows
        // up without switching categories (CLAUDE.md §5.1 sync).
        if (mAttributeTablePanel)
            mAttributeTablePanel->refresh();
    }
}

void SWMMVis::onEditHeatConfig(int tab)
{
    QPointer<SWMMVisProjectWindow> pw(activeProjectWindow());
    if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine()) {
        onLogMessage(tr("Open a SWMM project first to edit the heat "
                        "configuration."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }

    const auto engine = pw->modelLayer()->engine();
    OpenSWMMVis::HeatSnapshot before(swmm_heat_snapshot_create(engine));
    const auto beforeIdentity = OpenSWMMVis::HeatConfigDialog::configurationSignature(engine);
    OpenSWMMVis::HeatConfigDialog dlg(engine, this);
    bool editRadiation = false;
    connect(&dlg, &OpenSWMMVis::HeatConfigDialog::radiationEditorRequested, &dlg,
            [&] { editRadiation = true; });
    bool editGroundwaterSettings = false;
    connect(&dlg, &OpenSWMMVis::HeatConfigDialog::groundwaterSettingsRequested, &dlg,
            [&] { editGroundwaterSettings = true; });
    bool assignRaster = false;
    connect(&dlg, &OpenSWMMVis::HeatConfigDialog::rasterAssignmentRequested, &dlg,
            [&] { assignRaster = true; });
    if (tab >= 0)
        dlg.setCurrentTab(tab);
    connect(pw->modelLayer(), &SWMMModelLayer::engineAboutToClose, &dlg,
            &OpenSWMMVis::HeatConfigDialog::invalidateEngine);
    connect(pw->modelLayer(), &QObject::destroyed, &dlg,
            &OpenSWMMVis::HeatConfigDialog::invalidateEngine);
    connect(pw, &SWMMVisProjectWindow::aboutToClose, &dlg,
            &OpenSWMMVis::HeatConfigDialog::invalidateEngine);
    connect(&dlg, &OpenSWMMVis::HeatConfigDialog::changesApplied, pw, [pw] {
        if (pw)
            pw->setHasChanges(true);
    });
    dlg.exec();
    if (pw && dlg.wroteAnyChanges()) {
        pw->setHasChanges(true);
        if (before && pw->modelLayer() && pw->modelLayer()->engine() == engine && pw->canvas() &&
            pw->canvas()->undoStack()) {
            OpenSWMMVis::HeatSnapshot after(swmm_heat_snapshot_create(engine));
            if (after) {
                QPointer<SWMMModelLayer> model(pw->modelLayer());
                pw->canvas()->undoStack()->push(new OpenSWMMVis::HeatConfigurationUndo(
                    model, engine, std::move(before), std::move(after), beforeIdentity,
                    OpenSWMMVis::HeatConfigDialog::configurationSignature(engine),
                    [model] { return model ? model->engine() : nullptr; },
                    OpenSWMMVis::HeatConfigDialog::configurationSignature,
                    [pw, model] {
                        if (model) {
                            model->markEdited();
                            emit model->optionsChanged(
                                {"HEAT_TRANSPORT", "HEAT_FLUXES", "HEAT_SOURCES"});
                        }
                        if (pw)
                            pw->setHasChanges(true);
                    },
                    [this](const QString &error) {
                        onLogMessage(error, OpenSWMMVisLogMessage::Warning);
                    }));
            }
        }
    }
    if (pw && pw->modelLayer() && pw->modelLayer()->engine() == engine && dlg.wroteAnyChanges())
        emit pw->modelLayer()->optionsChanged({"HEAT_TRANSPORT", "HEAT_FLUXES", "HEAT_SOURCES"});
    if (pw && editGroundwaterSettings && pw->modelLayer() && pw->modelLayer()->engine() == engine) {
        auto *model = pw->modelLayer();
        QPointer<SWMMModelLayer> modelGuard(model);
        const QString anchor = QFileInfo(model->modelFilePath()).absolutePath();
        const QStringList optionKeys =
            openswmmvis::ui::Mesh2DGroundwaterDialog::configurationOptionKeys();
        OpenSWMMVis::ConfigSnapshot before(swmm_config_snapshot_create(engine));
        const QString beforeIdentity =
            OpenSWMMVis::configurationIdentity(engine, anchor, optionKeys);
        openswmmvis::ui::Mesh2DGroundwaterDialog groundwater(
            engine, this, openswmmvis::ui::Mesh2DGroundwaterDialog::Page::Options,
            pw->unitSystem());
        bool applied = false;
        connect(&groundwater, &openswmmvis::ui::Mesh2DGroundwaterDialog::changesMayHaveBeenApplied,
                pw, [pw, modelGuard] {
                    if (pw)
                        pw->setHasChanges(true);
                    if (modelGuard)
                        modelGuard->markEdited();
                });
        connect(&groundwater, &openswmmvis::ui::Mesh2DGroundwaterDialog::applied, &groundwater,
                [&applied] { applied = true; });
        connect(model, &SWMMModelLayer::engineAboutToClose, &groundwater,
                &openswmmvis::ui::Mesh2DGroundwaterDialog::invalidateContext);
        connect(model, &QObject::destroyed, &groundwater,
                &openswmmvis::ui::Mesh2DGroundwaterDialog::invalidateContext);
        connect(pw, &SWMMVisProjectWindow::aboutToClose, &groundwater,
                &openswmmvis::ui::Mesh2DGroundwaterDialog::invalidateContext);
        groundwater.exec();
        if (applied && pw && modelGuard && pw->modelLayer() == modelGuard &&
            modelGuard->engine() == engine) {
            modelGuard->markEdited();
            pw->setHasChanges(true);
            if (pw->canvas() && pw->canvas()->undoStack())
                OpenSWMMVis::pushConfigurationUndo(
                    pw->canvas()->undoStack(), modelGuard,
                    tr("Edit 2D groundwater transport and thermal settings"), std::move(before),
                    beforeIdentity, anchor, optionKeys, [this](const QString &error) {
                        onLogMessage(error, OpenSWMMVisLogMessage::Warning);
                    });
            emit modelGuard->optionsChanged(optionKeys);
        }
    }
    if (pw && editRadiation)
        onClimatology(ClimatologyDialog::TabRadiation);
    if (pw && assignRaster && pw->modelLayer() && pw->modelLayer()->engine() == engine) {
        OpenSWMMVis::HeatRasterAssignDialog assignment(pw->modelLayer(), pw->canvas(), this);
        assignment.exec();
    }
}

void SWMMVis::onEditReactionSystem()
{
    QPointer<SWMMVisProjectWindow> pw(activeProjectWindow());
    if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine()) {
        onLogMessage(tr("Open a SWMM project first to edit the reaction "
                        "system."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }

    OpenSWMMVis::ReactionSystemEditorDialog dlg(pw->modelLayer()->engine(), this);
    connect(pw->modelLayer(), &SWMMModelLayer::engineAboutToClose, &dlg,
            &OpenSWMMVis::ReactionSystemEditorDialog::invalidateEngine);
    connect(pw->modelLayer(), &QObject::destroyed, &dlg,
            &OpenSWMMVis::ReactionSystemEditorDialog::invalidateEngine);
    connect(pw, &SWMMVisProjectWindow::aboutToClose, &dlg,
            &OpenSWMMVis::ReactionSystemEditorDialog::invalidateEngine);
    dlg.exec();
    if (pw && dlg.wroteAnyChanges())
        pw->setHasChanges(true);
}

// ── Toolbar quick-wins (Phase 2) ────────────────────────────────────────────

namespace
{
//! Show + raise the QDockWidget ancestor of \p w (if any).
/**
 * @brief Show/raise the first QDockWidget in a widget's ancestor chain, including itself.
 * @param w Optional borrowed starting widget; null/no dock is inert. Does not set focus,
 * create a dock, reparent content or acquire ownership.
 */
void raiseDockAncestor(QWidget *w)
{
    for (QWidget *p = w; p; p = p->parentWidget())
        if (auto *d = qobject_cast<QDockWidget *>(p)) {
            d->show();
            d->raise();
            return;
        }
}
} // namespace

void SWMMVis::onSearch()
{
    if (!mObjectBrowserPanel)
        return;
    raiseDockAncestor(mObjectBrowserPanel);
    mObjectBrowserPanel->focusSearch();
}

void SWMMVis::onTabularView()
{
    if (!mAttributeTablePanel)
        return;
    raiseDockAncestor(mAttributeTablePanel);
    mAttributeTablePanel->setFocus(Qt::ShortcutFocusReason);
}

namespace
{
using DatasetDone = std::function<void()>;
using DatasetLoader = std::function<void(const QString &, DatasetDone)>;

// Keep each file's worker and optional sublayer picker in selection order.
// The target stays bound to the project that opened the file dialog.
class DatasetBatch : public QObject
{
public:
    /**
     * @brief Create a queued sequential dataset batch without starting its first load.
     * @param owner Optional QObject owner; parentless instance needs eventual
     * completion/deletion.
     * @param target Borrowed guarded destination; disappearance stops subsequent advance calls.
     * @param paths Borrowed ordered list copied into batch; duplicates remain.
     * @param loader Callable moved into batch; must remain callable and report completion once
     * per file to advance. Work must manage its own asynchronous resource lifetimes.
     */
    DatasetBatch(QObject *owner, QObject *target, const QStringList &paths, DatasetLoader loader)
        : QObject(owner), target_(target), paths_(paths), loader_(std::move(loader))
    {
    }
    /**
     * @brief Start the next path load or schedule deletion when destination vanished/list
     * exhausted.
     * Invokes stored loader synchronously with the next copied path and a guarded one-shot done
     * callback. First done queues the next turn; duplicate done calls are ignored. Missing done
     * stalls until owner/target deletion; exceptions are not caught and no timeout/cancel is
     * provided. Does not roll back layers already loaded or retarget to a new project.
     */
    void advance()
    {
        if (!target_ || next_ == paths_.size()) {
            deleteLater();
            return;
        }
        QPointer<DatasetBatch> self(this);
        auto completed = std::make_shared<bool>(false);
        loader_(paths_.at(next_++), [self, completed] {
            if (!self || *completed)
                return;
            *completed = true;
            QTimer::singleShot(0, self, [self] {
                if (self)
                    self->advance();
            });
        });
    }

private:
    QPointer<QObject> target_;
    QStringList paths_;
    DatasetLoader loader_;
    int next_ = 0;
};
/**
 * @brief Allocate a target-guarded batch and queue its first sequential load.
 * @param owner Optional QObject parent; normally main window, kept valid by caller protocol.
 * @param target Optional borrowed destination; null is inert and destruction queues batch
 * deletion.
 * @param paths Borrowed list copied into batch; empty is inert.
 * @param loader Callable moved into batch; owns loading/error reporting and must invoke its
 * done callback to continue. No return/result aggregation, worker pool or atomic rollback.
 */
void addDatasetBatch(QObject *owner, QObject *target, const QStringList &paths,
                     DatasetLoader loader)
{
    if (!target || paths.isEmpty())
        return;
    auto *batch = new DatasetBatch(owner, target, paths, std::move(loader));
    QObject::connect(target, &QObject::destroyed, batch, &QObject::deleteLater);
    QTimer::singleShot(0, batch, [batch] { batch->advance(); });
}
} // namespace

void SWMMVis::onAddDelimitedData()
{
    MapCanvas *c = activeCanvas();
    if (!c) {
        onLogMessage(tr("Open a project first to add delimited data."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }
    QPointer<MapCanvas> target(c);
    QPointer<SWMMVis> self(this);
    const QStringList paths = openswmmvis::ui::FileOpenDialog::getOpenFileNames(
        QStringLiteral("delimited"), this, tr("Add Delimited Data"),
        mRecentFiles.isEmpty() ? QDir::homePath() : QFileInfo(mRecentFiles.first()).absolutePath(),
        tr("Delimited text (*.csv *.tsv *.txt);;All files (*)"));
    if (!self || !target || paths.isEmpty())
        return;

    addDatasetBatch(this, target, paths, [this, target](const QString &path, DatasetDone done) {
        auto *c = target.data();
        beginFileOpen(path);
        QElapsedTimer t;
        t.start();
        auto *layer = new TabularDataLayer(QFileInfo(path).fileName());
        QString err;
        if (!layer->loadFromFile(path, &err)) {
            endFileOpen(path, false, QString(), t.elapsed(), err);
            delete layer;
            done();
            return;
        }
        c->addLayer(layer, true);
        c->zoomToFullExtent();
        endFileOpen(path, true, tr("%1 rows").arg(layer->rowCount()), t.elapsed());
        done();
    });
}

void SWMMVis::onSummarizeResults()
{
    auto *pw = activeProjectWindow();
    if (!pw) {
        onLogMessage(tr("Summarize Results: open a project first."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }
    auto *layer = pw->activeResultsLayer();
    auto *mesh = pw->active2DResultsLayer();
    if (!layer && !mesh) {
        QMessageBox::information(this, tr("No Results"),
                                 tr("Run a simulation or load a results (.out) file first."));
        return;
    }

    auto *dlg = new openswmmvis::ui::StatisticsDashboardDialog(layer, this);
    dlg->setProject(pw->modelLayer(), pw->selectionManager(), pw->canvas());
    // V6: the 2D regions tab (map-selected cells, selection, tags, domain).
    if (mesh)
        dlg->set2DResults(mesh, openswmmvis::results::cellTagsFromEngine(
                                    pw->modelLayer() ? pw->modelLayer()->engine() : nullptr));
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->show();
}

void SWMMVis::onTabularResults()
{
    auto *pw = activeProjectWindow();
    if (!pw) {
        onLogMessage(tr("Tabular Results: open a project first."), OpenSWMMVisLogMessage::Warning);
        return;
    }
    auto *layer = pw->activeResultsLayer();
    auto *mesh = pw->active2DResultsLayer();
    if (!layer && !mesh) {
        QMessageBox::information(this, tr("No Results"),
                                 tr("Run a simulation or load a results (.out) file first."));
        return;
    }
    auto *dlg = new openswmmvis::ui::TabularResultsDialog(layer, mesh, this);
    if (mesh)
        dlg->setCellTags(openswmmvis::results::cellTagsFromEngine(
            pw->modelLayer() ? pw->modelLayer()->engine() : nullptr));
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->show();
}

void SWMMVis::onExport2DResults()
{
    export2DResults(nullptr);
}

void SWMMVis::export2DResults(SWMM2DResultsLayer *preselected)
{
    auto *pw = activeProjectWindow();
    if (!pw) {
        onLogMessage(tr("Export 2D Results: open a project first."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }
    // The layer tree's "Export 2D Results…" names its run; the Analysis menu
    // entry exports the active one.
    QPointer<SWMM2DResultsLayer> layer = preselected ? preselected : pw->active2DResultsLayer();
    IMesh2DSource *source = layer ? layer->source() : nullptr;
    if (!source || source->timeCount() <= 0) {
        QMessageBox::information(this, tr("No 2D Results"),
                                 tr("Pick a results layer in the Analysis toolbar's \"2D results\" "
                                    "selector, or run a simulation with 2D reporting enabled."));
        return;
    }

    // A live source keeps receiving ticks through every event-loop pump
    // below (the modal dialog, the progress callback). Two things must not
    // happen to it meanwhile: its history must not THIN (frame indices handed
    // to the dialog would shift), and the runner's finished handler must not
    // SWAP it for the .h5 (that destroys the object under the exporter).
    // Pin the history and defer the adoption for the whole slot; appends
    // still land, so the history grows at tick rate for as long as the
    // dialog stays open (bounded by the runner's back-pressure).
    const bool live = source->isLive();
    if (auto *engineSrc = live ? dynamic_cast<EngineMesh2DSource *>(source) : nullptr)
        engineSrc->setHistoryPinned(true);
    mExport2DInFlight = true;
    const auto releaseLive = qScopeGuard([this, layer, source]() {
        // Unpin BEFORE the deferred adoption: the swap deletes the source.
        // Only while the layer still holds it — a torn-down layer took the
        // source with it.
        if (layer && layer->source() == source)
            if (auto *engineSrc = dynamic_cast<EngineMesh2DSource *>(source))
                engineSrc->setHistoryPinned(false);
        mExport2DInFlight = false;
        const auto deferred = std::exchange(mDeferred2DFinish, {});
        for (auto it = deferred.cbegin(); it != deferred.cend(); ++it)
            adoptFinished2DResults(it.key(), it.value().success, it.value().errorCode, it.value().operationId);
    });

    const double unitFactor = layer->depthToMeshUnits();

    openswmmvis::ui::Mesh2DExportDialogInputs inputs;
    inputs.live = live;
    for (int t = 0; t < source->timeCount(); ++t)
        inputs.times << source->simTimeAt(t);
    inputs.currentIndex = layer->currentTimeIndex();
    const openswmmvis::io::Mesh2DGridHint hint =
        openswmmvis::io::mesh2DGridHint(source, unitFactor);
    inputs.suggestedCellSize = hint.suggestedCellSize;
    inputs.extentWidth = hint.extentWidth;
    inputs.extentHeight = hint.extentHeight;
    inputs.hasVelocity =
        source->hasFaceField("Mesh2_face_vx") && source->hasFaceField("Mesh2_face_vy");
    inputs.lengthUnit = qFuzzyCompare(unitFactor, 1.0) ? tr("m") : tr("ft");

    // Default the output beside the project, named after it.
    const QString inpPath = pw->modelLayer() ? pw->modelLayer()->modelFilePath() : QString();
    const QFileInfo inpInfo(inpPath);
    inputs.defaultDir =
        inpInfo.absolutePath().isEmpty() ? QDir::homePath() : inpInfo.absolutePath();
    inputs.defaultBaseName = inpInfo.completeBaseName().isEmpty()
                                 ? QStringLiteral("results_2d")
                                 : inpInfo.completeBaseName() + QStringLiteral("_2d");

    openswmmvis::ui::Mesh2DResultsExportDialog dlg(inputs, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    if (!layer || layer->source() != source)
        return; // layer torn down under the dialog

    openswmmvis::io::Mesh2DExportInputs exportInputs;
    exportInputs.source = source;
    exportInputs.unitFactor = unitFactor;
    exportInputs.dryDepthM = layer->dryDepth();
    if (auto *srs = layer->srs())
        exportInputs.srsWkt = srs->toWkt();

    // The export is I/O bound and cancellable through its own callback, and
    // IMesh2DSource is GUI-thread state, so it runs here behind a modal
    // progress dialog rather than on a worker.
    QProgressDialog progress(tr("Exporting 2D results…"), tr("Cancel"), 0, 100, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(400);
    progress.setAutoClose(false);
    progress.setAutoReset(false);

    openswmmvis::io::Mesh2DExportReport report;
    const bool ok = openswmmvis::io::exportMesh2DResults(
        exportInputs, dlg.options(),
        [&](int done, int total, const QString &what) {
            progress.setMaximum(std::max(1, total));
            progress.setValue(std::min(done, total));
            progress.setLabelText(what);
            QCoreApplication::processEvents();
            return !progress.wasCanceled();
        },
        &report);
    progress.close();

    for (const QString &warning : std::as_const(report.warnings))
        onLogMessage(tr("Export 2D Results: %1").arg(warning), OpenSWMMVisLogMessage::Warning);

    if (ok) {
        onLogMessage(tr("Export 2D Results: wrote %n file(s) to %1", "", report.files.size())
                         .arg(QFileInfo(dlg.options().basePath).absolutePath()),
                     OpenSWMMVisLogMessage::Information);
        statusBar()->showMessage(tr("Exported %n 2D result file(s).", "", report.files.size()),
                                 5000);
    } else if (report.error == QLatin1String("Cancelled")) {
        onLogMessage(tr("Export 2D Results: canceled; no files were kept."),
                     OpenSWMMVisLogMessage::Information);
    } else {
        QMessageBox::warning(this, tr("Export Failed"),
                             tr("The 2D results could not be exported.\n\n%1").arg(report.error));
    }
}

openswmmvis::io::ExportReport SWMMVis::runExportJob(
    const QString &title,
    const std::function<bool(const std::function<bool(int, int, const QString &)> &,
                             openswmmvis::io::ExportReport *)> &job)
{
    // The worker only touches its snapshot and GDAL; progress and Cancel cross
    // threads through atomics, read here by a timer (FEATURE_LAYER_ROLES §8.5).
    auto done = std::make_shared<std::atomic<int>>(0);
    auto total = std::make_shared<std::atomic<int>>(100);
    auto cancel = std::make_shared<std::atomic<bool>>(false);

    QProgressDialog progress(title, tr("Cancel"), 0, 100, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(300);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    connect(&progress, &QProgressDialog::canceled, this, [cancel] { *cancel = true; });

    QTimer tick;
    connect(&tick, &QTimer::timeout, this, [&progress, done, total] {
        progress.setMaximum(std::max(1, total->load()));
        progress.setValue(std::min(done->load(), total->load()));
    });
    tick.start(100);

    QFutureWatcher<openswmmvis::io::ExportReport> watcher;
    QEventLoop loop;
    connect(&watcher, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run([job, done, total, cancel]() {
        openswmmvis::io::ExportReport rep;
        job(
            [done, total, cancel](int d, int t, const QString &) {
                *done = d;
                *total = t;
                return !cancel->load();
            },
            &rep);
        return rep;
    }));
    loop.exec();
    tick.stop();
    progress.close();
    return watcher.result();
}

void SWMMVis::onExportLayerRequested(const openswmmvis::ui::LayerExportTarget &target)
{
    using K = openswmmvis::ui::LayerExportTarget::Kind;
    using openswmmvis::ui::ExportDialogSetup;
    using openswmmvis::ui::ExportItem;
    namespace oio = openswmmvis::io;

    auto *pw = activeProjectWindow();
    if (!pw || !target.isValid() || !target.layer)
        return;
    if (target.kind == K::Results2D) {
        export2DResults(qobject_cast<SWMM2DResultsLayer *>(target.layer));
        return;
    }

    // Defaults beside the project, named after it.
    const QString inpPath = pw->modelLayer() ? pw->modelLayer()->modelFilePath() : QString();
    const QFileInfo inpInfo(inpPath);
    const QString project = inpInfo.completeBaseName().isEmpty() ? QStringLiteral("export")
                                                                 : inpInfo.completeBaseName();
    ExportDialogSetup setup;
    setup.defaultDir = inpInfo.absolutePath().isEmpty() ? QDir::homePath() : inpInfo.absolutePath();
    // An export replaces its destination: never the feature store or a file
    // the project has open (the model, a run's results, a layer's source).
    setup.protectedPaths << featureGpkgPathFor(pw);
    if (pw->modelLayer())
        setup.protectedPaths << pw->modelLayer()->modelFilePath();
    if (MapCanvas *canvas = pw->canvas()) {
        for (OpenSWMMVisLayer *l : canvas->layers()) {
            if (auto *v = qobject_cast<GISVectorLayer *>(l))
                setup.protectedPaths << v->filePath();
            else if (auto *r = qobject_cast<GISRasterLayer *>(l))
                setup.protectedPaths << r->filePath();
            else if (auto *m = qobject_cast<SWMM2DMeshLayer *>(l))
                setup.protectedPaths << m->sourcePath();
            else if (auto *o = qobject_cast<SWMMResultsLayer *>(l))
                setup.protectedPaths << o->resultsFilePath() << o->reportFilePath();
        }
    }
    setup.protectedPaths.removeAll(QString());
    const auto crsOf = [&setup](const OpenSWMMVisLayer *l) {
        if (const SpatialReferenceSystem *srs = l ? l->srs() : nullptr) {
            setup.sourceSrsWkt = srs->toWkt();
            setup.sourceCrsLabel = srs->toAuthority();
        }
    };

    SWMMModelLayer *model = nullptr;
    SWMMResultsLayer *run = nullptr;
    GISVectorLayer *vector = nullptr;
    SWMM2DMeshLayer *mesh = nullptr;
    GISRasterLayer *raster = nullptr;

    switch (target.kind) {
    case K::SwmmObjects: {
        run = qobject_cast<SWMMResultsLayer *>(target.layer);
        model = qobject_cast<SWMMModelLayer *>(target.layer);
        if (!model)
            model = pw->modelLayer();
        if (!model)
            return;
        if (!run)
            run = pw->activeResultsLayer(); // offered, not ticked
        setup.mode = ExportDialogSetup::Mode::SwmmObjects;
        for (const int cat : oio::swmmSpatialCategories()) {
            const auto c = static_cast<SWMMModelLayer::Category>(cat);
            const int n = model->categoryCount(c);
            ExportItem it;
            it.id = cat;
            it.label = QStringLiteral("%1 (%2)").arg(SWMMModelLayer::kindKey(c)).arg(n);
            it.stem = oio::swmmTableName(cat);
            // §8.2: everything with objects, or just the type right-clicked.
            it.checked = target.category >= 0 ? cat == target.category : n > 0;
            setup.items << it;
        }
        const QString what =
            target.category >= 0
                ? SWMMModelLayer::kindKey(static_cast<SWMMModelLayer::Category>(target.category))
                : tr("SWMM objects");
        setup.title =
            target.withResults ? tr("Export %1 with results").arg(what) : tr("Export %1").arg(what);
        setup.sourceName = tr("Model: %1").arg(model->name());
        setup.hasSelection = !model->selectedElementNames().isEmpty();
        setup.canIncludeResults = (run != nullptr);
        setup.includeResults = target.withResults && run;
        setup.defaultBaseName =
            target.category >= 0 ? project + QLatin1Char('_') + oio::swmmTableName(target.category)
                                 : project + QStringLiteral("_objects");
        crsOf(model);
        break;
    }
    case K::VectorLayer: {
        vector = qobject_cast<GISVectorLayer *>(target.layer);
        if (!vector)
            return;
        setup.mode = ExportDialogSetup::Mode::VectorLayer;
        const QString stem = openswmmvis::feature::sanitizeTableName(vector->name()).isEmpty()
                                 ? QStringLiteral("layer")
                                 : openswmmvis::feature::sanitizeTableName(vector->name());
        setup.items << ExportItem{0, vector->name(), stem, true};
        setup.title = tr("Export %1").arg(vector->name());
        setup.sourceName = tr("Layer: %1").arg(vector->name());
        setup.hasSelection = !vector->selectedFeatureIds().isEmpty();
        setup.defaultBaseName = stem;
        setup.protectedPaths << vector->filePath();
        crsOf(vector);
        break;
    }
    case K::Mesh: {
        mesh = qobject_cast<SWMM2DMeshLayer *>(target.layer);
        if (!mesh)
            return;
        setup.mode = ExportDialogSetup::Mode::Mesh;
        const struct {
            unsigned bit;
            int table;
            QString label;
            QString stem;
            int n;
        } parts[] = {
            {oio::MeshExportCells, 2, tr("Cells (polygons)"), QStringLiteral("mesh_cells"),
             mesh->triangleCount()},
            {oio::MeshExportEdges, 1, tr("Edges (lines)"), QStringLiteral("mesh_edges"),
             mesh->edgeCount()},
            {oio::MeshExportVertices, 0, tr("Vertices (points)"), QStringLiteral("mesh_vertices"),
             mesh->vertexCount()},
        };
        for (const auto &p : parts)
            setup.items << ExportItem{int(p.bit), QStringLiteral("%1 — %2").arg(p.label).arg(p.n),
                                      p.stem, target.meshTable < 0 || target.meshTable == p.table};
        setup.title = tr("Export mesh %1").arg(mesh->name());
        setup.sourceName = tr("Mesh: %1").arg(mesh->name());
        setup.defaultBaseName = project + QStringLiteral("_mesh");
        crsOf(mesh);
        break;
    }
    case K::Raster: {
        raster = qobject_cast<GISRasterLayer *>(target.layer);
        if (!raster)
            return;
        setup.mode = ExportDialogSetup::Mode::Raster;
        const QString stem = QFileInfo(raster->filePath()).completeBaseName();
        setup.items << ExportItem{0, raster->name(), stem, true};
        setup.title = tr("Export %1").arg(raster->name());
        setup.sourceName = tr("Raster: %1").arg(raster->name());
        setup.defaultBaseName =
            stem.isEmpty() ? QStringLiteral("raster") : stem + QStringLiteral("_export");
        setup.protectedPaths << raster->filePath();
        crsOf(raster);
        break;
    }
    case K::Results2D:
    case K::None:
        return;
    }

    // The dialog runs an event loop; a layer it was opened on may be removed
    // meanwhile, so everything it read is re-checked before use.
    const QPointer<SWMMVisProjectWindow> pwGuard(pw);
    const QPointer<OpenSWMMVisLayer> sourceGuard(target.layer);
    const QPointer<SWMMModelLayer> modelGuard(model);
    const QPointer<SWMMResultsLayer> runGuard(run);
    openswmmvis::ui::ExportLayerDialog dlg(setup, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    if (!pwGuard || !sourceGuard || (model && !modelGuard) ||
        (run && dlg.includeResults() && !runGuard)) {
        onLogMessage(tr("%1: the layer was removed while the dialog was open; nothing "
                        "was exported.")
                         .arg(setup.title),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }

    oio::ExportOptions opts;
    opts.driver = dlg.driver();
    opts.destination = dlg.destination();
    opts.sourceSrsWkt = setup.sourceSrsWkt;
    opts.targetSrsWkt = dlg.targetSrsWkt();

    // Snapshot on this thread; the engine and the layers stay here.
    std::function<bool(const oio::ExportProgress &, oio::ExportReport *)> job;
    switch (target.kind) {
    case K::SwmmObjects: {
        const QVector<oio::ExportTable> tables = oio::swmmObjectTables(
            model, dlg.checkedItems(), dlg.includeResults() ? run : nullptr, dlg.selectedOnly());
        job = [tables, opts](const oio::ExportProgress &p, oio::ExportReport *r) {
            return oio::exportVectorTables(tables, opts, p, r);
        };
        break;
    }
    case K::VectorLayer: {
        oio::VectorLayerSource src;
        src.path = vector->filePath();
        src.layerName = vector->ogrLayerName();
        src.outputName = setup.items.first().stem;
        if (dlg.selectedOnly()) {
            const QSet<long long> ids = vector->selectedFeatureIds();
            for (long long id : ids)
                src.fids << qint64(id);
            std::sort(src.fids.begin(), src.fids.end());
        }
        job = [src, opts](const oio::ExportProgress &p, oio::ExportReport *r) {
            return oio::exportVectorLayer(src, opts, p, r);
        };
        break;
    }
    case K::Mesh: {
        unsigned parts = 0;
        for (const int bit : dlg.checkedItems())
            parts |= unsigned(bit);
        const QVector<oio::ExportTable> tables = oio::meshTables(
            mesh->mesh(), mesh->edgeBCs(), parts,
            UnitSystem::instance() ? UnitSystem::instance()->lengthLabel() : QString());
        job = [tables, opts](const oio::ExportProgress &p, oio::ExportReport *r) {
            return oio::exportVectorTables(tables, opts, p, r);
        };
        break;
    }
    case K::Raster: {
        const QString srcPath = raster->filePath();
        const QString dest = dlg.destination();
        const QString targetWkt = dlg.targetSrsWkt();
        job = [srcPath, dest, targetWkt](const oio::ExportProgress &p, oio::ExportReport *r) {
            return oio::exportRaster(srcPath, dest, targetWkt, p, r);
        };
        break;
    }
    default:
        return;
    }

    const oio::ExportReport report = runExportJob(setup.title, job); // snapshot only
    for (const QString &w : report.warnings)
        onLogMessage(tr("%1: %2").arg(setup.title, w), OpenSWMMVisLogMessage::Warning);
    if (report.error == QLatin1String("Cancelled")) {
        onLogMessage(tr("%1: canceled; no files were kept.").arg(setup.title),
                     OpenSWMMVisLogMessage::Information);
        return;
    }
    if (!report.error.isEmpty()) {
        QMessageBox::warning(this, tr("Export Failed"),
                             tr("The export did not complete.\n\n%1").arg(report.error));
        return;
    }
    onLogMessage(tr("%1: wrote %n file(s): %2", "", int(report.files.size()))
                     .arg(setup.title, report.files.join(QStringLiteral(", "))),
                 OpenSWMMVisLogMessage::Information);
    if (statusBar())
        statusBar()->showMessage(tr("Exported to %1").arg(opts.destination), 6000);

    // "Add the exported layers to the map" (off by default).
    if (dlg.addToMap() && target.kind != K::Raster && pwGuard) {
        QPointer<MapCanvas> canvas(pw->canvas());
        for (const auto &out : report.layers) {
            auto *vl = new GISVectorLayer(QString());
            connect(
                vl, &GISVectorLayer::openFinished, this,
                [vl, canvas](bool ok) {
                    if (ok && canvas)
                        canvas->addLayer(vl, true);
                    else
                        delete vl;
                },
                static_cast<Qt::ConnectionType>(Qt::SingleShotConnection));
            vl->openAsync(out.first, out.second);
        }
    }
}

void SWMMVis::onCopyActiveView()
{
    // Focus-aware: Ctrl+C over the Attribute Table copies the selected rows as
    // TSV; anywhere else it copies the map view as an image. The table cannot
    // register its own Ctrl+C — a second registration alongside this
    // window-context action makes Qt's shortcut map alternate between the two
    // handlers (ambiguous activation).
    QWidget *copyFocus = m_copyFocusWidget && m_copyFocusWidget->isVisible()
                             ? m_copyFocusWidget.data()
                             : QApplication::focusWidget();
    for (QWidget *w = copyFocus; w; w = w->parentWidget()) {
        if (auto *panel = qobject_cast<AttributeTablePanel *>(w)) {
            panel->copySelectionToClipboard();
            return;
        }
    }

    // Message-log rows follow the same focus-aware route (the log view's
    // Copy action deliberately has no shortcut of its own — see its
    // creation in initializeMessageLogDockWidget).
    if (auto *logCopy = findChild<QAction *>(QStringLiteral("actionCopyLogRows"))) {
        auto *logView = qobject_cast<QWidget *>(logCopy->parent());
        for (QWidget *w = copyFocus; logView && w; w = w->parentWidget()) {
            if (w == logView) {
                logCopy->trigger();
                return;
            }
        }
    }

    auto *pw = activeProjectWindow();
    if (!pw || !pw->canvas()) {
        onLogMessage(tr("Copy: no active map view."), OpenSWMMVisLogMessage::Warning);
        return;
    }
    QString error;
    const QPixmap image = pw->canvas()->captureMap(&error);
    if (image.isNull()) {
        onLogMessage(error, OpenSWMMVisLogMessage::Warning);
        return;
    }
    QGuiApplication::clipboard()->setPixmap(image);
    onLogMessage(tr("Copied map view to clipboard."));
}

void SWMMVis::onPrintActiveView()
{
    auto *pw = activeProjectWindow();
    if (!pw || !pw->canvas()) {
        onLogMessage(tr("Print: no active map view."), OpenSWMMVisLogMessage::Warning);
        return;
    }
    QPrinter printer(QPrinter::HighResolution);
    QPrintDialog dlg(&printer, this);
    if (dlg.exec() != QDialog::Accepted)
        return;

    QString error;
    const QPixmap pm = pw->canvas()->captureMap(&error);
    if (pm.isNull()) {
        QMessageBox::warning(this, tr("Print"), error);
        return;
    }
    QPainter painter(&printer);
    const QRect vp = painter.viewport();
    const QPixmap scaled = pm.scaled(vp.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    painter.drawPixmap(vp.topLeft(), scaled);
    onLogMessage(tr("Printed map view."));
}

void SWMMVis::onSelectByLocation()
{
    auto *pw = activeProjectWindow();
    if (!pw || !pw->canvas() || !pw->selectionManager()) {
        onLogMessage(tr("Select by Location: open a project first."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }
    // One dialog per session; it follows whichever project it was opened for.
    if (mSelectByLocationDialog && mSelectByLocationDialog->parentWidget() == pw) {
        mSelectByLocationDialog->show();
        mSelectByLocationDialog->raise();
        mSelectByLocationDialog->activateWindow();
        return;
    }
    if (mSelectByLocationDialog)
        mSelectByLocationDialog->close();
    mSelectByLocationDialog = new openswmmvis::ui::SelectByLocationDialog(
        pw->canvas(), pw->selectionManager(), pw->modelLayer(), pw);
    mSelectByLocationDialog->setWindowFlag(Qt::Tool);
    mSelectByLocationDialog->show();
}

void SWMMVis::onInvertSelection()
{
    auto *pw = activeProjectWindow();
    if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine() || !pw->selectionManager()) {
        onLogMessage(tr("Invert Selection: open a project first."), OpenSWMMVisLogMessage::Warning);
        return;
    }

    const QSet<SWMMObjectRef> inv =
        SelectionOps::invert(pw->modelLayer(), pw->selectionManager()->selection());

    pw->selectionManager()->select(inv, SelectionManager::Replace);
    onLogMessage(tr("Inverted selection (%1 object(s) now selected).").arg(inv.size()));
}

// ── Network analysis (Phase 3) ──────────────────────────────────────────────

// Select Upstream / Downstream trace the connected subnetwork from whatever is
// selected — including subcatchments, which drain into it. The math lives in
// `SelectionOps` (headless-testable); these slots only apply + report.
void SWMMVis::onStreamSelect(bool upstream)
{
    const QString label = upstream ? tr("Select Upstream") : tr("Select Downstream");

    auto *pw = activeProjectWindow();
    if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine() || !pw->selectionManager()) {
        onLogMessage(tr("%1: open a project first.").arg(label), OpenSWMMVisLogMessage::Warning);
        return;
    }

    const SelectionOps::TraceResult tr_ =
        SelectionOps::trace(pw->modelLayer(), pw->selectionManager()->selection(), upstream);
    if (tr_.noSeeds) {
        onLogMessage(tr("%1: select a node, link or subcatchment first.").arg(label),
                     OpenSWMMVisLogMessage::Information);
        return;
    }

    pw->selectionManager()->select(tr_.refs, SelectionManager::Replace);
    onLogMessage(
        upstream ? tr("Selected upstream subnetwork: %1 node(s), %2 link(s), %3 subcatchment(s).")
                       .arg(tr_.nodeCount)
                       .arg(tr_.linkCount)
                       .arg(tr_.subcatchCount)
                 : tr("Selected downstream subnetwork: %1 node(s), %2 link(s), %3 subcatchment(s).")
                       .arg(tr_.nodeCount)
                       .arg(tr_.linkCount)
                       .arg(tr_.subcatchCount));
}

void SWMMVis::onSelectUpstream()
{
    onStreamSelect(/*upstream=*/true);
}
void SWMMVis::onSelectDownstream()
{
    onStreamSelect(/*upstream=*/false);
}

void SWMMVis::onFlowBalance(bool upstream)
{
    if (auto *pw = activeProjectWindow()) {
        auto *output = mLayerTreePanel
                           ? qobject_cast<SWMMResultsLayer *>(mLayerTreePanel->selectedLayer())
                           : nullptr;
        openswmmvis::trace::TraceAnalysisDialog::showFor(pw, upstream, false, {}, output);
    }
}

void SWMMVis::onTravelTime(bool upstream)
{
    if (auto *pw = activeProjectWindow()) {
        auto *output = mLayerTreePanel
                           ? qobject_cast<SWMMResultsLayer *>(mLayerTreePanel->selectedLayer())
                           : nullptr;
        openswmmvis::trace::TraceAnalysisDialog::showFor(pw, upstream, true, {}, output);
    }
}

void SWMMVis::onParticleTracer()
{
    auto *pw = activeProjectWindow();
    if (!pw)
        return;
    if (!mRunningSimProgress.isEmpty()) {
        onLogMessage(tr("Wait for the running simulation to finish before releasing particles "
                        "into its results."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }
    auto *panel = mParticleTraceDock->panelFor(pw);
    mParticleTraceDock->setProject(pw);
    if (auto *selected = mLayerTreePanel
                             ? qobject_cast<SWMM2DResultsLayer *>(mLayerTreePanel->selectedLayer())
                             : nullptr)
        panel->setResults(selected);
    focusDockPanel(mParticleTraceDock);
}

void SWMMVis::watchParticleTracePanel(openswmmvis::particles::ParticleTracePanel *panel)
{
    using openswmmvis::particles::ParticleTraceController;
    // The project's runs report through the same status-bar progress entry and message log as
    // extension operations.
    auto *controller = panel->controller();
    const QUuid progressId = QUuid::createUuid();
    connect(controller, &ParticleTraceController::started, this,
            [this, progressId](const QString &title) {
                mExtensionProgress.insert(progressId, {title, 0., tr("Starting")});
                applyProgressBarState();
            });
    connect(controller, &ParticleTraceController::progress, this,
            [this, progressId](double fraction, const QString &stage) {
                const auto it = mExtensionProgress.find(progressId);
                if (it == mExtensionProgress.end())
                    return;
                it->fraction = fraction;
                it->stage = stage;
                applyProgressBarState();
            });
    connect(controller, &ParticleTraceController::finished, this, [this, progressId] {
        mExtensionProgress.remove(progressId);
        applyProgressBarState();
    });
    connect(controller, &ParticleTraceController::message, this, &SWMMVis::onLogMessage);
}

void SWMMVis::watchTraceController(SWMMVisProjectWindow *window)
{
    using openswmmvis::trace::TraceController;
    // Flow balance and travel time run off the GUI thread and report like the particle tracer:
    // one status-bar progress entry, the Cancel analysis button and message log rows.
    auto *controller = TraceController::forProject(window);
    const QUuid progressId = QUuid::createUuid();
    const QString title = tr("Flow balance / travel time");
    struct Job {
        int results = 0;
        bool failed = false;
    };
    const auto job = std::make_shared<Job>();
    const auto stop = [this, progressId] {
        mExtensionProgress.remove(progressId);
        mRunningTraceAnalyses.remove(progressId);
        mCancelAnalysisButton->setVisible(!mRunningTraceAnalyses.isEmpty());
        applyProgressBarState();
    };
    connect(controller, &TraceController::busyChanged, this,
            [this, controller, progressId, title, job, stop](bool busy) {
                if (!busy) {
                    stop();
                    return;
                }
                *job = {};
                mExtensionProgress.insert(progressId, {title, -1., tr("Starting")});
                mRunningTraceAnalyses.insert(progressId, controller);
                mCancelAnalysisButton->setEnabled(true);
                mCancelAnalysisButton->setVisible(true);
                applyProgressBarState();
                onLogMessage(tr("%1 analysis started.").arg(title),
                             OpenSWMMVisLogMessage::Information);
            });
    connect(controller, &TraceController::progress, this,
            [this, progressId](int percent, const QString &stage) {
                const auto it = mExtensionProgress.find(progressId);
                if (it == mExtensionProgress.end())
                    return;
                it->fraction = percent / 100.;
                if (it->stage != tr("Cancelling"))
                    it->stage = stage;
                applyProgressBarState();
            });
    connect(controller, &TraceController::resultReady, this, [job] { ++job->results; });
    connect(controller, &TraceController::failed, this, [this, title, job](const QString &message) {
        job->failed = true;
        onLogMessage(tr("%1 analysis failed: %2").arg(title, message),
                     OpenSWMMVisLogMessage::Error);
    });
    connect(controller, &TraceController::finished, this,
            [this, title, job](const QString &, bool cancelled) {
                if (cancelled)
                    onLogMessage(tr("%1 analysis cancelled.").arg(title),
                                 OpenSWMMVisLogMessage::Information);
                else if (!job->failed)
                    onLogMessage(
                        tr("%1 analysis finished: %n estimate(s) ready.", nullptr, job->results)
                            .arg(title),
                        OpenSWMMVisLogMessage::Information);
            });
    // A project closed mid-run takes its controller with it before the run reports back.
    connect(window, &SWMMVisProjectWindow::aboutToClose, this, stop);
}

void SWMMVis::onUserFlags()
{
    auto *pw = activeProjectWindow();
    if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine()) {
        onLogMessage(tr("Open a SWMM project first to edit user flags."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }

    UserFlagsDialog dlg(pw->modelLayer()->ensureUserFlagsModel(), this);
    dlg.exec();
    // Apply may have written even if the dialog was later canceled.
    if (dlg.wroteAnyChanges())
        pw->setHasChanges(true);
}

namespace
{

// True when the engine will actually activate the 2D solver for this .inp:
// either an inline mesh ([2D_VERTICES] + [2D_TRIANGLES]) is embedded, or a
// [2D_MESH_FILE] reference resolves to an existing file. Mirrors the engine's
// activation rule (mesh presence, not a module flag).
/**
 * @brief Heuristically inspect authored model text for inline mesh section names or an existing
 * referenced mesh path, for the GUI 2D warning/default-output branch.
 * @param[in] inpPath Borrowed INP path read synchronously as UTF-8; relative external FILE token
 * resolves against its directory.
 * @return False for unreadable file/missing eligible reference, true if text contains both
 * case-insensitive [2D_VERTICES] and [2D_TRIANGLES] substrings anywhere, or first meaningful FILE
 * line after first [2D_MESH_FILE] names an existing path.
 * @note Whole-file substring tests can match comments and do not require nonempty/valid inline
 * records. External scan skips blank/full-semicolon comments, stops at next section or first
 * noncomment record, joins simplified tokens; does not strip quotes/inline comments or check
 * referenced file is regular/readable/parseable. Does not activate solver, mutate engine, read
 * module flag or recursively validate mesh.
 */
bool twoDMeshResolves(const QString &inpPath)
{
    QFile f(inpPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    const QString text = QString::fromUtf8(f.readAll());

    const bool hasInline =
        text.indexOf(QStringLiteral("[2D_VERTICES]"), 0, Qt::CaseInsensitive) >= 0 &&
        text.indexOf(QStringLiteral("[2D_TRIANGLES]"), 0, Qt::CaseInsensitive) >= 0;
    if (hasInline)
        return true;

    const int sectIdx = text.indexOf(QStringLiteral("[2D_MESH_FILE]"), 0, Qt::CaseInsensitive);
    if (sectIdx < 0)
        return false;

    // Pull the FILE token and resolve it relative to the .inp directory.
    int p = text.indexOf(QChar('\n'), sectIdx);
    while (p > 0 && p < text.size()) {
        const int nl = text.indexOf(QChar('\n'), p + 1);
        const QString line = text.mid(p + 1, (nl < 0 ? text.size() : nl) - p - 1).trimmed();
        if (!line.isEmpty() && !line.startsWith(QStringLiteral(";")) &&
            !line.startsWith(QChar('['))) {
            const auto parts = line.simplified().split(QChar(' '), Qt::SkipEmptyParts);
            if (parts.size() >= 2 &&
                parts.first().compare(QStringLiteral("FILE"), Qt::CaseInsensitive) == 0) {
                const QString ref = parts.mid(1).join(QChar(' '));
                QFileInfo refFi(ref);
                if (refFi.isRelative())
                    refFi = QFileInfo(QFileInfo(inpPath).absoluteDir().absoluteFilePath(ref));
                return refFi.exists();
            }
            break;
        }
        if (line.startsWith(QChar('[')))
            break;
        if (nl < 0)
            break;
        p = nl;
    }
    return false;
}

} // namespace

bool SWMMVis::runAttemptCurrent(int rowId, const QUuid &operationId) const
{
    return !operationId.isNull() && mLatestRunAttempts.value(rowId) == operationId &&
           mSimStatusModel && mSimStatusModel->jobRecord(rowId);
}

void SWMMVis::releaseRunAttempt(const QUuid &operationId)
{
    const auto found = mRunAttemptOwners.find(operationId);
    if (found == mRunAttemptOwners.end())
        return;
    const QPointer<SWMMVisProjectWindow> owner = found.value();
    mRunAttemptOwners.erase(found);
    if (owner)
        owner->setProperty("extensionRunCount", qMax(0, owner->property("extensionRunCount").toInt() - 1));
}

bool SWMMVis::requestRunCancellation(const QUuid &operationId, QString *error)
{
    using namespace OpenSWMM::Sdk;
    if (error)
        error->clear();
    auto *registry = openswmmvis::ExtensionStateRegistry::instance();
    const auto state = registry ? registry->operation(operationId) : ProcessState{};
    if (!registry || state.operationId.isNull() || state.kind != ProcessKind::Run ||
        state.windowId != openswmmvis::ensureActivityWindowId(this) || state.isTerminal() ||
        !mRunAttemptOwners.contains(operationId)) {
        if (error)
            *error = tr("The run attempt is no longer available for cancellation.");
        return false;
    }
    if (!registry->requestOperationCancel(operationId))
        return false;
    // A preparation has no runner yet. Its next explicit boundary observes the
    // request and settles it without dispatching a worker.
    for (auto *runner : std::as_const(mActiveRunners))
        if (runner && runner->property("extensionRunAttemptId").toUuid() == operationId) {
            runner->cancel();
            break;
        }
    return true;
}

QUuid SWMMVis::startRunAttemptForSession(const QUuid &sessionId, quint64 loadGeneration,
                                         QString *error)
{
    OpenSWMM::Sdk::RunRequest request;
    request.sessionId = sessionId;
    request.loadGeneration = loadGeneration;
    request.interactive = true;
    return startModelRun(request, error);
}

namespace
{
/** @return Why a run of the window's model would not step in this process (a version 5.x
 * engine or a component run), or empty when it would. */
QString outOfProcessRunReason(SWMMVisProjectWindow *window)
{
    if (window->engineVersion().startsWith(QLatin1String("5.")))
        return SWMMVis::tr("the SWMM %1 engine runs in a separate process")
            .arg(window->engineVersion());
    if (openswmmvis::simulation::ComponentEngineRegistry::forProject(window)->mode() !=
        QStringLiteral("native"))
        return SWMMVis::tr("component runs use a separate process");
    return {};
}
}

bool SWMMVis::registerRunParticipant(const QString &pluginId, const QUuid &sessionId,
                                     OpenSWMM::Sdk::IRunParticipant *participant, QObject *context,
                                     double minSimInterval, QString *error)
{
    const auto refuse = [error](const QString &reason) {
        if (error)
            *error = reason;
        return false;
    };
    if (error)
        error->clear();
    if (!participant || !context)
        return refuse(tr("A run participant and its context object are required."));
    if (context->thread() != thread())
        return refuse(tr("The run participant's context object must live on the GUI thread."));
    if (!std::isfinite(minSimInterval) || minSimInterval < 0.)
        return refuse(tr("The interval must be zero or a positive number of simulated seconds."));
    auto *registry = openswmmvis::ExtensionStateRegistry::instance();
    auto *window = registry
                       ? qobject_cast<SWMMVisProjectWindow *>(registry->ownerForSession(sessionId))
                       : nullptr;
    if (!window || window->isClosing() || !isAncestorOf(window))
        return refuse(tr("The model session is not open."));
    if (const auto reason = outOfProcessRunReason(window); !reason.isEmpty())
        return refuse(tr("Run participants need a run in this process; %1.").arg(reason));
    auto &registered = mRunParticipants[sessionId];
    for (const auto &slot : std::as_const(registered))
        if (slot->participant == participant)
            return refuse(tr("The participant is already registered for this session."));
    auto slot = std::make_shared<openswmmvis::simulation::RunParticipantSlot>();
    slot->pluginId = pluginId;
    slot->participant = participant;
    slot->minSimInterval = minSimInterval;
    // The registration ends with its context or its session (the window owns the session).
    slot->endings = {connect(context, &QObject::destroyed, this,
                             [this, sessionId, participant] {
                                 unregisterRunParticipant(sessionId, participant);
                             }),
                     connect(window, &QObject::destroyed, this, [this, sessionId, participant] {
                         unregisterRunParticipant(sessionId, participant);
                     })};
    registered.append(slot);
    return true;
}

void SWMMVis::unregisterRunParticipant(const QUuid &sessionId,
                                       OpenSWMM::Sdk::IRunParticipant *participant)
{
    const auto found = mRunParticipants.find(sessionId);
    if (found == mRunParticipants.end())
        return;
    auto &registered = found.value();
    for (qsizetype i = 0; i < registered.size(); ++i) {
        if (registered[i]->participant != participant)
            continue;
        const auto slot = registered.takeAt(i);
        for (const auto &ending : std::as_const(slot->endings))
            disconnect(ending);
        // Waits for a call in progress on a run thread; no call follows.
        std::lock_guard<std::mutex> lock(slot->mutex);
        slot->active = false;
        break;
    }
    if (registered.isEmpty())
        mRunParticipants.erase(found);
}

QUuid SWMMVis::startModelRun(const OpenSWMM::Sdk::RunRequest &request, QString *error)
{
    const QUuid &sessionId = request.sessionId;
    const quint64 loadGeneration = request.loadGeneration;
    if (error)
        error->clear();
    auto *registry = openswmmvis::ExtensionStateRegistry::instance();
    auto *window = registry
                       ? qobject_cast<SWMMVisProjectWindow *>(registry->ownerForSession(sessionId))
                       : nullptr;
    const auto state = registry ? registry->session(sessionId) : OpenSWMM::Sdk::ModelSessionState{};
    if (mRunControllerShuttingDown || !window || !isAncestorOf(window) || window->isClosing() ||
        state.status != OpenSWMM::Sdk::SessionStatus::Ready ||
        state.loadGeneration != loadGeneration || window->isUntitled() ||
        !window->property("extensionWriteLease").toString().isEmpty() ||
        window->property("extensionReadLeases").toInt() ||
        window->property("extensionRunCount").toInt()) {
        if (error)
            *error = tr("The saved model generation is unavailable or locked by another operation.");
        return {};
    }
    const auto before = mLastAcceptedRunAttempts.value(sessionId);
    const QPointer<SWMMVis> guard(this);
    const QPointer<SWMMVisProjectWindow> intended(window);
    ui->mdiAreaCentral->setActiveSubWindow(window);
    if (!guard || !intended || intended->isClosing() || activeProjectWindow() != intended ||
        registry->session(sessionId).loadGeneration != loadGeneration ||
        registry->session(sessionId).status != OpenSWMM::Sdk::SessionStatus::Ready) {
        if (error)
            *error = tr("The intended model changed or lost focus before the run could start.");
        return {};
    }
    QString refusal;
    runSimulationForGeneration(sessionId, loadGeneration, &request, &refusal);
    if (!guard)
        return {};
    const auto accepted = mLastAcceptedRunAttempts.value(sessionId);
    if (accepted.isNull() || accepted == before) {
        if (error)
            *error =
                !refusal.isEmpty()
                    ? refusal
                    : tr("The run was not accepted; review Simulation Status and application messages.");
        return {};
    }
    return accepted;
}

void SWMMVis::onRunSimulation()
{
    runSimulationForGeneration({}, 0);
}

void SWMMVis::runSimulationForGeneration(const QUuid &requestedSessionId,
                                         quint64 requestedGeneration,
                                         const OpenSWMM::Sdk::RunRequest *options, QString *refusal)
{
    if (mRunControllerShuttingDown)
        return;
    const QPointer<SWMMVis> nativeController(this);
    // A refusal before acceptance is logged; an IModelRuns request also gets its text.
    const auto refuse = [this, refusal](const QString &text,
                                        OpenSWMMVisLogMessage::LogMessageType type =
                                            OpenSWMMVisLogMessage::Warning) {
        onLogMessage(text, type);
        if (refusal)
            *refusal = text;
    };
    // IModelRuns options; null is the native Run: live model, configured outputs, prompts.
    const bool interactive = !options || options->interactive;
    const bool overwriteOutputs = options && options->overwriteOutputs;
    const bool attachResults = !options || options->attachResults;
    const bool liveInput = !options || options->inputPath.isEmpty();
    const QString outputDirectory = options && !options->outputDirectory.isEmpty()
                                        ? QDir(options->outputDirectory).absolutePath()
                                        : QString();
    auto *pw = activeProjectWindow();
    if (pw && (!pw->property("extensionWriteLease").toString().isEmpty() ||
               pw->property("extensionReadLeases").toInt() > 0)) {
        onLogMessage(tr("The model is locked by extension %1. Finish the extension operation before running.")
            .arg(pw->property("extensionWriteLease").toString()), OpenSWMMVisLogMessage::Warning);
        return;
    }
    if (!pw || !pw->modelLayer() || !pw->modelLayer()->engine()) {
        onLogMessage(tr("Open a SWMM project first to run a simulation."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }

    QString inpPath = pw->modelLayer()->modelFilePath();
    if (inpPath.isEmpty()) {
        onLogMessage(tr("Save the project before running — Run uses the saved model file."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }
    // The live model's file. The run input differs from it only for another input, which runs
    // as it is on disk: the live model is neither saved nor edited for it.
    QString modelPath = inpPath;
    if (!liveInput) {
        inpPath = QFileInfo(options->inputPath).absoluteFilePath();
        if (!QFileInfo(inpPath).isFile()) {
            refuse(tr("The run input %1 does not exist.").arg(inpPath));
            return;
        }
        // 5.x engines run a SWMM 5 profile written from the live model.
        if (pw->engineVersion().startsWith(QLatin1String("5."))) {
            refuse(tr("Engine %1 runs a SWMM 5 profile of the live model only; run %2 with an "
                      "OpenSWMM 6 engine.")
                       .arg(pw->engineVersion(), QFileInfo(inpPath).fileName()));
            return;
        }
    }

    if (auto *checkpoints = mCheckpointModels.value(pw); checkpoints && checkpoints->runBusy()) {
        refuse(
            tr("This project has an active checkpoint run. Open Checkpoints to save or stop it."));
        return;
    }
    int owned = 0;
    if (pw->engineVersion() == "6.0.0" &&
        swmm_surface_owner_get(pw->modelLayer()->engine(), nullptr, 0, &owned) == SWMM_OK &&
        owned > 0) {
        // Checkpoints runs the live model and asks to confirm its 2D surface ownership.
        if (!interactive || !liveInput) {
            refuse(tr("This model assigns 2D surface ownership, so it runs only from the "
                      "Checkpoints dialog, on its own input and with its prompts."));
            return;
        }
        showCheckpoints();
        return;
    }

    const auto alreadyRunning = [&]() {
        const auto key = pw->extensionSessionId().toString(QUuid::WithoutBraces) + '/' + pw->engineVersion();
        if (mPreparingRunAttempts.contains(key)) {
            refuse(tr("This project is already preparing a run with the selected engine."));
            return true;
        }
        const int existing = mSimStatusModel->existingJobForModel(pw, pw->engineVersion());
        if (!mActiveRunners.contains(existing))
            return false;
        refuse(tr(
            "This project is already running with the selected engine. Stop it or wait for completion before starting it again."));
        return true;
    };
    if (alreadyRunning())
        return;

    // Editors with unapplied changes: the run uses the applied model, so ask.
    // Extension-requested runs (a session id) run the applied state as is.
    if (requestedSessionId.isNull()) {
        const QPointer<SWMMVisProjectWindow> guard(pw);
        if (!openswmmvis::ui::resolveUnappliedChanges(pw->modelLayer(),
                                                      openswmmvis::ui::UnappliedAction::Run, this) ||
            !guard || !pw->modelLayer() || !pw->modelLayer()->engine())
            return;
    }

    QPointer<SWMMVisProjectWindow> owner(pw);
    QPointer<SWMMModelLayer> model(pw->modelLayer());
    const QPointer<openswmmvis::ExtensionStateRegistry> nativeRegistry(
        openswmmvis::ExtensionStateRegistry::instance());
    const auto initialSession = nativeRegistry ? nativeRegistry->session(pw->extensionSessionId())
                                               : OpenSWMM::Sdk::ModelSessionState{};
    if (!nativeRegistry || initialSession.status != OpenSWMM::Sdk::SessionStatus::Ready ||
        (!requestedSessionId.isNull() &&
         (initialSession.sessionId != requestedSessionId ||
          initialSession.loadGeneration != requestedGeneration)))
        return;
    const SWMM_Engine editingEngine = model->engine();
    quint64 revision = model->editRevision();
    const auto contextCurrent = [&]() {
        const auto currentSession = nativeRegistry
                                        ? nativeRegistry->session(initialSession.sessionId)
                                        : OpenSWMM::Sdk::ModelSessionState{};
        const bool current = nativeController && !nativeController->mRunControllerShuttingDown &&
                             owner && !owner->isClosing() && model &&
                             owner->modelLayer() == model && model->engine() == editingEngine &&
                             model->modelFilePath() == modelPath &&
                             model->editRevision() == revision &&
                             currentSession.status == OpenSWMM::Sdk::SessionStatus::Ready &&
                             currentSession.sessionId == initialSession.sessionId &&
                             currentSession.loadGeneration == initialSession.loadGeneration;
        if (!current && nativeController)
            refuse(tr(
                "Run canceled because the project changed or closed during preparation. Start the run again from the current project."));
        return current;
    };

    // Auto-save dirty edits so the engine sees the latest state.
    if (liveInput && pw->hasChanges()) {
        QString err;
        if (!pw->save(&err)) {
            if (!interactive) {
                refuse(tr("Could not save the project before running:\n%1").arg(err),
                       OpenSWMMVisLogMessage::Error);
                return;
            }
            QMessageBox::critical(this, tr("Run failed"),
                                  tr("Could not save the project before running:\n%1").arg(err));
            return;
        }
        if (!nativeController || !owner || !model || owner->isClosing() || model->engine() != editingEngine)
            return;
        inpPath = model->modelFilePath();
        modelPath = inpPath;
        revision = model->editRevision();
        onLogMessage(tr("Auto-saved before running."));
        if (!contextCurrent())
            return;
    }

    auto *componentRegistry = openswmmvis::simulation::ComponentEngineRegistry::forProject(pw);
    if (!componentRegistry->error().isEmpty()) {
        refuse(componentRegistry->error(), OpenSWMMVisLogMessage::Error);
        return;
    }
    const bool componentRun = componentRegistry->mode() != QStringLiteral("native");
    openswmmvis::simulation::ComponentRunRequest componentRequest;
    if (componentRun) {
        if (!pw->engineVersion().startsWith(QStringLiteral("6."))) {
            refuse(tr("Component execution requires OpenSWMM 6."), OpenSWMMVisLogMessage::Error);
            return;
        }
        if (!liveInput || !outputDirectory.isEmpty()) {
            refuse(tr("Component execution runs the model's own input and writes to its own run "
                      "folder; leave the run input and output folder empty."));
            return;
        }
        componentRequest.model = inpPath;
        componentRequest.settings = componentRegistry->settings();
        componentRequest.directory = QFileInfo(inpPath).absoluteDir().filePath(
            QFileInfo(inpPath).completeBaseName() + QStringLiteral(".component-runs/") +
            QUuid::createUuid().toString(QUuid::WithoutBraces));
        componentRequest.program = QSettings().value(QStringLiteral("SWMMVis/Components/ComposerProgram")).toString();
        componentRequest.components = openswmmvis::simulation::componentLibraryFolder(
            QSettings().value(QStringLiteral("SWMMVis/Components/LibraryDirectory")).toString());
        componentRequest.surface = componentRegistry->mode() != QStringLiteral("complete");
    }

    // The 2D pre-flight below and the OUTPUT_FILE default after it both need
    // the same three facts. Resolve each exactly once — on a large model every
    // one of these is a full re-read of the .inp from disk, and the file has
    // not changed since the auto-save above.
    const bool twoDEnabled =
        QSettings()
            .value(QStringLiteral("SWMMVis/Project/%1/Module2DEnabled").arg(inpPath), false)
            .toBool();
    const bool twoDMeshFound = twoDEnabled && twoDMeshResolves(inpPath);
    // Not gated on twoDEnabled: maybeLoad2DResults reads [2D_OPTIONS]
    // OUTPUT_FILE without consulting that per-project flag, so a .h5 can be
    // open as a results layer with the flag false. The stale-2D-results
    // collision guard below must still see it.
    QString h5Path = componentRun ? componentRequest.mesh() : SimulationRunner::parseTwoDOutputFile(inpPath);

    // Pre-flight: if the user enabled 2D Surface Routing for this model but no
    // mesh resolves (no inline [2D_*] sections and no valid [2D_MESH_FILE]),
    // the engine silently runs 1D-only. Warn and let the user decide rather
    // than producing 1D-only results without explanation.
    {
        if (!componentRun && twoDEnabled && !twoDMeshFound) {
            if (!interactive) {
                refuse(tr("2D Surface Routing is enabled for this model, but no 2D mesh was found: "
                          "there is no inline mesh in the .inp and no valid [2D_MESH_FILE] "
                          "reference. Generate a mesh (or set one active in Simulation Options → "
                          "Mesh), or turn 2D Surface Routing off for a 1D-only run."));
                return;
            }
            const auto reply = QMessageBox::warning(
                this, tr("2D mesh not found"),
                tr("2D Surface Routing is enabled for this model, but no 2D "
                   "mesh was found — there is no inline mesh in the .inp and no "
                   "valid [2D_MESH_FILE] reference.\n\nThe simulation will run "
                   "as 1D-only. Generate a mesh (or set one active in "
                   "Simulation Options → Mesh) to run the 2D solver.\n\n"
                   "Continue with a 1D-only run?"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (!contextCurrent())
                return;
            if (reply != QMessageBox::Yes) {
                onLogMessage(tr("Run canceled — 2D enabled but no mesh found."),
                             OpenSWMMVisLogMessage::Information);
                return;
            }
            onLogMessage(tr("2D enabled but no mesh found — running 1D-only."),
                         OpenSWMMVisLogMessage::Warning);
            if (!contextCurrent())
                return;
        }
    }

    // Every 2D run should leave scrubbable results on disk: when 2D is
    // enabled and a mesh resolves but [2D_OPTIONS] has no OUTPUT_FILE, the
    // engine writes no .h5 at all — the live view works but nothing can be
    // reopened after the session. Default the key to <stem>.2d.h5 (relative;
    // the engine resolves it against the .inp directory) and save so the run
    // engine, which opens the .inp from disk, sees it.
    {
        if (!componentRun && liveInput && twoDMeshFound && h5Path.isEmpty()) {
            const QString h5Default =
                QFileInfo(inpPath).completeBaseName() + QStringLiteral(".2d.h5");
            if (swmm_options_set_ext(pw->modelLayer()->engine(), "OUTPUT_FILE",
                                     h5Default.toUtf8().constData()) == SWMM_OK) {
                pw->setHasChanges(true);
                if (!contextCurrent())
                    return;
                QString err;
                if (pw->save(&err)) {
                    if (!nativeController || !owner || !model || owner->isClosing() || model->engine() != editingEngine)
                        return;
                    revision = model->editRevision();
                    // Mirror parseTwoDOutputFile's relative-to-.inp resolution
                    // rather than re-reading the file we just wrote.
                    h5Path = QFileInfo(inpPath).absoluteDir().absoluteFilePath(h5Default);
                    onLogMessage(tr("2D results file defaulted to %1 — set "
                                    "[2D_OPTIONS] OUTPUT_FILE to change it.")
                                     .arg(h5Default));
                    if (!contextCurrent())
                        return;
                } else {
                    refuse(
                        tr("Run canceled: the 2D output setting could not be saved (%1). The project remains unsaved; correct the save problem and retry.")
                            .arg(err));
                    return;
                }
            }
        }
    }

    // A native run of the project's own GeoPackage, once it has history, is kept in that
    // history (scenario management, G11): another input or an out-of-process run is not.
    const auto keptInHistory = [&](const QString &input) {
        const auto *history = pw->scenarioService();
        return history && history->isAvailable() &&
               !history->state().status.baseRevisionId.isEmpty() && !componentRun && liveInput &&
               outOfProcessRunReason(pw).isEmpty() &&
               QFileInfo(input).absoluteFilePath() ==
                   QFileInfo(history->projectPath()).absoluteFilePath();
    };
    // Such a run has its own 2D file with HDF5 results: it replaces no earlier one.
    const bool ownResultsFiles = pw->property("hdf5RunResults").toBool() && keptInHistory(inpPath);
    if (ownResultsFiles)
        h5Path.clear();

    // Slice QB.3 — honor the Simulation Options → Output tab override
    // (Slice AA-4 QSettings round-trip) when present, falling back to
    // the sibling `<inpStem>.{rpt,out}` default so unchanged projects
    // keep today's behavior. Strategy C per §Q.5 — GUI-only resolution,
    // no engine OPTIONS surface. Surface a log line naming the resolved
    // paths so the user can see which files the run will write.
    if (!outputDirectory.isEmpty() && !QDir().mkpath(outputDirectory)) {
        refuse(tr("Cannot create the output folder %1.").arg(outputDirectory));
        return;
    }
    const QString outputStem =
        outputDirectory.isEmpty()
            ? QString()
            : QDir(outputDirectory).filePath(QFileInfo(inpPath).completeBaseName());
    const QString rptPath = componentRun            ? componentRequest.report()
                            : !outputStem.isEmpty() ? outputStem + QStringLiteral(".rpt")
                                                    : openswmmvis::resolveRunOutputPathFromSettings(
                                                          inpPath, openswmmvis::RunOutputKind::Rpt);
    const QString outPath = componentRun            ? componentRequest.binary()
                            : !outputStem.isEmpty() ? outputStem + QStringLiteral(".out")
                                                    : openswmmvis::resolveRunOutputPathFromSettings(
                                                          inpPath, openswmmvis::RunOutputKind::Out);
    {
        const QFileInfo inpFi(inpPath);
        const QString siblingBase = inpFi.absoluteDir().filePath(inpFi.completeBaseName());
        const QString defaultRpt = siblingBase + QStringLiteral(".rpt");
        const QString defaultOut = siblingBase + QStringLiteral(".out");
        const bool overrodeRpt = (QDir::cleanPath(rptPath) != QDir::cleanPath(defaultRpt));
        const bool overrodeOut = (QDir::cleanPath(outPath) != QDir::cleanPath(defaultOut));
        if (!componentRun && (overrodeRpt || overrodeOut)) {
            onLogMessage(tr("Using output overrides — rpt: %1 / out: %2").arg(rptPath, outPath),
                         OpenSWMMVisLogMessage::Information);
            if (!contextCurrent())
                return;
        }
    }

    // h5Path (the 2D HDF5 OUTPUT_FILE from [2D_OPTIONS]) was resolved above and
    // is used below to detect, prompt on, and clear stale 2D results in
    // lockstep with the 1D .out — see CF.MVP-fix.2.

    // Validate every known output before closing result handles, deleting
    // HDF5 files or writing a legacy compatibility input. Recheck after any
    // nested overwrite prompt because another run may have started meanwhile.
    const QString engineVer = pw->engineVersion();
    const QString compatibilityInput =
        engineVer.startsWith(QLatin1String("5."))
            ? QFileInfo(rptPath).absoluteDir().filePath(QFileInfo(rptPath).completeBaseName() +
                                                        QStringLiteral(".swmm5.inp"))
            : QString();
    const auto pathsAvailable = [&]() {
        if (!contextCurrent() || alreadyRunning())
            return false;
        QStringList inputs, active;
        for (auto *checkpoints : std::as_const(mCheckpointModels)) {
            active.append(checkpoints->reservedPaths());
            for (int row = 0; row < checkpoints->rowCount(); ++row)
                for (const auto &file : checkpoints->files(row))
                    inputs.append(file.path);
        }
        active.append(RunPathLease::activePaths());
        for (QMdiSubWindow *window : ui->mdiAreaCentral->subWindowList()) {
            auto *project = qobject_cast<SWMMVisProjectWindow *>(window);
            if (!project || !project->modelLayer())
                continue;
            const QString path = project->modelLayer()->modelFilePath();
            if (!path.isEmpty())
                inputs << path << ProjectSerializer::sidecarPathFor(path);
            if (project->canvas())
                for (auto *layer : project->canvas()->layers())
                    if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer);
                        mesh && !mesh->sourcePath().isEmpty())
                        inputs << mesh->sourcePath();
        }
        for (auto *runner : std::as_const(mActiveRunners)) {
            active.append(runner->outputPaths());
            // A compatibility deck must not replace a running engine's input.
            inputs.append(runner->inpPath());
        }
        QString error;
        QStringList extra =
            compatibilityInput.isEmpty() ? QStringList() : QStringList{compatibilityInput};
        if (componentRun)
            extra.append(componentRequest.directory);
        if (SimulationRunner::validateRunPaths(inpPath, rptPath, outPath, inputs, active, &error,
                                               extra))
            return true;
        if (!interactive) {
            refuse(error);
            return false;
        }
        QMessageBox::warning(this, tr("Run file conflict"), error);
        return false;
    };
    if (!pathsAvailable())
        return;
    bool releasePreviousResults = false;
    // 2) Concluded run / pre-existing .out (or .h5) / already-loaded
    //    results layer — overwriting is OK but warn the user first.
    //    Inspect every project's canvas, not just this one's, since a
    //    foreign project may have loaded the same .out / .h5 as a
    //    comparison source.
    {
        const QString h5Canon = h5Path.isEmpty() ? QString() : QFileInfo(h5Path).absoluteFilePath();

        bool resultLayerOpen = false;
        bool result2DLayerOpen = false;
        for (QMdiSubWindow *sw : ui->mdiAreaCentral->subWindowList()) {
            auto *otherPw = qobject_cast<SWMMVisProjectWindow *>(sw);
            if (!otherPw || !otherPw->canvas())
                continue;
            for (OpenSWMMVisLayer *l : otherPw->canvas()->layers()) {
                if (auto *rl = qobject_cast<SWMMResultsLayer *>(l)) {
                    if (SimulationRunner::sameFilePath(rl->resultsFilePath(), outPath)) {
                        resultLayerOpen = true;
                    }
                }
                if (!h5Canon.isEmpty()) {
                    if (auto *r2d = qobject_cast<SWMM2DResultsLayer *>(l)) {
                        if (auto *h5Src = dynamic_cast<HDF5Mesh2DSource *>(r2d->source());
                            h5Src && SimulationRunner::sameFilePath(h5Src->path(), h5Path)) {
                            result2DLayerOpen = true;
                        }
                    }
                }
            }
        }
        const bool outOnDisk = QFileInfo(outPath).exists() && QFileInfo(outPath).size() > 0;
        const bool h5OnDisk =
            !h5Canon.isEmpty() && QFileInfo(h5Canon).exists() && QFileInfo(h5Canon).size() > 0;

        if (resultLayerOpen || outOnDisk || result2DLayerOpen || h5OnDisk) {
            // Build a "which streams will be overwritten" sentence for the
            // dialog. Both / either / neither — only mention streams that
            // actually exist so the prompt stays accurate.
            QStringList existing;
            if (outOnDisk || resultLayerOpen)
                existing << tr("1D results (.out)");
            if (h5OnDisk || result2DLayerOpen)
                existing << tr("2D inundation results (.h5)");
            const QString streams = existing.join(tr(" and "));

            QStringList paths;
            if (outOnDisk || resultLayerOpen)
                paths << outPath;
            if (h5OnDisk || result2DLayerOpen)
                paths << h5Path;
            const QString pathBlock = paths.join(QStringLiteral("\n"));

            const QString loadedNote = (resultLayerOpen || result2DLayerOpen)
                                           ? tr("They are currently loaded as a layer and will be "
                                                "reloaded after the run.\n\n")
                                           : QString();
            if (!interactive && !overwriteOutputs) {
                refuse(tr("%1 already exist:\n%2\n\nA run without prompts does not overwrite "
                          "results. Choose another output folder%3.")
                           .arg(streams, pathBlock,
                                h5OnDisk || result2DLayerOpen
                                    ? tr("; the 2D results file is named by the input's "
                                         "[2D_OPTIONS] OUTPUT_FILE")
                                    : QString()));
                return;
            }

            // RunRequest::overwriteOutputs is the user's yes, given in advance.
            const auto reply =
                overwriteOutputs
                    ? QMessageBox::Yes
                    : QMessageBox::question(
                          this, tr("Overwrite output?"),
                          tr("%1 already exist for this model:\n%2\n\n"
                             "%3Running the simulation will overwrite them.  Continue?")
                              .arg(streams, pathBlock, loadedNote),
                          QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (reply != QMessageBox::Yes) {
                onLogMessage(tr("Run canceled — output overwrite declined."),
                             OpenSWMMVisLogMessage::LogMessageType::Information);
                return;
            }

            if (!pathsAvailable())
                return;

            releasePreviousResults = true;
        }
    }

    // Reserve preparation before any status-model signal can reenter Run.
    // Idle row insertion is not an accepted process; preparation below is.
    using namespace OpenSWMM::Sdk;
    const QPointer<SWMMVis> controller(this);
    const QPointer<openswmmvis::ExtensionStateRegistry> processRegistry(
        openswmmvis::ExtensionStateRegistry::instance());
    const auto session = processRegistry ? processRegistry->session(pw->extensionSessionId())
                                         : ModelSessionState{};
    if (!contextCurrent() || !processRegistry || session.status != SessionStatus::Ready)
        return;
    const auto operationId = QUuid::createUuid();
    const auto preparationKey = session.sessionId.toString(QUuid::WithoutBraces) + '/' + engineVer;
    mPreparingRunAttempts.insert(preparationKey, operationId);
    mRunAttemptOwners.insert(operationId, pw);
    pw->setProperty("extensionRunCount", pw->property("extensionRunCount").toInt() + 1);
    bool acceptedAttempt = false;
    bool transferredToRunner = false;
    bool preparationFailed = false;
    int jobId = -1;
    QString preparationFailure = tr("Run preparation did not complete.");
    int preparationErrorCode = SWMM_ERR_INTERNAL;
    const auto finishPreparation = qScopeGuard([&] {
        if (controller && controller->mPreparingRunAttempts.value(preparationKey) == operationId)
            controller->mPreparingRunAttempts.remove(preparationKey);
        if (transferredToRunner)
            return;
        if (controller)
            controller->releaseRunAttempt(operationId);
        if (acceptedAttempt && processRegistry) {
            if (controller)
                controller->mRunArtifacts[operationId].complete = true;
            const bool cancelled = !preparationFailed && processRegistry->operation(operationId).cancelRequested;
            processRegistry->finishOperation(operationId,
                cancelled ? ProcessPhase::Cancelled : ProcessPhase::Failed,
                cancelled ? QString{} : preparationFailure, cancelled ? 0 : preparationErrorCode);
            if (!controller || !controller->runAttemptCurrent(jobId, operationId))
                processRegistry->retireOperation(operationId);
            if (controller && controller->runAttemptCurrent(jobId, operationId)) {
                controller->mRunningSimProgress.remove(jobId);
                controller->mSimStatusModel->finishJob(jobId, false,
                    cancelled ? 0 : preparationErrorCode,
                    cancelled ? QString{} : preparationFailure, 0., 0.);
                if (controller)
                    controller->updateSimulationProgressBar();
            }
        }
    });
    const QString instanceName =
        options && !options->label.isEmpty() ? options->label : QFileInfo(inpPath).fileName();
    jobId = mSimStatusModel->ensureJobForModel(pw, instanceName, inpPath, engineVer);
    if (!controller || jobId < 0 || !contextCurrent())
        return;
    const auto previousAttempt = mLatestRunAttempts.value(jobId);
    if (!previousAttempt.isNull())
        processRegistry->retireOperation(previousAttempt);
    ProcessState process;
    process.operationId = operationId;
    process.kind = ProcessKind::Run;
    process.windowId = openswmmvis::ensureActivityWindowId(this);
    process.sessionId = session.sessionId;
    process.instanceId = session.instanceId;
    process.loadGeneration = session.loadGeneration;
    process.rowId = jobId;
    process.title = instanceName;
    process.inputPath = inpPath;
    process.engineVersion = engineVer;
    if (processRegistry->beginOperation(process).isNull())
        return;
    acceptedAttempt = true;
    {
        // The files this attempt writes, as resolved at acceptance (IModelRuns::runArtifacts).
        OpenSWMM::Sdk::RunArtifacts artifacts;
        artifacts.inputPath = QFileInfo(compatibilityInput.isEmpty() ? inpPath : compatibilityInput)
                                  .absoluteFilePath();
        artifacts.reportPath = QFileInfo(rptPath).absoluteFilePath();
        artifacts.outputPath = QFileInfo(outPath).absoluteFilePath();
        if (!h5Path.isEmpty())
            artifacts.surfaceOutputPath = QFileInfo(h5Path).absoluteFilePath();
        for (const auto &file : SimulationRunner::runOutputPaths(inpPath, rptPath, outPath))
            if (!SimulationRunner::sameFilePath(file, artifacts.reportPath) &&
                !SimulationRunner::sameFilePath(file, artifacts.outputPath) &&
                !SimulationRunner::sameFilePath(file, artifacts.surfaceOutputPath) &&
                !artifacts.other.contains(file))
                artifacts.other.append(file);
        mRunArtifacts.insert(operationId, artifacts);
    }
    mLatestRunAttempts.insert(jobId, operationId);
    mLastAcceptedRunAttempts.insert(session.sessionId, operationId);
    const auto preparationCurrent = [&] {
        return controller && owner && !owner->isClosing() && processRegistry &&
               runAttemptCurrent(jobId, operationId) && contextCurrent() &&
               !processRegistry->operation(operationId).cancelRequested;
    };
    mSimStatusModel->addOrReuseJobForModel(pw, instanceName, inpPath, engineVer);
    if (!preparationCurrent())
        return;

    ui->dockWidgetSimulationStatus->show();
    if (!preparationCurrent())
        return;
    ui->dockWidgetSimulationStatus->raise();
    if (!preparationCurrent())
        return;

    onLogMessage(tr("Running simulation: %1").arg(instanceName));
    if (!preparationCurrent())
        return;

    // Seed this sim's entry in the running-progress map at 0 so the
    // bottom bar starts showing 0% immediately (rather than busy
    // indeterminate). Progress ticks update the entry; finished()
    // removes it.
    mRunningSimProgress[jobId] = 0.0;
    updateSimulationProgressBar();
    if (!preparationCurrent())
        return;

    // A SWMM 5.x engine cannot read the v6-only sections ([VIRTUAL_JUNCTIONS],
    // [INLET_JUNCTIONS], [2D_*], [PLUGINS], ...). For those engines the run
    // input is a SWMM 5 profile of the model written next to the run outputs
    // (MULTI_ENGINE plan V2 Phase 4): virtual and inlet junctions become
    // junctions (an inlet junction keeps its inlet as an [INLET_USAGE] row on
    // its approach conduit), incompatible options are mapped, and every
    // substitution the writer reports is logged. The project's canonical .inp
    // is not touched; the compat file is a run artifact.
    QString runInpPath = inpPath;
    if (engineVer.startsWith(QLatin1String("5."))) {
        runInpPath = compatibilityInput;
        SWMM_Engine eng = pw->modelLayer()->engine();
        const int warnBefore = swmm_get_warning_count(eng);
        // Only the in-tree legacy engine (LEGACY_SWMM_VERSION) parses the
        // OpenSWMM grammar extensions — subcatchment and rain-gage scale
        // factors, and the '*' snowpack placeholder that carries them. Any
        // other 5.x engine (stock EPA 5.2.4) reads those as an undefined
        // object, so it gets the stricter profile that drops them (warned).
        const int profile = (engineVer == QLatin1String(LEGACY_SWMM_VERSION))
                                ? SWMM_INP_PROFILE_SWMM5
                                : SWMM_INP_PROFILE_SWMM5_STOCK;
        // Publish a complete compatibility deck atomically, preserving an
        // existing run deck if serialization or filesystem writes fail.
        QTemporaryFile stage(QFileInfo(runInpPath)
                                 .absoluteDir()
                                 .filePath(QStringLiteral(".openswmm-compat-XXXXXX.inp")));
        QString preparationError;
        int rc = SWMM_OK;
        if (!stage.open()) {
            preparationError = stage.errorString();
        } else {
            stage.close();
            rc = swmm_model_write_compat(eng, stage.fileName().toUtf8().constData(), profile);
            if (rc == SWMM_OK) {
                QFile prepared(stage.fileName());
                QSaveFile destination(runInpPath);
                destination.setDirectWriteFallback(false);
                if (!prepared.open(QIODevice::ReadOnly))
                    preparationError = prepared.errorString();
                else if (!destination.open(QIODevice::WriteOnly))
                    preparationError = destination.errorString();
                else {
                    while (!prepared.atEnd()) {
                        const QByteArray bytes = prepared.read(64 * 1024);
                        if (prepared.error() != QFileDevice::NoError) {
                            preparationError = prepared.errorString();
                            break;
                        }
                        if (destination.write(bytes) != bytes.size()) {
                            preparationError = destination.errorString();
                            break;
                        }
                    }
                    if (preparationError.isEmpty() && !destination.commit())
                        preparationError = destination.errorString();
                }
            }
        }
        if (rc != SWMM_OK || !preparationError.isEmpty()) {
            preparationFailed = true;
            preparationFailure = tr("Compatibility input preparation failed: %1").arg(preparationError);
            preparationErrorCode = rc == SWMM_OK ? SWMM_ERR_INTERNAL : rc;
            onLogMessage(tr("Could not write the SWMM 5.x input file %1 (engine code %2; %3); "
                            "the run was not started.")
                             .arg(runInpPath)
                             .arg(rc)
                             .arg(preparationError),
                         OpenSWMMVisLogMessage::LogMessageType::Error);
            return;
        }
        const int warnAfter = swmm_get_warning_count(eng);
        for (int i = warnBefore; i < warnAfter; ++i)
        {
            onLogMessage(tr("SWMM 5.x input: %1")
                             .arg(QString::fromUtf8(swmm_get_warning_at(eng, i)).trimmed()),
                         OpenSWMMVisLogMessage::LogMessageType::Warning);
            if (!preparationCurrent())
                return;
        }
        onLogMessage(
            tr("Engine %1 runs %2 (SWMM 5 profile of %3)").arg(engineVer, runInpPath, inpPath));
        if (!preparationCurrent())
            return;
    }

    if (!preparationCurrent())
        return;
    QString traceRetentionError;
    if (!openswmmvis::trace::TraceController::forProject(pw)->beforeOverwrite(
            outPath, &traceRetentionError)) {
        preparationFailed = true;
        preparationFailure = traceRetentionError;
        onLogMessage(traceRetentionError, OpenSWMMVisLogMessage::LogMessageType::Error);
        return;
    }
    if (!preparationCurrent())
        return;
    const QString traceRunId = pw->statsRegistry()->beginRun(
        outPath, openswmmvis::trace::Snapshot::capture(pw->modelLayer(), nullptr).toJson(),
        rptPath);
    if (!preparationCurrent())
        return;
    pw->setHasChanges(true);

    if (!preparationCurrent())
        return;

    if (releasePreviousResults) {
        // Close any already-open .out handles so the engine can
        // truncate / rewrite without a sharing violation, and remove
        // any stale 2D-results layer pointing at the doomed .h5 (its
        // source is replaced by the upcoming run's twoDInitialized
        // handler, but the old layer must release its HDF5 handle so
        // the engine can recreate the file).
        for (QMdiSubWindow *sw : ui->mdiAreaCentral->subWindowList()) {
            const QPointer<SWMMVisProjectWindow> otherPw(qobject_cast<SWMMVisProjectWindow *>(sw));
            if (!otherPw || !otherPw->canvas())
                continue;
            const QPointer<MapCanvas> canvas(otherPw->canvas());

            // First pass — close 1D results in place (the layer object
            // stays; only its file handle is dropped).
            QList<QPointer<OpenSWMMVisLayer>> previousLayers;
            for (auto *layer : canvas->layers())
                previousLayers.append(layer);
            for (const auto &layer : previousLayers) {
                if (auto *rl = qobject_cast<SWMMResultsLayer *>(layer.data())) {
                    if (SimulationRunner::sameFilePath(rl->resultsFilePath(), outPath)) {
                        rl->closeResults();
                        if (!preparationCurrent() || !otherPw || !canvas)
                            return;
                    }
                }
            }

            // Second pass — collect indices of stale 2D layers and
            // remove them (takeLayer mutates the layers list, so we
            // can't iterate while removing).
            if (!h5Path.isEmpty()) {
                QList<QPointer<SWMM2DResultsLayer>> stale2D;
                const auto layerList = canvas->layers();
                for (int i = 0; i < layerList.size(); ++i) {
                    auto *r2d = qobject_cast<SWMM2DResultsLayer *>(layerList.at(i));
                    if (!r2d)
                        continue;
                    auto *h5Src = dynamic_cast<HDF5Mesh2DSource *>(r2d->source());
                    if (h5Src && SimulationRunner::sameFilePath(h5Src->path(), h5Path))
                        stale2D.prepend(r2d);
                }
                for (const auto &r2d : stale2D) {
                    // closeSource first so the HDF5 handle is gone before
                    // we delete the file; then physically remove the
                    // layer (no undo — overwrite-confirm already accepted).
                    if (!r2d)
                        continue;
                    r2d->closeSource();
                    if (!preparationCurrent() || !otherPw || !canvas)
                        return;
                    const int idx = canvas->layers().indexOf(r2d);
                    if (!r2d || idx < 0)
                        continue;
                    OpenSWMMVisLayer *taken = canvas->takeLayer(idx, /*pushUndo=*/false);
                    const QPointer<OpenSWMMVisLayer> takenGuard(taken);
                    if (!preparationCurrent() || !otherPw || !canvas)
                        return;
                    // If this layer was the animation controller's
                    // fallback, drop the dangling pointer.
                    if (taken == mAnimationController->fallback2DLayer())
                        mAnimationController->setFallback2DLayer(nullptr);
                    if (!preparationCurrent())
                        return;
                    delete takenGuard.data();
                    if (!preparationCurrent() || !otherPw || !canvas)
                        return;
                }
            }
        }
    }

    // Create runner; wire signals → model; runner deletes itself after finish.
    if (!preparationCurrent())
        return;
    SimulationRunner *runner = componentRun
        ? static_cast<SimulationRunner *>(new openswmmvis::simulation::ComposerSimulationRunner(
            jobId, instanceName, componentRequest, this))
        : new SimulationRunner(jobId, instanceName, runInpPath, rptPath, outPath, engineVer, this);
    runner->setProperty("extensionRunAttemptId", operationId);
    // Extension run participants (IRunParticipants) are called only by a run in this process.
    if (const auto registered = mRunParticipants.value(pw->extensionSessionId());
        !registered.isEmpty()) {
        if (const auto reason = outOfProcessRunReason(pw); reason.isEmpty())
            runner->setRunParticipants(registered, operationId);
        else
            onLogMessage(
                tr("Run participants were not called for %1: %2.").arg(instanceName, reason),
                OpenSWMMVisLogMessage::Warning);
    }
    runner->setMoreResults(pw->property("moreRunResults").toStringList());
    if (auto *history = pw->scenarioService(); keptInHistory(runInpPath)) {
        const openswmmvis::history::Actor who = history->actor();
        runner->setRunRecording(history->projectPath(), who.author, who.agentSession, who.app,
                                ownResultsFiles);
        // The History docks and the result deltas list the run once it is kept.
        connect(runner, &SimulationRunner::finished, history,
                &openswmmvis::history::ScenarioService::refresh);
    }
    mActiveRunners.insert(jobId, runner);
    transferredToRunner = true;
    // Live rendering off: the run pulls no per-tick results, leaving the time to the engine.
    if (mAnimationController) {
        runner->setLiveResultsEnabled(mAnimationController->liveRenderingEnabled());
        connect(mAnimationController, &AnimationController::liveRenderingChanged, runner,
                &SimulationRunner::setLiveResultsEnabled);
    }
    const auto attemptCurrent = [controller, jobId, operationId] {
        return controller && controller->runAttemptCurrent(jobId, operationId);
    };
    const auto componentResultCurrent = [componentRun, owner, model, nativeRegistry,
                                         initialSession, editingEngine, revision, inpPath] {
        if (!componentRun)
            return true;
        const auto current = nativeRegistry ? nativeRegistry->session(initialSession.sessionId)
                                            : OpenSWMM::Sdk::ModelSessionState{};
        return owner && !owner->isClosing() && model && owner->modelLayer() == model &&
               model->engine() == editingEngine && model->modelFilePath() == inpPath &&
               model->editRevision() == revision &&
               current.sessionId == initialSession.sessionId &&
               current.loadGeneration == initialSession.loadGeneration &&
               current.status == OpenSWMM::Sdk::SessionStatus::Ready;
    };
    connect(runner, &SimulationRunner::started, this,
            [processRegistry, operationId, attemptCurrent] {
                if (processRegistry && attemptCurrent())
                    processRegistry->startOperation(operationId);
            });
    connect(runner, &SimulationRunner::progressChanged, this,
            [processRegistry, operationId, attemptCurrent](int, double fraction) {
                if (processRegistry && attemptCurrent())
                    processRegistry->progressOperation(operationId, fraction);
            });
    connect(runner, &SimulationRunner::finished, this,
            [controller, processRegistry, operationId, jobId](int, bool success, int code,
                                                               const QString &error) {
                if (controller) {
                    controller->releaseRunAttempt(operationId);
                    // The runner has closed its files; observers of the terminal read them.
                    controller->mRunArtifacts[operationId].complete = true;
                }
                if (processRegistry) {
                    processRegistry->finishOperation(operationId,
                        success ? ProcessPhase::Succeeded
                                : code ? ProcessPhase::Failed : ProcessPhase::Cancelled,
                        error, code);
                    if (!controller || !controller->runAttemptCurrent(jobId, operationId))
                        processRegistry->retireOperation(operationId);
                }
            });
    // Pause / Cancel execution start out disabled in the .ui — flip them
    // on the moment a runner is registered so the toolbar buttons (and
    // the equivalent menu items) become clickable while a sim is in
    // flight. The finished handler below turns them back off when the
    // last runner finishes.
    connect(runner, &SimulationRunner::progressChanged, mSimStatusModel,
            [this, attemptCurrent](int row, double fraction, const QDateTime &time,
                double runoff, double routing, double average, double twoD) {
                if (attemptCurrent())
                    mSimStatusModel->updateProgress(row, fraction, time, runoff, routing, average, twoD);
            });
    connect(runner, &SimulationRunner::snowLedgerChanged, mSimStatusModel,
            [this, attemptCurrent](int row, const QStringList &rows) {
                if (attemptCurrent())
                    mSimStatusModel->updateSnowLedger(row, rows);
            });
    // 2D backend / momentum closure / LTS tier occupancy columns.
    connect(runner, &SimulationRunner::twoDSolverStats, mSimStatusModel,
            [this, attemptCurrent](int row, const QString &backend, int momentum, int tiers,
                                   qint64 steps, const QVector<qint64> &cells,
                                   const QString &scheme) {
                if (attemptCurrent())
                    mSimStatusModel->updateTwoDSolverStats(row, backend, momentum, tiers, steps,
                                                           cells, scheme);
            });

    // Also feed the bottom status-bar progress bar (show min across
    // running sims as a real percent, not busy spinner).
    connect(runner, &SimulationRunner::progressChanged, this,
            [this, attemptCurrent](int runnerJobId, double frac, const QDateTime & /*curSimDate*/,
                   double /*runoffErr*/, double /*routingErr*/) {
                if (!attemptCurrent())
                    return;
                mRunningSimProgress[runnerJobId] = frac;
                updateSimulationProgressBar();
            });

    connect(runner, &SimulationRunner::simulationDatesKnown, mSimStatusModel,
            [this, attemptCurrent](int row, const QDateTime &start, const QDateTime &end) {
                if (attemptCurrent())
                    mSimStatusModel->setSimulationDates(row, start, end);
            });

    // Capture the start time per job so the 2D HDF5 source can map its
    // /time (days-since-start) back to QDateTime for the global slider.
    connect(runner, &SimulationRunner::simulationDatesKnown, this,
            [this, attemptCurrent](int datesJobId, QDateTime start, QDateTime /*end*/) {
                if (!attemptCurrent())
                    return;
                mSimulationStarts.insert(datesJobId, start);
            });

    connect(runner, &SimulationRunner::warningReceived, mSimStatusModel,
            [this, attemptCurrent](int row, int code, const QString &message) {
                if (attemptCurrent())
                    mSimStatusModel->addWarning(row, code, message);
            });

    // Mirror every engine warning to the message log as well, not just the
    // Simulation Status tree — engine diagnostics should always be visible
    // in the log regardless of which panel the user has open.
    connect(
        runner, &SimulationRunner::warningReceived, this,
        [this, instanceName, attemptCurrent](int /*wJobId*/, int code, const QString &message) {
            if (!attemptCurrent())
                return;
            onLogMessage(
                code != 0
                    ? tr("Simulation warning [%1]: %2 — %3").arg(code).arg(instanceName, message)
                    : tr("Simulation warning: %1 — %2").arg(instanceName, message),
                OpenSWMMVisLogMessage::Warning);
        });

    QPointer<SWMMVis> self(this);
    QPointer<SWMMVisProjectWindow> pwGuard(pw);
    QString outPathCopy = outPath;
    QString rptPathCopy = rptPath;

    // Tail the .out only while live rendering is on: off, the run spends nothing on results
    // (no polling, rescans or plot appends); the next tick on catches up from the file, and
    // the finish handler opens it when it was never tailed.
    connect(runner, &SimulationRunner::progressChanged, this,
            [self, pwGuard, outPathCopy, rptPathCopy, attemptCurrent, operationId, componentRun,
             attachResults](int tickJobId, double, const QDateTime &, double, double) {
                if (componentRun || !attachResults || !self || !pwGuard || pwGuard->isClosing() ||
                    !attemptCurrent())
                    return;
                if (self->mAnimationController &&
                    !self->mAnimationController->liveRenderingEnabled())
                    return;
                self->tickLive1DResults(tickJobId, pwGuard, outPathCopy, rptPathCopy, operationId);
            });

    connect(
        runner, &SimulationRunner::finished, this,
        [self, runner, pwGuard, outPathCopy, rptPathCopy, instanceName, traceRunId, operationId,
         attemptCurrent, componentResultCurrent,
         attachResults](int finishedJobId, bool success, int errCode, QString errMsg,
                        double runoffFrac, double routingFrac, double twoDFrac) {
            const QPointer<SimulationRunner> runnerGuard(runner);
            const bool partialResults = runner->supportsPartialResults();
            const auto deleteFinishedRunner = qScopeGuard([runnerGuard] {
                if (runnerGuard)
                    runnerGuard->deleteLater();
            });
            const auto releaseNativeMapping = qScopeGuard([self, runner, finishedJobId] {
                if (!self || self->mActiveRunners.value(finishedJobId) != runner)
                    return;
                self->mActiveRunners.remove(finishedJobId);
                self->mRunningSimProgress.remove(finishedJobId);
                self->updateSimulationProgressBar();
                if (!self)
                    return;
                if (self->mActiveRunners.isEmpty()) {
                    self->ui->actionPauseExecution->setEnabled(false);
                    self->ui->actionCancelExecution->setEnabled(false);
                }
            });
#ifdef Q_OS_MACOS
            const auto releaseNativeActivity = qScopeGuard([] {
                openswmmvis::platform::endSimulationActivity();
            });
#endif
            if (!self)
                return;
            if (!attemptCurrent())
                return;
            self->mSimStatusModel->finishJob(finishedJobId, success, errCode, errMsg, runoffFrac,
                                             routingFrac, twoDFrac);
            if (!attemptCurrent())
                return;
            // Drop this job from the running-progress + runner maps;
            // the bottom progress bar hides automatically when the
            // last sim finishes.
            self->mRunningSimProgress.remove(finishedJobId);
            self->mActiveRunners.remove(finishedJobId);
            self->updateSimulationProgressBar();
            if (!attemptCurrent())
                return;
            // Always drop the pause-toggle back to unchecked when the
            // last runner finishes — otherwise the next Run will
            // launch with pause pre-engaged. Also disable the
            // Pause / Cancel actions so they only light up while a
            // run is actually in progress.
            if (self->mActiveRunners.isEmpty()) {
                if (self->ui->actionPauseExecution->isChecked()) {
                    QSignalBlocker b(self->ui->actionPauseExecution);
                    self->ui->actionPauseExecution->setChecked(false);
                }
                self->ui->actionPauseExecution->setEnabled(false);
                self->ui->actionCancelExecution->setEnabled(false);
            } else {
                self->ui->actionPauseExecution->setEnabled(std::any_of(
                    self->mActiveRunners.cbegin(), self->mActiveRunners.cend(),
                    [](SimulationRunner *active) { return active && active->supportsPause(); }));
            }

            // Success path OR canceled path — both preserve the .out
            // on disk (engine_end + engine_report run regardless). Log
            // different text and auto-load the partial results so the
            // user can still inspect whatever was written.
            const bool cancelled = !success && errCode == 0;
            if (pwGuard)
                pwGuard->statsRegistry()->finishRun(traceRunId, success, cancelled);
            if (!attemptCurrent())
                return;
            const bool outHasData =
                QFileInfo(outPathCopy).exists() && QFileInfo(outPathCopy).size() > 0;
            if (cancelled) {
                self->onLogMessage(partialResults ? tr("Simulation canceled. Partial results: %1").arg(outPathCopy) : errMsg,
                                   OpenSWMMVisLogMessage::Warning);
            } else if (!success) {
                self->onLogMessage(tr("Simulation failed (code %1): %2 — %3")
                                       .arg(errCode)
                                       .arg(instanceName)
                                       .arg(errMsg),
                                   OpenSWMMVisLogMessage::Error);
            } else if (!outHasData) {
                // The run reported success but wrote no output. This almost
                // always means the engine failed during input parsing or
                // setup and the worker didn't surface it as a non-zero exit.
                // Don't claim success — point the user at the report file,
                // which carries the actual ERROR line.
                self->onLogMessage(tr("Simulation reported success but produced no output: %1\n"
                                      "The run likely failed during input parsing or setup — "
                                      "see the report file for the cause: %2")
                                       .arg(instanceName, rptPathCopy),
                                   OpenSWMMVisLogMessage::Error);
            } else {
                self->onLogMessage(tr("Simulation finished. Results: %1").arg(outPathCopy));
            }
            if (!attemptCurrent())
                return;

            // Auto-load the .out as a SWMMResultsLayer regardless of
            // cancel/success — the engine flushed partial output
            // either way, and the user explicitly asked for Cancel to
            // save results. Only skip on engine-error with no output.
            const bool hasResults = attachResults && (success || (cancelled && partialResults)) &&
                                    outHasData && componentResultCurrent();
            // The layer this job was tailing live, if any. Finalizing it
            // in place keeps its identity, so open plots / the animation
            // controller bound to it never see a swap.
            SWMMResultsLayer *liveLayer = self->mLive1DLayers.take(finishedJobId).data();
            if (hasResults && pwGuard && !pwGuard->isClosing() && pwGuard->canvas() && pwGuard->modelLayer()) {
                SWMMResultsLayer *rl =
                    liveLayer ? liveLayer
                              : self->findOrCreateResultsLayer(pwGuard, outPathCopy, rptPathCopy);
                const QPointer<SWMMResultsLayer> resultGuard(rl);
                if (!attemptCurrent() || !componentResultCurrent() || !pwGuard || pwGuard->isClosing() || !resultGuard)
                    return;
                // Remember which .rpt this run wrote so the Report
                // Viewer can list it (persisted in the .oswp sidecar).
                rl->setReportFilePath(rptPathCopy);
                if (!attemptCurrent() || !componentResultCurrent() || !resultGuard || !pwGuard || pwGuard->isClosing())
                    return;

                bool opened = false;
                if (rl->isLive()) {
                    // The footer is on disk now: adopt it. If the writer
                    // never wrote one (killed mid-run) the reader stays
                    // live with whatever whole periods exist — still
                    // usable, so keep it rather than reopening.
                    rl->refreshLive();
                    if (!attemptCurrent() || !componentResultCurrent() || !resultGuard || !pwGuard || pwGuard->isClosing())
                        return;
                    opened = rl->totalTimeSteps() > 0;
                }
                if (!opened) {
                    // Not tailed (header never seen): the
                    // classic post-run open. closeResults() first in case
                    // a stale handle is bound (overwrite-confirm path).
                    rl->closeResults();
                    if (!attemptCurrent() || !componentResultCurrent() || !resultGuard || !pwGuard || pwGuard->isClosing())
                        return;
                    QList<QString> rlWarnings, rlErrors;
                    opened = rl->openResults(rlWarnings, rlErrors);
                    if (!attemptCurrent() || !componentResultCurrent() || !resultGuard || !pwGuard || pwGuard->isClosing())
                        return;
                    if (!opened)
                        for (const QString &e : rlErrors)
                            self->onLogMessage(e, OpenSWMMVisLogMessage::Error);
                }
                if (opened) {
                    rl->autoStretchColorRamp();
                    if (!attemptCurrent() || !componentResultCurrent() || !resultGuard || !pwGuard || pwGuard->isClosing())
                        return;
                    // A live run was already selected on its first data. Do
                    // not steal a later Analysis selection or a background tab.
                    if (!liveLayer || !pwGuard->activeResultsLayer())
                        pwGuard->setActiveResultsLayer(rl);
                    if (!attemptCurrent() || !componentResultCurrent() || !resultGuard || !pwGuard || pwGuard->isClosing())
                        return;
                    if (pwGuard == self->activeProjectWindow() &&
                        pwGuard->activeResultsLayer() == rl)
                        self->mAnimationController->setPrimaryLayer(rl);
                }
            } else if (liveLayer) {
                // Engine error with no usable output: drop the tail.
                liveLayer->closeResults();
            }

        });

    // ── Slice CF.MVP — 2D inundation viz hookup ─────────────────────────────
    // twoDInitialized fires once after the engine reports the 2D solver is
    // active. Create an EngineMesh2DSource from the queried mesh geometry,
    // attach a SWMM2DResultsLayer to the canvas, and remember the layer by
    // jobId so per-tick depth slices can be routed to it.
    connect(
        runner, &SimulationRunner::twoDInitialized, this,
        [self, pwGuard, attemptCurrent, attachResults,
         ownResultsFiles](int twoDJobId, QString h5Path, QVector<double> vx, QVector<double> vy,
                          QVector<double> vz, QVector<int> cellFlat) {
            if (!attachResults || !self || !pwGuard || pwGuard->isClosing() || !pwGuard->canvas() ||
                !attemptCurrent())
                return;
            // Cell connectivity is [v0,v1,v2,v3] per cell, v3 = -1 for a
            // triangle (mixed tri/quad meshes, kEdgeStride = 4).
            const int nCells = cellFlat.size() / 4;
            std::vector<std::array<int, 4>> cells(nCells);
            for (int c = 0; c < nCells; ++c) {
                cells[c] = {cellFlat[c * 4 + 0], cellFlat[c * 4 + 1], cellFlat[c * 4 + 2],
                            cellFlat[c * 4 + 3]};
            }
            auto source = std::make_unique<EngineMesh2DSource>(
                std::vector<double>(vx.begin(), vx.end()),
                std::vector<double>(vy.begin(), vy.end()),
                std::vector<double>(vz.begin(), vz.end()), std::move(cells));
            // Bounded live history (Preferences → Simulation); older
            // frames thin 2:1 past the cap instead of paging the machine.
            source->setMaxFrames(PreferencesManager::instance()->live2DHistoryCap());
            source->setMaxBytes(size_t(PreferencesManager::instance()->live2DHistoryMB()) << 20);

            // One results layer per file: a rerun OVERWRITES the .h5, so
            // reuse any existing 2D results layer already pointing at it
            // (auto-loaded at project open, or left by the previous run)
            // instead of stacking a duplicate — mirrors the 1D .out
            // reuse in the finished handler.
            const QString h5Canon =
                h5Path.isEmpty() ? QString() : QFileInfo(h5Path).absoluteFilePath();
            SWMM2DResultsLayer *layer = nullptr;
            for (OpenSWMMVisLayer *l : pwGuard->canvas()->layers()) {
                auto *r2d = qobject_cast<SWMM2DResultsLayer *>(l);
                if (!r2d)
                    continue;
                const QString lp = r2d->property("snoopy_h5_path").toString();
                const QString lpCanon = lp.isEmpty() ? QString() : QFileInfo(lp).absoluteFilePath();
                // Runs with files of their own share the layer that follows the newest run.
                if (ownResultsFiles ? r2d->property("newestRun2D").toBool() : lpCanon == h5Canon) {
                    layer = r2d;
                    break;
                }
            }
            const bool freshlyCreated = (layer == nullptr);
            if (freshlyCreated) {
                layer = new SWMM2DResultsLayer(QStringLiteral("2D Results (live)"), nullptr);
                layer->setAsyncSurface(true); // fit frames off the GUI thread
            }
            const QPointer<SWMM2DResultsLayer> layerGuard(layer);
            const auto layerCurrent = [&] {
                return attemptCurrent() && pwGuard && !pwGuard->isClosing() && layerGuard;
            };
            if (!freshlyCreated) {
                layer->setName(QStringLiteral("2D Results (live)"));
                layer->setStaleReason({}); // this run replaces the out-of-date results (D9)
            }
            if (!layerCurrent())
                return;
            // Issue #155 — the live engine source hands over the solver's
            // SI meters and has no metadata channel to say so; set the
            // factor before setSource so the first build already uses it.
            layer->setFallbackCoordinateScale(undeclared2DCoordinateScale(pwGuard.data()));
            if (!layerCurrent())
                return;
            EngineMesh2DSource *engineSource = source.get();
            layer->setSource(std::move(source));
            if (!layerCurrent() || layer->source() != engineSource)
                return;
            // Outputs inherit the model's CRS so the Properties
            // window shows a real CRS for the live results layer.
            if (pwGuard->modelLayer() && pwGuard->modelLayer()->srs())
                layer->setSRS(new SpatialReferenceSystem(*pwGuard->modelLayer()->srs(), layer),
                              /*ownsSRS=*/true);
            if (!layerCurrent())
                return;
            // Stash h5 path on object property so the finished handler
            // can pick it up without an extra connect-time capture.
            layer->setProperty("snoopy_h5_path", h5Canon);
            layer->setProperty("newestRun2D", ownResultsFiles);

            // Honor the engine's [2D_OPTIONS] DRY_DEPTH so the GUI
            // threshold matches what the solver considers wet — without
            // this, the layer's default (0.1 mm) clips below the engine
            // dry depth and leaves a fringe of "should-be-wet" cells
            // black at the wet/dry interface.
            if (pwGuard->modelLayer() && pwGuard->modelLayer()->engine()) {
                double engineDry = 0.0;
                if (swmm_2d_get_dry_depth(pwGuard->modelLayer()->engine(), &engineDry) == SWMM_OK &&
                    engineDry > 0.0) {
                    layer->setDryDepth(engineDry);
                    if (!layerCurrent() || layer->source() != engineSource)
                        return;
                    // Same cutoff for the source's on-demand velocity
                    // reconstruction (the mid-run export's vx/vy).
                    engineSource->setDryDepth(engineDry);
                }
            }

            if (freshlyCreated)
                pwGuard->canvas()->addLayer(layer, false);
            if (!layerCurrent())
                return;
            self->mActive2DResultsLayers.insert(twoDJobId, layer);

            // The live 2D run is an explicit user action — make it the
            // active 2D analysis layer (drives the 2D combo + cell picks).
            pwGuard->setActive2DResultsLayer(layer);
            if (!layerCurrent())
                return;

            // CF.MVP-fix.1 — register the live 2D layer as the animation
            // controller's fallback so play/scrub works even when no 1D
            // .out is loaded as the primary results layer.
            if (self->mAnimationController && pwGuard == self->activeProjectWindow())
                self->mAnimationController->setFallback2DLayer(pwGuard->active2DResultsLayer());

            self->onLogMessage(tr("2D surface routing active: %1 vertices, "
                                  "%2 cells. Output → %3")
                                   .arg(vx.size())
                                   .arg(nCells)
                                   .arg(ownResultsFiles    ? tr("the run's own file")
                                        : h5Path.isEmpty() ? tr("(no HDF5 path set)")
                                                           : QFileInfo(h5Path).fileName()));
        });

    connect(runner, &SimulationRunner::twoDResultsFileReady, this,
            [self, attemptCurrent](int jobId, const QString &file) {
                if (self && attemptCurrent())
                    if (const auto layer = self->mActive2DResultsLayers.value(jobId))
                        layer->setProperty("snoopy_h5_path", file);
            });

    // Native velocity lands before depth within one queued runner callback.
    // Depth publishes the complete tick; do not display an incomplete pair.
    connect(runner, &SimulationRunner::twoDVelocitiesAvailable, this,
            [self, attemptCurrent](int jobId, QVector<float> vx, QVector<float> vy,
                                   QDateTime simTime, double elapsedSec) {
                if (!self || !attemptCurrent())
                    return;
                auto it = self->mActive2DResultsLayers.constFind(jobId);
                if (it == self->mActive2DResultsLayers.constEnd() || !it.value())
                    return;
                if (auto *source = dynamic_cast<EngineMesh2DSource *>(it.value()->source()))
                    source->pushVelocities(std::vector<float>(vx.begin(), vx.end()),
                                             std::vector<float>(vy.begin(), vy.end()),
                                             simTime, elapsedSec);
            });

    // Per-tick depth slice — push into the live EngineMesh2DSource.
    connect(runner, &SimulationRunner::twoDDepthsAvailable, this,
            [self, attemptCurrent](int twoDJobId, QVector<float> depths, QDateTime simTime, double elapsedSec) {
                if (!self || !attemptCurrent())
                    return;
                auto it = self->mActive2DResultsLayers.constFind(twoDJobId);
                if (it == self->mActive2DResultsLayers.constEnd() || !it.value())
                    return;
                SWMM2DResultsLayer *layer = it.value();
                auto *engineSrc = dynamic_cast<EngineMesh2DSource *>(layer->source());
                if (!engineSrc)
                    return;
                engineSrc->pushDepths(std::vector<float>(depths.begin(), depths.end()), simTime,
                                      elapsedSec);
                // History always fills; the per-tick frame load + repaint is
                // only worth paying while the layer is on screen.
                if (layer->isVisible())
                    layer->refreshTimeRange();
            });

    // CF.2.4 — one-shot edge geometry handoff so the velocity overlay has
    // length + outward unit normal cached before any flux ticks arrive.
    connect(runner, &SimulationRunner::twoDEdgeGeometryAvailable, this,
            [self, attemptCurrent](int twoDJobId, QVector<float> length, QVector<float> nx, QVector<float> ny) {
                if (!self || !attemptCurrent())
                    return;
                auto it = self->mActive2DResultsLayers.constFind(twoDJobId);
                if (it == self->mActive2DResultsLayers.constEnd() || !it.value())
                    return;
                SWMM2DResultsLayer *layer = it.value();
                auto *engineSrc = dynamic_cast<EngineMesh2DSource *>(layer->source());
                if (!engineSrc)
                    return;
                engineSrc->setEdgeGeometry(std::vector<float>(length.begin(), length.end()),
                                           std::vector<float>(nx.begin(), nx.end()),
                                           std::vector<float>(ny.begin(), ny.end()));
                layer->refreshCurrentFrame();
            });

    // CF.2.4 — per-tick edge flux: paired with the matching depth tick on
    // the source side by elapsedSec, so a single tick yields a single
    // history frame regardless of queue ordering.
    connect(runner, &SimulationRunner::twoDFluxAvailable, this,
            [self, attemptCurrent](int twoDJobId, QVector<float> flux, QDateTime simTime, double elapsedSec) {
                if (!self || !attemptCurrent())
                    return;
                auto it = self->mActive2DResultsLayers.constFind(twoDJobId);
                if (it == self->mActive2DResultsLayers.constEnd() || !it.value())
                    return;
                const QPointer<SWMM2DResultsLayer> layer = it.value();
                auto *engineSrc = dynamic_cast<EngineMesh2DSource *>(layer->source());
                if (!engineSrc)
                    return;
                engineSrc->pushFlux(std::vector<float>(flux.begin(), flux.end()), simTime,
                                    elapsedSec);
                if (layer->isVisible()) {
                    layer->refreshTimeRange();
                    if (!layer || !attemptCurrent())
                        return;
                    layer->refreshCurrentFrame();
                }
            });

    // Per-tick SIGNED vertex render depths — feeds the smooth (Gouraud) depth
    // fill + contour interpolation. Paired with the matching depth tick by
    // elapsedSec, like flux. Vertex packets do not advance the frame counter,
    // but they can change the current frame's interpolation basis after the
    // depth packet already painted, so re-apply the same frame.
    connect(runner, &SimulationRunner::twoDVertexDepthsAvailable, this,
            [self, attemptCurrent](int twoDJobId, QVector<double> vdepths, QDateTime simTime, double elapsedSec) {
                if (!self || !attemptCurrent())
                    return;
                auto it = self->mActive2DResultsLayers.constFind(twoDJobId);
                if (it == self->mActive2DResultsLayers.constEnd() || !it.value())
                    return;
                SWMM2DResultsLayer *layer = it.value();
                auto *engineSrc = dynamic_cast<EngineMesh2DSource *>(layer->source());
                if (!engineSrc)
                    return;
                engineSrc->pushVertexSignedDepths(
                    std::vector<double>(vdepths.begin(), vdepths.end()), simTime, elapsedSec);
                if (layer->isVisible())
                    layer->refreshCurrentFrame();
            });

    // Per-tick rainfall intensity + cumulative volume — makes the Rainfall /
    // Rainfall volume cell series plottable while the run is live, the same
    // way the HDF5 Mesh2_face_rainfall / _rain_cum datasets serve them
    // post-run. No frame repaint: rainfall isn't rendered on the canvas.
    connect(runner, &SimulationRunner::twoDRainfallAvailable, this,
            [self, attemptCurrent](int twoDJobId, QVector<float> rainfall, QVector<float> rainCum,
                   QDateTime simTime, double elapsedSec) {
                if (!self || !attemptCurrent())
                    return;
                auto it = self->mActive2DResultsLayers.constFind(twoDJobId);
                if (it == self->mActive2DResultsLayers.constEnd() || !it.value())
                    return;
                auto *engineSrc = dynamic_cast<EngineMesh2DSource *>(it.value()->source());
                if (!engineSrc)
                    return;
                engineSrc->pushRainfall(std::vector<float>(rainfall.begin(), rainfall.end()),
                                        std::vector<float>(rainCum.begin(), rainCum.end()), simTime,
                                        elapsedSec);
            });

    // Per-tick water-surface elevation — the live Mesh2_face_head, so a
    // mid-run export writes the solver's head. Not rendered: no repaint.
    connect(runner, &SimulationRunner::twoDHeadsAvailable, this,
            [self, attemptCurrent](int twoDJobId, QVector<float> heads, QDateTime simTime, double elapsedSec) {
                if (!self || !attemptCurrent())
                    return;
                auto it = self->mActive2DResultsLayers.constFind(twoDJobId);
                if (it == self->mActive2DResultsLayers.constEnd() || !it.value())
                    return;
                auto *engineSrc = dynamic_cast<EngineMesh2DSource *>(it.value()->source());
                if (!engineSrc)
                    return;
                engineSrc->pushHeads(std::vector<float>(heads.begin(), heads.end()), simTime,
                                     elapsedSec);
            });

    // Per-tick blown-out sealed lids (models with a surcharge depth on a coupled node only):
    // stored with the tick, and the map markers follow the shown frame.
    connect(runner, &SimulationRunner::twoDLidStatesAvailable, this,
            [self, pwGuard, attemptCurrent](int twoDJobId, QStringList blown, QDateTime simTime,
                                            double elapsedSec) {
                if (!self || !attemptCurrent())
                    return;
                auto it = self->mActive2DResultsLayers.constFind(twoDJobId);
                if (it == self->mActive2DResultsLayers.constEnd() || !it.value())
                    return;
                auto *engineSrc = dynamic_cast<EngineMesh2DSource *>(it.value()->source());
                if (!engineSrc)
                    return;
                engineSrc->pushBlownOutLids(std::move(blown), simTime, elapsedSec);
                if (pwGuard)
                    pwGuard->refreshBlownOutLidMarkers();
            });

    connect(runner, &SimulationRunner::twoDVariablesAvailable, this,
            [self, attemptCurrent](int jobId, openswmmvis::io::Mesh2DLiveVariablesPtr frame, QDateTime simTime,
                   double elapsedSec) {
                if (!self || !attemptCurrent())
                    return;
                const auto it = self->mActive2DResultsLayers.constFind(jobId);
                if (it == self->mActive2DResultsLayers.constEnd() || !it.value())
                    return;
                const QPointer<SWMM2DResultsLayer> layer = it.value();
                auto *source = dynamic_cast<EngineMesh2DSource *>(layer->source());
                if (!source)
                    return;
                if (!source->pushFaceVariables(std::move(frame), simTime, elapsedSec)) {
                    self->onLogMessage(
                        tr("Live mesh process frame rejected: its mesh or metadata changed."));
                    return;
                }
                // This payload is captured last, so its tick's depths are usually shown
                // already: show that frame again, or the rows and the profiles that read these
                // variables stay without them until the next tick.
                if (layer->isVisible()) {
                    layer->refreshTimeRange();
                    if (!layer || !attemptCurrent())
                        return;
                    layer->refreshCurrentFrame();
                }
            });

    // Per-tick cumulative maxima — the live ENVELOPES the mid-run export's
    // "max so far" reads. Latest payload wins; nothing is kept per frame.
    connect(runner, &SimulationRunner::twoDEnvelopesAvailable, this,
            [self, attemptCurrent](int twoDJobId, QVector<float> maxDepth, QVector<float> maxVel) {
                if (!self || !attemptCurrent())
                    return;
                auto it = self->mActive2DResultsLayers.constFind(twoDJobId);
                if (it == self->mActive2DResultsLayers.constEnd() || !it.value())
                    return;
                auto *engineSrc = dynamic_cast<EngineMesh2DSource *>(it.value()->source());
                if (!engineSrc)
                    return;
                engineSrc->setEnvelopes(std::vector<float>(maxDepth.begin(), maxDepth.end()),
                                        std::vector<float>(maxVel.begin(), maxVel.end()));
            });

    // On finished (success path), swap the layer's source from the live
    // EngineMesh2DSource to an HDF5Mesh2DSource so the user can scrub back.
    // The .h5 path was stashed on the layer in the twoDInitialized handler.
    connect(runner, &SimulationRunner::finished, this,
            [self, attemptCurrent, operationId](int finishedJobId, bool success, int errCode, QString /*errMsg*/,
                   double /*runoff*/, double /*routing*/) {
                if (!self || !attemptCurrent())
                    return;
                auto it = self->mActive2DResultsLayers.find(finishedJobId);
                if (it == self->mActive2DResultsLayers.end())
                    return;
                // The run is over — no more frames will be pushed. Mark the
                // engine source non-live before any source swap, so the paths
                // that RETAIN it (no .h5, or a genuine engine error) don't
                // leave the animation waiting forever for a next frame.
                if (it.value())
                    if (auto *engineSrc = dynamic_cast<EngineMesh2DSource *>(it.value()->source()))
                        engineSrc->markFinished();
                // A mid-run export is reading that source right now (this
                // signal lands through its progress loop's processEvents);
                // the swap below would destroy it under the exporter. Park
                // the adoption until onExport2DResults returns.
                if (self->mExport2DInFlight) {
                    self->mDeferred2DFinish.insert(finishedJobId, {operationId, success, errCode});
                    return;
                }
                self->adoptFinished2DResults(finishedJobId, success, errCode, operationId);
            });

    // Action changes publish outward signals. Install every terminal handler
    // before exposing them; native window destruction settles an undispatched
    // preparation without waiting for a worker that has not started.
    if (componentRun) {
        const QPointer<openswmmvis::simulation::ComposerSimulationRunner> componentRunner(
            qobject_cast<openswmmvis::simulation::ComposerSimulationRunner *>(runner));
        connect(runner, &SimulationRunner::finished, this,
                [self, pwGuard, attemptCurrent, componentRunner, componentResultCurrent,
                 attachResults](int, bool success, int, const QString &, double, double, double) {
                    if (attachResults && success && self && pwGuard && !pwGuard->isClosing() &&
                        componentRunner && !componentRunner->request().mesh().isEmpty() &&
                        attemptCurrent() && componentResultCurrent())
                        self->load2DResultsForAttempt(pwGuard, componentRunner->request().model,
                                                      componentRunner->request().mesh(),
                                                      [attemptCurrent, componentResultCurrent] {
                                                          return attemptCurrent() && componentResultCurrent();
                                                      });
                });
    }
    ui->actionPauseExecution->setEnabled(std::any_of(
        mActiveRunners.cbegin(), mActiveRunners.cend(),
        [](SimulationRunner *active) { return active && active->supportsPause(); }));
    if (!controller)
        return;
    ui->actionCancelExecution->setEnabled(true);
    if (!controller)
        return;
#ifdef Q_OS_MACOS
    // App Nap would throttle background simulations; balanced by the installed
    // finished handler, after any undispatched-preparation destruction boundary.
    openswmmvis::platform::beginSimulationActivity();
#endif
    runner->start();
}

void SWMMVis::adoptFinished2DResults(int finishedJobId, bool success, int errCode,
                                      const QUuid &operationId)
{
    const auto capturedAttempt = operationId.isNull() ? mLatestRunAttempts.value(finishedJobId) : operationId;
    if (!runAttemptCurrent(finishedJobId, capturedAttempt))
        return;
    const QPointer<SWMMVis> self(this);
    const auto attemptCurrent = [self, finishedJobId, capturedAttempt] {
        return self && self->runAttemptCurrent(finishedJobId, capturedAttempt);
    };
    auto it = mActive2DResultsLayers.find(finishedJobId);
    if (it == mActive2DResultsLayers.end())
        return;
    // A canceled run (success=false, errCode=0) is adopted like
    // a finished one: the engine wrote and closed the .h5 up to
    // the stop point, so the partial results are scrubbable and
    // persist across save/reopen. Genuine failures (errCode!=0)
    // keep the old skip.
    const bool cancelled = !success && errCode == 0;
    if ((success || cancelled) && it.value()) {
        const QPointer<SWMM2DResultsLayer> layer = it.value();
        const bool selected =
            mAnimationController && mAnimationController->fallback2DLayer() == layer;
        const QDateTime heldTime =
            selected ? mAnimationController->currentDateTime()
                     : (layer->source()
                            ? layer->source()->simTimeAt(std::max(0, layer->requestedTimeIndex()))
                            : QDateTime{});
        // Run finished — drop the "(live)" qualifier so results read
        // as final and fully available for visualization. The
        // file-backed source is installed below when the .h5 is
        // present; otherwise the in-memory history from the live run
        // is retained (still a complete, scrubbable source).
        layer->setName(cancelled ? QStringLiteral("2D Results (partial)")
                                 : QStringLiteral("2D Results"));
        if (!layer || !attemptCurrent())
            return;
        const QString h5Path = layer->property("snoopy_h5_path").toString();
        if (!h5Path.isEmpty() && QFileInfo::exists(h5Path)) {
            auto h5Src = std::make_unique<HDF5Mesh2DSource>();
            // Anchor the source's time axis to wall-clock so the
            // global animation slider's QDateTime ticks map to
            // 2D frame indices via SWMM2DResultsLayer::setCurrentSimTime.
            const QDateTime simStart = mSimulationStarts.value(finishedJobId);
            if (simStart.isValid())
                h5Src->setSimulationStart(simStart);
            if (h5Src->open(h5Path)) {
                const int nFrames = h5Src->timeCount();
                // Scan all frames for the run's actual peak so
                // the color ramp + dry-cell threshold match
                // the data range. Without this, setSource()
                // defaults to the LAST frame (often fully
                // drained) AND the layer's auto-grown
                // max_depth_ may still be wider than the
                // actual peak, leaving everything dim.
                IMesh2DSource *srcRaw = h5Src.get();
                int peakFrame = 0;
                float peakDepth = 0.0f;
                std::vector<float> probe;
                for (int t = 0; t < nFrames; ++t) {
                    if (!srcRaw->readDepthsAt(t, probe))
                        continue;
                    if (probe.empty())
                        continue;
                    const float m = *std::max_element(probe.begin(), probe.end());
                    if (m > peakDepth) {
                        peakDepth = m;
                        peakFrame = t;
                    }
                }

                // Tune colors to the data without changing the model's dry
                // threshold or the user's separate thin-film display policy.
                // Before setSource: a maximum depth already set spares it a
                // second scan of every frame for the per-cell peaks.
                if (peakDepth > 0.0f)
                    layer->setMaxDepth(peakDepth);
                if (!layer || !attemptCurrent())
                    return;

                layer->setSource(std::move(h5Src));
                if (!layer || !attemptCurrent())
                    return;
                // Finishing the run must not discard a user's paused/scrubbed
                // time or give the selected 2D result a separate peak-time clock.
                if (selected && mAnimationController->primaryLayer() &&
                    mAnimationController->primaryLayer()->totalTimeSteps() > 0)
                    layer->setCurrentSimTimeAsOf(mAnimationController->currentDateTime());
                else if (selected && mAnimationController->liveRenderingEnabled() &&
                         !mAnimationController->isLiveHeld())
                    layer->setCurrentTimeIndex(std::max(0, nFrames - 1));
                else if (heldTime.isValid())
                    layer->setCurrentSimTime(heldTime);
                if (!layer || !attemptCurrent())
                    return;

                onLogMessage(tr("2D scrub ready: %1 frames from %2. "
                                "Peak depth %3 m at cell %4, frame %5.")
                                 .arg(nFrames)
                                 .arg(QFileInfo(h5Path).fileName())
                                 .arg(double(peakDepth), 0, 'f', 4)
                                 .arg(layer->currentPeak().second)
                                 .arg(peakFrame));
            }
        }

        refreshActiveResultsCombos();
        if (!attemptCurrent())
            return;
    }
    mActive2DResultsLayers.remove(finishedJobId);
    mSimulationStarts.remove(finishedJobId);
}

void SWMMVis::onPlotTimeSeries()
{
    // Analysis-toolbar / Ctrl+T entry point — opens the Plot Variables
    // dialog: the 14 system variables plus one checkable group per selected
    // feature, added to the Comparison Plot in one OK. The right-click
    // paths keep their quick single-attribute menus.
    SWMMVisProjectWindow *pw = activeProjectWindow();
    if (!pw) {
        QMessageBox::information(this, tr("Plot Time Series"),
                                 tr("Open a project before plotting time series."));
        return;
    }

    SWMMResultsLayer *resultsLayer = pw->activeResultsLayer();
    if (!resultsLayer) {
        QMessageBox::information(
            this, tr("No active results layer"),
            tr("Pick a results layer in the Analysis toolbar's \"1D results\" "
               "selector, or run a simulation / add a SWMM Output (.out) layer."));
        return;
    }

    // Collect the plottable selected features, sorted for a stable group
    // order (QSet iteration is nondeterministic).
    using PKind = openswmmvis::plot::ObjectRef::Kind;
    QVector<openswmmvis::plot::ObjectRef> features;
    if (auto *sm = pw->selectionManager()) {
        for (const SWMMObjectRef &r : sm->selection()) {
            switch (r.objectType) {
            case SWMMObjectRef::Node:
                features.push_back(openswmmvis::plot::ObjectRef::forNode(r.name));
                break;
            case SWMMObjectRef::Link:
                features.push_back(openswmmvis::plot::ObjectRef::forLink(r.name));
                break;
            case SWMMObjectRef::Subcatchment:
                features.push_back(openswmmvis::plot::ObjectRef::forSubcatch(r.name));
                break;
            default:
                break; // rain gages, mesh elements etc. aren't .out-plottable
            }
        }
    }
    std::sort(features.begin(), features.end(),
              [](const openswmmvis::plot::ObjectRef &a, const openswmmvis::plot::ObjectRef &b) {
                  if (a.kind != b.kind)
                      return static_cast<int>(a.kind) < static_cast<int>(b.kind);
                  return a.name < b.name;
              });

    // Per-.out availability + unit system beat the global UnitSystem facade.
    const openswmmvis::plot::SwmmOutRunLayer probe(resultsLayer);

    openswmmvis::ui::PlotVariablePickerDialog dlg(features, &probe, probe.unitSystem(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const auto entries = dlg.checkedEntries();
    if (entries.isEmpty())
        return;

    if (entries.size() > 500) {
        const auto rc =
            QMessageBox::question(this, tr("Many series"),
                                  tr("This adds %1 series to the comparison plot, which may take a "
                                     "while and clutter the chart. Continue?")
                                      .arg(entries.size()),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (rc != QMessageBox::Yes)
            return;
    }

    auto *cmp = ensureComparisonPlotDialog();
    const int runIdx = cmp->ensureRunSourceForLayer(resultsLayer);
    QVector<QPair<openswmmvis::plot::ObjectRef, openswmmvis::plot::ResultDescriptor>> items;
    for (const auto &e : entries)
        items.append({e.ref, e.descriptor()});
    cmp->addSeriesBatch(runIdx, items);

    mTimeSeriesDock->reveal(cmp);
}

void SWMMVis::onShowReport()
{
    // Slice GUI-2026-05-30 §6 — open the Report Viewer over the active
    // project's resolved .rpt path.  Falls back to <inpStem>.rpt when no
    // simulation-options override is configured.
    SWMMVisProjectWindow *pw = activeProjectWindow();
    if (!pw || !pw->modelLayer()) {
        QMessageBox::information(this, tr("Report"),
                                 tr("Open a project before viewing the report."));
        return;
    }
    const QString inpPath = pw->modelLayer()->modelFilePath();
    if (inpPath.isEmpty()) {
        QMessageBox::information(this, tr("Report"),
                                 tr("Save the project before viewing the report."));
        return;
    }

    // One report source per loaded run (results layer). Each layer carries
    // the .rpt its run wrote (persisted in the .oswp); layers loaded from
    // older projects fall back to the sibling <outStem>.rpt convention.
    QVector<openswmmvis::ui::ReportSource> sources;
    QSet<QString> seen;
    int initialIndex = 0;
    auto addSource = [&sources, &seen](const QString &label, const QString &path) -> bool {
        if (path.isEmpty() || !QFileInfo::exists(path))
            return false;
        const QString canon = QFileInfo(path).absoluteFilePath();
        if (seen.contains(canon))
            return false;
        seen.insert(canon);
        sources.append({label, canon});
        return true;
    };
    if (pw->canvas()) {
        for (OpenSWMMVisLayer *l : pw->canvas()->layers()) {
            auto *rl = qobject_cast<SWMMResultsLayer *>(l);
            if (!rl)
                continue;
            QString rpt = rl->reportFilePath();
            if (rpt.isEmpty()) {
                const QFileInfo outFi(rl->resultsFilePath());
                rpt =
                    outFi.absoluteDir().filePath(outFi.completeBaseName() + QStringLiteral(".rpt"));
            }
            const QString label = rl->scenarioName().isEmpty() ? rl->name() : rl->scenarioName();
            if (addSource(label, rpt) && rl == pw->activeResultsLayer())
                initialIndex = sources.size() - 1;
        }
    }
    // Settings-resolved path — covers the no-results-layer case (e.g. a run
    // that failed before writing a .out but still produced a .rpt).
    const QString rptPath =
        openswmmvis::resolveRunOutputPathFromSettings(inpPath, openswmmvis::RunOutputKind::Rpt);
    addSource(QFileInfo(rptPath).fileName(), rptPath);

    if (sources.isEmpty()) {
        QMessageBox::information(this, tr("Report"),
                                 tr("No report file found at:\n%1\n\n"
                                    "Run a simulation to generate the report.")
                                     .arg(rptPath));
        return;
    }

    auto *dlg = new openswmmvis::ui::StatusReportDialog(sources, initialIndex, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->show();
}

void SWMMVis::onCursorPositionChanged(double mapX, double mapY)
{
    mLastCursorMapX = mapX;
    mLastCursorMapY = mapY;
    mHasCursorPos = true;
    updateCoordinateReadout();
}

void SWMMVis::onMeshHoverElevation(double z, bool finite)
{
    const std::optional<double> next = finite ? std::optional<double>(z) : std::nullopt;
    if (next == mMeshHoverZ)
        return;
    mMeshHoverZ = next;
    if (mHasCursorPos)
        updateCoordinateReadout();
}

void SWMMVis::updateCoordinateReadout()
{
    const double mapX = mLastCursorMapX;
    const double mapY = mLastCursorMapY;
    // mapX/mapY arrive in canvas CRS. When the active model layer's native
    // CRS differs (e.g. geographic data displayed via Web Mercator on-the-fly
    // reprojection), reverse-transform so the read-out shows the cursor
    // position in the user's data CRS rather than the display CRS.
    double dispX = mapX, dispY = mapY;
    SpatialReferenceSystem *displaySRS = nullptr;
    if (auto *pw = activeProjectWindow()) {
        if (SWMMModelLayer *layer = pw->modelLayer()) {
            layer->transformCanvasToLayer(mapX, mapY, dispX, dispY);
            displaySRS = layer->srs();
        }
    }
    if (!displaySRS) {
        if (MapCanvas *c = activeCanvas())
            displaySRS = c->canvasSRS();
    }

    // Degrees need more decimals than meters/feet to be useful (1e-5°
    // ≈ 1 m at the equator).
    const int decimals = (displaySRS && displaySRS->isGeographic()) ? 7 : 4;
    QString text =
        QStringLiteral("%1, %2").arg(dispX, 0, 'f', decimals).arg(dispY, 0, 'f', decimals);

    // Append Z — iteration 4: terrain and mesh elevations show side by
    // side whenever each is available (the mesh probe survives the Mesh
    // Editing toolbar's tab-scoped visibility; the terrain Z carries the
    // unit assigned to the canvas by the project window).
    if (MapCanvas *c = activeCanvas()) {
        const auto z = c->terrainZ();
        if (z.has_value()) {
            const QString unit = c->terrainUnit();
            text += unit.isEmpty() ? tr("  Z: %1 (terrain)").arg(*z, 0, 'f', 3)
                                   : tr("  Z: %1 %2 (terrain)").arg(*z, 0, 'f', 3).arg(unit);
        }
    }
    if (mMeshHoverZ.has_value())
        text += tr("  Z: %1 (mesh)").arg(*mMeshHoverZ, 0, 'f', 3);

    mLineEditCoordinates->setText(text);
}

void SWMMVis::onCanvasSRSChanged(SpatialReferenceSystem * /*srs*/)
{
    refreshCrsStatus();
}

void SWMMVis::refreshCrsStatus()
{
    // The button shows the PROJECT CRS — the one saved with the model. When
    // the map is only displayed in another CRS ("Render only"), say so, so
    // the two can no longer silently diverge.
    auto *pw = activeProjectWindow();
    MapCanvas *c = pw ? pw->canvas() : activeCanvas();
    const SpatialReferenceSystem *view = c ? c->canvasSRS() : nullptr;
    const SpatialReferenceSystem *project =
        (pw && pw->modelLayer()) ? pw->modelLayer()->srs() : nullptr;
    const SpatialReferenceSystem *shown = project ? project : view;
    QString text = shown ? shown->toAuthority() : tr("Unknown");
    QString tip = tr("Project coordinate reference system. Click to change it.");
    if (project && view && project->toAuthority() != view->toAuthority()) {
        text += tr(" (view %1)").arg(view->toAuthority());
        tip = tr("Project CRS %1; the map is displayed in %2.")
                  .arg(project->toAuthority(), view->toAuthority());
    }
    mToolButtonCoordinateReferenceSystem->setText(text);
    mToolButtonCoordinateReferenceSystem->setToolTip(tip);
}

void SWMMVis::onMapScaleEntered(const QString &text)
{
    MapCanvas *c = activeCanvas();
    if (!c)
        return;

    const double denom = parseScaleText(text);
    if (denom <= 0.0) {
        // Invalid entry — restore the current scale so the user sees a
        // sensible value rather than their unparseable input.
        onCanvasScaleChanged(c->scaleDenominator());
        return;
    }

    c->setScaleDenominator(denom);
    // setScaleDenominator → setExtent → scaleChanged → onCanvasScaleChanged,
    // which will overwrite the edit text with the canonical formatted form.
}

void SWMMVis::onCanvasScaleChanged(double denominator)
{
    if (!mComboBoxMapScale)
        return;
    // Block signals so updating the edit text doesn't re-trigger
    // editingFinished and feed back into onMapScaleEntered.
    QSignalBlocker block(mComboBoxMapScale);
    mComboBoxMapScale->setEditText(formatScaleText(denominator));
}

void SWMMVis::onCRSButtonClicked()
{
    MapCanvas *c = activeCanvas();
    if (!c)
        return;

    SpatialReferenceSystem *currentSRS = c->canvasSRS();

    CRSSelectionDialog picker(this);
    picker.setCurrentCRS(currentSRS);
    if (picker.exec() != QDialog::Accepted)
        return;

    std::unique_ptr<SpatialReferenceSystem> selectedSRS(picker.selectedSRS());
    SpatialReferenceSystem *newSRS = selectedSRS.get();
    if (!newSRS)
        return;

    // No project loaded: just swap the canvas display CRS — there are no
    // stored coordinates to reproject.
    auto *pw = activeProjectWindow();
    SWMMModelLayer *layer = pw ? pw->modelLayer() : nullptr;
    const bool hasModel = layer && layer->engine();

    if (!hasModel) {
        c->setCanvasSRS(selectedSRS.release(), true);
        return;
    }

    const auto assignCRS = [&] {
        QString err;
        if (!pw->assignProjectCrs(*newSRS, &err))
            QMessageBox::warning(this, tr("Assign CRS"), err);
    };
    // Owner decision 2026-10-17: while the project CRS is only provisional
    // (a new model, a local frame, or a default nobody chose) there is a
    // single CRS, and the status bar sets it. Asking "render only or
    // assign?" there made a new project's CRS choice look like it did
    // nothing. Coordinates are kept as drawn; nothing is reprojected.
    if (pw->projectCrsIsProvisional()) {
        assignCRS();
        return;
    }

    // Same CRS as current → no-op.
    if (currentSRS && layer->srs() && layer->srs()->toAuthority() == newSRS->toAuthority() &&
        newSRS->toAuthority() == currentSRS->toAuthority() &&
        !currentSRS->toAuthority().isEmpty() &&
        currentSRS->toAuthority() != QStringLiteral("Local")) {
        // Still rebind in case the user picked the same authority deliberately.
        c->setCanvasSRS(selectedSRS.release(), true);
        return;
    }

    // Assignment is also available when the CRS metadata needs correction.
    SpatialReferenceSystem *modelSRS = layer->srs();
    const bool sourceIsLocal = !modelSRS || modelSRS->isLocal();

    CRSChangeDialog dlg(modelSRS ? modelSRS->toAuthority() : QStringLiteral("(none)"),
                        newSRS->toAuthority(), sourceIsLocal, this);
    if (dlg.exec() != QDialog::Accepted)
        return;

    switch (dlg.choice()) {
    case CRSChangeDialog::RenderOnly:
        // No mutation — canvas does on-the-fly reprojection.
        c->setCanvasSRS(selectedSRS.release(), true);
        break;

    case CRSChangeDialog::Assign:
        assignCRS();
        break;

    case CRSChangeDialog::Reproject: {
        if (!modelSRS || sourceIsLocal)
            return;
        CRSReproject::Stats stats;
        QString err;
        const bool ok =
            CRSReproject::reprojectModel(layer->engine(), *modelSRS, *newSRS, &stats, &err);
        if (!ok) {
            QMessageBox::warning(this, tr("Reproject failed"),
                                 err.isEmpty() ? tr("No coordinates were transformed.") : err);
            return;
        }

        // Adopt the new CRS as both the layer's stored CRS and the canvas CRS.
        // Canvas needs its own copy because each MapCanvas owns its SRS.
        pw->adoptReprojectedCrs(*newSRS);
        c->setCanvasSRS(new SpatialReferenceSystem(*newSRS, c), true);

        // Force a geometry refresh — the cached vertices in SWMMModelLayer
        // are now stale relative to the engine's transformed coordinates.
        // Reproject touches every channel: vector geometry (Scene), basemap
        // tile composite (Raster), and the implicit extent rebuild from the
        // following zoomToFullExtent.
        layer->reloadGeometry();
        c->invalidate(MapCanvas::Raster | MapCanvas::Scene, QStringLiteral("crs-reproject"));
        // Refit on the reloaded geometry; no separate undo step, so one
        // Ctrl+Z reverts the CRS change and its framing together.
        c->zoomToFullExtent(/*pushUndo=*/false);

        pw->setHasChanges(true);
        onLogMessage(tr("Reprojected model: %1 nodes, %2 link vertices, "
                        "%3 polygon vertices.")
                         .arg(stats.nodes)
                         .arg(stats.linkVertices)
                         .arg(stats.polygonVerts));
        break;
    }

    case CRSChangeDialog::Cancel:
    default:
        break;
    }
}

void SWMMVis::onAddBasemapLayer()
{
    if (!activeCanvas()) {
        QMessageBox::information(this, tr("Add layer"), tr("Open a project first to add layers."));
        return;
    }
    AddBasemapDialog dlg(this);
    dlg.setInitialTab(AddBasemapDialog::LocalFile); // this button is its only entry
        // point; the service tabs have their own actions.
    if (dlg.exec() != QDialog::Accepted)
        return;

    OpenSWMMVisLayer *layer = dlg.createLayer(nullptr);
    if (!layer)
        return;

    if (MapCanvas *c = activeCanvas())
        c->addLayer(layer, true);
    onLogMessage(tr("Added basemap layer: %1").arg(layer->name()));
}

void SWMMVis::onAddWMSLayer()
{
    if (!activeCanvas()) {
        QMessageBox::information(this, tr("Add layer"), tr("Open a project first to add layers."));
        return;
    }
    AddBasemapDialog dlg(this);
    dlg.setInitialTab(AddBasemapDialog::WmsWmts);
    if (dlg.exec() != QDialog::Accepted)
        return;

    OpenSWMMVisLayer *layer = dlg.createLayer(nullptr);
    if (!layer)
        return;

    if (MapCanvas *c = activeCanvas())
        c->addLayer(layer, true);
    onLogMessage(tr("Added WMS/WMTS layer: %1").arg(layer->name()));
}

void SWMMVis::onAddWFSLayer()
{
    if (!activeCanvas()) {
        QMessageBox::information(this, tr("Add layer"), tr("Open a project first to add layers."));
        return;
    }
    AddBasemapDialog dlg(this);
    dlg.setInitialTab(AddBasemapDialog::Wfs);

    // What the map is looking at, in degrees, so the service is asked about
    // that ground rather than about the whole region it holds. A canvas in a
    // system that cannot be expressed in degrees -- a local grid, say --
    // simply does not limit the request.
    if (MapCanvas *c = activeCanvas()) {
        if (SpatialReferenceSystem *canvasSRS = c->canvasSRS()) {
            std::unique_ptr<SpatialReferenceSystem> wgs84(
                SpatialReferenceSystem::fromAuthCode(QStringLiteral("EPSG"), 4326));

            if (wgs84) {
                std::unique_ptr<OGRCoordinateTransformation,
                                void (*)(OGRCoordinateTransformation *)>
                    toGeographic(canvasSRS->createTransformationTo(*wgs84),
                                 [](OGRCoordinateTransformation *t) {
                                     if (t)
                                         OGRCoordinateTransformation::DestroyCT(t);
                                 });

                if (toGeographic) {
                    const QRectF box = c->extent().toRectF();
                    double x[2] = {box.left(), box.right()};
                    double y[2] = {box.top(), box.bottom()};

                    if (toGeographic->Transform(2, x, y)) {
                        dlg.setPreferredExtent(
                            QRectF(QPointF(x[0], y[0]), QPointF(x[1], y[1])).normalized());
                    }
                }
            }
        }
    }

    if (dlg.exec() != QDialog::Accepted)
        return;

    MapCanvas *c = activeCanvas();
    if (!c)
        return;

    OpenSWMMVisLayer *layer = dlg.createLayer(c);
    if (!layer)
        return;

    c->addLayer(layer, true);
    onLogMessage(tr("Added WFS layer: %1").arg(layer->name()));
}

void SWMMVis::onAddVectorLayer()
{
    MapCanvas *c = activeCanvas();
    if (!c) {
        onLogMessage(tr("Open a project first to add layers."), OpenSWMMVisLogMessage::Warning);
        return;
    }

    QPointer<MapCanvas> target(c);
    QPointer<SWMMVis> self(this);
    const QStringList paths = openswmmvis::ui::FileOpenDialog::getOpenFileNames(
        QStringLiteral("vector"), this, tr("Add Vector Layers"),
        mRecentFiles.isEmpty() ? QDir::homePath() : QFileInfo(mRecentFiles.first()).absolutePath(),
        openswmmvis::io::gdalcaps::vectorOpenFilter());
    if (!self || !target || paths.isEmpty())
        return;

    addDatasetBatch(this, target, paths, [this, target](const QString &path, DatasetDone done) {
        beginFileOpen(path);
        QElapsedTimer t;
        t.start();

        // Stage 1 — enumerate sublayers on a worker (GetFeatureCount forces a full
        // scan on some drivers). Stage 2 (picker) + Stage 3 (per-layer open) run
        // from the finished handler on the GUI thread. Receiver is `this` (the
        // app-lifetime main window); the canvas is QPointer-guarded so closing the
        // project mid-load can't touch a dead canvas.
        QPointer<MapCanvas> canvas(target);
        auto *enumWatcher = new QFutureWatcher<QList<GISVectorLayer::OgrSublayerInfo>>();
        connect(enumWatcher, &QFutureWatcherBase::finished, this,
                [this, enumWatcher, path, t, canvas, done]() {
                    const QList<GISVectorLayer::OgrSublayerInfo> subs = enumWatcher->result();
                    enumWatcher->deleteLater();

                    auto clearBusy = [this]() {
                        onSetProgressBarBusy(false);
                        statusBar()->clearMessage();
                    };

                    if (!canvas) {
                        clearBusy();
                        done();
                        return;
                    } // project closed mid-enumeration

                    // Stage 2 — sublayer picker (GUI thread). Multi-layer datasources
                    // (GeoPackage, File GDB, multi-layer GML/KML) prompt; single-layer
                    // sources load their default (first) layer straight through.
                    QStringList layerNames; // empty ⇒ default layer
                    if (subs.size() > 1) {
                        SublayerSelectionDialog dlg(path, subs, this);
                        if (dlg.exec() != QDialog::Accepted || !canvas) {
                            clearBusy();
                            done();
                            return;
                        }
                        layerNames = dlg.selectedLayerNames();
                        if (layerNames.isEmpty()) {
                            clearBusy();
                            onLogMessage(tr("No layers selected — nothing added."),
                                         OpenSWMMVisLogMessage::Warning);
                            done();
                            return;
                        }
                    }

                    // Stage 3 — open each selected layer on a worker; add on completion.
                    // A shared counter fires endFileOpen once, after the last finishes.
                    const QStringList toOpen =
                        layerNames.isEmpty() ? QStringList{QString()} : layerNames;
                    auto *remaining = new int(toOpen.size());
                    auto *added = new int(0);
                    for (const QString &name : toOpen) {
                        auto *vl = new GISVectorLayer(QString());
                        // A file with no CRS is assumed to be in the canvas CRS already.
                        // That is the long-standing behavior and is usually right for
                        // local-coordinate data, but it is the reason a layer occasionally
                        // lands in the wrong place — so say it out loud rather than only
                        // in the openswmm.load.vector logging category, which is off by
                        // default. (Matches how the raster layer's pyramid notices are
                        // surfaced: from the interactive add path.)
                        connect(
                            vl, &GISVectorLayer::crsAssumed, this,
                            [this](const QString &f) {
                                onLogMessage(tr("%1 declares no coordinate reference "
                                                "system — assuming it is already in the "
                                                "project CRS. Supply a .prj / CRS if it "
                                                "lands in the wrong place.")
                                                 .arg(QFileInfo(f).fileName()),
                                             OpenSWMMVisLogMessage::Warning);
                            },
                            static_cast<Qt::ConnectionType>(Qt::SingleShotConnection));
                        connect(
                            vl, &GISVectorLayer::openFinished, this,
                            [this, vl, path, t, canvas, remaining, added, done](bool ok) {
                                if (ok && canvas) {
                                    canvas->addLayer(vl, true);
                                    ++(*added);
                                } else {
                                    delete vl;
                                }
                                if (--(*remaining) == 0) {
                                    if (canvas && *added > 0)
                                        canvas->zoomToFullExtent(); // fit what loaded
                                    endFileOpen(path, *added > 0, tr("%1 layer(s)").arg(*added),
                                                t.elapsed());
                                    delete remaining;
                                    delete added;
                                    done();
                                }
                            },
                            static_cast<Qt::ConnectionType>(Qt::SingleShotConnection));
                        vl->openAsync(path, name);
                    }
                });
        enumWatcher->setFuture(
            QtConcurrent::run([path]() { return GISVectorLayer::enumerateSublayers(path); }));
    });
}

void SWMMVis::onAddRasterLayer()
{
    MapCanvas *c = activeCanvas();
    if (!c) {
        onLogMessage(tr("Open a project first to add layers."), OpenSWMMVisLogMessage::Warning);
        return;
    }

    QPointer<MapCanvas> target(c);
    QPointer<SWMMVis> self(this);
    const QStringList paths = openswmmvis::ui::FileOpenDialog::getOpenFileNames(
        QStringLiteral("raster"), this, tr("Add Raster Layers"),
        mRecentFiles.isEmpty() ? QDir::homePath() : QFileInfo(mRecentFiles.first()).absolutePath(),
        openswmmvis::io::gdalcaps::rasterOpenFilter());
    if (!self || !target || paths.isEmpty())
        return;

    addDatasetBatch(this, target, paths, [this, target](const QString &path, DatasetDone done) {
        openRasterLayer(target, path, true, done);
    });
}

void SWMMVis::openRasterLayer(const QPointer<MapCanvas> &canvas, const QString &path,
                              bool zoomToAll, const std::function<void()> &done,
                              const QString &name)
{
    beginFileOpen(path);
    QElapsedTimer t;
    t.start();
    // Cheap ctor (empty path ⇒ no open); the GDAL open + ComputeStatistics run
    // on a worker and the layer joins the canvas on completion.
    auto *layer = new GISRasterLayer(QString());
    // Phase 1 — surface background overview (.ovr pyramid) building. The raster
    // renders on the slow full-res path until the pyramids land, then repaints.
    connect(layer, &GISRasterLayer::overviewBuildStarted, this, [this](const QString &name) {
        onLogMessage(tr("Building raster pyramids for %1 …").arg(name),
                     OpenSWMMVisLogMessage::LogMessageType::Information);
        statusBar()->showMessage(tr("Building raster pyramids for %1 …").arg(name));
        onSetProgressBarBusy(true);
    });
    connect(layer, &GISRasterLayer::overviewBuildFinished, this, [this, path](bool ok) {
        onSetProgressBarBusy(false);
        statusBar()->clearMessage();
        const QString name = QFileInfo(path).fileName();
        onLogMessage(ok ? tr("Raster pyramids ready: %1").arg(name)
                        : tr("Raster pyramid build failed: %1").arg(name),
                     ok ? OpenSWMMVisLogMessage::LogMessageType::Information
                        : OpenSWMMVisLogMessage::LogMessageType::Warning);
    });
    connect(
        layer, &GISRasterLayer::openFinished, this,
        [this, layer, path, t, canvas, zoomToAll, done, name](bool ok) {
            if (ok && canvas) {
                if (!name.isEmpty())
                    layer->setName(name);
                canvas->addLayer(layer, true);
                if (zoomToAll)
                    canvas->zoomToFullExtent();
                endFileOpen(path, true, tr("%1 band(s)").arg(layer->bandCount()), t.elapsed());
            } else {
                endFileOpen(path, false, QString(), t.elapsed(),
                            ok ? tr("map view closed") : QString::fromUtf8(CPLGetLastErrorMsg()));
                delete layer; // never added to the canvas
            }
            done();
        },
        static_cast<Qt::ConnectionType>(Qt::SingleShotConnection));
    layer->openAsync(path);
}

void SWMMVis::onSaveOnlineTerrain()
{
    using openswmmvis::ui::OnlineTerrainRasterDialog;
    SWMMVisProjectWindow *window = activeProjectWindow();
    if (!window || !window->terrainDisplay()->onlineAvailable())
        return;
    MapCanvas *canvas = window->canvas();
    // Chosen again while a box is drawn: the dialog that waits for it comes back.
    if (auto *drawing = qobject_cast<OpenSWMMVisMapToolDrawBox *>(canvas->activeTool()))
        return drawing->cancel();
    OnlineTerrainRasterDialog::Context context;
    if (window->modelLayer())
        context.model = canvas->layerExtentInCanvasCRS(window->modelLayer());
    context.view = canvas->extent();
    context.terrain = window->terrainDisplay()->source();
    context.wkt = canvas->canvasSRS()->toWkt();
    const QString model = window->modelFilePath();
    context.folder = model.isEmpty() ? QDir::homePath() : QFileInfo(model).absolutePath();
    auto *dialog = new OnlineTerrainRasterDialog(context, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &OnlineTerrainRasterDialog::saved, this,
            [this, canvas = QPointer<MapCanvas>(canvas)](const QString &path) {
                openRasterLayer(canvas, path, false, [] {});
            });
    auto *box = new OpenSWMMVisMapToolDrawBox(canvas, dialog);
    connect(dialog, &OnlineTerrainRasterDialog::drawRequested, this, [this, dialog, box] {
        dialog->hide();
        statusBar()->showMessage(tr("Drag a box on the map. Esc goes back."));
        box->start();
    });
    connect(box, &OpenSWMMVisMapToolDrawBox::finished, dialog, [this, dialog](const MapExtent &b) {
        statusBar()->clearMessage();
        dialog->setDrawnArea(b);
        dialog->open();
    });
    // While a box is drawn the project can be closed.
    connect(canvas, &QObject::destroyed, dialog, &QObject::deleteLater);
    dialog->open();
}

void SWMMVis::onUseOnlineTerrainAsDem()
{
    using namespace openswmmvis::scene;
    using openswmmvis::ui::OnlineTerrainRasterDialog;
    SWMMVisProjectWindow *window = activeProjectWindow();
    if (!window || !window->terrainDisplay()->onlineAvailable() ||
        window->findChild<OnlineTerrainRaster *>(QStringLiteral("onlineDemDownload")))
        return;
    MapCanvas *canvas = window->canvas();
    const QString model = window->modelFilePath();
    const MapExtent network = window->modelLayer()
                                  ? canvas->layerExtentInCanvasCRS(window->modelLayer())
                                  : MapExtent();
    // Without a folder of its own or a network to cover, the user says where and what.
    if (model.isEmpty() || network.isNull())
        return onSaveOnlineTerrain();
    const QString wkt = canvas->canvasSRS()->toWkt();
    const SpatialReferenceSystem srs(wkt, nullptr);
    const GeoFrame frame(&srs);
    const double margin = UnitSystem::instance()->isSI()
                              ? OnlineTerrainRasterDialog::kMarginMeters
                              : OnlineTerrainRasterDialog::kMarginFeet * swmmunits::kFtToM;
    // The export's default detail, the one there is worldwide.
    const OnlineRasterPlan plan =
        planOnlineRaster(grownByMeters(network, margin, frame), frame, 12);
    const auto warn = [this](const QString &text) {
        auto *box = new QMessageBox(QMessageBox::Warning, tr("Online Terrain"), text,
                                    QMessageBox::Ok, this);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->open();
    };
    if (!plan.problem.isEmpty())
        return warn(plan.problem);
    // A name of its own: an earlier download is the terrain until this one is.
    const QFileInfo info(model);
    const QString stem = info.completeBaseName() + QStringLiteral("_mapterhorn");
    QString path = info.absoluteDir().filePath(stem + QStringLiteral(".tif"));
    for (int i = 2; QFileInfo::exists(path); ++i)
        path = info.absoluteDir().filePath(QStringLiteral("%1_%2.tif").arg(stem).arg(i));

    auto *raster = new OnlineTerrainRaster(window);
    raster->setObjectName(QStringLiteral("onlineDemDownload"));
    auto *progress = new QProgressDialog(tr("Downloading the model's area from Mapterhorn…"),
                                         tr("Cancel"), 0, 100, this);
    progress->setObjectName(QStringLiteral("onlineDemProgress"));
    progress->setWindowTitle(tr("Online Terrain"));
    progress->setAttribute(Qt::WA_DeleteOnClose);
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(0);
    progress->setAutoClose(false);
    progress->setAutoReset(false);
    connect(raster, &OnlineTerrainRaster::progressed, progress, &QProgressDialog::setValue);
    connect(progress, &QProgressDialog::canceled, raster, &QObject::deleteLater);
    connect(raster, &QObject::destroyed, progress, &QWidget::close);
    connect(raster, &OnlineTerrainRaster::finished, this,
            [this, raster, path, stem, warn, canvas = QPointer<MapCanvas>(canvas),
             window = QPointer<SWMMVisProjectWindow>(window)](bool saved, const QString &message) {
                raster->deleteLater();
                if (!saved)
                    return warn(message);
                const auto done = [canvas, window, path, stem] {
                    if (!canvas || !window)
                        return;
                    const QRegularExpression earlier(QStringLiteral("^%1(_\\d+)?\\.tif$")
                                                         .arg(QRegularExpression::escape(stem)));
                    GISRasterLayer *added = nullptr;
                    QList<GISRasterLayer *> replaced;
                    for (OpenSWMMVisLayer *layer : canvas->layers()) {
                        auto *r = qobject_cast<GISRasterLayer *>(layer);
                        const QFileInfo file(r ? r->filePath() : QString());
                        if (r && r->filePath() == path)
                            added = r;
                        else if (r && file.absolutePath() == QFileInfo(path).absolutePath() &&
                                 earlier.match(file.fileName()).hasMatch())
                            replaced.append(r);
                    }
                    if (!added)
                        return; // logged
                    // The unit first, as SWMMVisProjectWindow::chooseTerrainByPath() does.
                    window->setTerrainVerticalUnit(added->detectVerticalUnit());
                    window->setActiveTerrain(added);
                    // Out of the map as Remove Layer takes it, undoably; the file stays.
                    for (GISRasterLayer *old : replaced)
                        canvas->takeLayer(canvas->layers().indexOf(old));
                };
                openRasterLayer(canvas, path, false, done, tr("Mapterhorn"));
            });
    raster->start(plan, wkt, 0.0, path);
}

void SWMMVis::repairDataSource(UnavailableLayer *layer)
{
    SWMMVisProjectWindow *project = activeProjectWindow();
    MapCanvas *canvas = project ? project->canvas() : nullptr;
    if (!layer || !canvas || !canvas->layers().contains(layer))
        return;
    const QString type = layer->entry().value(QStringLiteral("type")).toString();
    const QString filter = type == QStringLiteral("raster")
                               ? openswmmvis::io::gdalcaps::rasterOpenFilter()
                           : type == QStringLiteral("vector")
                               ? openswmmvis::io::gdalcaps::vectorOpenFilter()
                               : tr("GeoPackage (*.gpkg);;All files (*)");
    // Start where the file was, with its name filled in: a moved folder or a
    // renamed drive usually keeps the file name.
    const QFileInfo was(layer->sourcePath());
    const QString start = was.absoluteDir().exists()
                              ? was.absoluteFilePath()
                              : openswmmvis::ui::FileOpenDialog::startDirectory(
                                    type, QFileInfo(project->modelFilePath()).absolutePath());
    const QPointer<UnavailableLayer> guard(layer);
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Repair Data Source — %1").arg(layer->name()), start, filter);
    if (path.isEmpty() || !guard || !canvas->layers().contains(guard.data()))
        return;
    openswmmvis::ui::FileOpenDialog::rememberSelection(type, {path});
    const QPointer<SWMMVisProjectWindow> owner(project);
    const QPointer<SWMMVis> self(this);
    const QString name = layer->name();
    ProjectSerializer::relinkUnavailableLayer(
        guard.data(), path, canvas,
        [self, owner, name, path](OpenSWMMVisLayer *reopened, const QString &failure) {
            if (!self)
                return;
            if (!reopened) {
                QMessageBox::warning(self, tr("Repair Data Source"),
                                     tr("\"%1\" could not be reopened from\n%2\n\n%3")
                                         .arg(name, QDir::toNativeSeparators(path), failure));
                return;
            }
            if (owner)
                owner->setHasChanges(true); // the next save writes the new path
            self->statusBar()->showMessage(
                tr("Reopened \"%1\" from %2").arg(name, QDir::toNativeSeparators(path)), 8000);
        });
}

void SWMMVis::onAddSWMMResultsLayer()
{
    auto *pw = activeProjectWindow();
    if (!pw || !pw->modelLayer()) {
        onLogMessage(tr("Open a SWMM project first; results layers attach to a model."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }

    auto *kFilters = openswmmvis::FileFilterRegistry::instance();
    QPointer<SWMMVisProjectWindow> target(pw);
    QPointer<SWMMVis> self(this);
    const QStringList paths = openswmmvis::ui::FileOpenDialog::getOpenFileNames(
        QStringLiteral("results-1d"), this, tr("Add SWMM Results"),
        mRecentFiles.isEmpty() ? QDir::homePath() : QFileInfo(mRecentFiles.first()).absolutePath(),
        kFilters->filterFor(openswmmvis::FilterKind::ResultsRead));
    if (!self || !target || paths.isEmpty())
        return;

    addDatasetBatch(this, target, paths, [this, target](const QString &path, DatasetDone done) {
        auto *pw = target.data();
        beginFileOpen(path);
        QElapsedTimer t;
        t.start();

        // Dedup — every output file is only loaded once per project canvas.
        // If a layer already points at this path, focus it as the primary
        // and reload its handle rather than appending a duplicate.
        const QString canon = QFileInfo(path).absoluteFilePath();
        SWMMResultsLayer *layer = nullptr;
        for (OpenSWMMVisLayer *l : pw->canvas()->layers()) {
            if (auto *existing = qobject_cast<SWMMResultsLayer *>(l)) {
                if (QFileInfo(existing->resultsFilePath()).absoluteFilePath() == canon) {
                    layer = existing; // openResultsAsync() re-closes before reopening
                    break;
                }
            }
        }
        if (!layer) {
            layer = new SWMMResultsLayer(path, pw->modelLayer());
            layer->setName(QFileInfo(path).fileName());
            pw->canvas()->addLayer(layer, true);
        }

        // swmm_output_open runs on a worker; adoption + first fetch complete on the
        // GUI thread. Capture the error text (resultsError isn't otherwise logged)
        // so a failed open still names the reason.
        auto lastErr = std::make_shared<QString>();
        connect(
            layer, &SWMMResultsLayer::resultsError, this,
            [lastErr](const QString &m) { *lastErr = m; },
            static_cast<Qt::ConnectionType>(Qt::SingleShotConnection));
        QPointer<SWMMVisProjectWindow> pwGuard(pw);
        connect(
            layer, &SWMMResultsLayer::resultsOpenFinished, this,
            [this, layer, path, t, pwGuard, lastErr, done](bool ok) {
                if (ok) {
                    layer->autoStretchColorRamp();
                    if (pwGuard) {
                        // Explicitly-added results layer → active 1D analysis layer.
                        pwGuard->setActiveResultsLayer(layer);
                        if (mAnimationController)
                            mAnimationController->setPrimaryLayer(layer);
                    }
                    endFileOpen(path, true, tr("%1 periods").arg(layer->totalTimeSteps()),
                                t.elapsed());
                } else {
                    endFileOpen(path, false, QString(), t.elapsed(), *lastErr);
                }
                done();
            },
            static_cast<Qt::ConnectionType>(Qt::SingleShotConnection));
        layer->openResultsAsync();
    });
}

void SWMMVis::onAddMesh2DLayer()
{
    auto *pw = activeProjectWindow();
    if (!pw || !pw->modelLayer() || !pw->canvas()) {
        onLogMessage(tr("Open a SWMM project first; a 2D mesh attaches to a model."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }

    // Start in the project folder — the mesh a user reaches for most often is
    // one they just generated for a neighboring model.
    const QString modelPath = pw->modelLayer()->modelFilePath();
    const QString startDir = !modelPath.isEmpty() ? QFileInfo(modelPath).absolutePath()
                             : mRecentFiles.isEmpty()
                                 ? QDir::homePath()
                                 : QFileInfo(mRecentFiles.first()).absolutePath();

    const QString path = openswmmvis::ui::FileOpenDialog::getOpenFileName(
        QStringLiteral("mesh"), this, tr("Add 2D Mesh"), startDir,
        tr("2D Mesh — SWMMVis or SMS 2DM (*.2dm);;All Files (*)"));
    if (path.isEmpty())
        return;

    beginFileOpen(path);
    onSetProgressBarBusy(true);
    auto t = std::make_shared<QElapsedTimer>();
    t->start();

    connect(
        pw, &SWMMVisProjectWindow::meshImportFinished, this,
        [this, path, t](bool ok, const QString &message, const QString &meshPath) {
            onSetProgressBarBusy(false);
            endFileOpen(meshPath.isEmpty() ? path : meshPath, ok, ok ? message : QString(),
                        t->elapsed(), ok ? QString() : message);
        },
        static_cast<Qt::ConnectionType>(Qt::SingleShotConnection));

    pw->importMeshFileAsync(path);
}

void SWMMVis::onAdd2DResultsLayer()
{
    auto *pw = activeProjectWindow();
    if (!pw || !pw->modelLayer() || !pw->canvas()) {
        onLogMessage(tr("Open a SWMM project first; 2D results attach to a model."),
                     OpenSWMMVisLogMessage::Warning);
        return;
    }

    // Start where the run would have written: the model's folder, which is
    // where [2D_OPTIONS] OUTPUT_FILE lands for a relative path.
    const QString modelPath = pw->modelLayer()->modelFilePath();
    const QString startDir = !modelPath.isEmpty() ? QFileInfo(modelPath).absolutePath()
                             : mRecentFiles.isEmpty()
                                 ? QDir::homePath()
                                 : QFileInfo(mRecentFiles.first()).absolutePath();

    QPointer<SWMMVisProjectWindow> target(pw);
    QPointer<SWMMVis> self(this);
    const QStringList paths = openswmmvis::ui::FileOpenDialog::getOpenFileNames(
        QStringLiteral("results-2d"), this, tr("Add 2D Results"), startDir,
        tr("SWMMVis 2D Results (*.h5);;All Files (*)"));
    if (!self || !target || paths.isEmpty())
        return;

    addDatasetBatch(
        this, target, paths, [this, target, modelPath](const QString &path, DatasetDone done) {
            auto *pw = target.data();
            beginFileOpen(path);
            QElapsedTimer t;
            t.start();

            // maybeLoad2DResults owns the whole build: HDF5 open, the simulation-start
            // time anchor, CRS inheritance, the peak-frame + ramp-percentile scan and
            // the DRY_DEPTH resolution. Handing it the explicit path keeps this the
            // same layer an auto-load or a live run would have produced. modelPath is
            // still passed so the model's DRY_DEPTH is read from the .inp.
            const int before = pw->canvas()->layers().size();
            maybeLoad2DResults(pw, modelPath, path);

            // maybeLoad2DResults reports its own failure reason to the log; the layer
            // count tells us whether one was actually built (a re-add of an already
            // open file focuses the existing layer and adds none, which is success).
            const bool added = pw->canvas()->layers().size() > before;
            bool present = added;
            for (OpenSWMMVisLayer *layer : pw->canvas()->layers()) {
                auto *results = qobject_cast<SWMM2DResultsLayer *>(layer);
                auto *source =
                    results ? dynamic_cast<HDF5Mesh2DSource *>(results->source()) : nullptr;
                if (source && QFileInfo(source->path()).absoluteFilePath() ==
                                  QFileInfo(path).absoluteFilePath()) {
                    present = true;
                    break;
                }
            }
            if (present) {
                endFileOpen(path, true, added ? tr("2D results layer") : tr("already open"),
                            t.elapsed());
            } else {
                endFileOpen(path, false, QString(), t.elapsed(),
                            tr("could not open as SWMMVis 2D results"));
            }
            done();
        });
}
