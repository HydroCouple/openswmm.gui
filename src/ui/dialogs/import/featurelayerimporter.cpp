/**
 * @file      featurelayerimporter.cpp
 * @brief     FEATURE_LAYER_TO_SWMM_IMPORT — controller between the import dialog (view) and the
 *            model side (GISVectorLayer source, SWMMModelLayer target).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/import/featurelayerimporter.h"
#include "ui/heatpropertyedit.h"
#include "ui/linkoffsetdisplay.h" // elevationMode (plan O4)

#include "layers/gisrasterlayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/importcommands.h"
#include "map/imapsurface.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "map/spatialreferencesystem.h"

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_gages.h>
#include <openswmm/engine/openswmm_spatial.h>

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QPointer>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>

namespace openswmmvis::import
{

// ===========================================================================
// Construction
// ===========================================================================

FeatureLayerImporter::FeatureLayerImporter(GISVectorLayer *source, SWMMModelLayer *target,
                                           IMapSurface *canvas, ImportMapping mapping,
                                           QObject *parent)
    : QObject(parent), m_source(source), m_target(target), m_canvas(canvas),
      m_mapping(std::move(mapping))
{
}

// ===========================================================================
// Phase 1 — main-thread capture
// ===========================================================================

SourceSpec FeatureLayerImporter::sourceSpec() const
{
    SourceSpec spec;
    if (!m_source)
        return spec;

    spec.filePath = m_source->filePath();
    spec.layerName = m_source->ogrLayerName();
    spec.filterExpr = m_source->filterExpression();
    spec.selectedOnly = m_mapping.selectedFeaturesOnly;
    if (spec.selectedOnly)
        spec.selectedFids = m_source->selectedFeatureIds();

    if (const SpatialReferenceSystem *srs = m_source->srs())
        spec.sourceWkt = srs->toWkt();
    if (m_target)
        if (const SpatialReferenceSystem *dst = m_target->srs())
            spec.targetWkt = dst->toWkt();

    // The planner reads only bound columns (endpoint columns are bindings too).
    for (const AttributeBinding &b : m_mapping.bindings)
        if (!b.sourceField.isEmpty() && !spec.neededFields.contains(b.sourceField))
            spec.neededFields.append(b.sourceField);
    return spec;
}

ModelSnapshot FeatureLayerImporter::captureModelSnapshot() const
{
    ModelSnapshot snap;
    if (!m_target)
        return snap;
    SWMM_Engine eng = m_target->engine();
    if (!eng)
        return snap;

    const int nNodes = swmm_node_count(eng);
    for (int i = 0; i < nNodes; ++i) {
        const char *id = swmm_node_id(eng, i);
        if (!id)
            continue;
        const QString name = QString::fromUtf8(id);
        double x = 0.0, y = 0.0;
        swmm_spatial_get_node_coord(eng, i, &x, &y);
        int type = 0;
        swmm_node_get_type(eng, i, &type);
        snap.nodes.insert(name, QPointF(x, y));
        snap.nodeTypes.insert(name, type);
        double invert = 0.0;
        swmm_node_get_invert_elev(eng, i, &invert);
        snap.nodeInverts.insert(name, invert);
    }
    snap.elevationOffsets = linkoffsetdisplay::elevationMode(eng);

    const int nGages = swmm_gage_count(eng);
    for (int i = 0; i < nGages; ++i) {
        const char *id = swmm_gage_id(eng, i);
        if (!id)
            continue;
        double x = 0.0, y = 0.0;
        swmm_spatial_get_gage_coord(eng, i, &x, &y);
        snap.gages.insert(QString::fromUtf8(id), QPointF(x, y));
    }

    const int nLinks = swmm_link_count(eng);
    for (int i = 0; i < nLinks; ++i) {
        const char *id = swmm_link_id(eng, i);
        if (!id)
            continue;
        const QString name = QString::fromUtf8(id);
        int type = 0;
        swmm_link_get_type(eng, i, &type);
        snap.linkTypes.insert(name, type);

        ModelSnapshot::LinkGeom geom;
        int fromIdx = -1, toIdx = -1;
        if (swmm_link_get_from_node(eng, i, &fromIdx) == 0 && fromIdx >= 0)
            if (const char *fn = swmm_node_id(eng, fromIdx))
                geom.from = QString::fromUtf8(fn);
        if (swmm_link_get_to_node(eng, i, &toIdx) == 0 && toIdx >= 0)
            if (const char *tn = swmm_node_id(eng, toIdx))
                geom.to = QString::fromUtf8(tn);

        // cachedLinkPolyline returns endpoints + interior in layer CRS;
        // strip the endpoints to get the interior list.
        const QVector<QPointF> poly = m_target->cachedLinkPolyline(i);
        if (poly.size() > 2)
            geom.interior = poly.mid(1, poly.size() - 2);
        snap.linkGeoms.insert(name, geom);
    }

    snap.lengthFrame = m_target->lengthFrame();
    const QHash<int, QStringList> refs = referenceNames(m_target);
    for (auto it = refs.constBegin(); it != refs.constEnd(); ++it)
        snap.refNames.insert(it.key(), QSet<QString>(it.value().begin(), it.value().end()));
    return snap;
}

TerrainSampler FeatureLayerImporter::terrainSampler(GISRasterLayer *terrain,
                                                    const SWMMModelLayer *model)
{
    if (!terrain || !model)
        return {};
    const QPointer<GISRasterLayer> guard(terrain);
    const SpatialReferenceSystem *srs = model->srs();
    return [guard, srs](const QPointF &p) -> std::optional<double> {
        if (!guard)
            return std::nullopt;
        bool ok = false;
        const double z = guard->valueAt(p.x(), p.y(), srs, 1, &ok);
        return ok ? std::optional<double>(z) : std::nullopt;
    };
}

QHash<int, QStringList> FeatureLayerImporter::referenceNames(const SWMMModelLayer *layer)
{
    QHash<int, QStringList> names;
    if (!layer)
        return names;
    // The picker's table-type filters (DataObjectPickerEditor): TIDAL 6, STORAGE 1,
    // PUMP1..5 7-11, RATING 3, TIMESERIES 0.
    names.insert(kRefTidalCurve, layer->tableIdsOfType(6));
    names.insert(kRefStorageCurve, layer->tableIdsOfType(1));
    names.insert(kRefPumpCurve, layer->tableIdsOfTypes({7, 8, 9, 10, 11}));
    names.insert(kRefRatingCurve, layer->tableIdsOfType(3));
    names.insert(kRefTimeSeries, layer->tableIdsOfType(0));
    return names;
}

// ===========================================================================
// Phase 2 — worker-safe feature read
// ===========================================================================

namespace
{

/**
 * @param[in] feat Required borrowed live OGRFeature, not retained/owned.
 * @param[in] fieldIdx Required valid field index with definition, no bounds/null guard.
 * @return Invalid for unset/null; Boolean subtype bool, Int int, Int64 qlonglong, Real double, all
 *   other OGR types UTF-8 field string. No geometry/units conversion, source mutation or ownership
 *   transfer.
 */
QVariant ogrFieldToVariant(OGRFeature *feat, int fieldIdx)
{
    if (!feat->IsFieldSetAndNotNull(fieldIdx))
        return {};
    const OGRFieldDefn *defn = feat->GetFieldDefnRef(fieldIdx);
    switch (defn->GetType()) {
    case OFTInteger:
        if (defn->GetSubType() == OFSTBoolean)
            return QVariant(feat->GetFieldAsInteger(fieldIdx) != 0);
        return QVariant(feat->GetFieldAsInteger(fieldIdx));
    case OFTInteger64:
        return QVariant(static_cast<qlonglong>(feat->GetFieldAsInteger64(fieldIdx)));
    case OFTReal:
        return QVariant(feat->GetFieldAsDouble(fieldIdx));
    default:
        return QVariant(QString::fromUtf8(feat->GetFieldAsString(fieldIdx)));
    }
}

} // namespace

QVector<SourceFeature> FeatureLayerImporter::readSourceFeatures(const SourceSpec &spec,
                                                                QString *errorOut)
{
    QVector<SourceFeature> out;

    GDALDataset *ds = static_cast<GDALDataset *>(GDALOpenEx(spec.filePath.toUtf8().constData(),
                                                            GDAL_OF_VECTOR | GDAL_OF_READONLY,
                                                            nullptr, nullptr, nullptr));
    if (!ds) {
        if (errorOut)
            *errorOut = tr("Could not open \"%1\" as a vector datasource.").arg(spec.filePath);
        return out;
    }
    const std::unique_ptr<GDALDataset> closer(ds);

    OGRLayer *layer = spec.layerName.isEmpty()
                          ? ds->GetLayer(0)
                          : ds->GetLayerByName(spec.layerName.toUtf8().constData());
    if (!layer) {
        if (errorOut)
            *errorOut = tr("Layer \"%1\" not found in \"%2\".").arg(spec.layerName, spec.filePath);
        return out;
    }

    if (!spec.filterExpr.isEmpty())
        layer->SetAttributeFilter(spec.filterExpr.toUtf8().constData());

    // CRS transform (source → model). Both sides use the repo-wide
    // OAMS_TRADITIONAL_GIS_ORDER convention (spatialreferencesystem.cpp).
    OGRCoordinateTransformation *ct = nullptr;
    OGRSpatialReference srcSRS, dstSRS;
    if (!spec.sourceWkt.isEmpty() && !spec.targetWkt.isEmpty()) {
        const QByteArray src8 = spec.sourceWkt.toUtf8();
        const QByteArray dst8 = spec.targetWkt.toUtf8();
        if (srcSRS.importFromWkt(src8.constData()) == OGRERR_NONE &&
            dstSRS.importFromWkt(dst8.constData()) == OGRERR_NONE) {
            srcSRS.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
            dstSRS.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
            if (!srcSRS.IsSame(&dstSRS))
                ct = OGRCreateCoordinateTransformation(&srcSRS, &dstSRS);
        }
    }

    // Field index → attribute name, resolved once: only the columns the mapping reads.
    const OGRFeatureDefn *layerDefn = layer->GetLayerDefn();
    QVector<QPair<int, QString>> fieldsToRead;
    if (spec.neededFields.isEmpty()) {
        for (int i = 0; i < layerDefn->GetFieldCount(); ++i)
            fieldsToRead.append({i, QString::fromUtf8(layerDefn->GetFieldDefn(i)->GetNameRef())});
    } else {
        for (const QString &name : spec.neededFields) {
            const int i = layerDefn->GetFieldIndex(name.toUtf8().constData());
            if (i >= 0)
                fieldsToRead.append({i, name});
        }
    }

    layer->ResetReading();
    OGRFeature *feat = nullptr;
    while ((feat = layer->GetNextFeature()) != nullptr) {
        const std::unique_ptr<OGRFeature, decltype(&OGRFeature::DestroyFeature)> featCloser(
            feat, &OGRFeature::DestroyFeature);

        const long long fid = static_cast<long long>(feat->GetFID());
        if (spec.selectedOnly && !spec.selectedFids.contains(fid))
            continue;

        SourceFeature sf;
        sf.fid = fid;

        for (const auto &[index, name] : fieldsToRead)
            sf.attrs.insert(name, ogrFieldToVariant(feat, index));

        OGRGeometry *g = feat->GetGeometryRef();
        if (!g || g->IsEmpty()) {
            sf.geometryOk = false;
            sf.geometryError = tr("feature has no geometry");
            out.append(sf);
            continue;
        }

        const OGRwkbGeometryType flat = wkbFlatten(g->getGeometryType());
        const OGRLineString *line = nullptr;
        const OGRPoint *pt = nullptr;

        switch (flat) {
        case wkbPoint:
            pt = g->toPoint();
            break;
        case wkbMultiPoint: {
            const OGRMultiPoint *mp = g->toMultiPoint();
            if (mp->getNumGeometries() == 1)
                pt = mp->getGeometryRef(0)->toPoint();
            else {
                sf.geometryOk = false;
                sf.geometryError =
                    tr("multi-point with %1 parts is not importable").arg(mp->getNumGeometries());
            }
            break;
        }
        case wkbLineString:
            line = g->toLineString();
            break;
        case wkbMultiLineString: {
            const OGRMultiLineString *ml = g->toMultiLineString();
            if (ml->getNumGeometries() == 1)
                line = ml->getGeometryRef(0)->toLineString();
            else {
                sf.geometryOk = false;
                sf.geometryError = tr("multi-part polyline with %1 parts is not importable")
                                       .arg(ml->getNumGeometries());
            }
            break;
        }
        default:
            sf.geometryOk = false;
            sf.geometryError = tr("unsupported geometry type \"%1\"")
                                   .arg(QString::fromUtf8(OGRGeometryTypeToName(flat)));
            break;
        }

        if (pt) {
            double x = pt->getX(), y = pt->getY();
            if (ct)
                ct->Transform(1, &x, &y);
            sf.points.append(QPointF(x, y));
        } else if (line) {
            const int n = line->getNumPoints();
            sf.points.reserve(n);
            for (int i = 0; i < n; ++i) {
                double x = line->getX(i), y = line->getY(i);
                if (ct)
                    ct->Transform(1, &x, &y);
                sf.points.append(QPointF(x, y));
            }
        }

        out.append(sf);
    }

    if (ct)
        OGRCoordinateTransformation::DestroyCT(ct);
    return out;
}

// ===========================================================================
// Phase 3 — main-thread execute (one undo macro)
// ===========================================================================

namespace
{

/*! Target key → adapter property for one kind, built once per execute (the registry's
 *  attribute() lookup rebuilds and translates the whole attribute list on every call).
 * @param[in] kind Target kind whose registry rows are read.
 * @return Keys of rows with a nonempty adapterProperty, excluding heat.* rows (those go through
 *   the heat edit funnel).
 */
QHash<QString, QString> adapterPropertyByKey(TargetKind kind)
{
    QHash<QString, QString> byKey;
    for (const TargetAttribute &ta : ImportTargetRegistry::attributesFor(kind))
        if (!ta.adapterProperty.isEmpty() && !ta.key.startsWith(QLatin1String("heat.")))
            byKey.insert(ta.key, ta.adapterProperty);
    return byKey;
}

/*! Translate targetKey → adapter-property map for one item.
 * @param[in] propertyByKey Lookup from adapterPropertyByKey for the plan's kind.
 * @param[in] byTargetKey Borrowed coerced target-key/value map, not modified.
 * @return New map keyed by adapter property, without heat.* and unknown keys. QVariantMap
 *   iteration gives key order; a later duplicate adapter property overwrites an earlier one. No
 *   setter invoked, source/engine write or unit conversion.
 */
QVariantMap adapterValues(const QHash<QString, QString> &propertyByKey,
                          const QVariantMap &byTargetKey)
{
    QVariantMap byProperty;
    for (auto it = byTargetKey.constBegin(); it != byTargetKey.constEnd(); ++it) {
        const auto property = propertyByKey.constFind(it.key());
        if (property != propertyByKey.constEnd())
            byProperty.insert(property.value(), it.value());
    }
    return byProperty;
}

/*! Whether the engine holds an object of \p kindBit named \p name. Used instead of the layer's
 *  name maps, which are stale for objects added inside a BulkEdit scope.
 */
bool engineHas(SWMM_Engine eng, quint8 kindBit, const QString &name)
{
    const QByteArray id = name.toUtf8();
    if (kindBit == SWMMModelLayer::kKindLink)
        return swmm_link_index(eng, id.constData()) >= 0;
    if (kindBit == SWMMModelLayer::kKindGage)
        return swmm_gage_index(eng, id.constData()) >= 0;
    return swmm_node_index(eng, id.constData()) >= 0;
}

} // namespace

ImportPlan FeatureLayerImporter::execute(const ImportPlan &plan,
                                         const std::function<bool(int, int)> &progress)
{
    ImportPlan result = plan;
    if (!m_target || !m_canvas || !m_canvas->undoStack())
        return result;
    SWMM_Engine eng = m_target->engine();
    if (!eng)
        return result;

    const TargetKind kind = m_mapping.kind;
    const bool linkKind = ImportTargetRegistry::isLinkKind(kind);
    const bool gageKind = (kind == TargetKind::RainGage);
    const quint8 kindBit = linkKind   ? SWMMModelLayer::kKindLink
                           : gageKind ? SWMMModelLayer::kKindGage
                                      : SWMMModelLayer::kKindNode;
    const QHash<QString, QString> propertyByKey = adapterPropertyByKey(kind);

    QUndoStack *stack = m_canvas->undoStack();
    const int total = result.items.size();
    const QString label = tr("Import %1 %2 object(s)")
                              .arg(result.createCount + result.updateCount)
                              .arg(ImportTargetRegistry::kindLabel(kind));

    // Every child is created with the batch as parent and applied at once; the batch replays
    // them inside one bulk scope on undo/redo.
    auto *batch = new ImportBatchCommand(m_target, m_canvas, label);

    // Heat values go through one shared-funnel call after the loop (one heat snapshot instead
    // of one per item); remember which items carried them.
    QVector<OpenSWMMVis::HeatPropertyEdit> heatEdits;
    QVector<int> heatItems;

    // The layer's per-add cache rebuilds and signals wait for the bulk scope to close. The
    // scope closes before each progress report: the callback may pump events (a modal
    // progress dialog does), and paint must never see the caches mid-batch. Reports are
    // throttled so the scope closes — an O(model) rebuild — rarely; the interval grows when
    // a close is slow so the rebuilds stay a small share of the run.
    std::optional<SWMMModelLayer::BulkEdit> bulk(std::in_place, m_target);
    ObjectDefaultsApplier::BatchScope defaults;
    // Only the 2D canvas has refresh timers to hold; the 3D surface has none.
    auto *mapCanvas = qobject_cast<MapCanvas *>(m_canvas->surfaceWidget());
    if (mapCanvas)
        mapCanvas->suspendRefresh();
    QElapsedTimer sinceReport;
    sinceReport.start();
    qint64 reportEveryMs = 100;

    for (int i = 0; i < total; ++i) {
        PlannedItem &item = result.items[i];
        const int done = i + 1;
        bool keepGoing = true;
        if (progress && (done == 1 || sinceReport.elapsed() >= reportEveryMs)) {
            QElapsedTimer closeCost;
            closeCost.start();
            bulk.reset();
            reportEveryMs = std::max<qint64>(100, 4 * closeCost.elapsed());
            keepGoing = progress(done, total);
            bulk.emplace(m_target);
            sinceReport.restart();
        }

        if (item.action == PlannedItem::Action::Skip || item.action == PlannedItem::Action::Error) {
            if (!keepGoing)
                break;
            continue;
        }

        if (item.action == PlannedItem::Action::Create) {
            // Auto-created endpoint junctions first (links only).
            // Terrain values from the preview's terrain pass, when it found any.
            for (int n = 0; n < item.autoNodeNames.size(); ++n) {
                const QString &nodeName = item.autoNodeNames.at(n);
                const double invert =
                    n < item.autoNodeInverts.size() ? item.autoNodeInverts[n] : 0.0;
                (new AddNodeCommand(m_target, nodeName, /*Junction*/ 0, item.autoNodePos.at(n).x(),
                                    item.autoNodePos.at(n).y(), m_canvas,
                                    std::isfinite(invert) ? invert : 0.0, batch))
                    ->redo();
                if (!engineHas(eng, SWMMModelLayer::kKindNode, nodeName)) {
                    item.action = PlannedItem::Action::Error;
                    item.messages << tr("engine rejected junction \"%1\"").arg(nodeName);
                    break;
                }
                if (n < item.autoNodeMaxDepths.size() && std::isfinite(item.autoNodeMaxDepths[n]))
                    (new SetAdapterPropertiesCommand(
                         m_target, SWMMModelLayer::kKindNode, nodeName,
                         {{QStringLiteral("maxDepth"), item.autoNodeMaxDepths[n]}}, {}, m_canvas,
                         batch))
                        ->redo();
            }
            if (item.action == PlannedItem::Action::Error) {
                if (!keepGoing)
                    break;
                continue;
            }

            QUndoCommand *add = nullptr;
            if (linkKind)
                add = new AddLinkCommand(
                    m_target, item.name, ImportTargetRegistry::swmmLinkType(kind), item.fromNode,
                    item.toNode, item.interiorVertices, m_canvas, 0.0, 0.0, batch);
            else if (gageKind)
                add = new AddGageCommand(m_target, item.name, item.x, item.y, m_canvas, batch);
            else
                add = new AddNodeCommand(m_target, item.name,
                                         ImportTargetRegistry::swmmNodeType(kind), item.x, item.y,
                                         m_canvas, 0.0, batch);
            add->redo();

            if (!engineHas(eng, kindBit, item.name)) {
                item.action = PlannedItem::Action::Error;
                item.messages << tr("engine rejected \"%1\"").arg(item.name);
                if (!keepGoing)
                    break;
                continue;
            }

            // No old values: undoing the add removes the object and its values together.
            const QVariantMap newVals = adapterValues(propertyByKey, item.attributeValues);
            if (!newVals.isEmpty())
                (new SetAdapterPropertiesCommand(m_target, kindBit, item.name, newVals, {},
                                                 m_canvas, batch))
                    ->redo();
        } else { // Update
            const QVariantMap newVals = adapterValues(propertyByKey, item.attributeValues);
            if (!newVals.isEmpty()) {
                const QVariantMap oldVals =
                    SetAdapterPropertiesCommand::readValues(m_target, kindBit, item.name, newVals);
                if (oldVals.isEmpty()) {
                    item.action = PlannedItem::Action::Error;
                    item.messages << tr("\"%1\" no longer exists").arg(item.name);
                    if (!keepGoing)
                        break;
                    continue;
                }
                (new SetAdapterPropertiesCommand(m_target, kindBit, item.name, newVals, oldVals,
                                                 m_canvas, batch))
                    ->redo();
            }

            // Updated objects existed before this run and adds only append, so the layer's
            // name maps still resolve them inside the bulk scope.
            if (item.geometryDiffers && m_mapping.updateGeometry) {
                if (linkKind) {
                    const int idx = m_target->linkIndex(item.name);
                    if (idx >= 0) {
                        const QVector<QPointF> poly = m_target->cachedLinkPolyline(idx);
                        const QVector<QPointF> oldInterior =
                            poly.size() > 2 ? poly.mid(1, poly.size() - 2) : QVector<QPointF>();
                        (new SetLinkVerticesCommand(m_target, item.name, oldInterior,
                                                    item.interiorVertices, m_canvas, batch))
                            ->redo();
                    }
                } else if (!gageKind) {
                    const int idx = m_target->nodeIndex(item.name);
                    double oldX = 0.0, oldY = 0.0;
                    if (idx >= 0 && m_target->cachedNodeCoord(idx, &oldX, &oldY)) {
                        (new MoveNodeCommand(m_target, idx, oldX, oldY, item.x, item.y, {},
                                             m_canvas, batch))
                            ->redo();
                    }
                }
                // Rain-gage geometry updates are deferred (no
                // applyGageMove in the layer API today); the planner
                // never sets geometryDiffers for gages.
            }
        }

        bool carriesHeat = false;
        for (auto it = item.attributeValues.cbegin(); it != item.attributeValues.cend(); ++it) {
            const int attr = OpenSWMMVis::heatPropertyIndex(it.key());
            if (attr >= 0) {
                heatEdits.append({attr, linkKind ? SWMM_HEAT_SCOPE_LINK : SWMM_HEAT_SCOPE_NODE,
                                  item.name, it.value()});
                carriesHeat = true;
            }
        }
        if (carriesHeat)
            heatItems.append(i);
        if (!keepGoing)
            break;
    }

    bulk.reset(); // one cache rebuild + one set of signals for the whole tail of the run
    if (mapCanvas)
        mapCanvas->resumeRefresh();

    if (batch->childCount() == 0 && heatEdits.isEmpty()) {
        delete batch; // nothing applied: no empty undo step
    } else {
        // One undo step: the batch, plus the heat edits the shared funnel pushes after it.
        stack->beginMacro(label);
        stack->push(batch); // first redo is a no-op; the children are already applied
        QString error;
        if (!heatEdits.isEmpty() && !OpenSWMMVis::applyHeatPropertyEdits(
                                        m_target, heatEdits, stack,
                                        tr("Assign heat properties from %1")
                                            .arg(m_source ? m_source->name() : tr("feature layer")),
                                        &error)) {
            for (int i : heatItems) {
                result.items[i].action = PlannedItem::Action::Error;
                result.items[i].messages.append(error);
            }
        }
        stack->endMacro();
        m_target->markEdited();
    }

    m_canvas->invalidate(IMapSurface::Scene | IMapSurface::Overlay,
                         QStringLiteral("feature-import"));

    result.recount();
    return result;
}

} // namespace openswmmvis::import
