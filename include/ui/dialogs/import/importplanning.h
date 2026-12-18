/**
 * @file      importplanning.h
 * @brief     FEATURE_LAYER_TO_SWMM_IMPORT — the pure planning core.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * FEATURE_LAYER_TO_SWMM_IMPORT — the pure planning core. Consumes
 * plain-data source features (already read from OGR and transformed
 * into the model-layer CRS by FeatureLayerImporter) plus a snapshot of
 * the existing model, and produces the dry-run ImportPlan.
 *
 * Deliberately Qt-Core-only (no GDAL, engine, or widget includes) so
 * the endpoint-resolution / conflict / coercion matrix is unit-testable
 * with the lightweight add_swmmvis_unit_test harness.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_DIALOGS_IMPORT_IMPORTPLANNING_H
#define OPENSWMMVIS_UI_DIALOGS_IMPORT_IMPORTPLANNING_H

#include "core/polylinemeasure.h"
#include "ui/dialogs/import/importmapping.h"
#include "ui/dialogs/import/importplan.h"

#include <QHash>
#include <QPointF>
#include <QSet>
#include <QVariant>
#include <QVariantMap>
#include <QVector>

#include <functional>
#include <optional>

namespace openswmmvis::import
{

/*! One source feature reduced to plain data. \c points is the full
 *  geometry in MODEL-layer CRS: for point kinds a single entry; for
 *  line kinds the ordered polyline (first = upstream, last =
 *  downstream). \c attrs maps OGR field name → value (null QVariant
 *  for OGR NULL cells). */
struct SourceFeature {
    long long fid = -1;
    QVector<QPointF> points;
    QVariantMap attrs;
    bool geometryOk = true; ///< false = unusable geometry (empty,
                            ///  multi-part, <2 line points, …)
    QString geometryError;  ///< set when !geometryOk
};

/*! Snapshot of the existing model taken on the main thread before
 *  planning. All coordinates in the model-layer CRS. */
struct ModelSnapshot {
    QHash<QString, QPointF> nodes; ///< node name → coordinate
    QHash<QString, int> nodeTypes; ///< node name → SWMM_NodeType
    QHash<QString, QPointF> gages; ///< gage name → coordinate
    QHash<QString, int> linkTypes; ///< link name → SWMM_LinkType
    /*! Existing link endpoints + interior vertices (model CRS), used to
     *  detect geometryDiffers / endpointsDiffer for updates. */
    struct LinkGeom {
        QString from, to;
        QVector<QPointF> interior;
    };
    QHash<QString, LinkGeom> linkGeoms;
    QHash<QString, double> nodeInverts; ///< node name → invert elevation (model units)
    /// LINK_OFFSETS is ELEVATION: a link offset value is an elevation, not a depth (plan O4).
    bool elevationOffsets = false;
    /// How the model measures link length (CRS kind and units, flow-unit system), for the
    /// derived conduit length.
    openswmmvis::geometry::LengthFrame lengthFrame;
    /// DataObjectRef::Kind → names of the curves / time series of that kind in the project, so a
    /// curve name from a column or a default can be checked before the import writes it.
    QHash<int, QSet<QString>> refNames;
};

/*! The terrain settings the Add Node / Add Link tools use (SWMMVisProjectWindow). */
struct TerrainParams {
    double vertFactor = 1.0; ///< terrain value → model elevation units
    double nodeOffset = 0.0; ///< added to the scaled terrain value for a node invert
    double linkOffset = 0.0; ///< added to the scaled terrain value for a link end invert
    QString terrainName;     ///< display name for the preview messages
};

/*! Terrain value at a model-CRS point, or nullopt off the raster / on nodata. */
using TerrainSampler = std::function<std::optional<double>(const QPointF &)>;

/*! Coerce \p raw to the declared type of \p attr.
 *  - Double/Int: accepts numerics and numeric strings (C then current
 *    locale).
 *  - Enum (attr.enumChoices non-empty): accepts the integer code or a
 *    case-insensitive choice label.
 *  - QString: any convertible value, trimmed.
 *  Returns an invalid QVariant and sets \p errorOut on failure. Null
 *  input returns a null (but valid-type-free) QVariant with ok=true —
 *  callers treat null as "leave engine default / not provided".
 * @param[in] raw Borrowed candidate, invalid/null returns invalid QVariant with success. Numeric
 *   input must be finite/representable before integer rounding; wrapper does not guard overflow.
 * @param[in] attr Declared target type/enum labels; numeric values native target adapter units, no
 *   unit conversion.
 * @param[out] ok REQUIRED nonnull flag, true initially, false conversion/membership failure.
 * @param[out] errorOut Optional explanation set only on failure, not cleared on success/null.
 * @return Enum code from near-integral numeric match(tolerance 1e-9) or case-insensitive trimmed
 *   label; Double from numeric/bool/C-locale/current-locale text; Int from near-integral numeric,
 *   no explicit int-range check. Other types trimmed toString. No finite/range/required validation
 *   beyond enum membership and parsing, no source mutation.
 */
[[nodiscard]] QVariant coerceValue(const QVariant &raw, const TargetAttribute &attr, bool *ok,
                                   QString *errorOut = nullptr);

/*! Build the dry-run plan. Pure function of its inputs.
 *  \p features are in source order; the returned plan has one item per
 *  feature, same order.
 * @param[in] mapping Borrowed target mapping/options; unique identifier MUST bind a source COLUMN,
 *   constant name default ignored. selectedFeaturesOnly filtering belongs to caller, not performed
 *   here.
 * @param[in] snapshot Borrowed exact-case existing-name/type/geometry snapshot, coordinates in
 *   MODEL CRS. Assumed coherent; no engine access/revalidation.
 * @param[in] features Borrowed source-order features already transformed to MODEL CRS; point uses
 *   first coordinate, links require >=2 and ordered upstream→downstream. geometryOk gate trusted,
 *   no finite-coordinate/geometric validity checks.
 * @return One planned item per feature, same order, recounted Create/Update/Skip/Error counters; no
 *   engine/GDAL/UI/undo/file mutation.
 * @note Name and geometry/attribute coercion validated BEFORE conflicts, so even Skip-existing can
 *   error on bad incoming data. Duplicate guard reserves only prior successful Create/Update/Skip
 *   names, case-sensitive; failed row does not reserve. Raw blank/null source attribute falls back
 *   default (Create only); omitted/null leaves engine defaults. Heat values additionally range checked, other
 *   numeric ranges deferred. Existing type mismatch Update retains only invertElev/tag for nodes,
 *   tag for links, never converts type. updateAttributes=false clears attrs; updateGeometry detects
 *   coordinate 1e-6 component epsilon/interior-vertices only. Rain-gage position update remains
 *   unsupported in planner; links never rewire endpoints. No attr equality comparison, nonempty
 *   mapped attrs still plan Update.
 * @note Attribute values. Every item coerces its non-blank mapped cells (so bad source data fails
 *   even a Skip). A Create then fills each remaining row: the derived value when the binding's
 *   derive flag is set (conduit length from the from-node position, interior vertices and
 *   to-node position, measured in snapshot.lengthFrame; terrain rows are listed in terrainKeys and
 *   keep the default until applyTerrainDerivations), else the default value, else nothing (the
 *   object's creation default). An Update writes mapped cells only, plus a derived conduit length
 *   when updateGeometry changes the polyline. Rows whose whenKey condition does not hold are
 *   dropped. On a Create, a required row that applies and has no value is an Error, except a curve
 *   or series reference, which only warns (the property grid can assign it later) — a pump with
 *   no curve is the ideal pump. A reference that names no object of its kind in
 *   snapshot.refNames is an Error ("*" is the ideal pump).
 * @note New link endpoints resolve column exact name FIRST, then closest existing/pending node
 *   within squared tolerance, then auto-create junction at original endpoint. Constant endpoint
 *   binding defaults ignored. Negative tolerance squares to positive, ties go to the smaller name.
 *   Auto names prefix+counter avoid node/pending/successful-source names, not gage/link namespaces.
 *   Pending auto nodes reused by later features; failure/equal endpoints removes auto nodes created
 *   for that row, counter not rewound. Caller must execute snapshot-compatible plan or regenerate
 *   after source/model changes.
 */
[[nodiscard]] ImportPlan buildImportPlan(const ImportMapping &mapping,
                                         const ModelSnapshot &snapshot,
                                         const QVector<SourceFeature> &features);

/*! Fill the terrain-derived values of a plan, with the Add Node / Add Link tools' formulas:
 *  node invert = z × vertFactor + nodeOffset; node max depth = max(0, z × vertFactor − invert);
 *  link end offset = max(0, z × vertFactor + linkOffset − end node invert), z sampled at the end
 *  node's position. Junctions the plan auto-creates at link ends get the node invert and max
 *  depth too (autoNodeInverts / autoNodeMaxDepths) whenever a sampler is given.
 * @param[in,out] plan Plan from buildImportPlan; only Create items change.
 * @param[in] kind The mapping's target kind the plan was built for.
 * @param[in] snapshot Same snapshot the plan was built from: end node positions and inverts.
 * @param[in] sample Terrain sampler, or an empty function when the project has no terrain.
 * @param[in] params Vertical factor and offsets.
 * @note Where the terrain gives no value (no terrain, off the raster, nodata) the row keeps its
 *   default value, or the creation default when it has none, and the item says so. A max depth
 *   derived from a mapped or default invert uses that invert. Pure apart from \p plan; calls
 *   \p sample on the calling thread.
 */
void applyTerrainDerivations(ImportPlan &plan, TargetKind kind, const ModelSnapshot &snapshot,
                             const TerrainSampler &sample, const TerrainParams &params);

} // namespace openswmmvis::import

#endif // OPENSWMMVIS_UI_DIALOGS_IMPORT_IMPORTPLANNING_H
