/**
 * @file      nodecoupling2d.h
 * @brief     A node's 1D↔2D coupling structure ([2D_NODE_COUPLING]) as the GUI edits it.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * A node's 1D↔2D coupling structure ([2D_NODE_COUPLING]) as the GUI edits
 * it. The engine holds the model (swmm_node_*_2d_coupling_*); every editor —
 * the property browser, the coupling selector, the remap dialog — reads and
 * writes these snapshots through SWMMModelLayer, so they stay in step.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_LAYERS_NODECOUPLING2D_H
#define OPENSWMMVIS_LAYERS_NODECOUPLING2D_H

#include <openswmm/engine/openswmm_callbacks.h> // SWMM_Engine typedef

#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

namespace nodecoupling2d
{

/*! Coupling structure types, in the engine's SWMM_NodeCoupling2DType order. */
enum Type { None = 0, Manhole = 1, Grate = 2, Curb = 3, Open = 4, Outfall = 5 };

/*! One node's coupling as authored: whether it has a [2D_NODE_COUPLING]
 *  row, its type (effective — the class default when not authored) and the
 *  parameter tokens it authors (key → section token, for example "D" → "1.2"). */
struct State {
    QString node;
    bool authored = false;
    int type = Manhole;
    QMap<QString, QString> params;

    /**
     * @brief Compare authored coupling snapshots without accessing an engine.
     * @param[in] o Other snapshot; parameter token text is compared exactly, not numerically normalized.
     * @return True only when node text, authored flag, effective type and entire parameter map agree.
     */
    bool operator==(const State &o) const
    {
        return node == o.node && authored == o.authored && type == o.type && params == o.params;
    }
    /**
     * @param[in] o Snapshot compared by value.
     * @return Negation of operator==(), including exact textual parameter differences.
     */
    bool operator!=(const State &o) const { return !(*this == o); }
};

/*! Every parameter key, in [2D_NODE_COUPLING] order.
 * @return Borrowed process-lifetime canonical parameter-key list in section order, shared by read()/write(); callers must not modify it.
 */
const QStringList &paramKeys();

/*! Whether \a key is an authoring input of structure \a type: the GUI's
 *  contextual rule (MANHOLE takes D; GRATE, CURB and OPEN take PERIMETER and
 *  AREA; every exchange structure takes CHAMBER_AREA, LID_OPEN_FRACTION and the
 *  exchange keys CREST, LAW, COEFFS, CW, CSW, COI, COO and H_EPS; MANHOLE,
 *  GRATE and CURB also take BLOWOUT_DURATION (an OPEN structure has no lid);
 *  OUTFALL takes SPREAD and, unless the boundary is FREE, TAILWATER_RELAX; NONE
 *  takes nothing).
 *  The node's exchange law narrows this further: the engine reads D, PERIMETER,
 *  AREA, LID_OPEN_FRACTION, CREST, COEFFS, CW, CSW, COI, COO and H_EPS only
 *  under WEIR_ORIFICE (ORIFICE uses the map-row Cd and area and a fixed 2 cm
 *  regularization head), so under ORIFICE only LAW, CHAMBER_AREA and
 *  BLOWOUT_DURATION remain.
 *  The engine's own acceptance is wider (it stores every key on every exchange
 *  structure), so an authored token of an inapplicable key is shown read-only by
 *  the editors and never dropped.
 * @param[in] type Type ordinal from None through Outfall.
 * @param[in] key Canonical uppercase parameter key.
 * @param[in] outfallIsFree True when an OUTFALL node's boundary is FREE.
 * @param[in] weirOrifice True when the node's effective exchange law is WEIR_ORIFICE (see weirOrificeLaw()).
 * @return True when the editors offer \a key for \a type; false for unknown keys/types.
 */
bool keyApplies(int type, const QString &key, bool outfallIsFree = false, bool weirOrifice = true);

/*! Whether a node's effective exchange law is WEIR_ORIFICE: its own LAW token
 *  when authored, else the project's [2D_OPTIONS] COUPLING_LAW. A project that
 *  cannot be read counts as ORIFICE, the engine default.
 * @param[in] engine Engine handle; null reads as ORIFICE unless \a nodeLawToken says otherwise.
 * @param[in] nodeLawToken The node's authored LAW token, or empty to inherit the project law.
 * @return True for WEIR_ORIFICE.
 */
bool weirOrificeLaw(SWMM_Engine engine, const QString &nodeLawToken);

/*! The one label table shared by the property browser and the attribute table.
 * @param[in] key Canonical uppercase parameter key.
 * @param[in] lengthUnit Project length unit appended in parentheses to length keys; empty appends nothing (the attribute table adds its own unit suffix).
 * @param[in] areaUnit Project area unit appended to area keys; empty appends nothing.
 * @return Translated label ("2D Manhole Diameter (m)"), or empty for an unknown key.
 */
QString keyLabel(const QString &key, const QString &lengthUnit = {}, const QString &areaUnit = {});

/*! Label of the structure row/column itself ("2D Coupling Structure").
 * @return Translated label shared by the property browser and the attribute table.
 */
QString typeColumnLabel();

/*! Section token / display name of a type ("MANHOLE" / "Manhole").
 * @param[in] type Type ordinal from None through Outfall.
 * @return Uppercase section keyword or empty for an unknown ordinal; no engine access.
 */
QString typeToken(int type);
/**
 * @param[in] type Type ordinal from None through Outfall.
 * @return Translated GUI label, including Not coupleable for None, or empty for an unknown ordinal.
 */
QString typeLabel(int type);

/*! Read \a node's state from the engine; false when the node is unknown.
 * @param[in] engine Borrowed stable engine; null fails. Serialize access with engine edits/simulation.
 * @param[in] node Exact node name resolved by the engine.
 * @param[out] out Required destination assigned only after node/type lookup succeeds; null or lookup/type failure leaves it untouched.
 * @return True with node identity, effective type/authorship and each successfully retrieved nonempty canonical parameter token. Any parameter-query failure rejects the snapshot.
 * @note Tokens retain engine section representation/units with no GUI conversion. A fixed 128-byte buffer is used per key. No source writes or Qt signals occur.
 */
bool read(SWMM_Engine engine, const QString &node, State *out);

/*! The node's class default type (what it has without a row).
 * @param[in] engine Optional borrowed stable engine, accessed without ownership/locking.
 * @param[in] node Exact node name.
 * @return Engine class default when obtainable, otherwise Manhole, including null engine or unknown node. Does not report failures separately.
 */
int defaultType(SWMM_Engine engine, const QString &node);

/*! The types \a node may take: an outfall NONE / OUTFALL, a storage node
 *  NONE / MANHOLE / GRATE / CURB / OPEN, any other node NONE / MANHOLE /
 *  GRATE / CURB. Empty for an unknown node.
 * @param[in] engine Optional borrowed stable engine; null fails lookup.
 * @param[in] node Exact node name.
 * @return Owned allowed ordinal list based only on node class, or empty for failed name/type lookup. Does not inspect authored parameters or runtime editability.
 */
QList<int> allowedTypes(SWMM_Engine engine, const QString &node);

/*! Atomically replace the complete authored row, or remove it for the class default.
 * @param[in] engine Borrowed editable engine; null fails.
 * @param[in] s Complete node/type/provenance and canonical key/value map. Unknown, duplicate,
 * inapplicable or invalid tokens reject the whole record. No unit conversion or mesh-map update.
 * @param[out] error Optional explanation on refusal.
 * @return True after complete native acceptance; false changes nothing. No Qt notifications.
 */
bool write(SWMM_Engine engine, const State &s, QString *error = nullptr);

} // namespace nodecoupling2d

#endif // OPENSWMMVIS_LAYERS_NODECOUPLING2D_H
