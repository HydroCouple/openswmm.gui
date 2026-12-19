/**
 * @file      linkcompoundeditdialog.h
 * @brief     One dialog with a stacked-widget body, one page per compound link attribute
 *            (XSection / Inlet Usage).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Slice SC.1 — One dialog with a stacked-widget body, one page
 * per compound link attribute (XSection / Inlet Usage). The former
 * Culvert Code page moved to its own cell, `CulvertCodeEditButton`, per
 * docs/ATTRIBUTE_EDITOR_WIRING_PLAN_2026-06-04.md Phase 0.
 *
 * A conduit's cross-section page is a draft: nothing reaches the model until
 * Apply, and each Apply is one project Undo step (Revert drops the draft;
 * closing with one asks). A POLYGON conduit's curve is edited in the section
 * geometry editor beside the fields, on a draft copy of each curve touched; one
 * Apply writes the curves, the links drawn from them and the link's record.
 * Orifice and weir sections commit each field through
 * the checked, undoable regulator path; the inlet page commits as the user
 * edits. The dialog's `updatedSummary()` reflects the applied state on close
 * so the cell widget can refresh its label without re-querying the engine.
 *
 * Slice BN Phase 6.4.4 replaces the XSection page's inner body with
 * the rich multi-pane 26-shape live-preview editor (per §S.11); the
 * `LinkCompoundEditRef` plumbing + dialog host stay unchanged so this
 * is a drop-in widget swap.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef LINKCOMPOUNDEDITDIALOG_H
#define LINKCOMPOUNDEDITDIALOG_H

#include <QDialog>
#include <QHash>
#include <QVector>

#include "curve/curveprovider.h"
#include "sectiongeometry/sectiongeometryprovider.h"
#include "street/streetprovider.h"
#include "transect/transectprovider.h"
#include "ui/properties/linkcompoundeditref.h"
#include "ui/properties/xsectrecord.h"
#include "ui/widgets/sectionpropertieschartview.h"

class QStackedWidget;
class QDialogButtonBox;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QPushButton;
class QSpinBox;
class QLabel;
class QListWidget;
class QSplitter;
class QUndoStack;
class LabeledPickerCombo;

namespace openswmmvis::sectionview
{
class ParametricSection;
class SectionGeometryEditor;
class SectionPreviewWidget;
class ShapePoints;
class StreetSection;
class TransectPoints;
} // namespace openswmmvis::sectionview
namespace openswmmvis::ui
{
class CurvePointTableModel;
class DataObjectDraftSession;
class TransectStationTableModel;
} // namespace openswmmvis::ui

class LinkCompoundEditDialog : public QDialog
{
    Q_OBJECT

public:
    /**
     * @param[in] ref Moved link identity containing borrowed raw engine/layer, page kind and cached
     *   summary; keep live until invalidateContext, GUI-thread serialized engine access.
     * @param[in] parent Optional QWidget owner; caller manages parentless dialog, host chooses
     *   modal exec.
     * @brief Build both cross-section and inlet pages from current source, then display requested
     *   kind.
     * @note A conduit's section and barrels are a draft written on Apply as one Undo step of the
     *   layer's edit canvas (no Undo without one); regulator fields go through the checked
     *   regulator path; inlet changes use model edit-stack command when available, otherwise
     *   direct apply. Close asks about an unapplied section draft and never reverses applied edits. Layer destruction/engine-close invalidates,
     *   geometryChanged rechecks copied name; unbound engine callers must invalidate before
     *   closure. No general running-state/read-only UI gate or source ownership.
     */
    explicit LinkCompoundEditDialog(LinkCompoundEditRef ref, QWidget *parent = nullptr);
    ~LinkCompoundEditDialog() override;

    /*! Refreshed summary string after the dialog closes. Equal to the
     *  constructor's `ref.summary` until a summary-changing apply/read.
     * @return Copied cached summary. Xsection cache updates only on a successful Apply (initial
     *   label read does not replace ref.summary); InletUsage kind updates from initial/load usage,
     *   and successful inlet edit updates it. No fresh query or accepted/mutation-success flag.
 */
    [[nodiscard]] QString updatedSummary() const { return m_ref.summary; }

public slots:
    /*! Ask about an unapplied cross-section draft first (Apply / Discard / Cancel); a dialog
     *  whose context was invalidated closes without asking. */
    void done(int result) override;

    /*! Disable editing before the project engine or owning layer is released.
     * @brief Forget borrowed engine/layer, disable entire dialog and reject without closing source
     *   or rolling back previously applied changes.
 */
    void invalidateContext();

private slots:
    /**
     * @brief Resolve current link by copied name and invalidate when absent/null; rename is treated
     *   as old-name removal. Does not refresh shape/capabilities/usage or validate engine
     *   identity/state.
     */
    void checkContext();

private:
    /**
     * @brief Create owned shape palette, four geometry editors, barrel count, transect/street
     *   pickers and draft-driven section preview, hydrating engine state with write callbacks
     *   suppressed.
     * @note Orifice offers circular/closed rectangle; weir open rectangle/trapezoid/triangle; other
     *   link kinds all metadata shapes except CUSTOM lacking curve picker. Type read failure
     *   defaults conduit branch; unsupported stored shape selects first available without applying
     *   on construction. Geometry spins [0,1e9]/four decimals/step0.1, barrels 1..100, can
     *   round/clamp readback before later submit.
     * @note Length dimensions in authored project ft/m; slopes/exponent and FORCE_MAIN roughness
     *   follow shape-specific engine semantics, not universal length. IRREGULAR/STREET numeric
     *   geom1 hidden and name resolves engine index. All value changes directly attempt
     *   xsection/barrels, rejected xsection silently leaves draft/preview unchanged; no undo for
     *   those writes. Shape change fits preview, numeric edits retain zoom/highlight dimension.
     */
    void buildXSectionPage();
    /**
     * @brief Create inlet design/capture/number/clogging/limit/depression/placement controls and
     *   load usage; bound engine capability failure displays explanation instead.
     * @note Each completed identity/value edit immediately calls applyInletUsage, no separate Apply
     *   button. Number 1..5, clogging 0..99 percent/one decimal, flow limit 0..1e9/four decimals
     *   (zero unrestricted), depression height/width 0..1e6/four decimals. Labels snapshot GLOBAL
     *   UnitSystem flow and length units; numbers passed native project values without conversion.
     * @note Standalone with no layer still builds/loads empty/default form but cannot apply usage.
     *   Remove delegates undo-capable model path. Scope/shape compatibility validated by
     *   engine/command later; view owns controls, not engine/designs/nodes.
     */
    void buildInletUsagePage();

    /*! Look up the bound link's index on the engine. Returns -1 if the
     *  link has been removed since the dialog opened.
     * @return Current zero-based engine link index by stored name, -1 for null engine/empty/missing
     *   name. Nonnull raw handle must remain live; no engine identity/lifecycle/type guard here.
 */
    [[nodiscard]] int linkIdx() const;

    /*! Build the human-readable summary string for the current xsection
     *  state (for example "CIRCULAR (3.0 ft)"). Used both for the dialog title
     *  hint and for `m_ref.summary` after every apply.
     * @return Readback label from engine shape/geom, no link/unknown diagnostic on lookup failure.
     *   IRREGULAR uses current PICKER name (may differ from saved engine), STREET resolves rounded
     *   geom1 index to current name; other shapes show g1 or g1 times positive g2 with four
     *   significant digits, no units appended.
     * @note Unknown shape metadata falls back CIRCULAR row. Does not include geom3/4/barrels or
     *   update cache itself; no source writes.
 */
    QString computeXsectSummary() const;

    /*! Refresh visibility of geom2..geom4 + transect/curve picker rows
     *  based on the currently-selected shape.
     * @brief Set geometry labels/visibility from current palette metadata, substituting name picker
     *   for IRREGULAR/STREET geom1.
     * @note Unknown/no selection uses circular fallback; hidden geometry values retained and still
     *   part of the draft, not zeroed. No automatic unit suffix/range change, source write or
     *   picker repopulation.
 */
    void updateXsectFieldVisibility();

    /*! Show the link's section as the model holds it (shape, geometry, profile names, barrels)
     *  and make that the draft's base. Signals are suppressed while the widgets fill. */
    void loadXsectFromEngine();
    /*! The section the widgets describe, profiles by name.
     * @param[out] record Shape, the four geometry slots, barrels and profile name; a POLYGON's
     *   open flag in geom2 and its curve index left at zero (resolved by name when written).
     * @param[out] why Optional reason when the draft is incomplete.
     * @return False when it could not be applied: no shape, IRREGULAR or STREET without a
     *   profile, POLYGON without a curve or with a scale that is not positive. */
    bool xsectDraft(openswmmvis::XsectRecord &record, QString *why = nullptr) const;
    /*! Write the draft as one Undo step: each edited curve (with the links drawn from it), then
     *  the link's record. The model's own values stay in every geometry slot the user did not
     *  change, so values with more decimals than the spin boxes show survive.
     * @return False with \p why set when the draft is incomplete, an edited curve is not a valid
     *   boundary, or the model refused it. */
    bool applyXsectDraft(QString *why);
    /*! Show the geometry editor on the picked curve's draft for a POLYGON conduit with a curve,
     *  and the preview otherwise; the draft follows the link's scale and open flag. A different
     *  curve starts the editor's own Undo over. */
    void syncXsectEditor();
    /*! The draft of curve \p name, seeded from the model when it has none or an unedited one. */
    openswmmvis::sectiongeometry::SectionGeometryProvider *curveDraft(const QString &name);
    /*! A draft provider for curve \p name holding \p vertices, its edits counted as the draft's. */
    openswmmvis::sectiongeometry::SectionGeometryProvider *
    makeCurveDraft(const QString &name,
                   const QVector<openswmmvis::sectiongeometry::SectionVertex> &vertices);
    /*! Drop every curve draft and the editor's Undo; the picked curve is seeded again. */
    void clearCurveDrafts();
    /*! Curve drafts whose vertices differ from the model's when they were seeded, and the new
     *  curve when the link's draft is drawn from it. */
    int editedCurveCount() const;
    /*! True when the link's draft is a POLYGON drawn from curve \p name. */
    bool linkDraftUses(const QString &name) const;
    /*! The draft of transect \p name, drawn (null when the model has no such transect), seeded
     *  from the model when it has none or an unedited one. */
    openswmmvis::sectionview::TransectPoints *transectDraft(const QString &name);
    /*! Drop every transect draft and its Undo; the picked transect is seeded again. */
    void clearTransectDrafts();
    /*! The draft of SHAPE curve \p name drawn at the draft's depth (null when the model has no
     *  such curve), seeded from the model when it has none or an unedited one. */
    openswmmvis::sectionview::ShapePoints *shapeCurveDraft(const QString &name);
    /*! Drop every shape-curve draft and its Undo; the picked curve is seeded again. */
    void clearShapeCurveDrafts();
    /*! The draft of street \p name, drawn (null when the model has no such street), seeded from
     *  the model when it has none or an unedited one. */
    openswmmvis::sectionview::StreetSection *streetDraft(const QString &name);
    /*! Drop every street draft and its Undo; the picked street is seeded again. */
    void clearStreetDrafts();
    /*! The shared sources Apply writes: the curves editedCurveCount() counts, and the transect,
     *  shape-curve and street drafts that differ from the model's when they were seeded. */
    int editedSharedCount() const;
    /*! "Also used by ..." for \p users, the other conduits drawn from the curve, transect or
     *  street shown; empty for none. */
    QString alsoUsedBy(const QStringList &users) const;
    /*! Convert to POLYGON: freeze the draft's shape into a new XPOLYGON curve (a draft until
     *  Apply), fitted to the engine's piece budget, and point the draft at it. */
    void convertToPolygon();
    /*! A cross-section widget changed: recount the draft. */
    void xsectEdited();
    // Owned orifice/weir widgets commit only their edited field through project Undo.
    bool ownedRegulator() const;
    void applyRegulatorField(const QString &key, const QVariant &value);
    void reloadRegulatorSection();
    bool eventFilter(QObject *object, QEvent *event) override;

    /*! Slice SP.3 — rebuild the live section preview from the CURRENT WIDGET
     *  values (not from the engine), so the drawing tracks typing even before
     *  a value is committed. For IRREGULAR / STREET the geometry comes from
     *  the picked transect / street provider, which works while the model is
     *  still being built — unlike the engine's link-derived geometry.
     *
     *  \param highlightOrdinal 1..4 accents that geom's dimension line
     *                          (set from the spin box being edited), 0 none.
     * @note Uses current widget values independent of accepted engine state, so rejected
     *   intermediate geometry can still draw. IRREGULAR uses current registry
     *   station/elevations/banks/roughness/meander (station multiplier/elevation offset not
     *   explicitly passed here), STREET uses registry street geometry; both require matching
     *   provider name and can lazily create registry. Missing provider shows placeholder.
     * @note Other shapes delegate shared preview builder with raw geom fields/dimension highlight.
     *   Units queried from CURRENT global UnitSystem, no explicit model-unit conversion. No source
     *   edits, engine geometry binding, accepted-state check, redraw zoom reset or automatic
     *   external-provider subscription.
 */
    void refreshXsectPreview(int highlightOrdinal = 0);

    /*! Refresh the transect picker's items from the layer's
     *  TransectRegistry and select \p selected if non-empty. No-op when
     *  the picker hasn't been built; absent layer produces an empty list.
     * @param[in] selected Name passed to picker setItems after enumerating provider names; empty is
     *   passed explicitly rather than implicitly preserving current text.
     * @brief Replace transect choices from current bound layer registry under saved/restored
     *   xsection suppression.
     * @note Missing picker no-op; no layer/unavailable registry supplies empty names, not
     *   necessarily no-op. Lazy registry ensure can initialize local provider data. Does not commit
     *   xsection, save registry, sort names or subscribe external changes.
 */
    void refreshTransectPickerItems(const QString &selected = {});

    /*! Open `TransectEditorDialog::pickTransect` modally and, on a
     *  non-empty return, update the picker selection + count the new
     *  transect in the draft. Triggered by the
     *  picker's "..." button.
     * @brief For available bound registry, run child transect picker with current name, refresh
     *   choices after exit and explicitly draft/repreview nonempty selection.
     * @note Empty result still refreshes requesting original name, without draft/repreview.
     *   Transect picker receives null undo stack. Nested registry edits can survive regardless of
     *   result; raw dialog/layer/picker lifetime must remain valid through modal loop, no enclosing
     *   rollback.
 */
    void onTransectPickerClicked();

    /*! Refresh the street picker's items from the layer's StreetRegistry
     *  and select \p selected if non-empty. Mirrors
     *  refreshTransectPickerItems for the STREET shape.
     * @param[in] selected Name passed to picker setItems after enumerating provider names; empty is
     *   passed explicitly rather than implicitly preserving current text.
     * @brief Replace street choices from current bound layer registry under saved/restored xsection
     *   suppression.
     * @note Missing picker no-op; no layer/unavailable registry supplies empty names, not
     *   necessarily no-op. Lazy registry ensure can initialize local provider data. Does not commit
     *   xsection, save registry, sort names or subscribe external changes.
 */
    void refreshStreetPickerItems(const QString &selected = {});

    /*! Open `StreetEditorDialog::pickStreet` modally and, on a non-empty
     *  return, update the picker selection + count the new street in
     *  the draft. Triggered by the street picker's
     *  "..." button.
     * @brief For available bound registry, run child street picker with current name, refresh
     *   choices after exit and explicitly draft/repreview nonempty selection.
     * @note Empty result still refreshes requesting original name, without draft/repreview. Street
     *   picker owns its own edit semantics. Nested registry edits can survive regardless of result;
     *   raw dialog/layer/picker lifetime must remain valid through modal loop, no enclosing
     *   rollback.
 */
    void onStreetPickerClicked();

    /*! Refresh the POLYGON curve picker with the model's XPOLYGON curves and select
     *  \p selected (none when empty), without applying.
     * @param[in] selected Curve name to select; empty selects "(none)". */
    void refreshCurvePickerItems(const QString &selected = {});

    /*! Refresh the CUSTOM shape-curve picker with the model's SHAPE curves and select
     *  \p selected (none when empty), without applying.
     * @param[in] selected Curve name to select; empty selects "(none)". */
    void refreshShapeCurvePickerItems(const QString &selected = {});

    // ── Inlet usage page (§2.4, closes BN-LINK-11) ───────────────────────
    //
    // One [INLET_USAGE] row per conduit. The page is populated from the
    // engine on construction and commits the whole row through a single
    // SetInletUsageCommand (SWMMModelLayer::pushInletUsageEdit) on edits, so
    // an edit here and the same edit on an inlet junction's property rows are
    // literally the same undoable operation.

    /*! Refresh the widgets from the conduit's current usage row (or the
     *  engine defaults when it has none). Sets m_iuSuppressApply while it
     *  runs so the change signals don't bounce back through applyInletUsage.
     * @brief Read current link usage through bound layer when present, repopulate identity choices
     *   and hydrate bounded controls under suppression.
     * @note Without layer reports no usage even when raw engine might have one. Defaults number 1,
     *   numeric zero, Automatic; native values clamp/round to editor limits without changing engine
     *   immediately. Suppression cleared unconditionally, not restored prior.
     * @note Remove enabled only when read usage exists; updates status and cached summary only for
     *   InletUsage page kind. Does not create/delete rows, dirty model, validate current saved
     *   capture eligibility or subscribe external changes.
 */
    void loadInletUsage();
    /*! Commit the widget values as one SWMM_InletUsage row. No-op while the
     *  design or capture node is unset — the engine rejects a partial row.
     * @brief When unsuppressed with live engine/layer and both resolvable design/capture names,
     *   assemble complete node-indexed LINK-host usage and dispatch model pushInletUsageEdit.
     * @note Empty identity shows incomplete status WITHOUT removing old saved usage; unknown
     *   nonempty identity silently returns. Uses current spin values and placement item data,
     *   engine validates shape/roles. Model pushes undo command when edit stack exists, returning
     *   true for stack acceptance even if command later rejects; without stack returns direct API
     *   status.
     * @note False shows generic rejection and preserves widgets; true enables Remove, reports inlet
     *   and updates cached summary, not an independent engine readback. No modal save gate, no row
     *   transaction across multiple edits, Close keeps applied state.
 */
    void applyInletUsage();
    /*! Drop the conduit's usage row (undoable), then reload the page.
     * @brief For bound layer/current link, request undo-capable usage removal then reload current
     *   authoritative form.
     * @note Ignore removal return, no confirmation or explicit rollback; absent layer/link no-op.
     *   Does not clear source design or remove capture node.
 */
    void removeInletUsage();
    /*! Refill the design combo from [INLETS], preserving the selection.
     * @param[in] selected Requested selected name passed to picker; empty not an explicit
     *   preserve-current lookup.
     * @brief Replace choices from current nonempty engine inlet IDs in engine order; missing
     *   picker/engine no-op.
     * @note No shape compatibility filter, signal block or internal suppression; caller such as
     *   load wraps suppression, direct invocation can trigger apply callbacks. No registry
     *   save/engine mutation itself.
 */
    void refreshInletDesignItems(const QString &selected = {});
    /*! Refill the capture-node combo with every node that is neither this
     *  conduit's own end node nor a virtual / inlet junction (rule 627).
     * @param[in] selected Name matched after list rebuild; absent selects prepended
     *   empty/unassigned entry.
     * @brief Repopulate current node IDs sorted case-insensitively, excluding link endpoints and
     *   nodes reported virtual.
     * @note Endpoint/virtual getter return statuses ignored with -1/false initial defaults, so
     *   failure can leave otherwise ineligible nodes. Inlet nodes excluded through their virtual
     *   role. Combo signals blocked during rebuild, no ownership transfer, source writes or live
     *   node subscription.
 */
    void refreshCaptureNodeItems(const QString &selected = {});
    /*! Open `InletEditorDialog::pickInlet` filtered by this conduit's
     *  cross-section shape, then select the returned design.
     * @brief Ensure bound inlet registry, read current conduit shape (or -1 on failure), open
     *   shape-filtered inlet picker and apply returned nonempty design when capture complete.
     * @note Pass null undo stack, preserve dialog/layer/engine lifetime through modal child. Empty
     *   result leaves combo unchanged; selection refresh suppresses apply then explicitly
     *   dispatches once. No independent compatibility confirmation or rollback of nested editor
     *   changes.
 */
    void onInletDesignPickerClicked();

    LinkCompoundEditRef m_ref;
    int m_linkCount = 0, m_linkType = -1;

    // XSection page widgets — §S.SC.1.a (2026-05-25) reworked: the
    // single QComboBox shape picker is replaced by a horizontal
    // QSplitter whose left pane is a QListWidget in IconMode (one item
    // per allowed shape, colored placeholder icon + label below) and
    // whose right pane is the existing per-shape params form. The
    // splitter + list expose the same `currentXsectShapeId()` selection
    // signal the old combo did so the suppress-apply / round-trip
    // contract is unchanged.
    QSplitter *m_xsSplitter = nullptr;
    int m_xsPanesWidth = 0; ///< Width the cross-section page's panes open at (sum of their sizes).
    QListWidget *m_xsShapeList = nullptr;
    QDoubleSpinBox *m_xsGeom1Spin = nullptr;
    QDoubleSpinBox *m_xsGeom2Spin = nullptr;
    QDoubleSpinBox *m_xsGeom3Spin = nullptr;
    QDoubleSpinBox *m_xsGeom4Spin = nullptr;
    QSpinBox *m_xsBarrelsSpin = nullptr;
    QLabel *m_xsSummaryLabel = nullptr;
    QLabel *m_xsGeom1Label = nullptr;
    QLabel *m_xsGeom2Label = nullptr;
    QLabel *m_xsGeom3Label = nullptr;
    QLabel *m_xsGeom4Label = nullptr;

    /*! Slice SP.3 — third splitter pane: engine-accurate live section
     *  drawing with labeled dimensions. */
    openswmmvis::sectionview::SectionPreviewWidget *m_xsPreview = nullptr;
    // A POLYGON conduit with a curve shows the geometry editor in the preview's place, on a draft
    // copy of the curve. Each curve touched keeps its draft until Apply or Revert; the editor's
    // own Undo covers the picked curve only.
    QStackedWidget *m_xsViewStack = nullptr;
    openswmmvis::sectionview::SectionGeometryEditor *m_xsEditor = nullptr;
    /// A parametric shape (CIRCULAR, TRAPEZOIDAL, ...) at the geom boxes' values, in the editor.
    openswmmvis::sectionview::ParametricSection *m_xsParametric = nullptr;
    QUndoStack *m_xsGeometryUndo = nullptr;
    /// The parametric shape's dimension drags, one step each; cleared when the shape changes.
    QUndoStack *m_xsDimensionUndo = nullptr;
    QLabel *m_xsCurveUsers = nullptr; ///< "Also used by ..." for the other links on the curve
    struct CurveDraft {
        openswmmvis::sectiongeometry::SectionGeometryProvider *provider = nullptr;
        QVector<openswmmvis::sectiongeometry::SectionVertex> base; ///< the model's, when seeded
        bool isNew = false; ///< made by Convert to POLYGON; Apply adds it to the model
    };
    QHash<QString, CurveDraft> m_xsCurveDrafts; ///< by curve name
    QString m_xsEditorCurve;                    ///< the curve the editor shows
    // An IRREGULAR conduit's transect is edited the same way, on a draft copy: its stations on the
    // drawing and in the station table, with its own Undo (the shown transect's only).
    struct TransectDraft {
        openswmmvis::transect::TransectProvider *copy = nullptr;    ///< owned by the dialog
        openswmmvis::transect::TransectProvider::Params base;       ///< the model's, when seeded
        openswmmvis::sectionview::TransectPoints *points = nullptr; ///< the copy as drawn
    };
    QHash<QString, TransectDraft> m_xsTransectDrafts; ///< by transect name
    QString m_xsEditorTransect;                       ///< the transect the editor shows
    QUndoStack *m_xsTransectUndo = nullptr;
    openswmmvis::ui::TransectStationTableModel *m_xsStationTable = nullptr;
    // A CUSTOM conduit's shape curve the same way: its points on the drawing and in the curve's
    // point table, with its own Undo (the shown curve's only).
    struct ShapeCurveDraft {
        openswmmvis::curve::CurveProvider *copy = nullptr;       ///< owned by the dialog
        openswmmvis::curve::CurveProvider::Params base;          ///< the model's, when seeded
        openswmmvis::sectionview::ShapePoints *points = nullptr; ///< the copy as drawn
    };
    QHash<QString, ShapeCurveDraft> m_xsShapeCurveDrafts; ///< by curve name
    QString m_xsEditorShapeCurve;                         ///< the shape curve the editor shows
    QUndoStack *m_xsShapeCurveUndo = nullptr;
    openswmmvis::ui::CurvePointTableModel *m_xsShapeTable = nullptr;
    // A STREET conduit's street the same way: its dimensions on the drawing, with its own Undo
    // (the shown street's only); a street has no points, so no table.
    struct StreetDraft {
        openswmmvis::street::StreetProvider *copy = nullptr;        ///< owned by the dialog
        openswmmvis::street::StreetProvider::Params base;           ///< the model's, when seeded
        openswmmvis::sectionview::StreetSection *section = nullptr; ///< the copy as drawn
    };
    QHash<QString, StreetDraft> m_xsStreetDrafts; ///< by street name
    QString m_xsEditorStreet;                     ///< the street the editor shows
    QUndoStack *m_xsStreetUndo = nullptr;

    // §S.SC.1.b (2026-05-25) — When the user picks IRREGULAR the engine
    // expects geom1 to be a transect *index*. Bare numeric input is
    // hostile (the indices aren't stable across rename / reorder) so we
    // hide the geom1 spin and surface a LabeledPickerCombo whose
    // "..." button opens the TransectEditorDialog CRUD modal
    // (`pickTransect`). On commit we translate the picked name → engine
    // transect index → geom1.
    QLabel *m_xsTransectLabel = nullptr;
    LabeledPickerCombo *m_xsTransectPicker = nullptr;

    // STREET shape — same picker pattern as IRREGULAR: geom1 is a street
    // *index*, surfaced as a name dropdown + "..." button that opens the
    // StreetEditorDialog CRUD modal (`pickStreet`).
    QLabel *m_xsStreetLabel = nullptr;
    LabeledPickerCombo *m_xsStreetPicker = nullptr;

    // CUSTOM shape — geom2 is a SHAPE curve *index*, picked by name; geom1 (the full depth)
    // keeps its spin box.
    QLabel *m_xsShapeCurveLabel = nullptr;
    LabeledPickerCombo *m_xsShapeCurvePicker = nullptr;

    // POLYGON shape — geom2 is the open flag and geom3 an XPOLYGON curve
    // *index*: a curve picked by name and a check box, never typed numbers.
    // geom1 (the scale) keeps its spin box.
    QLabel *m_xsCurveLabel = nullptr;
    LabeledPickerCombo *m_xsCurvePicker = nullptr;
    QCheckBox *m_xsOpenCheck = nullptr;
    // Convert to POLYGON (conduits): at most one new curve per draft; the note says where it came
    // from while the editor shows it, or why a shape could not be converted.
    QPushButton *m_xsConvertButton = nullptr;
    QLabel *m_xsConvertNote = nullptr;
    struct Conversion {
        QString curve; ///< the curve Convert made
        QString note;  ///< "Converted from CIRCULAR. Simplified from ..."
        /// the replaced shape's properties, dashed in the chart under the new curve's
        QVector<openswmmvis::ui::SectionPropertiesChartView::ReferenceSample> reference;
    };
    Conversion m_xsConversion;

    // A conduit's section draft: the widgets hold it, m_xsBase is what they showed when it was
    // last loaded from the model, and the session drives Apply / Revert / Close.
    openswmmvis::ui::DataObjectDraftSession *m_xsSession = nullptr;
    openswmmvis::XsectRecord m_xsBase;
    bool m_xsApplying = false; ///< true while Apply writes, so its own notification is not news

    // Re-entrancy guard: when we populate widgets from engine state
    // on dialog open / page activation, the QSignals fire and would
    // otherwise count as edits of the draft. Set true
    // while populating; the slot bails when set.
    bool m_xsSuppressApply = false;

    // Inlet usage page widgets — the legacy 8-row form (Dinletusage.pas).
    LabeledPickerCombo *m_iuDesignPicker = nullptr;
    QComboBox *m_iuCaptureCombo = nullptr;
    QSpinBox *m_iuNumInlets = nullptr;
    QDoubleSpinBox *m_iuPctClogged = nullptr;
    QDoubleSpinBox *m_iuFlowLimit = nullptr;
    QDoubleSpinBox *m_iuDepressHeight = nullptr;
    QDoubleSpinBox *m_iuDepressWidth = nullptr;
    QComboBox *m_iuPlacement = nullptr;
    QPushButton *m_iuRemoveBtn = nullptr;
    QLabel *m_iuStatus = nullptr;
    /*! Same re-entrancy guard the xsection page uses: true while the widgets
     *  are being populated from the engine. */
    bool m_iuSuppressApply = false;

    QStackedWidget *m_stack = nullptr;
    QDialogButtonBox *m_buttons = nullptr;
};

#endif // LINKCOMPOUNDEDITDIALOG_H
