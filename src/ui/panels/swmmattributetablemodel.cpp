/**
 * @file      swmmattributetablemodel.cpp
 * @brief     Per-category tabular model over the active SWMMModelLayer.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "core/attributevalue.h"
#include "plugins/extensionattributes.h"
#include "ui/properties/attributegroups.h"
#include "core/displaynumber.h"
#include "ui/panels/swmmattributetablemodel.h"
#include "ui/heatpropertyedit.h"
#include "ui/frozengroundfields.h"
#include <memory>
#include <variant>
#include <QDir>

#include "core/unitsystem.h"
#include "layers/gwsourcesummary.h"  // G5 — node Groundwater Sources cell
#include "layers/swmmresultslayer.h" // dynamics columns' output source
#include "render/sublayers/feature/featuresublayer.h"      // R4: the row's attribute
#include "render/sublayers/feature/featuresublayerstyle.h" // R4
#include "ui/models/userflagsmodel.h"
#include "ui/properties/culvertcodes.h"       // ATTRIBUTE_EDITOR_WIRING Phase 0
#include "ui/properties/culvertconduit.h"     // the culvert code chooser's conduit
#include "ui/properties/dataobjectref.h"      // pump-curve picker cell
#include "ui/properties/usageeditref.h"
#include "layers/nodestructureedits.h"
#include "layers/inheritedpropertyedits.h"
#include "ui/subcatchloadingfields.h"
#include "ui/properties/groundwatersummary.h" // Groundwater cell summary text
#include "ui/properties/rainintervalref.h"    // DA.2 parity — H:MM interval helpers
#include "ui/properties/linkcompoundeditref.h"
#include "ui/properties/linkendpointref.h"
#include "ui/properties/nodecompoundeditref.h"
#include "ui/properties/subcatchcompoundeditref.h" // Phase 3 compound cells
#include "ui/properties/userflagseditref.h"        // per-object User Flags cell
#include "ui/properties/storageshapegeom.h"        // storage-shape dimension applicability
#include "ui/properties/xsectrecord.h"             // whole-section Undo record
#include "ui/properties/xsectshapegeom.h"          // inline xsect-geom applicability
#include "sectiongeometry/sectiongeometryregistry.h" // XPOLYGON curve lookup by name
#include "ui/util/externalcolumnfile.h"            // rain-file column enumeration

#include <QGuiApplication>
#include <QHash>
#include <QPalette>
#include <QUndoCommand>
#include <QUndoStack>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

#include <openswmm/engine/openswmm_2d.h> // [2D_NODE_COUPLING] type column
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_gages.h>
#include <openswmm/engine/openswmm_infrastructure.h>
#include <openswmm/engine/openswmm_inflows.h>
#include <openswmm/engine/openswmm_initial_quality.h>
#include <openswmm/engine/openswmm_reactions.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_model.h> // gage data-file path registry
#include "ui/linkoffsetdisplay.h"           // mode-aware offset accessors
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_pollutants.h>
#include <openswmm/engine/openswmm_quality.h>
#include <openswmm/engine/openswmm_spatial.h>
#include <openswmm/engine/openswmm_subcatchments.h>
#include <openswmm/engine/openswmm_tables.h> // pump-curve picker cell
#include <openswmm/engine/openswmm_xsect.h>

namespace
{

using openswmmvis::ColumnSpec;
using openswmmvis::EditorKind;
using openswmmvis::UnitKind;

// What kind of engine entity backs a setter — used to pick the
// right `swmm_*_index` for the name → idx lookup at commit time.
enum class EntityKind { Node, Link, Subcatch, Gage };

/**
 * @param[in] engine Borrowed engine forwarded to C API; handle/lifecycle errors follow API.
 * @param[in] kind Expected Node/Link/Subcatch/Gage namespace.
 * @param[in] name Borrowed UTF-8 identifier, requirements forwarded to selected C API.
 * @return Typed engine index or -1 for unknown/unmapped/failure, no ownership pin/source mutation.
 */
int indexForName(SWMM_Engine engine, EntityKind kind, const char *name)
{
    switch (kind) {
    case EntityKind::Node:
        return swmm_node_index(engine, name);
    case EntityKind::Link:
        return swmm_link_index(engine, name);
    case EntityKind::Subcatch:
        return swmm_subcatch_index(engine, name);
    case EntityKind::Gage:
        return swmm_gage_index(engine, name);
    }
    return -1;
}

// Which entity kind a category's rows are. Lets a cell resolve its engine
// index straight from the row (SWMMModelLayer::soaIndexAt) instead of
// re-deriving it from the name — the name path cost a QString copy, a
// toUtf8() heap allocation and an engine hash probe on EVERY cell.
/**
 * @param[in] cat Spatial category, sentinel/unsupported gives nullopt.
 * @return Node for four node kinds, Link for five link kinds, Subcatch/Gage directly. Pure mapping,
 *   no source query.
 */
std::optional<EntityKind> entityKindForCategory(SWMMModelLayer::Category cat)
{
    switch (cat) {
    case SWMMModelLayer::CatJunctions:
    case SWMMModelLayer::CatOutfalls:
    case SWMMModelLayer::CatStorage:
    case SWMMModelLayer::CatDividers:
        return EntityKind::Node;
    case SWMMModelLayer::CatConduits:
    case SWMMModelLayer::CatPumps:
    case SWMMModelLayer::CatOrifices:
    case SWMMModelLayer::CatWeirs:
    case SWMMModelLayer::CatOutlets:
        return EntityKind::Link;
    case SWMMModelLayer::CatSubcatchments:
        return EntityKind::Subcatch;
    case SWMMModelLayer::CatRainGages:
        return EntityKind::Gage;
    default:
        return std::nullopt;
    }
}

// Engine index for a category row.
//
// Takes the layer's O(1) soaIndexAt() path when the column's entity kind
// is the category's own kind — which is the case for every column today,
// since each setter tag's prefix matches its EntityKind 1:1 and a
// category's schema only uses its own prefix. A cross-kind column would
// fall back to the old name lookup rather than silently read a
// neighboring object, so the fast path is correct by construction and
// not merely by audit.
/**
 * @param[in] layer Optional borrowed source, null -1.
 * @param[in] cat Current spatial category.
 * @param[in] row Zero-based current display row.
 * @param[in] kind Expected getter/setter namespace.
 * @return O(1) source soaIndexAt for matching kind/category, otherwise typed name lookup, -1
 *   missing/empty. No engine-index copying across source projects; caller preserves matching
 *   engine/SoA coherence.
 */
int engineIndexFor(SWMMModelLayer *layer, SWMMModelLayer::Category cat, int row, EntityKind kind)
{
    if (!layer)
        return -1;
    if (entityKindForCategory(cat) == kind)
        return layer->soaIndexAt(cat, row);
    const QString name = layer->objectNameAt(cat, row);
    if (name.isEmpty())
        return -1;
    return indexForName(layer->engine(), kind, name.toUtf8().constData());
}

// Phase 3 of docs/USER_FLAGS_UI_PLAN_2026-06-03.md — column-key prefix
// and category → [USER_FLAG_VALUES] ObjectType token mapping for the
// per-flag columns. Categories without a token (none today) get no
// flag columns.
SWMMObjectRef overrideTarget(SWMMModelLayer::Category category, const QString &name)
{
    const int kind = SWMMModelLayer::kindBitForCategory(category);
    return {kind == SWMMModelLayer::kKindNode ? SWMMObjectRef::Node :
            kind == SWMMModelLayer::kKindLink ? SWMMObjectRef::Link :
            kind == SWMMModelLayer::kKindCatch ? SWMMObjectRef::Subcatchment : SWMMObjectRef::RainGage, name};
}

const QString kUserFlagKeyPrefix = QStringLiteral("userflag:");

// Initial-quality UI round — column-key prefix for the per-constituent
// [INITIAL_QUALITY] override columns on node / link categories.
const QString kInitQualityKeyPrefix = QStringLiteral("initq:");

// YES/NO [OPTIONS] probe — gates the reserved water-age / temperature
// initial-quality columns (mirrors InitialQualityDialog::optionOn).
/**
 * @param[in] engine Optional borrowed source, null false.
 * @param[in] key Required option token passed to engine options_get, not retained.
 * @return True only successful 16-byte query equal EXACT uppercase YES; error/other value false. No
 *   option/source write.
 */
bool optionYes(SWMM_Engine engine, const char *key)
{
    char buf[16] = {0};
    if (!engine || swmm_options_get(engine, key, buf, sizeof(buf)) != SWMM_OK)
        return false;
    return std::strcmp(buf, "YES") == 0;
}

/**
 * @param[in] cat Spatial category, unsupported empty.
 * @return NODE/LINK/SUBCATCHMENT/GAGE exact engine token, no source lookup or ownership transfer.
 */
QString userFlagObjectType(SWMMModelLayer::Category cat)
{
    switch (cat) {
    case SWMMModelLayer::CatJunctions:
    case SWMMModelLayer::CatOutfalls:
    case SWMMModelLayer::CatStorage:
    case SWMMModelLayer::CatDividers:
        return QStringLiteral("NODE");
    case SWMMModelLayer::CatConduits:
    case SWMMModelLayer::CatPumps:
    case SWMMModelLayer::CatOrifices:
    case SWMMModelLayer::CatWeirs:
    case SWMMModelLayer::CatOutlets:
        return QStringLiteral("LINK");
    case SWMMModelLayer::CatSubcatchments:
        return QStringLiteral("SUBCATCHMENT");
    case SWMMModelLayer::CatRainGages:
        return QStringLiteral("GAGE");
    default:
        return QString();
    }
}

// Helper — read-only column.
/**
 * @param[in] key Exact identify/key token copied.
 * @param[in] label Header label copied.
 * @return ReadOnly identify-map column, empty setter. No source/engine access, ownership transfer,
 *   normalization or model notification.
 */
ColumnSpec ro(const QString &key, const QString &label)
{
    ColumnSpec c;
    c.key = key;
    c.label = label;
    return c;
}

// Helper — editable name column (col 0 in every schema).
/**
 * @return Text Name column with rename setter, intended column zero. No source query, uniqueness
 *   validation or mutation during creation.
 */
ColumnSpec nameCol()
{
    ColumnSpec c;
    c.key = QStringLiteral("Name");
    c.label = QStringLiteral("Name");
    c.editor = EditorKind::Text;
    c.setter = QStringLiteral("rename");
    return c;
}

ColumnSpec xsectShapeCol(int linkType = SWMM_LINK_CONDUIT)
{
    ColumnSpec spec;
    spec.key = QStringLiteral("Shape");
    spec.label = QStringLiteral("Cross-section Shape");
    spec.setter = QStringLiteral("link_xsect_shape");
    spec.editor = EditorKind::Enum;
    for (const auto &shape : openswmmvis::kXsectShapes)
        if (openswmmvis::regulatorXsectAllowed(linkType, shape.engineId))
            spec.enumValues.append(QVariant(QVariantList{QString::fromLatin1(shape.name), shape.engineId}));
    spec.tooltip = QObject::tr("Choose a numeric cross-section shape, or use Transect Profile or Street Profile "
                              "to assign a named section. Custom shape replacement uses its dedicated editor. "
                              "Undo restores each selected link's section.");
    if (linkType != SWMM_LINK_CONDUIT)
        spec.tooltip = QObject::tr("Choose a legal regulator shape. Weir type follows its section. "
                                  "Other dimensions remain per link; newly required zero dimensions start at 1. "
                                  "Undo restores each selected link's complete section.");
    return spec;
}

ColumnSpec endpointCol(bool upstream)
{
    ColumnSpec c;
    c.key = upstream ? QStringLiteral("From node") : QStringLiteral("To node");
    c.label = upstream ? QStringLiteral("From Node") : QStringLiteral("To Node");
    c.editor = EditorKind::LinkEndpoint;
    c.setter = upstream ? QStringLiteral("link_from_node") : QStringLiteral("link_to_node");
    c.tooltip = upstream ? QObject::tr("Upstream node. Type a node ID to search.")
                         : QObject::tr("Downstream node. Type a node ID to search.");
    return c;
}

// DB.5 — free-form `[TAGS]` label, editable text. Single helper so every
// node/link/subcatch category gets the same column shape.
/**
 * @param[in] setterTag Exact entity-specific tag setter token.
 * @return Editable Text Tag metadata, no engine query/write; plain tag is not object rename or
 *   selection identity.
 */
ColumnSpec tagCol(const QString &setterTag)
{
    ColumnSpec c;
    c.key = QStringLiteral("Tag");
    c.label = QStringLiteral("Tag");
    c.editor = EditorKind::Text;
    c.setter = setterTag;
    return c;
}

// Read-only column that still reads through an engine getter.
//
// `ro()` columns take their value from the identifyByName map; that map is
// built per row and can't carry every computed / post-run number without
// making a plain identify expensive. A getter-only tag keeps the read lazy
// (one engine call, only for cells actually painted) while staying
// non-editable: EditorKind::ReadOnly is what flags() and
// commitValueDirect() test, and neither consults the tag.
/**
 * @param[in] key Exact identify/key token copied.
 * @param[in] label Header label copied.
 * @param[in] getterTag Getter-only dispatch token retained in setter field.
 * @param[in] unit Semantic unit, default None.
 * @return ReadOnly getter-dispatch column despite nonempty setter token. No source/engine access,
 *   ownership transfer, normalization or model notification.
 */
ColumnSpec roGet(const QString &key, const QString &label, const QString &getterTag,
                 UnitKind unit = UnitKind::None)
{
    ColumnSpec c;
    c.key = key;
    c.label = label;
    c.editor = EditorKind::ReadOnly;
    c.setter = getterTag;
    c.unit = unit;
    return c;
}

// ATTRIBUTE_EDITOR_WIRING Phase 1 — integer editable column
// (IntegerDelegate / QSpinBox). First user: conduit Barrels.
/**
 * @param[in] key Exact identify/key token copied.
 * @param[in] label Header label copied.
 * @param[in] setter Int dispatch tag.
 * @param[in] minVal Editor integer minimum, not generic int-commit clamp.
 * @param[in] maxVal Editor integer maximum, no local validation.
 * @return Integer column, Numeric bounds copied as doubles. No source/engine access, ownership
 *   transfer, normalization or model notification.
 */
ColumnSpec intCol(const QString &key, const QString &label, const QString &setter, int minVal,
                  int maxVal)
{
    ColumnSpec c;
    c.key = key;
    c.label = label;
    c.editor = EditorKind::Integer;
    c.setter = setter;
    c.minValue = minVal;
    c.maxValue = maxVal;
    return c;
}

// Helper — numeric editable column.
/**
 * @param[in] key Exact identify/key token copied.
 * @param[in] label Header label copied.
 * @param[in] setter Double dispatch tag.
 * @param[in] minVal Double editor/commit lower bound, default -infinity.
 * @param[in] maxVal Double editor/commit upper bound, default +infinity.
 * @param[in] decimals Editor precision, default 4, no data rounding.
 * @param[in] unit Semantic display-unit class, default None.
 * @param[in] step Positive explicit step else columnStep derives from decimals.
 * @return Numeric column with copied range/unit/step metadata. No source/engine access, ownership
 *   transfer, normalization or model notification.
 */
ColumnSpec num(const QString &key, const QString &label, const QString &setter,
               double minVal = -std::numeric_limits<double>::infinity(),
               double maxVal = std::numeric_limits<double>::infinity(), int decimals = 4,
               UnitKind unit = UnitKind::None, double step = 0.0)
{
    ColumnSpec c;
    c.key = key;
    c.label = label;
    c.editor = EditorKind::Numeric;
    c.setter = setter;
    c.minValue = minVal;
    c.maxValue = maxVal;
    c.decimals = decimals;
    c.unit = unit;
    c.step = step;
    return c;
}

// Round-4 follow-up 2026-05-12 — resolve the semantic unit kind to
// the display string for the active flow-units system.  Returns an
// empty string for UnitKind::None so headers/tooltips drop the
// suffix entirely.  Falls back to US-customary when no project is
// bound (UnitSystem::instance()->isSI() returns false in that case).
/**
 * @param[in] kind Semantic unit class, unknown/None empty.
 * @return Active global UnitSystem labels, US fallback ft/ft²/ac/ft³/ft/s/CFS/in/in/hr, percent
 *   invariant. No source-specific unit check or numeric conversion.
 */
QString unitLabel(UnitKind kind)
{
    auto *us = UnitSystem::instance();
    const bool si = us && us->isSI();
    switch (kind) {
    case UnitKind::None:
        return {};
    case UnitKind::Length:
        return us ? us->lengthLabel() : QStringLiteral("ft");
    case UnitKind::Area:
        return si ? QStringLiteral("m²") : QStringLiteral("ft²");
    case UnitKind::SubcatchArea:
        return si ? QStringLiteral("ha") : QStringLiteral("ac");
    case UnitKind::Volume:
        return us ? us->volumeLabel() : QStringLiteral("ft³");
    case UnitKind::Velocity:
        return us ? us->velocityLabel() : QStringLiteral("ft/s");
    case UnitKind::FlowRate:
        return us ? us->flowUnitLabel() : QStringLiteral("CFS");
    case UnitKind::Depression:
        return si ? QStringLiteral("mm") : QStringLiteral("in");
    case UnitKind::Percent:
        return QStringLiteral("%");
    case UnitKind::Rate:
        return si ? QStringLiteral("mm/hr") : QStringLiteral("in/hr");
    case UnitKind::Temperature:
        return si ? QStringLiteral("°C") : QStringLiteral("°F");
    }
    return {};
}

// Helper — enum editable column.  Sub-type / configuration enums
// (OutfallType, FlapGate, PumpInitState, CulvertCode) — NOT the
// object-type columns (Node type / Link type stay read-only per
// user rule 2026-05-11).
/**
 * @param[in] key Exact identify/key token copied.
 * @param[in] label Header label copied.
 * @param[in] setter Int dispatch tag.
 * @param[in] values Copied nested[label,data]choice pairs; no membership validation.
 * @return Enum column. No source/engine access, ownership transfer, normalization or model
 *   notification.
 */
ColumnSpec enumCol(const QString &key, const QString &label, const QString &setter,
                   const QVariantList &values)
{
    ColumnSpec c;
    c.key = key;
    c.label = label;
    c.editor = EditorKind::Enum;
    c.setter = setter;
    c.enumValues = values;
    if (setter == QLatin1String("node_outfall_type"))
        c.tooltip = QObject::tr("Choose Free, Normal or Fixed. Use Tidal Curve or Stage Time Series "
                               "for named boundaries. A newly Fixed boundary starts at its invert elevation.");
    if (setter == QLatin1String("node_storage_shape"))
        c.tooltip = QObject::tr("Use Storage Curve for a named Tabular shape. Geometric shapes retain valid "
                               "dimensions, or start at 1 when the existing dimensions are invalid. "
                               "Undo restores the previous geometry.");
    return c;
}

// Forward declarations for the enum pair-list builders defined
// further below.  `schemaForCategory` calls them, so they need
// to be visible at parse time.
/**
 * @return New ordered [label,stored-code] choice list: FREE0,NORMAL1,FIXED2,TIDAL3,TIMESERIES4.
 *   Display labels static Latin-1, not translated here; no source read/write or membership
 *   validation.
 */
QVariantList outfallTypeValues();
/**
 * @return New ordered [label,stored-code] choice list: NO0/YES1. Display labels static Latin-1, not
 *   translated here; no source read/write or membership validation.
 */
QVariantList yesNoValues();
/**
 * @return New ordered [label,stored-code] choice list: NONE0,MANHOLE1,GRATE2,CURB3,OPEN4,OUTFALL5.
 *   Display labels static Latin-1, not translated here; no source read/write or membership
 *   validation.
 */
QVariantList coupling2DTypeValues();
QVariantList makePair(const char *label, int data);
/**
 * @return New ordered [label,stored-code] choice list: OFF0/ON1. Display labels static Latin-1, not
 *   translated here; no source read/write or membership validation.
 */
QVariantList offOnValues();
/**
 * @return New choice pairs: no-inlet-control 0 then shared HDS-5 table code/labels in declared
 *   order, including descriptive names. No range hardcoding beyond first zero, source query or
 *   write.
 */
QVariantList culvertCodeValues();
/**
 * @return New ordered [label,stored-code] choice list: CUTOFF0,OVERFLOW1,TABULAR2,WEIR3. Display
 *   labels static Latin-1, not translated here; no source read/write or membership validation.
 */
QVariantList dividerTypeValues();
// Slice AG.4 — storage geometry shape enum.
/**
 * @return New ordered [label,stored-code] choice list:
 *   TABULAR0,FUNCTIONAL1,CYLINDRICAL2,CONICAL3,PARABOLIC4,PYRAMIDAL5. Display labels static
 *   Latin-1, not translated here; no source read/write or membership validation.
 */
QVariantList storageShapeValues();
/**
 * @return New ordered [label,stored-code] choice list:
 *   HORTON0,MODIFIED_HORTON1,GREEN_AMPT2,MODIFIED_GREEN_AMPT3,CURVE_NUMBER4. Display labels static
 *   Latin-1, not translated here; no source read/write or membership validation.
 */
QVariantList infilModelValues();
// ATTRIBUTE_EDITOR_WIRING Phase 1 — link sub-type enums.
/**
 * @return New ordered [label,stored-code] choice list: SIDE0/BOTTOM1. Display labels static
 *   Latin-1, not translated here; no source read/write or membership validation.
 */
QVariantList orificeTypeValues();
/**
 * @return New ordered [label,stored-code] choice list:
 *   TRANSVERSE0,SIDEFLOW1,V-NOTCH2,TRAPEZOIDAL3,ROADWAY4. Display labels static Latin-1, not
 *   translated here; no source read/write or membership validation.
 */
QVariantList weirTypeValues();
/**
 * @return New ordered [label,stored-code] choice list:
 *   FUNCTIONAL/DEPTH1,TABULAR/DEPTH3,FUNCTIONAL/HEAD0,TABULAR/HEAD2 in legacy display order.
 *   Display labels static Latin-1, not translated here; no source read/write or membership
 *   validation.
 */
QVariantList outletRatingTypeValues();
// ATTRIBUTE_EDITOR_WIRING parity pass — rain gage enums.
/**
 * @return New ordered [label,stored-code] choice list: INTENSITY0,VOLUME1,CUMULATIVE2. Display
 *   labels static Latin-1, not translated here; no source read/write or membership validation.
 */
QVariantList gageRainTypeValues();
/**
 * @return New ordered [label,stored-code] choice list: TIMESERIES0/FILE1. Display labels static
 *   Latin-1, not translated here; no source read/write or membership validation.
 */
QVariantList gageDataSourceValues();
/**
 * @return New ordered [label,stored-code] choice list: IN0/MM1. Display labels static Latin-1, not
 *   translated here; no source read/write or membership validation.
 */
QVariantList gageRainUnitsValues();
/**
 * @return New ordered [label,stored-code] choice list: AUTO-DETECT-1,STANDARD5,MULTI-COLUMN6, other
 *   internal file grammars omitted. Display labels static Latin-1, not translated here; no source
 *   read/write or membership validation.
 */
QVariantList gageFileFormatValues();

// Compound-attribute column (Inflows / DWF / RDII / Treatment). The
// cell holds a NodeCompoundEditRef built live in data(); the delegate
// (CompoundEditDelegate) instantiates a NodeCompoundEditButton that
// reuses the same NodeCompoundEditDialog the Property Browser opens.
// The `setter` tag is a sentinel — actual writes happen inside the
// dialog via swmm_rdii_add / swmm_treatment_set / etc., so the table
// model's commitValueDirect path just refreshes the row when the
// delegate fires setData (so other columns reflecting the same engine
// state stay current).
//
// §S.SC.1.c (2026-05-25) — the same Compound editor kind also drives
// link-side compound cells. The setter tag's prefix
// ("node_*" vs "link_*") is what `data()` keys off to decide whether
// to build a `NodeCompoundEditRef` (→ NodeCompoundEditDialog) or a
// `LinkCompoundEditRef` (→ LinkCompoundEditDialog). The delegate
// (`CompoundEditDelegate`) dispatches on the cell-value type, so both
// kinds round-trip through the same delegate without a second
// EditorKind enumerator.
/**
 * @param[in] key Exact identify/key token copied.
 * @param[in] label Header label copied.
 * @param[in] setterTag Typed-ref dispatch token; known scalar-name references set queryable true,
 *   dialog summary refs false.
 * @return Compound column; actual variant type and engine-write/refresh behavior chosen by
 *   data/commit paths. No source/engine access, ownership transfer, normalization or model
 *   notification.
 */
ColumnSpec compoundCol(const QString &key, const QString &label, const QString &setterTag)
{
    ColumnSpec c;
    c.key = key;
    c.label = label;
    c.editor = EditorKind::Compound;
    c.setter = setterTag;
    c.queryable = QStringList{"gage_series_ref",           "link_pump_curve_ref",
                              "node_outfall_route_to_ref", "node_storage_curve_ref",
                              "node_outfall_tidal_ref",    "node_outfall_timeseries_ref",
                              "subcatch_rain_gage_ref",    "subcatch_outlet_ref",
                              "subcatch_snowpack_ref",     "subcatch_aquifer_ref"}
                      .contains(setterTag);
    if (setterTag == QLatin1String("link_xsect_transect_ref") ||
        setterTag == QLatin1String("link_xsect_street_ref")) c.queryable = true;
    return c;
}

// §S.SC.1.c — Short summary string for a link's [XSECTIONS] state,
// used as the read-only label on the XSection compound cell so the
// user sees "CIRCULAR (3.0 ft)" / "IRREGULAR (Creek-A)" without
// opening the dialog. Mirrors LinkCompoundEditDialog::computeXsectSummary
// but pure (no dialog member access) so the table can call it cell-
// by-cell.
/**
 * @param[in] eng Optional borrowed engine, null empty.
 * @param[in] linkIdx Current zero-based link, negative empty.
 * @return Shape and native g1[/g2] with four significant digits, IRREGULAR rounded g1 resolves
 *   transect ID or dash; empty get_xsect failure, unknown shape UNKNOWN. No unit suffix,
 *   shape/type-specific geom dimensional conversion or source mutation. Assumes finite index-like
 *   g1 before lround.
 */
QString xsectSummaryFor(SWMM_Engine eng, int linkIdx)
{
    if (!eng || linkIdx < 0)
        return QString();
    int shape = 0;
    double g1 = 0, g2 = 0, g3 = 0, g4 = 0;
    if (swmm_link_get_xsect(eng, linkIdx, &shape, &g1, &g2, &g3, &g4) != SWMM_OK)
        return QString();

    if (shape == SWMM_XSECT_POLYGON)
        return openswmmvis::xsectPolygonSummary(eng, g1, g3);
    if (shape == SWMM_XSECT_CUSTOM)
        return openswmmvis::xsectCustomSummary(eng, g1, g2);
    const QString shapeName = openswmmvis::xsectShapeName(shape);
    const QString shapeStr = shapeName.isEmpty() ? QStringLiteral("UNKNOWN") : shapeName;

    // IRREGULAR: geom1 is the transect index — resolve to name so the
    // cell isn't cryptic.
    if (shape == openswmmvis::kXsectIrregularId) {
        const int tIdx = static_cast<int>(std::lround(g1));
        QString txName;
        if (tIdx >= 0 && tIdx < swmm_transect_count(eng)) {
            if (const char *id = swmm_transect_id(eng, tIdx))
                txName = QString::fromUtf8(id);
        }
        return QStringLiteral("%1 (%2)").arg(shapeStr,
                                             txName.isEmpty() ? QStringLiteral("—") : txName);
    }
    if (g2 > 0.0)
        return QStringLiteral("%1 (%2 × %3)").arg(shapeStr).arg(g1, 0, 'g', 4).arg(g2, 0, 'g', 4);
    return QStringLiteral("%1 (%2)").arg(shapeStr).arg(g1, 0, 'g', 4);
}

// Slice DB — coordinate columns, now editable. Setters route through
// `SWMMModelLayer::applyNodeMove` (special-cased in `commitValueDirect`)
// because swmm_spatial_set_node_coord is a two-arg setter that doesn't
// fit the single-double SetterEntry shape, AND because applyNodeMove is
// what refreshes the cached scene coords + attached-link bboxes so the
// canvas tracks the edit without waiting for a geometry rebuild.
/**
 * @return Editable X coordinate for node namespace, native project-map units, editor +/-1e12/four
 *   decimals. Setter sentinel routes through layer move preserving other axis, no engine write or
 *   coordinate lookup during construction.
 */
ColumnSpec nodeCoordX()
{
    return num(QStringLiteral("X"), QStringLiteral("X Coordinate"), QStringLiteral("node_coord_x"),
               -1e12, 1e12, 4, UnitKind::None);
}
/**
 * @return Editable Y coordinate for node namespace, native project-map units, editor +/-1e12/four
 *   decimals. Setter sentinel routes through layer move preserving other axis, no engine write or
 *   coordinate lookup during construction.
 */
ColumnSpec nodeCoordY()
{
    return num(QStringLiteral("Y"), QStringLiteral("Y Coordinate"), QStringLiteral("node_coord_y"),
               -1e12, 1e12, 4, UnitKind::None);
}

// Rain-gage coordinate columns — the [SYMBOLS] twin of nodeCoordX/Y. Same
// shape and the same reason for the special case in commitValueDirect:
// swmm_spatial_set_gage_coord takes both coordinates, and applyGageMove is
// what keeps the cached scene point in step with the engine.
/**
 * @return Editable X coordinate for gage namespace, native project-map units, editor +/-1e12/four
 *   decimals. Setter sentinel routes through layer move preserving other axis, no engine write or
 *   coordinate lookup during construction.
 */
ColumnSpec gageCoordX()
{
    return num(QStringLiteral("X"), QStringLiteral("X Coordinate"), QStringLiteral("gage_coord_x"),
               -1e12, 1e12, 4, UnitKind::None);
}
/**
 * @return Editable Y coordinate for gage namespace, native project-map units, editor +/-1e12/four
 *   decimals. Setter sentinel routes through layer move preserving other axis, no engine write or
 *   coordinate lookup during construction.
 */
ColumnSpec gageCoordY()
{
    return num(QStringLiteral("Y"), QStringLiteral("Y Coordinate"), QStringLiteral("gage_coord_y"),
               -1e12, 1e12, 4, UnitKind::None);
}

// Slice DB — read-only INPUT-TIME computed columns shared by all four node
// categories. These are geometry the engine derives as links connect, so
// they belong next to the inputs they're derived from. The post-run
// statistics that used to live in this block moved to
// `nodeDynamicsBlock()`, which `dynamicsForCategory()` appends last.
/**
 * @return Crown elevation/project length, full volume/project volume and degree count, read-only
 *   input-time computed getters. Metadata only, no engine/results query, initialization or
 *   guaranteed zero fallback.
 */
QList<ColumnSpec> nodeComputedBlock()
{
    return {
        roGet(QStringLiteral("Crown elev"), QStringLiteral("Crown Elev."),
              QStringLiteral("node_crown_elev"), UnitKind::Length),
        roGet(QStringLiteral("Full volume"), QStringLiteral("Full Volume"),
              QStringLiteral("node_full_volume"), UnitKind::Volume),
        roGet(QStringLiteral("Degree"), QStringLiteral("Connected Links"),
              QStringLiteral("node_degree")),
    };
}

// ---------------------------------------------------------------------------
// Dynamics blocks — post-run summary statistics.
//
// Every one of these reads an engine statistics vector, so all of them are
// zero until a run has been initialized. They are appended AFTER the input
// attributes and after the user-flag columns (see appendDynamicsColumns), so
// the left of the table is always the model you can edit and the right is
// always what the last run produced.
// ---------------------------------------------------------------------------

/**
 * @return Max depth/length, overflow/project flow, flooded volume and flooded time HOURS, read-only
 *   post-run tags. Metadata only, no engine/results query, initialization or guaranteed zero
 *   fallback.
 */
QList<ColumnSpec> nodeDynamicsBlock()
{
    return {
        roGet(QStringLiteral("Max depth (stat)"), QStringLiteral("Max Depth (Sim.)"),
              QStringLiteral("node_stat_max_depth"), UnitKind::Length),
        roGet(QStringLiteral("Max overflow"), QStringLiteral("Max Overflow"),
              QStringLiteral("node_stat_max_overflow"), UnitKind::FlowRate),
        roGet(QStringLiteral("Vol flooded"), QStringLiteral("Vol. Flooded"),
              QStringLiteral("node_stat_vol_flooded"), UnitKind::Volume),
        roGet(QStringLiteral("Time flooded (hr)"), QStringLiteral("Time Flooded (hr)"),
              QStringLiteral("node_stat_time_flooded")),
        // Owner 2026-12-10 (R4): the value the run's row colors by at the displayed step; the
        // header names that attribute (offsetModeLabel) and the step's change repaints it. The
        // _stat_ tag keeps it in this read-only block (Output Summary).
        roGet(QStringLiteral("Step value"), QStringLiteral("Step Value"),
              QStringLiteral("node_stat_step_value")),
    };
}

// Shared by all five link categories. `Max filling` is the engine's
// max-depth / full-depth ratio, so it is dimensionless rather than a length.
/**
 * @return Max flow, max velocity, depth/full-depth ratio, total flow volume and surcharge HOURS,
 *   read-only tags in project units. Metadata only, no engine/results query, initialization or
 *   guaranteed zero fallback.
 */
QList<ColumnSpec> linkDynamicsBlock()
{
    return {
        roGet(QStringLiteral("Max flow (stat)"), QStringLiteral("Max Flow (Sim.)"),
              QStringLiteral("link_stat_max_flow"), UnitKind::FlowRate),
        roGet(QStringLiteral("Max velocity"), QStringLiteral("Max Velocity"),
              QStringLiteral("link_stat_max_velocity"), UnitKind::Velocity),
        roGet(QStringLiteral("Max filling"), QStringLiteral("Max/Full Depth"),
              QStringLiteral("link_stat_max_filling")),
        roGet(QStringLiteral("Flow volume"), QStringLiteral("Total Flow Volume"),
              QStringLiteral("link_stat_vol_flow"), UnitKind::Volume),
        roGet(QStringLiteral("Surcharge time (hr)"), QStringLiteral("Time Surcharged (hr)"),
              QStringLiteral("link_stat_surcharge_time")),
        roGet(QStringLiteral("Step value"), QStringLiteral("Step Value"),
              QStringLiteral("link_stat_step_value")), // R4
    };
}

// Pump-only utilization statistics, appended after the shared link block.
/**
 * @return Pump cycles/count, on-time HOURS and pumped volume/project volume, read-only tags. Cycle
 *   tooltip records report-step lower-bound reconstruction; no run sampling here. Metadata only, no
 *   engine/results query, initialization or guaranteed zero fallback.
 */
QList<ColumnSpec> pumpDynamicsBlock()
{
    ColumnSpec cycles = roGet(QStringLiteral("Pump cycles"), QStringLiteral("Pump Cycles"),
                              QStringLiteral("link_stat_pump_cycles"));
    // Unlike its neighbors this one can be badly low, not just slightly, so
    // say so where the user will see it. Reconstructing cycles from an output
    // file cannot see a pump that switches off and back on entirely between
    // two report times — see SWMMResultsLayer::linkStatPumpCycles.
    cycles.tooltip =
        QObject::tr("Number of pump start-ups.\n\n"
                    "Counted from the results file at REPORT-step resolution, so this is "
                    "a lower bound: a pump that cycles off and back on between two report "
                    "times is not visible. Shorten REPORT_STEP for an exact count.");
    return {
        cycles,
        roGet(QStringLiteral("Pump on time (hr)"), QStringLiteral("Pump On Time (hr)"),
              QStringLiteral("link_stat_pump_on_time")),
        roGet(QStringLiteral("Pump volume"), QStringLiteral("Volume Pumped"),
              QStringLiteral("link_stat_pump_volume"), UnitKind::Volume),
    };
}

/**
 * @return Total precipitation/runoff VOLUMES and peak runoff/project flow rate, read-only tags.
 *   Metadata only, no engine/results query, initialization or guaranteed zero fallback.
 */
QList<ColumnSpec> subcatchDynamicsBlock()
{
    return {
        roGet(QStringLiteral("Total precip"), QStringLiteral("Total Precipitation"),
              QStringLiteral("subcatch_stat_precip"), UnitKind::Volume),
        roGet(QStringLiteral("Runoff volume"), QStringLiteral("Total Runoff Volume"),
              QStringLiteral("subcatch_stat_runoff_vol"), UnitKind::Volume),
        roGet(QStringLiteral("Peak runoff"), QStringLiteral("Peak Runoff Rate"),
              QStringLiteral("subcatch_stat_max_runoff"), UnitKind::FlowRate),
        roGet(QStringLiteral("Step value"), QStringLiteral("Step Value"),
              QStringLiteral("subcatch_stat_step_value")), // R4
    };
}

// The dynamics columns for a category, or an empty list where the engine
// keeps no statistics (rain gages). Appended after everything else so the
// block is always the right-hand end of the table.
/**
 * @param[in] cat Spatial category; rain gages/unsupported have no block.
 * @return Node block, common link block plus pump-specific for Pumps, or subcatch block. No
 *   source/run read, copied metadata order preserved.
 */
QList<ColumnSpec> dynamicsForCategory(SWMMModelLayer::Category cat)
{
    switch (cat) {
    case SWMMModelLayer::CatJunctions:
    case SWMMModelLayer::CatOutfalls:
    case SWMMModelLayer::CatStorage:
    case SWMMModelLayer::CatDividers:
        return nodeDynamicsBlock();
    case SWMMModelLayer::CatPumps: {
        QList<ColumnSpec> cols = linkDynamicsBlock();
        cols.append(pumpDynamicsBlock());
        return cols;
    }
    case SWMMModelLayer::CatConduits:
    case SWMMModelLayer::CatOrifices:
    case SWMMModelLayer::CatWeirs:
    case SWMMModelLayer::CatOutlets:
        return linkDynamicsBlock();
    case SWMMModelLayer::CatSubcatchments:
        return subcatchDynamicsBlock();
    default:
        return {};
    }
}

// Node parameters remain optional text tokens: blank restores inheritance.
// Numeric scalar metadata preserves numeric sorting without fabricating defaults.
QList<ColumnSpec> nodeCouplingColumns(SWMMModelLayer::Category cat)
{
    auto types = coupling2DTypeValues();
    const bool outfall = cat == SWMMModelLayer::CatOutfalls;
    for (int i = types.size() - 1; i >= 0; --i) {
        const int type = types[i].toList()[1].toInt();
        if (type < 0)
            continue;
        if ((outfall && type != 0 && type != 5) || (!outfall && type == 5) ||
            (type == 4 && cat != SWMMModelLayer::CatStorage))
            types.removeAt(i);
    }
    QList<ColumnSpec> cols = {
        enumCol("2D coupleable", "2D Coupleable", "node_2d_coupleable", yesNoValues()),
        enumCol("2D coupling", nodecoupling2d::typeColumnLabel(), "node_2d_coupling_type", types)};
    cols[0].tooltip = "YES permits mesh mapping; NO sets NONE and clears structure overrides. "
                      "Enabling restores the class default. Run Remap 1D↔2D to update the map.";
    cols[1].tooltip = "Changing structure clears its parameter overrides. Geometry and mapping "
                      "are separate; select the structure before pasting its parameters.";
    const QMap<QString, QString> hints = {
        {"D", "Positive diameter; default 1.2 m / 4 ft. WEIR_ORIFICE geometry."},
        {"PERIMETER", "Positive effective weir length; blank derives it from the structure."},
        {"AREA", "Positive opening area. Authored mesh-map Area takes precedence."},
        {"CHAMBER_AREA", "Positive above-rim chamber plan area; storage nodes retain their curve."},
        {"LID_OPEN_FRACTION",
         "Fraction > 0 and <= 1; default 1. Scales opening area and weir length."},
        {"CREST",
         "NODE_RIM uses invert + full depth; MESH_BED uses the mapped bed; MAX/MIN compare both."},
        {"LAW",
         "Inherit global law. ORIFICE uses map/global Cd and Area; WEIR_ORIFICE uses structure geometry."},
        {"COEFFS",
         "WEIR_ORIFICE preset. Individual coefficients and mesh-map overrides take precedence."},
        {"CW",
         "Positive free-weir coefficient. DEFAULT derives CSW = 2CW/3 unless CSW is authored."},
        {"CSW", "Positive submerged-weir coefficient; overrides the preset."},
        {"COI", "Positive surface-to-sewer coefficient. Authored mesh-map Cd takes precedence."},
        {"COO", "Positive sewer-to-surface coefficient. Authored mesh-map Cd takes precedence."},
        {"H_EPS", "Positive head below which the WEIR_ORIFICE law's square root bends to a finite "
                  "slope; default 0.02 m, a field scale. Scale it with the structure on a "
                  "laboratory rig."},
        {"BLOWOUT_DURATION",
         "How long a blown-out sealed lid (SurDepth > 0) stays open before it is "
         "capped again: seconds or H:MM:SS, 0 never re-caps; blank uses the "
         "2D option COUPLING_BLOWOUT_DURATION (24:00:00)."},
        {"SPREAD",
         "Nonnegative outfall discharge radius; default 0. Does not expand reverse-flow donors."},
        {"TAILWATER_RELAX",
         "Nonnegative tailwater smoothing time in seconds; default 0 (immediate). "
         "Inactive for FREE outfalls: they discharge to the surface without "
         "surface backwater or return flow. Stored values are preserved."}};
    // Labels come from the table shared with the Properties panel; the header
    // appends the unit. Cells of a key the row's structure does not use are
    // read-only and show "—" (see flags()/data()).
    auto param = [&](const char *key, UnitKind unit, const QStringList &tokens = {}) {
        ColumnSpec c;
        c.key = QStringLiteral("2D ") + key;
        c.label = nodecoupling2d::keyLabel(QLatin1String(key));
        c.setter = QStringLiteral("node_2d_param_") + key;
        c.unit = unit;
        c.editor = tokens.isEmpty() ? EditorKind::Text : EditorKind::Enum;
        c.scalarType = tokens.isEmpty() ? QMetaType::Double : QMetaType::QString;
        c.tooltip = hints.value(key) + " Blank restores inheritance. See the node coupling guide "
                                       "in the 2D mesh manual.";
        if (!tokens.isEmpty()) {
            c.enumValues.append(QVariant(QVariantList{QStringLiteral("(inherit)"), QString()}));
            for (const auto &token : tokens)
                c.enumValues.append(QVariant(QVariantList{token, token}));
        }
        cols.append(c);
    };
    if (outfall) {
        param("SPREAD", UnitKind::Length);
        param("TAILWATER_RELAX", UnitKind::None);
    } else {
        param("D", UnitKind::Length);
        param("PERIMETER", UnitKind::Length);
        param("AREA", UnitKind::Area);
        param("CHAMBER_AREA", UnitKind::Area);
        param("LID_OPEN_FRACTION", UnitKind::None);
        param("CREST", UnitKind::None, {"NODE_RIM", "MESH_BED", "MAX", "MIN"});
        param("LAW", UnitKind::None, {"ORIFICE", "WEIR_ORIFICE"});
        param("COEFFS", UnitKind::None,
              {"DEFAULT", "RUBINATO2017", "RUBINATO2017_LOWER", "RUBINATO2017_UPPER"});
        param("CW", UnitKind::None);
        param("CSW", UnitKind::None);
        param("COI", UnitKind::None);
        param("COO", UnitKind::None);
        param("H_EPS", UnitKind::Length);
        param("BLOWOUT_DURATION", UnitKind::None);
        cols.last().scalarType = QMetaType::QString; // a clock token, not a number
    }
    return cols;
}

// Whether a node's coupling structure and exchange law use parameter `key` (the
// editors' contextual rule; a FREE outfall has no tailwater relaxation).
bool couplingKeyApplies(SWMM_Engine engine, const QString &node, const nodecoupling2d::State &state,
                        const QString &key)
{
    bool free = false;
    if (state.type == nodecoupling2d::Outfall) {
        int boundary = -1;
        free =
            swmm_node_get_outfall_type(engine, swmm_node_index(engine, node.toUtf8().constData()),
                                       &boundary) == SWMM_OK &&
            boundary == 0; // FREE
    }
    return nodecoupling2d::keyApplies(
        state.type, key, free,
        nodecoupling2d::weirOrificeLaw(engine, state.params.value(QStringLiteral("LAW"))));
}

// Column schema per category.  Z.5.1 made `Name` always column 0;
// the rest are sourced from `identifyByName()` for display and
// (when editable) from a setter dispatch table for commit.
/**
 * @param[in] cat Spatial category, unsupported returns editable Name spec only.
 * @return Base input/computed category schema, Name first, native project input units and
 *   per-column delegate ranges, no dynamic heat/flags/quality/results append. Compound/reference
 *   fields use sentinel tags. Infiltration columns all present regardless active method; xsect
 *   dimensions stored even shape-unused. Construction performs no provider/engine reads or writes,
 *   enum choices are static metadata.
 */
QList<ColumnSpec> schemaForCategory(SWMMModelLayer::Category cat)
{
    switch (cat) {
    case SWMMModelLayer::CatJunctions: {
        QList<ColumnSpec> cols = {
            nameCol(),
            ro("Node type", "Node Type"),
            tagCol("node_tag"),
            nodeCoordX(),
            nodeCoordY(),
            num("Invert elev", "Invert Elevation", "node_invert_elev", -1e9, 1e9, 4,
                UnitKind::Length),
            num("Max depth", "Maximum Depth", "node_max_depth", 0.0, 1e6, 4, UnitKind::Length),
            num("Init depth", "Initial Depth", "node_initial_depth", 0.0, 1e6, 4, UnitKind::Length),
            num("Surcharge depth", "Surcharge Depth", "node_surcharge_depth", 0.0, 1e6, 4,
                UnitKind::Length),
            num("Storage area", "Storage Area", "node_storage_area", 0.0, 1e9, 6, UnitKind::Area),
            num("Ponded area", "Ponded Area", "node_ponded_area", 0.0, 1e9, 2, UnitKind::Area),
        };
        cols.append(nodeCouplingColumns(cat));
        cols.append(nodeComputedBlock());
        // Compound-attribute columns — each cell shows a "summary —
        // Edit…" button that opens NodeCompoundEditDialog at the right
        // page. Same widget the Property Browser uses, so editing from
        // either view round-trips identically.
        cols.append(compoundCol("Inlet assignment", "Inlet Assignment", "node_inlet_usage_ref"));
        cols.append(compoundCol("Inflows", "External Inflows", "node_inflows_ref"));
        cols.append(compoundCol("DWF", "Dry Weather Flow", "node_dwf_ref"));
        cols.append(compoundCol("RDII", "RDII", "node_rdii_ref"));
        cols.append(compoundCol("Treatment", "Pollutant Treatment", "node_treatment_ref"));
        cols.append(
            compoundCol("GW sources", "Groundwater Sources", "node_groundwater_sources_ref"));
        return cols;
    }
    case SWMMModelLayer::CatOutfalls: {
        // SWMM5 [OUTFALLS]: Name | Elev | Type | Gated | (StageData when FIXED).
        // No MaxDepth / InitDepth / SurDepth / Aponded at a boundary node.
        // ATTRIBUTE_EDITOR_WIRING parity pass (2026-06-04) — stage-data
        // rows (fixed stage / tidal curve / stage time series) + the
        // four node compound cells, Property Browser parity (Slice
        // DA.4.3 rows on SWMMOutfallPropertyAdapter).
        QList<ColumnSpec> cols = {
            nameCol(),
            ro("Node type", "Node Type"),
            tagCol("node_tag"),
            nodeCoordX(),
            nodeCoordY(),
            num("Invert elev", "Invert Elevation", "node_invert_elev", -1e9, 1e9, 4,
                UnitKind::Length),
            enumCol("Outfall type", "Boundary Type", "node_outfall_type", outfallTypeValues()),
            num("Stage elev", "Fixed Stage Elevation", "node_outfall_stage", -1e9, 1e9, 4,
                UnitKind::Length),
            compoundCol("Tidal curve", "Tidal Curve", "node_outfall_tidal_ref"),
            compoundCol("Stage series", "Stage Time Series", "node_outfall_timeseries_ref"),
            enumCol("Flap gate", "Flap Gate", "node_outfall_flap_gate", yesNoValues()),
            // [OUTFALLS] RouteTo — send the outfall's discharge onto a
            // subcatchment instead of out of the system. Engine has always
            // had the accessors; the table never surfaced them.
            compoundCol("Route to", "Route To Subcatchment", "node_outfall_route_to_ref"),
        };
        cols.append(nodeCouplingColumns(cat));
        cols.append(nodeComputedBlock());
        cols.append(compoundCol("Inflows", "External Inflows", "node_inflows_ref"));
        cols.append(compoundCol("DWF", "Dry Weather Flow", "node_dwf_ref"));
        cols.append(compoundCol("RDII", "RDII", "node_rdii_ref"));
        cols.append(compoundCol("Treatment", "Pollutant Treatment", "node_treatment_ref"));
        cols.append(
            compoundCol("GW sources", "Groundwater Sources", "node_groundwater_sources_ref"));
        return cols;
    }
    case SWMMModelLayer::CatStorage: {
        QList<ColumnSpec> cols = {
            nameCol(),
            ro("Node type", "Node Type"),
            tagCol("node_tag"),
            nodeCoordX(),
            nodeCoordY(),
            num("Invert elev", "Invert Elevation", "node_invert_elev", -1e9, 1e9, 4,
                UnitKind::Length),
            num("Max depth", "Maximum Depth", "node_max_depth", 0.0, 1e6, 4, UnitKind::Length),
            num("Init depth", "Initial Depth", "node_initial_depth", 0.0, 1e6, 4, UnitKind::Length),
            num("Surcharge depth", "Surcharge Depth", "node_surcharge_depth", 0.0, 1e6, 4,
                UnitKind::Length),
            num("Seep rate", "Seepage Rate", "node_storage_seep_rate", 0.0, 1e6, 4, UnitKind::Rate),
        };
        // Slice AG.4 — storage geometry, Property Browser parity: shape
        // selector, tabular depth–area curve picker, the three functional
        // power-law coefficients (Area = A·Depth^B + C), and the three raw
        // dimensions used by the geometric shapes (CYLINDRICAL / CONICAL /
        // PARABOLIC / PYRAMIDAL).
        // Picking a curve switches the node to TABULAR; clearing it (or setting
        // Shape=FUNCTIONAL) reverts to the coefficient form; setting a geometric
        // shape switches to the dimension form. Cells that don't apply to the
        // live shape are blanked + made read-only in data()/flags().
        cols.append(
            enumCol("Storage shape", "Storage Shape", "node_storage_shape", storageShapeValues()));
        cols.append(compoundCol("Storage curve", "Storage Curve", "node_storage_curve_ref"));
        cols.append(compoundCol("LID control", "LID Control", "node_lid_control"));
        cols.append(num("LID saturation", "LID Initial Saturation (%)", "node_lid_saturation", 0,
                        100, 4, UnitKind::None));
        cols.append(enumCol("LID bottom", "LID Bottom Ownership", "node_lid_bottom",
                            {makePair("Keep current behavior", 0), makePair("Sealed", 1),
                             makePair("Mesh aquifer", 2)}));
        cols.append(num("Func coeff A", "Functional Coefficient (A)", "node_storage_coeff_a", 0.0,
                        1e9, 4, UnitKind::None));
        cols.append(num("Func exp B", "Functional Exponent (B)", "node_storage_exp_b", 0.0, 1e9, 4,
                        UnitKind::None));
        cols.append(num("Func const C", "Functional Constant (C)", "node_storage_const_c", 0.0, 1e9,
                        4, UnitKind::Area));
        // Generic headers — the meaning is shape-dependent, so the per-shape name
        // ("Base Length", "Side Slope", …) is supplied as the cell tooltip.
        cols.append(num("Shape param 1", "Shape Parameter 1", "node_storage_param1", 0.0, 1e9, 4,
                        UnitKind::Length));
        cols.append(num("Shape param 2", "Shape Parameter 2", "node_storage_param2", 0.0, 1e9, 4,
                        UnitKind::Length));
        cols.append(num("Shape param 3", "Shape Parameter 3", "node_storage_param3", 0.0, 1e9, 4,
                        UnitKind::None));
        // Green-Ampt exfiltration — the optional [STORAGE] tail (Psi / Ksat /
        // IMD) that sits after the seepage rate. The engine reads and writes
        // the triple atomically; the three columns read-modify-write it.
        cols.append(num("Exfil suction", "Exfil. Suction Head", "node_exfil_suction", 0.0, 1e6, 4,
                        UnitKind::Depression));
        cols.append(num("Exfil conduct.", "Exfil. Conductivity", "node_exfil_ksat", 0.0, 1e6, 4,
                        UnitKind::Rate));
        cols.append(num("Exfil deficit", "Exfil. Initial Deficit", "node_exfil_imd", 0.0, 1.0, 4));
        cols.append(nodeCouplingColumns(cat));
        cols.append(nodeComputedBlock());
        // ATTRIBUTE_EDITOR_WIRING parity pass (2026-06-04) — browser
        // shows the four compound cells on every node kind.
        cols.append(compoundCol("Inflows", "External Inflows", "node_inflows_ref"));
        cols.append(compoundCol("DWF", "Dry Weather Flow", "node_dwf_ref"));
        cols.append(compoundCol("RDII", "RDII", "node_rdii_ref"));
        cols.append(compoundCol("Treatment", "Pollutant Treatment", "node_treatment_ref"));
        cols.append(
            compoundCol("GW sources", "Groundwater Sources", "node_groundwater_sources_ref"));
        return cols;
    }
    case SWMMModelLayer::CatDividers: {
        QList<ColumnSpec> cols = {
            nameCol(),
            ro("Node type", "Node Type"),
            tagCol("node_tag"),
            nodeCoordX(),
            nodeCoordY(),
            num("Invert elev", "Invert Elevation", "node_invert_elev", -1e9, 1e9, 4,
                UnitKind::Length),
            num("Max depth", "Maximum Depth", "node_max_depth", 0.0, 1e6, 4, UnitKind::Length),
            num("Init depth", "Initial Depth", "node_initial_depth", 0.0, 1e6, 4, UnitKind::Length),
            num("Surcharge depth", "Surcharge Depth", "node_surcharge_depth", 0.0, 1e6, 4,
                UnitKind::Length),
            enumCol("Divider type", "Divider Type", "node_divider_type", dividerTypeValues()),
            roGet("Diversion link", "Diversion Link", "node_divider_link"),
            num("Divider cutoff", "Cutoff / Minimum Flow", "node_divider_cutoff", 0.0, 1e9, 4, UnitKind::FlowRate),
            num("Divider height", "Weir Height", "node_divider_height", 0.0, 1e6, 4, UnitKind::Length),
            num("Divider coefficient", "Weir Coefficient", "node_divider_coefficient", 0.0, 1e6, 4),
            compoundCol("Diversion curve", "Diversion Curve", "node_divider_curve_ref"),
            // ATTRIBUTE_EDITOR_WIRING parity pass (2026-06-04) —
            // browser's SWMMDividerPropertyAdapter exposes ponded area.
            num("Ponded area", "Ponded Area", "node_ponded_area", 0.0, 1e9, 2, UnitKind::Area),
        };
        cols.append(nodeCouplingColumns(cat));
        cols.append(nodeComputedBlock());
        cols.append(compoundCol("Inflows", "External Inflows", "node_inflows_ref"));
        cols.append(compoundCol("DWF", "Dry Weather Flow", "node_dwf_ref"));
        cols.append(compoundCol("RDII", "RDII", "node_rdii_ref"));
        cols.append(compoundCol("Treatment", "Pollutant Treatment", "node_treatment_ref"));
        cols.append(
            compoundCol("GW sources", "Groundwater Sources", "node_groundwater_sources_ref"));
        return cols;
    }
    case SWMMModelLayer::CatConduits:
        // ATTRIBUTE_EDITOR_WIRING Phase 1 — full ConduitProps parity
        // (SWMM-GUI/Epaswmm5/objprops.txt rows 4, 11-16, 23): Tag,
        // Init/Max Flow, Entry/Exit/Avg Loss, Seepage Rate, Barrels.
        return {
            nameCol(),
            ro("Link type", "Link Type"),
            ro("Vertex count", "Vertex Count"),
            endpointCol(true),
            endpointCol(false),
            tagCol("link_tag"),
            num("Length", "Length", "link_length", 0.0, 1e9, 2, UnitKind::Length, 1.0),
            // Derived from the end-node inverts and offsets, so read-only.
            // The engine stores it as a rise/run fraction (not a percent),
            // and unlike the offsets it carries no unit conversion.
            roGet("Slope", "Slope (rise/run)", "link_slope"),
            num("Roughness", "Manning's n", "link_roughness", 1e-6, 1.0, 4, UnitKind::None, 0.001),
            num("Offset up", "Upstream Offset", "link_offset_up", -1e6, 1e6, 4, UnitKind::Length,
                0.1),
            num("Offset dn", "Downstream Offset", "link_offset_dn", -1e6, 1e6, 4, UnitKind::Length,
                0.1),
            num("Init flow", "Initial Flow", "link_initial_flow", 0.0, 1e9, 4, UnitKind::FlowRate),
            num("Max flow", "Maximum Flow", "link_max_flow", 0.0, 1e9, 4, UnitKind::FlowRate),
            num("Loss inlet", "Entry Loss Coefficient", "link_loss_inlet", 0.0, 100.0, 4),
            num("Loss outlet", "Exit Loss Coefficient", "link_loss_outlet", 0.0, 100.0, 4),
            num("Loss avg", "Avg. Loss Coefficient", "link_loss_avg", 0.0, 100.0, 4),
            num("Seep rate", "Seepage Rate", "link_seep_rate", 0.0, 1e6, 4, UnitKind::Rate),
            // §S.SC.1.c — XSection compound cell. Same dialog the
            // Property Browser opens; lets the user pick a shape +
            // geoms (or a transect, via the new picker) from the
            // attribute table inline.
            xsectShapeCol(),
            compoundCol("Transect profile", "Transect Profile", "link_xsect_transect_ref"),
            compoundCol("Street profile", "Street Profile", "link_xsect_street_ref"),
            compoundCol("XSection", "Cross Section", "link_xsect_ref"),
            // Direct inline geom1..geom4 alongside the XSection editor.
            // Generic labels (meaning varies per shape, surfaced as the
            // cell tooltip); flags() grays the ones that don't apply.
            num("Geom 1", "Geom 1", "link_xsect_geom1", 0.0, 1e9, 4, UnitKind::None),
            num("Geom 2", "Geom 2", "link_xsect_geom2", 0.0, 1e9, 4, UnitKind::None),
            num("Geom 3", "Geom 3", "link_xsect_geom3", 0.0, 1e9, 4, UnitKind::None),
            num("Geom 4", "Geom 4", "link_xsect_geom4", 0.0, 1e9, 4, UnitKind::None),
            intCol("Barrels", "Barrels", "link_barrels", 1, 1000),
            enumCol("Flap gate", "Flap Gate", "link_flap_gate", yesNoValues()),
            enumCol("Culvert code", "Culvert Code", "link_culvert_code", culvertCodeValues()),
            // Opens the link editor's Inlet Usage page (design, capture node, count,
            // clogging; undoable through pushInletUsageEdit).
            compoundCol("Inlet usage", "Inlet Usage", "link_inlet_usage_ref"),
        };
    case SWMMModelLayer::CatPumps:
        // SWMM5 [PUMPS]: Name | FromNode | ToNode | PumpCurve | Status | Startup | Shutoff.
        // ATTRIBUTE_EDITOR_WIRING Phase 1 — Tag + Startup/Shutoff rows
        // (PumpProps rows 4, 7-8 in objprops.txt; BN-LINK-05 engine
        // accessors). The pump curve is a picker cell below.
        return {
            nameCol(),
            ro("Link type", "Link Type"),
            ro("Vertex count", "Vertex Count"),
            endpointCol(true),
            endpointCol(false),
            tagCol("link_tag"),
            // Picker cell (DataObjectRef) — same editor the Property
            // Browser row hands out; legacy PumpProps[5] position.
            compoundCol("Pump curve", "Pump Curve", "link_pump_curve_ref"),
            enumCol("Initial state", "Initial State", "link_pump_init_state", offOnValues()),
            num("Startup depth", "Startup Depth", "link_pump_startup_depth", 0.0, 1e6, 4,
                UnitKind::Length),
            num("Shutoff depth", "Shutoff Depth", "link_pump_shutoff_depth", 0.0, 1e6, 4,
                UnitKind::Length),
        };
    case SWMMModelLayer::CatWeirs:
        // SWMM5 [WEIRS]: Name | FromNode | ToNode | Type | CrestHt | Cd |
        // Gated | EndCon | EndCoeff.  No offsets — weirs sit at the
        // crest elevation directly.
        // ATTRIBUTE_EDITOR_WIRING Phase 1 — Tag + Type rows (WeirProps
        // rows 4-5 in objprops.txt; BN-LINK-03 engine accessors).
        return {
            nameCol(),
            ro("Link type", "Link Type"),
            ro("Vertex count", "Vertex Count"),
            endpointCol(true),
            endpointCol(false),
            tagCol("link_tag"),
            enumCol("Weir type", "Type", "link_weir_type", weirTypeValues()),
            // ATTRIBUTE_EDITOR_WIRING parity pass (2026-06-04) — the
            // browser's weir adapter exposes both offsets.
            num("Offset up", "Upstream Offset", "link_offset_up", -1e6, 1e6, 4, UnitKind::Length,
                0.1),
            num("Offset dn", "Downstream Offset", "link_offset_dn", -1e6, 1e6, 4, UnitKind::Length,
                0.1),
            num("Crest height", "Crest Height", "link_crest_height", 0.0, 1e6, 4, UnitKind::Length),
            num("Discharge coeff", "Discharge Coefficient", "link_discharge_coeff", 0.0, 100.0, 4),
            num("End contractions", "End Contractions", "link_end_contractions", 0.0, 1e3, 0),
            // §S.SC.1.c — XSection compound cell. The dialog filters
            // the shape palette to the legal weir shapes
            // (RECT_OPEN / TRAPEZOIDAL / TRIANGULAR) automatically.
            xsectShapeCol(SWMM_LINK_WEIR),
            compoundCol("XSection", "Cross Section", "link_xsect_ref"),
            // Direct inline geom1..geom4 (flags() grays inapplicable geoms).
            num("Geom 1", "Geom 1", "link_xsect_geom1", 0.0, 1e9, 4, UnitKind::None),
            num("Geom 2", "Geom 2", "link_xsect_geom2", 0.0, 1e9, 4, UnitKind::None),
            num("Geom 3", "Geom 3", "link_xsect_geom3", 0.0, 1e9, 4, UnitKind::None),
            num("Geom 4", "Geom 4", "link_xsect_geom4", 0.0, 1e9, 4, UnitKind::None),
            enumCol("Flap gate", "Flap Gate", "link_flap_gate", yesNoValues()),
        };
    case SWMMModelLayer::CatOrifices:
        // SWMM5 [ORIFICES]: Name | FromNode | ToNode | Type | Offset |
        // Cd | Gated.  One offset (no downstream offset).
        // ATTRIBUTE_EDITOR_WIRING Phase 1 — Tag + Type + Open/Close
        // Rate rows (OrificeProps rows 4-5, 12 in objprops.txt;
        // BN-LINK-02/-06 engine accessors). The engine stores a rate
        // in 1/s — legacy displays hours; conversion UX is deferred
        // alongside the Property Browser's identical raw-rate row.
        return {
            nameCol(),
            ro("Link type", "Link Type"),
            ro("Vertex count", "Vertex Count"),
            endpointCol(true),
            endpointCol(false),
            tagCol("link_tag"),
            enumCol("Orifice type", "Type", "link_orifice_type", orificeTypeValues()),
            num("Offset up", "Offset", "link_offset_up", -1e6, 1e6, 4, UnitKind::Length, 0.1),
            num("Discharge coeff", "Discharge Coefficient", "link_discharge_coeff", 0.0, 100.0, 4),
            // §S.SC.1.c — XSection compound cell, restricted to
            // CIRCULAR / RECT_CLOSED for orifices per the dialog's
            // shape allow-list.
            xsectShapeCol(SWMM_LINK_ORIFICE),
            compoundCol("XSection", "Cross Section", "link_xsect_ref"),
            // Direct inline geom1..geom4 (orifices use CIRCULAR / RECT_CLOSED,
            // so only Geom 1/2 ever apply; the rest gray out).
            num("Geom 1", "Geom 1", "link_xsect_geom1", 0.0, 1e9, 4, UnitKind::None),
            num("Geom 2", "Geom 2", "link_xsect_geom2", 0.0, 1e9, 4, UnitKind::None),
            num("Geom 3", "Geom 3", "link_xsect_geom3", 0.0, 1e9, 4, UnitKind::None),
            num("Geom 4", "Geom 4", "link_xsect_geom4", 0.0, 1e9, 4, UnitKind::None),
            enumCol("Flap gate", "Flap Gate", "link_flap_gate", yesNoValues()),
            num("Open/close rate", "Open/Close Rate", "link_orifice_open_close_rate", 0.0, 1e6, 4),
        };
    case SWMMModelLayer::CatOutlets:
        // SWMM5 [OUTLETS]: Name | FromNode | ToNode | Offset | Type |
        // Coeff | Expon.
        // ATTRIBUTE_EDITOR_WIRING Phase 1 — Tag + Rating Curve type +
        // Coefficient + Exponent rows (OutletProps rows 4, 7, 9-10 in
        // objprops.txt; BN-LINK-04 engine accessors). Coefficient
        // reuses the shared discharge-coeff scalar (same engine cd
        // field — see SWMMOutletPropertyAdapter). The tabular curve
        // picker stays Property-Browser-only (DataObjectRef row).
        return {
            nameCol(),
            ro("Link type", "Link Type"),
            ro("Vertex count", "Vertex Count"),
            endpointCol(true),
            endpointCol(false),
            tagCol("link_tag"),
            num("Offset up", "Offset", "link_offset_up", -1e6, 1e6, 4, UnitKind::Length, 0.1),
            enumCol("Rating type", "Rating Curve", "link_outlet_rating_type",
                    outletRatingTypeValues()),
            num("Coefficient", "Coefficient", "link_discharge_coeff", 0.0, 1e6, 4),
            num("Exponent", "Exponent", "link_outlet_expon", 0.0, 100.0, 4),
            // ATTRIBUTE_EDITOR_WIRING parity pass (2026-06-04) —
            // tabular rating-curve picker. Same setter tag as the pump
            // curve cell: the engine shares the curve-index slot
            // between pumps and tabular outlets (see
            // SWMMOutletPropertyAdapter::outletCurve).
            compoundCol("Outlet curve", "Tabular Curve", "link_pump_curve_ref"),
            enumCol("Flap gate", "Flap Gate", "link_flap_gate", yesNoValues()),
        };
    case SWMMModelLayer::CatSubcatchments:
        return {
            nameCol(),
            ro("Polygon vertices", "Vertex Count"),
            // [TAGS] — every other spatial kind had this column; the
            // subcatchment one was simply never added.
            tagCol("subcatch_tag"),
            num("Area", "Area", "subcatch_area", 0.0, 1e9, 4, UnitKind::SubcatchArea),
            num("Width", "Width", "subcatch_width", 0.0, 1e9, 4, UnitKind::Length),
            num("Slope", "Slope", "subcatch_slope", 0.0, 100.0, 4, UnitKind::Percent),
            num("Imperv %", "Impervious", "subcatch_imperv_pct", 0.0, 100.0, 2, UnitKind::Percent),
            num("Zero-imperv %", "% Zero Depression Storage (Imperv.)", "subcatch_pct_zero", 0.0,
                100.0, 2, UnitKind::Percent),
            num("N-Imperv", "Manning's n (Imperv.)", "subcatch_n_imperv", 0.0, 1.0, 4,
                UnitKind::None, 0.001),
            num("N-Perv", "Manning's n (Perv.)", "subcatch_n_perv", 0.0, 1.0, 4, UnitKind::None,
                0.001),
            num("Ds-Imperv", "Depression Storage (Imperv.)", "subcatch_ds_imperv", 0.0, 1e3, 4,
                UnitKind::Depression),
            num("Ds-Perv", "Depression Storage (Perv.)", "subcatch_ds_perv", 0.0, 1e3, 4,
                UnitKind::Depression),
            // Precipitation scaling — multiplies the gage-derived precip for
            // this subcatchment only. Min is just above zero, not zero: the
            // engine rejects a factor <= 0, so allowing 0 in the spin box would
            // produce an edit that silently fails to commit.
            num("Rainfall scale", "Rainfall Scale Factor", "subcatch_rain_scale_factor", 1e-6, 1e3,
                4),
            num("Snow scale", "Snow Scale Factor", "subcatch_snow_scale_factor", 1e-6, 1e3, 4),
            // Phase 3 — Rain gage + outlet pickers (DataObjectRef cells),
            // infiltration model enum, and the per-model parameter columns.
            // Parameter columns are always present (no per-row graying in the
            // table); they read/write the active model's shared param store.
            compoundCol("Rain gage", "Rain Gage", "subcatch_rain_gage_ref"),
            compoundCol("Snow pack", "Snow Pack", "subcatch_snowpack_ref"),
            compoundCol("Outlet", "Outlet", "subcatch_outlet_ref"),
            enumCol("Infil. model", "Infiltration Model", "subcatch_infil_model",
                    infilModelValues()),
            num("Max. rate", "Max. Infil. Rate", "subcatch_horton_f0", 0.0, 1e3, 4),
            num("Min. rate", "Min. Infil. Rate", "subcatch_horton_fmin", 0.0, 1e3, 4),
            num("Decay", "Decay Constant", "subcatch_horton_decay", 0.0, 100.0, 4),
            num("Dry time", "Drying Time", "subcatch_horton_drytime", 0.0, 100.0, 4),
            num("Suction", "Suction Head", "subcatch_ga_suction", 0.0, 1e3, 4),
            num("Conduct.", "Conductivity", "subcatch_ga_conduct", 0.0, 1e3, 4),
            num("Init.def.", "Initial Deficit", "subcatch_ga_deficit", 0.0, 1.0, 4),
            num("Curve no.", "Curve Number", "subcatch_cn", 0.0, 100.0, 2),
            num("CN dry time", "Curve Number Drying Time", "subcatch_cn_dry", 0.0, 100.0, 4),
            // Compound cells (open SubcatchCompoundEditDialog tabs).
            compoundCol("Land uses", "Land Use Coverage", "subcatch_landuse_ref"),
            // G3 — receiving-aquifer picker (DataObjectRef cell), left of the
            // Groundwater exchange editor cell.
            compoundCol("Aquifer", "Aquifer", "subcatch_aquifer_ref"),
            compoundCol("Groundwater", "Groundwater", "subcatch_groundwater_ref"),
            compoundCol("LID usage", "LID Usage", "subcatch_lid_ref"),
            compoundCol("Loadings", "Initial Loadings", "subcatch_loadings_ref"),
        };
    case SWMMModelLayer::CatRainGages: {
        // ATTRIBUTE_EDITOR_WIRING parity pass (2026-06-04) — rain
        // format / data source / file path rows, Property Browser
        // parity (SWMMRainGagePropertyAdapter). Labels match the
        // adapter's displayLabelFor. The read-only currentRainfall /
        // resolvedFilePath browser rows are sim-time / derived values
        // and stay browser-only.
        ColumnSpec fileCol;
        fileCol.key = QStringLiteral("Rain file");
        fileCol.label = QStringLiteral("Rain File (path)");
        // Multi-column series files (spec §4 task 4) — browse editor with
        // the engine-loadable extensions; .tsf is the PCSWMM export format.
        fileCol.editor = EditorKind::FileBrowse;
        fileCol.fileFilter =
            QStringLiteral("Rain data (*.csv *.tsv *.tsf *.txt *.dat);;All files (*)");
        fileCol.setter = QStringLiteral("gage_file_path");
        // Rain-file column selector — combo of the file's header names via
        // kFileColumnOptionsRole; writes swmm_gage_set_file_column (which
        // flips the gage to USER_CSV). The engine writer composes the
        // "path:col" token — the user never types the colon.
        ColumnSpec fileColumnCol;
        fileColumnCol.key = QStringLiteral("Rain file column");
        fileColumnCol.label = QStringLiteral("Rain File Column");
        fileColumnCol.editor = EditorKind::FileColumn;
        fileColumnCol.setter = QStringLiteral("gage_file_column");
        // Rain-file grammar (review A-2). Both the path and the column setters
        // preserve USER_CSV engine-side, so without an explicit control a gage
        // that ever had a column could never go back to a standard rain file
        // and its Station ID would stay unusable.
        ColumnSpec stationCol;
        stationCol.key = QStringLiteral("Station ID");
        stationCol.label = QStringLiteral("Station ID");
        stationCol.editor = EditorKind::Text;
        stationCol.setter = QStringLiteral("gage_station_id");
        // Recording interval — legacy H:MM editable combo.
        ColumnSpec intervalCol;
        intervalCol.key = QStringLiteral("Recording interval");
        intervalCol.label = QStringLiteral("Recording Interval");
        intervalCol.editor = EditorKind::Interval;
        intervalCol.setter = QStringLiteral("gage_interval");
        // DA.2 parity — full legacy [RAINGAGES] field set: rain format,
        // recording interval, snow-catch factor, data source, then the
        // source-specific rows (series picker vs. file path / station / units).
        return {
            nameCol(),
            gageCoordX(),
            gageCoordY(),
            enumCol("Rain type", "Rain Type", "gage_rain_type", gageRainTypeValues()),
            intervalCol,
            num("Snow catch factor", "Snow Catch Factor (SCF)", "gage_snow_factor", 0.0, 1e3, 4),
            // Rainfall scale factor — the optional trailing token of
            // [RAINGAGES]. Distinct from the SCF above: this scales rainfall,
            // SCF corrects snow catch. Engine rejects <= 0, so min is 1e-6.
            num("Rainfall scale factor", "Rainfall Scale Factor", "gage_scale_factor", 1e-6, 1e3,
                4),
            enumCol("Data source", "Data Source", "gage_data_source", gageDataSourceValues()),
            compoundCol("Series name", "Series Name", "gage_series_ref"),
            fileCol,
            enumCol("Rain file format", "Rain File Format", "gage_file_format",
                    gageFileFormatValues()),
            fileColumnCol,
            stationCol,
            enumCol("Rain units", "Rain Units", "gage_rain_units", gageRainUnitsValues()),
        };
    }
    default:
        return {nameCol()};
    }
}

// ATTRIBUTE_EDITOR_WIRING Phase 1 — loss-coefficient adapters. The
// engine reads/writes the (inlet, outlet, avg) triple atomically
// (`swmm_link_get/set_loss_coeff`), but the table surfaces three
// independent columns. These wrappers match the single-double
// SetterEntry shape: each setter re-reads the other two coefficients
// then writes the full triple — same contract the Property Browser's
// setLossInlet/Outlet/Avg slots honor (§S.1 Q-S4 decision).
/**
 * @param[in] e Borrowed engine, C API validates handle/lifecycle.
 * @param[in] idx Current zero-based link index.
 * @param[out] v Required nonnull scalar destination for inlet loss coefficient in dimensionless.
 *   Assigned initialized tuple member even on API failure.
 * @return Underlying tuple getter status, no source mutation; active shape/type interpretation
 *   remains caller responsibility.
 */
int lossGetInlet(SWMM_Engine e, int idx, double *v)
{
    double in = 0, out = 0, avg = 0;
    const int rc = swmm_link_get_loss_coeff(e, idx, &in, &out, &avg);
    *v = in;
    return rc;
}
/**
 * @param[in] e Borrowed engine, C API validates handle/lifecycle.
 * @param[in] idx Current zero-based link index.
 * @param[out] v Required nonnull scalar destination for outlet loss coefficient in dimensionless.
 *   Assigned initialized tuple member even on API failure.
 * @return Underlying tuple getter status, no source mutation; active shape/type interpretation
 *   remains caller responsibility.
 */
int lossGetOutlet(SWMM_Engine e, int idx, double *v)
{
    double in = 0, out = 0, avg = 0;
    const int rc = swmm_link_get_loss_coeff(e, idx, &in, &out, &avg);
    *v = out;
    return rc;
}
/**
 * @param[in] e Borrowed engine, C API validates handle/lifecycle.
 * @param[in] idx Current zero-based link index.
 * @param[out] v Required nonnull scalar destination for average loss coefficient in dimensionless.
 *   Assigned initialized tuple member even on API failure.
 * @return Underlying tuple getter status, no source mutation; active shape/type interpretation
 *   remains caller responsibility.
 */
int lossGetAvg(SWMM_Engine e, int idx, double *v)
{
    double in = 0, out = 0, avg = 0;
    const int rc = swmm_link_get_loss_coeff(e, idx, &in, &out, &avg);
    *v = avg;
    return rc;
}
/**
 * @param[in] e Borrowed engine, mutation lifecycle follows C API.
 * @param[in] idx Current zero-based link index.
 * @param[in] v Replacement inlet loss coefficient in dimensionless; no wrapper range/finite clamp.
 * @return Tuple-read error with no write, otherwise tuple-set status. Read-modify-write preserves
 *   other current members, not an inter-thread transaction. No model notification, undo or disk
 *   save here; engine setter may change storage representation/invariants.
 */
int lossSetInlet(SWMM_Engine e, int idx, double v)
{
    double in = 0, out = 0, avg = 0;
    const int rc = swmm_link_get_loss_coeff(e, idx, &in, &out, &avg);
    if (rc != SWMM_OK)
        return rc;
    return swmm_link_set_loss_coeff(e, idx, v, out, avg);
}
/**
 * @param[in] e Borrowed engine, mutation lifecycle follows C API.
 * @param[in] idx Current zero-based link index.
 * @param[in] v Replacement outlet loss coefficient in dimensionless; no wrapper range/finite clamp.
 * @return Tuple-read error with no write, otherwise tuple-set status. Read-modify-write preserves
 *   other current members, not an inter-thread transaction. No model notification, undo or disk
 *   save here; engine setter may change storage representation/invariants.
 */
int lossSetOutlet(SWMM_Engine e, int idx, double v)
{
    double in = 0, out = 0, avg = 0;
    const int rc = swmm_link_get_loss_coeff(e, idx, &in, &out, &avg);
    if (rc != SWMM_OK)
        return rc;
    return swmm_link_set_loss_coeff(e, idx, in, v, avg);
}
/**
 * @param[in] e Borrowed engine, mutation lifecycle follows C API.
 * @param[in] idx Current zero-based link index.
 * @param[in] v Replacement average loss coefficient in dimensionless; no wrapper range/finite
 *   clamp.
 * @return Tuple-read error with no write, otherwise tuple-set status. Read-modify-write preserves
 *   other current members, not an inter-thread transaction. No model notification, undo or disk
 *   save here; engine setter may change storage representation/invariants.
 */
int lossSetAvg(SWMM_Engine e, int idx, double v)
{
    double in = 0, out = 0, avg = 0;
    const int rc = swmm_link_get_loss_coeff(e, idx, &in, &out, &avg);
    if (rc != SWMM_OK)
        return rc;
    return swmm_link_set_loss_coeff(e, idx, in, out, v);
}

// Inline cross-section geometry — geom1..geom4 surfaced as four
// independent Numeric columns alongside the XSection compound cell. The
// engine writes the whole (shape, g1..g4) tuple, so each setter
// read-modify-writes (mirrors lossSet*).
//
// All four cells show their stored value and accept edits whatever the
// current shape is. They used to blank + gray every geom the live shape
// didn't use, which read as "the editors are broken" — a CIRCULAR conduit
// showed three permanently empty, uneditable columns — and threw away the
// width a user had already typed when they flipped the shape. The only
// slots still refused are the picker-owned indices (IRREGULAR / STREET
// geom1, CUSTOM geom2), where a raw number would silently re-point the
// section at another transect / curve.
/**
 * @param[in] e Borrowed engine.
 * @param[in] idx Current zero-based link.
 * @param[in] ordinal 1..4; outside range returns zero value but original getter status.
 * @param[out] v Required nonnull; selected stored geom on successful tuple read/ordinal, zero
 *   otherwise. Shape-dependent project input units, or encoded index for picker slots.
 * @return get_xsect status. No active-shape applicability gate or source write.
 */
int xsectGeomGet(SWMM_Engine e, int idx, int ordinal, double *v)
{
    int shape = 0;
    double g[4] = {0, 0, 0, 0};
    const int rc = swmm_link_get_xsect(e, idx, &shape, &g[0], &g[1], &g[2], &g[3]);
    *v = (rc == SWMM_OK && ordinal >= 1 && ordinal <= 4) ? g[ordinal - 1] : 0.0;
    return rc;
}
/**
 * @param[in] e Borrowed engine with mutable lifecycle.
 * @param[in] idx Current zero-based link.
 * @param[in] ordinal REQUIRED 1..4, not generally bounds-checked before array assignment.
 * @param[in] v Replacement stored geom, shape-specific units; raw list-index slots rejected.
 * @return Tuple-read error, BADINDEX for picker-owned slot, otherwise set_xsect status. Preserve
 *   shape/three sibling geoms; no local min/max/finite check, undo or model notification.
 */
int xsectGeomSet(SWMM_Engine e, int idx, int ordinal, double v)
{
    int shape = 0;
    double g[4] = {0, 0, 0, 0};
    const int rc = swmm_link_get_xsect(e, idx, &shape, &g[0], &g[1], &g[2], &g[3]);
    if (rc != SWMM_OK)
        return rc;
    if (openswmmvis::xsectGeomIsPickerIndex(shape, ordinal))
        return SWMM_ERR_BADINDEX;
    g[ordinal - 1] = v;
    return swmm_link_set_xsect(e, idx, shape, g[0], g[1], g[2], g[3]);
}
/**
 * @param[in] e Borrowed engine.
 * @param[in] i Current zero-based link.
 * @param[out] v Required nonnull stored geom1 output, shape-dependent units or encoded index; set
 *   zero on tuple-read failure.
 * @return xsectGeomGet status for fixed ordinal 1, no source mutation.
 */
int xsectGeom1Get(SWMM_Engine e, int i, double *v)
{
    return xsectGeomGet(e, i, 1, v);
}
/**
 * @param[in] e Borrowed engine.
 * @param[in] i Current zero-based link.
 * @param[out] v Required nonnull stored geom2 output, shape-dependent units or encoded index; set
 *   zero on tuple-read failure.
 * @return xsectGeomGet status for fixed ordinal 2, no source mutation.
 */
int xsectGeom2Get(SWMM_Engine e, int i, double *v)
{
    return xsectGeomGet(e, i, 2, v);
}
/**
 * @param[in] e Borrowed engine.
 * @param[in] i Current zero-based link.
 * @param[out] v Required nonnull stored geom3 output, shape-dependent units or encoded index; set
 *   zero on tuple-read failure.
 * @return xsectGeomGet status for fixed ordinal 3, no source mutation.
 */
int xsectGeom3Get(SWMM_Engine e, int i, double *v)
{
    return xsectGeomGet(e, i, 3, v);
}
/**
 * @param[in] e Borrowed engine.
 * @param[in] i Current zero-based link.
 * @param[out] v Required nonnull stored geom4 output, shape-dependent units or encoded index; set
 *   zero on tuple-read failure.
 * @return xsectGeomGet status for fixed ordinal 4, no source mutation.
 */
int xsectGeom4Get(SWMM_Engine e, int i, double *v)
{
    return xsectGeomGet(e, i, 4, v);
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] i Current zero-based link.
 * @param[in] v Stored geom1 target in shape-dependent units, wrapper does not clamp.
 * @return xsectGeomSet status at fixed ordinal 1, preserving tuple siblings and rejecting
 *   picker-owned slot. No undo/notification here.
 */
int xsectGeom1Set(SWMM_Engine e, int i, double v)
{
    return xsectGeomSet(e, i, 1, v);
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] i Current zero-based link.
 * @param[in] v Stored geom2 target in shape-dependent units, wrapper does not clamp.
 * @return xsectGeomSet status at fixed ordinal 2, preserving tuple siblings and rejecting
 *   picker-owned slot. No undo/notification here.
 */
int xsectGeom2Set(SWMM_Engine e, int i, double v)
{
    return xsectGeomSet(e, i, 2, v);
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] i Current zero-based link.
 * @param[in] v Stored geom3 target in shape-dependent units, wrapper does not clamp.
 * @return xsectGeomSet status at fixed ordinal 3, preserving tuple siblings and rejecting
 *   picker-owned slot. No undo/notification here.
 */
int xsectGeom3Set(SWMM_Engine e, int i, double v)
{
    return xsectGeomSet(e, i, 3, v);
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] i Current zero-based link.
 * @param[in] v Stored geom4 target in shape-dependent units, wrapper does not clamp.
 * @return xsectGeomSet status at fixed ordinal 4, preserving tuple siblings and rejecting
 *   picker-owned slot. No undo/notification here.
 */
int xsectGeom4Set(SWMM_Engine e, int i, double v)
{
    return xsectGeomSet(e, i, 4, v);
}

int xsectShapeGet(SWMM_Engine engine, int link, int *shape)
{
    double g[4];
    return swmm_link_get_xsect(engine, link, shape, &g[0], &g[1], &g[2], &g[3]);
}

bool numericXsectShape(int shape)
{
    return !openswmmvis::xsectShapeName(shape).isEmpty() && shape != SWMM_XSECT_IRREGULAR &&
           shape != SWMM_XSECT_STREET && shape != SWMM_XSECT_CUSTOM && shape != SWMM_XSECT_POLYGON;
}

bool seedNumericXsectGeometry(SWMM_Engine engine, int link, int oldShape, double *geom)
{
    if (oldShape != SWMM_XSECT_IRREGULAR && oldShape != SWMM_XSECT_STREET &&
        oldShape != SWMM_XSECT_POLYGON)
        return true;
    SWMM_XSect section = nullptr;
    if (swmm_link_create_xsect(engine, link, &section) != SWMM_OK) return false;
    double depth = 0, width = 0;
    const int result =
        swmm_xsect_full_properties(section, &depth, nullptr, nullptr, &width, nullptr, nullptr);
    swmm_xsect_free(section);
    if (result != SWMM_OK || !std::isfinite(depth) || depth <= 0) return false;
    geom[0] = depth; // Use the profile's physical depth in project units, never its registry index.
    // A polygon's geom2 and geom3 are its open flag and curve index: start from its widest width.
    if (oldShape == SWMM_XSECT_POLYGON) {
        geom[1] = std::isfinite(width) ? width : 0.0;
        geom[2] = geom[3] = 0.0;
    }
    return true;
}

int xsectShapeSet(SWMM_Engine engine, int link, int shape)
{
    int oldShape = -1;
    double g[4];
    const int rc = swmm_link_get_xsect(engine, link, &oldShape, &g[0], &g[1], &g[2], &g[3]);
    if (rc != SWMM_OK) return rc;
    if (!numericXsectShape(shape) || oldShape == SWMM_XSECT_CUSTOM)
        return SWMM_ERR_BADPARAM;
    if (!seedNumericXsectGeometry(engine, link, oldShape, g)) return SWMM_ERR_BADPARAM;
    return swmm_link_set_xsect(engine, link, shape, g[0], g[1], g[2], g[3]);
}

// geom ordinal (1..4) for an inline xsect-geom setter tag, else 0.
/**
 * @param[in] tag Exact setter token, case-sensitive no trimming.
 * @return 1..4 for link_xsect_geomN, zero otherwise. Pure dispatch mapping, no source access.
 */
int xsectGeomOrdinalForTag(const QString &tag)
{
    if (tag == QStringLiteral("link_xsect_geom1"))
        return 1;
    if (tag == QStringLiteral("link_xsect_geom2"))
        return 2;
    if (tag == QStringLiteral("link_xsect_geom3"))
        return 3;
    if (tag == QStringLiteral("link_xsect_geom4"))
        return 4;
    return 0;
}
// Current SWMM_XSECT_* shape id for the named link, or -1 on lookup
// failure. Used by data()/flags() to gray out inapplicable geom cells.
/**
 * @param[in] layer Optional borrowed source, needs live engine.
 * @param[in] name Exact nonempty object name, UTF-8 lookup.
 * @return Current link cross-section shape enum, -1 missing source/engine/name/index/getter
 *   failure. No type correction, source write or cache.
 */
int linkShapeForName(SWMMModelLayer *layer, const QString &name)
{
    if (!layer || !layer->engine() || name.isEmpty())
        return -1;
    const int li = swmm_link_index(layer->engine(), name.toUtf8().constData());
    if (li < 0)
        return -1;
    int shape = 0;
    double g1 = 0, g2 = 0, g3 = 0, g4 = 0;
    if (swmm_link_get_xsect(layer->engine(), li, &shape, &g1, &g2, &g3, &g4) != SWMM_OK)
        return -1;
    return shape;
}

// Storage-shape counterparts of the two helpers above. The three dimension columns
// carry a generic header ("Shape param N") because their meaning is shape-dependent,
// so data()/flags() use these to supply the per-shape tooltip and to blank + lock the
// cells that the live shape doesn't use (a cylinder has no side slope).
/**
 * @param[in] tag Exact setter token, case-sensitive no trimming.
 * @return 1..3 for node_storage_paramN, zero otherwise. Pure dispatch mapping, no source access.
 */
int storageParamOrdinalForTag(const QString &tag)
{
    if (tag == QStringLiteral("node_storage_param1"))
        return 1;
    if (tag == QStringLiteral("node_storage_param2"))
        return 2;
    if (tag == QStringLiteral("node_storage_param3"))
        return 3;
    return 0;
}
// Current SWMM_StorageShape for the named node, or -1 on lookup failure.
/**
 * @param[in] layer Optional borrowed source, needs live engine.
 * @param[in] name Exact nonempty object name, UTF-8 lookup.
 * @return Current node storage shape enum, -1 missing source/engine/name/index/getter failure. No
 *   type correction, source write or cache.
 */
int storageShapeForName(SWMMModelLayer *layer, const QString &name)
{
    if (!layer || !layer->engine() || name.isEmpty())
        return -1;
    const int ni = swmm_node_index(layer->engine(), name.toUtf8().constData());
    if (ni < 0)
        return -1;
    int shape = 0;
    if (swmm_node_get_storage_shape(layer->engine(), ni, &shape) != SWMM_OK)
        return -1;
    return shape;
}

// Phase 3 — subcatchment infiltration. Model code via the int path; the
// per-model parameter columns read/write the engine's shared infil_p1..p4
// store through the typed getters/setters. The double setters preserve the
// model code (the engine's set_infil_horton/_green_ampt stamp the canonical
// code, which would demote a Mod-Horton/Mod-GA subcatchment) — mirrors
// SWMMSubcatchPropertyAdapter's read-modify-write slots.
/**
 * @param[in] e Borrowed engine.
 * @param[in] idx Current zero-based subcatchment.
 * @param[out] v Infiltration model output forwarded to API, nullability follows API.
 * @return Engine get_infil_model status, no mutation.
 */
int infilModelGetI(SWMM_Engine e, int idx, int *v)
{
    return swmm_subcatch_get_infil_model(e, idx, v);
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] idx Current zero-based subcatchment.
 * @param[in] v Infiltration model code 0..4; API validates.
 * @return Engine set_infil_model status; model selection only, overloaded parameter slots not reset
 *   or reinterpreted here. No notification/undo wrapper.
 */
int infilModelSetI(SWMM_Engine e, int idx, int v)
{
    return swmm_subcatch_set_infil_model(e, idx, v);
}

int infilFamily(int model) { return model < 2 ? 0 : model < 4 ? 2 : 4; }

int infilFieldSlot(const QString &tag)
{
    if (tag == "subcatch_horton_f0" || tag == "subcatch_ga_suction" || tag == "subcatch_cn") return 0;
    if (tag == "subcatch_horton_fmin" || tag == "subcatch_ga_conduct") return 1;
    if (tag == "subcatch_horton_decay" || tag == "subcatch_ga_deficit" || tag == "subcatch_cn_dry") return 2;
    if (tag == "subcatch_horton_drytime") return 3;
    return -1;
}

bool infilFieldApplies(SWMM_Engine engine, const QString &name, const QString &tag)
{
    int model = -1;
    const int sub = swmm_subcatch_index(engine, name.toUtf8().constData());
    if (sub < 0 || swmm_subcatch_get_infil_model(engine, sub, &model) != SWMM_OK || model < 0 || model > 4) return false;
    return tag.startsWith("subcatch_horton_") ? model < 2 :
           tag.startsWith("subcatch_ga_") ? model == 2 || model == 3 : model == 4;
}

bool gageSourceField(const QString &tag)
{
    return tag == "gage_data_source" || tag == "gage_series_ref" || tag == "gage_file_path" ||
           tag == "gage_file_format" || tag == "gage_file_column" || tag == "gage_station_id";
}
/**
 * @param[in] e Borrowed engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[out] v Required nonnull initial Horton capacity in inches/hour or mm/hour; initialized
 *   tuple member written even on read failure.
 * @return Family tuple-read status. Reads overloaded slots without validating current method;
 *   caller chooses matching family. No source mutation.
 */
int hortonF0Get(SWMM_Engine e, int i, double *v)
{
    double f0 = 0, fmin = 0, d = 0, dt = 0;
    int rc = swmm_subcatch_get_infil_horton(e, i, &f0, &fmin, &d, &dt);
    *v = f0;
    return rc;
}
/**
 * @param[in] e Borrowed engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[out] v Required nonnull minimum Horton capacity in inches/hour or mm/hour; initialized
 *   tuple member written even on read failure.
 * @return Family tuple-read status. Reads overloaded slots without validating current method;
 *   caller chooses matching family. No source mutation.
 */
int hortonFminGet(SWMM_Engine e, int i, double *v)
{
    double f0 = 0, fmin = 0, d = 0, dt = 0;
    int rc = swmm_subcatch_get_infil_horton(e, i, &f0, &fmin, &d, &dt);
    *v = fmin;
    return rc;
}
/**
 * @param[in] e Borrowed engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[out] v Required nonnull Horton decay constant in per hour; initialized tuple member
 *   written even on read failure.
 * @return Family tuple-read status. Reads overloaded slots without validating current method;
 *   caller chooses matching family. No source mutation.
 */
int hortonDecayGet(SWMM_Engine e, int i, double *v)
{
    double f0 = 0, fmin = 0, d = 0, dt = 0;
    int rc = swmm_subcatch_get_infil_horton(e, i, &f0, &fmin, &d, &dt);
    *v = d;
    return rc;
}
/**
 * @param[in] e Borrowed engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[out] v Required nonnull Horton drying time in days; initialized tuple member written even
 *   on read failure.
 * @return Family tuple-read status. Reads overloaded slots without validating current method;
 *   caller chooses matching family. No source mutation.
 */
int hortonDryGet(SWMM_Engine e, int i, double *v)
{
    double f0 = 0, fmin = 0, d = 0, dt = 0;
    int rc = swmm_subcatch_get_infil_horton(e, i, &f0, &fmin, &d, &dt);
    *v = dt;
    return rc;
}
/**
 * @param[in] e Borrowed mutable engine, caller serializes.
 * @param[in] i Current zero-based subcatchment.
 * @param[in] f0 Initial capacity, inches/hour or mm/hour.
 * @param[in] fmin Minimum capacity, same units.
 * @param[in] d Decay constant per hour.
 * @param[in] dt Drying time days.
 * @return Family setter status ONLY. Save old method with unchecked getter(default 0), write
 *   complete tuple, restore method if successful ignoring restoration result. No finite/range
 *   clamp, atomic rollback, undo/notification or disk save; method can be wrong if initial probe
 *   fails.
 */
int hortonWrite(SWMM_Engine e, int i, double f0, double fmin, double d, double dt)
{
    int model = 0;
    swmm_subcatch_get_infil_model(e, i, &model);
    const int rc = swmm_subcatch_set_infil_horton(e, i, f0, fmin, d, dt);
    if (rc == SWMM_OK)
        swmm_subcatch_set_infil_model(e, i, model);
    return rc;
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[in] v New initial Horton capacity in inches/hour or mm/hour, no wrapper finite/range
 *   validation.
 * @return BADINDEX for ANY initial family-read failure, otherwise Horton whole-tuple write status.
 *   Preserve other tuple slots and attempt restore of previous method after successful write,
 *   retaining Modified variants; restoration error ignored, no rollback or model notification.
 */
int hortonF0Set(SWMM_Engine e, int i, double v)
{
    double f0 = 0, fmin = 0, d = 0, dt = 0;
    if (swmm_subcatch_get_infil_horton(e, i, &f0, &fmin, &d, &dt) != SWMM_OK)
        return SWMM_ERR_BADINDEX;
    return hortonWrite(e, i, v, fmin, d, dt);
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[in] v New minimum Horton capacity in inches/hour or mm/hour, no wrapper finite/range
 *   validation.
 * @return BADINDEX for ANY initial family-read failure, otherwise Horton whole-tuple write status.
 *   Preserve other tuple slots and attempt restore of previous method after successful write,
 *   retaining Modified variants; restoration error ignored, no rollback or model notification.
 */
int hortonFminSet(SWMM_Engine e, int i, double v)
{
    double f0 = 0, fmin = 0, d = 0, dt = 0;
    if (swmm_subcatch_get_infil_horton(e, i, &f0, &fmin, &d, &dt) != SWMM_OK)
        return SWMM_ERR_BADINDEX;
    return hortonWrite(e, i, f0, v, d, dt);
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[in] v New Horton decay constant in per hour, no wrapper finite/range validation.
 * @return BADINDEX for ANY initial family-read failure, otherwise Horton whole-tuple write status.
 *   Preserve other tuple slots and attempt restore of previous method after successful write,
 *   retaining Modified variants; restoration error ignored, no rollback or model notification.
 */
int hortonDecaySet(SWMM_Engine e, int i, double v)
{
    double f0 = 0, fmin = 0, d = 0, dt = 0;
    if (swmm_subcatch_get_infil_horton(e, i, &f0, &fmin, &d, &dt) != SWMM_OK)
        return SWMM_ERR_BADINDEX;
    return hortonWrite(e, i, f0, fmin, v, dt);
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[in] v New Horton drying time in days, no wrapper finite/range validation.
 * @return BADINDEX for ANY initial family-read failure, otherwise Horton whole-tuple write status.
 *   Preserve other tuple slots and attempt restore of previous method after successful write,
 *   retaining Modified variants; restoration error ignored, no rollback or model notification.
 */
int hortonDrySet(SWMM_Engine e, int i, double v)
{
    double f0 = 0, fmin = 0, d = 0, dt = 0;
    if (swmm_subcatch_get_infil_horton(e, i, &f0, &fmin, &d, &dt) != SWMM_OK)
        return SWMM_ERR_BADINDEX;
    return hortonWrite(e, i, f0, fmin, d, v);
}
/**
 * @param[in] e Borrowed engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[out] v Required nonnull Green-Ampt suction in inches/mm; initialized tuple member written
 *   even on read failure.
 * @return Family tuple-read status. Reads overloaded slots without validating current method;
 *   caller chooses matching family. No source mutation.
 */
int gaSuctionGet(SWMM_Engine e, int i, double *v)
{
    double s = 0, k = 0, d = 0;
    int rc = swmm_subcatch_get_infil_green_ampt(e, i, &s, &k, &d);
    *v = s;
    return rc;
}
/**
 * @param[in] e Borrowed engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[out] v Required nonnull Green-Ampt conductivity in inches/hour or mm/hour; initialized
 *   tuple member written even on read failure.
 * @return Family tuple-read status. Reads overloaded slots without validating current method;
 *   caller chooses matching family. No source mutation.
 */
int gaConductGet(SWMM_Engine e, int i, double *v)
{
    double s = 0, k = 0, d = 0;
    int rc = swmm_subcatch_get_infil_green_ampt(e, i, &s, &k, &d);
    *v = k;
    return rc;
}
/**
 * @param[in] e Borrowed engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[out] v Required nonnull initial moisture deficit in fraction; initialized tuple member
 *   written even on read failure.
 * @return Family tuple-read status. Reads overloaded slots without validating current method;
 *   caller chooses matching family. No source mutation.
 */
int gaDeficitGet(SWMM_Engine e, int i, double *v)
{
    double s = 0, k = 0, d = 0;
    int rc = swmm_subcatch_get_infil_green_ampt(e, i, &s, &k, &d);
    *v = d;
    return rc;
}
/**
 * @param[in] e Borrowed mutable engine, caller serializes.
 * @param[in] i Current zero-based subcatchment.
 * @param[in] s Suction inches/mm.
 * @param[in] k Conductivity inches/hour or mm/hour.
 * @param[in] d Initial moisture deficit fraction.
 * @return Family setter status ONLY. Save old method with unchecked getter(default 0), write
 *   complete tuple, restore method if successful ignoring restoration result. No finite/range
 *   clamp, atomic rollback, undo/notification or disk save; method can be wrong if initial probe
 *   fails.
 */
int gaWrite(SWMM_Engine e, int i, double s, double k, double d)
{
    int model = 0;
    swmm_subcatch_get_infil_model(e, i, &model);
    const int rc = swmm_subcatch_set_infil_green_ampt(e, i, s, k, d);
    if (rc == SWMM_OK)
        swmm_subcatch_set_infil_model(e, i, model);
    return rc;
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[in] v New Green-Ampt suction in inches/mm, no wrapper finite/range validation.
 * @return BADINDEX for ANY initial family-read failure, otherwise Green-Ampt whole-tuple write
 *   status. Preserve other tuple slots and attempt restore of previous method after successful
 *   write, retaining Modified variants; restoration error ignored, no rollback or model
 *   notification.
 */
int gaSuctionSet(SWMM_Engine e, int i, double v)
{
    double s = 0, k = 0, d = 0;
    if (swmm_subcatch_get_infil_green_ampt(e, i, &s, &k, &d) != SWMM_OK)
        return SWMM_ERR_BADINDEX;
    return gaWrite(e, i, v, k, d);
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[in] v New Green-Ampt conductivity in inches/hour or mm/hour, no wrapper finite/range
 *   validation.
 * @return BADINDEX for ANY initial family-read failure, otherwise Green-Ampt whole-tuple write
 *   status. Preserve other tuple slots and attempt restore of previous method after successful
 *   write, retaining Modified variants; restoration error ignored, no rollback or model
 *   notification.
 */
int gaConductSet(SWMM_Engine e, int i, double v)
{
    double s = 0, k = 0, d = 0;
    if (swmm_subcatch_get_infil_green_ampt(e, i, &s, &k, &d) != SWMM_OK)
        return SWMM_ERR_BADINDEX;
    return gaWrite(e, i, s, v, d);
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[in] v New initial moisture deficit in fraction, no wrapper finite/range validation.
 * @return BADINDEX for ANY initial family-read failure, otherwise Green-Ampt whole-tuple write
 *   status. Preserve other tuple slots and attempt restore of previous method after successful
 *   write, retaining Modified variants; restoration error ignored, no rollback or model
 *   notification.
 */
int gaDeficitSet(SWMM_Engine e, int i, double v)
{
    double s = 0, k = 0, d = 0;
    if (swmm_subcatch_get_infil_green_ampt(e, i, &s, &k, &d) != SWMM_OK)
        return SWMM_ERR_BADINDEX;
    return gaWrite(e, i, s, k, v);
}
/**
 * @param[in] e Borrowed engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[out] v Required nonnull Curve Number in dimensionless; initialized tuple member written
 *   even on read failure.
 * @return Family tuple-read status. Reads overloaded slots without validating current method;
 *   caller chooses matching family. No source mutation.
 */
int cnGet(SWMM_Engine e, int i, double *v)
{
    double cn = 0, dt = 0;
    int rc = swmm_subcatch_get_infil_curve_number(e, i, &cn, &dt);
    *v = cn;
    return rc;
}
/**
 * @param[in] e Borrowed engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[out] v Required nonnull Curve Number drying time in days; initialized tuple member written
 *   even on read failure.
 * @return Family tuple-read status. Reads overloaded slots without validating current method;
 *   caller chooses matching family. No source mutation.
 */
int cnDryGet(SWMM_Engine e, int i, double *v)
{
    double cn = 0, dt = 0;
    int rc = swmm_subcatch_get_infil_curve_number(e, i, &cn, &dt);
    *v = dt;
    return rc;
}
/**
 * @param[in] e Borrowed mutable engine, caller serializes.
 * @param[in] i Current zero-based subcatchment.
 * @param[in] cn Dimensionless Curve Number.
 * @param[in] dt Drying time days.
 * @return Family setter status ONLY. Save old method with unchecked getter(default 0), write
 *   complete tuple, restore method if successful ignoring restoration result. No finite/range
 *   clamp, atomic rollback, undo/notification or disk save; method can be wrong if initial probe
 *   fails.
 */
int cnWrite(SWMM_Engine e, int i, double cn, double dt)
{
    int model = 0;
    swmm_subcatch_get_infil_model(e, i, &model);
    const int rc = swmm_subcatch_set_infil_curve_number(e, i, cn, dt);
    if (rc == SWMM_OK)
        swmm_subcatch_set_infil_model(e, i, model);
    return rc;
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[in] v New Curve Number in dimensionless, no wrapper finite/range validation.
 * @return BADINDEX for ANY initial family-read failure, otherwise Curve Number whole-tuple write
 *   status. Preserve other tuple slots and attempt restore of previous method after successful
 *   write, retaining Modified variants; restoration error ignored, no rollback or model
 *   notification.
 */
int cnSet(SWMM_Engine e, int i, double v)
{
    double cn = 0, dt = 0;
    if (swmm_subcatch_get_infil_curve_number(e, i, &cn, &dt) != SWMM_OK)
        return SWMM_ERR_BADINDEX;
    return cnWrite(e, i, v, dt);
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] i Current zero-based subcatchment.
 * @param[in] v New Curve Number drying time in days, no wrapper finite/range validation.
 * @return BADINDEX for ANY initial family-read failure, otherwise Curve Number whole-tuple write
 *   status. Preserve other tuple slots and attempt restore of previous method after successful
 *   write, retaining Modified variants; restoration error ignored, no rollback or model
 *   notification.
 */
int cnDrySet(SWMM_Engine e, int i, double v)
{
    double cn = 0, dt = 0;
    if (swmm_subcatch_get_infil_curve_number(e, i, &cn, &dt) != SWMM_OK)
        return SWMM_ERR_BADINDEX;
    return cnWrite(e, i, cn, v);
}

// ATTRIBUTE_EDITOR_WIRING parity pass (2026-06-04) — outfall fixed
// stage. The engine stores stage / tidal-curve-idx / timeseries-idx in
// a shared union slot (`outfall_param`), so the getter reads as 0 when
// the outfall isn't FIXED — mirrors
// SWMMNodePropertyAdapter::outfallStage(). The setter flips the
// outfall type to FIXED (deliberate engine invariant).
/**
 * @param[in] e Borrowed engine.
 * @param[in] idx Current zero-based outfall node.
 * @param[out] v Required nonnull native length/elevation output; zeroed before type probe, stays
 *   zero for nonFIXED or failure.
 * @return Type-query error, SWMM_OK with zero for nonFIXED, otherwise parameter-get status. No
 *   union-index exposure/type mutation.
 */
int outfallStageGet(SWMM_Engine e, int idx, double *v)
{
    *v = 0.0;
    int type = -1;
    const int rc = swmm_node_get_outfall_type(e, idx, &type);
    if (rc != SWMM_OK)
        return rc;
    if (type != /*FIXED*/ 2)
        return SWMM_OK;
    return swmm_node_get_outfall_param(e, idx, v);
}

// Parity pass — rain gage data-file path. The engine keys file paths
// by object NAME through the relative-path registry
// (swmm_file_path_get/set), so adapt to the (engine, idx) shape the
// dispatch table expects. Mirrors SWMMRainGagePropertyAdapter::
// filePath / setFilePath (displays the original, possibly relative,
// path; the resolved absolute path stays a browser-only row).
/**
 * @param[in] e Borrowed engine.
 * @param[in] idx Current zero-based rain gage.
 * @param[in] len Required positive destination capacity, qstrncpy truncates including terminator on
 *   success; no local guard.
 * @param[out] buf Required writable buffer of len bytes on successful read; untouched on API
 *   failure.
 * @return Underlying read status, path variant BADINDEX if gage ID missing. Read original token
 *   through file registry using current gage ID and 1024-byte absolute/original temporaries;
 *   successful copy qstrncpy into caller buffer. No source/file write.
 */
int gageFilePathGet(SWMM_Engine e, int idx, char *buf, int len)
{
    const char *id = swmm_gage_id(e, idx);
    if (!id)
        return SWMM_ERR_BADINDEX;
    char abs[1024] = {};
    char orig[1024] = {};
    const int rc = swmm_file_path_get(e, SWMM_FILE_RAINGAGE_DATA, id, abs, int(sizeof(abs)), orig,
                                      int(sizeof(orig)));
    if (rc == SWMM_OK)
        qstrncpy(buf, orig, len);
    return rc;
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] idx Current zero-based gage, resolves current ID.
 * @param[in] path Borrowed raw UTF-8 original/relative path, not trimmed/validated here.
 * @return BADINDEX missing gage ID, otherwise file_path_set status. Changes engine path registry,
 *   not file contents/column selector itself; no undo/notification.
 */
int gageFilePathSet(SWMM_Engine e, int idx, const char *path)
{
    const char *id = swmm_gage_id(e, idx);
    if (!id)
        return SWMM_ERR_BADINDEX;
    return swmm_file_path_set(e, SWMM_FILE_RAINGAGE_DATA, id, path);
}

// DA.2 parity — recording interval as a legacy H:MM clock string. The engine
// stores/returns seconds (swmm_gage_get/set_rain_interval); these string
// wrappers let the column ride the SetterEntry string path so the cell shows
// "0:15" (matching the Property Browser combo) instead of raw seconds.
/**
 * @param[in] e Borrowed engine.
 * @param[in] idx Current zero-based rain gage.
 * @param[in] len Required positive destination capacity, qstrncpy truncates including terminator on
 *   success; no local guard.
 * @param[out] buf Required writable buffer of len bytes on successful read; untouched on API
 *   failure.
 * @return Underlying read status, path variant BADINDEX if gage ID missing. Read seconds, round
 *   int(secs+0.5), format legacy H:MM then qstrncpy into caller buffer. No source/file write.
 */
int gageIntervalGet(SWMM_Engine e, int idx, char *buf, int len)
{
    double secs = 0.0;
    const int rc = swmm_gage_get_rain_interval(e, idx, &secs);
    if (rc == SWMM_OK)
        qstrncpy(buf,
                 rain_interval::secondsToHMM(static_cast<int>(secs + 0.5)).toUtf8().constData(),
                 len);
    return rc;
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] idx Current zero-based gage.
 * @param[in] text Borrowed UTF-8 legacy H:MM input, conversion rules follow rain_interval helper.
 * @return BADPARAM if parser returns negative, otherwise engine set_rain_interval(seconds) status.
 *   No model notification/undo or local finite/range clamp.
 */
int gageIntervalSet(SWMM_Engine e, int idx, const char *text)
{
    const int secs = rain_interval::hmmToSeconds(QString::fromUtf8(text));
    if (secs < 0)
        return SWMM_ERR_BADPARAM; // malformed — reject the edit
    return swmm_gage_set_rain_interval(e, idx, static_cast<double>(secs));
}

// Slice AG.4 — storage-unit geometry. The engine keeps the shape, the tabular curve
// index, the functional power-law coefficients (A, B, C) and the raw geometric
// dimensions (p1, p2, p3) in independent slots. These wrappers adapt that to the
// (engine, idx, scalar) dispatch shape the table uses, mirroring
// SWMMNodePropertyAdapter's storage accessors so both views agree.
/**
 * @param[in] e Borrowed engine.
 * @param[in] idx Current zero-based storage node.
 * @param[out] v Shape output forwarded to API, nullability/unchanged-on-error follows API.
 * @return Engine shape-get status, no write.
 */
int storageShapeGetI(SWMM_Engine e, int idx, int *v)
{
    return swmm_node_get_storage_shape(e, idx, v);
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] idx Current zero-based storage node.
 * @param[in] v Storage shape enum 0..5, passed to API for nonTABULAR.
 * @return For TABULAR: existing curve gives SWMM_OK without setting shape, otherwise first
 *   STORAGE-type curve assignment status, or SWMM_OK even if none available. Other shapes return
 *   set_shape status, not later geometry validation/seeding status.
 * @note Functional/geometric setter detaches curve; geometric case rereads dimensions and attempts
 *   them, falling back to 1,1,1 when invalid. Later errors ignored, no tuple snapshot/rollback/undo
 *   or notification.
 */
int storageShapeSetI(SWMM_Engine e, int idx, int v)
{
    if (v == openswmmvis::kStorageTabularId) {
        // Tabular needs a curve; keep the one already attached, else bind the first
        // [STORAGE]-type curve in the model. With none available the switch can't
        // complete and the cell snaps back on re-read.
        int curveIdx = -1;
        swmm_node_get_storage_curve(e, idx, &curveIdx);
        if (curveIdx >= 0)
            return SWMM_OK;
        const int n = swmm_table_count(e);
        for (int i = 0; i < n; ++i) {
            int t = -1;
            if (swmm_table_get_type(e, i, &t) == SWMM_OK && t == 1 /*CURVE_STORAGE*/)
                return swmm_node_set_storage_curve(e, idx, i);
        }
        return SWMM_OK;
    }
    // Functional / geometric — the engine detaches any curve and re-derives the area
    // coefficients from the node's current dimensions.
    const int rc = swmm_node_set_storage_shape(e, idx, v);
    // A geometric shape needs valid L/W/Z, validated atomically by the engine. A
    // node freshly switched to one carries zeroed dims, so a single-cell dimension
    // edit would be rejected and the switch would never "take" (same reasoning as
    // SWMMNodePropertyAdapter::setStorageShape). Seed a valid unit default when the
    // current dims don't validate; keep them when they do so the round-trip is
    // lossless. Both views share this so the panel and the table stay in sync.
    if (rc == SWMM_OK && openswmmvis::storageShapeIsGeometric(v)) {
        double p1 = 0.0, p2 = 0.0, p3 = 0.0;
        swmm_node_get_storage_geometry(e, idx, &p1, &p2, &p3);
        if (swmm_node_set_storage_geometry(e, idx, p1, p2, p3) != SWMM_OK)
            swmm_node_set_storage_geometry(e, idx, 1.0, 1.0, 1.0);
    }
    return rc;
}
// Raw dimensions. Read-modify-write the engine's atomic (p1,p2,p3) triple, exactly as
// the coefficient wrappers below do for (A,B,C). The engine rejects invalid dimensions
// outright, so a bad cell edit leaves the node on its previous geometry.
/**
 * @param[in] e Borrowed engine, C API validates handle/lifecycle.
 * @param[in] idx Current zero-based node index.
 * @param[out] v Required nonnull scalar destination for first storage shape dimension in
 *   shape-specific native geometric units. Written only on successful tuple read, otherwise
 *   untouched.
 * @return Underlying tuple getter status, no source mutation; active shape/type interpretation
 *   remains caller responsibility.
 */
int storageParam1Get(SWMM_Engine e, int idx, double *v)
{
    double p1 = 0, p2 = 0, p3 = 0;
    const int rc = swmm_node_get_storage_geometry(e, idx, &p1, &p2, &p3);
    if (rc == SWMM_OK)
        *v = p1;
    return rc;
}
/**
 * @param[in] e Borrowed engine, mutation lifecycle follows C API.
 * @param[in] idx Current zero-based node index.
 * @param[in] v Replacement first storage shape dimension in shape-specific native geometric units;
 *   no wrapper range/finite clamp.
 * @return Tuple-read error with no write, otherwise tuple-set status. Read-modify-write preserves
 *   other current members, not an inter-thread transaction. No model notification, undo or disk
 *   save here; engine setter may change storage representation/invariants.
 */
int storageParam1Set(SWMM_Engine e, int idx, double v)
{
    double p1 = 0, p2 = 0, p3 = 0;
    const int rc = swmm_node_get_storage_geometry(e, idx, &p1, &p2, &p3);
    if (rc != SWMM_OK)
        return rc;
    return swmm_node_set_storage_geometry(e, idx, v, p2, p3);
}
/**
 * @param[in] e Borrowed engine, C API validates handle/lifecycle.
 * @param[in] idx Current zero-based node index.
 * @param[out] v Required nonnull scalar destination for second storage shape dimension in
 *   shape-specific native geometric units. Written only on successful tuple read, otherwise
 *   untouched.
 * @return Underlying tuple getter status, no source mutation; active shape/type interpretation
 *   remains caller responsibility.
 */
int storageParam2Get(SWMM_Engine e, int idx, double *v)
{
    double p1 = 0, p2 = 0, p3 = 0;
    const int rc = swmm_node_get_storage_geometry(e, idx, &p1, &p2, &p3);
    if (rc == SWMM_OK)
        *v = p2;
    return rc;
}
/**
 * @param[in] e Borrowed engine, mutation lifecycle follows C API.
 * @param[in] idx Current zero-based node index.
 * @param[in] v Replacement second storage shape dimension in shape-specific native geometric units;
 *   no wrapper range/finite clamp.
 * @return Tuple-read error with no write, otherwise tuple-set status. Read-modify-write preserves
 *   other current members, not an inter-thread transaction. No model notification, undo or disk
 *   save here; engine setter may change storage representation/invariants.
 */
int storageParam2Set(SWMM_Engine e, int idx, double v)
{
    double p1 = 0, p2 = 0, p3 = 0;
    const int rc = swmm_node_get_storage_geometry(e, idx, &p1, &p2, &p3);
    if (rc != SWMM_OK)
        return rc;
    return swmm_node_set_storage_geometry(e, idx, p1, v, p3);
}
/**
 * @param[in] e Borrowed engine, C API validates handle/lifecycle.
 * @param[in] idx Current zero-based node index.
 * @param[out] v Required nonnull scalar destination for third storage shape parameter in
 *   shape-specific native geometric units or dimensionless slope. Written only on successful tuple
 *   read, otherwise untouched.
 * @return Underlying tuple getter status, no source mutation; active shape/type interpretation
 *   remains caller responsibility.
 */
int storageParam3Get(SWMM_Engine e, int idx, double *v)
{
    double p1 = 0, p2 = 0, p3 = 0;
    const int rc = swmm_node_get_storage_geometry(e, idx, &p1, &p2, &p3);
    if (rc == SWMM_OK)
        *v = p3;
    return rc;
}
/**
 * @param[in] e Borrowed engine, mutation lifecycle follows C API.
 * @param[in] idx Current zero-based node index.
 * @param[in] v Replacement third storage shape parameter in shape-specific native geometric units
 *   or dimensionless slope; no wrapper range/finite clamp.
 * @return Tuple-read error with no write, otherwise tuple-set status. Read-modify-write preserves
 *   other current members, not an inter-thread transaction. No model notification, undo or disk
 *   save here; engine setter may change storage representation/invariants.
 */
int storageParam3Set(SWMM_Engine e, int idx, double v)
{
    double p1 = 0, p2 = 0, p3 = 0;
    const int rc = swmm_node_get_storage_geometry(e, idx, &p1, &p2, &p3);
    if (rc != SWMM_OK)
        return rc;
    return swmm_node_set_storage_geometry(e, idx, p1, p2, v);
}
/**
 * @param[in] e Borrowed engine, C API validates handle/lifecycle.
 * @param[in] idx Current zero-based node index.
 * @param[out] v Required nonnull scalar destination for functional area-law coefficient A in native
 *   area/length^B. Written only on successful tuple read, otherwise untouched.
 * @return Underlying tuple getter status, no source mutation; active shape/type interpretation
 *   remains caller responsibility.
 */
int storageCoeffAGet(SWMM_Engine e, int idx, double *v)
{
    double a = 0, b = 0, c = 0;
    const int rc = swmm_node_get_storage_functional(e, idx, &a, &b, &c);
    if (rc == SWMM_OK)
        *v = a;
    return rc;
}
/**
 * @param[in] e Borrowed engine, mutation lifecycle follows C API.
 * @param[in] idx Current zero-based node index.
 * @param[in] v Replacement functional area-law coefficient A in native area/length^B; no wrapper
 *   range/finite clamp.
 * @return Tuple-read error with no write, otherwise tuple-set status. Read-modify-write preserves
 *   other current members, not an inter-thread transaction. No model notification, undo or disk
 *   save here; engine setter may change storage representation/invariants.
 */
int storageCoeffASet(SWMM_Engine e, int idx, double v)
{
    double a = 0, b = 0, c = 0;
    const int rc = swmm_node_get_storage_functional(e, idx, &a, &b, &c);
    if (rc != SWMM_OK)
        return rc;
    return swmm_node_set_storage_functional(e, idx, v, b, c);
}
/**
 * @param[in] e Borrowed engine, C API validates handle/lifecycle.
 * @param[in] idx Current zero-based node index.
 * @param[out] v Required nonnull scalar destination for functional area-law exponent B in
 *   dimensionless. Written only on successful tuple read, otherwise untouched.
 * @return Underlying tuple getter status, no source mutation; active shape/type interpretation
 *   remains caller responsibility.
 */
int storageExpBGet(SWMM_Engine e, int idx, double *v)
{
    double a = 0, b = 0, c = 0;
    const int rc = swmm_node_get_storage_functional(e, idx, &a, &b, &c);
    if (rc == SWMM_OK)
        *v = b;
    return rc;
}
/**
 * @param[in] e Borrowed engine, mutation lifecycle follows C API.
 * @param[in] idx Current zero-based node index.
 * @param[in] v Replacement functional area-law exponent B in dimensionless; no wrapper range/finite
 *   clamp.
 * @return Tuple-read error with no write, otherwise tuple-set status. Read-modify-write preserves
 *   other current members, not an inter-thread transaction. No model notification, undo or disk
 *   save here; engine setter may change storage representation/invariants.
 */
int storageExpBSet(SWMM_Engine e, int idx, double v)
{
    double a = 0, b = 0, c = 0;
    const int rc = swmm_node_get_storage_functional(e, idx, &a, &b, &c);
    if (rc != SWMM_OK)
        return rc;
    return swmm_node_set_storage_functional(e, idx, a, v, c);
}
/**
 * @param[in] e Borrowed engine, C API validates handle/lifecycle.
 * @param[in] idx Current zero-based node index.
 * @param[out] v Required nonnull scalar destination for functional area-law constant C in native
 *   area units. Written only on successful tuple read, otherwise untouched.
 * @return Underlying tuple getter status, no source mutation; active shape/type interpretation
 *   remains caller responsibility.
 */
int storageConstCGet(SWMM_Engine e, int idx, double *v)
{
    double a = 0, b = 0, c = 0;
    const int rc = swmm_node_get_storage_functional(e, idx, &a, &b, &c);
    if (rc == SWMM_OK)
        *v = c;
    return rc;
}
/**
 * @param[in] e Borrowed engine, mutation lifecycle follows C API.
 * @param[in] idx Current zero-based node index.
 * @param[in] v Replacement functional area-law constant C in native area units; no wrapper
 *   range/finite clamp.
 * @return Tuple-read error with no write, otherwise tuple-set status. Read-modify-write preserves
 *   other current members, not an inter-thread transaction. No model notification, undo or disk
 *   save here; engine setter may change storage representation/invariants.
 */
int storageConstCSet(SWMM_Engine e, int idx, double v)
{
    double a = 0, b = 0, c = 0;
    const int rc = swmm_node_get_storage_functional(e, idx, &a, &b, &c);
    if (rc != SWMM_OK)
        return rc;
    return swmm_node_set_storage_functional(e, idx, a, b, v);
}

// Virtual junctions share the CatJunctions schema, but their max depth is
// derived (always the pipe crown) — writing it would silently corrupt the
// solver geometry, and reading it shows the crown rather than the ground the
// profile draws.  Route the "Max depth" cell to the rendering rim depth on
// those rows instead; every other node type is untouched.
/**
 * @param[in] e Borrowed engine.
 * @param[in] idx Current zero-based node.
 * @return Successful virtual-flag read and nonzero flag, false error/nonvirtual. No source
 *   mutation.
 */
bool nodeIsVirtual(SWMM_Engine e, int idx)
{
    int v = 0;
    return swmm_node_is_virtual(e, idx, &v) == SWMM_OK && v != 0;
}
/**
 * @param[in] e Borrowed engine.
 * @param[in] idx Current zero-based node.
 * @param[out] v Native project length: rendering rim depth for virtual junction, engine max depth
 *   otherwise; output semantics delegated to chosen API.
 * @return Chosen getter status, virtual-probe failure chooses ordinary max depth. No source
 *   mutation.
 */
int nodeMaxDepthGet(SWMM_Engine e, int idx, double *v)
{
    return nodeIsVirtual(e, idx) ? swmm_node_get_rim_depth(e, idx, v)
                                 : swmm_node_get_max_depth(e, idx, v);
}
/**
 * @param[in] e Borrowed mutable engine.
 * @param[in] idx Current zero-based node.
 * @param[in] v Native project depth, no wrapper validation.
 * @return Rim-depth setter status for successfully detected virtual junction, max-depth setter
 *   otherwise. Probe errors fall back ordinary path; no undo/model notification.
 */
int nodeMaxDepthSet(SWMM_Engine e, int idx, double v)
{
    return nodeIsVirtual(e, idx) ? swmm_node_set_rim_depth(e, idx, v)
                                 : swmm_node_set_max_depth(e, idx, v);
}

/** Node invert through the D4 writer: in ELEVATION mode the attached links keep their elevation. */
int nodeInvertSet(SWMM_Engine e, int idx, double v)
{
    return linkoffsetdisplay::writeNodeInvert(e, idx, v);
}

// Storage exfiltration — the [STORAGE] Green-Ampt tail (Psi / Ksat / IMD).
// The engine reads and writes the triple atomically, so each column
// read-modify-writes, exactly like the functional (A,B,C) coefficients.
/**
 * @param[in] e Borrowed engine, C API validates handle/lifecycle.
 * @param[in] idx Current zero-based node index.
 * @param[out] v Required nonnull scalar destination for storage Green-Ampt suction head in
 *   inches/mm. Assigned initialized tuple member even on API failure.
 * @return Underlying tuple getter status, no source mutation; active shape/type interpretation
 *   remains caller responsibility.
 */
int exfilSuctionGet(SWMM_Engine e, int idx, double *v)
{
    double s = 0, k = 0, i = 0;
    const int rc = swmm_node_get_exfil_params(e, idx, &s, &k, &i);
    *v = s;
    return rc;
}
/**
 * @param[in] e Borrowed engine, C API validates handle/lifecycle.
 * @param[in] idx Current zero-based node index.
 * @param[out] v Required nonnull scalar destination for storage saturated conductivity in
 *   inches/hour or mm/hour. Assigned initialized tuple member even on API failure.
 * @return Underlying tuple getter status, no source mutation; active shape/type interpretation
 *   remains caller responsibility.
 */
int exfilKsatGet(SWMM_Engine e, int idx, double *v)
{
    double s = 0, k = 0, i = 0;
    const int rc = swmm_node_get_exfil_params(e, idx, &s, &k, &i);
    *v = k;
    return rc;
}
/**
 * @param[in] e Borrowed engine, C API validates handle/lifecycle.
 * @param[in] idx Current zero-based node index.
 * @param[out] v Required nonnull scalar destination for storage initial moisture deficit in
 *   fraction. Assigned initialized tuple member even on API failure.
 * @return Underlying tuple getter status, no source mutation; active shape/type interpretation
 *   remains caller responsibility.
 */
int exfilImdGet(SWMM_Engine e, int idx, double *v)
{
    double s = 0, k = 0, i = 0;
    const int rc = swmm_node_get_exfil_params(e, idx, &s, &k, &i);
    *v = i;
    return rc;
}
/**
 * @param[in] e Borrowed engine, mutation lifecycle follows C API.
 * @param[in] idx Current zero-based node index.
 * @param[in] v Replacement storage Green-Ampt suction head in inches/mm; no wrapper range/finite
 *   clamp.
 * @return Tuple-read error with no write, otherwise tuple-set status. Read-modify-write preserves
 *   other current members, not an inter-thread transaction. No model notification, undo or disk
 *   save here; engine setter may change storage representation/invariants.
 */
int exfilSuctionSet(SWMM_Engine e, int idx, double v)
{
    double s = 0, k = 0, i = 0;
    const int rc = swmm_node_get_exfil_params(e, idx, &s, &k, &i);
    if (rc != SWMM_OK)
        return rc;
    return swmm_node_set_exfil_params(e, idx, v, k, i);
}
/**
 * @param[in] e Borrowed engine, mutation lifecycle follows C API.
 * @param[in] idx Current zero-based node index.
 * @param[in] v Replacement storage saturated conductivity in inches/hour or mm/hour; no wrapper
 *   range/finite clamp.
 * @return Tuple-read error with no write, otherwise tuple-set status. Read-modify-write preserves
 *   other current members, not an inter-thread transaction. No model notification, undo or disk
 *   save here; engine setter may change storage representation/invariants.
 */
int exfilKsatSet(SWMM_Engine e, int idx, double v)
{
    double s = 0, k = 0, i = 0;
    const int rc = swmm_node_get_exfil_params(e, idx, &s, &k, &i);
    if (rc != SWMM_OK)
        return rc;
    return swmm_node_set_exfil_params(e, idx, s, v, i);
}
/**
 * @param[in] e Borrowed engine, mutation lifecycle follows C API.
 * @param[in] idx Current zero-based node index.
 * @param[in] v Replacement storage initial moisture deficit in fraction; no wrapper range/finite
 *   clamp.
 * @return Tuple-read error with no write, otherwise tuple-set status. Read-modify-write preserves
 *   other current members, not an inter-thread transaction. No model notification, undo or disk
 *   save here; engine setter may change storage representation/invariants.
 */
int exfilImdSet(SWMM_Engine e, int idx, double v)
{
    double s = 0, k = 0, i = 0;
    const int rc = swmm_node_get_exfil_params(e, idx, &s, &k, &i);
    if (rc != SWMM_OK)
        return rc;
    return swmm_node_set_exfil_params(e, idx, s, k, v);
}

// Durations the engine reports in SECONDS, shown in hours.
//
// The claim that used to sit here — "pump on-time is the one statistic the
// engine reports in seconds; node time-flooded is already hours" — was
// wrong about node time-flooded. `swmm_node_get_stat_time_flooded` and its
// .out counterpart both return seconds (OutputReader multiplies the
// flooded period count by report_step, and statsrpt.c divides by 3600 for
// its display-only "hours" column), while the column here has always been
// labeled "Time Flooded (hr)" — so the cell read 3600x high.
//
// Link surcharge time genuinely is hours already (linkStatsFor divides).
/**
 * @param[in] e Borrowed engine statistics source.
 * @param[in] idx Current zero-based link/pump index.
 * @param[out] v Required nonnull pump on-time in HOURS, initialized seconds divided 3600 even when
 *   getter fails.
 * @return Underlying statistic getter status, no mutation or output-file lookup.
 */
int pumpOnTimeHoursGet(SWMM_Engine e, int idx, double *v)
{
    double seconds = 0.0;
    const int rc = swmm_link_get_stat_pump_on_time(e, idx, &seconds);
    *v = seconds / 3600.0;
    return rc;
}

/**
 * @param[in] e Borrowed engine statistics source.
 * @param[in] idx Current zero-based node index.
 * @param[out] v Required nonnull node flooded duration in HOURS, initialized seconds divided 3600
 *   even when getter fails.
 * @return Underlying statistic getter status, no mutation or output-file lookup.
 */
int nodeTimeFloodedHoursGet(SWMM_Engine e, int idx, double *v)
{
    double seconds = 0.0;
    const int rc = swmm_node_get_stat_time_flooded(e, idx, &seconds);
    *v = seconds / 3600.0;
    return rc;
}

// Effective 1D↔2D coupling type (the class default when not authored).
/**
 * @param[in] e Borrowed engine.
 * @param[in] idx Current zero-based node.
 * @param[out] v Effective 2D coupling type, includes class default when unauthored; forwarded
 *   output/API nullability.
 * @return Engine get_2d_coupling_type status, authored flag intentionally not requested; no write.
 */
int nodeCoupling2DTypeGet(SWMM_Engine e, int idx, int *v)
{
    return swmm_node_get_2d_coupling_type(e, idx, v, nullptr);
}

// Dispatch table — map a setter-tag string to the engine call.
// Double-typed setters drive Numeric columns; Int-typed setters
// drive Enum / Integer / Bool columns.  Each entry populates one
// pair (Fn / FnI) — the other stays null.  The kind field picks
// the right `swmm_*_index` for the name → idx lookup.
struct SetterEntry {
    EntityKind kind = EntityKind::Node;
    // Double path — Numeric columns.
    int (*setFn)(SWMM_Engine, int, double) = nullptr;
    int (*getFn)(SWMM_Engine, int, double *) = nullptr;
    // Int path — Enum / Integer / Bool columns.
    int (*setFnI)(SWMM_Engine, int, int) = nullptr;
    int (*getFnI)(SWMM_Engine, int, int *) = nullptr;
    // String path — Text columns whose engine setter takes `const char*`
    // and whose getter takes `(char* buf, int buflen)`. Used for tag
    // (DB.3) and reusable for any future string attribute.
    int (*setFnS)(SWMM_Engine, int, const char *) = nullptr;
    int (*getFnS)(SWMM_Engine, int, char *, int) = nullptr;
};

// Output-file counterpart of the getter-only dynamics tags. Every accessor
// here takes the object's NAME, because the .out file has its own indexing
// scheme that need not match the engine's — SWMMResultsLayer resolves it.
//
// A null return means "this tag has no output counterpart"; the caller then
// keeps the editing-engine path. That is the case for the three pump-only
// statistics (cycles / on-time / volume pumped), which the binary output
// format simply does not record.
using ResultsStatFn = double (SWMMResultsLayer::*)(const QString &) const;
/**
 * @param[in] tag Exact setter/getter token, no case/whitespace normalization.
 * @return Member-function pointer for recognized node/link/pump/subcatch statistic tag, null
 *   unknown. No source read/cache mutation. No engine ownership/notification. Results getter units
 *   defined by results provider, e.g. pump on-time already hours.
 */
ResultsStatFn resultsStatForUncached(const QString &tag)
{
    // Node
    if (tag == QStringLiteral("node_stat_max_depth"))
        return &SWMMResultsLayer::nodeStatMaxDepth;
    if (tag == QStringLiteral("node_stat_max_overflow"))
        return &SWMMResultsLayer::nodeStatMaxOverflow;
    if (tag == QStringLiteral("node_stat_vol_flooded"))
        return &SWMMResultsLayer::nodeStatVolFlooded;
    if (tag == QStringLiteral("node_stat_time_flooded"))
        return &SWMMResultsLayer::nodeStatTimeFlooded;
    // Link
    if (tag == QStringLiteral("link_stat_max_flow"))
        return &SWMMResultsLayer::linkStatMaxFlow;
    if (tag == QStringLiteral("link_stat_max_velocity"))
        return &SWMMResultsLayer::linkStatMaxVelocity;
    if (tag == QStringLiteral("link_stat_max_filling"))
        return &SWMMResultsLayer::linkStatMaxFilling;
    if (tag == QStringLiteral("link_stat_vol_flow"))
        return &SWMMResultsLayer::linkStatVolFlow;
    if (tag == QStringLiteral("link_stat_surcharge_time"))
        return &SWMMResultsLayer::linkStatSurchargeTime;
    // Pump utilization. linkStatPumpOnTime already returns HOURS, so it
    // stands in for pumpOnTimeHoursGet (the engine getter reports seconds)
    // rather than for the raw C function.
    if (tag == QStringLiteral("link_stat_pump_cycles"))
        return &SWMMResultsLayer::linkStatPumpCycles;
    if (tag == QStringLiteral("link_stat_pump_on_time"))
        return &SWMMResultsLayer::linkStatPumpOnTime;
    if (tag == QStringLiteral("link_stat_pump_volume"))
        return &SWMMResultsLayer::linkStatPumpVolume;
    // Subcatchment
    if (tag == QStringLiteral("subcatch_stat_precip"))
        return &SWMMResultsLayer::subcatchStatPrecip;
    if (tag == QStringLiteral("subcatch_stat_runoff_vol"))
        return &SWMMResultsLayer::subcatchStatRunoffVol;
    if (tag == QStringLiteral("subcatch_stat_max_runoff"))
        return &SWMMResultsLayer::subcatchStatMaxRunoff;
    return nullptr;
}

// Memoized for the same reason as setterFor below — data() dispatches
// through this for every dynamics cell it paints.
/**
 * @param[in] tag Exact setter/getter token, no case/whitespace normalization.
 * @return Memoized results member getter or null unknown. GUI-thread-only mutable static QHash,
 *   caches misses, unbounded distinct tags, no locking. No engine ownership/notification. Results
 *   getter units defined by results provider, e.g. pump on-time already hours.
 */
ResultsStatFn resultsStatFor(const QString &tag)
{
    static QHash<QString, ResultsStatFn> cache;
    const auto it = cache.constFind(tag);
    if (it != cache.constEnd())
        return *it;
    return *cache.insert(tag, resultsStatForUncached(tag));
}

/**
 * @param[in] tag Exact setter/getter token, no case/whitespace normalization.
 * @return EntityKind and matching scalar/int/string get/set function pointers; unknown default
 *   Node/all-null. Dispatch metadata only, does not call functions. No engine
 *   ownership/notification. Results getter units defined by results provider, e.g. pump on-time
 *   already hours.
 */
SetterEntry setterForUncached(const QString &tag)
{
    SetterEntry e;
    // Node — numeric
    if (tag == QStringLiteral("node_invert_elev"))
        return {EntityKind::Node, &nodeInvertSet, &swmm_node_get_invert_elev};
    if (tag == QStringLiteral("node_max_depth"))
        return {EntityKind::Node, &nodeMaxDepthSet, &nodeMaxDepthGet};
    if (tag == QStringLiteral("node_initial_depth"))
        return {EntityKind::Node, &swmm_node_set_initial_depth, &swmm_node_get_initial_depth};
    if (tag == QStringLiteral("node_surcharge_depth"))
        return {EntityKind::Node, &swmm_node_set_surcharge_depth, &swmm_node_get_surcharge_depth};
    if (tag == QStringLiteral("node_storage_area"))
        return {EntityKind::Node, &swmm_node_set_storage_area, &swmm_node_get_storage_area};
    if (tag == QStringLiteral("node_ponded_area"))
        return {EntityKind::Node, &swmm_node_set_pond_area, &swmm_node_get_ponded_area};
    if (tag == QStringLiteral("node_storage_seep_rate"))
        return {EntityKind::Node, &swmm_node_set_storage_seep_rate,
                &swmm_node_get_storage_seep_rate};
    // Slice AG.4 — storage functional coefficients (read-modify-write over
    // the engine's atomic (A,B,C) triple).
    if (tag == QStringLiteral("node_storage_coeff_a"))
        return {EntityKind::Node, &storageCoeffASet, &storageCoeffAGet};
    if (tag == QStringLiteral("node_storage_exp_b"))
        return {EntityKind::Node, &storageExpBSet, &storageExpBGet};
    if (tag == QStringLiteral("node_storage_const_c"))
        return {EntityKind::Node, &storageConstCSet, &storageConstCGet};
    // Storage geometric dimensions (read-modify-write over the engine's atomic
    // (p1,p2,p3) triple). Meaning is per-shape — see storageshapegeom.h.
    if (tag == QStringLiteral("node_storage_param1"))
        return {EntityKind::Node, &storageParam1Set, &storageParam1Get};
    if (tag == QStringLiteral("node_storage_param2"))
        return {EntityKind::Node, &storageParam2Set, &storageParam2Get};
    if (tag == QStringLiteral("node_storage_param3"))
        return {EntityKind::Node, &storageParam3Set, &storageParam3Get};
    // Storage exfiltration — [STORAGE] Green-Ampt tail (Psi / Ksat / IMD).
    if (tag == QStringLiteral("node_exfil_suction"))
        return {EntityKind::Node, &exfilSuctionSet, &exfilSuctionGet};
    if (tag == QStringLiteral("node_exfil_ksat"))
        return {EntityKind::Node, &exfilKsatSet, &exfilKsatGet};
    if (tag == QStringLiteral("node_exfil_imd"))
        return {EntityKind::Node, &exfilImdSet, &exfilImdGet};
    // ATTRIBUTE_EDITOR_WIRING parity pass — outfall fixed stage. The
    // setter also flips the outfall type to FIXED (engine invariant).
    if (tag == QStringLiteral("node_outfall_stage"))
        return {EntityKind::Node, &swmm_node_set_outfall_stage, &outfallStageGet};

    // Node — getter-only (computed + post-run dynamics). No setFn: these
    // tags exist so a ReadOnly column can reach the engine directly instead
    // of going through identifyByName. flags() refuses ItemIsEditable for
    // ReadOnly columns, so the missing setter can never be reached.
    if (tag == QStringLiteral("node_crown_elev"))
        return {EntityKind::Node, nullptr, &swmm_node_get_crown_elev};
    if (tag == QStringLiteral("node_full_volume"))
        return {EntityKind::Node, nullptr, &swmm_node_get_full_volume};
    if (tag == QStringLiteral("node_stat_max_depth"))
        return {EntityKind::Node, nullptr, &swmm_node_get_stat_max_depth};
    if (tag == QStringLiteral("node_stat_max_overflow"))
        return {EntityKind::Node, nullptr, &swmm_node_get_stat_max_overflow};
    if (tag == QStringLiteral("node_stat_vol_flooded"))
        return {EntityKind::Node, nullptr, &swmm_node_get_stat_vol_flooded};
    if (tag == QStringLiteral("node_stat_time_flooded"))
        return {EntityKind::Node, nullptr, &nodeTimeFloodedHoursGet};
    if (tag == QStringLiteral("node_degree")) {
        e.kind = EntityKind::Node;
        e.getFnI = &swmm_node_get_degree;
        return e;
    }

    // Node — int / enum
    if (tag == QStringLiteral("node_outfall_type")) {
        e.kind = EntityKind::Node;
        e.setFnI = &swmm_node_set_outfall_type;
        e.getFnI = &swmm_node_get_outfall_type;
        return e;
    }
    if (tag == QStringLiteral("node_outfall_flap_gate")) {
        e.kind = EntityKind::Node;
        e.setFnI = &swmm_node_set_outfall_flap_gate;
        e.getFnI = &swmm_node_get_outfall_flap_gate;
        return e;
    }
    if (tag == QStringLiteral("node_2d_coupling_type")) {
        e.kind = EntityKind::Node;
        e.setFnI = &swmm_node_set_2d_coupling_type;
        e.getFnI = &nodeCoupling2DTypeGet;
        return e;
    }
    if (tag == QStringLiteral("node_divider_type")) {
        e.kind = EntityKind::Node;
        e.setFnI = &swmm_node_set_divider_type;
        e.getFnI = &swmm_node_get_divider_type;
        return e;
    }
    // Slice AG.4 — storage shape (TABULAR / FUNCTIONAL / the four geometric
    // shapes). The setter attaches or detaches a storage curve for TABULAR and
    // otherwise writes the engine's shape field (see storageShapeSetI).
    if (tag == QStringLiteral("node_storage_shape")) {
        e.kind = EntityKind::Node;
        e.setFnI = &storageShapeSetI;
        e.getFnI = &storageShapeGetI;
        return e;
    }

    // Node — string (DB.3 tag)
    if (tag == QStringLiteral("node_tag")) {
        e.kind = EntityKind::Node;
        e.setFnS = &swmm_node_set_tag;
        e.getFnS = &swmm_node_get_tag;
        return e;
    }

    // Link — numeric
    if (tag == QStringLiteral("link_length"))
        return {EntityKind::Link, &swmm_link_set_length, &swmm_link_get_length};
    if (tag == QStringLiteral("link_roughness"))
        return {EntityKind::Link, &swmm_link_set_roughness, &swmm_link_get_roughness};
    // Offsets are shown/edited in the LINK_OFFSETS convention (elevation when
    // the mode is ELEVATION); the engine store stays in depths.
    if (tag == QStringLiteral("link_offset_up"))
        return {EntityKind::Link, &linkoffsetdisplay::setOffsetUp, &linkoffsetdisplay::getOffsetUp};
    if (tag == QStringLiteral("link_offset_dn"))
        return {EntityKind::Link, &linkoffsetdisplay::setOffsetDn, &linkoffsetdisplay::getOffsetDn};
    if (tag == QStringLiteral("link_crest_height"))
        return {EntityKind::Link, &linkoffsetdisplay::setCrestHeight,
                &linkoffsetdisplay::getCrestHeight};
    if (tag == QStringLiteral("link_discharge_coeff"))
        return {EntityKind::Link, &swmm_link_set_discharge_coeff, &swmm_link_get_discharge_coeff};
    if (tag == QStringLiteral("link_end_contractions"))
        return {EntityKind::Link, &swmm_link_set_end_contractions, &swmm_link_get_end_contractions};
    // ATTRIBUTE_EDITOR_WIRING Phase 1 — conduit scalar parity.
    if (tag == QStringLiteral("link_initial_flow"))
        return {EntityKind::Link, &swmm_link_set_initial_flow, &swmm_link_get_initial_flow};
    if (tag == QStringLiteral("link_max_flow"))
        return {EntityKind::Link, &swmm_link_set_max_flow, &swmm_link_get_max_flow};
    if (tag == QStringLiteral("link_loss_inlet"))
        return {EntityKind::Link, &lossSetInlet, &lossGetInlet};
    if (tag == QStringLiteral("link_loss_outlet"))
        return {EntityKind::Link, &lossSetOutlet, &lossGetOutlet};
    if (tag == QStringLiteral("link_loss_avg"))
        return {EntityKind::Link, &lossSetAvg, &lossGetAvg};
    if (tag == QStringLiteral("link_seep_rate"))
        return {EntityKind::Link, &swmm_link_set_seep_rate, &swmm_link_get_seep_rate};
    // Inline cross-section geom1..geom4 (read-modify-write over the engine
    // xsect tuple; see xsectGeomGet/Set). flags() grays the geoms that
    // don't apply to a given row's shape.
    if (tag == QStringLiteral("link_xsect_shape"))
        return {EntityKind::Link, nullptr, nullptr, &xsectShapeSet, &xsectShapeGet};
    if (tag == QStringLiteral("link_xsect_geom1"))
        return {EntityKind::Link, &xsectGeom1Set, &xsectGeom1Get};
    if (tag == QStringLiteral("link_xsect_geom2"))
        return {EntityKind::Link, &xsectGeom2Set, &xsectGeom2Get};
    if (tag == QStringLiteral("link_xsect_geom3"))
        return {EntityKind::Link, &xsectGeom3Set, &xsectGeom3Get};
    if (tag == QStringLiteral("link_xsect_geom4"))
        return {EntityKind::Link, &xsectGeom4Set, &xsectGeom4Get};
    // Phase 1 — pump startup/shutoff (BN-LINK-05).
    if (tag == QStringLiteral("link_pump_startup_depth"))
        return {EntityKind::Link, &swmm_link_set_pump_startup_depth,
                &swmm_link_get_pump_startup_depth};
    if (tag == QStringLiteral("link_pump_shutoff_depth"))
        return {EntityKind::Link, &swmm_link_set_pump_shutoff_depth,
                &swmm_link_get_pump_shutoff_depth};
    // Phase 1 — orifice open/close rate (BN-LINK-06) + outlet exponent
    // (BN-LINK-04).
    if (tag == QStringLiteral("link_orifice_open_close_rate"))
        return {EntityKind::Link, &swmm_link_set_orifice_open_close_rate,
                &swmm_link_get_orifice_open_close_rate};
    if (tag == QStringLiteral("link_outlet_expon"))
        return {EntityKind::Link, &swmm_link_set_outlet_expon, &swmm_link_get_outlet_expon};

    // Link — int / enum / bool
    if (tag == QStringLiteral("link_flap_gate")) {
        e.kind = EntityKind::Link;
        e.setFnI = &swmm_link_set_flap_gate;
        e.getFnI = &swmm_link_get_flap_gate;
        return e;
    }
    if (tag == QStringLiteral("link_pump_init_state")) {
        e.kind = EntityKind::Link;
        e.setFnI = &swmm_link_set_pump_init_state;
        e.getFnI = &swmm_link_get_pump_init_state;
        return e;
    }
    if (tag == QStringLiteral("link_culvert_code")) {
        e.kind = EntityKind::Link;
        e.setFnI = &swmm_link_set_culvert_code;
        e.getFnI = &swmm_link_get_culvert_code;
        return e;
    }
    // ATTRIBUTE_EDITOR_WIRING Phase 1 — link sub-type enums + barrels.
    if (tag == QStringLiteral("link_orifice_type")) {
        e.kind = EntityKind::Link;
        e.setFnI = &swmm_link_set_orifice_type;
        e.getFnI = &swmm_link_get_orifice_type;
        return e;
    }
    if (tag == QStringLiteral("link_weir_type")) {
        e.kind = EntityKind::Link;
        e.setFnI = &swmm_link_set_weir_type;
        e.getFnI = &swmm_link_get_weir_type;
        return e;
    }
    if (tag == QStringLiteral("link_outlet_rating_type")) {
        e.kind = EntityKind::Link;
        e.setFnI = &swmm_link_set_outlet_rating_type;
        e.getFnI = &swmm_link_get_outlet_rating_type;
        return e;
    }
    if (tag == QStringLiteral("link_barrels")) {
        e.kind = EntityKind::Link;
        e.setFnI = &swmm_link_set_barrels;
        e.getFnI = &swmm_link_get_barrels;
        return e;
    }

    // Link — string ([TAGS], mirrors node_tag).
    if (tag == QStringLiteral("link_tag")) {
        e.kind = EntityKind::Link;
        e.setFnS = &swmm_link_set_tag;
        e.getFnS = &swmm_link_get_tag;
        return e;
    }

    // Link — getter-only (computed + post-run dynamics); see the node
    // getter-only block above for why these carry no setter.
    if (tag == QStringLiteral("link_slope"))
        return {EntityKind::Link, nullptr, &swmm_link_get_slope};
    if (tag == QStringLiteral("link_stat_max_flow"))
        return {EntityKind::Link, nullptr, &swmm_link_get_stat_max_flow};
    if (tag == QStringLiteral("link_stat_max_velocity"))
        return {EntityKind::Link, nullptr, &swmm_link_get_stat_max_velocity};
    if (tag == QStringLiteral("link_stat_max_filling"))
        return {EntityKind::Link, nullptr, &swmm_link_get_stat_max_filling};
    if (tag == QStringLiteral("link_stat_vol_flow"))
        return {EntityKind::Link, nullptr, &swmm_link_get_stat_vol_flow};
    if (tag == QStringLiteral("link_stat_surcharge_time"))
        return {EntityKind::Link, nullptr, &swmm_link_get_stat_surcharge_time};
    if (tag == QStringLiteral("link_stat_pump_on_time"))
        return {EntityKind::Link, nullptr, &pumpOnTimeHoursGet};
    if (tag == QStringLiteral("link_stat_pump_volume"))
        return {EntityKind::Link, nullptr, &swmm_link_get_stat_pump_volume};
    if (tag == QStringLiteral("link_stat_pump_cycles")) {
        e.kind = EntityKind::Link;
        e.getFnI = &swmm_link_get_stat_pump_cycles;
        return e;
    }

    // ATTRIBUTE_EDITOR_WIRING parity pass — rain gage rows.
    if (tag == QStringLiteral("gage_rain_type")) {
        e.kind = EntityKind::Gage;
        e.setFnI = &swmm_gage_set_rain_type;
        e.getFnI = &swmm_gage_get_rain_type;
        return e;
    }
    if (tag == QStringLiteral("gage_data_source")) {
        e.kind = EntityKind::Gage;
        e.setFnI = &swmm_gage_set_data_source;
        e.getFnI = &swmm_gage_get_data_source;
        return e;
    }
    if (tag == QStringLiteral("gage_file_path")) {
        e.kind = EntityKind::Gage;
        e.setFnS = &gageFilePathSet;
        e.getFnS = &gageFilePathGet;
        return e;
    }
    // Multi-column rain file (spec §4 task 4) — the data column selected
    // inside a CSV/TSV/TSF file. Setting a non-empty column switches the
    // engine gage to USER_CSV ("FILE path:col"); mirrors
    // SWMMRainGagePropertyAdapter::fileColumn / setFileColumn.
    if (tag == QStringLiteral("gage_file_column")) {
        e.kind = EntityKind::Gage;
        e.setFnS = &swmm_gage_set_file_column;
        e.getFnS = &swmm_gage_get_file_column;
        return e;
    }
    // Rain-file grammar (review A-2) — plain int codes, so the raw C-API
    // matches setFnI/getFnI with no wrapper.
    if (tag == QStringLiteral("gage_file_format")) {
        e.kind = EntityKind::Gage;
        e.setFnI = &swmm_gage_set_file_format;
        e.getFnI = &swmm_gage_get_file_format;
        return e;
    }
    if (tag == QStringLiteral("gage_interval")) {
        // String path: cell displays/edits the legacy H:MM clock form via
        // the wrappers above (engine stores seconds).
        e.kind = EntityKind::Gage;
        e.setFnS = &gageIntervalSet;
        e.getFnS = &gageIntervalGet;
        return e;
    }
    if (tag == QStringLiteral("gage_snow_factor")) {
        e.kind = EntityKind::Gage;
        e.setFn = &swmm_gage_set_snow_factor;
        e.getFn = &swmm_gage_get_snow_factor;
        return e;
    }
    // ATTRIBUTE_EDITOR_WIRING Phase 4 — rain gage scale factor (engine setters
    // shipped with SWMM 5.3; the GUI had never surfaced them).
    if (tag == QStringLiteral("gage_scale_factor")) {
        e.kind = EntityKind::Gage;
        e.setFn = &swmm_gage_set_scale_factor;
        e.getFn = &swmm_gage_get_scale_factor;
        return e;
    }
    if (tag == QStringLiteral("gage_station_id")) {
        e.kind = EntityKind::Gage;
        e.setFnS = &swmm_gage_set_station_id;
        e.getFnS = &swmm_gage_get_station_id;
        return e;
    }
    if (tag == QStringLiteral("gage_rain_units")) {
        e.kind = EntityKind::Gage;
        e.setFnI = &swmm_gage_set_rain_units;
        e.getFnI = &swmm_gage_get_rain_units;
        return e;
    }

    // Subcatchment — numeric
    if (tag == QStringLiteral("subcatch_area"))
        return {EntityKind::Subcatch, &swmm_subcatch_set_area, &swmm_subcatch_get_area};
    if (tag == QStringLiteral("subcatch_width"))
        return {EntityKind::Subcatch, &swmm_subcatch_set_width, &swmm_subcatch_get_width};
    if (tag == QStringLiteral("subcatch_slope"))
        return {EntityKind::Subcatch, &swmm_subcatch_set_slope, &swmm_subcatch_get_slope};
    if (tag == QStringLiteral("subcatch_imperv_pct"))
        return {EntityKind::Subcatch, &swmm_subcatch_set_imperv_pct, &swmm_subcatch_get_imperv_pct};
    if (tag == QStringLiteral("subcatch_n_imperv"))
        return {EntityKind::Subcatch, &swmm_subcatch_set_n_imperv, &swmm_subcatch_get_n_imperv};
    if (tag == QStringLiteral("subcatch_n_perv"))
        return {EntityKind::Subcatch, &swmm_subcatch_set_n_perv, &swmm_subcatch_get_n_perv};
    if (tag == QStringLiteral("subcatch_ds_imperv"))
        return {EntityKind::Subcatch, &swmm_subcatch_set_ds_imperv, &swmm_subcatch_get_ds_imperv};
    if (tag == QStringLiteral("subcatch_ds_perv"))
        return {EntityKind::Subcatch, &swmm_subcatch_set_ds_perv, &swmm_subcatch_get_ds_perv};

    // Precipitation scale factors (optional [SUBCATCHMENTS] tokens 9 and 10).
    if (tag == QStringLiteral("subcatch_rain_scale_factor"))
        return {EntityKind::Subcatch, &swmm_subcatch_set_rain_scale_factor,
                &swmm_subcatch_get_rain_scale_factor};
    if (tag == QStringLiteral("subcatch_snow_scale_factor"))
        return {EntityKind::Subcatch, &swmm_subcatch_set_snow_scale_factor,
                &swmm_subcatch_get_snow_scale_factor};

    // Phase 3 — infiltration model (int path) + per-model parameters (double).
    if (tag == QStringLiteral("subcatch_infil_model")) {
        SetterEntry e;
        e.kind = EntityKind::Subcatch;
        e.setFnI = &infilModelSetI;
        e.getFnI = &infilModelGetI;
        return e;
    }
    if (tag == QStringLiteral("subcatch_horton_f0"))
        return {EntityKind::Subcatch, &hortonF0Set, &hortonF0Get};
    if (tag == QStringLiteral("subcatch_horton_fmin"))
        return {EntityKind::Subcatch, &hortonFminSet, &hortonFminGet};
    if (tag == QStringLiteral("subcatch_horton_decay"))
        return {EntityKind::Subcatch, &hortonDecaySet, &hortonDecayGet};
    if (tag == QStringLiteral("subcatch_horton_drytime"))
        return {EntityKind::Subcatch, &hortonDrySet, &hortonDryGet};
    if (tag == QStringLiteral("subcatch_ga_suction"))
        return {EntityKind::Subcatch, &gaSuctionSet, &gaSuctionGet};
    if (tag == QStringLiteral("subcatch_ga_conduct"))
        return {EntityKind::Subcatch, &gaConductSet, &gaConductGet};
    if (tag == QStringLiteral("subcatch_ga_deficit"))
        return {EntityKind::Subcatch, &gaDeficitSet, &gaDeficitGet};
    if (tag == QStringLiteral("subcatch_cn"))
        return {EntityKind::Subcatch, &cnSet, &cnGet};
    if (tag == QStringLiteral("subcatch_cn_dry"))
        return {EntityKind::Subcatch, &cnDrySet, &cnDryGet};
    if (tag == QStringLiteral("subcatch_pct_zero"))
        return {EntityKind::Subcatch, &swmm_subcatch_set_zero_imperv_pct,
                &swmm_subcatch_get_zero_imperv_pct};

    // Subcatchment — string ([TAGS], mirrors node_tag / link_tag). The
    // engine has always had these accessors; the table just never had the
    // column, so subcatchments were the one spatial kind you couldn't tag
    // from the Attribute Table.
    if (tag == QStringLiteral("subcatch_tag")) {
        e.kind = EntityKind::Subcatch;
        e.setFnS = &swmm_subcatch_set_tag;
        e.getFnS = &swmm_subcatch_get_tag;
        return e;
    }

    // Subcatchment — getter-only post-run dynamics.
    if (tag == QStringLiteral("subcatch_stat_precip"))
        return {EntityKind::Subcatch, nullptr, &swmm_subcatch_get_stat_precip};
    if (tag == QStringLiteral("subcatch_stat_runoff_vol"))
        return {EntityKind::Subcatch, nullptr, &swmm_subcatch_get_stat_runoff_vol};
    if (tag == QStringLiteral("subcatch_stat_max_runoff"))
        return {EntityKind::Subcatch, nullptr, &swmm_subcatch_get_stat_max_runoff};

    return {};
}

// The chain above is ~100 QString comparisons and used to run for EVERY
// cell read — data(), flags() and commitValueDirect() all dispatch through
// it — so a full-grid walk (filter, sort, export) paid it millions of
// times. Memoize per tag; those three are GUI-thread-only, so a plain
// function-local static needs no lock.
//
// Returns BY VALUE: SetterEntry is a kind plus a few function pointers,
// and a reference into the hash would dangle on the next insert's rehash.
/**
 * @param[in] tag Exact setter/getter token, no case/whitespace normalization.
 * @return Memoized SetterEntry BY VALUE, including all-null unknown. GUI-thread-only mutable static
 *   QHash, caches misses and grows with distinct tags, no locking. No engine
 *   ownership/notification. Results getter units defined by results provider, e.g. pump on-time
 *   already hours.
 */
SetterEntry setterFor(const QString &tag)
{
    static QHash<QString, SetterEntry> cache;
    const auto it = cache.constFind(tag);
    if (it != cache.constEnd())
        return *it;
    return *cache.insert(tag, setterForUncached(tag));
}

// Enum pair-list builders — the Enum delegate consumes a list of
// {label QString, data QVariant} pairs.  Keeping these inline so
// the schema declarations stay compact.
/**
 * @param[in] label Required Latin-1 null-terminated display literal, copied.
 * @param[in] data Stored raw engine enum integer.
 * @return New two-entry [label,data] list, no range/uniqueness/type validation or source access.
 */
QVariantList makePair(const char *label, int data)
{
    QVariantList p;
    p << QString::fromLatin1(label) << QVariant(data);
    return p;
}
QVariantList outfallTypeValues()
{
    return {
        makePair("FREE", 0),  makePair("NORMAL", 1),     makePair("FIXED", 2),
        makePair("TIDAL", 3), makePair("TIMESERIES", 4),
    };
}
QVariantList coupling2DTypeValues()
{
    return {
        makePair("NONE", 0),
        makePair("MANHOLE", 1),
        makePair("GRATE", 2),
        makePair("CURB", 3),
        makePair("OPEN", 4),
        makePair("OUTFALL", 5),
        makePair("Use class default", -1),
    };
}
QVariantList yesNoValues()
{
    return {
        makePair("NO", 0),
        makePair("YES", 1),
    };
}
QVariantList offOnValues()
{
    return {
        makePair("OFF", 0),
        makePair("ON", 1),
    };
}
QVariantList dividerTypeValues()
{
    // Mirrors SWMM_DividerType in openswmm_nodes.h.
    return {
        makePair("CUTOFF", 0),
        makePair("OVERFLOW", 1),
        makePair("TABULAR", 2),
        makePair("WEIR", 3),
    };
}
// Slice AG.4 — storage geometry shape. Mirrors
// SWMMNodePropertyAdapter::StorageShape, whose ordinals in turn match the engine's
// SWMM_StorageShape / the legacy solver's enum StorageType.
//
// NOTE: Tabular is 0 and Functional is 1 — they were 0/1 the OTHER way round before
// the geometric shapes landed. The numbers are the engine's now, not the GUI's.
QVariantList storageShapeValues()
{
    return {
        makePair("TABULAR", 0), makePair("FUNCTIONAL", 1), makePair("CYLINDRICAL", 2),
        makePair("CONICAL", 3), makePair("PARABOLIC", 4),  makePair("PYRAMIDAL", 5),
    };
}
// Phase 3 — infiltration model. Mirrors SWMMSubcatchPropertyAdapter::InfilModel
// and the engine [INFILTRATION] code order.
QVariantList infilModelValues()
{
    return {
        makePair("HORTON", 0),       makePair("MODIFIED_HORTON", 1),
        makePair("GREEN_AMPT", 2),   makePair("MODIFIED_GREEN_AMPT", 3),
        makePair("CURVE_NUMBER", 4),
    };
}
// ATTRIBUTE_EDITOR_WIRING Phase 1 — link sub-type enums. Values mirror
// the engine enums in openswmm_links.h (single ordering source: the
// Q_ENUMs on SWMMLinkPropertyAdapter cite the same legacy combos).
QVariantList orificeTypeValues()
{
    // SWMM_OrificeType; legacy combo at objprops.txt OrificeProps[5].
    return {
        makePair("SIDE", 0),
        makePair("BOTTOM", 1),
    };
}
QVariantList weirTypeValues()
{
    // SWMM_WeirType; legacy combo at objprops.txt WeirProps[5].
    return {
        makePair("TRANSVERSE", 0),  makePair("SIDEFLOW", 1), makePair("V-NOTCH", 2),
        makePair("TRAPEZOIDAL", 3), makePair("ROADWAY", 4),
    };
}
QVariantList outletRatingTypeValues()
{
    // SWMM_OutletRatingType; combo listed in the legacy display order
    // (objprops.txt OutletProps[7]) while the data values carry the
    // engine's numeric encoding.
    return {
        makePair("FUNCTIONAL/DEPTH", 1),
        makePair("TABULAR/DEPTH", 3),
        makePair("FUNCTIONAL/HEAD", 0),
        makePair("TABULAR/HEAD", 2),
    };
}
// ATTRIBUTE_EDITOR_WIRING parity pass — rain gage enums. Values mirror
// SWMM_GageRainType / SWMM_GageDataSource in openswmm_gages.h.
QVariantList gageRainTypeValues()
{
    return {
        makePair("INTENSITY", 0),
        makePair("VOLUME", 1),
        makePair("CUMULATIVE", 2),
    };
}
//! Engine RainFileFormat::USER_CSV — the multi-column grammar.
constexpr int kRainFormatUserCsv = 6;
// Engine RainFileFormat codes. Only these three are ever assigned — the parser
// writes USER_CSV for a "path:col" token and STAN_PRCP for a plain path, the
// resolver can promote STAN_PRCP to USER_CSV, and a gage with no file stays
// UNKNOWN. Codes 0..4 (NWS/DSI/HLY) exist in the engine header but are never
// written, so offering them would offer unreachable states.
QVariantList gageFileFormatValues()
{
    return {
        makePair("AUTO-DETECT", -1),
        makePair("STANDARD", 5),
        makePair("MULTI-COLUMN", 6),
    };
}
QVariantList gageDataSourceValues()
{
    return {
        makePair("TIMESERIES", 0),
        makePair("FILE", 1),
    };
}
// DA.2 parity — file rain-depth units. Mirrors GageData.rain_units (0=IN, 1=MM).
QVariantList gageRainUnitsValues()
{
    return {
        makePair("IN", 0),
        makePair("MM", 1),
    };
}
QVariantList culvertCodeValues()
{
    // Per legacy SWMM5 — 0 = no inlet control (default), 1..57 are
    // HDS-5 culvert codes. ATTRIBUTE_EDITOR_WIRING Phase 0
    // (2026-06-04): built from the shared table in
    // ui/properties/culvertcodes.h so this combo, the Property
    // Browser combobox, and any future UI show identical labels.
    QVariantList values;
    {
        QVariantList p;
        p << culvertCodeLabel(0) << QVariant(0);
        values << QVariant(p);
    }
    for (const CulvertCodeInfo &c : culvertCodes()) {
        QVariantList p;
        p << culvertCodeLabel(c.code) << QVariant(c.code);
        values << QVariant(p);
    }
    return values;
}

} // anonymous

// ---------------------------------------------------------------------------
// Feedback C7 — shared numeric-editor hints for the Properties panel
// ---------------------------------------------------------------------------

double openswmmvis::columnStep(const ColumnSpec &spec)
{
    if (spec.step > 0.0)
        return spec.step;
    return std::pow(10.0, 1 - spec.decimals);
}

std::optional<ColumnSpec> openswmmvis::columnSpecForProperty(const QString &propertyName)
{
    // Q_PROPERTY names are camelCase ("offsetUp"); setter tags are snake_case
    // behind a kind prefix ("link_offset_up", "link_pump_startup_depth").
    QString snake;
    for (const QChar ch : propertyName) {
        if (ch.isUpper()) {
            snake += QLatin1Char('_');
            snake += ch.toLower();
        } else {
            snake += ch;
        }
    }
    if (snake.isEmpty())
        return std::nullopt;

    // Exact match on the category-stripped tag first ("area" must find
    // subcatch_area, not node_ponded_area), then the suffix match that
    // covers the deeper tags.
    static const QStringList kPrefixes = {QStringLiteral("node_"), QStringLiteral("link_"),
                                          QStringLiteral("subcatch_")};
    std::optional<ColumnSpec> bySuffix;
    const QString suffix = QLatin1Char('_') + snake;
    for (int k = 0; k < int(SWMMModelLayer::NumCategories); ++k) {
        const auto specs = schemaForCategory(static_cast<SWMMModelLayer::Category>(k));
        for (const ColumnSpec &spec : specs) {
            if (spec.editor != EditorKind::Numeric)
                continue;
            for (const QString &prefix : kPrefixes) {
                if (spec.setter.startsWith(prefix) && spec.setter.mid(prefix.size()) == snake)
                    return spec;
            }
            if (!bySuffix && spec.setter.endsWith(suffix))
                bySuffix = spec;
        }
    }
    return bySuffix;
}

std::optional<ColumnSpec> openswmmvis::columnSpecForSetter(SWMMModelLayer::Category cat,
                                                           const QString &setter)
{
    if (setter.isEmpty())
        return std::nullopt;
    for (const ColumnSpec &spec : schemaForCategory(cat))
        if (spec.setter == setter)
            return spec;
    return std::nullopt;
}

QString openswmmvis::columnUnitLabel(UnitKind kind)
{
    return unitLabel(kind);
}

SWMMAttributeTableModel::SWMMAttributeTableModel(QObject *parent) : QAbstractTableModel(parent)
{
    rebuildColumnSchema();

    // A flow-units change restates the cell values and the header units
    // together: drop the cached rows and reset (headers re-query unitLabel()).
    if (auto *us = UnitSystem::instance())
        connect(us, &UnitSystem::unitsChanged, this, [this]() { reload(); });
}

void SWMMAttributeTableModel::setSource(SWMMModelLayer *layer, SWMMModelLayer::Category category)
{
    if (m_layer)
        disconnect(m_layer, &SWMMModelLayer::attributeChanged, this,
                   &SWMMAttributeTableModel::invalidateCompoundCache);
    if (m_layer)
        disconnect(m_layer, &SWMMModelLayer::extensionAttributesChanged, this, nullptr);
    if (m_layer)
        disconnect(m_layer, &SWMMModelLayer::optionsChanged, this, nullptr);
    beginResetModel();
    m_layer = layer;
    m_category = category;
    rebuildColumnSchema();
    const int n = m_layer ? m_layer->categoryCount(m_category) : 0;
    m_rowCache.assign(n, {});
    m_rowCacheValid.assign(n, false);
    invalidateCompoundCache();
    endResetModel();
    if (m_layer)
        connect(m_layer, &SWMMModelLayer::attributeChanged, this,
                &SWMMAttributeTableModel::invalidateCompoundCache);
    if (m_layer)
        connect(m_layer, &SWMMModelLayer::extensionAttributesChanged, this, [this](bool schema) {
            if (schema) {
                beginResetModel();
                rebuildColumnSchema();
            }
            m_rowCacheValid.assign(m_rowCacheValid.size(), false);
            if (schema)
                endResetModel();
            else if (rowCount() > 0 && columnCount() > 0)
                emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
        });
    if (m_layer)
        connect(m_layer, &SWMMModelLayer::optionsChanged, this, [this](const QStringList &keys) {
            for (const auto &key : keys)
                if (key.startsWith("HEAT") || key == "RADIATIVE_FLUXES" ||
                    key == "SEDIMENT_EXCHANGE" || key == "SOLAR_RADIATION" ||
                    key == "CLOUD_COVER" || key == "COUPLING_LAW") {
                    if (rowCount() > 0 && columnCount() > 0)
                        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
                    break;
                }
        });
}

void SWMMAttributeTableModel::setResultsSource(SWMMResultsLayer *layer)
{
    if (m_resultsSource == layer)
        return;
    if (m_resultsSource)
        disconnect(m_resultsSource, nullptr, this, nullptr);
    m_resultsSource = layer;
    // Owner 2026-12-10 (R4): the step-value column follows the run's displayed step and its
    // restyles; its header names the row's attribute, so it changes with the run.
    if (layer) {
        const auto refreshStepValues = [this] {
            for (int c = 0; c < m_columnSpecs.size(); ++c)
                if (m_columnSpecs[c].setter.endsWith(QLatin1String("_step_value")) &&
                    rowCount() > 0)
                    emit dataChanged(index(0, c), index(rowCount() - 1, c),
                                     {Qt::DisplayRole, openswmmvis::kAttributeValueRole,
                                      openswmmvis::kAttributeSortRole});
        };
        connect(layer, &SWMMResultsLayer::currentTimeStepChanged, this, refreshStepValues);
        connect(layer, &SWMMResultsLayer::repaintRequested, this, refreshStepValues);
    }
    refreshHeaders();

    // Only the dynamics columns change, and none of them come from the row
    // cache (they read through a getter tag every paint), so a full reset
    // would be gratuitous — it would also drop the user's selection and
    // scroll position every time the active run changes. A dataChanged over
    // the whole grid repaints the affected cells and leaves both alone.
    if (rowCount() > 0 && columnCount() > 0) {
        emit dataChanged(
            index(0, 0), index(rowCount() - 1, columnCount() - 1),
            {Qt::DisplayRole, openswmmvis::kAttributeValueRole, openswmmvis::kAttributeSortRole});
    }
}

QString SWMMAttributeTableModel::offsetModeLabel(const ColumnSpec &spec) const
{
    // LINK_OFFSETS = ELEVATION: the offset columns read/write through the
    // mode-aware linkoffsetdisplay accessors (setter tags link_offset_up /
    // link_offset_dn) and therefore show elevations — label them as such.
    // Resolved at render time, like the unit suffix, so a mode flip only
    // needs a headerDataChanged.
    // Owner 2026-12-10 (R4): the step-value column is headed by the attribute the bound run's
    // row colors by (its display name carries the unit), its plain name without a run.
    if (spec.setter.endsWith(QLatin1String("_step_value"))) {
        const auto *sub = m_resultsSource ? m_resultsSource->featureSublayer(m_category) : nullptr;
        if (!sub || !sub->featureStyle())
            return spec.label;
        for (const auto &field : m_resultsSource->availableAttributes(m_category))
            if (field.name == sub->featureStyle()->attribute())
                return field.displayName;
        return spec.label;
    }
    const bool isUp = spec.setter == QLatin1String("link_offset_up");
    const bool isDn = spec.setter == QLatin1String("link_offset_dn");
    if (!isUp && !isDn)
        return spec.label;
    if (!m_layer || !linkoffsetdisplay::elevationMode(m_layer->engine()))
        return spec.label;
    if (isDn)
        return tr("Downstream Elevation");
    // Conduits / weirs label the upstream slot "Upstream Offset"; orifices
    // and outlets carry a single "Offset" (also measured upstream).
    return spec.label == QLatin1String("Offset") ? tr("Elevation") : tr("Upstream Elevation");
}

void SWMMAttributeTableModel::refreshHeaders()
{
    if (columnCount() > 0)
        emit headerDataChanged(Qt::Horizontal, 0, columnCount() - 1);
}

void SWMMAttributeTableModel::rebuildColumnSchema()
{
    m_columnSpecs = schemaForCategory(m_category);
    const QString type = userFlagObjectType(m_category);
    if (m_layer && (type == "NODE" || m_category == SWMMModelLayer::CatConduits)) {
        const int count = type == "NODE" ? 6 : 14;
        for (int a = 0; a < count; ++a) {
            ColumnSpec spec;
            spec.key =
                QStringLiteral("heat.") + QLatin1String(OpenSWMMVis::heatProperties()[a].key);
            spec.label = tr("Heat: %1").arg(OpenSWMMVis::heatPropertyLabel(a));
            spec.editor = EditorKind::Text;
            spec.setter = "heat_property";
            spec.scalarType = QMetaType::Double;
            spec.tooltip = tr(
                "Authored heat override in SI units / °C. Blank inherits the tag or global value. Process switches determine where it runs.");
            m_columnSpecs.append(spec);
        }
    }
    if (m_layer && m_category == SWMMModelLayer::CatSubcatchments) {
        for (int f = 0; f < OpenSWMMVis::kFrozenGroundValueCount; ++f) {
            ColumnSpec spec;
            spec.key = OpenSWMMVis::frozenGroundFieldKey(f);
            spec.label = tr("Frozen Ground: %1").arg(OpenSWMMVis::frozenGroundFieldLabel(f));
            spec.editor = EditorKind::Text;
            spec.setter = "frozen_ground_field";
            spec.scalarType = QMetaType::Double;
            spec.tooltip = tr(
                "This subcatchment's own [FROZEN_GROUND] row, in SI units. Blank means it has no row of its own and uses the * row, if the model has one. Entering a value creates the row from the * row or the defaults; clearing a value removes the row.");
            m_columnSpecs.append(spec);
        }
    }
    appendInitialQualityColumns();
    appendUserFlagColumns();
    for (const auto &field : openswmmvis::extensionAttributeFields(m_layer, m_category)) {
        const auto label = field.displayName.isEmpty() ? field.name : field.displayName;
        auto column = ro(field.name, field.unit.isEmpty() ? label : label + " (" + field.unit + ')');
        column.scalarType = field.type;
        column.tooltip = tr("Calculated value supplied by an extension.");
        m_columnSpecs.append(column);
    }
    // Keep all ordinary attributes (including dynamic flags and initial
    // quality) together, then the node coupling block, then run summaries.
    // Stable ordering preserves the relative order inside each group.
    std::stable_partition(m_columnSpecs.begin(), m_columnSpecs.end(), [](const ColumnSpec &spec) {
        return !spec.setter.startsWith(QLatin1String("node_2d_"));
    });
    appendDynamicsColumns();
    m_columnKeys.clear();
    m_columnLabels.clear();
    m_columnKeys.reserve(m_columnSpecs.size());
    m_columnLabels.reserve(m_columnSpecs.size());
    for (const auto &spec : m_columnSpecs) {
        m_columnKeys << spec.key;
        m_columnLabels << spec.label;
    }
}

void SWMMAttributeTableModel::reload()
{
    beginResetModel();
    const int n = m_layer ? m_layer->categoryCount(m_category) : 0;
    m_rowCache.assign(n, {});
    m_rowCacheValid.assign(n, false);
    invalidateCompoundCache();
    endResetModel();
}

void SWMMAttributeTableModel::appendInitialQualityColumns()
{
    if (!m_layer)
        return;
    const QString objType = userFlagObjectType(m_category);
    if (objType != QStringLiteral("NODE") && objType != QStringLiteral("LINK"))
        return; // [INITIAL_QUALITY] scopes are NODE | LINK only
    SWMM_Engine eng = m_layer->engine();
    if (!eng)
        return;

    auto makeCol = [](const QString &cons, const QString &label, const QString &tooltip) {
        ColumnSpec spec;
        spec.key = kInitQualityKeyPrefix + cons;
        spec.label = label;
        spec.scalarType = QMetaType::Double;
        spec.editor = EditorKind::Text;              // blank commit clears the override
        spec.setter = QStringLiteral("initquality"); // marks editable;
                                                     // commit dispatches
                                                     // on the key
        spec.tooltip = tooltip;
        return spec;
    };

    const int np = swmm_pollutant_count(eng);
    for (int p = 0; p < np; ++p) {
        const char *id = swmm_pollutant_id(eng, p);
        if (!id)
            continue;
        const QString cons = QString::fromUtf8(id);
        if (cons == "__WATER_AGE__" || cons == "__TEMPERATURE__") continue;
        m_columnSpecs.append(
            makeCol(cons, tr("Init. %1").arg(cons),
                    tr("[INITIAL_QUALITY] override — the element starts the run at "
                       "this %1 concentration instead of the pollutant's global "
                       "initial value. Blank = no override.")
                        .arg(cons)));
    }
    for (int i = 0; i < swmm_reaction_species_count(eng); ++i) {
        char name[1024]{}, units[256]{}; int wall = 0; double a = 0, b = 0;
        if (swmm_reaction_species_get(eng, i, name, sizeof(name), &wall, units, sizeof(units), &a, &b) != SWMM_OK || !name[0] ||
            QByteArray(name) == "__WATER_AGE__" || QByteArray(name) == "__TEMPERATURE__" ||
            swmm_pollutant_index(eng, name) >= 0) continue;
        const auto cons = QString::fromUtf8(name);
        m_columnSpecs.append(makeCol(cons, tr("Init. %1 (%2)").arg(cons, QString::fromUtf8(units)),
            tr("Configured %1 species initial value in %2. Blank inherits; file-sourced values retain their source owner.")
                .arg(wall ? tr("wall") : tr("bulk"), QString::fromUtf8(units))));
    }
    // Reserved species, offered only while their option is on — a value
    // for an off species would be stored-but-inert (the engine warns), so
    // the table does not invite it.
    if (optionYes(eng, "WATER_AGE"))
        m_columnSpecs.append(makeCol(QStringLiteral("__WATER_AGE__"), tr("Init. Water Age (hr)"),
                                     tr("[INITIAL_QUALITY] initial water age in hours (negative "
                                        "extracts age). Blank = no override.")));
    if (optionYes(eng, "HEAT_TRANSPORT"))
        m_columnSpecs.append(makeCol(QStringLiteral("__TEMPERATURE__"),
                                     tr("Init. Temperature (°C)"),
                                     tr("[INITIAL_QUALITY] initial temperature in °C. Blank = no "
                                        "override.")));
}

void SWMMAttributeTableModel::appendUserFlagColumns()
{
    if (!m_layer)
        return;
    const QString objType = userFlagObjectType(m_category);
    if (objType.isEmpty())
        return;
    auto *ufm = m_layer->ensureUserFlagsModel();
    if (!ufm)
        return;

    // ATTRIBUTE_EDITOR_WIRING follow-up (2026-06-04) — per-object
    // "User Flags" cell, Property Browser parity: every category whose
    // objects carry [USER_FLAG_VALUES] assignments gets the same
    // summary + UserFlagValuesDialog button the browser row shows,
    // ahead of the per-flag columns below.
    m_columnSpecs.append(compoundCol(QStringLiteral("User flags"), QStringLiteral("User Flags"),
                                     QStringLiteral("userflags_ref")));

    using openswmmvis::ui::UserFlagsModel;
    for (const auto &def : ufm->defs()) {
        ColumnSpec spec;
        spec.key = kUserFlagKeyPrefix + def.name;
        spec.label = def.name;
        spec.setter = QStringLiteral("userflag"); // marks editable; commit
                                                  // dispatches on the key
        spec.tooltip = def.description;
        spec.scalarType = def.type == UserFlagsModel::FlagType::Integer ? QMetaType::LongLong
                          : def.type == UserFlagsModel::FlagType::Real  ? QMetaType::Double
                                                                        : QMetaType::QString;
        if (def.type == UserFlagsModel::FlagType::Boolean) {
            // Explicit (unset) entry so the user can return a boolean flag
            // to the unassigned state from the combo. Labels match the INP
            // tokens the engine round-trips (YES / NO).
            spec.editor = EditorKind::Enum;
            spec.enumValues = {makePair("(unset)", -1), makePair("YES", 1), makePair("NO", 0)};
        } else {
            // Integer / Real / String all edit as text: a blank commit
            // clears the assignment (returns the flag to unset), and the
            // engine validates numeric strings against the declared type.
            spec.editor = EditorKind::Text;
        }
        m_columnSpecs.append(spec);
    }
}

void SWMMAttributeTableModel::appendDynamicsColumns()
{
    m_columnSpecs.append(dynamicsForCategory(m_category));
}

void SWMMAttributeTableModel::invalidateCompoundCache()
{
    m_inflowCountByNode.clear();
    m_dwfCountByNode.clear();
    m_rdiiCountByNode.clear();
    m_treatmentActiveByNode.clear();
    m_compoundPollutantCount = 0;
    m_compoundCacheBuilt = false;
    m_initQualityByElem.clear();
    m_initQualityFileFields.clear();
    m_initQualityCacheBuilt = false;
}

void SWMMAttributeTableModel::ensureInitQualityCacheBuilt() const
{
    if (m_initQualityCacheBuilt)
        return;
    m_initQualityCacheBuilt = true;
    m_initQualityByElem.clear();
    m_initQualityFileFields.clear();
    if (!m_layer)
        return;
    SWMM_Engine eng = m_layer->engine();
    if (!eng)
        return;

    const int wantLink = userFlagObjectType(m_category) == QStringLiteral("LINK") ? 1 : 0;
    const int total = swmm_init_quality_count(eng);
    for (int i = 0; i < total; ++i) {
        int is_link = 0, elem = -1;
        char cons[4096] = {0};
        double value = 0.0;
        if (swmm_init_quality_get(eng, i, &is_link, &elem, cons, sizeof(cons), &value) != SWMM_OK)
            continue;
        if (is_link != wantLink)
            continue;
        m_initQualityByElem[elem].insert(QString::fromUtf8(cons), value);
        if (swmm_init_quality_is_file(eng, i)) m_initQualityFileFields[elem].insert(QString::fromUtf8(cons));
    }
}

void SWMMAttributeTableModel::ensureCompoundCacheBuilt() const
{
    if (m_compoundCacheBuilt)
        return;
    if (!m_layer) {
        m_compoundCacheBuilt = true;
        return;
    }
    SWMM_Engine eng = m_layer->engine();
    if (!eng) {
        m_compoundCacheBuilt = true;
        return;
    }

    m_inflowCountByNode.clear();
    m_dwfCountByNode.clear();
    m_rdiiCountByNode.clear();
    m_treatmentActiveByNode.clear();

    // Inflows — one engine scan over all external inflows; bucket
    // counts by destination node index. Replaces what used to be a
    // full O(inflows) loop per *cell*.
    {
        const int total = swmm_ext_inflow_count(eng);
        char consBuf[64], tsBuf[64], typeBuf[16], patBuf[64];
        for (int i = 0; i < total; ++i) {
            int ni = -1;
            double mf = 0.0, sf = 0.0, base = 0.0;
            if (swmm_ext_inflow_get(eng, i, &ni, consBuf, sizeof(consBuf), tsBuf, sizeof(tsBuf),
                                    typeBuf, sizeof(typeBuf), &mf, &sf, &base, patBuf,
                                    sizeof(patBuf)) != SWMM_OK)
                continue;
            if (ni >= 0)
                ++m_inflowCountByNode[ni];
        }
    }
    {
        const int total = swmm_dwf_count(eng);
        char consBuf[64], p1Buf[64], p2Buf[64], p3Buf[64], p4Buf[64];
        for (int i = 0; i < total; ++i) {
            int ni = -1;
            double avg = 0.0;
            if (swmm_dwf_get(eng, i, &ni, consBuf, sizeof(consBuf), &avg, p1Buf, sizeof(p1Buf),
                             p2Buf, sizeof(p2Buf), p3Buf, sizeof(p3Buf), p4Buf,
                             sizeof(p4Buf)) != SWMM_OK)
                continue;
            if (ni >= 0)
                ++m_dwfCountByNode[ni];
        }
    }
    {
        const int total = swmm_rdii_count(eng);
        char uhBuf[128];
        for (int i = 0; i < total; ++i) {
            int ni = -1;
            double area = 0.0;
            if (swmm_rdii_get(eng, i, &ni, uhBuf, sizeof(uhBuf), &area) != SWMM_OK)
                continue;
            if (ni >= 0)
                ++m_rdiiCountByNode[ni];
        }
    }
    // Treatment — pollutant_count is a one-time read; the per-node
    // "active" count requires probing each (node, pollutant) pair. We
    // defer that until a Treatment cell is actually requested
    // (computed inline against the cached pollutant count) so we
    // don't pay it on tables that never look at treatment.
    m_compoundPollutantCount = swmm_pollutant_count(eng);
    m_compoundCacheBuilt = true;
}

int SWMMAttributeTableModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    if (!m_layer)
        return 0;
    return m_layer->categoryCount(m_category);
}

int SWMMAttributeTableModel::columnCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_columnKeys.size();
}

QVariant SWMMAttributeTableModel::headerData(int section, Qt::Orientation orientation,
                                             int role) const
{
    // Round-4 follow-up 2026-05-12 — resolve the semantic unit at
    // render time so the header reflects the project's active flow
    // units (US-customary vs SI).
    if (orientation == Qt::Horizontal && section >= 0 && section < m_columnSpecs.size()) {
        const auto &spec = m_columnSpecs[section];
        if (role == openswmmvis::AttributeGroupRole)
            return openswmmvis::attributeGroup(spec.setter);
        const QString u = unitLabel(spec.unit);
        if (role == Qt::ToolTipRole) {
            // User-flag columns carry the flag description instead of a
            // unit suffix.
            if (!spec.tooltip.isEmpty())
                return spec.tooltip;
            return u.isEmpty() ? QVariant() : QVariant(tr("Units: %1").arg(u));
        }
        if (role == Qt::DisplayRole) {
            const QString label = offsetModeLabel(spec);
            if (u.isEmpty())
                return label;
            return tr("%1 (%2)").arg(label, u);
        }
    }
    if (orientation == Qt::Vertical && role == Qt::DisplayRole)
        return section + 1; // 1-based row numbers; minor nicety
    return {};
}

QString SWMMAttributeTableModel::objectNameAt(int row) const
{
    if (!m_layer)
        return {};
    if (row < 0 || row >= m_layer->categoryCount(m_category))
        return {};
    return m_layer->objectNameAt(m_category, row);
}

int SWMMAttributeTableModel::rowForName(const QString &name) const
{
    if (!m_layer || name.isEmpty())
        return -1;
    SWMMModelLayer::Category cat;
    int row = -1;
    if (m_layer->findObjectLocation(name, &cat, &row) && cat == m_category)
        return row;
    // Node and link namespaces can contain the same ID.
    for (int candidate = 0; candidate < rowCount(); ++candidate)
        if (objectNameAt(candidate) == name)
            return candidate;
    return -1;
}

QVariantMap SWMMAttributeTableModel::rowData(int row) const
{
    if (!m_layer)
        return {};
    if (row < 0 || row >= m_rowCache.size())
        return {};
    if (!m_rowCacheValid[row]) {
        const QString name = m_layer->objectNameAt(m_category, row);
        // Kind-scoped: this table is bound to ONE category, and SWMM names
        // are per-type namespaces — without the mask a rain gage sharing its
        // name with a subcatchment (or a link with a node) read the OTHER
        // object's attribute map here. kindBitForCategory returns 0 for the
        // non-spatial categories (curves, timeseries, …) — keep those on the
        // unscoped lookup they always used.
        const quint8 kindBit = SWMMModelLayer::kindBitForCategory(m_category);
        m_rowCache[row] =
            m_layer->identifyByName(name, kindBit ? kindBit : SWMMModelLayer::kKindAll);
        m_rowCacheValid[row] = true;
    }
    return m_rowCache[row];
}

QVariant SWMMAttributeTableModel::data(const QModelIndex &index, int role) const
{
    if (role == openswmmvis::kAttributeValueRole || role == openswmmvis::kAttributeSortRole)
        return openswmmvis::attributeValue(data(index, Qt::DisplayRole));
    if (!index.isValid())
        return {};

    const int row = index.row();
    const int col = index.column();
    if (col < 0 || col >= m_columnSpecs.size())
        return {};

    if (role == openswmmvis::kLinkEndpointRole) {
        const auto &spec = m_columnSpecs[col];
        if (!m_layer || spec.editor != EditorKind::LinkEndpoint)
            return {};
        return QVariant::fromValue(LinkEndpointRef{m_layer->engine(), objectNameAt(row),
                                                   spec.setter == QLatin1String("link_from_node"),
                                                   data(index, Qt::EditRole).toString()});
    }

    if (role == openswmmvis::kCulvertConduitRole) {
        if (!m_layer || m_columnSpecs[col].setter != QLatin1String("link_culvert_code"))
            return {};
        const SWMM_Engine engine = m_layer->engine();
        return QVariant::fromValue(openswmmvis::ui::culvertConduitOf(
            engine, swmm_link_index(engine, objectNameAt(row).toUtf8().constData())));
    }

    if (role == openswmmvis::kDisabledEnumValuesRole &&
        m_columnSpecs[col].setter == QLatin1String("link_xsect_shape"))
        return QVariantList{int(SWMM_XSECT_IRREGULAR), int(SWMM_XSECT_STREET),
                            int(SWMM_XSECT_CUSTOM), int(SWMM_XSECT_POLYGON)};
    if (role == openswmmvis::kDisabledEnumValuesRole && m_columnSpecs[col].setter == QLatin1String("node_outfall_type"))
        return QVariantList{3, 4}; // Named tidal curve / stage series pickers.
    if (role == openswmmvis::kDisabledEnumValuesRole && m_columnSpecs[col].setter == QLatin1String("node_storage_shape"))
        return QVariantList{openswmmvis::kStorageTabularId};
    if (role == openswmmvis::kDisabledEnumValuesRole && m_columnSpecs[col].setter == "node_divider_type")
        return QVariantList{2};

    if (role == openswmmvis::kDisabledEnumValuesRole &&
        m_columnSpecs[col].setter == "link_outlet_rating_type") {
        int curve = -1, type = -1;
        const int link = swmm_link_index(m_layer->engine(), objectNameAt(row).toUtf8().constData());
        if (swmm_link_get_pump_curve(m_layer->engine(), link, &curve) != SWMM_OK || curve < 0 ||
            swmm_table_get_type(m_layer->engine(), curve, &type) != SWMM_OK || type != 3)
            return QVariantList{2, 3};
    }

    // FileColumn cells (spec §4 task 4): the delegate asks for the row's
    // available column names via this role. They come from the same header
    // enumeration the timeseries dialog uses (engine detection parity), read
    // from the gage's resolved rain-file path.
    if (role == openswmmvis::kFileColumnOptionsRole) {
        if (m_columnSpecs[col].editor != EditorKind::FileColumn || !m_layer)
            return {};
        const QString path = rainFileFor(row);
        if (path.isEmpty())
            return {};
        // A headerless file yields display-only "col_N" names that the engine
        // cannot resolve by name (it spends line 1 as the header row), so offer
        // nothing rather than a pick that would fail at run time — an empty
        // column means "first data column" (review B-4 / risk R1).
        bool fabricated = false;
        const QStringList headers = openswmmvis::ui::readHeaders(path, nullptr, &fabricated);
        return fabricated ? QStringList() : headers;
    }

    // A 2D coupling cell the node's structure or exchange law does not use is locked
    // (flags()); draw it in the disabled text color so a kept value does not read as editable.
    if (role == Qt::ForegroundRole) {
        const auto &setter = m_columnSpecs[col].setter;
        nodecoupling2d::State state;
        const QString node = objectNameAt(row);
        if (m_layer && setter.startsWith(QLatin1String("node_2d_param_")) &&
            m_layer->nodeCoupling2D(node, &state) &&
            !couplingKeyApplies(m_layer->engine(), node, state, setter.mid(14)))
            return QGuiApplication::palette().brush(QPalette::Disabled, QPalette::Text);
        return {};
    }

    if (role != Qt::DisplayRole && role != Qt::EditRole && role != Qt::ToolTipRole)
        return {};

    // Column 0 is always Name — sourced directly from the layer to
    // avoid a per-paint identifyByName lookup for the most-common case.
    if (col == 0) {
        if (role == Qt::ToolTipRole)
            return {};
        return objectNameAt(row);
    }

    const auto &spec = m_columnSpecs[col];

    // Slice Round-4 polish 2026-05-12 — cell tooltip shows the unit
    // for columns that carry one.  Read-only / unitless columns return
    // an empty variant so Qt suppresses the tooltip entirely.
    if (role == Qt::ToolTipRole) {
        if (const int attr = OpenSWMMVis::heatPropertyIndex(spec.key); attr >= 0 && m_layer) {
            double value = 0;
            int source = 0;
            char origin[1024]{};
            const auto name = objectNameAt(row).toUtf8();
            if (swmm_heat_get_effective_element(
                    m_layer->engine(), attr,
                    userFlagObjectType(m_category) == "LINK" ? SWMM_HEAT_SCOPE_LINK
                                                             : SWMM_HEAT_SCOPE_NODE,
                    name.constData(), &value, &source, origin, sizeof origin) == SWMM_OK)
                return tr("Effective: %1 · source: %2. Blank clears the element override; SI units / °C.")
                    .arg(std::isnan(value) ? (source == 5 ? tr("ground-temperature series")
                                                          : tr("air temperature"))
                                           : QString::number(value, 'g', 12),
                         QString::fromUtf8(origin));
        }
        if (spec.key.startsWith(kInitQualityKeyPrefix) && !data(index, Qt::DisplayRole).isValid())
            return tr("No override: the pollutant's global initial concentration applies.");
        if (spec.key.startsWith(kUserFlagKeyPrefix) && !data(index, Qt::DisplayRole).isValid())
            return tr("This user flag has not been assigned.");
        // Inline geom cells carry a shape-specific tooltip ("Diameter",
        // "Max Depth", …) since the column header is the generic "Geom N".
        // Geoms the live shape doesn't consume are still shown and edited —
        // the tooltip is where that gets explained, so the number isn't
        // mistaken for one the solver reads.
        if (const int ord = xsectGeomOrdinalForTag(spec.setter); ord > 0) {
            const int shape = linkShapeForName(m_layer, objectNameAt(row));
            if (shape < 0)
                return QVariant();
            if (openswmmvis::xsectGeomIsPickerIndex(shape, ord))
                return tr("Set from the Cross Section editor — this slot holds "
                          "a list index, not a dimension");
            const QString meaning = openswmmvis::xsectGeomLabel(shape, ord);
            if (!meaning.isEmpty())
                return meaning;
            const QString shapeName = openswmmvis::xsectShapeName(shape);
            return tr("Stored value — not used by %1")
                .arg(shapeName.isEmpty() ? tr("this shape") : shapeName);
        }
        // Storage dimension cells do the same — the header is the generic
        // "Shape param N", so the tooltip is where "Base Length" / "Side Slope
        // (run/rise)" actually reaches the user.
        if (const int ord = storageParamOrdinalForTag(spec.setter); ord > 0) {
            const int shape = storageShapeForName(m_layer, objectNameAt(row));
            if (shape < 0 || !openswmmvis::storageGeomApplies(shape, ord))
                return tr("Not used by this storage shape");
            const QString meaning = openswmmvis::storageGeomLabel(shape, ord);
            return meaning.isEmpty() ? QVariant() : QVariant(meaning);
        }
        const QString u = unitLabel(spec.unit);
        if (!spec.tooltip.isEmpty())
            return spec.tooltip + (u.isEmpty() ? QString() : tr(" Units: %1.").arg(u));
        return u.isEmpty() ? QVariant() : QVariant(tr("Units: %1").arg(u));
    }

    if (spec.setter.startsWith("node_divider_") && spec.setter != "node_divider_type" && m_layer) {
        SWMM_DividerParams value{};
        if (swmm_node_get_divider_params(m_layer->engine(), swmm_node_index(m_layer->engine(), objectNameAt(row).toUtf8().constData()), &value) != SWMM_OK) return {};
        if (spec.setter == "node_divider_link") {
            const char *id = value.diversion_link < 0 ? nullptr : swmm_link_id(m_layer->engine(), value.diversion_link);
            return id ? QVariant(QString::fromUtf8(id)) : QVariant();
        }
        if (spec.setter == "node_divider_curve_ref") {
            DataObjectRef ref;
            ref.engine = m_layer->engine(); ref.layer = m_layer; ref.kind = DataObjectRef::DiversionCurve;
            if (value.method == 2 && value.curve >= 0)
                if (const char *id = swmm_table_id(ref.engine, value.curve)) ref.currentName = QString::fromUtf8(id);
            return role == Qt::EditRole ? QVariant::fromValue(ref) : openswmmvis::optionalAttributeName(ref.currentName);
        }
        if (spec.setter == "node_divider_cutoff") return value.method == 0 || value.method == 3 ? QVariant(value.cutoff_flow) : QVariant();
        if (value.method != 3) return {};
        return spec.setter == "node_divider_height" ? value.weir_height : value.weir_coefficient;
    }
    if (infilFieldSlot(spec.setter) >= 0 && m_layer &&
        !infilFieldApplies(m_layer->engine(), objectNameAt(row), spec.setter)) return {};

    if (spec.setter.startsWith("node_lid_") && m_layer) {
        SWMM_StorageLidState state{};
        if (swmm_storage_lid_get(
                m_layer->engine(),
                swmm_node_index(m_layer->engine(), objectNameAt(row).toUtf8().constData()),
                &state) != SWMM_OK)
            return {};
        if (spec.setter == "node_lid_control") {
            DataObjectRef ref;
            ref.engine = m_layer->engine();
            ref.layer = m_layer;
            ref.kind = DataObjectRef::LidControl;
            if (state.control >= 0)
                ref.currentName = QString::fromUtf8(swmm_lid_id(ref.engine, state.control));
            return QVariant::fromValue(ref);
        }
        if (state.control < 0)
            return {};
        if (spec.setter == "node_lid_saturation")
            return state.saturation;
        if (role == Qt::DisplayRole)
            return spec.enumValues.value(state.bottom).toList().value(0);
        return state.bottom;
    }
    if (spec.setter.startsWith(QLatin1String("node_2d_")) && m_layer) {
        nodecoupling2d::State state;
        if (!m_layer->nodeCoupling2D(objectNameAt(row), &state))
            return {};
        if (spec.setter == QLatin1String("node_2d_coupling_type"))
            return role == Qt::DisplayRole
                       ? QVariant(state.authored ? nodecoupling2d::typeToken(state.type)
                                                 : tr("Use class default"))
                       : QVariant(state.authored ? state.type : -1);
        if (spec.setter == QLatin1String("node_2d_coupleable")) {
            const bool enabled = state.type != nodecoupling2d::None;
            return role == Qt::DisplayRole ? QVariant(enabled ? "YES" : "NO") : QVariant(int(enabled));
        }
        const QString key = spec.setter.mid(14); // node_2d_param_
        const QString token = state.params.value(key);
        if (role == Qt::DisplayRole && token.isEmpty() &&
            !couplingKeyApplies(m_layer->engine(), objectNameAt(row), state, key))
            return QStringLiteral("\u2014"); // the structure does not use this key
        if (role == Qt::EditRole || spec.editor == EditorKind::Enum ||
            spec.scalarType == QMetaType::QString)
            return token;
        return token.isEmpty() ? QVariant() : QVariant(token.toDouble());
    }

    // Round-4 follow-up 2026-05-12 — Enum columns render the label
    // string (e.g. "CUTOFF") for DisplayRole, the raw int for
    // EditRole.  Showing the raw 0/1/2/3 is meaningless to the user
    // and the delegate's combo only needs the int for round-trip.
    auto labelFor = [&spec](int v) -> QString {
        for (const QVariant &pair : spec.enumValues) {
            const QVariantList lst = pair.toList();
            if (lst.size() == 2 && lst[1].toInt() == v)
                return lst[0].toString();
        }
        return QString::number(v);
    };

    // Compound columns — build a NodeCompoundEditRef live so the
    // delegate's button shows an up-to-date summary. Mirrors the
    // logic in SWMMNodePropertyAdapter::{inflowsRef,dwfRef,rdiiRef,
    // treatmentRef} so both views agree.
    if (spec.editor == EditorKind::Compound && m_layer) {
        const QString name = objectNameAt(row);
        SWMM_Engine eng = m_layer->engine();
        if (!eng || name.isEmpty())
            return {};

        if (spec.setter == "node_inlet_usage_ref") {
            UsageEditRef ref;
            ref.family = UsageEditRef::Inlet;
            ref.layer = m_layer;
            ref.engine = eng;
            ref.undoStack = m_undoStack;
            ref.targets = {{UsageTarget::Node, name}};
            int node = swmm_node_index(eng, name.toUtf8().constData()), inlet = 0;
            swmm_node_is_inlet(eng, node, &inlet);
            ref.summary = inlet ? tr("Edit inlet assignment") : tr("Inlet junctions only");
            return QVariant::fromValue(ref);
        }

        // ATTRIBUTE_EDITOR_WIRING follow-up (2026-06-04) — per-object
        // "User Flags" cell, Property Browser parity. Mirrors
        // SWMM*PropertyAdapter::userFlagsRef(); the button's dialog
        // (UserFlagValuesDialog) performs the writes.
        if (spec.setter == QStringLiteral("userflags_ref")) {
            UserFlagsEditRef ref;
            ref.objectType = userFlagObjectType(m_category);
            ref.objectName = name;
            ref.layer = m_layer;
            ref.engine = m_layer->engine();
            ref.undoStack = m_undoStack;
            ref.model = m_layer->ensureUserFlagsModel();
            ref.summary = userFlagsSummaryFor(ref.model, ref.objectType, ref.objectName);
            return QVariant::fromValue(ref);
        }

        // DA.2 parity — rain gage TIME SERIES picker (DataObjectRef cell).
        // Mirrors SWMMRainGagePropertyAdapter::seriesNameRef; the engine
        // write happens in commitValueDirect.
        if (spec.setter == QStringLiteral("gage_series_ref")) {
            const int gIdx = swmm_gage_index(eng, name.toUtf8().constData());
            if (gIdx < 0)
                return {};
            DataObjectRef dref;
            dref.engine = eng;
            dref.layer = m_layer;
            dref.kind = DataObjectRef::TimeSeries;
            char buf[256] = {};
            int source = -1;
            swmm_gage_get_data_source(eng, gIdx, &source);
            if (source == 0 && swmm_gage_get_timeseries(eng, gIdx, buf, sizeof(buf)) == SWMM_OK)
                dref.currentName = QString::fromUtf8(buf);
            return role == Qt::EditRole ? QVariant::fromValue(dref)
                                        : openswmmvis::optionalAttributeName(dref.currentName);
        }

        // §S.SC.1.c — Link-side compound (XSection / InletUsage).
        // The setter tag's "link_" prefix routes here;
        // node setters fall through to the existing branch below.
        if (spec.setter.startsWith(QStringLiteral("link_"))) {
            const int linkIdx = swmm_link_index(eng, name.toUtf8().constData());
            if (linkIdx < 0)
                return {};

            // ATTRIBUTE_EDITOR_WIRING follow-up (2026-06-04) — pump
            // curve picker cell. Mirrors
            // SWMMLinkPropertyAdapter::pumpCurveRef(); the engine
            // write happens in commitValueDirect (the picker editor
            // carries no setter callback by design).
            if (spec.setter == QLatin1String("link_xsect_transect_ref") ||
                spec.setter == QLatin1String("link_xsect_street_ref")) {
                const bool street = spec.setter == QLatin1String("link_xsect_street_ref");
                DataObjectRef ref;
                ref.engine = eng;
                ref.layer = m_layer;
                ref.kind = street ? DataObjectRef::Street : DataObjectRef::Transect;
                int shape = -1;
                double g[4];
                if (swmm_link_get_xsect(eng, linkIdx, &shape, &g[0], &g[1], &g[2], &g[3]) == SWMM_OK &&
                    shape == (street ? SWMM_XSECT_STREET : SWMM_XSECT_IRREGULAR) &&
                    std::isfinite(g[0]) && g[0] >= 0 && g[0] <= std::numeric_limits<int>::max()) {
                    const int profile = int(std::lround(g[0]));
                    const char *name = street ? swmm_street_id(eng, profile) : swmm_transect_id(eng, profile);
                    if (name) ref.currentName = QString::fromUtf8(name);
                }
                return role == Qt::EditRole ? QVariant::fromValue(ref)
                                            : openswmmvis::optionalAttributeName(ref.currentName);
            }
            if (spec.setter == QStringLiteral("link_pump_curve_ref")) {
                DataObjectRef dref;
                dref.engine = eng;
                dref.layer = m_layer;
                int linkType = -1;
                swmm_link_get_type(eng, linkIdx, &linkType);
                dref.kind = linkType == SWMM_LINK_OUTLET ? DataObjectRef::RatingCurve
                                                         : DataObjectRef::PumpCurve;
                int curveIdx = -1;
                if (swmm_link_get_pump_curve(eng, linkIdx, &curveIdx) == SWMM_OK && curveIdx >= 0) {
                    if (const char *id = swmm_table_id(eng, curveIdx))
                        dref.currentName = QString::fromUtf8(id);
                }
                if (m_category == SWMMModelLayer::CatOutlets) {
                    int type = -1;
                    if (swmm_link_get_outlet_rating_type(eng, linkIdx, &type) == SWMM_OK && type < 2)
                        dref.currentName.clear();
                }
                return role == Qt::EditRole ? QVariant::fromValue(dref)
                                            : openswmmvis::optionalAttributeName(dref.currentName);
            }

            LinkCompoundEditRef lref;
            lref.engine = eng;
            lref.linkName = name;
            lref.layer = m_layer;
            lref.undoStack = m_undoStack;
            if (spec.setter == QStringLiteral("link_xsect_ref")) {
                lref.kind = LinkCompoundEditRef::XSection;
                lref.summary = xsectSummaryFor(eng, linkIdx);
            } else if (spec.setter == QStringLiteral("link_inlet_usage_ref")) {
                // Parity pass — placeholder summary mirrors
                // SWMMLinkPropertyAdapter::inletUsageRef (BN-LINK-11).
                lref.kind = LinkCompoundEditRef::InletUsage;
                SWMM_InletUsage usage{};
                const int row = swmm_inlet_usage_find_link(eng, linkIdx);
                if (row >= 0 && swmm_inlet_usage_get(eng, row, &usage) == SWMM_OK)
                    lref.summary = tr("%1 → %2").arg(
                        QString::fromUtf8(swmm_inlet_id(eng, usage.design_idx)),
                        QString::fromUtf8(swmm_node_id(eng, usage.capture_node_idx)));
                else
                    lref.summary = tr("(none)");
            }
            return QVariant::fromValue(lref);
        }

        // Slice AG.4 — storage tabular curve picker (DataObjectRef cell).
        // Mirrors SWMMNodePropertyAdapter::storageCurveRef: resolves to the
        // assigned [STORAGE]-type curve name, empty when the node is using
        // the functional form. The engine write happens in commitValueDirect.
        if (spec.setter == QStringLiteral("node_storage_curve_ref")) {
            const int nodeIdx = swmm_node_index(eng, name.toUtf8().constData());
            if (nodeIdx < 0)
                return {};
            DataObjectRef dref;
            dref.engine = eng;
            dref.layer = m_layer;
            dref.kind = DataObjectRef::StorageCurve;
            int curveIdx = -1;
            if (swmm_node_get_storage_curve(eng, nodeIdx, &curveIdx) == SWMM_OK && curveIdx >= 0) {
                if (const char *id = swmm_table_id(eng, curveIdx))
                    dref.currentName = QString::fromUtf8(id);
            }
            return role == Qt::EditRole ? QVariant::fromValue(dref)
                                        : openswmmvis::optionalAttributeName(dref.currentName);
        }

        // [OUTFALLS] RouteTo — the discharge target subcatchment, or
        // unassigned when the outfall discharges out of the system.
        if (spec.setter == QStringLiteral("node_outfall_route_to_ref")) {
            const int nodeIdx = swmm_node_index(eng, name.toUtf8().constData());
            if (nodeIdx < 0)
                return {};
            DataObjectRef dref;
            dref.engine = eng;
            dref.layer = m_layer;
            dref.kind = DataObjectRef::Subcatchment;
            int sIdx = -1;
            if (swmm_node_get_outfall_route_to(eng, nodeIdx, &sIdx) == SWMM_OK && sIdx >= 0) {
                if (const char *id = swmm_subcatch_id(eng, sIdx))
                    dref.currentName = QString::fromUtf8(id);
            }
            return role == Qt::EditRole ? QVariant::fromValue(dref)
                                        : openswmmvis::optionalAttributeName(dref.currentName);
        }

        // Parity pass — outfall stage-data pickers (DataObjectRef
        // cells). Mirrors SWMMNodePropertyAdapter::outfallTidalCurveRef
        // / outfallTimeseriesRef: the name resolves only when the
        // outfall's current type matches what the cell means.
        if (spec.setter == QStringLiteral("node_outfall_tidal_ref") ||
            spec.setter == QStringLiteral("node_outfall_timeseries_ref")) {
            const bool tidal = (spec.setter == QStringLiteral("node_outfall_tidal_ref"));
            const int nodeIdx = swmm_node_index(eng, name.toUtf8().constData());
            if (nodeIdx < 0)
                return {};
            DataObjectRef dref;
            dref.engine = eng;
            dref.layer = m_layer;
            dref.kind = tidal ? DataObjectRef::TidalCurve : DataObjectRef::TimeSeries;
            int type = -1;
            swmm_node_get_outfall_type(eng, nodeIdx, &type);
            const int wantType = tidal ? /*TIDAL*/ 3 : /*TIMESERIES*/ 4;
            if (type == wantType) {
                int tblIdx = -1;
                const int rc = tidal ? swmm_node_get_outfall_tidal(eng, nodeIdx, &tblIdx)
                                     : swmm_node_get_outfall_timeseries(eng, nodeIdx, &tblIdx);
                if (rc == SWMM_OK && tblIdx >= 0) {
                    if (const char *id = swmm_table_id(eng, tblIdx))
                        dref.currentName = QString::fromUtf8(id);
                }
            }
            return role == Qt::EditRole ? QVariant::fromValue(dref)
                                        : openswmmvis::optionalAttributeName(dref.currentName);
        }

        // Phase 3 — subcatchment rain gage + outlet pickers (DataObjectRef
        // cells). Mirror SWMMSubcatchPropertyAdapter::rainGageRef / outletRef;
        // the engine write happens in commitValueDirect.
        if (spec.setter == QStringLiteral("subcatch_rain_gage_ref") ||
            spec.setter == QStringLiteral("subcatch_outlet_ref")) {
            const int sIdx = swmm_subcatch_index(eng, name.toUtf8().constData());
            if (sIdx < 0)
                return {};
            DataObjectRef dref;
            dref.engine = eng;
            dref.layer = m_layer;
            if (spec.setter == QStringLiteral("subcatch_rain_gage_ref")) {
                dref.kind = DataObjectRef::RainGage;
                int g = -1;
                if (swmm_subcatch_get_gage(eng, sIdx, &g) == SWMM_OK && g >= 0)
                    if (const char *id = swmm_gage_id(eng, g))
                        dref.currentName = QString::fromUtf8(id);
            } else {
                dref.kind = DataObjectRef::SubcatchOutlet;
                int sc = -1;
                if (swmm_subcatch_get_outlet_subcatch(eng, sIdx, &sc) == SWMM_OK && sc >= 0) {
                    dref.outletTarget = DataObjectRef::SubcatchmentOutlet;
                    if (const char *id = swmm_subcatch_id(eng, sc))
                        dref.currentName = QString::fromUtf8(id);
                } else {
                    dref.outletTarget = DataObjectRef::NodeOutlet;
                    int nd = -1;
                    if (swmm_subcatch_get_outlet(eng, sIdx, &nd) == SWMM_OK && nd >= 0)
                        if (const char *id = swmm_node_id(eng, nd))
                            dref.currentName = QString::fromUtf8(id);
                }
            }
            if (role == Qt::EditRole) return QVariant::fromValue(dref);
            if (dref.kind == DataObjectRef::SubcatchOutlet && !dref.currentName.isEmpty())
                return (dref.outletTarget == DataObjectRef::SubcatchmentOutlet ? tr("Subcatchment: %1") : tr("Node: %1")).arg(dref.currentName);
            return openswmmvis::optionalAttributeName(dref.currentName);
        }

        if (spec.setter == QStringLiteral("subcatch_snowpack_ref")) {
            const int sIdx = swmm_subcatch_index(eng, name.toUtf8().constData());
            if (sIdx < 0)
                return {};
            DataObjectRef ref;
            ref.engine = eng;
            ref.layer = m_layer;
            ref.kind = DataObjectRef::Snowpack;
            if (const char *id = swmm_subcatch_get_snowpack(eng, sIdx))
                ref.currentName = QString::fromUtf8(id);
            return role == Qt::EditRole ? QVariant::fromValue(ref)
                                        : openswmmvis::optionalAttributeName(ref.currentName);
        }

        // G3 — receiving-aquifer picker. Mirrors
        // SWMMSubcatchPropertyAdapter::aquiferRef; write in commitValueDirect.
        if (spec.setter == QStringLiteral("subcatch_aquifer_ref")) {
            const int sIdx = swmm_subcatch_index(eng, name.toUtf8().constData());
            if (sIdx < 0)
                return {};
            DataObjectRef dref;
            dref.engine = eng;
            dref.layer = m_layer;
            dref.kind = DataObjectRef::Aquifer;
            int aq = -1;
            if (swmm_subcatch_get_aquifer(eng, sIdx, &aq) == SWMM_OK && aq >= 0)
                if (const char *id = swmm_aquifer_id(eng, aq))
                    dref.currentName = QString::fromUtf8(id);
            return role == Qt::EditRole ? QVariant::fromValue(dref)
                                        : openswmmvis::optionalAttributeName(dref.currentName);
        }

        // Phase 3 — subcatchment compound cells (land use / groundwater / LID
        // usage). The SubcatchCompoundEditDialog performs the engine writes;
        // the cell only carries the coordinate + a live summary.
        if (spec.setter == QStringLiteral("subcatch_landuse_ref") ||
            spec.setter == QStringLiteral("subcatch_groundwater_ref") ||
            spec.setter == QStringLiteral("subcatch_lid_ref") ||
            spec.setter == QStringLiteral("subcatch_loadings_ref")) {
            const int sIdx = swmm_subcatch_index(eng, name.toUtf8().constData());
            if (sIdx < 0)
                return {};
            SubcatchCompoundEditRef sref;
            sref.engine = eng;
            sref.layer = m_layer;
            sref.subName = name;
            sref.undoStack = m_undoStack;
            if (spec.setter == QStringLiteral("subcatch_landuse_ref")) {
                sref.kind = SubcatchCompoundEditRef::LandUse;
                int assigned = 0;
                const int nLu = swmm_landuse_count(eng);
                for (int lu = 0; lu < nLu; ++lu) {
                    double frac = 0.0;
                    if (swmm_subcatch_get_coverage(eng, sIdx, lu, &frac) == SWMM_OK && frac > 0.0)
                        ++assigned;
                }
                sref.summary = assigned > 0 ? tr("%1 land use(s)").arg(assigned) : tr("(none)");
            } else if (spec.setter == QStringLiteral("subcatch_groundwater_ref")) {
                sref.kind = SubcatchCompoundEditRef::Groundwater;
                sref.summary = groundwaterSummary(eng, sIdx);
            } else if (spec.setter == QStringLiteral("subcatch_loadings_ref")) {
                // [LOADINGS] initial buildup (iteration 4).
                sref.kind = SubcatchCompoundEditRef::Loadings;
                sref.summary = subcatchloadings::summary(eng, sIdx);
            } else {
                sref.kind = SubcatchCompoundEditRef::LidUsage;
                int mine = 0;
                const int nU = swmm_lid_usage_count(eng);
                for (int u = 0; u < nU; ++u) {
                    int sc = -1;
                    if (swmm_lid_usage_get(eng, u, &sc, nullptr, nullptr, nullptr, nullptr, nullptr,
                                           nullptr, nullptr, nullptr) == SWMM_OK &&
                        sc == sIdx)
                        ++mine;
                }
                sref.summary = mine > 0 ? tr("%1 LID(s)").arg(mine) : tr("(none)");
            }
            return QVariant::fromValue(sref);
        }

        const int nodeIdx = swmm_node_index(eng, name.toUtf8().constData());
        if (nodeIdx < 0)
            return {};

        NodeCompoundEditRef ref;
        ref.engine = eng;
        ref.nodeName = name;
        ref.layer = m_layer;
        ref.undoStack = m_undoStack;

        ensureCompoundCacheBuilt();

        if (spec.setter == QStringLiteral("node_inflows_ref")) {
            ref.kind = NodeCompoundEditRef::Inflows;
            const int matched = m_inflowCountByNode.value(nodeIdx, 0);
            ref.summary = (matched > 0) ? tr("%1 entries").arg(matched) : tr("(none)");
        } else if (spec.setter == QStringLiteral("node_dwf_ref")) {
            ref.kind = NodeCompoundEditRef::Dwf;
            const int matched = m_dwfCountByNode.value(nodeIdx, 0);
            ref.summary = (matched > 0) ? tr("%1 entries").arg(matched) : tr("(none)");
        } else if (spec.setter == QStringLiteral("node_rdii_ref")) {
            ref.kind = NodeCompoundEditRef::Rdii;
            const int matched = m_rdiiCountByNode.value(nodeIdx, 0);
            ref.summary = (matched > 0) ? tr("%1 entries").arg(matched) : tr("(none)");
        } else if (spec.setter == QStringLiteral("node_treatment_ref")) {
            ref.kind = NodeCompoundEditRef::Treatment;
            const int nPollut = m_compoundPollutantCount;
            // Treatment "active" requires per-(node, pollutant) probes;
            // cache them lazily per node so the row is paid once, not
            // once per cell paint.
            int active = 0;
            auto it = m_treatmentActiveByNode.constFind(nodeIdx);
            if (it != m_treatmentActiveByNode.constEnd()) {
                active = it.value();
            } else {
                char buf[256];
                for (int p = 0; p < nPollut; ++p) {
                    buf[0] = '\0';
                    if (swmm_treatment_get(eng, nodeIdx, p, buf, sizeof(buf)) != SWMM_OK)
                        continue;
                    if (buf[0] != '\0')
                        ++active;
                }
                m_treatmentActiveByNode.insert(nodeIdx, active);
            }
            ref.summary =
                (active > 0) ? tr("%1 / %2 pollutants").arg(active).arg(nPollut) : tr("(none)");
        } else if (spec.setter == QStringLiteral("node_groundwater_sources_ref")) {
            // G5 — navigation cell: same text as
            // SWMMNodePropertyAdapter::groundwaterSourcesRef().
            ref.kind = NodeCompoundEditRef::GroundwaterSources;
            const QStringList subs =
                OpenSWMMVis::Groundwater::groundwaterSourceSubcatchments(eng, nodeIdx);
            ref.summary =
                subs.isEmpty() ? tr("(none)") : tr("from %1").arg(subs.join(QStringLiteral(", ")));
        }
        return QVariant::fromValue(ref);
    }

    // User-flag columns (Phase 3, docs/USER_FLAGS_UI_PLAN_2026-06-03.md):
    // values live in the engine's UserFlags store, not the identify map
    // or the setter dispatch table. Unset reads as blank; booleans hand
    // the delegate's combo -1 / 0 / 1 for (unset) / NO / YES.
    if (spec.key.startsWith(kUserFlagKeyPrefix) && m_layer) {
        auto *ufm = m_layer->ensureUserFlagsModel();
        if (!ufm)
            return {};
        const QString flagName = spec.key.mid(kUserFlagKeyPrefix.size());
        const QString objType = userFlagObjectType(m_category);
        const QString name = objectNameAt(row);
        bool found = false;
        const QString v = ufm->value(objType, name, flagName, &found);
        if (spec.editor == EditorKind::Enum) { // Boolean flag
            const int iv = !found ? -1 : (v == QStringLiteral("YES") ? 1 : 0);
            if (role == Qt::DisplayRole)
                return found ? QVariant(v) : QVariant();
            return iv; // EditRole — combo data
        }
        if (!found)
            return role == Qt::EditRole ? QVariant(v) : QVariant();
        if (role == Qt::DisplayRole && spec.scalarType == QMetaType::LongLong) {
            bool ok = false;
            const auto number = v.toLongLong(&ok);
            return ok ? QVariant(number) : QVariant();
        }
        if (role == Qt::DisplayRole && spec.scalarType == QMetaType::Double) {
            bool ok = false;
            const double number = v.toDouble(&ok);
            return ok ? openswmmvis::attributeValue(number) : QVariant();
        }
        return v;
    }

    if (const int attr = OpenSWMMVis::heatPropertyIndex(spec.key); attr >= 0 && m_layer) {
        const bool link = userFlagObjectType(m_category) == "LINK";
        const int scope = link ? SWMM_HEAT_SCOPE_LINK : SWMM_HEAT_SCOPE_NODE;
        const auto name = objectNameAt(row);
        const auto engine = m_layer->engine();
        const auto authored = OpenSWMMVis::authoredHeatProperty(engine, attr, scope, name);
        if (role == Qt::EditRole)
            return authored.isValid() ? QVariant(openswmmvis::displayNumber(authored.toDouble()))
                                      : QVariant(QString());
        return authored;
    }

    if (const int f = OpenSWMMVis::frozenGroundFieldIndex(spec.key); f >= 0 && m_layer) {
        OpenSWMMVis::FrozenGroundValues values{};
        const bool own = OpenSWMMVis::frozenGroundRow(m_layer->engine(), objectNameAt(row), &values);
        if (role == Qt::EditRole)
            return own ? QVariant(openswmmvis::displayNumber(values[std::size_t(f)]))
                       : QVariant(QString());
        return own ? QVariant(values[std::size_t(f)]) : QVariant();
    }

    // Initial-quality columns (initial-quality UI round): values live in
    // the engine's [INITIAL_QUALITY] row store, keyed (scope, element,
    // constituent). Unset reads as blank — the pollutant's global initial
    // concentration then applies at run start.
    if (spec.key.startsWith(kInitQualityKeyPrefix) && m_layer) {
        SWMM_Engine eng = m_layer->engine();
        const QString name = objectNameAt(row);
        if (!eng || name.isEmpty())
            return {};
        const bool link = userFlagObjectType(m_category) == QStringLiteral("LINK");
        const int elemIdx = link ? swmm_link_index(eng, name.toUtf8().constData())
                                 : swmm_node_index(eng, name.toUtf8().constData());
        if (elemIdx < 0)
            return {};
        ensureInitQualityCacheBuilt();
        const auto it = m_initQualityByElem.constFind(elemIdx);
        if (it == m_initQualityByElem.constEnd())
            return role == Qt::EditRole ? QVariant(QString()) : QVariant();
        const auto vit = it->constFind(spec.key.mid(kInitQualityKeyPrefix.size()));
        if (vit == it->constEnd())
            return role == Qt::EditRole ? QVariant(QString()) : QVariant();
        return role == Qt::EditRole ? QVariant(openswmmvis::displayNumber(*vit)) : QVariant(*vit);
    }

    // Columns with an engine tag read through that tag's getter so the
    // value reflects post-commit state (the identifyByName cache doesn't
    // track per-attribute updates).
    //
    // ReadOnly specs may carry a tag too — then it is a GETTER-ONLY tag.
    // That is how the computed (Slope) and post-run dynamics columns reach
    // the engine without also having to be mirrored into identifyByName().
    // flags() still refuses ItemIsEditable for ReadOnly, and
    // commitValueDirect() still refuses the write, so a getter-only tag
    // can never become an edit path.
    if (!spec.setter.isEmpty() && m_layer) {
        // Inline geom cells always show their stored value, whatever the
        // shape — see xsectGeomSet. The tooltip above says which ones the
        // live shape actually consumes.
        //
        // Storage dimensions the live shape doesn't use — a paraboloid
        // still carries whatever side slope a previous shape left in p3, and showing
        // that stale number as an editable value is worse than showing nothing.
        if (const int ord = storageParamOrdinalForTag(spec.setter); ord > 0) {
            const int shape = storageShapeForName(m_layer, objectNameAt(row));
            if (shape < 0 || !openswmmvis::storageGeomApplies(shape, ord))
                return {};
        }
        if ((spec.setter == QLatin1String("node_storage_coeff_a") ||
             spec.setter == QLatin1String("node_storage_exp_b") ||
             spec.setter == QLatin1String("node_storage_const_c")) &&
            storageShapeForName(m_layer, objectNameAt(row)) != openswmmvis::kStorageFunctionalId)
            return {};
        if (spec.setter == QLatin1String("node_outfall_stage")) {
            int type = -1;
            const int node = swmm_node_index(m_layer->engine(), objectNameAt(row).toUtf8().constData());
            if (swmm_node_get_outfall_type(m_layer->engine(), node, &type) != SWMM_OK || type != 2)
                return {};
        }
        // Owner 2026-12-10 (R4): the displayed step's value of the attribute the bound run's row
        // colors by; empty without a run or a value (the editing engine has no steps).
        if (spec.setter.endsWith(QLatin1String("_step_value"))) {
            if (!m_resultsSource)
                return {};
            const double v = m_resultsSource->displayedValue(m_category, objectNameAt(row));
            return qIsNaN(v) ? QVariant() : openswmmvis::attributeValue(v);
        }
        // Post-run dynamics: when an output is bound, the value comes from
        // THAT run's .out file, not the editing engine (which never runs a
        // simulation and so has no statistics at all). Tags with no output
        // counterpart — the three pump-only ones — fall through to the
        // engine path below and keep their existing behavior.
        if (spec.setter.contains(QLatin1String("_stat_"))) {
            if (m_resultsSource) {
                if (const auto fn = resultsStatFor(spec.setter)) {
                    const QString name = objectNameAt(row);
                    const int outputIndex = spec.setter.startsWith(QLatin1String("node_"))
                                                ? m_resultsSource->nodeOutputIndex(name)
                                            : spec.setter.startsWith(QLatin1String("link_"))
                                                ? m_resultsSource->linkOutputIndex(name)
                                                : m_resultsSource->subcatchOutputIndex(name);
                    if (!m_resultsSource->outputHandle() ||
                        m_resultsSource->totalTimeSteps() == 0 || outputIndex < 0)
                        return {};
                    return openswmmvis::attributeValue((m_resultsSource->*fn)(name));
                }
                return {}; // This run has no provider for the requested statistic.
            }
            int state = 0;
            if (!m_layer->engine() || swmm_engine_get_state(m_layer->engine(), &state) != SWMM_OK ||
                (state != SWMM_STATE_RUNNING && state != SWMM_STATE_ENDED))
                return {};
        }
        const auto entry = setterFor(spec.setter);
        const int entIdx = engineIndexFor(m_layer, m_category, row, entry.kind);
        if (entIdx >= 0) {
            if (entry.getFn) {
                double v = 0.0;
                if (entry.getFn(m_layer->engine(), entIdx, &v) == SWMM_OK)
                    return v;
            } else if (entry.getFnI) {
                int v = 0;
                if (entry.getFnI(m_layer->engine(), entIdx, &v) == SWMM_OK) {
                    if (spec.editor == EditorKind::Enum && role == Qt::DisplayRole)
                        return labelFor(v);
                    return v;
                }
            } else if (entry.getFnS) {
                // String path (DB.5 tag): read into a stack buffer and
                // hand back as QString. Empty string is a valid value
                // (meaning "no tag"); display as blank in the cell.
                char sbuf[256] = {0};
                if (entry.getFnS(m_layer->engine(), entIdx, sbuf, sizeof(sbuf)) == SWMM_OK)
                    return QString::fromUtf8(sbuf);
            }
        }
    }

    // ATTRIBUTE_EDITOR_WIRING parity pass (2026-06-04) — link
    // endpoints. identifyByName doesn't carry From/To node keys, so
    // resolve them live from the engine (mirrors
    // SWMMLinkPropertyAdapter::fromNode / toNode).
    if (spec.editor == EditorKind::LinkEndpoint && m_layer &&
        (spec.key == QStringLiteral("From node") || spec.key == QStringLiteral("To node"))) {
        SWMM_Engine eng = m_layer->engine();
        const QString name = objectNameAt(row);
        if (!eng || name.isEmpty())
            return {};
        const int linkIdx = swmm_link_index(eng, name.toUtf8().constData());
        if (linkIdx < 0)
            return {};
        int nodeIdx = -1;
        const int rc = (spec.key == QStringLiteral("From node"))
                           ? swmm_link_get_from_node(eng, linkIdx, &nodeIdx)
                           : swmm_link_get_to_node(eng, linkIdx, &nodeIdx);
        if (rc != SWMM_OK || nodeIdx < 0)
            return {};
        const char *n = swmm_node_id(eng, nodeIdx);
        return n ? QString::fromUtf8(n) : QString();
    }

    const QVariantMap m = rowData(row);
    QVariant fallback = m.value(spec.key);
    // For enum columns whose engine getter isn't wired (or
    // identifyByName has already pre-formatted), still map an
    // integer fallback value to its label for DisplayRole.
    if (spec.editor == EditorKind::Enum && role == Qt::DisplayRole && fallback.isValid()) {
        bool ok = false;
        const int v = fallback.toInt(&ok);
        if (ok)
            return labelFor(v);
    }
    return fallback;
}

Qt::ItemFlags SWMMAttributeTableModel::flags(const QModelIndex &index) const
{
    Qt::ItemFlags f = QAbstractTableModel::flags(index);
    if (!index.isValid())
        return f;
    const int col = index.column();
    if (col < 0 || col >= m_columnSpecs.size())
        return f;
    const auto &spec = m_columnSpecs[col];
    if (spec.editor != EditorKind::ReadOnly && !spec.setter.isEmpty()) {
        if (spec.editor == EditorKind::LinkEndpoint && m_layer) {
            const auto engine = m_layer->engine();
            const int link =
                swmm_link_index(engine, objectNameAt(index.row()).toUtf8().constData());
            int current = -1, isVirtual = 0;
            const int rc = spec.setter == QLatin1String("link_from_node")
                               ? swmm_link_get_from_node(engine, link, &current)
                               : swmm_link_get_to_node(engine, link, &current);
            if (rc != SWMM_OK ||
                (current >= 0 &&
                 (swmm_node_is_virtual(engine, current, &isVirtual) != SWMM_OK || isVirtual)))
                return f;
        }
        if (spec.setter == "node_inlet_usage_ref") {
            int inlet = 0;
            if (!m_layer || !m_layer->engine() ||
                swmm_node_is_inlet(m_layer->engine(),
                                   swmm_node_index(m_layer->engine(),
                                                   objectNameAt(index.row()).toUtf8().constData()),
                                   &inlet) != SWMM_OK ||
                !inlet)
                return f;
        }
        if (spec.setter == "node_lid_saturation" || spec.setter == "node_lid_bottom") {
            int control = -1;
            double saturation = 0;
            if (!m_layer ||
                swmm_node_get_lid(m_layer->engine(),
                                  swmm_node_index(m_layer->engine(),
                                                  objectNameAt(index.row()).toUtf8().constData()),
                                  &control, &saturation) != SWMM_OK ||
                control < 0)
                return f;
        }
        if (spec.setter.startsWith("node_2d_param_") && m_layer) {
            // Only the keys the row's structure uses are editable; an authored
            // token of another key stays visible read-only until it is blanked.
            nodecoupling2d::State state;
            const QString node = objectNameAt(index.row());
            if (!m_layer->nodeCoupling2D(node, &state) ||
                !couplingKeyApplies(m_layer->engine(), node, state, spec.setter.mid(14)))
                return f;
        }
        if (inheritedproperties::field(spec.key)) {
            int state = -1;
            if (!m_layer || swmm_engine_get_state(m_layer->engine(), &state) != SWMM_OK ||
                (state != SWMM_STATE_BUILDING && state != SWMM_STATE_OPENED)) return f;
            if (spec.key.startsWith(kInitQualityKeyPrefix)) {
                if ((spec.key == "initq:__WATER_AGE__" && !optionYes(m_layer->engine(), "WATER_AGE")) ||
                    (spec.key == "initq:__TEMPERATURE__" && !optionYes(m_layer->engine(), "HEAT_TRANSPORT"))) return f;
                ensureInitQualityCacheBuilt();
                const auto name = objectNameAt(index.row()).toUtf8();
                const int element = userFlagObjectType(m_category) == "LINK" ? swmm_link_index(m_layer->engine(), name.constData()) : swmm_node_index(m_layer->engine(), name.constData());
                if (m_initQualityFileFields.value(element).contains(spec.key.mid(6))) return f;
            }
        }
        // Lock edits while a simulation is running.
        if (m_layer && m_layer->engine()) {
            int state = 0;
            if (swmm_engine_get_state(m_layer->engine(), &state) == SWMM_OK &&
                state == SWMM_STATE_RUNNING)
                return f; // no ItemIsEditable
        }
        if (m_category == SWMMModelLayer::CatOutlets &&
            (spec.setter == "link_discharge_coeff" || spec.setter == "link_outlet_expon")) {
            int type = -1;
            if (swmm_link_get_outlet_rating_type(m_layer->engine(),
                    swmm_link_index(m_layer->engine(), objectNameAt(index.row()).toUtf8().constData()),
                    &type) != SWMM_OK || type >= 2)
                return f;
        }
        if (infilFieldSlot(spec.setter) >= 0 &&
            !infilFieldApplies(m_layer->engine(), objectNameAt(index.row()), spec.setter)) return f;
        if (spec.setter == "node_divider_cutoff" || spec.setter == "node_divider_height" || spec.setter == "node_divider_coefficient") {
            int type = -1;
            swmm_node_get_divider_type(m_layer->engine(), swmm_node_index(m_layer->engine(), objectNameAt(index.row()).toUtf8().constData()), &type);
            if (type != 3 && (spec.setter != "node_divider_cutoff" || type != 0)) return f;
        }
        if (spec.setter == "gage_file_column" || spec.setter == "gage_file_format" || spec.setter == "gage_station_id") {
            const int gage = swmm_gage_index(m_layer->engine(), objectNameAt(index.row()).toUtf8().constData());
            int source = -1, format = -1;
            swmm_gage_get_data_source(m_layer->engine(), gage, &source);
            swmm_gage_get_file_format(m_layer->engine(), gage, &format);
            if (source != 1 || (spec.setter == "gage_station_id" && format == kRainFormatUserCsv)) return f;
        }
        if (spec.setter == QLatin1String("link_xsect_shape") ||
            spec.setter == QLatin1String("link_xsect_transect_ref") ||
            spec.setter == QLatin1String("link_xsect_street_ref")) {
            const int shape = linkShapeForName(m_layer, objectNameAt(index.row()));
            if (shape == SWMM_XSECT_CUSTOM || openswmmvis::xsectShapeName(shape).isEmpty())
                return f;
        }
        // Inline cross-section geom cells stay editable for every shape —
        // the stored number is real and users need to pre-set a width
        // before switching shape. Only the picker-owned index slots
        // (IRREGULAR / STREET geom1, CUSTOM geom2) refuse an inline editor.
        if (const int ord = xsectGeomOrdinalForTag(spec.setter); ord > 0) {
            const int shape = linkShapeForName(m_layer, objectNameAt(index.row()));
            if (shape < 0 || openswmmvis::xsectGeomIsPickerIndex(shape, ord))
                return f; // no ItemIsEditable
        }
        // Storage dimension cells: editable only for the shapes that use them.
        // Also keeps the curve / functional-coefficient cells from being edited on a
        // node whose shape doesn't use them — the engine would reject or silently
        // reinterpret the write, and the panel already grays the same rows.
        if (const int ord = storageParamOrdinalForTag(spec.setter); ord > 0) {
            const int shape = storageShapeForName(m_layer, objectNameAt(index.row()));
            if (shape < 0 || !openswmmvis::storageGeomApplies(shape, ord))
                return f; // no ItemIsEditable
        }
        if ((spec.setter == QLatin1String("node_storage_coeff_a") ||
             spec.setter == QLatin1String("node_storage_exp_b") ||
             spec.setter == QLatin1String("node_storage_const_c")) &&
            storageShapeForName(m_layer, objectNameAt(index.row())) != openswmmvis::kStorageFunctionalId)
            return f;
        if (spec.setter == QLatin1String("node_outfall_stage")) {
            int type = -1;
            const int node = swmm_node_index(m_layer->engine(), objectNameAt(index.row()).toUtf8().constData());
            if (swmm_node_get_outfall_type(m_layer->engine(), node, &type) != SWMM_OK || type != 2)
                return f;
        }
        f |= Qt::ItemIsEditable;
    }
    return f;
}

namespace
{

using openswmmvis::XsectRecord;

constexpr int kShapeCurveType = 4; // swmm_table_get_type's CURVE_SHAPE

bool readXsectRecord(SWMM_Engine engine, const QString &name, XsectRecord &record)
{
    const int link = swmm_link_index(engine, name.toUtf8().constData());
    if (link < 0 || swmm_link_get_xsect(engine, link, &record.shape, &record.geom[0],
        &record.geom[1], &record.geom[2], &record.geom[3]) != SWMM_OK ||
        swmm_link_get_barrels(engine, link, &record.barrels) != SWMM_OK)
        return false;
    if (swmm_link_get_type(engine, link, &record.linkType) != SWMM_OK ||
        (record.linkType == SWMM_LINK_ORIFICE &&
         swmm_link_get_orifice_type(engine, link, &record.regulatorType) != SWMM_OK) ||
        (record.linkType == SWMM_LINK_WEIR &&
         swmm_link_get_weir_type(engine, link, &record.regulatorType) != SWMM_OK))
        return false;
    record.profileName.clear();
    if (record.shape == SWMM_XSECT_IRREGULAR || record.shape == SWMM_XSECT_STREET) {
        if (!std::isfinite(record.geom[0]) || record.geom[0] < 0 ||
            record.geom[0] > std::numeric_limits<int>::max()) return false;
        const int index = int(std::lround(record.geom[0]));
        const char *profile = record.shape == SWMM_XSECT_IRREGULAR
            ? swmm_transect_id(engine, index) : swmm_street_id(engine, index);
        if (!profile) return false;
        record.profileName = QString::fromUtf8(profile);
    }
    // A polygon keeps its curve by name, so Undo finds it after other curves come and go. A
    // boundary with no curve could not be restored: refuse it.
    if (record.shape == SWMM_XSECT_POLYGON) {
        const double curve = record.geom[2];
        const char *id = std::isfinite(curve) && curve >= 0
                             ? swmm_table_id(engine, int(std::lround(curve)))
                             : nullptr;
        if (!id)
            return false;
        record.profileName = QString::fromUtf8(id);
    }
    // CUSTOM keeps its SHAPE curve by name the same way.
    if (record.shape == SWMM_XSECT_CUSTOM) {
        const double curve = record.geom[1];
        const int index = std::isfinite(curve) && curve >= 0 ? int(std::lround(curve)) : -1;
        int type = -1;
        const char *id = index >= 0 && swmm_table_get_type(engine, index, &type) == SWMM_OK &&
                                 type == kShapeCurveType
                             ? swmm_table_id(engine, index)
                             : nullptr;
        if (!id)
            return false;
        record.profileName = QString::fromUtf8(id);
    }
    return !openswmmvis::xsectShapeName(record.shape).isEmpty();
}

int tableOfType(SWMM_Engine engine, const QString &name, int type);

bool resolveXsectProfile(SWMM_Engine engine, XsectRecord &record)
{
    if (record.shape == SWMM_XSECT_POLYGON) {
        const int curve = openswmmvis::sectiongeometry::SectionGeometryRegistry::engineCurveIndex(
            engine, record.profileName);
        if (curve < 0)
            return false;
        record.geom[2] = curve;
        return true;
    }
    if (record.shape == SWMM_XSECT_CUSTOM) {
        const int curve = tableOfType(engine, record.profileName, kShapeCurveType);
        if (curve < 0)
            return false;
        record.geom[1] = curve;
        return true;
    }
    if (record.shape != SWMM_XSECT_IRREGULAR && record.shape != SWMM_XSECT_STREET) return true;
    const auto name = record.profileName.toUtf8();
    const int index = record.shape == SWMM_XSECT_IRREGULAR
        ? swmm_transect_index(engine, name.constData()) : swmm_street_index(engine, name.constData());
    if (index < 0) return false;
    record.geom[0] = index;
    return true;
}

bool validRegulatorSection(const XsectRecord &record)
{
    if (record.linkType == SWMM_LINK_CONDUIT) return true;
    const auto *g = record.geom;
    if (!openswmmvis::regulatorXsectAllowed(record.linkType, record.shape) ||
        std::any_of(g, g + 4, [](double v) { return !std::isfinite(v) || v < 0; }) || g[0] <= 0)
        return false;
    if (record.linkType == SWMM_LINK_WEIR &&
        (record.regulatorType < 0 || record.regulatorType > 4 ||
         openswmmvis::weirXsectShape(record.regulatorType) != record.shape)) return false;
    if (record.linkType == SWMM_LINK_ORIFICE &&
        (record.regulatorType < 0 || record.regulatorType > 1)) return false;
    if (record.shape == SWMM_XSECT_CIRCULAR) return true;
    if (record.shape == SWMM_XSECT_TRAPEZOIDAL) return g[1] > 0 || g[2] + g[3] > 0;
    return g[1] > 0;
}

void seedRegulatorSection(XsectRecord &record)
{
    if (record.geom[0] <= 0) record.geom[0] = 1;
    if (record.shape == SWMM_XSECT_TRAPEZOIDAL) {
        if (record.geom[1] <= 0 && record.geom[2] + record.geom[3] <= 0)
            record.geom[2] = record.geom[3] = 1;
    } else if (record.shape != SWMM_XSECT_CIRCULAR && record.geom[1] <= 0)
        record.geom[1] = 1;
}

int tableOfType(SWMM_Engine engine, const QString &name, int type)
{
    const int index = swmm_table_index(engine, name.toUtf8().constData());
    int actual = -1;
    if (index >= 0 && swmm_table_get_type(engine, index, &actual) == SWMM_OK && actual == type)
        return index;
    // The unqualified lookup prefers time series; curves may share their names.
    for (int i = 0; i < swmm_table_count(engine); ++i) {
        const char *id = swmm_table_id(engine, i);
        if (id && name.compare(QString::fromUtf8(id), Qt::CaseInsensitive) == 0 &&
            swmm_table_get_type(engine, i, &actual) == SWMM_OK && actual == type) return i;
    }
    return -1;
}

struct OutletRecord {
    int type = -1;
    double coefficient = 0, exponent = 0;
    QString curve;
};

bool readOutletRecord(SWMM_Engine engine, const QString &name, OutletRecord &record)
{
    int curve = -1;
    const int link = swmm_link_index(engine, name.toUtf8().constData());
    if (swmm_link_get_outlet_rating_type(engine, link, &record.type) != SWMM_OK ||
        swmm_link_get_discharge_coeff(engine, link, &record.coefficient) != SWMM_OK ||
        swmm_link_get_outlet_expon(engine, link, &record.exponent) != SWMM_OK ||
        swmm_link_get_pump_curve(engine, link, &curve) != SWMM_OK) return false;
    record.curve.clear();
    if (curve >= 0) {
        const char *id = swmm_table_id(engine, curve);
        int type = -1;
        if (!id || swmm_table_get_type(engine, curve, &type) != SWMM_OK || type != 3) return false;
        record.curve = QString::fromUtf8(id);
    }
    return true;
}

bool resolveOutletRecord(SWMM_Engine engine, const OutletRecord &record)
{
    return record.type >= 0 && record.type <= 3 &&
           (record.type < 2 || !record.curve.isEmpty()) &&
           (record.curve.isEmpty() || tableOfType(engine, record.curve, 3) >= 0) &&
           std::isfinite(record.coefficient) && std::isfinite(record.exponent);
}

struct OutfallRecord {
    int type = 0;
    double stage = 0;
    QString reference;
};

bool readOutfallRecord(SWMM_Engine engine, const QString &name, OutfallRecord &record)
{
    const int node = swmm_node_index(engine, name.toUtf8().constData());
    if (node < 0 || swmm_node_get_outfall_type(engine, node, &record.type) != SWMM_OK ||
        record.type < 0 || record.type > 4) return false;
    record.stage = 0;
    record.reference.clear();
    if (record.type == 2)
        return swmm_node_get_outfall_param(engine, node, &record.stage) == SWMM_OK;
    if (record.type >= 3) {
        int index = -1;
        const int rc = record.type == 3 ? swmm_node_get_outfall_tidal(engine, node, &index)
                                        : swmm_node_get_outfall_timeseries(engine, node, &index);
        const char *id = rc == SWMM_OK && index >= 0 ? swmm_table_id(engine, index) : nullptr;
        if (!id) return false;
        record.reference = QString::fromUtf8(id);
        return tableOfType(engine, record.reference, record.type == 3 ? 6 : 0) >= 0;
    }
    return true; // FREE / NORMAL have no active parameter.
}

bool resolveOutfallReference(SWMM_Engine engine, const OutfallRecord &record)
{
    return record.type < 3 || tableOfType(engine, record.reference, record.type == 3 ? 6 : 0) >= 0;
}

struct StorageRecord {
    int shape = openswmmvis::kStorageFunctionalId;
    double coeff[3]{};
    double param[3]{};
    QString curve;
};

bool readStorageRecord(SWMM_Engine engine, const QString &name, StorageRecord &record)
{
    const int node = swmm_node_index(engine, name.toUtf8().constData());
    if (node < 0 || swmm_node_get_storage_shape(engine, node, &record.shape) != SWMM_OK ||
        record.shape < 0 || record.shape > 5 ||
        swmm_node_get_storage_functional(engine, node, &record.coeff[0], &record.coeff[1], &record.coeff[2]) != SWMM_OK ||
        swmm_node_get_storage_geometry(engine, node, &record.param[0], &record.param[1], &record.param[2]) != SWMM_OK)
        return false;
    record.curve.clear();
    if (record.shape == openswmmvis::kStorageTabularId) {
        int index = -1;
        if (swmm_node_get_storage_curve(engine, node, &index) != SWMM_OK || index < 0) return false;
        const char *id = swmm_table_id(engine, index);
        if (!id) return false;
        record.curve = QString::fromUtf8(id);
        if (tableOfType(engine, record.curve, 1) < 0) return false;
    }
    return true;
}

bool resolveStorageCurve(SWMM_Engine engine, const StorageRecord &record)
{
    return record.shape != openswmmvis::kStorageTabularId || tableOfType(engine, record.curve, 1) >= 0;
}

struct DividerRecord {
    SWMM_DividerParams value{};
    QString link, curve;
};
struct InfilRecord { int method = 0; double p[4]{}; };
struct GageRecord {
    int source = 0, format = 0;
    QString series, path, column, station;
};
using RunoffRecord = std::variant<DividerRecord, InfilRecord, GageRecord>;

bool readDividerRecord(SWMM_Engine engine, const QString &name, DividerRecord &record)
{
    if (swmm_node_get_divider_params(engine, swmm_node_index(engine, name.toUtf8().constData()), &record.value) != SWMM_OK) return false;
    record.link.clear(); record.curve.clear();
    if (record.value.diversion_link >= 0) {
        const char *id = swmm_link_id(engine, record.value.diversion_link);
        if (!id) return false;
        record.link = QString::fromUtf8(id);
    }
    if (record.value.curve >= 0) {
        const char *id = swmm_table_id(engine, record.value.curve);
        if (!id) return false;
        record.curve = QString::fromUtf8(id);
    }
    return true;
}

bool readInfilRecord(SWMM_Engine engine, const QString &name, InfilRecord &record)
{
    const int sub = swmm_subcatch_index(engine, name.toUtf8().constData());
    return sub >= 0 && swmm_subcatch_get_infil_model(engine, sub, &record.method) == SWMM_OK &&
        record.method >= 0 && record.method <= 4 &&
        swmm_subcatch_get_infil_horton(engine, sub, &record.p[0], &record.p[1], &record.p[2], &record.p[3]) == SWMM_OK;
}

bool readGageRecord(SWMM_Engine engine, const QString &name, GageRecord &record)
{
    const int gage = swmm_gage_index(engine, name.toUtf8().constData());
    char series[4096]{}, path[4096]{}, column[4096]{}, station[4096]{};
    if (gage < 0 || swmm_gage_get_data_source(engine, gage, &record.source) != SWMM_OK ||
        swmm_gage_get_file_format(engine, gage, &record.format) != SWMM_OK ||
        swmm_gage_get_timeseries(engine, gage, series, sizeof(series)) != SWMM_OK ||
        swmm_gage_get_file_column(engine, gage, column, sizeof(column)) != SWMM_OK ||
        swmm_gage_get_station_id(engine, gage, station, sizeof(station)) != SWMM_OK) return false;
    const int pathStatus = gageFilePathGet(engine, gage, path, sizeof(path));
    if (record.source == 1 && pathStatus != SWMM_OK) return false;
    record.series = QString::fromUtf8(series); record.path = QString::fromUtf8(path);
    record.column = QString::fromUtf8(column); record.station = QString::fromUtf8(station);
    return true;
}

bool runoffReferenceValid(SWMM_Engine engine, const DataObjectRef &ref, const QString &owner)
{
    if (ref.currentName.isEmpty()) return true; // Saved unassigned values may be restored by Undo.
    const auto name = ref.currentName.toUtf8();
    if (ref.kind == DataObjectRef::RainGage) return swmm_gage_index(engine, name.constData()) >= 0;
    if (ref.kind == DataObjectRef::Snowpack) return swmm_snowpack_index(engine, name.constData()) >= 0;
    if (ref.kind == DataObjectRef::Aquifer) return swmm_aquifer_index(engine, name.constData()) >= 0;
    if (ref.kind != DataObjectRef::SubcatchOutlet) return true;
    if (swmm_node_index(engine, name.constData()) >= 0 && swmm_subcatch_index(engine, name.constData()) >= 0) return false;
    if (ref.outletTarget != DataObjectRef::SubcatchmentOutlet && swmm_node_index(engine, name.constData()) >= 0) return true;
    if (ref.outletTarget == DataObjectRef::NodeOutlet) return false;
    const int source = swmm_subcatch_index(engine, owner.toUtf8().constData());
    int target = swmm_subcatch_index(engine, name.constData());
    if (target < 0) return false;
    for (int visited = 0; target >= 0; ++visited) {
        if (target == source || visited >= swmm_subcatch_count(engine) ||
            swmm_subcatch_get_outlet_subcatch(engine, target, &target) != SWMM_OK) return false;
    }
    return true;
}

bool resolveRunoffRecord(SWMM_Engine engine, const RunoffRecord &record)
{
    return std::visit([engine](const auto &value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, DividerRecord>)
            return (value.link.isEmpty() || swmm_link_index(engine, value.link.toUtf8().constData()) >= 0) &&
                   (value.curve.isEmpty() || tableOfType(engine, value.curve, 2) >= 0);
        if constexpr (std::is_same_v<T, GageRecord>)
            return value.source == 0 ? value.series.isEmpty() || tableOfType(engine, value.series, 0) >= 0 : value.source == 1;
        return true;
    }, record);
}

struct ScalarEdit {
    SWMMModelLayer::Category category;
    QString name;
    QString key;
    QVariant before;
    QVariant after;
    std::optional<XsectRecord> sectionBefore = std::nullopt;
    std::optional<XsectRecord> sectionAfter = std::nullopt;
    std::optional<OutletRecord> outletBefore = std::nullopt;
    std::optional<OutletRecord> outletAfter = std::nullopt;
    std::optional<OutfallRecord> outfallBefore = std::nullopt;
    std::optional<OutfallRecord> outfallAfter = std::nullopt;
    std::optional<StorageRecord> storageBefore = std::nullopt;
    std::optional<StorageRecord> storageAfter = std::nullopt;
    std::optional<RunoffRecord> runoffBefore = std::nullopt;
    std::optional<RunoffRecord> runoffAfter = std::nullopt;
};

QVariant scalarComparable(const QVariant &value)
{
    if (value.userType() == qMetaTypeId<DataObjectRef>()) {
        const auto ref = value.value<DataObjectRef>();
        return QVariantList{int(ref.kind), ref.currentName, int(ref.outletTarget)};
    }
    return value;
}

bool scalarWriteMatches(const QVariant &actual, const QVariant &expected)
{
    if (actual.metaType().id() == QMetaType::Double && expected.metaType().id() == QMetaType::Double) {
        const double a = actual.toDouble(), b = expected.toDouble();
        if (std::isnan(a) && std::isnan(b)) return true;
        // Project-unit conversion can differ by a few floating-point bits on readback.
        return a == b || (std::isfinite(a) && std::isfinite(b) &&
            std::abs(a - b) <= 8 * std::numeric_limits<double>::epsilon() *
                               std::max({1.0, std::abs(a), std::abs(b)}));
    }
    return scalarComparable(actual) == scalarComparable(expected);
}

bool writeXsectRecord(SWMM_Engine engine, const QString &name, XsectRecord record)
{
    if (!resolveXsectProfile(engine, record)) return false;
    XsectRecord actual;
    if (!readXsectRecord(engine, name, actual)) return false;
    bool sectionChanged = actual.shape != record.shape || actual.profileName != record.profileName;
    for (int i = 0; i < 4; ++i)
        sectionChanged |= actual.geom[i] != record.geom[i];
    const int link = swmm_link_index(engine, name.toUtf8().constData());
    if (actual.linkType != record.linkType ||
        (record.linkType == SWMM_LINK_ORIFICE && actual.regulatorType != record.regulatorType &&
         swmm_link_set_orifice_type(engine, link, record.regulatorType) != SWMM_OK) ||
        (record.linkType == SWMM_LINK_WEIR && actual.regulatorType != record.regulatorType &&
         swmm_link_set_weir_type(engine, link, record.regulatorType) != SWMM_OK)) return false;
    // A barrel-only edit must not rebuild an unchanged named/custom section.
    if (link < 0 || (sectionChanged &&
        swmm_link_set_xsect(engine, link, record.shape, record.geom[0], record.geom[1],
                           record.geom[2], record.geom[3]) != SWMM_OK) ||
        (actual.barrels != record.barrels && swmm_link_set_barrels(engine, link, record.barrels) != SWMM_OK))
        return false;
    if (!readXsectRecord(engine, name, actual) || actual.shape != record.shape ||
        actual.barrels != record.barrels || actual.profileName != record.profileName ||
        actual.regulatorType != record.regulatorType)
        return false;
    for (int i = 0; i < 4; ++i)
        if (!scalarWriteMatches(actual.geom[i], record.geom[i])) return false;
    return true;
}

bool sameXsectRecord(SWMM_Engine engine, const QString &name, XsectRecord expected)
{
    XsectRecord actual;
    if (!resolveXsectProfile(engine, expected) || !readXsectRecord(engine, name, actual) ||
        actual.linkType != expected.linkType || actual.regulatorType != expected.regulatorType ||
        actual.shape != expected.shape || actual.barrels != expected.barrels ||
        actual.profileName != expected.profileName) return false;
    for (int i = 0; i < 4; ++i)
        if (!scalarWriteMatches(actual.geom[i], expected.geom[i])) return false;
    return true;
}

bool sameOutletRecord(SWMM_Engine engine, const QString &name, const OutletRecord &expected)
{
    OutletRecord actual;
    return readOutletRecord(engine, name, actual) && actual.type == expected.type &&
           actual.curve == expected.curve && scalarWriteMatches(actual.coefficient, expected.coefficient) &&
           scalarWriteMatches(actual.exponent, expected.exponent);
}

bool writeOutletRecord(SWMM_Engine engine, const QString &name, const OutletRecord &record)
{
    if (!resolveOutletRecord(engine, record)) return false;
    const int link = swmm_link_index(engine, name.toUtf8().constData());
    return swmm_link_set_pump_curve(engine, link,
               record.curve.isEmpty() ? -1 : tableOfType(engine, record.curve, 3)) == SWMM_OK &&
           swmm_link_set_discharge_coeff(engine, link, record.coefficient) == SWMM_OK &&
           swmm_link_set_outlet_expon(engine, link, record.exponent) == SWMM_OK &&
           swmm_link_set_outlet_rating_type(engine, link, record.type) == SWMM_OK &&
           sameOutletRecord(engine, name, record);
}

bool writeOutfallRecord(SWMM_Engine engine, const QString &name, const OutfallRecord &record)
{
    if (!resolveOutfallReference(engine, record)) return false;
    const int node = swmm_node_index(engine, name.toUtf8().constData());
    if (node < 0) return false;
    int rc = SWMM_ERR_BADPARAM;
    if (record.type == 2) rc = swmm_node_set_outfall_stage(engine, node, record.stage);
    else if (record.type == 3)
        rc = swmm_node_set_outfall_tidal(engine, node, tableOfType(engine, record.reference, 6));
    else if (record.type == 4)
        rc = swmm_node_set_outfall_timeseries(engine, node, tableOfType(engine, record.reference, 0));
    else rc = swmm_node_set_outfall_type(engine, node, record.type);
    OutfallRecord actual;
    return rc == SWMM_OK && readOutfallRecord(engine, name, actual) && actual.type == record.type &&
           actual.reference == record.reference && scalarWriteMatches(actual.stage, record.stage);
}

bool writeStorageRecord(SWMM_Engine engine, const QString &name, const StorageRecord &record)
{
    if (!resolveStorageCurve(engine, record)) return false;
    const int node = swmm_node_index(engine, name.toUtf8().constData());
    if (node < 0) return false;
    const bool geometric = openswmmvis::storageShapeIsGeometric(record.shape);
    if (geometric) {
        if (swmm_node_set_storage_shape(engine, node, record.shape) != SWMM_OK ||
            swmm_node_set_storage_geometry(engine, node, record.param[0], record.param[1], record.param[2]) != SWMM_OK)
            return false;
    } else {
        if (swmm_node_set_storage_functional(engine, node, record.coeff[0], record.coeff[1], record.coeff[2]) != SWMM_OK)
            return false;
        if (record.shape == openswmmvis::kStorageTabularId &&
            swmm_node_set_storage_curve(engine, node, tableOfType(engine, record.curve, 1)) != SWMM_OK)
            return false;
    }
    StorageRecord actual;
    if (!readStorageRecord(engine, name, actual) || actual.shape != record.shape || actual.curve != record.curve)
        return false;
    for (int i = 0; i < 3; ++i)
        if (!scalarWriteMatches(geometric ? actual.param[i] : actual.coeff[i],
                                geometric ? record.param[i] : record.coeff[i])) return false;
    return true;
}

bool writeRunoffRecord(SWMM_Engine engine, const QString &name, const RunoffRecord &record)
{
    if (!resolveRunoffRecord(engine, record)) return false;
    return std::visit([engine, &name](const auto &value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, DividerRecord>) {
            auto proposed = value.value;
            proposed.diversion_link = value.link.isEmpty() ? -1 : swmm_link_index(engine, value.link.toUtf8().constData());
            proposed.curve = value.curve.isEmpty() ? -1 : tableOfType(engine, value.curve, 2);
            if (swmm_node_set_divider_params(engine, swmm_node_index(engine, name.toUtf8().constData()), &proposed) != SWMM_OK) return false;
            DividerRecord actual;
            return readDividerRecord(engine, name, actual) && actual.value.method == proposed.method &&
                actual.link == value.link && actual.curve == value.curve &&
                scalarWriteMatches(actual.value.cutoff_flow, proposed.cutoff_flow) &&
                scalarWriteMatches(actual.value.weir_height, proposed.weir_height) &&
                scalarWriteMatches(actual.value.weir_coefficient, proposed.weir_coefficient);
        } else if constexpr (std::is_same_v<T, InfilRecord>) {
            const auto *p = value.p;
            const int family = infilFamily(value.method);
            if (std::any_of(p, p + 4, [](double v) { return !std::isfinite(v) || v < 0; }) ||
                (family == 0 && p[0] < p[1]) || (family == 2 && p[2] > 1) || (family == 4 && p[0] > 100)) return false;
            const int sub = swmm_subcatch_index(engine, name.toUtf8().constData());
            if (swmm_subcatch_set_infil_horton(engine, sub, p[0], p[1], p[2], p[3]) != SWMM_OK ||
                swmm_subcatch_set_infil_model(engine, sub, value.method) != SWMM_OK) return false;
            InfilRecord actual;
            if (!readInfilRecord(engine, name, actual) || actual.method != value.method) return false;
            for (int i = 0; i < 4; ++i) if (!scalarWriteMatches(actual.p[i], p[i])) return false;
            return true;
        } else {
            const int gage = swmm_gage_index(engine, name.toUtf8().constData());
            if (gage < 0 || gageFilePathSet(engine, gage, value.path.toUtf8().constData()) != SWMM_OK ||
                swmm_gage_set_file_format(engine, gage, value.format) != SWMM_OK ||
                swmm_gage_set_file_column(engine, gage, value.column.toUtf8().constData()) != SWMM_OK ||
                swmm_gage_set_station_id(engine, gage, value.station.toUtf8().constData()) != SWMM_OK) return false;
            if (value.source == 0 && swmm_gage_set_timeseries(engine, gage, value.series.toUtf8().constData()) != SWMM_OK) return false;
            if (swmm_gage_set_data_source(engine, gage, value.source) != SWMM_OK) return false;
            GageRecord actual;
            return readGageRecord(engine, name, actual) && actual.source == value.source &&
                (value.source == 0 ? actual.series == value.series : actual.path == value.path &&
                 actual.column == value.column && actual.station == value.station && actual.format == value.format);
        }
    }, record);
}

// Private category models keep replay independent of the active table and Properties scope.
class ScalarBatchCommand : public QUndoCommand
{
public:
    ScalarBatchCommand(SWMMAttributeTableModel *view, QList<ScalarEdit> edits)
        : m_layer(view->layer()), m_view(view), m_edits(std::move(edits))
    {
        for (const auto &edit : m_edits) {
            if (m_models.contains(edit.category)) continue;
            auto *model = new SWMMAttributeTableModel(&m_context);
            model->setSource(m_layer, edit.category);
            m_models.insert(edit.category, model);
            m_counts.insert(edit.category, model->rowCount());
        }
        QObject::connect(m_layer, &SWMMModelLayer::engineAboutToClose, &m_context,
                         [this] { m_valid = false; });
        QObject::connect(m_layer, &SWMMModelLayer::objectRenamed, &m_context,
                         [this](const QString &from, const QString &to, int kind) {
            for (auto &edit : m_edits)
                if ((kind & SWMMModelLayer::kindBitForCategory(edit.category)) && edit.name == from)
                    edit.name = to;
        });
        QObject::connect(m_layer, &SWMMModelLayer::geometryChanged, &m_context, [this] {
            // Observe removal synchronously, before an ID can be reused. A rename emits
            // geometryChanged before objectRenamed, but keeps the category count.
            for (auto it = m_models.cbegin(); it != m_models.cend(); ++it) {
                const int count = m_layer->categoryCount(it.key());
                if (count < m_counts.value(it.key()))
                    for (const auto &edit : m_edits)
                        if (edit.category == it.key() && it.value()->rowForName(edit.name) < 0)
                            m_valid = false;
                m_counts[it.key()] = count;
            }
        });
        setText(QObject::tr("Edit properties on selected objects"));
    }

    bool commit(bool forward)
    {
        if (!m_valid || !m_layer || !m_layer->engine()) return false;
        int state = -1;
        if (swmm_engine_get_state(m_layer->engine(), &state) != SWMM_OK ||
            (state != SWMM_STATE_BUILDING && state != SWMM_STATE_OPENED)) return false;
        QList<QModelIndex> indices;
        for (const auto &edit : m_edits) {
            auto *model = m_models.value(edit.category);
            const auto specs = model->columnSpecs();
            int column = -1;
            for (int c = 0; c < specs.size(); ++c)
                if (specs[c].key == edit.key) { column = c; break; }
            const int row = model->rowForName(edit.name);
            if (row < 0 || column < 0) return false;
            const auto index = model->index(row, column);
            if (!(index.flags() & Qt::ItemIsEditable) && !edit.outletBefore) return false;
            const auto expectedSection = forward ? edit.sectionBefore : edit.sectionAfter;
            if (expectedSection && expectedSection->linkType != SWMM_LINK_CONDUIT &&
                !sameXsectRecord(m_layer->engine(), edit.name, *expectedSection)) return false;
            const auto outlet = forward ? edit.outletAfter : edit.outletBefore;
            const auto expectedOutlet = forward ? edit.outletBefore : edit.outletAfter;
            if (outlet && (!resolveOutletRecord(m_layer->engine(), *outlet) ||
                !sameOutletRecord(m_layer->engine(), edit.name, *expectedOutlet))) return false;
            auto record = forward ? edit.sectionAfter : edit.sectionBefore;
            if (record && !resolveXsectProfile(m_layer->engine(), *record)) return false;
            const auto outfall = forward ? edit.outfallAfter : edit.outfallBefore;
            if (outfall && !resolveOutfallReference(m_layer->engine(), *outfall)) return false;
            const auto storage = forward ? edit.storageAfter : edit.storageBefore;
            if (storage && !resolveStorageCurve(m_layer->engine(), *storage)) return false;
            const auto runoff = forward ? edit.runoffAfter : edit.runoffBefore;
            if (runoff && !resolveRunoffRecord(m_layer->engine(), *runoff)) return false;
            const auto value = forward ? edit.after : edit.before;
            if (value.userType() == qMetaTypeId<DataObjectRef>() &&
                !runoffReferenceValid(m_layer->engine(), value.value<DataObjectRef>(), edit.name)) return false;
            indices.append(index);
        }
        // D4: an invert edit in ELEVATION mode shifts the attached link depths. They are
        // recorded on the first apply so an undo, or a refused batch, puts them back exactly.
        if (forward && !m_linkEnds) {
            std::vector<linkoffsetdisplay::LinkEndDepth> ends;
            for (int i = 0; i < m_edits.size(); ++i) {
                const auto specs = m_models.value(m_edits[i].category)->columnSpecs();
                if (specs.value(indices[i].column()).setter != QLatin1String("node_invert_elev"))
                    continue;
                const auto at = linkoffsetdisplay::linkEndDepthsAt(
                    m_layer->engine(),
                    swmm_node_index(m_layer->engine(), m_edits[i].name.toUtf8().constData()));
                ends.insert(ends.end(), at.begin(), at.end());
            }
            m_linkEnds = std::move(ends);
        }
        m_layer->beginBulkEdit();
        int applied = 0;
        for (; applied < m_edits.size(); ++applied) {
            const auto &edit = m_edits[applied];
            auto *model = m_models.value(edit.category);
            const auto record = forward ? edit.sectionAfter : edit.sectionBefore;
            const auto outlet = forward ? edit.outletAfter : edit.outletBefore;
            const auto outfall = forward ? edit.outfallAfter : edit.outfallBefore;
            const auto storage = forward ? edit.storageAfter : edit.storageBefore;
            const auto runoff = forward ? edit.runoffAfter : edit.runoffBefore;
            const auto value = forward ? edit.after : edit.before;
            if (record) {
                if (!writeXsectRecord(m_layer->engine(), edit.name, *record)) break;
            } else if (outlet) {
                if (!writeOutletRecord(m_layer->engine(), edit.name, *outlet)) break;
            } else if (outfall) {
                if (!writeOutfallRecord(m_layer->engine(), edit.name, *outfall)) break;
            } else if (storage) {
                if (!writeStorageRecord(m_layer->engine(), edit.name, *storage)) break;
            } else if (runoff) {
                if (!writeRunoffRecord(m_layer->engine(), edit.name, *runoff)) break;
            } else if (!model->commitValueDirect(indices[applied], value) ||
                       !scalarWriteMatches(model->data(indices[applied], Qt::EditRole), value)) {
                break;
            }
        }
        const bool success = applied == m_edits.size();
        if (!success) {
            for (int i = applied; i >= 0; --i) {
                const auto &edit = m_edits[i];
                const auto record = forward ? edit.sectionBefore : edit.sectionAfter;
                const auto outlet = forward ? edit.outletBefore : edit.outletAfter;
                const auto outfall = forward ? edit.outfallBefore : edit.outfallAfter;
                const auto storage = forward ? edit.storageBefore : edit.storageAfter;
                const auto runoff = forward ? edit.runoffBefore : edit.runoffAfter;
                if (record)
                    writeXsectRecord(m_layer->engine(), edit.name, *record);
                else if (outlet)
                    writeOutletRecord(m_layer->engine(), edit.name, *outlet);
                else if (outfall)
                    writeOutfallRecord(m_layer->engine(), edit.name, *outfall);
                else if (storage)
                    writeStorageRecord(m_layer->engine(), edit.name, *storage);
                else if (runoff)
                    writeRunoffRecord(m_layer->engine(), edit.name, *runoff);
                else
                    m_models.value(edit.category)->commitValueDirect(indices[i],
                                                                   forward ? edit.before : edit.after);
            }
        }
        if (m_linkEnds && forward != success)
            linkoffsetdisplay::restoreLinkEndDepths(m_layer->engine(), *m_linkEnds);
        m_layer->endBulkEdit();
        if (success) {
            for (const auto &edit : m_edits) {
                emit m_layer->attributeChanged(edit.name);
                if (m_view && m_view->layer() == m_layer && m_view->category() == edit.category) {
                    m_view->refreshObject(edit.name);
                    emit m_view->objectEdited(edit.name);
                }
            }
            m_layer->markEdited();
        }
        return success;
    }
    void redo() override
    {
        if (m_first) { m_first = false; return; }
        if (!commit(true)) setObsolete(true);
    }
    void undo() override { if (!commit(false)) setObsolete(true); }
private:
    QObject m_context;
    QPointer<SWMMModelLayer> m_layer;
    QMap<SWMMModelLayer::Category, SWMMAttributeTableModel *> m_models;
    QMap<SWMMModelLayer::Category, int> m_counts;
    QPointer<SWMMAttributeTableModel> m_view;
    QList<ScalarEdit> m_edits;
    std::optional<std::vector<linkoffsetdisplay::LinkEndDepth>> m_linkEnds; ///< D4 undo record
    bool m_valid = true;
    bool m_first = true;
};


class AttributeEditCommand : public QUndoCommand
{
public:
    AttributeEditCommand(SWMMAttributeTableModel *model, int row, int col, QVariant oldVal,
                         QVariant newVal, const QString &columnLabel)
        : m_model(std::make_unique<SWMMAttributeTableModel>()),
          m_name(model->objectNameAt(row)), m_key(model->columnSpecs().value(col).key),
          m_old(std::move(oldVal)), m_new(std::move(newVal))
    {
        m_model->setSource(model->layer(), model->category());
        QObject::connect(m_model.get(), &SWMMAttributeTableModel::objectEdited, model,
                         [model, layer = model->layer(), category = model->category()](const QString &name) {
            if (model->layer() != layer || model->category() != category) return;
            model->refreshObject(name);
            emit model->objectEdited(name);
        });
        QObject::connect(model->layer(), &SWMMModelLayer::engineAboutToClose, m_model.get(),
                         [this] { m_valid = false; });
        QObject::connect(model->layer(), &SWMMModelLayer::objectRenamed, m_model.get(),
                         [this](const QString &from, const QString &to, int kind) {
            if (kind & SWMMModelLayer::kindBitForCategory(m_model->category()))
                if (m_name == from) m_name = to;
        });
        QObject::connect(model->layer(), &SWMMModelLayer::geometryChanged, m_model.get(), [this] {
            if (m_model->rowForName(m_name) < 0) m_valid = false;
        }, Qt::QueuedConnection);
        setText(QObject::tr("Edit %1").arg(columnLabel));
    }
    void redo() override { apply(m_new, false); }
    void undo() override { apply(m_old, true); }

private:
    void apply(const QVariant &v, bool undoing)
    {
        if (!m_valid || !m_model->layer())
            return;
        const int row = m_model->rowForName(m_name);
        const int column = m_model->columnKeys().indexOf(m_key);
        if (row < 0 || column < 0) { setObsolete(true); return; }
        const QModelIndex idx = m_model->index(row, column);
        // D4: an invert edit in ELEVATION mode shifts the attached link depths; the first apply
        // records them so an undo puts them back exactly.
        SWMM_Engine engine = m_model->layer()->engine();
        const bool invert =
            m_model->columnSpecs().value(column).setter == QLatin1String("node_invert_elev");
        if (invert && !undoing && !m_linkEnds)
            m_linkEnds = linkoffsetdisplay::linkEndDepthsAt(
                engine, swmm_node_index(engine, m_name.toUtf8().constData()));
        if (m_model->commitValueDirect(idx, v)) {
            if (invert && undoing && m_linkEnds)
                linkoffsetdisplay::restoreLinkEndDepths(engine, *m_linkEnds);
            emit m_model->layer()->attributeChanged(m_name);
            if (m_model->columnSpecs().value(column).editor != EditorKind::LinkEndpoint)
                m_model->layer()->markEdited();
        }
    }
    std::unique_ptr<SWMMAttributeTableModel> m_model;
    QString m_name, m_key;
    bool m_valid = true;
    QVariant m_old, m_new;
    std::optional<std::vector<linkoffsetdisplay::LinkEndDepth>> m_linkEnds; ///< D4 undo record
};

// One undo command per name rename.
class AttributeRenameCommand : public QUndoCommand
{
public:
    AttributeRenameCommand(SWMMAttributeTableModel *model, int row, QString oldName,
                           QString newName)
        : m_model(std::make_unique<SWMMAttributeTableModel>()), m_view(model),
          m_old(std::move(oldName)), m_new(std::move(newName))
    {
        Q_UNUSED(row)
        m_model->setSource(model->layer(), model->category());
        QObject::connect(model->layer(), &SWMMModelLayer::engineAboutToClose, m_model.get(),
                         [this] { m_valid = false; });
        setText(QObject::tr("Rename to \"%1\"").arg(m_new));
    }
    void redo() override { apply(m_old, m_new); }
    void undo() override { apply(m_new, m_old); }

private:
    void apply(const QString &from, const QString &to)
    {
        if (!m_valid || !m_model->layer())
            return;
        if (!m_model->layer()->applyRename(from, to,
                SWMMModelLayer::kindBitForCategory(m_model->category()))) {
            setObsolete(true);
            return;
        }
        m_model->layer()->markEdited();
        // Refresh the model row so the Name cell re-reads from the engine.
        if (m_view && m_view->layer() == m_model->layer() &&
            m_view->category() == m_model->category())
            m_view->refreshObject(to);
    }
    std::unique_ptr<SWMMAttributeTableModel> m_model;
    QPointer<SWMMAttributeTableModel> m_view;
    bool m_valid = true;
    QString m_old, m_new;
};

} // anonymous

namespace openswmmvis
{
bool readLinkXsectRecord(SWMM_Engine engine, const QString &link, XsectRecord &record)
{
    return readXsectRecord(engine, link, record);
}

bool writeLinkXsectRecord(SWMM_Engine engine, const QString &link, const XsectRecord &record)
{
    return writeXsectRecord(engine, link, record);
}
} // namespace openswmmvis

bool SWMMAttributeTableModel::applyScalarEdits(
    const QStringList &names, const QMap<QString, QVariant> &edits, QUndoStack *undo, QString *error)
{
    return applyScalarEdits(QMap<SWMMModelLayer::Category, QStringList>{{m_category, names}},
                            edits, undo, error);
}

bool SWMMAttributeTableModel::applyScalarEdits(
    const QMap<SWMMModelLayer::Category, QStringList> &targets,
    const QMap<QString, QVariant> &edits, QUndoStack *undo, QString *error)
{
    QList<ScalarEdit> changes;
    const auto fail = [error](const QString &reason) {
        if (error) *error = reason;
        return false;
    };
    if (!m_layer || !m_layer->engine()) return fail(tr("The model is closed."));
    bool inherited = false, other = false;
    for (auto it = edits.cbegin(); it != edits.cend(); ++it)
        (inheritedproperties::field(it.key()) ? inherited : other) = true;
    if (inherited) {
        if (other) return fail(tr("Edit inherited properties separately from unrelated fields."));
        QVector<inheritedproperties::Edit> fields;
        for (auto group = targets.cbegin(); group != targets.cend(); ++group) {
            SWMMAttributeTableModel source;
            source.setSource(m_layer, group.key());
            for (const auto &name : group.value()) for (auto it = edits.cbegin(); it != edits.cend(); ++it) {
                const int column = source.columnKeys().indexOf(it.key());
                const auto index = source.index(source.rowForName(name), column);
                if (!index.isValid() || !(index.flags() & Qt::ItemIsEditable))
                    return fail(tr("%1 cannot be edited on %2. Check its process or source owner.").arg(it.key(), name));
                const auto spec = source.columnSpecs()[column];
                const int flagType = spec.setter != "userflag" ? -1 : spec.editor == EditorKind::Enum ? 0 :
                    spec.scalarType == QMetaType::LongLong ? 1 : spec.scalarType == QMetaType::Double ? 2 : 3;
                fields.append({overrideTarget(group.key(), name), it.key(), it.value(), flagType});
            }
        }
        return inheritedproperties::apply(m_layer, fields, undo, error);
    }
    bool structure = false, unrelated = false;
    QMap<QString, QVariant> structureFields;
    QStringList structureNodes;
    for (auto group = targets.cbegin(); group != targets.cend(); ++group) {
        SWMMAttributeTableModel source;
        source.setSource(m_layer, group.key());
        const auto specs = source.columnSpecs();
        for (auto it = edits.cbegin(); it != edits.cend(); ++it) {
            auto spec = std::find_if(specs.cbegin(), specs.cend(),
                                     [&](const auto &s) { return s.key == it.key(); });
            if (spec == specs.cend() || !nodestructure::field(spec->setter)) {
                unrelated = true;
                continue;
            }
            structure = true;
            auto value = it.value();
            for (const auto &name : group.value()) {
                const auto index =
                    source.index(source.rowForName(name), int(spec - specs.cbegin()));
                if (!index.isValid() || !(index.flags() & Qt::ItemIsEditable)) {
                    nodecoupling2d::State state;
                    if (spec->setter.startsWith(QLatin1String("node_2d_param_")) &&
                        m_layer->nodeCoupling2D(name, &state) &&
                        state.type != nodecoupling2d::None) {
                        // The structure uses the key, so the node's ORIFICE law locked it.
                        if (state.type != nodecoupling2d::Outfall &&
                            nodecoupling2d::keyApplies(state.type, spec->setter.mid(14)))
                            return fail(tr("%1 applies only under the WEIR_ORIFICE exchange law, "
                                           "and %2 uses ORIFICE; set its 2D Exchange Law first.")
                                            .arg(spec->label, name));
                        return fail(
                            tr("%1 does not apply to the %2 structure of %3; choose the "
                               "structure first.")
                                .arg(spec->label, nodecoupling2d::typeToken(state.type), name));
                    }
                    return fail(tr("%1 cannot be edited on %2.").arg(spec->label, name));
                }
            }
            if (spec->setter == "node_lid_control") {
                if (value.userType() != qMetaTypeId<DataObjectRef>())
                    return fail(tr("Choose a LID control reference."));
                const auto ref = value.value<DataObjectRef>();
                if (ref.kind != DataObjectRef::LidControl || ref.layer != m_layer ||
                    ref.engine != m_layer->engine())
                    return fail(tr("The LID control belongs to another model or kind."));
                value = ref.currentName;
            }
            if (spec->setter == "node_2d_coupling_type") {
                const auto token = value.toString().trimmed();
                bool found = false;
                for (const auto &choice : spec->enumValues) {
                    const auto pair = choice.toList();
                    if (pair[1].toString() == token ||
                        pair[0].toString().compare(token, Qt::CaseInsensitive) == 0) {
                        value = pair[1];
                        found = true;
                        break;
                    }
                }
                if (!found)
                    return fail(tr("Choose a compatible coupling structure."));
            }
            if (structureFields.contains(spec->setter) && structureFields[spec->setter] != value)
                return fail(tr("The selected field has incompatible meanings."));
            structureFields[spec->setter] = value;
        }
        structureNodes.append(group.value());
    }
    if (structure) {
        if (unrelated)
            return fail(
                tr("Edit coupling or storage LID fields separately from unrelated properties."));
        return nodestructure::applyFields(m_layer, structureNodes, structureFields, undo, error);
    }
    const int prescriptions = int(edits.contains("Shape")) + int(edits.contains("Transect profile")) +
                              int(edits.contains("Street profile"));
    if (prescriptions + int(edits.contains("Weir type")) + int(edits.contains("Orifice type")) > 1) return fail(tr("Choose one cross-section shape or profile per edit."));
    if (int(edits.contains("Outfall type")) + int(edits.contains("Stage elev")) +
        int(edits.contains("Tidal curve")) + int(edits.contains("Stage series")) > 1)
        return fail(tr("Choose one boundary type, stage or reference per edit."));
    if (edits.contains("Rating type") && edits.contains("Outlet curve"))
        return fail(tr("Choose the outlet rating type or named curve separately."));
    if (edits.contains("Storage shape") && edits.contains("Storage curve"))
        return fail(tr("Choose one storage shape or curve per edit."));
    if (edits.contains("Divider type") && edits.contains("Diversion curve"))
        return fail(tr("Choose one divider method or curve per edit."));
    QSet<int> storageDimensionShapes, sectionDimensionShapes;
    bool regulatorDimensions = false;
    for (auto group = targets.cbegin(); group != targets.cend(); ++group) {
        SWMMAttributeTableModel model;
        model.setSource(m_layer, group.key());
        const auto specs = model.columnSpecs();
        for (const auto &name : group.value()) {
            int sectionChange = -1;
            int nodeRecordChange = -1;
            int runoffChange = -1;
            const int row = model.rowForName(name);
            if (row < 0) return fail(tr("%1 no longer exists.").arg(name));
            for (auto it = edits.cbegin(); it != edits.cend(); ++it) {
                int column = -1;
                for (int c = 0; c < specs.size(); ++c)
                    if (specs[c].key == it.key()) { column = c; break; }
                if (column < 0) return fail(tr("Unknown field %1.").arg(it.key()));
                const auto &spec = specs[column];
                const auto index = model.index(row, column);
                if (!(model.flags(index) & Qt::ItemIsEditable))
                    return fail(tr("%1 cannot be edited on %2.").arg(spec.label, name));
                if (spec.editor == EditorKind::Numeric || spec.editor == EditorKind::Integer) {
                    bool ok = false;
                    const double number = it.value().toDouble(&ok);
                    if (!ok || !std::isfinite(number) || number < spec.minValue ||
                        number > spec.maxValue ||
                        (spec.editor == EditorKind::Integer && number != std::trunc(number)))
                        return fail(tr("%1 is invalid for %2.").arg(spec.label, name));
                } else if (spec.editor == EditorKind::Enum) {
                    bool known = false;
                    for (const auto &choice : spec.enumValues)
                        if (choice.toList().value(1) == it.value()) known = true;
                    if (!known) return fail(tr("%1 is invalid for %2.").arg(spec.label, name));
                } else if (spec.editor == EditorKind::Interval) {
                    const auto parts = it.value().toString().split(':');
                    bool hoursOk = false, minutesOk = false;
                    const int hours = parts.value(0).toInt(&hoursOk);
                    const int minutes = parts.value(1).toInt(&minutesOk);
                    if (parts.size() != 2 || !hoursOk || !minutesOk || hours < 0 ||
                        minutes < 0 || minutes >= 60 || (hours == 0 && minutes == 0))
                        return fail(tr("%1 needs a positive H:MM interval.").arg(spec.label));
                } else if (spec.editor == EditorKind::LinkEndpoint) {
                    const int link = swmm_link_index(m_layer->engine(), name.toUtf8().constData());
                    const int node = swmm_node_index(m_layer->engine(), it.value().toString().toUtf8().constData());
                    if (!linkendpoint::allowed(m_layer->engine(), link,
                                               spec.setter == QLatin1String("link_from_node"), node))
                        return fail(tr("%1 is not a valid endpoint for %2.").arg(it.value().toString(), name));
                } else if (spec.setter == QLatin1String("link_xsect_transect_ref") ||
                           spec.setter == QLatin1String("link_xsect_street_ref")) {
                    if (it.value().userType() != qMetaTypeId<DataObjectRef>())
                        return fail(tr("Choose a named cross-section profile."));
                    const auto ref = it.value().value<DataObjectRef>();
                    const bool street = spec.setter == QLatin1String("link_xsect_street_ref");
                    if (ref.kind != (street ? DataObjectRef::Street : DataObjectRef::Transect) ||
                        ref.engine != m_layer->engine() || ref.layer != m_layer)
                        return fail(tr("The profile belongs to a different model or kind."));
                    if (ref.currentName.isEmpty())
                        return fail(tr("Choose a numeric shape to remove the named profile."));
                    const auto name = ref.currentName.toUtf8();
                    const int profile = street ? swmm_street_index(m_layer->engine(), name.constData())
                                               : swmm_transect_index(m_layer->engine(), name.constData());
                    if (profile < 0) return fail(tr("Profile %1 no longer exists.").arg(ref.currentName));
                } else if (spec.editor == EditorKind::Compound &&
                           (spec.setter == "subcatch_rain_gage_ref" || spec.setter == "subcatch_outlet_ref" ||
                            spec.setter == "subcatch_snowpack_ref" || spec.setter == "subcatch_aquifer_ref")) {
                    if (it.value().userType() != qMetaTypeId<DataObjectRef>()) return fail(tr("Choose a named reference."));
                    const auto ref = it.value().value<DataObjectRef>();
                    const auto expected = model.data(index, Qt::EditRole).value<DataObjectRef>();
                    if (ref.kind == DataObjectRef::SubcatchOutlet &&
                        swmm_node_index(m_layer->engine(), ref.currentName.toUtf8().constData()) >= 0 &&
                        swmm_subcatch_index(m_layer->engine(), ref.currentName.toUtf8().constData()) >= 0)
                        return fail(tr("Outlet %1 names both a node and a subcatchment. Rename one before assigning it so saving preserves the target.").arg(ref.currentName));
                    if (ref.kind != expected.kind || ref.engine != m_layer->engine() || ref.layer != m_layer ||
                        ((ref.kind == DataObjectRef::RainGage || ref.kind == DataObjectRef::SubcatchOutlet) && ref.currentName.isEmpty()) ||
                        !runoffReferenceValid(m_layer->engine(), ref, name))
                        return fail(tr("The reference is invalid for %1, or would create an outlet cycle.").arg(name));
                } else if (spec.editor == EditorKind::Compound &&
                           (spec.setter == QLatin1String("link_pump_curve_ref") ||
                            spec.setter == QLatin1String("node_outfall_route_to_ref") ||
                            spec.setter == QLatin1String("node_outfall_tidal_ref") ||
                            spec.setter == QLatin1String("node_outfall_timeseries_ref") ||
                            spec.setter == QLatin1String("node_storage_curve_ref") ||
                            spec.setter == "node_divider_curve_ref" || spec.setter == "gage_series_ref")) {
                    if (it.value().userType() != qMetaTypeId<DataObjectRef>())
                        return fail(tr("Choose a reference for %1.").arg(spec.label));
                    const auto expected = model.data(index, Qt::EditRole).value<DataObjectRef>();
                    const auto next = it.value().value<DataObjectRef>();
                    if (next.kind != expected.kind || next.engine != m_layer->engine() || next.layer != m_layer)
                        return fail(tr("The reference belongs to a different model or kind."));
                    if (next.currentName.isEmpty() &&
                        (spec.setter == "node_divider_curve_ref" || spec.setter == "gage_series_ref"))
                        return fail(tr("Choose a named reference for %1.").arg(spec.label));
                    if (next.currentName.isEmpty() &&
                        (spec.setter == QLatin1String("node_outfall_tidal_ref") ||
                         spec.setter == QLatin1String("node_outfall_timeseries_ref")))
                        return fail(tr("Choose Free, Normal or Fixed to remove the boundary reference."));
                    if (!next.currentName.isEmpty()) {
                        const auto id = next.currentName.toUtf8();
                        if (expected.kind == DataObjectRef::Subcatchment) {
                            if (swmm_subcatch_index(m_layer->engine(), id.constData()) < 0)
                                return fail(tr("Subcatchment %1 no longer exists.").arg(next.currentName));
                        } else {
                            const int required = expected.kind == DataObjectRef::StorageCurve ? 1 :
                                expected.kind == DataObjectRef::TidalCurve ? 6 :
                                expected.kind == DataObjectRef::TimeSeries ? 0 : expected.kind == DataObjectRef::DiversionCurve ? 2 : 3;
                            const bool typed = expected.kind == DataObjectRef::StorageCurve ||
                                expected.kind == DataObjectRef::TidalCurve || expected.kind == DataObjectRef::TimeSeries ||
                                expected.kind == DataObjectRef::DiversionCurve || expected.kind == DataObjectRef::RatingCurve;
                            const int table = typed ? tableOfType(m_layer->engine(), next.currentName, required)
                                : swmm_table_index(m_layer->engine(), id.constData());
                            int type = -1;
                            if (table < 0 || swmm_table_get_type(m_layer->engine(), table, &type) != SWMM_OK ||
                                (expected.kind == DataObjectRef::PumpCurve ? type < 7 || type > 11 : type != required))
                                return fail(tr("%1 is not a compatible curve.").arg(next.currentName));
                        }
                    }
                } else if (spec.setter == "gage_file_path" || spec.setter == "gage_file_column" || spec.setter == "gage_station_id") {
                    if (spec.setter == "gage_file_path" && it.value().toString().trimmed().isEmpty())
                        return fail(tr("Choose a rain file before changing to a file source."));
                } else if (spec.editor != EditorKind::Text || spec.key != QLatin1String("Tag")) {
                    return fail(tr("%1 requires its structured editor.").arg(spec.label));
                }
                if (spec.setter == QLatin1String("link_xsect_shape") && !numericXsectShape(it.value().toInt()))
                    return fail(tr("Choose this profile through its dedicated cross-section picker."));
                if ((spec.setter == QLatin1String("node_outfall_type") && it.value().toInt() >= 3) ||
                    (spec.setter == QLatin1String("node_storage_shape") && it.value().toInt() == openswmmvis::kStorageTabularId))
                    return fail(tr("Choose the named curve or time series through its picker."));
                if (spec.setter == "node_divider_type" && it.value().toInt() == 2)
                    return fail(tr("Choose Tabular through the Diversion Curve picker."));
                if (storageParamOrdinalForTag(spec.setter))
                    storageDimensionShapes.insert(storageShapeForName(m_layer, name));
                const auto old = model.data(index, Qt::EditRole);
                auto next = it.value();
                if (next.userType() == qMetaTypeId<DataObjectRef>()) {
                    auto ref = next.value<DataObjectRef>();
                    if (ref.kind == DataObjectRef::SubcatchOutlet && ref.outletTarget == DataObjectRef::Automatic)
                        ref.outletTarget = swmm_node_index(m_layer->engine(), ref.currentName.toUtf8().constData()) >= 0
                            ? DataObjectRef::NodeOutlet : DataObjectRef::SubcatchmentOutlet;
                    next = QVariant::fromValue(ref);
                }
                if (spec.editor == EditorKind::Interval) {
                    const auto parts = next.toString().split(':');
                    next = QStringLiteral("%1:%2").arg(parts[0].toInt())
                               .arg(parts[1].toInt(), 2, 10, QLatin1Char('0'));
                }
                if (scalarComparable(old) == scalarComparable(next)) continue;
                ScalarEdit change{group.key(), name, spec.key, old, next};
                if (group.key() == SWMMModelLayer::CatDividers && spec.setter.startsWith("node_divider_")) {
                    DividerRecord before;
                    if (!readDividerRecord(m_layer->engine(), name, before)) return fail(tr("Cannot read divider %1.").arg(name));
                    auto after = runoffChange < 0 ? before : std::get<DividerRecord>(*changes[runoffChange].runoffAfter);
                    if (spec.setter == "node_divider_type") {
                        after.value.method = next.toInt();
                        if (after.value.method == 3) {
                            if (after.value.weir_height <= 0) after.value.weir_height = 1;
                            if (after.value.weir_coefficient <= 0) after.value.weir_coefficient = 1;
                        }
                    } else if (spec.setter == "node_divider_curve_ref") {
                        after.value.method = 2;
                        after.curve = next.value<DataObjectRef>().currentName;
                    } else if (spec.setter == "node_divider_cutoff") after.value.cutoff_flow = next.toDouble();
                    else if (spec.setter == "node_divider_height") after.value.weir_height = next.toDouble();
                    else if (spec.setter == "node_divider_coefficient") after.value.weir_coefficient = next.toDouble();
                    if (runoffChange >= 0) { changes[runoffChange].runoffAfter = after; continue; }
                    runoffChange = changes.size(); change.runoffBefore = before; change.runoffAfter = after;
                } else if (group.key() == SWMMModelLayer::CatSubcatchments &&
                           (spec.setter == "subcatch_infil_model" || infilFieldSlot(spec.setter) >= 0)) {
                    InfilRecord before;
                    if (!readInfilRecord(m_layer->engine(), name, before)) return fail(tr("Cannot read infiltration for %1.").arg(name));
                    auto after = runoffChange < 0 ? before : std::get<InfilRecord>(*changes[runoffChange].runoffAfter);
                    if (spec.setter == "subcatch_infil_model") {
                        after.method = next.toInt();
                        if (infilFamily(after.method) != infilFamily(before.method)) {
                            char units[32]{};
                            swmm_options_get(m_layer->engine(), "FLOW_UNITS", units, sizeof(units));
                            const bool si = QByteArray(units) == "CMS" || QByteArray(units) == "LPS" || QByteArray(units) == "MLD";
                            const double scale = si ? 25.4 : 1.0;
                            after.p[0] = 3 * scale; after.p[1] = .5 * scale;
                            after.p[2] = infilFamily(after.method) == 0 ? 4 : .3;
                            after.p[3] = infilFamily(after.method) == 0 ? 7 : 0;
                            if (after.method == 4) { after.p[0] = 75; after.p[1] = 0; after.p[2] = 7; }
                        }
                    } else after.p[infilFieldSlot(spec.setter)] = next.toDouble();
                    if (runoffChange >= 0) { changes[runoffChange].runoffAfter = after; continue; }
                    runoffChange = changes.size(); change.runoffBefore = before; change.runoffAfter = after;
                } else if (group.key() == SWMMModelLayer::CatRainGages && gageSourceField(spec.setter)) {
                    GageRecord before;
                    if (!readGageRecord(m_layer->engine(), name, before)) return fail(tr("Cannot read rain source %1.").arg(name));
                    auto after = runoffChange < 0 ? before : std::get<GageRecord>(*changes[runoffChange].runoffAfter);
                    if (spec.setter == "gage_data_source") after.source = next.toInt();
                    else if (spec.setter == "gage_series_ref") {
                        after.series = next.value<DataObjectRef>().currentName; after.source = 0;
                    } else if (spec.setter == "gage_file_path") {
                        after.path = next.toString().trimmed(); after.source = 1;
                        const QString file = QFileInfo(after.path).isAbsolute() ? after.path :
                            QFileInfo(m_layer->modelFilePath()).dir().filePath(after.path);
                        after.column = openswmmvis::ui::reconcileColumnSelector(file, after.column);
                        if (!after.column.isEmpty()) { after.format = kRainFormatUserCsv; after.station.clear(); }
                    } else if (spec.setter == "gage_file_column") {
                        after.column = next.toString().trimmed();
                        if (!after.column.isEmpty()) {
                            const QString file = model.rainFileFor(row);
                            if (openswmmvis::ui::reconcileColumnSelector(file, after.column) != after.column)
                                return fail(tr("Column %1 is unavailable for %2.").arg(after.column, name));
                            after.format = kRainFormatUserCsv; after.station.clear();
                        }
                    } else if (spec.setter == "gage_file_format") {
                        after.format = next.toInt();
                        if (after.format == kRainFormatUserCsv) after.station.clear(); else after.column.clear();
                    } else after.station = next.toString().trimmed();
                    if (!resolveRunoffRecord(m_layer->engine(), RunoffRecord(after)) ||
                        (spec.setter == "gage_data_source" && (after.source == 0 ? after.series.isEmpty() : after.path.isEmpty())))
                        return fail(tr("%1 needs a valid time series or rain file before switching source.").arg(name));
                    if (runoffChange >= 0) { changes[runoffChange].runoffAfter = after; continue; }
                    runoffChange = changes.size(); change.runoffBefore = before; change.runoffAfter = after;
                }
                if (group.key() == SWMMModelLayer::CatOutfalls &&
                    (spec.setter == QLatin1String("node_outfall_type") ||
                     spec.setter == QLatin1String("node_outfall_stage") ||
                     spec.setter == QLatin1String("node_outfall_tidal_ref") ||
                     spec.setter == QLatin1String("node_outfall_timeseries_ref"))) {
                    OutfallRecord before;
                    if (!readOutfallRecord(m_layer->engine(), name, before))
                        return fail(tr("Cannot read the boundary record for %1.").arg(name));
                    auto after = before;
                    if (spec.setter == QLatin1String("node_outfall_type")) {
                        after.type = next.toInt();
                        after.reference.clear();
                        after.stage = 0;
                        if (after.type == 2) {
                            const int node = swmm_node_index(m_layer->engine(), name.toUtf8().constData());
                            if (swmm_node_get_invert_elev(m_layer->engine(), node, &after.stage) != SWMM_OK)
                                return fail(tr("Cannot read the invert elevation for %1.").arg(name));
                        }
                    } else if (spec.setter == QLatin1String("node_outfall_stage")) {
                        after.stage = next.toDouble();
                    } else {
                        after.type = spec.setter == QLatin1String("node_outfall_tidal_ref") ? 3 : 4;
                        after.stage = 0;
                        after.reference = next.value<DataObjectRef>().currentName;
                    }
                    change.outfallBefore = before;
                    change.outfallAfter = after;
                }
                if (group.key() == SWMMModelLayer::CatStorage &&
                    (spec.setter == QLatin1String("node_storage_shape") ||
                     spec.setter == QLatin1String("node_storage_curve_ref") ||
                     spec.setter == QLatin1String("node_storage_coeff_a") ||
                     spec.setter == QLatin1String("node_storage_exp_b") ||
                     spec.setter == QLatin1String("node_storage_const_c") ||
                     storageParamOrdinalForTag(spec.setter))) {
                    StorageRecord before;
                    if (!readStorageRecord(m_layer->engine(), name, before))
                        return fail(tr("Cannot read the storage geometry for %1.").arg(name));
                    auto after = nodeRecordChange < 0 ? before : *changes[nodeRecordChange].storageAfter;
                    if (spec.setter == QLatin1String("node_storage_curve_ref")) {
                        after.curve = next.value<DataObjectRef>().currentName;
                        after.shape = after.curve.isEmpty() ? openswmmvis::kStorageFunctionalId : openswmmvis::kStorageTabularId;
                    } else if (spec.setter == QLatin1String("node_storage_shape")) {
                        after.shape = next.toInt();
                        after.curve.clear();
                        if (openswmmvis::storageShapeIsGeometric(after.shape) &&
                            (after.param[0] <= 0 || after.param[1] <= 0 || after.param[2] < 0 ||
                             (after.shape == openswmmvis::kStorageParaboloidId && after.param[2] == 0)))
                            std::fill_n(after.param, 3, 1.0);
                    } else if (const int ord = storageParamOrdinalForTag(spec.setter); ord > 0) {
                        if (!openswmmvis::storageGeomApplies(after.shape, ord))
                            return fail(tr("Choose the storage shape before editing its dimensions."));
                        after.param[ord - 1] = next.toDouble();
                    } else {
                        if (after.shape != openswmmvis::kStorageFunctionalId)
                            return fail(tr("Choose Functional before editing its coefficients."));
                        const int coefficient = spec.setter == QLatin1String("node_storage_coeff_a") ? 0 :
                            spec.setter == QLatin1String("node_storage_exp_b") ? 1 : 2;
                        after.coeff[coefficient] = next.toDouble();
                    }
                    if (nodeRecordChange >= 0) {
                        changes[nodeRecordChange].storageAfter = after;
                        continue;
                    }
                    nodeRecordChange = changes.size();
                    change.storageBefore = before;
                    change.storageAfter = after;
                }
                if (group.key() == SWMMModelLayer::CatOutlets &&
                    (spec.setter == "link_outlet_rating_type" || spec.setter == "link_discharge_coeff" ||
                     spec.setter == "link_outlet_expon" || spec.setter == "link_pump_curve_ref")) {
                    OutletRecord before;
                    if (!readOutletRecord(m_layer->engine(), name, before))
                        return fail(tr("Cannot read the outlet rating for %1.").arg(name));
                    auto after = sectionChange < 0 ? before : *changes[sectionChange].outletAfter;
                    if (spec.setter == "link_outlet_rating_type") after.type = next.toInt();
                    else if (spec.setter == "link_discharge_coeff") after.coefficient = next.toDouble();
                    else if (spec.setter == "link_outlet_expon") after.exponent = next.toDouble();
                    else {
                        after.curve = next.value<DataObjectRef>().currentName;
                        after.type = (after.type % 2) + (after.curve.isEmpty() ? 0 : 2);
                    }
                    if (!resolveOutletRecord(m_layer->engine(), after))
                        return fail(tr("Choose a named rating curve before selecting a tabular rating for %1.").arg(name));
                    if (sectionChange >= 0) { changes[sectionChange].outletAfter = after; continue; }
                    sectionChange = changes.size();
                    change.outletBefore = before;
                    change.outletAfter = after;
                }
                const int ordinal = xsectGeomOrdinalForTag(spec.setter);
                const bool profileEdit = spec.setter == QLatin1String("link_xsect_transect_ref") ||
                                         spec.setter == QLatin1String("link_xsect_street_ref");
                if ((group.key() == SWMMModelLayer::CatConduits ||
                     group.key() == SWMMModelLayer::CatOrifices || group.key() == SWMMModelLayer::CatWeirs) &&
                    (ordinal || spec.setter == QLatin1String("link_xsect_shape") ||
                     spec.setter == "link_orifice_type" || spec.setter == "link_weir_type" ||
                     spec.setter == QLatin1String("link_barrels") || profileEdit)) {
                    XsectRecord before;
                    if (!readXsectRecord(m_layer->engine(), name, before))
                        return fail(tr("Cannot read the complete cross-section for %1.").arg(name));
                    auto after = sectionChange < 0 ? before : *changes[sectionChange].sectionAfter;
                    if (spec.setter == "link_orifice_type" || spec.setter == "link_weir_type") {
                        after.regulatorType = next.toInt();
                        if (after.linkType == SWMM_LINK_WEIR) {
                            after.shape = openswmmvis::weirXsectShape(after.regulatorType);
                            seedRegulatorSection(after);
                        }
                    }
                    else if (ordinal) {
                        sectionDimensionShapes.insert(before.shape);
                        regulatorDimensions |= after.linkType != SWMM_LINK_CONDUIT;
                        after.geom[ordinal - 1] = next.toDouble();
                    }
                    else if (spec.setter == QLatin1String("link_barrels")) after.barrels = next.toInt();
                    else if (profileEdit) {
                        const auto ref = next.value<DataObjectRef>();
                        after.shape = ref.kind == DataObjectRef::Street ? SWMM_XSECT_STREET : SWMM_XSECT_IRREGULAR;
                        after.profileName = ref.currentName;
                        std::fill_n(after.geom, 4, 0.0);
                        if (!resolveXsectProfile(m_layer->engine(), after))
                            return fail(tr("The named profile no longer exists."));
                    }
                    else {
                        const int link = swmm_link_index(m_layer->engine(), name.toUtf8().constData());
                        if (!seedNumericXsectGeometry(m_layer->engine(), link, before.shape, after.geom))
                            return fail(tr("Cannot read the profile depth for %1.").arg(name));
                        after.shape = next.toInt();
                        after.profileName.clear();
                        if (after.linkType == SWMM_LINK_WEIR) {
                            after.regulatorType = after.shape == SWMM_XSECT_TRIANGULAR ? 2 :
                                after.shape == SWMM_XSECT_TRAPEZOIDAL ? 3 :
                                (before.regulatorType == 0 || before.regulatorType == 1 || before.regulatorType == 4)
                                    ? before.regulatorType : 0;
                        }
                        if (after.linkType != SWMM_LINK_CONDUIT) seedRegulatorSection(after);
                    }
                    if (sectionChange >= 0) {
                        changes[sectionChange].sectionAfter = after;
                        continue;
                    }
                    sectionChange = changes.size();
                    change.sectionBefore = before;
                    change.sectionAfter = after;
                }
                changes.append(change);
            }
        }
    }
    for (const auto &change : changes)
        if (change.sectionAfter && !validRegulatorSection(*change.sectionAfter))
            return fail(tr("The section dimensions or type are incompatible for %1.").arg(change.name));
    if (regulatorDimensions && sectionDimensionShapes.size() > 1)
        return fail(tr("Choose a common cross-section shape before editing dimensions together."));
    if (storageDimensionShapes.size() > 1)
        return fail(tr("Choose a common storage shape before editing dimensions together."));
    if (changes.isEmpty()) return true;
    auto command = std::make_unique<ScalarBatchCommand>(this, changes);
    if (!command->commit(true)) return fail(tr("An object refused the edit. Nothing was changed."));
    if (undo) undo->push(command.release());
    return true;
}

bool SWMMAttributeTableModel::commitValueDirect(const QModelIndex &index, const QVariant &value)
{
    if (!index.isValid() || !m_layer)
        return false;
    const int row = index.row();
    const int col = index.column();
    if (col < 0 || col >= m_columnSpecs.size())
        return false;

    const auto &spec = m_columnSpecs[col];
    if (spec.editor == EditorKind::ReadOnly || spec.setter.isEmpty())
        return false;

    if (spec.editor == EditorKind::LinkEndpoint) {
        const auto engine = m_layer->engine();
        const QString name = objectNameAt(row);
        const int link = swmm_link_index(engine, name.toUtf8().constData());
        const int node = swmm_node_index(engine, value.toString().trimmed().toUtf8().constData());
        if (!m_layer->applyLinkEndpoint(link, spec.setter == QLatin1String("link_from_node"), node))
            return false;
        refreshObject(name); // Offsets in elevation mode and slope also depend on endpoints.
        emit objectEdited(name);
        return true;
    }

    // Name column (col 0, EditorKind::Text, setter == "rename").
    if (col == 0 && spec.editor == EditorKind::Text) {
        const QString oldName = objectNameAt(row);
        const QString newName = value.toString().trimmed();
        if (newName.isEmpty() || newName == oldName)
            return false;
        if (!m_layer->applyRename(oldName, newName, SWMMModelLayer::kindBitForCategory(m_category)))
            return false;
        if (row >= 0 && row < m_rowCacheValid.size())
            m_rowCacheValid[row] = false;
        emit dataChanged(index, index,
                         {Qt::DisplayRole, Qt::EditRole, Qt::ToolTipRole,
                          openswmmvis::kAttributeValueRole, openswmmvis::kAttributeSortRole});
        emit objectEdited(newName);
        return true;
    }

    if (inheritedproperties::field(spec.key)) {
        QString error;
        return applyScalarEdits({objectNameAt(row)}, {{spec.key, value}}, nullptr, &error);
    }

    // ATTRIBUTE_EDITOR_WIRING (2026-06-04) — picker cells
    // (DataObjectRef). Unlike the dialog-backed compound cells, the
    // DataObjectPickerEditor carries no setter callback (MVC contract:
    // the ref is just a coordinate), so the engine write happens here,
    // dispatched on the setter tag. Mirrors the matching adapter WRITE
    // slots (setPumpCurveRef / setOutfallTidalCurveRef /
    // setOutfallTimeseriesRef).
    if (value.userType() == qMetaTypeId<DataObjectRef>()) {
        SWMM_Engine eng = m_layer->engine();
        const QString name = objectNameAt(row);
        if (!eng || name.isEmpty())
            return false;
        const auto dref = value.value<DataObjectRef>();

        int rc = -1;
        if (spec.setter == QStringLiteral("link_pump_curve_ref")) {
            // Pump curve / tabular outlet curve (shared engine slot).
            // Empty name clears the assignment (curveIdx == -1).
            const int linkIdx = swmm_link_index(eng, name.toUtf8().constData());
            if (linkIdx < 0)
                return false;
            int curveIdx = -1;
            if (!dref.currentName.isEmpty()) {
                curveIdx = swmm_table_index(eng, dref.currentName.toUtf8().constData());
                if (curveIdx < 0)
                    return false; // unknown curve — ignore
            }
            rc = swmm_link_set_pump_curve(eng, linkIdx, curveIdx);
        } else if (spec.setter == QStringLiteral("node_outfall_tidal_ref") ||
                   spec.setter == QStringLiteral("node_outfall_timeseries_ref")) {
            // Engine setters also flip the outfall type (TIDAL /
            // TIMESERIES) — deliberate invariant, same as the browser.
            // No-op on empty name, mirroring the adapter slots.
            const int nodeIdx = swmm_node_index(eng, name.toUtf8().constData());
            if (nodeIdx < 0 || dref.currentName.isEmpty())
                return false;
            const int tblIdx = swmm_table_index(eng, dref.currentName.toUtf8().constData());
            if (tblIdx < 0)
                return false;
            rc = (spec.setter == QStringLiteral("node_outfall_tidal_ref"))
                     ? swmm_node_set_outfall_tidal(eng, nodeIdx, tblIdx)
                     : swmm_node_set_outfall_timeseries(eng, nodeIdx, tblIdx);
        } else if (spec.setter == QStringLiteral("node_storage_curve_ref")) {
            // Slice AG.4 — assign a [STORAGE]-type curve (TABULAR) or, on an
            // empty name, detach it (curveIdx == -1) reverting to FUNCTIONAL.
            // Mirrors SWMMNodePropertyAdapter::setStorageCurveRef.
            const int nodeIdx = swmm_node_index(eng, name.toUtf8().constData());
            if (nodeIdx < 0)
                return false;
            int curveIdx = -1;
            if (!dref.currentName.isEmpty()) {
                curveIdx = swmm_table_index(eng, dref.currentName.toUtf8().constData());
                if (curveIdx < 0)
                    return false; // unknown curve — ignore
            }
            rc = swmm_node_set_storage_curve(eng, nodeIdx, curveIdx);
        } else if (spec.setter == QStringLiteral("gage_series_ref")) {
            // DA.2 parity — assign a [TIMESERIES] source to the gage. The
            // engine setter also flips the data source to TIMESERIES.
            // Mirrors SWMMRainGagePropertyAdapter::setSeriesNameRef; an
            // empty pick is ignored (series is required for this source).
            const int gIdx = swmm_gage_index(eng, name.toUtf8().constData());
            if (gIdx < 0 || dref.currentName.isEmpty())
                return false;
            rc = swmm_gage_set_timeseries(eng, gIdx, dref.currentName.toUtf8().constData());
        } else if (spec.setter == QStringLiteral("subcatch_rain_gage_ref")) {
            // New assignments require a gage; replay may restore an unassigned value.
            const int sIdx = swmm_subcatch_index(eng, name.toUtf8().constData());
            if (sIdx < 0)
                return false;
            const int g = dref.currentName.isEmpty() ? -1 : swmm_gage_index(eng, dref.currentName.toUtf8().constData());
            if (g < 0 && !dref.currentName.isEmpty())
                return false;
            rc = swmm_subcatch_set_gage(eng, sIdx, g);
        } else if (spec.setter == QStringLiteral("subcatch_snowpack_ref")) {
            const int sIdx = swmm_subcatch_index(eng, name.toUtf8().constData());
            if (sIdx < 0)
                return false;
            rc = swmm_subcatch_set_snowpack(eng, sIdx, dref.currentName.toUtf8().constData());
        } else if (spec.setter == QStringLiteral("subcatch_aquifer_ref")) {
            // G3 — receiving aquifer. Mirrors
            // SWMMSubcatchPropertyAdapter::setAquiferRef: an empty pick
            // clears the assignment (-1); an unknown name is ignored.
            const int sIdx = swmm_subcatch_index(eng, name.toUtf8().constData());
            if (sIdx < 0)
                return false;
            int aq = -1;
            if (!dref.currentName.isEmpty()) {
                aq = swmm_aquifer_index(eng, dref.currentName.toUtf8().constData());
                if (aq < 0)
                    return false;
            }
            rc = swmm_subcatch_set_aquifer(eng, sIdx, aq);
        } else if (spec.setter == QStringLiteral("node_outfall_route_to_ref")) {
            // [OUTFALLS] RouteTo. Unlike the pickers above, an empty pick is
            // meaningful here — it clears the routing (-1) so the outfall
            // discharges out of the system again.
            const int nodeIdx = swmm_node_index(eng, name.toUtf8().constData());
            if (nodeIdx < 0)
                return false;
            int sub = -1;
            if (!dref.currentName.isEmpty()) {
                sub = swmm_subcatch_index(eng, dref.currentName.toUtf8().constData());
                if (sub < 0)
                    return false; // unknown subcatchment — ignore
            }
            rc = swmm_node_set_outfall_route_to(eng, nodeIdx, sub);
        } else if (spec.setter == QStringLiteral("subcatch_outlet_ref")) {
            // Keep the explicit outlet namespace; legacy untyped input uses node-first lookup.
            const int sIdx = swmm_subcatch_index(eng, name.toUtf8().constData());
            if (sIdx < 0)
                return false;
            if (dref.currentName.isEmpty()) {
                if (swmm_subcatch_set_outlet_subcatch(eng, sIdx, -1) != SWMM_OK) return false;
                rc = swmm_subcatch_set_outlet(eng, sIdx, -1);
            } else {
                const QByteArray nm = dref.currentName.toUtf8();
                const int nd = swmm_node_index(eng, nm.constData());
                if (nd >= 0 && dref.outletTarget != DataObjectRef::SubcatchmentOutlet) {
                    rc = swmm_subcatch_set_outlet(eng, sIdx, nd);
                } else {
                    const int sc = swmm_subcatch_index(eng, nm.constData());
                    if (dref.outletTarget == DataObjectRef::NodeOutlet || sc < 0 || sc == sIdx)
                        return false;
                    rc = swmm_subcatch_set_outlet_subcatch(eng, sIdx, sc);
                }
            }
        } else {
            return false;
        }
        if (rc != SWMM_OK)
            return false;

        if (row >= 0 && row < m_rowCacheValid.size())
            m_rowCacheValid[row] = false;
        // Outfall picker writes flip the type enum too — repaint the
        // whole row so the Boundary Type cell tracks the change.
        const int lastCol = columnCount() - 1;
        emit dataChanged(this->index(row, 0), this->index(row, lastCol),
                         {Qt::DisplayRole, Qt::EditRole, Qt::ToolTipRole,
                          openswmmvis::kAttributeValueRole, openswmmvis::kAttributeSortRole});
        emit objectEdited(name);
        return true;
    }

    // Compound columns — the actual writes (Add RDII, set treatment
    // expression, etc.) happen inside NodeCompoundEditDialog as the
    // user commits each row. By the time the delegate fires setData
    // here, engine state is already updated. We invalidate the caches
    // the summary is computed from and notify external listeners
    // (Property Browser) to refresh.
    if (spec.editor == EditorKind::Compound) {
        const QString name = objectNameAt(row);
        if (row >= 0 && row < m_rowCacheValid.size())
            m_rowCacheValid[row] = false;
        // The summary comes from the per-node compound counts, NOT from
        // m_rowCache — dropping only the row cache (as this used to) left
        // an inflow added through this very dialog reading "(none)" until
        // a category switch rebuilt the model.
        invalidateCompoundCache();
        const int lastCol = columnCount() - 1;
        emit dataChanged(this->index(row, 0), this->index(row, lastCol),
                         {Qt::DisplayRole, Qt::EditRole, Qt::ToolTipRole,
                          openswmmvis::kAttributeValueRole, openswmmvis::kAttributeSortRole});
        emit objectEdited(name);
        return true;
    }

    // Slice DB — node X/Y coordinate edits route through applyNodeMove
    // (not the single-double SetterEntry table) so the scene-coord cache
    // and attached-link bboxes refresh atomically with the engine write.
    if (spec.setter == QStringLiteral("node_coord_x") ||
        spec.setter == QStringLiteral("node_coord_y")) {
        const QString name = objectNameAt(row);
        const int nodeIdx = swmm_node_index(m_layer->engine(), name.toUtf8().constData());
        if (nodeIdx < 0)
            return false;
        double cx = 0.0, cy = 0.0;
        if (swmm_spatial_get_node_coord(m_layer->engine(), nodeIdx, &cx, &cy) != SWMM_OK)
            return false;
        bool ok = false;
        const double nv = value.toDouble(&ok);
        if (!ok)
            return false;
        const bool isX = (spec.setter == QStringLiteral("node_coord_x"));
        const double newX = isX ? nv : cx;
        const double newY = isX ? cy : nv;
        if (!m_layer->applyNodeMove(nodeIdx, newX, newY))
            return false;
        if (row >= 0 && row < m_rowCacheValid.size())
            m_rowCacheValid[row] = false;
        // Repaint the whole row — moving the node updates X, Y, and the
        // stat block reads (Max Depth Sim. is location-independent but
        // re-issuing dataChanged keeps the view consistent).
        const int lastCol = columnCount() - 1;
        emit dataChanged(this->index(row, 0), this->index(row, lastCol),
                         {Qt::DisplayRole, Qt::EditRole, Qt::ToolTipRole,
                          openswmmvis::kAttributeValueRole, openswmmvis::kAttributeSortRole});
        emit objectEdited(name);
        return true;
    }

    // Rain-gage X/Y — the [SYMBOLS] twin of the node coordinate case above,
    // routed through applyGageMove for the same reason.
    if (spec.setter == QStringLiteral("gage_coord_x") ||
        spec.setter == QStringLiteral("gage_coord_y")) {
        const QString name = objectNameAt(row);
        const int gageIdx = swmm_gage_index(m_layer->engine(), name.toUtf8().constData());
        if (gageIdx < 0)
            return false;
        double cx = 0.0, cy = 0.0;
        if (swmm_spatial_get_gage_coord(m_layer->engine(), gageIdx, &cx, &cy) != SWMM_OK)
            return false;
        bool ok = false;
        const double nv = value.toDouble(&ok);
        if (!ok)
            return false;
        const bool isX = (spec.setter == QStringLiteral("gage_coord_x"));
        const double newX = isX ? nv : cx;
        const double newY = isX ? cy : nv;
        if (!m_layer->applyGageMove(gageIdx, newX, newY))
            return false;
        if (row >= 0 && row < m_rowCacheValid.size())
            m_rowCacheValid[row] = false;
        const int lastCol = columnCount() - 1;
        emit dataChanged(this->index(row, 0), this->index(row, lastCol),
                         {Qt::DisplayRole, Qt::EditRole, Qt::ToolTipRole,
                          openswmmvis::kAttributeValueRole, openswmmvis::kAttributeSortRole});
        emit objectEdited(name);
        return true;
    }

    // Slice AG.4 — storage shape flips between functional coefficients and a
    // tabular curve, which mutates the sibling Storage Curve cell. Commit via
    // the same dispatch table, then repaint the whole row so the curve cell
    // tracks the change (the generic tail below repaints only the edited cell).
    if (spec.setter == QStringLiteral("node_storage_shape")) {
        const QString name = objectNameAt(row);
        const int nodeIdx = swmm_node_index(m_layer->engine(), name.toUtf8().constData());
        if (nodeIdx < 0)
            return false;
        bool ok = false;
        const int iv = value.toInt(&ok);
        if (!ok)
            return false;
        if (storageShapeSetI(m_layer->engine(), nodeIdx, iv) != SWMM_OK)
            return false;
        if (row >= 0 && row < m_rowCacheValid.size())
            m_rowCacheValid[row] = false;
        const int lastCol = columnCount() - 1;
        emit dataChanged(this->index(row, 0), this->index(row, lastCol),
                         {Qt::DisplayRole, Qt::EditRole, Qt::ToolTipRole,
                          openswmmvis::kAttributeValueRole, openswmmvis::kAttributeSortRole});
        emit objectEdited(name);
        return true;
    }

    const auto entry = setterFor(spec.setter);
    if (!entry.setFn && !entry.setFnI && !entry.setFnS)
        return false;

    const int entIdx = engineIndexFor(m_layer, m_category, row, entry.kind);
    if (entIdx < 0)
        return false;
    // Still needed for the objectEdited() signal below — paid once per
    // commit, not once per cell read.
    const QString name = objectNameAt(row);

    int rc = -1;
    if (entry.setFn) {
        bool ok = false;
        double v = value.toDouble(&ok);
        if (!ok)
            return false;
        if (v < spec.minValue)
            v = spec.minValue;
        if (v > spec.maxValue)
            v = spec.maxValue;
        rc = entry.setFn(m_layer->engine(), entIdx, v);
    } else if (entry.setFnI) {
        bool ok = false;
        const int iv = value.toInt(&ok);
        if (!ok)
            return false;
        rc = entry.setFnI(m_layer->engine(), entIdx, iv);
    } else /* entry.setFnS */ {
        const QByteArray bytes = value.toString().toUtf8();
        rc = entry.setFnS(m_layer->engine(), entIdx, bytes.constData());
    }
    if (rc != SWMM_OK)
        return false;

    if (row >= 0 && row < m_rowCacheValid.size())
        m_rowCacheValid[row] = false;
    emit dataChanged(index, index,
                     {Qt::DisplayRole, Qt::EditRole, Qt::ToolTipRole,
                      openswmmvis::kAttributeValueRole, openswmmvis::kAttributeSortRole});
    emit objectEdited(name);
    return true;
}

void SWMMAttributeTableModel::refreshObject(const QString &name)
{
    if (!m_layer || name.isEmpty())
        return;
    const int row = rowForName(name);
    if (row < 0)
        return;
    if (row < m_rowCacheValid.size())
        m_rowCacheValid[row] = false;
    // This is the mirror for edits made ANYWHERE else (Property Browser,
    // compound dialogs, undo) — including ones that add or remove inflow /
    // DWF / RDII / treatment entries, which the compound cells summarize.
    // Without this the compound counts survived an external edit and the
    // cell kept showing the pre-edit summary.
    //
    // Coarse on purpose: the counts are bucketed by a single engine-wide
    // scan, so there is no per-node entry to drop (a missing key already
    // means "zero entries"). The rebuild is lazy — nothing is recomputed
    // unless a compound cell is actually painted afterwards.
    invalidateCompoundCache();
    const int lastCol = columnCount() - 1;
    if (lastCol < 0)
        return;
    emit dataChanged(index(row, 0), index(row, lastCol),
                     {Qt::DisplayRole, Qt::EditRole, Qt::ToolTipRole,
                      openswmmvis::kAttributeValueRole, openswmmvis::kAttributeSortRole});
}

int SWMMAttributeTableModel::columnForSetter(const QString &tag) const
{
    for (int c = 0; c < m_columnSpecs.size(); ++c)
        if (m_columnSpecs[c].setter == tag)
            return c;
    return -1;
}

QString SWMMAttributeTableModel::rainFileFor(int row) const
{
    if (!m_layer)
        return {};
    SWMM_Engine eng = m_layer->engine();
    const QString name = objectNameAt(row);
    if (!eng || name.isEmpty())
        return {};
    char abs[1024] = {};
    char orig[1024] = {};
    if (swmm_file_path_get(eng, SWMM_FILE_RAINGAGE_DATA, name.toUtf8().constData(), abs,
                           int(sizeof(abs)), orig, int(sizeof(orig))) != SWMM_OK)
        return {};
    return QString::fromUtf8(abs[0] != '\0' ? abs : orig);
}

bool SWMMAttributeTableModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (!index.isValid() || role != Qt::EditRole)
        return false;
    if (!m_layer)
        return false;

    const int row = index.row();
    const int col = index.column();
    if (col < 0 || col >= m_columnSpecs.size())
        return false;
    const auto &spec = m_columnSpecs[col];
    if (spec.editor == EditorKind::ReadOnly || spec.setter.isEmpty())
        return false;

    if (spec.editor == EditorKind::LinkEndpoint) {
        const auto engine = m_layer->engine();
        const int link = swmm_link_index(engine, objectNameAt(row).toUtf8().constData());
        const int node = swmm_node_index(engine, value.toString().trimmed().toUtf8().constData());
        if (!(flags(index) & Qt::ItemIsEditable) ||
            !linkendpoint::allowed(engine, link, spec.setter == QLatin1String("link_from_node"),
                                   node))
            return false; // Reject invalid paste/calculator edits before creating an undo entry.
    }

    if (nodestructure::field(spec.setter)) {
        if (!(flags(index) & Qt::ItemIsEditable))
            return false;
        QString error;
        const bool ok =
            applyScalarEdits({objectNameAt(row)}, {{spec.key, value}}, m_undoStack, &error);
        if (ok)
            refreshObject(objectNameAt(row));
        return ok;
    }

    if (inheritedproperties::field(spec.key)) {
        QString error;
        return applyScalarEdits({objectNameAt(row)}, {{spec.key, value}}, m_undoStack, &error);
    }

    // Name column rename — duplicate-name check happens inside applyRename().
    if (col == 0 && spec.editor == EditorKind::Text) {
        const QString oldName = objectNameAt(row);
        const QString newName = value.toString().trimmed();
        if (newName.isEmpty() || newName == oldName)
            return true; // no-op

        if (!m_undoStack)
            return commitValueDirect(index, value);

        // Push an undo command; commitValueDirect will be called inside it.
        m_undoStack->push(new AttributeRenameCommand(this, row, oldName, newName));
        return true;
    }

    if (gageSourceField(spec.setter) || spec.setter == "node_divider_curve_ref" ||
        spec.setter == "subcatch_rain_gage_ref" || spec.setter == "subcatch_outlet_ref" ||
        spec.setter == "subcatch_snowpack_ref" || spec.setter == "subcatch_aquifer_ref" ||
        spec.setter == QLatin1String("link_pump_curve_ref") ||
        spec.setter == QLatin1String("node_outfall_route_to_ref") ||
        spec.setter == QLatin1String("node_outfall_tidal_ref") ||
        spec.setter == QLatin1String("node_outfall_timeseries_ref") ||
        spec.setter == QLatin1String("node_storage_curve_ref") ||
        spec.setter == QLatin1String("link_xsect_transect_ref") ||
        spec.setter == QLatin1String("link_xsect_street_ref")) {
        QString error;
        return applyScalarEdits(QStringList{objectNameAt(row)}, {{spec.key, value}}, m_undoStack, &error);
    }

    if (value.userType() == qMetaTypeId<UserFlagsEditRef>() &&
        value.value<UserFlagsEditRef>().layer == m_layer && spec.setter == "userflags_ref") return true;
    if (value.userType() == qMetaTypeId<UsageEditRef>()) {
        const auto ref = value.value<UsageEditRef>();
        if (ref.layer == m_layer && ref.engine == m_layer->engine() &&
            spec.setter == "node_inlet_usage_ref")
            return true;
    }
    if (value.userType() == qMetaTypeId<LinkCompoundEditRef>()) {
        const auto ref = value.value<LinkCompoundEditRef>();
        if (ref.layer == m_layer && ref.engine == m_layer->engine() &&
            (spec.setter == "link_inlet_usage_ref" ||
             (spec.setter == "link_xsect_ref" &&
              (m_category == SWMMModelLayer::CatOrifices || m_category == SWMMModelLayer::CatWeirs))))
            return true;
    }
    if (value.userType() == qMetaTypeId<NodeCompoundEditRef>()) {
        const auto ref = value.value<NodeCompoundEditRef>();
        if (ref.layer == m_layer && ref.engine == m_layer->engine() &&
            (spec.setter == "node_inflows_ref" || spec.setter == "node_dwf_ref" ||
             spec.setter == "node_rdii_ref" || spec.setter == "node_treatment_ref"))
            return true; // Opening the checked editor is navigation; it owns mutation notifications.
    }
    if (value.userType() == qMetaTypeId<SubcatchCompoundEditRef>()) {
        const auto ref = value.value<SubcatchCompoundEditRef>();
        if (ref.layer == m_layer && ref.engine == m_layer->engine() &&
            (spec.setter == "subcatch_landuse_ref" || spec.setter == "subcatch_loadings_ref" ||
             spec.setter == "subcatch_groundwater_ref" || spec.setter == "subcatch_lid_ref"))
            return true;
    }

    // Compound columns mutate engine state inside the dialog over
    // potentially many individual rows; wrapping them in a single
    // QUndoCommand here would be misleading (undo would only revert
    // the last cell flip, not the in-dialog mutations). Commit
    // directly so the row refreshes but no command is pushed.
    if (spec.editor == EditorKind::Compound)
        return commitValueDirect(index, value);

    const QVariant oldValueEarly = data(index, Qt::EditRole);

    // Wrap each numeric/enum commit in an undo command when a stack is attached.
    if (spec.editor == EditorKind::Numeric || spec.editor == EditorKind::Integer ||
        (spec.editor == EditorKind::Text && spec.key == QLatin1String("Tag")) ||
        spec.setter == QLatin1String("node_outfall_type") ||
        spec.setter == QLatin1String("node_storage_shape") ||
        spec.setter == "node_divider_type" || spec.setter == "subcatch_infil_model" ||
        spec.setter == "link_orifice_type" || spec.setter == "link_weir_type" ||
        spec.setter == "link_outlet_rating_type" ||
        spec.setter == QLatin1String("link_xsect_shape")) {
        QString error;
        return applyScalarEdits({objectNameAt(row)}, {{spec.key, value}}, m_undoStack, &error);
    }
    if (!m_undoStack)
        return commitValueDirect(index, value);

    const QVariant oldValue = oldValueEarly;
    if (oldValue == value)
        return true; // no-op edit

    m_undoStack->push(new AttributeEditCommand(this, row, col, oldValue, value, spec.label));
    return true;
}
