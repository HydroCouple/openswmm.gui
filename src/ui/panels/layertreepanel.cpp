#include "layers/traceanalysislayer.h"
#include "layers/timeserieslayer.h"
#include <QMessageBox>
#include <QSignalBlocker>
#include "ui/dialogs/traceanalysisdialog.h"
#include "swmmvisprojectwindow.h"
/**
 * @file      layertreepanel.cpp
 * @brief     LayerTreeModel and displayed in a QTreeView with drag-reorder support.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/panels/layertreepanel.h"
#include "ui/panels/layertreecategories.h" // Slice LTR-2026-05-30 — extracted helpers
#include "map/mapcanvas.h"
#include "map/openswmmvisscene.h"
#include "map/mapundostack.h"
#include "layers/openswmmvislayer.h"
#include "layers/swmmmodellayer.h"      // Slice BI-MK.LT — kind sub-rows
#include "layers/swmmresultslayer.h"    // Slice OUT.3 — output-layer kind sub-rows
#include "layers/swmm2dresultslayer.h"  // active 2D analysis layer (context menu)
#include "layers/gisvectorlayer.h"      // zoom retry once async open finishes
#include "layers/particletracelayer.h"  // a trace's release geometry row
#include "layers/unavailablelayer.h"    // saved layer that did not reopen
#include "render/attributecandidates.h" // Slice CTX.3 — gray out empty Style items
#include "render/ifeaturerenderer.h"    // Slice CTX.2 — checkmark active style
// Slice S3 — sublayer-row pattern under ISublayerHost layers without kind rows.
#include "render/isublayer.h"
#include "render/isublayerhost.h"
// Slice LTR-2026-05-30 — concrete FeatureSublayer header so the sublayer
// icon dispatch can look up the per-Category glyph for 1D output rows.
// All 2D sublayer concrete types are dispatched by ISublayer::Kind enum
// (kept opaque) so the per-class headers aren't required here.
#include "render/sublayers/feature/featuresublayer.h"
#include "render/sublayers/contourbandsublayer.h"
#include "render/sublayers/isolinesublayer.h"
#include "render/sublayers/resultscalarsublayer.h"
#include "render/sublayers/resultvectorsublayer.h"
#include "ui/theme/iconfactory.h"
#include "ui/widgets/overlaychrome.h" // the "terrain" tag's flag color (P3)
#include "layers/swmm_category.h"
#include "ui/dialogs/layerstyledialog.h"
#include "ui/dialogs/particletracereportdialog.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QStyleOptionViewItem>
#include <cmath>
#include <functional>
#include <QByteArray>
#include <QDataStream>
#include <QDebug>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QIODevice>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QScopedValueRollback>
#include <QSortFilterProxyModel>
#include <QSpinBox>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTreeView>
#include <QVBoxLayout>
#include <QWidget>

// ---------------------------------------------------------------------------
// Category bucketing — lives in an anonymous namespace at the top of the
// translation unit so every LayerTreeModel member function below can use
// CatCount, CatSwmm, etc. without forward declarations.
// ---------------------------------------------------------------------------

// Slice LTR-2026-05-30 — keep the LayerTypeOrdinal mirror enum (in
// layertreecategories.h) in lockstep with OpenSWMMVisLayer::OpenSWMMVisLayerType.
// The mirror exists so test code can compile without pulling Qt + the
// layer object graph; these static_asserts live in this TU (which
// already includes openswmmvislayer.h) and catch drift at build time.
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMDefaultLayer) ==
              OpenSWMMVisLayer::SWMMDefaultLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMModelLayer) ==
              OpenSWMMVisLayer::SWMMModelLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMResultsLayer) ==
              OpenSWMMVisLayer::SWMMResultsLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMGISLayer) ==
              OpenSWMMVisLayer::SWMMGISLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMVectorLayer) ==
              OpenSWMMVisLayer::SWMMVectorLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMRasterLayer) ==
              OpenSWMMVisLayer::SWMMRasterLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMImageryLayer) ==
              OpenSWMMVisLayer::SWMMImageryLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMTabularDataLayer) ==
              OpenSWMMVisLayer::SWMMTabularDataLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMTabularyTimeSeriesLayer) ==
              OpenSWMMVisLayer::SWMMTabularyTimeSeriesLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMSubProjectLayer) ==
              OpenSWMMVisLayer::SWMMSubProjectLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMWMSLayer) ==
              OpenSWMMVisLayer::SWMMWMSLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMWMTSLayer) ==
              OpenSWMMVisLayer::SWMMWMTSLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMM2DMeshLayer) ==
              OpenSWMMVisLayer::SWMM2DMeshLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMM2DResultsLayer) ==
              OpenSWMMVisLayer::SWMM2DResultsLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMAnnotationLayer) ==
              OpenSWMMVisLayer::SWMMAnnotationLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMFeatureLayer) ==
              OpenSWMMVisLayer::SWMMFeatureLayer);
static_assert(static_cast<int>(openswmmvis::ui::LayerTypeOrdinal::SWMMParticleTraceLayer) ==
              OpenSWMMVisLayer::SWMMParticleTraceLayer);

namespace
{

/**
 * @param[in] canvas Optional borrowed canvas, output host must still be in its layer list.
 * @param[in] trace Optional borrowed trace child, must belong to output parent current sublayers.
 * @note Validate membership, depopulate trace analysis scene before detaching, invalidate to
 *   trigger project dirty tracking, then deleteLater. Direct irreversible child-removal path
 *   without undo; never deletes output host. Trace layer/dataset internals assumed initialized, no
 *   null guard for trace->layer.
 */
void removeAnalysisSublayer(MapCanvas *canvas, openswmmvis::trace::TraceSublayer *trace)
{
    auto *output = trace ? qobject_cast<SWMMResultsLayer *>(trace->parent()) : nullptr;
    if (!canvas || !output || !canvas->layers().contains(output) ||
        !output->sublayers().contains(trace))
        return;
    // Its scene items hold a raw pointer to the analysis painter. Clear them
    // before detaching the child so neither repaint nor deletion can use it.
    trace->layer()->depopulateScene(canvas->mapScene());
    output->takeAnalysisSublayer(trace);
    trace->invalidate(); // Notify the owning project's existing dirty-state connection.
    trace->deleteLater();
}

/*! The menu text for a row's export entry (FEATURE_LAYER_ROLES_AND_FIELDS
 *  plan §8.2): what is written, so the entry reads differently per row.
 * @param[in] t Value export descriptor, kind/category/results flags only read.
 * @param[in] kindLabel Display object/category name inserted only for category-qualified SWMM
 *   export.
 * @return Translated target-specific menu text or generic Export fallback, no validity/layer
 *   lifetime check, dialog/file write or source mutation.
 */
QString exportActionText(const openswmmvis::ui::LayerExportTarget &t, const QString &kindLabel)
{
    using K = openswmmvis::ui::LayerExportTarget::Kind;
    switch (t.kind) {
    case K::SwmmObjects:
        if (t.category >= 0)
            return t.withResults ? LayerTreePanel::tr("Export %1 with results…").arg(kindLabel)
                                 : LayerTreePanel::tr("Export %1…").arg(kindLabel);
        return t.withResults ? LayerTreePanel::tr("Export with results…")
                             : LayerTreePanel::tr("SWMM objects…");
    case K::VectorLayer:
        return LayerTreePanel::tr("Export…");
    case K::Mesh:
        return LayerTreePanel::tr("Export mesh…");
    case K::Results2D:
        return LayerTreePanel::tr("Export 2D Results…");
    case K::Raster:
        return LayerTreePanel::tr("Export raster…");
    case K::None:
        break;
    }
    return LayerTreePanel::tr("Export…");
}

/** Takes a particle trace's release geometry row out of the trace; undo puts it back. */
class RemoveReleaseRowCommand final : public QUndoCommand
{
public:
    explicit RemoveReleaseRowCommand(openswmmvis::particles::ParticleTraceLayer *trace)
        : QUndoCommand(LayerTreePanel::tr("Remove release geometry")), m_trace(trace)
    {
    }
    void redo() override
    {
        if (m_trace)
            m_trace->setReleaseRemoved(true);
    }
    void undo() override
    {
        if (m_trace)
            m_trace->setReleaseRemoved(false);
    }

private:
    QPointer<openswmmvis::particles::ParticleTraceLayer> m_trace;
};

} // namespace

namespace
{

// Slice LTR-2026-05-30 — category bucketing now lives in
// layertreecategories.{h,cpp} so it can be unit-tested headlessly. The
// using-declarations below preserve the unqualified CatSwmm / categoryFor
// / categoryInfo names that the rest of this translation unit was written
// against, so the LayerTreeModel methods below need no edits.
using openswmmvis::ui::CategoryId;
using openswmmvis::ui::CategoryInfo;
using openswmmvis::ui::CatFeatureLayers;
using openswmmvis::ui::CatCount;

// Wrapper that keeps the qWarning() on unrecognized types — the extracted
// helper is headless and can't log, so the GUI-side wrapper emits the
// diagnostic before falling back to CatFeatureLayers.
/**
 * @param[in] t Concrete layer type mapped by extracted ordinal helper.
 * @return CategoryId, Feature Layers fallback for unknown. Warn for fallback types outside known
 *   feature family; mapping/log only, no source mutation.
 */
inline CategoryId categoryFor(OpenSWMMVisLayer::OpenSWMMVisLayerType t)
{
    const CategoryId id = openswmmvis::ui::categoryForLayerType(int(t));
    if (id == CatFeatureLayers && t != OpenSWMMVisLayer::SWMMVectorLayer &&
        t != OpenSWMMVisLayer::SWMMGISLayer && t != OpenSWMMVisLayer::SWMMFeatureLayer &&
        t != OpenSWMMVisLayer::SWMMSubProjectLayer && t != OpenSWMMVisLayer::SWMMAnnotationLayer) {
        qWarning() << "LayerTreeModel: unclassified layer type" << int(t)
                   << "— defaulting to Feature Layers";
    }
    return id;
}

/**
 * @param[in] id Raw integer cast to CategoryId without local validation.
 * @return Extracted helper metadata copy, invalid handling follows helper; no source
 *   query/mutation.
 */
inline CategoryInfo categoryInfo(int id)
{
    return openswmmvis::ui::categoryInfo(static_cast<CategoryId>(id));
}

// Slice LTR-2026-05-30 — sublayer-row icon dispatch. Two paths:
//   1. 1D output (FeatureSublayer) → per-SwmmCategory glyph matching the
//      kind icons already used elsewhere in the GUI.
//   2. 2D output (Mesh* / DepthColorRamp / Contour / Isoline / Velocity
//      / FlowArrow) → dispatch by ISublayer::Kind enum so we don't have
//      to include every concrete sublayer header here. The Kind enum is
//      already on ISublayer's public interface.
//
// All returned aliases are registered in resources/swmmvis.qrc; no new
// SVGs are introduced by this slice.
/**
 * @param[in] c SWMM spatial category, unsupported/sentinel uses generic Layers.
 * @return Static resource-alias literal, no ownership transfer/resource-existence validation or
 *   engine lookup.
 */
const char *iconAliasForSwmmCategory(OpenSWMMVis::SwmmCategory c)
{
    using namespace OpenSWMMVis;
    switch (c) {
    case CatJunctions:
        return ":/swmmvis/Junction";
    case CatOutfalls:
        return ":/swmmvis/Outfall";
    case CatStorage:
        return ":/swmmvis/Storage";
    case CatDividers:
        return ":/swmmvis/Divider";
    case CatConduits:
        return ":/swmmvis/Polyline";
    case CatPumps:
        return ":/swmmvis/Pump";
    case CatOrifices:
        return ":/swmmvis/Orifice";
    case CatWeirs:
        return ":/swmmvis/Weir";
    case CatOutlets:
        return ":/swmmvis/Outlet";
    case CatSubcatchments:
        return ":/swmmvis/Subcatchment";
    case CatRainGages:
        return ":/swmmvis/Rainfall";
    case NumCategories:
        break;
    }
    return ":/swmmvis/Layers";
}

/**
 * @param[in] s Optional borrowed sublayer, null generic Layers.
 * @param[in] parentLayer Optional borrowed host used for 1D FeatureSublayer category dispatch.
 * @return Resource alias: 1D feature category glyph, otherwise sublayer kind
 *   mesh/droplet/profile/move, generic fallback. No source write or resource-availability check.
 */
/**
 * @param[in] key 2D result variable key ("surface:Mesh2_face_depth", "derived:gw_theta_unsat_mean", ...).
 * @return Resource alias of the icon for what the variable measures; generic color ramp otherwise.
 */
QString iconAliasForResultKey(const QString &key)
{
    const QString k = key.section(QLatin1Char(':'), -1).toLower();
    const auto has = [&k](std::initializer_list<const char *> parts) {
        for (const char *part : parts)
            if (k.contains(QLatin1String(part)))
                return true;
        return false;
    };
    if (has({"temperature", "energy", "heat_capacity"}))
        return QStringLiteral(":/swmmvis/Thermometer");
    if (has({"conc", "species", "buildup", "layer_mass", "age_"}))
        return QStringLiteral(":/swmmvis/Concentration");
    if (has({"snow"}))
        return QStringLiteral(":/swmmvis/Snow");
    if (has({"rain"}))
        return QStringLiteral(":/swmmvis/Rainfall");
    if (has({"et_", "_et", "evapor"}))
        return QStringLiteral(":/swmmvis/Evaporation");
    if (has({"infil", "dunne", "reject"}))
        return QStringLiteral(":/swmmvis/Infiltration");
    if (has({"theta", "moisture"}))
        return QStringLiteral(":/swmmvis/SoilMoisture");
    if (has({"gw_qx", "gw_qy", "darcy", "gw_lateral"}))
        return QStringLiteral(":/swmmvis/GroundwaterFlow");
    if (has({"gw_"}))
        return QStringLiteral(":/swmmvis/GroundwaterTable");
    if (has({"continuity", "closure"}))
        return QStringLiteral(":/swmmvis/BalanceError");
    if (has({"eddy", "strain"}))
        return QStringLiteral(":/swmmvis/Turbulence");
    if (has({"mannings", "rough"}))
        return QStringLiteral(":/swmmvis/Roughness");
    if (has({"flux", "exchange", "net_source", "seepage", "recharge", "coupling"}))
        return QStringLiteral(":/swmmvis/Exchange");
    if (has({"depth"}))
        return QStringLiteral(":/swmmvis/DepthFill");
    if (has({"head", "wse", "water_surface", "stage"}))
        return QStringLiteral(":/swmmvis/WaterSurface");
    if (has({"velocity", "speed", "_vx", "_vy"}))
        return QStringLiteral(":/swmmvis/VelocityMagnitude");
    if (k.endsWith(QLatin1String("_z")) || has({"elev"}))
        return QStringLiteral(":/swmmvis/MeshTerrain");
    return QStringLiteral(":/swmmvis/ResultRamp");
}

/**
 * @param[in] s Optional borrowed sublayer, null generic Layers.
 * @param[in] parentLayer Optional borrowed host used for 1D FeatureSublayer category dispatch.
 * @return Resource alias: 1D feature category glyph; for 2D mesh and output layers the icon of
 *   what the row draws (terrain, edges, vertices, boundary conditions, couplings, contours of
 *   elevation or depth, vectors, streaks, and per-variable icons for result rows); generic
 *   fallback. No source write or resource-availability check.
 */
QString iconAliasForSublayer(const OpenSWMM::Render::ISublayer *s, OpenSWMMVisLayer *parentLayer)
{
    if (!s)
        return QStringLiteral(":/swmmvis/Layers");

    // 1D path: FeatureSublayer carries its SwmmCategory, which maps to
    // the same glyph used by the SWMM model layer's kind rows.
    if (parentLayer && parentLayer->layerType() == OpenSWMMVisLayer::SWMMResultsLayer) {
        if (auto *fs = qobject_cast<const OpenSWMM::Render::FeatureSublayer *>(s))
            return QString::fromLatin1(iconAliasForSwmmCategory(fs->category()));
    }

    // 2D mesh instance and 2D output rows: by what the row draws. Several of
    // these share an ISublayer::Kind (a mesh fill and a coupled-cell fill are
    // both FillKind), so the class decides, then the variable for result rows.
    using namespace OpenSWMM::Render;
    if (auto *scalar = qobject_cast<const ResultScalarSublayer *>(s))
        return iconAliasForResultKey(scalar->variableKey());
    if (auto *vector = qobject_cast<const ResultVectorSublayer *>(s)) {
        const QString key = vector->vectorKey().toLower();
        return key.contains(QLatin1String("gw")) || key.contains(QLatin1String("darcy"))
                   ? QStringLiteral(":/swmmvis/GroundwaterFlow")
                   : QStringLiteral(":/swmmvis/VelocityVectors");
    }
    const auto elevation = [](const QString &attribute) {
        return attribute.compare(QLatin1String("elevation"), Qt::CaseInsensitive) == 0;
    };
    if (auto *bands = qobject_cast<const ContourBandSublayer *>(s))
        return elevation(bands->bandStyle() ? bands->bandStyle()->attribute() : QString())
                   ? QStringLiteral(":/swmmvis/ElevationBands")
                   : QStringLiteral(":/swmmvis/DepthBands");
    if (auto *lines = qobject_cast<const IsolineSublayer *>(s))
        return elevation(lines->isolineStyle() ? lines->isolineStyle()->attribute() : QString())
                   ? QStringLiteral(":/swmmvis/ElevationIsolines")
                   : QStringLiteral(":/swmmvis/DepthIsolines");
    // The remaining classes by name (no header needed for an icon choice).
    static const QHash<QByteArray, QString> byClass{
        {"OpenSWMM::Render::MeshFillSublayer", QStringLiteral(":/swmmvis/MeshTerrain")},
        {"OpenSWMM::Render::MeshEdgeSublayer", QStringLiteral(":/swmmvis/MeshEdges")},
        {"OpenSWMM::Render::MeshNodeSublayer", QStringLiteral(":/swmmvis/MeshVertices")},
        {"OpenSWMM::Render::MeshBcSublayer", QStringLiteral(":/swmmvis/MeshBoundary")},
        {"OpenSWMM::Render::CoupledNodeSublayer", QStringLiteral(":/swmmvis/CoupledNodes")},
        {"OpenSWMM::Render::CoupledCellSublayer", QStringLiteral(":/swmmvis/CoupledCells")},
        {"OpenSWMM::Render::GroundwaterMarkerSublayer",
         QStringLiteral(":/swmmvis/GroundwaterWell")},
        {"OpenSWMM::Render::DepthColorRampSublayer", QStringLiteral(":/swmmvis/DepthFill")},
        {"OpenSWMM::Render::CellDepthFillSublayer", QStringLiteral(":/swmmvis/DepthFill")},
        {"OpenSWMM::Render::SmoothDepthFillSublayer", QStringLiteral(":/swmmvis/DepthFill")},
        {"OpenSWMM::Render::VelocityVectorSublayer", QStringLiteral(":/swmmvis/VelocityVectors")},
        {"OpenSWMM::Render::FlowArrowSublayer", QStringLiteral(":/swmmvis/FlowArrows")},
        {"OpenSWMM::Render::FlowStreakSublayer", QStringLiteral(":/swmmvis/FlowStreaks")},
        {"OpenSWMM::Render::WaterSurfaceSublayer", QStringLiteral(":/swmmvis/WaterSurface")},
        {"OpenSWMM::Render::SurchargeSublayer", QStringLiteral(":/swmmvis/SurchargeCone")},
        {"OpenSWMM::Render::PipeFullnessSublayer", QStringLiteral(":/swmmvis/PipeFullness")},
    };
    if (const auto it = byClass.constFind(QByteArray(s->metaObject()->className()));
        it != byClass.cend())
        return it.value();

    // Anything else: by Kind, as before.
    using K = ISublayer::Kind;
    switch (s->kind()) {
    case K::ColorRampFillKind:
        return QStringLiteral(":/swmmvis/ResultRamp");
    case K::IsolineKind:
        return QStringLiteral(":/swmmvis/DepthIsolines");
    case K::ContourBandKind:
        return QStringLiteral(":/swmmvis/DepthBands");
    case K::VectorGlyphKind:
    case K::ArrowKind:
        return QStringLiteral(":/swmmvis/VelocityVectors");
    case K::FillKind:
    case K::LineKind:
    case K::MarkerKind:
        return QStringLiteral(":/swmmvis/CreateMesh");
    }
    return QStringLiteral(":/swmmvis/Layers");
}

/** @return The themed icon (glyph gray follows the theme) for a ":/swmmvis/" resource path. */
QIcon themedSublayerIcon(const QString &resource)
{
    const QString prefix = QStringLiteral(":/swmmvis/");
    if (resource.startsWith(prefix)) {
        const QIcon themed = openswmmvis::ui::IconFactory::icon(resource.mid(prefix.size()));
        if (!themed.isNull())
            return themed;
    }
    return QIcon(resource);
}

/** @return Why a 1D or 2D results layer is out of date (plan D9), or empty. */
QString staleResultsReason(const OpenSWMMVisLayer *layer)
{
    if (const auto *run = qobject_cast<const SWMMResultsLayer *>(layer))
        return run->staleReason();
    if (const auto *run2d = qobject_cast<const SWMM2DResultsLayer *>(layer))
        return run2d->staleReason();
    return {};
}

// ---------------------------------------------------------------------------
// LayerOpacityDelegate — inline opacity editor for col 1 of the layer tree.
//
// The model exposes opacity in two roles:
//   DisplayRole / EditRole : "75 %"   (string, human-readable)
//   UserRole               : 0.75     (qreal in 0..1)
//
// We edit through a QSpinBox seeded from UserRole, and write back the percent
// integer via EditRole — the model's setData() already parses both forms
// (see "remove('%').trimmed().toDouble" at line ~810) so no model contract
// changes.  paint() draws a thin horizontal opacity bar behind the percent
// text for at-a-glance feedback.
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// 3D globe viewer P3 (design spec section 7) — column 0 paints the name as before and, on the
// document's active terrain row, a small "terrain" tag at the right: 10.5 pt, 15 high, padding
// 0 6, radius 8, a 1 px border and text in the overlay `flag` color. The name elides before it.
// ---------------------------------------------------------------------------
class LayerNameDelegate : public QStyledItemDelegate
{
public:
    using IsActiveTerrain = std::function<bool(const QModelIndex &)>;

    LayerNameDelegate(IsActiveTerrain isActiveTerrain, QObject *parent)
        : QStyledItemDelegate(parent), m_isActiveTerrain(std::move(isActiveTerrain))
    {
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        if (!m_isActiveTerrain || !m_isActiveTerrain(index)) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        constexpr int kTagHeight = 15;
        constexpr int kTagPadding = 6;
        constexpr int kTagGap = 6;
        constexpr double kTagRadius = 7.5;
        const QString tag = QCoreApplication::translate("LayerTreePanel", "terrain");
        QFont font = option.font;
        font.setPointSizeF(10.5);
        const QFontMetrics metrics(font);
        const int tagWidth = metrics.horizontalAdvance(tag) + 2 * kTagPadding;
        // The whole cell's background and selection, then the name in the room left of the tag.
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);
        const QWidget *widget = opt.widget;
        QStyle *style = widget ? widget->style() : QApplication::style();
        style->drawPrimitive(QStyle::PE_PanelItemViewItem, &opt, painter, widget);
        QStyleOptionViewItem narrow = option;
        narrow.rect.setRight(option.rect.right() - tagWidth - kTagGap);
        QStyledItemDelegate::paint(painter, narrow, index);

        const QColor flag = openswmmvis::ui::OverlayColors::current().flag;
        const QRect tagRect(option.rect.right() + 1 - kTagGap - tagWidth,
                            option.rect.center().y() - kTagHeight / 2, tagWidth, kTagHeight);
        painter->save();
        painter->setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        painter->setPen(QPen(flag, 1.0));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(QRectF(tagRect).adjusted(0.5, 0.5, -0.5, -0.5), kTagRadius,
                                 kTagRadius);
        painter->setFont(font);
        painter->drawText(tagRect, Qt::AlignCenter, tag);
        painter->restore();
    }

private:
    IsActiveTerrain m_isActiveTerrain;
};

class LayerOpacityDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    /**
     * @param[in] parent Optional QWidget owner of new spin editor.
     * @param[in] index Current view index, only opacity column 1 creates editor.
     * @return New QSpinBox 0..100 with percent suffix, no frame/keyboard tracking, otherwise null.
     *   Style option intentionally unnamed/unused. No model value read or write until
     *   hydration/commit.
     */
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem & /*opt*/,
                          const QModelIndex &index) const override
    {
        if (index.column() != 1)
            return nullptr;
        auto *sb = new QSpinBox(parent);
        sb->setRange(0, 100);
        sb->setSuffix(QStringLiteral(" %"));
        sb->setFrame(false);
        sb->setKeyboardTracking(false);
        return sb;
    }

    /**
     * @param[in] editor Borrowed QSpinBox, null/wrong widget ignored.
     * @param[in] index Current cell UserRole expected raw 0..1 fraction; invalid data converts 0.
     * @note Round fraction*100 and bound 0..100 before spin value. Sublayer model currently lacks
     *   UserRole, therefore seeds 0; no source write or attempt to use EditRole fallback.
     */
    void setEditorData(QWidget *editor, const QModelIndex &index) const override
    {
        if (auto *sb = qobject_cast<QSpinBox *>(editor)) {
            const double op01 = index.data(Qt::UserRole).toDouble();
            sb->setValue(qBound(0, qRound(op01 * 100.0), 100));
        }
    }

    /**
     * @param[in] editor Borrowed QSpinBox, null/wrong widget ignored.
     * @param[in] model Required mutable destination when matching spin supplied, no null guard.
     * @param[in] index Current destination forwarded unchanged.
     * @note Submit integer percent through EditRole, ignore model return. No editor interpretation,
     *   own undo/history, engine save or ownership transfer.
     */
    void setModelData(QWidget *editor, QAbstractItemModel *model,
                      const QModelIndex &index) const override
    {
        if (auto *sb = qobject_cast<QSpinBox *>(editor)) {
            model->setData(index, sb->value(), Qt::EditRole);
        }
    }

    // No custom paint() — the opacity column shows just the model's
    // DisplayRole text ("N %"). The progress-bar decoration was removed at
    // user request (distracting). Editing still uses the spinbox editor above.
};

} // anonymous

// ===========================================================================
// LayerTreeModel
// ===========================================================================

LayerTreeModel::LayerTreeModel(MapCanvas *canvas, QObject *parent)
    : QAbstractItemModel(parent), m_canvas(nullptr)
{
    // Slice LTR-2026-09-19: the category order used to be a global
    // QSettings preference cached here (layerTree/categoryDisplayOrder).
    // It is now per project and owned by the canvas — see
    // MapCanvas::layerGroupOrder(); this model only derives its rows from
    // the canvas stack.
    setCanvas(canvas);
}

LayerTreeModel::~LayerTreeModel() = default;

void LayerTreeModel::setCanvas(MapCanvas *canvas)
{
    // A null → null call still resets: when the bound canvas died under us
    // the QPointer is already null but the rows still name its layers.
    if (m_canvas == canvas && canvas)
        return;

    beginResetModel();

    // Null when the old canvas was destroyed — nothing to disconnect from
    // (Qt clears QPointers before destroyed() fires).
    if (m_canvas)
        QObject::disconnect(m_canvas, nullptr, this, nullptr);

    m_canvas = canvas;

    if (m_canvas) {
        connect(m_canvas, &MapCanvas::layerAdded, this, &LayerTreeModel::onLayerAdded);
        connect(m_canvas, &MapCanvas::layerRemoved, this, &LayerTreeModel::onLayerRemoved);
        connect(m_canvas, &MapCanvas::layerOrderChanged, this,
                &LayerTreeModel::onLayerOrderChanged);
        connect(m_canvas, &MapCanvas::sublayerOrderChanged, this,
                &LayerTreeModel::onSublayerOrderChanged);
        // Backstop for any teardown path that never rebinds us first: drop
        // the rows before their layer pointers dangle.
        connect(m_canvas, &QObject::destroyed, this, [this]() { setCanvas(nullptr); });
    }

    rebuildCategories();
    endResetModel();
}

MapCanvas *LayerTreeModel::canvas() const
{
    return m_canvas.data();
}

void LayerTreeModel::rebuildCategories()
{
    m_categories.clear();
    m_layerToCategory.clear();
    m_seriesRows.clear();
    m_seriesRowPtrs.clear();
    if (!m_canvas) {
        // No canvas, no rows: the kind and sublayer rows go too, or a lookup such as
        // indexForSublayer (the panel restoring its current row) still finds the old canvas's.
        rebuildKindRows();
        rebuildSublayerRows();
        return;
    }

    // Bucket layers by category id, preserving canvas-stack-top-first order,
    // and remember the order in which categories first appear walking the
    // stack from the top. That first-appearance order IS the tree order:
    // the canvas keeps the stack grouped (MapCanvas::addLayer /
    // LayerTreeModel::reorderCategory), so deriving the sequence from the
    // stack — rather than from a cached preference — guarantees the tree
    // matches paint order after every reorder, undo and redo.
    QVector<QVector<OpenSWMMVisLayer *>> buckets(CatCount);
    QVector<int> appearance;
    for (int displayRow = 0; displayRow < m_canvas->layerCount(); ++displayRow) {
        const int canvasIdx = m_canvas->layerCount() - 1 - displayRow;
        OpenSWMMVisLayer *layer = m_canvas->layerAt(canvasIdx);
        if (!layer)
            continue;
        const int catId = categoryFor(layer->layerType());
        if (buckets[catId].isEmpty())
            appearance.append(catId);
        buckets[catId].append(layer);
    }

    for (int catId : appearance) {
        const CategoryInfo info = categoryInfo(catId);
        Category c;
        c.id = catId;
        c.name = QString::fromLatin1(info.name);
        c.iconAlias = QString::fromLatin1(info.iconAlias);
        c.layers = buckets[catId];
        const int catRow = m_categories.size();
        for (OpenSWMMVisLayer *layer : c.layers)
            m_layerToCategory.insert(layer, catRow);
        m_categories.append(std::move(c));
    }

    // VS.8 — refresh the layer's tree row (visibility checkbox + opacity
    // column) when its opacity / visibility / name changes from OUTSIDE the
    // tree (e.g. the layer-properties Rendering tab, or a programmatic
    // edit). onLayerDataChanged() emits dataChanged for the full row.
    // Disconnect-then-connect keeps repeated rebuilds idempotent; the
    // nullptr-slot disconnect only drops connections whose receiver is this
    // model, leaving the MapCanvas/legend connections intact.
    for (auto it = m_layerToCategory.constBegin(); it != m_layerToCategory.constEnd(); ++it) {
        OpenSWMMVisLayer *layer = it.key();
        if (!layer)
            continue;
        if (auto *collection = qobject_cast<TimeSeriesLayer *>(layer)) {
            disconnect(collection, &TimeSeriesLayer::seriesSelectionChanged, this, nullptr);
            connect(collection, &TimeSeriesLayer::seriesSelectionChanged, this,
                [this, collection](const QStringList &ids) {
                    if (m_layerToCategory.contains(collection)) emit collectionSelectionChanged(collection, ids);
                });
        }
        QObject::disconnect(layer, &OpenSWMMVisLayer::opacityChanged, this, nullptr);
        QObject::disconnect(layer, &OpenSWMMVisLayer::visibilityChanged, this, nullptr);
        QObject::disconnect(layer, &OpenSWMMVisLayer::nameChanged, this, nullptr);
        QObject::disconnect(layer, &OpenSWMMVisLayer::childrenChanged, this, nullptr);
        QObject::connect(layer, &OpenSWMMVisLayer::childrenChanged, this,
                         &LayerTreeModel::notifyHostSubOrderChanged);
        QObject::connect(layer, &OpenSWMMVisLayer::opacityChanged, this,
                         [this, layer]() { onLayerDataChanged(layer); });
        QObject::connect(layer, &OpenSWMMVisLayer::visibilityChanged, this,
                         [this, layer]() { onLayerDataChanged(layer); });
        QObject::connect(layer, &OpenSWMMVisLayer::nameChanged, this,
                         [this, layer]() { onLayerDataChanged(layer); });
        if (auto *run = qobject_cast<SWMMResultsLayer *>(layer)) {
            QObject::disconnect(run, &SWMMResultsLayer::staleReasonChanged, this, nullptr);
            QObject::connect(run, &SWMMResultsLayer::staleReasonChanged, this,
                             [this, layer]() { onLayerDataChanged(layer); });
        } else if (auto *run2d = qobject_cast<SWMM2DResultsLayer *>(layer)) {
            QObject::disconnect(run2d, &SWMM2DResultsLayer::staleReasonChanged, this, nullptr);
            QObject::connect(run2d, &SWMM2DResultsLayer::staleReasonChanged, this,
                             [this, layer]() { onLayerDataChanged(layer); });
        }
    }

    // Slice BI-MK.LT — populate kind sub-rows for any SWMMModelLayer in tree.
    rebuildKindRows();

    // Populate sublayer sub-rows for every ISublayerHost layer that doesn't
    // already carry kind rows — currently SWMMResultsLayer, SWMM2DResultsLayer,
    // and SWMM2DMeshLayer. The kind-vs-sublayer mutual exclusion still skips
    // SWMMModelLayer here (kinds take over its sub-row surface).
    rebuildSublayerRows();
}

int LayerTreeModel::categoryOf(OpenSWMMVisLayer *layer) const
{
    return m_layerToCategory.value(layer, -1);
}

// Slice BI-MK.LT — populate m_kindRowStorage for every SWMMModelLayer that
// currently appears in m_categories. Called by rebuildCategories whenever
// the layer stack changes. The KindRow addresses inside the std::array
// stay stable for the model's lifetime (no reallocation since the array
// is fixed-size and the QHash node is allocated on insert).
void LayerTreeModel::rebuildKindRows()
{
    m_kindRowStorage.clear();
    m_kindRowPtrSet.clear();
    for (const Category &cat : m_categories) {
        for (OpenSWMMVisLayer *layer : cat.layers) {
            // Slice BI-MK.LT — SWMMModelLayer carries 11 kind sub-rows for
            // per-kind static-attribute styling.
            //
            // Slice S3-2026-05-25 (RENDERING_OUTPUT_SUBLAYERS_PLAN.md, user
            // direction): SWMMResultsLayer NO LONGER gets kind rows. Its
            // sublayer host (S2.4) is the user-facing toggle/style surface
            // — toggling Conduit lines / Conduit arrows / Node markers /
            // Subcatchment fill must be possible from the layer tree. The
            // sublayer-row scheme in rebuildSublayerRows() takes over here.
            // The per-kind override slots (OUT.3) remain available
            // programmatically and via the future MapSymbologyDialog; they
            // are no longer exposed as tree rows.
            auto *modelLayer = qobject_cast<SWMMModelLayer *>(layer);
            if (!modelLayer)
                continue;
            auto &arr = m_kindRowStorage[layer];
            for (int k = 0; k < kKindsPerSwmmModelLayer; ++k) {
                arr[k].layer = layer;
                arr[k].kindOrdinal = k;
                m_kindRowPtrSet.insert(static_cast<const void *>(&arr[k]));
            }
            // Slice MVC.1 — refresh kind-row icons + labels when the
            // layer's renderer is swapped from outside the tree (the
            // SymbologyDialog, a "Reset Kind" command, or an undo step).
            // Qt 6 asserts on Qt::UniqueConnection with non-PMF slots, so
            // disconnect first to keep repeated rebuilds idempotent.
            if (modelLayer) {
                QObject::disconnect(modelLayer, &SWMMModelLayer::rendererChanged, this, nullptr);
                QObject::connect(
                    modelLayer, &SWMMModelLayer::rendererChanged, this, [this, layer]() {
                        const QModelIndex top =
                            createIndex(0, 0, const_cast<void *>(static_cast<const void *>(layer)));
                        const QModelIndex bottom =
                            createIndex(kKindsPerSwmmModelLayer - 1, columnCount() - 1,
                                        const_cast<void *>(static_cast<const void *>(layer)));
                        emit dataChanged(top, bottom);
                    });
                // Adds / deletes change the per-kind element counts shown
                // in the "<Kind> (count)" labels — without this the labels
                // only repainted on the next incidental viewport update.
                QObject::disconnect(modelLayer, &SWMMModelLayer::geometryChanged, this, nullptr);
                QObject::connect(
                    modelLayer, &SWMMModelLayer::geometryChanged, this, [this, layer]() {
                        const QModelIndex top =
                            createIndex(0, 0, const_cast<void *>(static_cast<const void *>(layer)));
                        const QModelIndex bottom =
                            createIndex(kKindsPerSwmmModelLayer - 1, columnCount() - 1,
                                        const_cast<void *>(static_cast<const void *>(layer)));
                        emit dataChanged(top, bottom);
                    });
            }
            // (Removed 2026-05-25): the resultsLayer kind-row branch is
            // dropped per the user-direction comment above. SWMMResultsLayer
            // now exposes its 4-element sublayer mix via the sublayer-row
            // path; per-kind styling overrides on output results are still
            // accessible through SWMMResultsLayer::setKindRenderer() but no
            // longer appear as tree rows.
        }
    }
}

// Sublayer rows are exposed for every ISublayerHost layer so users can
// toggle visibility and edit opacity per-sublayer inline (depth ramp,
// velocity vectors, contours, mesh fill / edges / nodes, per-category
// result paint, …) without opening a styling dialog. The Rule List
// remains the primary styling surface for richer edits.
//
// Mutual exclusion with kind-rows is preserved: layers carrying kind
// rows (today only SWMMModelLayer) are skipped here, matching the
// "kind-vs-sublayer interaction" contract documented in
// rebuildKindRows().
void LayerTreeModel::rebuildSublayerRows()
{
    m_sublayerRowStorage.clear();
    m_sublayerRowPtrSet.clear();
    m_sublayerGroupStorage.clear();
    m_sublayerGroupPtrSet.clear();
    m_displayRowStorage.clear();
    m_displayRowPtrSet.clear();

    for (const Category &cat : m_categories) {
        for (OpenSWMMVisLayer *layer : cat.layers) {
            // Skip layers that already carry kind sub-rows (SWMMModelLayer),
            // preserving the mutual-exclusion contract.
            if (m_kindRowStorage.contains(layer))
                continue;

            // Every ISublayerHost contributes inline sublayer rows. The
            // LayerOpacityDelegate + generic model paths handle any
            // ISublayer uniformly, so no per-type wiring is required.
            auto *host = dynamic_cast<OpenSWMM::Render::ISublayerHost *>(layer);
            if (!host)
                continue;

            const QList<OpenSWMM::Render::ISublayer *> subs = host->sublayers();
            if (subs.isEmpty())
                continue;

            // Display order = TOP-of-paint-stack first, matching how the
            // tree shows top-of-canvas first for categories and layers.
            // ISublayerHost::sublayers() returns paint order (bottom-up),
            // so we reverse. Rows the host puts under a heading follow the
            // ungrouped rows, one contiguous slice per non-empty heading.
            const QStringList groups = host->sublayerGroups();
            auto &storage = m_sublayerRowStorage[layer];
            storage.reserve(subs.size());
            std::vector<SublayerGroupRow> headings;
            headings.reserve(size_t(groups.size()));
            for (int g = -1; g < groups.size(); ++g) {
                const int first = int(storage.size());
                for (int i = subs.size() - 1; i >= 0; --i) {
                    // Unlisted sublayers are internal passes another row presents.
                    if (!subs[i] || !host->sublayerListed(subs[i]))
                        continue;
                    const int group = host->sublayerGroup(subs[i]);
                    if ((group >= 0 && group < groups.size() ? group : -1) != g)
                        continue;
                    SublayerRow row;
                    row.layer = layer;
                    row.sublayer = subs[i];
                    row.group = g < 0 ? -1 : int(headings.size());
                    storage.push_back(row);
                    m_sublayerRowPtrSet.insert(static_cast<const void *>(&storage.back()));
                }
                if (g >= 0 && int(storage.size()) > first)
                    headings.push_back({layer, groups[g], first, int(storage.size()) - first});
            }
            if (!headings.empty()) {
                auto &stored = m_sublayerGroupStorage[layer];
                stored = std::move(headings);
                for (const auto &heading : stored)
                    m_sublayerGroupPtrSet.insert(static_cast<const void *>(&heading));
            }
            // R36b: a result row's displays, each its style's toggle and the style panel's tab
            // that edits it (the rows' storage is final here, so their addresses are).
            for (const SublayerRow &row : storage) {
                struct Display {
                    const char *property;
                    QString label;
                    const char *page;
                };
                std::vector<Display> displays;
                if (qobject_cast<OpenSWMM::Render::ResultScalarSublayer *>(row.sublayer))
                    displays = {
                        {"cellFill", tr("Fill"), "resultFillTab"},
                        {"filledContours", tr("Filled contours"), "resultFilledContoursTab"},
                        {"isolines", tr("Contour lines"), "resultContourLinesTab"},
                        {"cellLabels", tr("Labels"), "resultLabelsTab"}};
                else if (qobject_cast<OpenSWMM::Render::ResultVectorSublayer *>(row.sublayer))
                    displays = {{"arrows", tr("Arrows"), "resultArrowsTab"},
                                {"streaks", tr("Streaks"), "resultStreaksTab"}};
                if (displays.empty())
                    continue;
                auto &rows = m_displayRowStorage[&row];
                rows.reserve(displays.size());
                for (const Display &display : displays) {
                    rows.push_back({&row, display.property, display.label, display.page});
                    m_displayRowPtrSet.insert(static_cast<const void *>(&rows.back()));
                }
            }

            // Live update: re-emit dataChanged when any sublayer of this
            // host invalidates (style edit, opacity change, animation tick).
            // Disconnect-then-connect keeps repeated rebuilds idempotent
            // (Qt 6 asserts on UniqueConnection with non-PMF slots).
            for (auto *sub : subs) {
                if (!sub)
                    continue;
                QObject::disconnect(sub, &OpenSWMM::Render::ISublayer::invalidated, this, nullptr);
                QObject::connect(
                    sub, &OpenSWMM::Render::ISublayer::invalidated, this, [this, layer]() {
                        const int catIdx = m_layerToCategory.value(layer, -1);
                        if (catIdx < 0)
                            return;
                        const int layerRow = m_categories[catIdx].layers.indexOf(layer);
                        if (layerRow < 0)
                            return;
                        const QModelIndex catIndex =
                            createIndex(catIdx, 0, static_cast<void *>(nullptr));
                        const QModelIndex layerIdx = index(layerRow, 0, catIndex);
                        const int rows = rowCount(layerIdx);
                        if (rows <= 0)
                            return;
                        const QModelIndex top = index(0, 0, layerIdx);
                        const QModelIndex bottom = index(rows - 1, columnCount() - 1, layerIdx);
                        emit dataChanged(top, bottom); // includes the headings' tri-state
                        // Rows nested under the headings (the last rows of the layer).
                        const auto headings = m_sublayerGroupStorage.constFind(layer);
                        const int count = headings == m_sublayerGroupStorage.constEnd()
                                              ? 0
                                              : int(headings.value().size());
                        for (int h = rows - count; h < rows; ++h) {
                            const QModelIndex heading = index(h, 0, layerIdx);
                            const int n = rowCount(heading);
                            if (n > 0)
                                emit dataChanged(index(0, 0, heading),
                                                 index(n - 1, columnCount() - 1, heading));
                        }
                        // R36b: the display rows under the result rows (their toggles).
                        const auto sublayerRows = m_sublayerRowStorage.constFind(layer);
                        if (sublayerRows == m_sublayerRowStorage.constEnd())
                            return;
                        for (const SublayerRow &row : sublayerRows.value()) {
                            const auto *displays = displayRowsOf(&row);
                            const QModelIndex parent =
                                displays ? indexForSublayerRow(&row) : QModelIndex();
                            if (parent.isValid())
                                emit dataChanged(
                                    index(0, 0, parent),
                                    index(int(displays->size()) - 1, columnCount() - 1, parent));
                        }
                    });
            }
        }
    }
}

int LayerTreeModel::ungroupedSublayerCount(OpenSWMMVisLayer *layer) const
{
    const auto rows = m_sublayerRowStorage.constFind(layer);
    if (rows == m_sublayerRowStorage.constEnd())
        return 0;
    const auto headings = m_sublayerGroupStorage.constFind(layer);
    return headings == m_sublayerGroupStorage.constEnd() ? int(rows.value().size())
                                                         : headings.value().front().first;
}

// Helper: find the row index of a SublayerRow within its parent layer's
// vector. Used by the live-update lambda in rebuildSublayerRows() to
// build a QModelIndex when a sublayer fires invalidated().
int LayerTreeModel::sublayerRowIndex(const void *p) const
{
    if (!p)
        return -1;
    const auto *row = static_cast<const SublayerRow *>(p);
    auto it = m_sublayerRowStorage.constFind(row->layer);
    if (it == m_sublayerRowStorage.constEnd())
        return -1;
    const auto &vec = it.value();
    for (size_t i = 0; i < vec.size(); ++i)
        if (&vec[i] == row)
            return static_cast<int>(i);
    return -1;
}

const std::vector<LayerTreeModel::DisplayRow> *LayerTreeModel::displayRowsOf(const void *row) const
{
    const auto it = m_displayRowStorage.constFind(static_cast<const SublayerRow *>(row));
    return it == m_displayRowStorage.constEnd() ? nullptr : &it.value();
}

QModelIndex LayerTreeModel::indexForSublayerRow(const SublayerRow *row) const
{
    const int i = sublayerRowIndex(row);
    if (i < 0)
        return {};
    int r = i;
    if (row->group >= 0) {
        const auto headings = m_sublayerGroupStorage.constFind(row->layer);
        if (headings == m_sublayerGroupStorage.constEnd() ||
            row->group >= int(headings.value().size()))
            return {};
        r = i - headings.value()[size_t(row->group)].first;
    }
    return createIndex(r, 0, const_cast<void *>(static_cast<const void *>(row)));
}

// ---------------------------------------------------------------------------
// QAbstractItemModel interface
// ---------------------------------------------------------------------------

QModelIndex LayerTreeModel::index(int row, int column, const QModelIndex &parent) const
{
    if (!hasIndex(row, column, parent))
        return {};

    if (!parent.isValid()) {
        // Top-level: a category row. internalPointer == nullptr distinguishes
        // categories from layers.
        return createIndex(row, column, static_cast<void *>(nullptr));
    }

    if (parent.internalPointer() == nullptr) {
        // Parent is a category row → layer row.
        const int catIdx = parent.row();
        if (catIdx < 0 || catIdx >= m_categories.size())
            return {};
        if (row < 0 || row >= m_categories[catIdx].layers.size())
            return {};
        return createIndex(row, column, m_categories[catIdx].layers[row]);
    }

    // Parent is a sublayer heading → its slice of the host's sublayer rows.
    if (m_sublayerGroupPtrSet.contains(parent.internalPointer())) {
        const auto *heading = static_cast<const SublayerGroupRow *>(parent.internalPointer());
        const auto rows = m_sublayerRowStorage.constFind(heading->layer);
        if (rows == m_sublayerRowStorage.constEnd() || row < 0 || row >= heading->count)
            return {};
        return createIndex(row, column,
                           const_cast<void *>(static_cast<const void *>(
                               &rows.value()[size_t(heading->first + row)])));
    }

    // Parent is a result row → its display rows (R36b); a display row has none.
    if (m_sublayerRowPtrSet.contains(parent.internalPointer())) {
        const auto *displays = displayRowsOf(parent.internalPointer());
        if (!displays || row < 0 || row >= int(displays->size()))
            return {};
        return createIndex(
            row, column, const_cast<void *>(static_cast<const void *>(&(*displays)[size_t(row)])));
    }
    if (m_displayRowPtrSet.contains(parent.internalPointer()))
        return {};

    // Parent is a layer row → check whether this layer has kind sub-rows
    // (SWMMModelLayer does, others don't). If so, return a kind-row index
    // whose internalPointer is the stable address of the per-kind sentinel.
    auto *parentLayer = static_cast<OpenSWMMVisLayer *>(parent.internalPointer());
    const auto seriesIt = m_seriesRows.find(parentLayer);
    if (seriesIt != m_seriesRows.end()) {
        if (row < 0 || row >= int(seriesIt->second.size())) return {};
        return createIndex(row, column, seriesIt->second[row].get());
    }
    auto it = m_kindRowStorage.constFind(parentLayer);
    if (it != m_kindRowStorage.constEnd()) {
        if (row < 0 || row >= kKindsPerSwmmModelLayer)
            return {};
        return createIndex(row, column,
                           const_cast<void *>(static_cast<const void *>(&it.value()[row])));
    }
    // Slice S3 — fall back to sublayer rows for sublayer-host layers that
    // aren't kind-row eligible (today: SWMM2DResultsLayer).
    // Ungrouped sublayer rows first, then the host's heading rows.
    auto subIt = m_sublayerRowStorage.constFind(parentLayer);
    if (subIt != m_sublayerRowStorage.constEnd()) {
        const auto &vec = subIt.value();
        const int ungrouped = ungroupedSublayerCount(parentLayer);
        if (row >= 0 && row < ungrouped)
            return createIndex(row, column,
                               const_cast<void *>(static_cast<const void *>(&vec[row])));
        const auto headings = m_sublayerGroupStorage.constFind(parentLayer);
        if (headings != m_sublayerGroupStorage.constEnd() && row >= ungrouped &&
            row - ungrouped < int(headings.value().size()))
            return createIndex(row, column,
                               const_cast<void *>(static_cast<const void *>(
                                   &headings.value()[size_t(row - ungrouped)])));
        return {};
    }
    return {};
}

QModelIndex LayerTreeModel::parent(const QModelIndex &child) const
{
    if (!child.isValid())
        return {};

    void *p = child.internalPointer();
    if (!p)
        return {}; // child is a category — no parent

    if (m_seriesRowPtrs.contains(p)) return indexForLayer(static_cast<SeriesRow *>(p)->layer);

    // R36b — display row: parent is its result row.
    if (m_displayRowPtrSet.contains(p))
        return indexForSublayerRow(static_cast<const DisplayRow *>(p)->row);

    // Slice BI-MK.LT — kind row: parent is the layer row.
    if (m_kindRowPtrSet.contains(p)) {
        const KindRow *kr = static_cast<const KindRow *>(p);
        OpenSWMMVisLayer *parentLayer = kr->layer;
        const int catIdx = m_layerToCategory.value(parentLayer, -1);
        if (catIdx < 0)
            return {};
        const int layerRow = m_categories[catIdx].layers.indexOf(parentLayer);
        if (layerRow < 0)
            return {};
        return createIndex(layerRow, 0, parentLayer);
    }

    // Heading row: parent is the layer row.
    if (m_sublayerGroupPtrSet.contains(p))
        return indexForLayer(static_cast<const SublayerGroupRow *>(p)->layer);

    // Slice S3 — sublayer row: parent is its heading, else the layer row.
    if (m_sublayerRowPtrSet.contains(p)) {
        const SublayerRow *sr = static_cast<const SublayerRow *>(p);
        OpenSWMMVisLayer *parentLayer = sr->layer;
        if (sr->group >= 0) {
            const auto headings = m_sublayerGroupStorage.constFind(parentLayer);
            if (headings == m_sublayerGroupStorage.constEnd() ||
                sr->group >= int(headings.value().size()))
                return {};
            return createIndex(ungroupedSublayerCount(parentLayer) + sr->group, 0,
                               const_cast<void *>(static_cast<const void *>(
                                   &headings.value()[size_t(sr->group)])));
        }
        const int catIdx = m_layerToCategory.value(parentLayer, -1);
        if (catIdx < 0)
            return {};
        const int layerRow = m_categories[catIdx].layers.indexOf(parentLayer);
        if (layerRow < 0)
            return {};
        return createIndex(layerRow, 0, parentLayer);
    }

    // Otherwise child is a layer row → parent is the category.
    auto *layer = static_cast<OpenSWMMVisLayer *>(p);
    const int catIdx = m_layerToCategory.value(layer, -1);
    if (catIdx < 0)
        return {};
    return createIndex(catIdx, 0, static_cast<void *>(nullptr));
}

int LayerTreeModel::rowCount(const QModelIndex &parent) const
{
    if (!m_canvas)
        return 0;
    if (!parent.isValid())
        return m_categories.size();
    if (parent.internalPointer() == nullptr) {
        // category row → number of layers in this category
        const int catIdx = parent.row();
        return (catIdx >= 0 && catIdx < m_categories.size()) ? m_categories[catIdx].layers.size()
                                                             : 0;
    }
    if (m_seriesRowPtrs.contains(parent.internalPointer())) return 0;
    if (m_sublayerGroupPtrSet.contains(parent.internalPointer()))
        return static_cast<const SublayerGroupRow *>(parent.internalPointer())->count;
    // R36b — a result row holds its display rows; a display row is a leaf.
    if (m_displayRowPtrSet.contains(parent.internalPointer()))
        return 0;
    if (m_sublayerRowPtrSet.contains(parent.internalPointer())) {
        const auto *displays = displayRowsOf(parent.internalPointer());
        return displays && parent.column() == 0 ? int(displays->size()) : 0;
    }
    const auto seriesIt = m_seriesRows.find(static_cast<OpenSWMMVisLayer *>(parent.internalPointer()));
    if (seriesIt != m_seriesRows.end()) return int(seriesIt->second.size());
    // Slice BI-MK.LT / S3 — layer row: has kind sub-rows for multi-kind
    // layers OR sublayer sub-rows for sublayer hosts (mutually exclusive
    // per the eligibility rule in rebuildSublayerRows).
    if (!m_kindRowPtrSet.contains(parent.internalPointer()) &&
        !m_sublayerRowPtrSet.contains(parent.internalPointer())) {
        auto *layer = static_cast<OpenSWMMVisLayer *>(parent.internalPointer());
        if (m_kindRowStorage.contains(layer))
            return kKindsPerSwmmModelLayer;
        if (m_sublayerRowStorage.contains(layer)) {
            const auto headings = m_sublayerGroupStorage.constFind(layer);
            return ungroupedSublayerCount(layer) +
                   (headings == m_sublayerGroupStorage.constEnd()
                        ? 0
                        : int(headings.value().size()));
        }
        return 0; // leaf layer
    }
    return 0; // kind rows and sublayer rows are leaves
}

bool LayerTreeModel::hasChildren(const QModelIndex &parent) const
{
    if (parent.isValid() && parent.column() != 0) return false;
    if (canFetchMore(parent)) return true;
    return rowCount(parent) > 0;
}
bool LayerTreeModel::canFetchMore(const QModelIndex &parent) const
{
    if (!parent.isValid() || parent.column() != 0 || !parent.internalPointer() ||
        m_seriesRowPtrs.contains(parent.internalPointer()) ||
        m_kindRowPtrSet.contains(parent.internalPointer()) ||
        m_sublayerRowPtrSet.contains(parent.internalPointer()) ||
        m_sublayerGroupPtrSet.contains(parent.internalPointer()) ||
        m_displayRowPtrSet.contains(parent.internalPointer()))
        return false;
    auto *layer = qobject_cast<TimeSeriesLayer *>(static_cast<OpenSWMMVisLayer *>(parent.internalPointer()));
    if (!layer || !layer->dataset()) return false;
    const auto it = m_seriesRows.find(layer);
    return (it == m_seriesRows.end() ? 0 : int(it->second.size())) < layer->dataset()->series.size();
}
void LayerTreeModel::fetchMore(const QModelIndex &parent)
{
    if (!canFetchMore(parent)) return;
    auto *layer = qobject_cast<TimeSeriesLayer *>(layerForIndex(parent));
    auto &rows = m_seriesRows[layer];
    const int start = int(rows.size()), stop = qMin(start + 128, int(layer->dataset()->series.size()));
    beginInsertRows(parent, start, stop - 1);
    for (int i = start; i < stop; ++i) {
        auto row = std::make_unique<SeriesRow>(); row->layer = layer; row->id = layer->dataset()->series[i].id;
        m_seriesRowPtrs.insert(row.get()); rows.push_back(std::move(row));
    }
    endInsertRows();
}
QString LayerTreeModel::seriesIdForIndex(const QModelIndex &index) const
{
    return index.isValid() && m_seriesRowPtrs.contains(index.internalPointer()) ?
        static_cast<SeriesRow *>(index.internalPointer())->id : QString{};
}

int LayerTreeModel::columnCount(const QModelIndex & /*parent*/) const
{
    return 2; // Column 0: name + visibility; Column 1: opacity
}

QVariant LayerTreeModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return {};

    void *p = index.internalPointer();

    if (p && m_seriesRowPtrs.contains(p)) {
        const auto *row = static_cast<SeriesRow *>(p);
        auto *layer = qobject_cast<TimeSeriesLayer *>(row->layer);
        if (!layer || index.column() != 0) return {};
        if (role == Qt::DisplayRole) return layer->seriesCaption(row->id);
        if (role == Qt::DecorationRole)
            return openswmmvis::ui::IconFactory::icon(QStringLiteral("Chart"));
        if (role == Qt::UserRole) return row->id;
        if (role == Qt::ToolTipRole) return layer->associationStatus(row->id);
        return {};
    }

    // ---- Display row (R36b): a result row's display, its style's toggle ---------
    if (p && m_displayRowPtrSet.contains(p)) {
        const auto *display = static_cast<const DisplayRow *>(p);
        OpenSWMM::Render::ISublayer *s = display->row->sublayer;
        if (!s || index.column() != 0)
            return {};
        switch (role) {
        case Qt::DisplayRole:
            return display->label;
        case Qt::CheckStateRole: {
            const QObject *style = s->style();
            return style && style->property(display->property).toBool() ? Qt::Checked
                                                                        : Qt::Unchecked;
        }
        case Qt::ToolTipRole:
            return tr("%1 of %2").arg(display->label, s->displayName());
        }
        return {};
    }

    // ---- Sublayer row (Slice S3) -------------------------------------------
    if (p && m_sublayerRowPtrSet.contains(p)) {
        const SublayerRow *sr = static_cast<const SublayerRow *>(p);
        OpenSWMM::Render::ISublayer *s = sr->sublayer;
        if (!s)
            return {};
        if (index.column() == 0) {
            switch (role) {
            case Qt::DisplayRole:
                return s->displayName();
            case Qt::CheckStateRole:
                return s->isVisible() ? Qt::Checked : Qt::Unchecked;
            case Qt::DecorationRole:
                // Slice LTR-2026-05-30 — per-class glyph (per-Category for
                // 1D FeatureSublayers, per-Kind for 2D sublayers) instead
                // of the generic Layers icon.
                return themedSublayerIcon(iconAliasForSublayer(s, sr->layer));
            case Qt::ToolTipRole:
                // The dynamic flag is the perf-relevant attribute users
                // care about — surface it inline.
                return s->isDynamic() ? QStringLiteral("%1 (animated)").arg(s->displayName())
                                      : QStringLiteral("%1 (static)").arg(s->displayName());
            }
        } else if (index.column() == 1) {
            switch (role) {
            case Qt::DisplayRole:
                return QStringLiteral("%1%").arg(qRound(s->opacity() * 100.0));
            case Qt::EditRole:
                return s->opacity() * 100.0;
            }
        }
        return {};
    }

    // ---- Sublayer heading row: title + tri-state over its rows -------------
    if (p && m_sublayerGroupPtrSet.contains(p)) {
        if (index.column() != 0)
            return {};
        const auto *heading = static_cast<const SublayerGroupRow *>(p);
        if (role == Qt::DisplayRole)
            return heading->title;
        if (role == Qt::CheckStateRole) {
            const auto rows = m_sublayerRowStorage.constFind(heading->layer);
            if (rows == m_sublayerRowStorage.constEnd())
                return {};
            int shown = 0;
            for (int i = 0; i < heading->count; ++i)
                if (auto *s = rows.value()[size_t(heading->first + i)].sublayer)
                    shown += s->isVisible() ? 1 : 0;
            return shown == 0                ? Qt::Unchecked
                   : shown == heading->count ? Qt::Checked
                                             : Qt::PartiallyChecked;
        }
        return {};
    }

    // ---- Kind row (Slice BI-MK.LT + Slice OUT.3) ---------------------------
    if (p && m_kindRowPtrSet.contains(p)) {
        const KindRow *kr = static_cast<const KindRow *>(p);
        auto *swmm = qobject_cast<SWMMModelLayer *>(kr->layer);
        auto *results = qobject_cast<SWMMResultsLayer *>(kr->layer);
        if (!swmm && !results)
            return {};
        const auto cat = static_cast<SWMMModelLayer::Category>(kr->kindOrdinal);
        // Column 1 — per-kind opacity (SWMM model kinds only). Mirrors the
        // layer/sublayer opacity cell: DisplayRole "N%", UserRole qreal 0..1.
        if (index.column() == 1) {
            if (!swmm)
                return {};
            switch (role) {
            case Qt::DisplayRole:
            case Qt::EditRole:
                return QStringLiteral("%1%").arg(qRound(swmm->categoryOpacity(cat) * 100.0));
            case Qt::UserRole:
                return swmm->categoryOpacity(cat);
            }
            return {};
        }
        if (index.column() != 0)
            return {};
        switch (role) {
        case Qt::DisplayRole: {
            if (swmm) {
                // Label: "<Kind> (count)" for input layer.
                const int total = swmm->categoryCount(cat);
                return QStringLiteral("%1 (%2)").arg(SWMMModelLayer::kindKey(cat)).arg(total);
            }
            // Output layer: just the kind name (counts mirror the model layer).
            return SWMMModelLayer::kindKey(cat);
        }
        case Qt::CheckStateRole:
            if (swmm)
                return swmm->categoryCheckState(cat);
            return Qt::Checked; // Output kind rows: no per-kind toggle v1
        case Qt::DecorationRole:
            // Per-kind icon. The SWMM instance (model) layer's kind rows use
            // the same per-object-type glyphs as the 1D results sublayers
            // (iconAliasForSwmmCategory), instead of the generic Layers icon.
            // SWMMModelLayer::Category aliases OpenSWMMVis::SwmmCategory, so
            // the ordinal maps straight through. Output kind rows keep Chart.
            return themedSublayerIcon(swmm ? QString::fromLatin1(iconAliasForSwmmCategory(cat))
                                           : QStringLiteral(":/swmmvis/Chart"));
        case Qt::UserRole:
            return kr->kindOrdinal;
        }
        return {};
    }

    auto *layer = static_cast<OpenSWMMVisLayer *>(p);

    // ---- Category row (layer == nullptr) -----------------------------------
    if (!layer) {
        const int catIdx = index.row();
        if (catIdx < 0 || catIdx >= m_categories.size())
            return {};
        const Category &c = m_categories[catIdx];
        if (index.column() == 0) {
            switch (role) {
            case Qt::DisplayRole:
                return QStringLiteral("%1 (%2)").arg(c.name).arg(c.layers.size());
            case Qt::DecorationRole:
                return themedSublayerIcon(c.iconAlias);
            case Qt::FontRole: {
                QFont f;
                f.setBold(true);
                return f;
            }
            }
        }
        return {};
    }

    // ---- Layer row ---------------------------------------------------------
    if (index.column() == 0) {
        switch (role) {
        case Qt::DisplayRole:
        case Qt::EditRole:
            return layer->name();
        case Qt::CheckStateRole:
            return layer->isVisible() ? Qt::Checked : Qt::Unchecked;
        case Qt::ToolTipRole:
        case Qt::AccessibleDescriptionRole:
            // A saved layer that did not reopen says why (owner, 2026-11-12).
            if (const auto *missing = qobject_cast<const UnavailableLayer *>(layer))
                return missing->reason();
            return staleResultsReason(layer);
        case Qt::DecorationRole: {
            if (qobject_cast<const UnavailableLayer *>(layer) ||
                !staleResultsReason(layer).isEmpty())
                return QApplication::style()->standardIcon(QStyle::SP_MessageBoxWarning);
            // Per-layer-type icon from the Qt resource bundle. Aliases live in
            // resources/swmmvis.qrc under the :/swmmvis/ prefix.
            switch (layer->layerType()) {
            case OpenSWMMVisLayer::SWMMModelLayer:
                return openswmmvis::ui::IconFactory::icon(QStringLiteral("Layers"));
            case OpenSWMMVisLayer::SWMMResultsLayer:
                return openswmmvis::ui::IconFactory::icon(QStringLiteral("Chart"));
            case OpenSWMMVisLayer::SWMMVectorLayer:
            case OpenSWMMVisLayer::SWMMGISLayer:
                return openswmmvis::ui::IconFactory::icon(QStringLiteral("AddVector"));
            case OpenSWMMVisLayer::SWMMRasterLayer:
                return openswmmvis::ui::IconFactory::icon(QStringLiteral("AddRaster"));
            case OpenSWMMVisLayer::SWMMImageryLayer:
            case OpenSWMMVisLayer::SWMMWMSLayer:
                return openswmmvis::ui::IconFactory::icon(QStringLiteral("AddWMS"));
            case OpenSWMMVisLayer::SWMMWMTSLayer:
                return openswmmvis::ui::IconFactory::icon(QStringLiteral("AddBasemap"));
            case OpenSWMMVisLayer::SWMMTabularDataLayer:
                return openswmmvis::ui::IconFactory::icon(QStringLiteral("TableView"));
            case OpenSWMMVisLayer::SWMMTabularyTimeSeriesLayer:
                return openswmmvis::ui::IconFactory::icon(QStringLiteral("Chart"));
            case OpenSWMMVisLayer::SWMMSubProjectLayer:
                return openswmmvis::ui::IconFactory::icon(QStringLiteral("Layers"));
            // Slice LTR-2026-05-30 — mesh / 2D-results glyph matches the
            // Generate Mesh toolbar icon, making the 2D surface immediately
            // distinguishable from generic vector / raster layers.
            case OpenSWMMVisLayer::SWMM2DMeshLayer:
            case OpenSWMMVisLayer::SWMM2DResultsLayer:
                return openswmmvis::ui::IconFactory::icon(QStringLiteral("CreateMesh"));
            case OpenSWMMVisLayer::SWMMParticleTraceLayer:
                return openswmmvis::ui::IconFactory::icon(QStringLiteral("ParticleTracer"));
            default:
                return openswmmvis::ui::IconFactory::icon(QStringLiteral("Layers"));
            }
        }
        case Qt::UserRole:
            return QVariant::fromValue(layer);
        }
    } else if (index.column() == 1) {
        switch (role) {
        case Qt::DisplayRole:
        case Qt::EditRole:
            return QString::number(qRound(layer->opacity() * 100)) + QLatin1Char('%');
        case Qt::UserRole:
            return layer->opacity();
        }
    }

    return {};
}

bool LayerTreeModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (!index.isValid())
        return false;

    void *p = index.internalPointer();
    if (m_seriesRowPtrs.contains(p)) return false;

    // R36b — a display row's check sets its style's toggle.
    if (p && m_displayRowPtrSet.contains(p)) {
        if (index.column() != 0 || role != Qt::CheckStateRole)
            return false;
        const auto *display = static_cast<const DisplayRow *>(p);
        QObject *style = display->row->sublayer ? display->row->sublayer->style() : nullptr;
        if (!style)
            return false;
        style->setProperty(display->property, value.toInt() == Qt::Checked);
        emit dataChanged(index, index, {Qt::CheckStateRole});
        return true;
    }

    // Slice S3 — sublayer-row check-state toggles per-sublayer visibility;
    // column 1 edits per-sublayer opacity.
    if (p && m_sublayerRowPtrSet.contains(p)) {
        const SublayerRow *sr = static_cast<const SublayerRow *>(p);
        OpenSWMM::Render::ISublayer *s = sr->sublayer;
        if (!s)
            return false;
        if (index.column() == 0 && role == Qt::CheckStateRole) {
            s->setVisible(value.toInt() == Qt::Checked);
            emit dataChanged(index, index, {Qt::CheckStateRole});
            return true;
        }
        if (index.column() == 1 && (role == Qt::EditRole || role == Qt::UserRole)) {
            bool ok = false;
            double op = value.toDouble(&ok);
            if (!ok)
                op = value.toString().remove('%').trimmed().toDouble(&ok);
            if (ok) {
                s->setOpacity(op / 100.0);
                emit dataChanged(index, index, {Qt::DisplayRole, Qt::EditRole});
                return true;
            }
        }
        return false;
    }

    // Heading check shows or hides every sublayer row under it.
    if (p && m_sublayerGroupPtrSet.contains(p)) {
        if (index.column() != 0 || role != Qt::CheckStateRole)
            return false;
        const auto *heading = static_cast<const SublayerGroupRow *>(p);
        const auto rows = m_sublayerRowStorage.constFind(heading->layer);
        if (rows == m_sublayerRowStorage.constEnd())
            return false;
        QList<QPointer<OpenSWMM::Render::ISublayer>> members;
        for (int i = 0; i < heading->count; ++i)
            members.append(rows.value()[size_t(heading->first + i)].sublayer);
        const bool visible = value.toInt() == Qt::Checked;
        for (const auto &s : members)
            if (s)
                s->setVisible(visible);
        emit dataChanged(index, index, {Qt::CheckStateRole});
        return true;
    }

    // Slice BI-MK.LT — kind-row check-state toggles per-kind visibility;
    // column-1 edit sets per-kind opacity (SWMM model kinds only).
    if (p && m_kindRowPtrSet.contains(p)) {
        const KindRow *kr = static_cast<const KindRow *>(p);
        auto *swmm = qobject_cast<SWMMModelLayer *>(kr->layer);
        if (!swmm)
            return false;
        const auto cat = static_cast<SWMMModelLayer::Category>(kr->kindOrdinal);
        if (index.column() == 0 && role == Qt::CheckStateRole) {
            swmm->setCategoryVisible(cat, value.toInt() == Qt::Checked);
            emit dataChanged(index, index, {Qt::CheckStateRole});
            return true;
        }
        if (index.column() == 1 && (role == Qt::EditRole || role == Qt::UserRole)) {
            bool ok = false;
            double op = value.toDouble(&ok);
            if (!ok)
                op = value.toString().remove('%').trimmed().toDouble(&ok);
            if (ok) {
                swmm->setCategoryOpacity(cat, op / 100.0);
                emit dataChanged(index, index, {Qt::DisplayRole, Qt::EditRole});
                return true;
            }
        }
        return false;
    }

    auto *layer = static_cast<OpenSWMMVisLayer *>(p);
    if (!layer)
        return false; // category rows are not editable

    if (index.column() == 0 && role == Qt::CheckStateRole) {
        layer->setVisible(value.toInt() == Qt::Checked);
        emit dataChanged(index, index, {Qt::CheckStateRole});
        return true;
    }

    if (index.column() == 1 && (role == Qt::EditRole || role == Qt::UserRole)) {
        bool ok = false;
        double opacity = value.toDouble(&ok);
        if (!ok)
            opacity = value.toString().remove('%').trimmed().toDouble(&ok);
        if (ok) {
            layer->setOpacity(opacity / 100.0);
            emit dataChanged(index, index, {Qt::DisplayRole, Qt::EditRole});
            return true;
        }
    }

    return false;
}

Qt::ItemFlags LayerTreeModel::flags(const QModelIndex &index) const
{
    if (!index.isValid())
        return Qt::NoItemFlags;

    void *p = index.internalPointer();
    if (m_seriesRowPtrs.contains(p)) return Qt::ItemIsEnabled | Qt::ItemIsSelectable;

    // R36b — display row: checkable (its toggle); no opacity, no drag, no drop.
    if (p && m_displayRowPtrSet.contains(p)) {
        Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
        if (index.column() == 0)
            f |= Qt::ItemIsUserCheckable;
        return f;
    }

    // Slice S3 — sublayer sub-row: column 0 checkable (visibility), column 1
    // editable (opacity), enabled + selectable.
    // Slice GUI-2026-05-30 §2 — col 0 also drag-enabled (sublayer reorder
    // within the same host); the row is drop-enabled so other sublayers
    // can land between them.
    if (p && m_sublayerRowPtrSet.contains(p)) {
        Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDropEnabled;
        if (index.column() == 0)
            f |= Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled;
        if (index.column() == 1)
            f |= Qt::ItemIsEditable;
        return f;
    }

    // Heading row: checkable (tri-state shown, toggles its rows), accepts its
    // own rows' drops, not draggable itself.
    if (p && m_sublayerGroupPtrSet.contains(p)) {
        Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDropEnabled;
        if (index.column() == 0)
            f |= Qt::ItemIsUserCheckable;
        return f;
    }

    // Slice BI-MK.LT — kind sub-row: checkable + enabled + selectable, no drag.
    // Slice OUT.3 — only SWMMModelLayer kind rows are checkable (per-kind
    // visibility); output-layer kind rows are display-only for v1.
    if (p && m_kindRowPtrSet.contains(p)) {
        const KindRow *kr = static_cast<const KindRow *>(p);
        const bool isModel = qobject_cast<SWMMModelLayer *>(kr->layer) != nullptr;
        Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
        if (isModel && index.column() == 0)
            f |= Qt::ItemIsUserCheckable;
        if (isModel && index.column() == 1) // per-kind opacity editor
            f |= Qt::ItemIsEditable;
        return f;
    }

    auto *layer = static_cast<OpenSWMMVisLayer *>(p);

    // Category row: enabled + selectable + draggable (so the user can reorder
    // entire type groups) + drop-enabled (so other categories can land here).
    if (!layer)
        return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled |
               Qt::ItemIsDropEnabled;

    Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    if (index.column() == 0)
        f |= Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled;
    if (index.column() == 1)
        f |= Qt::ItemIsEditable;
    return f;
}

QVariant LayerTreeModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};

    switch (section) {
    case 0:
        return tr("Layer");
    case 1:
        return tr("Opacity");
    default:
        return {};
    }
}

// ---------------------------------------------------------------------------
// Drag-and-drop
// ---------------------------------------------------------------------------

QStringList LayerTreeModel::mimeTypes() const
{
    return {QStringLiteral("application/x-layerrow"), QStringLiteral("application/x-layercategory"),
            QStringLiteral("application/x-sublayerrow")};
}

Qt::DropActions LayerTreeModel::supportedDropActions() const
{
    // Reordering only — no copy semantics on the layer tree.
    return Qt::MoveAction;
}

QMimeData *LayerTreeModel::mimeData(const QModelIndexList &indexes) const
{
    if (indexes.isEmpty())
        return nullptr;

    const QModelIndex first = indexes.first();
    void *p = first.internalPointer();
    if (m_seriesRowPtrs.contains(p) || m_sublayerGroupPtrSet.contains(p) ||
        m_displayRowPtrSet.contains(p))
        return nullptr;
    auto *mime = new QMimeData;
    QByteArray encoded;
    QDataStream stream(&encoded, QIODevice::WriteOnly);

    // Slice GUI-2026-05-30 §2 — sublayer-row drag.  Encode the host layer
    // pointer + the sublayer's position within sublayers().
    if (p && m_sublayerRowPtrSet.contains(p)) {
        const SublayerRow *sr = static_cast<const SublayerRow *>(p);
        if (!sr->layer || !sr->sublayer) {
            delete mime;
            return nullptr;
        }
        auto *host = dynamic_cast<OpenSWMM::Render::ISublayerHost *>(sr->layer);
        if (!host) {
            delete mime;
            return nullptr;
        }
        const auto subs = host->sublayers();
        int idx = subs.indexOf(sr->sublayer);
        if (idx < 0) {
            delete mime;
            return nullptr;
        }
        stream << reinterpret_cast<quintptr>(sr->layer) << qint32(idx);
        mime->setData(QStringLiteral("application/x-sublayerrow"), encoded);
        return mime;
    }

    auto *layer = static_cast<OpenSWMMVisLayer *>(p);

    if (!layer) {
        // Category row drag — encode the CategoryId of this tree row.
        // (Pre-2026-09-19 this indexed a cached all-categories order with
        // the row among NON-EMPTY categories, so the wrong group moved
        // whenever any category was empty.)
        const int treeRow = first.row();
        if (treeRow < 0 || treeRow >= m_categories.size()) {
            delete mime;
            return nullptr;
        }
        stream << qint32(m_categories[treeRow].id);
        mime->setData(QStringLiteral("application/x-layercategory"), encoded);
        return mime;
    }

    // Layer row drag
    stream << reinterpret_cast<quintptr>(layer);
    mime->setData(QStringLiteral("application/x-layerrow"), encoded);
    return mime;
}

bool LayerTreeModel::canDropMimeData(const QMimeData *data, Qt::DropAction action, int row,
                                     int column, const QModelIndex &parent) const
{
    if (parent.isValid() && m_seriesRowPtrs.contains(parent.internalPointer())) return false;
    Q_UNUSED(action)
    Q_UNUSED(column)
    Q_UNUSED(row)

    // Category drop: accept between category rows (parent invalid) or onto a
    // category row — NOT onto a layer row.
    if (data->hasFormat(QStringLiteral("application/x-layercategory"))) {
        if (!parent.isValid())
            return true; // between categories
        if (parent.internalPointer() == nullptr)
            return true; // on a category
        return false;    // on a layer
    }

    // Layer drop: only inside the layer's OWN category (between its
    // sibling rows, or onto the category header = move to bottom). The
    // layer's type decides its category, so a cross-category drop could
    // never be honored — refuse it so the view shows the forbidden cursor.
    if (data->hasFormat(QStringLiteral("application/x-layerrow"))) {
        if (!parent.isValid())
            return false;
        if (parent.internalPointer() != nullptr)
            return false; // parent is a layer
        QByteArray buf = data->data(QStringLiteral("application/x-layerrow"));
        QDataStream ds(&buf, QIODevice::ReadOnly);
        quintptr layerPtr = 0;
        ds >> layerPtr;
        auto *src = reinterpret_cast<OpenSWMMVisLayer *>(layerPtr);
        return src && m_layerToCategory.value(src, -1) == parent.row();
    }

    // Sublayer drop: only among the dragged row's siblings — the same host
    // and the same heading (or none). Two drop shapes arrive from QTreeView —
    // BETWEEN sibling rows (parent = their heading or host layer row, row =
    // insertion slot) and ONTO a sibling row (parent = that row).
    if (data->hasFormat(QStringLiteral("application/x-sublayerrow"))) {
        if (!parent.isValid() || !parent.internalPointer())
            return false; // nothing or a category row
        QByteArray buf = data->data(QStringLiteral("application/x-sublayerrow"));
        QDataStream ds(&buf, QIODevice::ReadOnly);
        quintptr hostPtr = 0;
        qint32 srcIdx = -1;
        ds >> hostPtr >> srcIdx;
        const SublayerRow *src =
            sublayerRowForPaintIndex(reinterpret_cast<OpenSWMMVisLayer *>(hostPtr), srcIdx);
        if (!src)
            return false;
        const void *home = sublayerRowParent(src);
        void *pp = parent.internalPointer();
        if (m_sublayerRowPtrSet.contains(pp)) // onto a sub-row
            return sublayerRowParent(static_cast<const SublayerRow *>(pp)) == home;
        if (pp != home)
            return false;
        // Between a layer's ungrouped rows, never among its headings.
        return m_sublayerGroupPtrSet.contains(pp) ||
               row <= ungroupedSublayerCount(static_cast<OpenSWMMVisLayer *>(pp));
    }

    return false;
}

bool LayerTreeModel::reorderCategory(int categoryId, int dstTreeRow)
{
    if (!m_canvas)
        return false;
    int srcTreeRow = -1;
    for (int i = 0; i < m_categories.size(); ++i)
        if (m_categories[i].id == categoryId) {
            srcTreeRow = i;
            break;
        }
    if (srcTreeRow < 0)
        return false;
    if (dstTreeRow < 0 || dstTreeRow >= m_categories.size())
        return false;
    if (srcTreeRow == dstTreeRow)
        return false;

    // New tree order (top first) among the displayed categories.
    QVector<int> treeOrder;
    treeOrder.reserve(m_categories.size());
    for (const Category &c : m_categories)
        treeOrder.append(c.id);
    treeOrder.move(srcTreeRow, dstTreeRow);

    // Canvas order: bottom→top = reverse of tree order; within a group keep
    // the layers' current relative stack order.
    QList<OpenSWMMVisLayer *> desiredCanvasOrder;
    desiredCanvasOrder.reserve(m_canvas->layerCount());
    for (int t = treeOrder.size() - 1; t >= 0; --t) {
        const int catId = treeOrder[t];
        for (int ci = 0; ci < m_canvas->layerCount(); ++ci) {
            OpenSWMMVisLayer *l = m_canvas->layerAt(ci);
            if (l && int(categoryFor(l->layerType())) == catId)
                desiredCanvasOrder.append(l);
        }
    }
    if (desiredCanvasOrder.count() != m_canvas->layerCount())
        return false;

    // Record the preference on the canvas (per project): the moved group
    // goes immediately before the group that now follows it in the tree,
    // or immediately after the one preceding it when it became last.
    // Groups with no layers keep their relative slots.
    QVector<int> groupOrder = m_canvas->layerGroupOrder();
    groupOrder.removeAll(categoryId);
    int insertAt = groupOrder.size();
    if (dstTreeRow + 1 < treeOrder.size())
        insertAt = groupOrder.indexOf(treeOrder[dstTreeRow + 1]);
    else if (dstTreeRow > 0)
        insertAt = groupOrder.indexOf(treeOrder[dstTreeRow - 1]) + 1;
    if (insertAt < 0)
        insertAt = groupOrder.size();
    groupOrder.insert(insertAt, categoryId);
    m_canvas->setLayerGroupOrder(groupOrder);

    // Undoable; layerOrderChanged → rebuildCategories() re-derives the rows.
    m_canvas->reorderLayers(desiredCanvasOrder);
    return true;
}

bool LayerTreeModel::dropMimeData(const QMimeData *data, Qt::DropAction action, int row,
                                  int /*column*/, const QModelIndex &parent)
{
    if (parent.isValid() && (m_seriesRowPtrs.contains(parent.internalPointer()) ||
                             m_displayRowPtrSet.contains(parent.internalPointer())))
        return false;
    if (!m_canvas || action != Qt::MoveAction)
        return false;

    // ── Category drop ─────────────────────────────────────────────────────
    if (data->hasFormat(QStringLiteral("application/x-layercategory"))) {
        QByteArray buf = data->data(QStringLiteral("application/x-layercategory"));
        QDataStream ds(&buf, QIODevice::ReadOnly);
        qint32 srcCatId = -1;
        ds >> srcCatId;
        if (srcCatId < 0 || srcCatId >= CatCount)
            return false;

        int srcTreeRow = -1;
        for (int i = 0; i < m_categories.size(); ++i)
            if (m_categories[i].id == srcCatId) {
                srcTreeRow = i;
                break;
            }
        if (srcTreeRow < 0)
            return false;

        // Insertion slot in tree rows: between rows (parent invalid, row =
        // slot; row < 0 = after the last) or onto a category (= its slot).
        int slot;
        if (!parent.isValid())
            slot = (row < 0) ? m_categories.size() : row;
        else
            slot = parent.row();

        int dstTreeRow = slot;
        if (dstTreeRow > srcTreeRow)
            --dstTreeRow;
        dstTreeRow = qBound(0, dstTreeRow, m_categories.size() - 1);
        if (dstTreeRow == srcTreeRow)
            return false;

        return reorderCategory(srcCatId, dstTreeRow);
    }

    // ── Sublayer drop ─────────────────────────────────────────────────────
    if (data->hasFormat(QStringLiteral("application/x-sublayerrow"))) {
        if (!parent.isValid())
            return false;
        void *pp = parent.internalPointer();
        if (!pp)
            return false;

        QByteArray buf = data->data(QStringLiteral("application/x-sublayerrow"));
        QDataStream ds(&buf, QIODevice::ReadOnly);
        quintptr hostPtr = 0;
        qint32 srcIdx = -1;
        ds >> hostPtr >> srcIdx;
        const SublayerRow *src =
            sublayerRowForPaintIndex(reinterpret_cast<OpenSWMMVisLayer *>(hostPtr), srcIdx);
        if (!src)
            return false;
        OpenSWMMVisLayer *hostLayer = src->layer;
        const auto subs = dynamic_cast<OpenSWMM::Render::ISublayerHost *>(hostLayer)->sublayers();
        const void *home = sublayerRowParent(src);
        int dstIdx = -1; // paint index (0 = bottom)

        if (m_sublayerRowPtrSet.contains(pp)) {
            // Onto a sibling row: take that row's paint slot.
            const SublayerRow *dst = static_cast<const SublayerRow *>(pp);
            if (sublayerRowParent(dst) != home)
                return false;
            dstIdx = subs.indexOf(dst->sublayer);
        } else {
            // Between sibling rows: `row` is the display slot among them (0 =
            // top of their paint order, -1 = after the last). The classic
            // "slot after source shifts by one" adjustment happens in display
            // space; the row then takes the paint slot of the sibling it lands
            // on, so the rows of other headings keep their places.
            if (pp != home)
                return false;
            const auto siblings = siblingSublayers(src);
            const int n = siblings.size();
            if (!m_sublayerGroupPtrSet.contains(pp) && row > n)
                return false; // among the layer's headings
            const int srcDisplay = siblings.indexOf(src->sublayer);
            int dstDisplay = (row < 0) ? n : row;
            if (dstDisplay > srcDisplay)
                --dstDisplay;
            dstDisplay = qBound(0, dstDisplay, n - 1);
            dstIdx = subs.indexOf(siblings[dstDisplay]);
        }
        if (dstIdx < 0 || dstIdx == srcIdx)
            return false;

        // Undoable; sublayerOrderChanged → onSublayerOrderChanged rebuilds
        // the sub-rows.
        return m_canvas->moveSublayer(hostLayer, srcIdx, dstIdx);
    }

    // ── Layer drop (within its own category only — see canDropMimeData) ──
    if (!data->hasFormat(QStringLiteral("application/x-layerrow")) || !parent.isValid() ||
        parent.internalPointer() != nullptr)
        return false;

    QByteArray encoded = data->data(QStringLiteral("application/x-layerrow"));
    QDataStream stream(&encoded, QIODevice::ReadOnly);
    quintptr layerPtr = 0;
    stream >> layerPtr;
    auto *srcLayer = reinterpret_cast<OpenSWMMVisLayer *>(layerPtr);
    if (!srcLayer)
        return false;

    const int srcCatIdx = m_layerToCategory.value(srcLayer, -1);
    const int dstCatIdx = parent.row();
    if (srcCatIdx < 0 || srcCatIdx != dstCatIdx)
        return false;

    const Category &cat = m_categories[srcCatIdx];
    const int srcPos = cat.layers.indexOf(srcLayer);
    if (srcPos < 0)
        return false;
    int dstPos = (row < 0) ? cat.layers.size() : row;
    if (dstPos > srcPos)
        --dstPos;
    dstPos = qBound(0, dstPos, cat.layers.size() - 1);
    if (dstPos == srcPos)
        return false;

    const int srcCanvas = m_canvas->layers().indexOf(srcLayer);
    const int dstCanvas = m_canvas->layers().indexOf(cat.layers[dstPos]);
    if (srcCanvas < 0 || dstCanvas < 0)
        return false;
    m_canvas->moveLayer(srcCanvas, dstCanvas);
    return true;
}

OpenSWMMVisLayer *LayerTreeModel::layerForIndex(const QModelIndex &index) const
{
    if (!index.isValid())
        return nullptr;
    void *p = index.internalPointer();
    if (!p)
        return nullptr;
    if (m_seriesRowPtrs.contains(p)) return static_cast<SeriesRow *>(p)->layer;
    // Slice BI-MK.LT — kind sub-row: return its parent layer.
    if (m_kindRowPtrSet.contains(p))
        return static_cast<const KindRow *>(p)->layer;
    // Slice S3 — sublayer sub-row / heading: return its parent layer.
    if (m_sublayerRowPtrSet.contains(p))
        return static_cast<const SublayerRow *>(p)->layer;
    if (m_sublayerGroupPtrSet.contains(p))
        return static_cast<const SublayerGroupRow *>(p)->layer;
    if (m_displayRowPtrSet.contains(p))
        return static_cast<const DisplayRow *>(p)->row->layer;
    return static_cast<OpenSWMMVisLayer *>(p);
}

int LayerTreeModel::categoryIdForIndex(const QModelIndex &index) const
{
    if (!index.isValid() || index.internalPointer() != nullptr)
        return -1;
    const int row = index.row();
    return (row >= 0 && row < m_categories.size()) ? m_categories[row].id : -1;
}

QModelIndex LayerTreeModel::indexForCategory(int categoryId) const
{
    for (int i = 0; i < m_categories.size(); ++i)
        if (m_categories[i].id == categoryId)
            return createIndex(i, 0, static_cast<void *>(nullptr));
    return {};
}

QModelIndex LayerTreeModel::indexForLayer(OpenSWMMVisLayer *layer) const
{
    const int catIdx = m_layerToCategory.value(layer, -1);
    if (catIdx < 0)
        return {};
    const int row = m_categories[catIdx].layers.indexOf(layer);
    if (row < 0)
        return {};
    return createIndex(row, 0, layer);
}

QModelIndex LayerTreeModel::indexForSublayer(OpenSWMMVisLayer *layer,
                                             OpenSWMM::Render::ISublayer *sublayer) const
{
    auto it = m_sublayerRowStorage.constFind(layer);
    if (it == m_sublayerRowStorage.constEnd())
        return {};
    const auto &vec = it.value();
    const auto headings = m_sublayerGroupStorage.constFind(layer);
    for (size_t i = 0; i < vec.size(); ++i)
        if (vec[i].sublayer == sublayer) {
            // Row within its parent: the heading's slice, or the ungrouped rows.
            const int row = vec[i].group < 0 || headings == m_sublayerGroupStorage.constEnd()
                                ? int(i)
                                : int(i) - headings.value()[size_t(vec[i].group)].first;
            return createIndex(row, 0, const_cast<void *>(static_cast<const void *>(&vec[i])));
        }
    return {};
}

bool LayerTreeModel::isCategoryIndex(const QModelIndex &index) const
{
    return index.isValid() && index.internalPointer() == nullptr;
}

// Slice BI-MK.LT — kind-row accessors used by LayerTreePanel's context menu.

bool LayerTreeModel::isKindIndex(const QModelIndex &index) const
{
    return index.isValid() && index.internalPointer() != nullptr &&
           m_kindRowPtrSet.contains(index.internalPointer());
}

OpenSWMMVisLayer *LayerTreeModel::kindParentLayer(const QModelIndex &index) const
{
    if (!isKindIndex(index))
        return nullptr;
    return static_cast<const KindRow *>(index.internalPointer())->layer;
}

int LayerTreeModel::kindOrdinal(const QModelIndex &index) const
{
    if (!isKindIndex(index))
        return -1;
    return static_cast<const KindRow *>(index.internalPointer())->kindOrdinal;
}

// Slice S3 — sublayer-row accessors mirror the kind-row helpers.

bool LayerTreeModel::isSublayerIndex(const QModelIndex &index) const
{
    return index.isValid() && index.internalPointer() != nullptr &&
           m_sublayerRowPtrSet.contains(index.internalPointer());
}

OpenSWMMVisLayer *LayerTreeModel::sublayerParentLayer(const QModelIndex &index) const
{
    if (!isSublayerIndex(index))
        return nullptr;
    return static_cast<const SublayerRow *>(index.internalPointer())->layer;
}

OpenSWMM::Render::ISublayer *LayerTreeModel::sublayerForIndex(const QModelIndex &index) const
{
    if (!isSublayerIndex(index))
        return nullptr;
    return static_cast<const SublayerRow *>(index.internalPointer())->sublayer;
}

bool LayerTreeModel::isSublayerGroupIndex(const QModelIndex &index) const
{
    return index.isValid() && index.internalPointer() != nullptr &&
           m_sublayerGroupPtrSet.contains(index.internalPointer());
}

bool LayerTreeModel::isDisplayIndex(const QModelIndex &index) const
{
    return index.isValid() && index.internalPointer() != nullptr &&
           m_displayRowPtrSet.contains(index.internalPointer());
}

OpenSWMM::Render::ISublayer *LayerTreeModel::displayRowSublayer(const QModelIndex &index) const
{
    return isDisplayIndex(index)
               ? static_cast<const DisplayRow *>(index.internalPointer())->row->sublayer
               : nullptr;
}

QString LayerTreeModel::displayRoutingId(const QModelIndex &index) const
{
    if (!isDisplayIndex(index))
        return {};
    const auto *display = static_cast<const DisplayRow *>(index.internalPointer());
    return display->row->sublayer
               ? display->row->sublayer->id() + QLatin1Char('#') + QLatin1String(display->page)
               : QString();
}

QList<OpenSWMM::Render::ISublayer *> LayerTreeModel::sublayerSiblings(const QModelIndex &index) const
{
    return isSublayerIndex(index)
               ? siblingSublayers(static_cast<const SublayerRow *>(index.internalPointer()))
               : QList<OpenSWMM::Render::ISublayer *>{};
}

const LayerTreeModel::SublayerRow *
LayerTreeModel::sublayerRowForPaintIndex(OpenSWMMVisLayer *layer, int paintIndex) const
{
    const auto rows = m_sublayerRowStorage.constFind(layer);
    if (rows == m_sublayerRowStorage.constEnd())
        return nullptr; // unknown (or destroyed) host: never dereferenced
    auto *host = dynamic_cast<OpenSWMM::Render::ISublayerHost *>(layer);
    const auto subs = host ? host->sublayers() : QList<OpenSWMM::Render::ISublayer *>{};
    if (paintIndex < 0 || paintIndex >= subs.size())
        return nullptr;
    for (const auto &row : rows.value())
        if (row.sublayer == subs[paintIndex])
            return &row;
    return nullptr;
}

const void *LayerTreeModel::sublayerRowParent(const SublayerRow *row) const
{
    if (row->group < 0)
        return row->layer;
    const auto headings = m_sublayerGroupStorage.constFind(row->layer);
    return headings == m_sublayerGroupStorage.constEnd()
               ? nullptr
               : static_cast<const void *>(&headings.value()[size_t(row->group)]);
}

QList<OpenSWMM::Render::ISublayer *> LayerTreeModel::siblingSublayers(const SublayerRow *row) const
{
    QList<OpenSWMM::Render::ISublayer *> out;
    const auto rows = m_sublayerRowStorage.constFind(row->layer);
    if (rows != m_sublayerRowStorage.constEnd())
        for (const auto &other : rows.value())
            if (other.group == row->group)
                out.append(other.sublayer);
    return out;
}

// ---------------------------------------------------------------------------
// Canvas signal handlers — categorization invalidates on every layer mutation,
// so a full reset (cheap: fewer than ~20 layers in practice) is the simplest
// correct thing to do.
// ---------------------------------------------------------------------------

void LayerTreeModel::onLayerAdded(OpenSWMMVisLayer *)
{
    beginResetModel();
    rebuildCategories();
    endResetModel();
}

void LayerTreeModel::onLayerRemoved(OpenSWMMVisLayer *)
{
    beginResetModel();
    rebuildCategories();
    endResetModel();
}

void LayerTreeModel::onLayerOrderChanged()
{
    beginResetModel();
    rebuildCategories();
    endResetModel();
}

void LayerTreeModel::onLayerDataChanged(OpenSWMMVisLayer *layer)
{
    if (!layer)
        return;
    const int catIdx = m_layerToCategory.value(layer, -1);
    if (catIdx < 0)
        return;
    const int row = m_categories[catIdx].layers.indexOf(layer);
    if (row < 0)
        return;
    const QModelIndex parentIdx = createIndex(catIdx, 0, static_cast<void *>(nullptr));
    const QModelIndex tl = index(row, 0, parentIdx);
    const QModelIndex br = index(row, columnCount() - 1, parentIdx);
    emit dataChanged(tl, br);
}

void LayerTreeModel::onSublayerOrderChanged(OpenSWMMVisLayer * /*host*/)
{
    // Fired by MapCanvas::moveSublayer on redo AND undo, so Edit ▸ Undo
    // refreshes the sub-rows without the panel having to know.
    notifyHostSubOrderChanged();
}

void LayerTreeModel::notifyHostSubOrderChanged()
{
    // Sublayer / kind sub-row order is computed lazily from the host's
    // sublayers() / kindPaintOrder() at rebuild time.  A full reset is the
    // simplest correctness-preserving update: it invalidates every
    // QModelIndex internalPointer (the SublayerRow / KindRow structs are
    // re-allocated), avoiding any chance of a stale pointer dereference.
    beginResetModel();
    m_seriesRows.clear(); m_seriesRowPtrs.clear();
    rebuildKindRows();
    rebuildSublayerRows();
    endResetModel();
}

// ===========================================================================
// LayerTreePanel
// ===========================================================================

LayerTreePanel::LayerTreePanel(MapCanvas *canvas, QWidget *parent)
    : QWidget(parent), m_canvas(canvas)
{
    setupUi();
}

LayerTreePanel::~LayerTreePanel() = default;

// ---------------------------------------------------------------------------

OpenSWMMVisLayer *LayerTreePanel::selectedLayer() const
{
    return m_model->layerForIndex(toSourceIndex(m_treeView->currentIndex()));
}

QModelIndex LayerTreePanel::toSourceIndex(const QModelIndex &proxyIdx) const
{
    if (!proxyIdx.isValid())
        return {};
    return m_proxy ? m_proxy->mapToSource(proxyIdx) : proxyIdx;
}

void LayerTreePanel::setCanvas(MapCanvas *canvas)
{
    // Always forward a null: the model must reset even when its QPointer
    // already went null because the canvas was destroyed.
    if (m_canvas == canvas && canvas)
        return;
    m_canvas = canvas;
    m_model->setCanvas(canvas);
}

// ---------------------------------------------------------------------------

void LayerTreePanel::setupUi()
{
    auto *vlay = new QVBoxLayout(this);
    vlay->setContentsMargins(2, 2, 2, 2);
    vlay->setSpacing(2);

    // Search box — filters the tree by layer name. Categories with no
    // matching layers are hidden via QSortFilterProxyModel's recursive mode.
    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setPlaceholderText(tr("Filter layers…"));
    m_searchEdit->setClearButtonEnabled(true);
    vlay->addWidget(m_searchEdit);

    // Tree view — categorized by layer type. No add-layer toolbar here; those
    // actions live on the main application toolbar (actionAddVectorData etc.).
    // Per-layer ops are reachable via the right-click context menu.
    m_treeView = new QTreeView(this);
    m_treeView->setDragEnabled(true);
    m_treeView->setAcceptDrops(true);
    m_treeView->setDropIndicatorShown(true);
    m_treeView->setDragDropMode(QAbstractItemView::InternalMove);
    m_treeView->setSelectionMode(QAbstractItemView::SingleSelection);
    // Slice O: double-click on col 0 zooms to the layer; col 1 opens the
    // opacity editor (gated by SelectedClicked so the user has to first
    // select the row, then click col 1 to begin editing — single clicks
    // elsewhere never start an edit).
    m_treeView->setEditTriggers(QAbstractItemView::SelectedClicked |
                                QAbstractItemView::EditKeyPressed);
    m_treeView->setItemDelegateForColumn(
        0, new LayerNameDelegate(
               [this](const QModelIndex &proxyIndex) {
                   if (!m_activeTerrain)
                       return false;
                   const QModelIndex source = toSourceIndex(proxyIndex);
                   // The layer's own row, not its kind or sublayer sub-rows.
                   return source.isValid() &&
                          source.internalPointer() ==
                              static_cast<OpenSWMMVisLayer *>(m_activeTerrain.data());
               },
               m_treeView));
    m_treeView->setItemDelegateForColumn(1, new LayerOpacityDelegate(m_treeView));
    m_treeView->setAlternatingRowColors(true);
    m_treeView->setHeaderHidden(false);
    m_treeView->setRootIsDecorated(true);       // show category expand chevrons
    m_treeView->setExpandsOnDoubleClick(false); // double-click = zoom-to-layer
    m_treeView->setContextMenuPolicy(Qt::CustomContextMenu);
    vlay->addWidget(m_treeView, 1);

    // Model + proxy
    m_model = new LayerTreeModel(m_canvas, this);
    m_proxy = new QSortFilterProxyModel(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setRecursiveFilteringEnabled(true);
    m_proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_proxy->setFilterKeyColumn(0);
    m_treeView->setModel(m_proxy);
    // Full-width fill: the Name column (0) stretches so the tree always
    // occupies the entire width of the dock panel, tracking dock resizes.
    // The Opacity column (1) stays Interactive at a fixed default width so
    // it never gets pinned by the stretch (stretchLastSection stays off).
    m_treeView->header()->setSectionResizeMode(QHeaderView::Interactive);
    m_treeView->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_treeView->header()->setStretchLastSection(false);
    m_treeView->setColumnWidth(1, 60);
    m_treeView->expandAll();

    // Re-expand on every reset so newly-categorized layers (and the result
    // of filter changes) are visible without manual expand.
    // Sublayer headings the user collapsed stay collapsed (expandTree()).
    connect(m_model, &QAbstractItemModel::modelReset, this, &LayerTreePanel::expandTree);
    connect(m_proxy, &QAbstractItemModel::modelReset, this, &LayerTreePanel::expandTree);
    connect(m_proxy, &QAbstractItemModel::layoutChanged, this, &LayerTreePanel::expandTree);
    connect(m_treeView, &QTreeView::collapsed, this, [this](const QModelIndex &index) {
        const QModelIndex src = toSourceIndex(index);
        if (m_model->isSublayerGroupIndex(src) || m_model->isSublayerIndex(src))
            m_collapsedHeadings.insert(headingKey(src));
    });
    connect(m_treeView, &QTreeView::expanded, this, [this](const QModelIndex &index) {
        const QModelIndex src = toSourceIndex(index);
        if (!m_expandingTree &&
            (m_model->isSublayerGroupIndex(src) || m_model->isSublayerIndex(src)))
            m_collapsedHeadings.remove(headingKey(src));
    });

    // Slice LTR-2026-09-19 — keep the moved row selected across the reset
    // every reorder (drop, menu, undo, redo) performs. Connected AFTER the
    // expandAll hooks so the restore runs on an expanded tree.
    connect(m_model, &QAbstractItemModel::modelAboutToBeReset, this,
            &LayerTreePanel::rememberCurrentRow);
    connect(m_proxy, &QAbstractItemModel::modelReset, this, &LayerTreePanel::restoreRememberedRow);

    connect(m_model, &LayerTreeModel::collectionSelectionChanged, this,
        [this](TimeSeriesLayer *layer, const QStringList &ids) {
            const auto parent = m_model->indexForLayer(layer);
            if (!parent.isValid()) return;
            const QSignalBlocker blocker(m_treeView->selectionModel());
            if (ids.isEmpty()) {
                if (selectedLayer() == layer) m_treeView->clearSelection();
                return;
            }
            const auto all = layer->seriesIds(); const int wanted = all.indexOf(ids.first());
            if (wanted < 0) return;
            while (m_model->rowCount(parent) <= wanted && m_model->canFetchMore(parent)) m_model->fetchMore(parent);
            const auto source = m_model->index(wanted, 0, parent);
            const auto proxy = m_proxy->mapFromSource(source);
            if (proxy.isValid()) {
                m_treeView->expand(proxy.parent());
                m_treeView->setCurrentIndex(proxy);
                m_treeView->scrollTo(proxy);
            }
        });

    // Selection + interactions
    connect(m_treeView->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            &LayerTreePanel::onSelectionChanged);
    connect(m_treeView, &QTreeView::doubleClicked, this, &LayerTreePanel::onLayerDoubleClicked);
    connect(m_treeView, &QTreeView::customContextMenuRequested, this,
            &LayerTreePanel::onContextMenuRequested);
    connect(m_searchEdit, &QLineEdit::textChanged, this, &LayerTreePanel::onSearchTextChanged);
}

// ---------------------------------------------------------------------------
// Slots — manage layers
// ---------------------------------------------------------------------------

void LayerTreePanel::onRemoveSelectedLayer()
{
    if (!m_canvas)
        return;
    const auto index = toSourceIndex(m_treeView->currentIndex());
    if (m_model->isSublayerGroupIndex(index))
        return; // a heading is not its layer
    if (m_model->isSublayerIndex(index)) {
        removeAnalysisSublayer(m_canvas, dynamic_cast<openswmmvis::trace::TraceSublayer *>(
                                             m_model->sublayerForIndex(index)));
        return; // Never resolve a child removal to its entire output layer.
    }
    OpenSWMMVisLayer *sel = selectedLayer();
    if (!sel || qobject_cast<SWMMModelLayer *>(sel))
        return; // the project's model layer stays (owner decision 2026-11-12)

    for (int i = 0; i < m_canvas->layerCount(); ++i) {
        if (m_canvas->layerAt(i) == sel) {
            // A non-temporary layer goes to a RemoveLayerCommand that puts it
            // back on Undo, so it must stay alive. Only a temporary layer is
            // removed outright with nothing else holding it.
            const bool undoable = !sel->isTemporary();
            OpenSWMMVisLayer *taken = m_canvas->takeLayer(i);
            if (taken && !undoable)
                taken->deleteLater();
            return;
        }
    }
}

void LayerTreePanel::onZoomToSelectedLayer()
{
    zoomToLayer(selectedLayer());
}

void LayerTreePanel::zoomToLayer(OpenSWMMVisLayer *layer)
{
    if (!m_canvas || !layer)
        return;

    if (auto *collection = qobject_cast<TimeSeriesLayer *>(layer)) {
        collection->zoomToLocations(collection->seriesIds());
        return;
    }

    const MapExtent ext = m_canvas->layerExtentInCanvasCRS(layer);
    if (ext.isValid()) {
        m_canvas->zoomToExtent(ext);
        return;
    }

    // Degenerate-but-real extent (single point, or a purely vertical /
    // horizontal feature set → zero width or height): pad it so the zoom
    // still lands on the data instead of silently doing nothing.
    const auto *vector = qobject_cast<GISVectorLayer *>(layer);
    const bool originPoint = ext.isNull() && vector && vector->ogrLayer() &&
                             vector->featureCount() > 0;
    if ((!ext.isNull() || originPoint) && std::isfinite(ext.xMin()) && std::isfinite(ext.yMin()) &&
        std::isfinite(ext.xMax()) && std::isfinite(ext.yMax()) && ext.xMin() <= ext.xMax() &&
        ext.yMin() <= ext.yMax()) {
        m_canvas->zoomToExtent(ext);
        return;
    }

    // Feature layers open asynchronously — the extent isn't known until the
    // dataset finishes loading. Retry once when it does.
    if (auto *gis = qobject_cast<GISVectorLayer *>(layer)) {
        connect(
            gis, &GISVectorLayer::openFinished, this,
            [this, gis](bool ok) {
                if (ok && m_canvas && m_canvas->layers().contains(gis))
                    zoomToLayer(gis);
            },
            static_cast<Qt::ConnectionType>(Qt::SingleShotConnection));
        return;
    }

    // Saved 2D results build their cells on a worker: zoom once they are in.
    auto *water = qobject_cast<SWMM2DResultsLayer *>(layer);
    if (water && water->source() && water->extent().isNull()) {
        connect(
            water, &OpenSWMMVisLayer::extentChanged, this,
            [this, water](const MapExtent &extent) {
                if (!extent.isNull() && m_canvas && m_canvas->layers().contains(water))
                    zoomToLayer(water);
            },
            static_cast<Qt::ConnectionType>(Qt::SingleShotConnection));
        return;
    }

    emit zoomToLayerFailed(
        layer->extent().isNull()
            ? tr("Cannot zoom to \"%1\": it has nothing to show on the map.").arg(layer->name())
            : tr("Cannot zoom to \"%1\": its coordinates do not fit its coordinate system (%2). "
                 "Set the project's coordinate system from the status bar.")
                  .arg(layer->name(), layer->crsDescription()));
}

void LayerTreePanel::moveSelectedLayerToRow(int targetRow)
{
    if (!m_canvas)
        return;
    const QModelIndex idx = toSourceIndex(m_treeView->currentIndex());
    OpenSWMMVisLayer *sel = m_model->layerForIndex(idx);
    if (!sel)
        return; // category row — nothing to move
    const QModelIndex layerIdx = m_model->indexForLayer(sel);
    if (!layerIdx.isValid())
        return;
    const QModelIndex catIdx = layerIdx.parent();
    const int rows = m_model->rowCount(catIdx);
    targetRow = qBound(0, targetRow, rows - 1);
    if (targetRow == layerIdx.row())
        return;

    // The sibling's canvas index is the target: QList::move puts the layer
    // exactly there and shifts the sibling the other way.
    OpenSWMMVisLayer *sibling = m_model->layerForIndex(m_model->index(targetRow, 0, catIdx));
    if (!sibling)
        return;
    const int srcCanvas = m_canvas->layers().indexOf(sel);
    const int dstCanvas = m_canvas->layers().indexOf(sibling);
    if (srcCanvas < 0 || dstCanvas < 0)
        return;
    m_canvas->moveLayer(srcCanvas, dstCanvas);
}

void LayerTreePanel::onMoveLayerUp()
{
    const QModelIndex idx = toSourceIndex(m_treeView->currentIndex());
    if (m_model->layerForIndex(idx) && !m_model->isCategoryIndex(idx))
        moveSelectedLayerToRow(idx.row() - 1);
}

void LayerTreePanel::onMoveLayerDown()
{
    const QModelIndex idx = toSourceIndex(m_treeView->currentIndex());
    if (m_model->layerForIndex(idx) && !m_model->isCategoryIndex(idx))
        moveSelectedLayerToRow(idx.row() + 1);
}

void LayerTreePanel::moveSelectedCategoryToRow(int targetRow)
{
    if (!m_canvas)
        return;
    const QModelIndex idx = toSourceIndex(m_treeView->currentIndex());
    const int catId = m_model->categoryIdForIndex(idx);
    if (catId < 0)
        return;
    const int catCount = m_model->rowCount({});
    targetRow = qBound(0, targetRow, catCount - 1);
    m_model->reorderCategory(catId, targetRow);
}

void LayerTreePanel::rememberCurrentRow()
{
    m_remembered = {};
    const QModelIndex idx = toSourceIndex(m_treeView->currentIndex());
    if (!idx.isValid())
        return;
    if (m_model->isCategoryIndex(idx)) {
        m_remembered.categoryId = m_model->categoryIdForIndex(idx);
    } else if (m_model->isSublayerIndex(idx)) {
        m_remembered.layer = m_model->sublayerParentLayer(idx);
        m_remembered.sublayer = m_model->sublayerForIndex(idx);
    } else if (!m_model->isKindIndex(idx)) {
        m_remembered.layer = m_model->layerForIndex(idx);
    }
}

void LayerTreePanel::restoreRememberedRow()
{
    QModelIndex src;
    if (m_remembered.categoryId >= 0)
        src = m_model->indexForCategory(m_remembered.categoryId);
    else if (m_remembered.layer && m_remembered.sublayer)
        src = m_model->indexForSublayer(m_remembered.layer, m_remembered.sublayer);
    else if (m_remembered.layer)
        src = m_model->indexForLayer(m_remembered.layer);
    m_remembered = {};
    if (!src.isValid())
        return;
    const QModelIndex proxyIdx = m_proxy->mapFromSource(src);
    if (!proxyIdx.isValid())
        return;
    m_treeView->setCurrentIndex(proxyIdx);
    m_treeView->scrollTo(proxyIdx);
}

QString LayerTreePanel::headingKey(const QModelIndex &sourceIndex) const
{
    // A result row (R36b: it holds its display rows) by its sublayer's id, a heading by title.
    const OpenSWMM::Render::ISublayer *sub = m_model->sublayerForIndex(sourceIndex);
    return QString::number(quintptr(m_model->layerForIndex(sourceIndex))) + QLatin1Char('/') +
           (sub ? QStringLiteral("row:") + sub->id()
                : sourceIndex.data(Qt::DisplayRole).toString());
}

void LayerTreePanel::expandTree()
{
    {
        // expandAll() reports every row as expanded; that is not the user
        // reopening a heading.
        const QScopedValueRollback<bool> expanding(m_expandingTree, true);
        m_treeView->expandAll();
    }
    if (m_collapsedHeadings.isEmpty())
        return;
    for (int c = 0; c < m_model->rowCount({}); ++c) {
        const QModelIndex category = m_model->index(c, 0);
        for (int l = 0; l < m_model->rowCount(category); ++l) {
            const QModelIndex layer = m_model->index(l, 0, category);
            for (int r = 0; r < m_model->rowCount(layer); ++r) {
                const QModelIndex row = m_model->index(r, 0, layer);
                // A heading, its rows, or a row directly under the layer.
                QList<QModelIndex> nodes{row};
                if (m_model->isSublayerGroupIndex(row))
                    for (int c = 0; c < m_model->rowCount(row); ++c)
                        nodes << m_model->index(c, 0, row);
                for (const QModelIndex &node : nodes)
                    if ((m_model->isSublayerGroupIndex(node) || m_model->isSublayerIndex(node)) &&
                        m_collapsedHeadings.contains(headingKey(node)))
                        m_treeView->collapse(m_proxy->mapFromSource(node));
            }
        }
    }
}

void LayerTreePanel::onSelectionChanged()
{
    emit layerSelected(selectedLayer());

    // Kind sub-rows ("Junctions", "Storage", …) collapse to their parent
    // layer in layerForIndex, so announce them separately with the ordinal
    // (== SWMMModelLayer::Category) for category-level listeners.
    const QModelIndex srcIdx = toSourceIndex(m_treeView->currentIndex());
    const auto seriesId = m_model->seriesIdForIndex(srcIdx);
    if (!seriesId.isEmpty())
        if (auto *collection = qobject_cast<TimeSeriesLayer *>(m_model->layerForIndex(srcIdx)))
            collection->setSelectedSeriesIds({seriesId});
    if (m_model->isKindIndex(srcIdx))
        emit kindSelected(m_model->kindParentLayer(srcIdx), m_model->kindOrdinal(srcIdx));
}

void LayerTreePanel::onLayerDoubleClicked(const QModelIndex &index)
{
    const auto seriesId = m_model->seriesIdForIndex(toSourceIndex(index));
    if (!seriesId.isEmpty()) {
        if (auto *collection = qobject_cast<TimeSeriesLayer *>(m_model->layerForIndex(toSourceIndex(index))))
            collection->requestPlot({seriesId}, this);
        return;
    }

    // R36b: a display row opens the layer's style at that display's tab.
    if (const QString route = m_model->displayRoutingId(toSourceIndex(index)); !route.isEmpty()) {
        if (OpenSWMMVisLayer *layer = m_model->layerForIndex(toSourceIndex(index))) {
            auto *dlg = new openswmmvis::ui::LayerStyleDialog(layer, route, this);
            dlg->setAttribute(Qt::WA_DeleteOnClose);
            dlg->show();
        }
        return;
    }

    if (index.column() == 0)
        if (auto *trace = dynamic_cast<openswmmvis::trace::TraceSublayer *>(
                m_model->sublayerForIndex(toSourceIndex(index)))) {
            openswmmvis::trace::TraceAnalysisDialog::showProperties(trace, this);
            return;
        }

    // Slice O: zoom to the layer's extent rather than opening the
    // Properties dialog.  Skip when the user double-clicked the opacity
    // column — they're targeting the cell, not the row.
    if (index.column() == 1)
        return;
    OpenSWMMVisLayer *layer = m_model->layerForIndex(toSourceIndex(index));
    if (layer)
        onZoomToSelectedLayer();
}

void LayerTreePanel::onMoveCategoryUp()
{
    const QModelIndex idx = toSourceIndex(m_treeView->currentIndex());
    if (m_model->isCategoryIndex(idx))
        moveSelectedCategoryToRow(idx.row() - 1);
}

void LayerTreePanel::onMoveCategoryDown()
{
    const QModelIndex idx = toSourceIndex(m_treeView->currentIndex());
    if (m_model->isCategoryIndex(idx))
        moveSelectedCategoryToRow(idx.row() + 1);
}

void LayerTreePanel::onContextMenuRequested(const QPoint &pos)
{
    const QModelIndex proxyIdx = m_treeView->indexAt(pos);
    const QModelIndex idx = toSourceIndex(proxyIdx);
    if (!idx.isValid())
        return;
    m_treeView->setCurrentIndex(proxyIdx);
    // Headings only group rows; their check box toggles them. No layer menu.
    if (m_model->isSublayerGroupIndex(idx))
        return;
    // R36b: a display row's check box shows and hides it; its menu opens its style.
    if (const QString route = m_model->displayRoutingId(idx); !route.isEmpty()) {
        QMenu menu(this);
        QAction *properties =
            menu.addAction(QApplication::style()->standardIcon(QStyle::SP_FileDialogDetailedView),
                           tr("Properties…"));
        if (menu.exec(m_treeView->viewport()->mapToGlobal(pos)) == properties)
            if (OpenSWMMVisLayer *layer = m_model->layerForIndex(idx)) {
                auto *dlg = new openswmmvis::ui::LayerStyleDialog(layer, route, this);
                dlg->setAttribute(Qt::WA_DeleteOnClose);
                dlg->show();
            }
        return;
    }

    // ── Category row ────────────────────────────────────────────────────
    if (m_model->isCategoryIndex(idx)) {
        const int displayPos = idx.row();
        const int catCount = m_model->rowCount({});

        QMenu menu(this);
        QStyle *s = QApplication::style();
        QAction *actTop = menu.addAction(s->standardIcon(QStyle::SP_TitleBarShadeButton),
                                         tr("Move Category to Top"));
        QAction *actUp =
            menu.addAction(s->standardIcon(QStyle::SP_ArrowUp), tr("Move Category Up"));
        QAction *actDown =
            menu.addAction(s->standardIcon(QStyle::SP_ArrowDown), tr("Move Category Down"));
        QAction *actBottom = menu.addAction(s->standardIcon(QStyle::SP_TitleBarUnshadeButton),
                                            tr("Move Category to Bottom"));
        actTop->setEnabled(displayPos > 0);
        actUp->setEnabled(displayPos > 0);
        actDown->setEnabled(displayPos < catCount - 1);
        actBottom->setEnabled(displayPos < catCount - 1);

        QAction *picked = menu.exec(m_treeView->viewport()->mapToGlobal(pos));
        if (!picked)
            return;
        if (picked == actTop)
            moveSelectedCategoryToRow(0);
        else if (picked == actUp)
            onMoveCategoryUp();
        else if (picked == actDown)
            onMoveCategoryDown();
        else if (picked == actBottom)
            moveSelectedCategoryToRow(catCount - 1);
        return;
    }

    if (auto *collection = qobject_cast<TimeSeriesLayer *>(m_model->layerForIndex(idx))) {
        const QPointer<LayerTreePanel> owner(this);
        QPointer<TimeSeriesLayer> guard(collection);
        const auto id = m_model->seriesIdForIndex(idx);
        const QStringList ids = id.isEmpty() ? collection->selectedSeriesIds() : QStringList{id};
        QMenu menu;
        connect(this, &QObject::destroyed, &menu, &QWidget::close);
        connect(collection, &QObject::destroyed, &menu, &QWidget::close);
        if (m_canvas)
            connect(m_canvas, &MapCanvas::layerRemoved, &menu, &QWidget::close);
        auto *plot = menu.addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Chart")),
                                    tr("Plot time series…"));
        auto *data = menu.addAction(tr("View observations…"));
        auto *use = menu.addAction(tr("Use in model…"));
        use->setEnabled(ids.size() == 1 && collection->seriesInfo(ids.first()).validCount > 0);
        plot->setEnabled(bool(collection->dataset())); data->setEnabled(bool(collection->dataset()));
        const auto zoomIds = ids.isEmpty() ? collection->seriesIds() : ids;
        auto *zoom = menu.addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Extent")),
                                    tr("Zoom to location"));
        zoom->setEnabled(collection->canZoomToLocations(zoomIds));
        menu.addSeparator();
        auto *attach = menu.addAction(tr("Attach to selected feature…")); attach->setEnabled(!ids.isEmpty());
        auto *detach = menu.addAction(tr("Detach from feature")); detach->setEnabled(!ids.isEmpty());
        menu.addSeparator();
        auto *locate = menu.addAction(tr("Locate source…"));
        auto *properties = menu.addAction(tr("Properties…"));
        auto *remove = id.isEmpty() ? menu.addAction(tr("Remove layer")) : nullptr;
        auto *chosen = menu.exec(m_treeView->viewport()->mapToGlobal(pos));
        if (!owner || !guard || !chosen || !m_canvas || !m_canvas->layers().contains(guard)) return;
        if (chosen == plot) guard->requestPlot(ids, this);
        else if (chosen == zoom) guard->zoomToLocations(zoomIds);
        else if (chosen == data) guard->showData(this, id);
        else if (chosen == use) emit guard->useInModelRequested(ids.first());
        else if (chosen == attach) { QString error; if (!guard->attachToSelectedFeature(ids, &error)) QMessageBox::information(this, tr("Attach time series"), error); }
        else if (chosen == detach) guard->detachFeatures(ids);
        else if (chosen == locate) guard->locateSource(this);
        else if (chosen == properties) emit layerPropertiesRequested(guard);
        else if (chosen == remove && m_canvas) { const int row = m_canvas->layers().indexOf(guard); if (row >= 0) m_canvas->takeLayer(row); }
        return;
    }

    // ── Sublayer sub-row (Slice S3 — RENDERING_OUTPUT_SUBLAYERS_PLAN.md §4.1) ──
    if (m_model->isSublayerIndex(idx)) {
        OpenSWMM::Render::ISublayer *sub = m_model->sublayerForIndex(idx);
        if (!sub)
            return;
        if (auto *trace = dynamic_cast<openswmmvis::trace::TraceSublayer *>(sub)) {
            QPointer<openswmmvis::trace::TraceSublayer> guard(trace);
            QMenu menu(this);
            auto *properties = menu.addAction(
                QApplication::style()->standardIcon(QStyle::SP_FileDialogDetailedView),
                tr("Properties…"));
            menu.addSeparator();
            auto *details = menu.addAction(tr("Result details…"));
            auto *recalculate = menu.addAction(tr("Recalculate"));
            recalculate->setToolTip(tr("Rescan this output and recompute its saved estimates"));
            auto *visible = menu.addAction(trace->isVisible() ? tr("Hide") : tr("Show"));
            menu.addSeparator();
            auto *remove = menu.addAction(
                openswmmvis::ui::IconFactory::icon(QStringLiteral("Clear")), tr("Remove Layer"));
            auto *picked = menu.exec(m_treeView->viewport()->mapToGlobal(pos));
            if (!guard)
                return;
            if (picked == properties)
                openswmmvis::trace::TraceAnalysisDialog::showProperties(trace, this);
            else if (picked == details)
                openswmmvis::trace::TraceAnalysisDialog::showDetails(trace, this);
            else if (picked == recalculate)
                openswmmvis::trace::TraceAnalysisDialog::recalculate(
                    qobject_cast<SWMMVisProjectWindow *>(m_canvas ? m_canvas->parent() : nullptr),
                    trace->layer()->result()->dataset->runId);
            else if (picked == visible)
                trace->setVisible(!trace->isVisible());
            else if (picked == remove)
                removeAnalysisSublayer(m_canvas, trace);
            return;
        }
        OpenSWMMVisLayer *parentLayer = m_model->sublayerParentLayer(idx);
        auto *host = dynamic_cast<OpenSWMM::Render::ISublayerHost *>(parentLayer);

        QMenu subMenu(this);
        QStyle *ss = QApplication::style();

        // Slice U-10 — align with the layer-row / kind-row menus: the
        // first entry always opens the unified LayerStyleDialog, scoped
        // to whatever the user clicked. Sublayer rows route to the
        // matching sub-tab via the sublayer's id.
        QAction *actEditStyle = subMenu.addAction(
            ss->standardIcon(QStyle::SP_FileDialogDetailedView), tr("Properties…"));
        actEditStyle->setEnabled(sub->style() != nullptr);
        subMenu.addSeparator();

        // FEATURE_LAYER_ROLES_AND_FIELDS_PLAN §7 / §8 — the sublayer's own
        // elements: a mesh's vertices / edges / cells table and export.
        openswmmvis::ui::LayerTreeRow subRow;
        subRow.kind = openswmmvis::ui::LayerTreeRow::Kind::Sublayer;
        subRow.layer = parentLayer;
        subRow.layerType = parentLayer ? int(parentLayer->layerType()) : 0;
        subRow.sublayerId = sub->id();
        // A 1D run's object-type sublayers ("results.<kind>") stand for that
        // SWMM object type.
        if (const auto *fs = qobject_cast<const OpenSWMM::Render::FeatureSublayer *>(sub))
            subRow.category = int(fs->category());
        const auto subTable = openswmmvis::ui::attributeTableTarget(subRow);
        const auto subExport = openswmmvis::ui::layerExportTarget(subRow);
        QAction *actAttrTableS = subMenu.addAction(tr("Open Attribute Table"));
        actAttrTableS->setEnabled(subTable.isValid());
        QAction *actExportS = subMenu.addAction(exportActionText(subExport, sub->displayName()));
        actExportS->setEnabled(subExport.isValid());
        QMenu *plotObjects = nullptr;
        auto *output = qobject_cast<SWMMResultsLayer *>(parentLayer);
        auto *feature = qobject_cast<OpenSWMM::Render::FeatureSublayer *>(sub);
        if (output && feature && output->modelLayer()) {
            plotObjects = subMenu.addMenu(tr("Plot Time Series…"));
            const auto category = feature->category();
            auto *objects = output->modelLayer();
            for (int row = 0;
                 row < objects->categoryCount(category) && plotObjects->actions().size() < 50;
                 ++row) {
                const auto name = objects->objectNameAt(category, row);
                const int index =
                    category <= SWMMModelLayer::CatDividers  ? output->nodeOutputIndex(name)
                    : category <= SWMMModelLayer::CatOutlets ? output->linkOutputIndex(name)
                                                             : output->subcatchOutputIndex(name);
                if (index >= 0)
                    plotObjects->addAction(name);
            }
            plotObjects->setEnabled(!plotObjects->actions().isEmpty());
        }
        subMenu.addSeparator();
        auto *flow = qobject_cast<OpenSWMM::Render::FlowStreakSublayer *>(sub);
        // The surface velocity row presents the animated streak pass.
        if (auto *results = qobject_cast<SWMM2DResultsLayer *>(parentLayer);
            results && sub == results->velocityResultSublayer())
            flow = results->flowStreakSublayer();
        if (flow) {
            auto *action = subMenu.addAction(tr("Animate flow streaks"));
            action->setObjectName("flowMotionAction");
            action->setCheckable(true);
            action->setChecked(flow->streakStyle()->animated());
            connect(action, &QAction::toggled, flow->streakStyle(),
                    &OpenSWMM::Render::FlowStreakStyle::setAnimated);
        }
        subMenu.addSeparator();
        QAction *actToggle =
            subMenu.addAction(sub->isVisible() ? tr("Hide %1").arg(sub->displayName())
                                               : tr("Show %1").arg(sub->displayName()));
        subMenu.addSeparator();

        // Slice GUI-2026-05-30 §2 — sublayer reorder.  Up moves toward
        // the top of the paint stack (higher index); Down moves the
        // opposite way.  Moves stay among the row's siblings (its heading,
        // if any) and are disabled at their boundaries.
        QAction *actTop =
            subMenu.addAction(ss->standardIcon(QStyle::SP_TitleBarShadeButton), tr("Move to Top"));
        QAction *actUp = subMenu.addAction(ss->standardIcon(QStyle::SP_ArrowUp), tr("Move Up"));
        QAction *actDown =
            subMenu.addAction(ss->standardIcon(QStyle::SP_ArrowDown), tr("Move Down"));
        QAction *actBottom = subMenu.addAction(ss->standardIcon(QStyle::SP_TitleBarUnshadeButton),
                                               tr("Move to Bottom"));
        int curPos = -1;
        QList<OpenSWMM::Render::ISublayer *> subs;
        const auto siblings = m_model->sublayerSiblings(idx); // display order, top first
        const int sibling = siblings.indexOf(sub), nSiblings = siblings.size();
        if (host) {
            subs = host->sublayers();
            curPos = subs.indexOf(sub);
        }
        const bool movable = host && curPos >= 0 && sibling >= 0;
        actTop->setEnabled(movable && sibling > 0);
        actUp->setEnabled(movable && sibling > 0);
        actDown->setEnabled(movable && sibling < nSiblings - 1);
        actBottom->setEnabled(movable && sibling < nSiblings - 1);
        // A particle trace's rows: Remove Layer on the release geometry takes only that row out
        // of the trace; on the particles it removes the trace.
        QAction *actRemoveS = nullptr;
        if (parentLayer && parentLayer->layerType() == OpenSWMMVisLayer::SWMMParticleTraceLayer) {
            subMenu.addSeparator();
            actRemoveS = subMenu.addAction(
                openswmmvis::ui::IconFactory::icon(QStringLiteral("Clear")), tr("Remove Layer"));
        }

        QAction *picked = subMenu.exec(m_treeView->viewport()->mapToGlobal(pos));
        if (!picked)
            return;
        if (picked == actRemoveS) {
            auto *trace = qobject_cast<openswmmvis::particles::ParticleTraceLayer *>(parentLayer);
            const int row = m_canvas ? m_canvas->layers().indexOf(parentLayer) : -1;
            if (trace && sub == trace->releaseSublayer()) {
                if (m_canvas)
                    m_canvas->undoStack()->push(new RemoveReleaseRowCommand(trace));
            } else if (row >= 0) {
                m_canvas->takeLayer(row); // undoable, as from the layer's own row
            }
        } else if (plotObjects && picked->parent() == plotObjects) {
            emit plotKindObjectRequested(int(feature->category()), picked->text(), output);
        } else if (picked == actAttrTableS) {
            emit attributeTableRequested(subTable);
        } else if (picked == actExportS) {
            emit exportRequested(subExport);
        } else if (picked == actToggle) {
            sub->setVisible(!sub->isVisible());
        } else if (picked == actEditStyle) {
            // Slice U-10 — route to the unified LayerStyleDialog focused
            // on this sublayer's tab via routingId=sub->id().
            if (parentLayer) {
                auto *dlg = new openswmmvis::ui::LayerStyleDialog(parentLayer, sub->id(), this);
                dlg->setAttribute(Qt::WA_DeleteOnClose);
                dlg->show();
            }
        } else if (movable && parentLayer && m_canvas &&
                   (picked == actUp || picked == actDown || picked == actTop ||
                    picked == actBottom)) {
            // Take the paint slot of the sibling the row lands on.
            int landing = sibling;
            if (picked == actUp)
                landing = sibling - 1;
            else if (picked == actDown)
                landing = sibling + 1;
            else if (picked == actTop)
                landing = 0;
            else if (picked == actBottom)
                landing = nSiblings - 1;
            const int target = subs.indexOf(siblings[landing]);
            // Undoable (MoveSublayerCommand); the canvas's
            // sublayerOrderChanged signal rebuilds the model's sub-rows.
            m_canvas->moveSublayer(parentLayer, curPos, target);
        }
        return;
    }

    // ── Kind sub-row (Slice BI-MK.LT + Slice OUT.3) ───────────────────────
    if (m_model->isKindIndex(idx)) {
        OpenSWMMVisLayer *parentLayer = m_model->kindParentLayer(idx);
        auto *swmm = qobject_cast<SWMMModelLayer *>(parentLayer);
        auto *results = qobject_cast<SWMMResultsLayer *>(parentLayer);
        if (!swmm && !results)
            return;
        const int kindOrd = m_model->kindOrdinal(idx);
        const auto cat = static_cast<SWMMModelLayer::Category>(kindOrd);
        const QString kindLabel = SWMMModelLayer::kindKey(cat);
        // (`isLinkKind` was used by the dropped flow-arrow + Style submenu;
        //  preserved here as a no-op reference in case future menu items
        //  need it — silenced via Q_UNUSED below.)
        Q_UNUSED(cat);

        // Slice X.7 — kind-row menu shrinks to the canonical short set:
        //   ☑ Show / Hide <kind>
        //   ──────────
        //   Properties…   (LayerStyleDialog focused on this kind)
        //   Plot timeseries ▸ <object list>
        // The Style ▸ Single / Graduated / Categorized submenu is dropped
        // entirely — the renderer-class swap now lives inside the
        // Symbology tab (§X.3.2).
        QMenu kindMenu(this);
        QStyle *ks = QApplication::style();

        // Show / Hide (only meaningful for model layer; result-layer kinds
        // don't have per-category visibility today).
        QAction *actToggleK = nullptr;
        if (swmm) {
            const Qt::CheckState st = swmm->categoryCheckState(cat);
            actToggleK = kindMenu.addAction(st == Qt::Unchecked ? tr("Show %1").arg(kindLabel)
                                                                : tr("Hide %1").arg(kindLabel));
            kindMenu.addSeparator();
        }

        QAction *actPropsK =
            kindMenu.addAction(ks->standardIcon(QStyle::SP_FileDialogInfoView), tr("Properties…"));

        // FEATURE_LAYER_ROLES_AND_FIELDS_PLAN §7 / §8 — this object type's
        // table (with this run's statistics under a results layer) and export.
        openswmmvis::ui::LayerTreeRow kindRow;
        kindRow.kind = openswmmvis::ui::LayerTreeRow::Kind::ObjectType;
        kindRow.layer = parentLayer;
        kindRow.layerType = int(parentLayer->layerType());
        kindRow.category = kindOrd;
        const auto kindTable = openswmmvis::ui::attributeTableTarget(kindRow);
        const auto kindExport = openswmmvis::ui::layerExportTarget(kindRow);
        kindMenu.addSeparator();
        QAction *actAttrTableK = kindMenu.addAction(tr("Open Attribute Table"));
        actAttrTableK->setEnabled(kindTable.isValid());
        QAction *actExportK = kindMenu.addAction(exportActionText(kindExport, kindLabel));
        actExportK->setEnabled(kindExport.isValid());

        // X.7 — unused renderer-mode / arrow / reset actions retained as
        // nullptrs so the pickedK dispatcher below keeps compiling.
        QAction *actStyleSingle = nullptr;
        QAction *actStyleGraduated = nullptr;
        QAction *actStyleCategorized = nullptr;
        QAction *actArrows = nullptr;
        QAction *actReset = nullptr;
        QAction *actZoomK = nullptr;

        // Slice PT.1 — Plot timeseries submenu. Available on both
        // SWMMModelLayer and SWMMResultsLayer kind rows: the .out file
        // (or live simulation) is what drives the chart, but the model
        // layer has the object name index pre-simulation so users can
        // queue plots even before running.
        QMenu *plotSubmenu = nullptr;
        QList<QAction *> plotObjActs;
        auto *objects = swmm ? swmm : results->modelLayer();
        const int featureCount = objects ? objects->categoryCount(cat) : 0;
        if (objects && featureCount > 0 &&
            (cat == SWMMModelLayer::CatJunctions || cat == SWMMModelLayer::CatOutfalls ||
             cat == SWMMModelLayer::CatStorage || cat == SWMMModelLayer::CatDividers ||
             cat == SWMMModelLayer::CatConduits || cat == SWMMModelLayer::CatPumps ||
             cat == SWMMModelLayer::CatOrifices || cat == SWMMModelLayer::CatWeirs ||
             cat == SWMMModelLayer::CatOutlets || cat == SWMMModelLayer::CatSubcatchments)) {
            kindMenu.addSeparator();
            plotSubmenu =
                kindMenu.addMenu(openswmmvis::ui::IconFactory::icon(QStringLiteral("Chart")),
                                 tr("Plot timeseries…"));
            // Cap to first 50 to keep the menu reasonable on large
            // models. Users can use the Object Browser for full lists.
            const int cap = std::min(featureCount, 50);
            plotObjActs.reserve(cap);
            for (int i = 0; i < cap; ++i) {
                const QString name = objects->objectNameAt(cat, i);
                if (name.isEmpty())
                    continue;
                if (results) {
                    const int outputIndex =
                        cat <= SWMMModelLayer::CatDividers  ? results->nodeOutputIndex(name)
                        : cat <= SWMMModelLayer::CatOutlets ? results->linkOutputIndex(name)
                                                            : results->subcatchOutputIndex(name);
                    if (outputIndex < 0)
                        continue;
                }
                plotObjActs.append(plotSubmenu->addAction(name));
            }
            if (featureCount > cap) {
                plotSubmenu->addSeparator();
                QAction *more = plotSubmenu->addAction(
                    tr("… +%1 more (use Object Browser)").arg(featureCount - cap));
                more->setEnabled(false);
            }
        }

        // Slice X.7 — Reset-to-defaults moves inside the Symbology tab's
        // per-kind editor (a small button next to the renderer-mode combo).
        // The kind-row menu stays tight: Show/Hide + Properties + Plot.
        QAction *pickedK = kindMenu.exec(m_treeView->viewport()->mapToGlobal(pos));
        if (!pickedK)
            return;

        // Use parentLayer (works for both SWMMModelLayer and
        // SWMMResultsLayer) when emitting the style signal so the
        // downstream slot dispatches based on the runtime type.
        if (pickedK == actAttrTableK) {
            emit attributeTableRequested(kindTable);
        } else if (pickedK == actExportK) {
            emit exportRequested(kindExport);
        } else if (pickedK == actPropsK) {
            // Slice U-10 — kind-row "Properties…" routes to the unified
            // LayerStyleDialog focused on this kind's adapter. Routing
            // ids match the convention used by SWMMModelLayer/Results
            // styleSubjects(): "model.<kind>" or "results.<kind>".
            const QString prefix = swmm ? QStringLiteral("model.") : QStringLiteral("results.");
            const QString suffix = [cat]() -> QString {
                switch (cat) {
                case SWMMModelLayer::CatJunctions:
                    return QStringLiteral("junctions");
                case SWMMModelLayer::CatOutfalls:
                    return QStringLiteral("outfalls");
                case SWMMModelLayer::CatStorage:
                    return QStringLiteral("storage");
                case SWMMModelLayer::CatDividers:
                    return QStringLiteral("dividers");
                case SWMMModelLayer::CatConduits:
                    return QStringLiteral("conduits");
                case SWMMModelLayer::CatPumps:
                    return QStringLiteral("pumps");
                case SWMMModelLayer::CatOrifices:
                    return QStringLiteral("orifices");
                case SWMMModelLayer::CatWeirs:
                    return QStringLiteral("weirs");
                case SWMMModelLayer::CatOutlets:
                    return QStringLiteral("outlets");
                case SWMMModelLayer::CatSubcatchments:
                    return QStringLiteral("subcatchments");
                case SWMMModelLayer::CatRainGages:
                    return QStringLiteral("raingages");
                default:
                    return QString();
                }
            }();
            auto *dlg = new openswmmvis::ui::LayerStyleDialog(parentLayer, prefix + suffix, this);
            dlg->setAttribute(Qt::WA_DeleteOnClose);
            dlg->show();
        } else if (actToggleK && pickedK == actToggleK) {
            // Only set on model layer (we only built the action there).
            if (swmm) {
                const Qt::CheckState st = swmm->categoryCheckState(cat);
                swmm->setCategoryVisible(cat, st == Qt::Unchecked);
            }
        } else if (pickedK == actStyleSingle) {
            emit layerKindStyleRequested(parentLayer, kindOrd, QStringLiteral("single"));
        } else if (pickedK == actStyleGraduated) {
            emit layerKindStyleRequested(parentLayer, kindOrd, QStringLiteral("graduated"));
        } else if (pickedK == actStyleCategorized) {
            emit layerKindStyleRequested(parentLayer, kindOrd, QStringLiteral("categorized"));
        } else if (actArrows && pickedK == actArrows) {
            swmm->setLinkArrowsEnabled(cat, !swmm->linkArrowsEnabled(cat));
        } else if (pickedK == actReset) {
            if (swmm)
                swmm->resetKindRendererToDefaults(cat);
            else if (results)
                results->resetKindRendererToDefaults(cat);
        } else if (plotSubmenu && plotObjActs.contains(pickedK)) {
            // Slice PT.1 — Plot timeseries… → emit so SWMMVis pops the
            // AttributePickerMenu and opens the Comparison Plot Dialog.
            emit plotKindObjectRequested(kindOrd, pickedK->text(), results);
        }
        return;
    }

    // ── Layer row ────────────────────────────────────────────────────────
    //
    // Slice X.7 — canonical layer-row context menu.  Same set of actions
    // appears for every layer type; entries that don't apply to the
    // current layer are shown disabled-but-visible so muscle memory
    // remains consistent across types.  Order matches QGIS / ArcGIS Pro.
    OpenSWMMVisLayer *layer = m_model->layerForIndex(idx);
    if (!layer)
        return;

    QMenu menu(this);
    QStyle *s = QApplication::style();

    // Layer-type checks for the disabled-but-visible policy.
    const bool isResults = (qobject_cast<SWMMResultsLayer *>(layer) != nullptr);
    // FEATURE_LAYER_ROLES_AND_FIELDS_PLAN §7 / §8 — one predicate each
    // decides whether the entry is enabled AND what it opens or writes.
    openswmmvis::ui::LayerTreeRow layerRow;
    layerRow.kind = openswmmvis::ui::LayerTreeRow::Kind::Layer;
    layerRow.layer = layer;
    layerRow.layerType = int(layer->layerType());
    const auto tableTarget = openswmmvis::ui::attributeTableTarget(layerRow);
    const auto exportTarget = openswmmvis::ui::layerExportTarget(layerRow);

    // A layer whose file could not be reopened: repairing it comes first.
    auto *missing = qobject_cast<UnavailableLayer *>(layer);
    QAction *actRepair = nullptr;
    if (missing) {
        actRepair = menu.addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Browse")),
                                   tr("Repair Data Source…"));
        actRepair->setObjectName(QStringLiteral("repairDataSourceAction"));
        actRepair->setToolTip(missing->reason());
        menu.addSeparator();
    }

    // Group 1 — navigation
    QAction *actZoom = menu.addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Extent")),
                                      tr("Zoom to Layer"));
    QAction *actOverview = menu.addAction(tr("Show in Overview"));
    actOverview->setEnabled(false); // pending feature
    menu.addSeparator();

    // Group 2 — data inspection
    QAction *actAttrTable = menu.addAction(tr("Open Attribute Table"));
    actAttrTable->setEnabled(tableTarget.isValid());
    // The model's export is a submenu (one entry today, room for more); every
    // other row has one entry named after what it writes.
    QAction *actExport = nullptr;
    if (exportTarget.kind == openswmmvis::ui::LayerExportTarget::Kind::SwmmObjects &&
        !exportTarget.withResults) {
        QMenu *exportMenu = menu.addMenu(tr("Export"));
        actExport = exportMenu->addAction(exportActionText(exportTarget, QString()));
    } else {
        actExport = menu.addAction(exportActionText(exportTarget, QString()));
        actExport->setEnabled(exportTarget.isValid());
    }
    QAction *actFeatureCount = menu.addAction(tr("Show Feature Count"));
    actFeatureCount->setEnabled(false); // pending feature
    auto *results2D = qobject_cast<SWMM2DResultsLayer *>(layer);
    const bool is2DResults = (results2D != nullptr);
    if (results2D) {
        auto *action = menu.addAction(tr("Animate flow streaks"));
        action->setObjectName("flowMotionAction");
        action->setCheckable(true);
        action->setChecked(results2D->flowStreakSublayer()->streakStyle()->animated());
        connect(action, &QAction::toggled, results2D->flowStreakSublayer()->streakStyle(),
                &OpenSWMM::Render::FlowStreakStyle::setAnimated);
    }

    QAction *actPlotTS = nullptr;
    if (isResults) {
        actPlotTS = menu.addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Chart")),
                                   tr("Plot Time Series…"));
    }
    // "Set as Active Results Layer" — makes this the layer every analysis /
    // visualization tool targets. Checkable; checked when it is already active.
    QAction *actSetActive = nullptr;
    if (isResults || is2DResults) {
        actSetActive = menu.addAction(tr("Set as Active Results Layer"));
        actSetActive->setCheckable(true);
        const bool isActive =
            (isResults && qobject_cast<SWMMResultsLayer *>(layer) == m_activeResults1D) ||
            (is2DResults && results2D == m_activeResults2D);
        actSetActive->setChecked(isActive);
    }
    menu.addSeparator();

    // Group 3 — order
    // Slice LTR-2026-09-19 — all four bounded to the layer's own category:
    // the row among its siblings decides what is enabled.
    const int siblingRows = m_model->rowCount(idx.parent());
    QAction *actMoveTop =
        menu.addAction(s->standardIcon(QStyle::SP_TitleBarShadeButton), tr("Move to Top"));
    actMoveTop->setEnabled(idx.row() > 0);
    QAction *actUp = menu.addAction(s->standardIcon(QStyle::SP_ArrowUp), tr("Move Up"));
    actUp->setEnabled(idx.row() > 0);
    QAction *actDown = menu.addAction(s->standardIcon(QStyle::SP_ArrowDown), tr("Move Down"));
    actDown->setEnabled(idx.row() < siblingRows - 1);
    QAction *actMoveBottom =
        menu.addAction(s->standardIcon(QStyle::SP_TitleBarUnshadeButton), tr("Move to Bottom"));
    actMoveBottom->setEnabled(idx.row() < siblingRows - 1);
    menu.addSeparator();

    // Group 4 — lifecycle
    QAction *actRename = menu.addAction(tr("Rename Layer"));
    actRename->setEnabled(false); // pending feature
    QAction *actDuplicate = menu.addAction(tr("Duplicate Layer"));
    actDuplicate->setEnabled(false); // pending feature
    QAction *actRemove = menu.addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Clear")),
                                        tr("Remove Layer"));
    actRemove->setEnabled(!qobject_cast<SWMMModelLayer *>(layer)); // the project's model stays
    menu.addSeparator();

    // Group 5 — query
    QAction *actFilter = menu.addAction(tr("Filter…"));
    actFilter->setEnabled(false); // pending feature
    QAction *actScaleVis = menu.addAction(tr("Set Layer Scale Visibility…"));
    actScaleVis->setEnabled(false); // pending feature
    menu.addSeparator();

    // Group 6 — visibility toggle (kept here near the bottom per QGIS)
    QAction *actToggle = menu.addAction(layer->isVisible() ? tr("Hide Layer") : tr("Show Layer"));
    menu.addSeparator();

    // Group 7 — styling (always the last entries — `Properties…` is the
    // primary action and Styles ▸ is a placeholder for future copy/paste).
    QAction *actProps =
        menu.addAction(s->standardIcon(QStyle::SP_FileDialogInfoView), tr("Properties…"));
    QMenu *stylesMenu =
        menu.addMenu(openswmmvis::ui::IconFactory::icon(QStringLiteral("Style")), tr("Styles"));
    QAction *actEditSymbology = stylesMenu->addAction(tr("Edit Symbology…"));
    QAction *actCopyStyle = stylesMenu->addAction(tr("Copy Style"));
    actCopyStyle->setEnabled(false); // pending feature
    QAction *actPasteStyle = stylesMenu->addAction(tr("Paste Style"));
    actPasteStyle->setEnabled(false); // pending feature

    // Move enable/disable based on canvas position.
    int canvasIdx = -1;
    if (m_canvas)
        for (int i = 0; i < m_canvas->layerCount(); ++i)
            if (m_canvas->layerAt(i) == layer) {
                canvasIdx = i;
                break;
            }
    actUp->setEnabled(m_canvas && canvasIdx >= 0 && canvasIdx < m_canvas->layerCount() - 1);
    actDown->setEnabled(m_canvas && canvasIdx > 0);

    if (auto *output = qobject_cast<SWMMResultsLayer *>(layer)) {
        auto *analysis = menu.addMenu(tr("Flow balance / travel time"));
        for (bool travel : {false, true})
            for (bool upstream : {false, true}) {
                auto *action = analysis->addAction(
                    QStringLiteral("%1 %2…").arg(travel ? tr("Travel time") : tr("Flow balance"),
                                                 upstream ? tr("upstream") : tr("downstream")));
                connect(action, &QAction::triggered, this, [this, output, travel, upstream] {
                    auto *project = m_canvas
                                        ? qobject_cast<SWMMVisProjectWindow *>(m_canvas->parent())
                                        : nullptr;
                    if (project) {
                        project->setActiveResultsLayer(output);
                        openswmmvis::trace::TraceAnalysisDialog::showFor(project, upstream, travel,
                                                                         {}, output);
                    }
                });
            }
    }
    if (auto *trace = qobject_cast<openswmmvis::particles::ParticleTraceLayer *>(layer)) {
        auto *report = menu.addAction(tr("Particle Trace Report…"));
        report->setObjectName(QStringLiteral("particleTraceReportAction"));
        QPointer<openswmmvis::particles::ParticleTraceLayer> guard(trace);
        connect(report, &QAction::triggered, this, [this, guard] {
            if (guard)
                openswmmvis::ui::ParticleTraceReportDialog::showFor(guard, this);
        });
    }
    QAction *picked = menu.exec(m_treeView->viewport()->mapToGlobal(pos));
    if (!picked)
        return;
    if (actRepair && picked == actRepair) {
        if (m_canvas && m_canvas->layers().contains(missing)) // still there after the menu
            emit repairDataSourceRequested(missing);
    }
    else if (picked == actZoom)
        zoomToLayer(layer);
    else if (picked == actAttrTable)
        emit attributeTableRequested(tableTarget);
    else if (picked == actExport)
        emit exportRequested(exportTarget);
    else if (picked == actProps)
        emit layerPropertiesRequested(layer);
    else if (picked == actEditSymbology)
        // Same dialog; the "symbology" sentinel makes it open on the
        // Symbology tab (LayerStyleDialog::focusInitialSubject).
        emit layerPropertiesRequested(layer, QStringLiteral("symbology"));
    else if (actPlotTS && picked == actPlotTS)
        emit plotTimeSeriesFromOutputLayerRequested(qobject_cast<SWMMResultsLayer *>(layer));
    else if (actSetActive && picked == actSetActive) {
        if (auto *r1d = qobject_cast<SWMMResultsLayer *>(layer))
            emit setActiveResultsLayerRequested(r1d);
        else if (auto *r2d = qobject_cast<SWMM2DResultsLayer *>(layer))
            emit setActive2DResultsLayerRequested(r2d);
    } else if (picked == actMoveTop)
        moveSelectedLayerToRow(0);
    else if (picked == actUp)
        onMoveLayerUp();
    else if (picked == actDown)
        onMoveLayerDown();
    else if (picked == actMoveBottom)
        moveSelectedLayerToRow(siblingRows - 1);
    else if (picked == actToggle)
        layer->setVisible(!layer->isVisible());
    else if (picked == actRemove)
        onRemoveSelectedLayer();
}

void LayerTreePanel::setActiveResultsLayer(SWMMResultsLayer *layer)
{
    m_activeResults1D = layer; // check-state only; menu reads it on next open
}

void LayerTreePanel::setActive2DResultsLayer(SWMM2DResultsLayer *layer)
{
    m_activeResults2D = layer;
}

GISRasterLayer *LayerTreePanel::activeTerrain() const
{
    return m_activeTerrain;
}

void LayerTreePanel::setActiveTerrain(GISRasterLayer *layer)
{
    if (m_activeTerrain == layer)
        return;
    m_activeTerrain = layer;
    if (m_treeView)
        m_treeView->viewport()->update();
}

void LayerTreePanel::onSearchTextChanged(const QString &text)
{
    if (!m_proxy)
        return;
    m_proxy->setFilterFixedString(text);
    // No drag-reorder on a filtered tree: hidden siblings make the drop
    // slot ambiguous. The context-menu moves keep working.
    m_treeView->setDragEnabled(text.isEmpty());
    m_treeView->setAcceptDrops(text.isEmpty());
    expandTree();
}

bool LayerTreePanel::focusLayer(OpenSWMMVisLayer *layer)
{
    if (!layer || !m_canvas || !m_canvas->layers().contains(layer))
        return false;
    m_searchEdit->clear();
    const auto index = m_proxy->mapFromSource(m_model->indexForLayer(layer));
    if (!index.isValid())
        return false;
    for (auto parent = index.parent(); parent.isValid(); parent = parent.parent())
        m_treeView->expand(parent);
    m_treeView->setCurrentIndex(index);
    m_treeView->scrollTo(index);
    return true;
}
