/**
 * @file      importmappingmodel.h
 * @brief     FEATURE_LAYER_TO_SWMM_IMPORT — QAbstractTableModel over the attribute mapping table.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * FEATURE_LAYER_TO_SWMM_IMPORT — QAbstractTableModel over the attribute
 * mapping table. Rows = target attributes of the chosen kind; columns:
 *
 *   0 Target Attribute  (read-only; bold + "•" marker when required)
 *   1 Source Column     (combo delegate over the layer's field names)
 *   2 Default Value     (free-text; coerced/validated by the planner)
 *
 * The model owns its mapping/metadata values and edits that ImportMapping in
 * place (MVC: the mapping is the model state, this class adapts it to
 * the view).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_DIALOGS_IMPORT_IMPORTMAPPINGMODEL_H
#define OPENSWMMVIS_UI_DIALOGS_IMPORT_IMPORTMAPPINGMODEL_H

#include "ui/dialogs/import/importmapping.h"
#include "ui/panels/swmmattributetablemodel.h"

#include <QAbstractTableModel>
#include <QHash>
#include <QPointer>
#include <QStringList>
#include <QStyledItemDelegate>

#include <functional>
#include <optional>

class SWMMModelLayer;

namespace openswmmvis::import
{

class ImportMappingModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column { TargetCol = 0, SourceCol = 1, DefaultCol = 2, ColCount = 3 };

    /*! Item role of every column: the row binding's derive flag (bool). Setting it true on the
     *  Source Column clears the column and computes the value; false leaves the default. */
    static constexpr int DeriveRole = Qt::UserRole + 1;

    /**
     * @param[in] parent Optional QObject owner; model OWNS its ImportMapping/spec/field-list
     *   values, no source-layer/provider ownership.
     * @brief Construct zero-row GUI-thread mapping table; default mapping Junction kind but no
     *   attributes until reset. No source/engine write.
     */
    explicit ImportMappingModel(QObject *parent = nullptr);

    /*! Supplies the bindings a kind starts from (prefilledBindings with the project's object
     *  defaults, terrain and curves). Unset, rows start unbound. */
    using PrefillProvider = std::function<QVector<AttributeBinding>(TargetKind)>;

    /*! Set the provider used by reset() and applyBindings(); takes effect at the next call.
     * @param[in] provider Copied; may be empty.
     */
    void setPrefillProvider(PrefillProvider provider) { m_prefill = std::move(provider); }

    /*! Name of the project's active terrain, shown on terrain-derived rows; empty when the
     *  project has none.
     * @param[in] name Display name, copied.
     */
    void setTerrainName(const QString &name);

    /*! The editor spec of row \p row's Default Value, from the Attribute Table column of the
     *  row's setter tag (range, decimals, step, unit, enum labels) — the property grid's editor.
     *  Enum rows list exactly the codes the import accepts, with the table's labels.
     * @param[in] row Row of attributes().
     * @return Numeric, Integer or Enum spec; nullopt for text and curve / series rows (and an
     *   out-of-range row).
     */
    [[nodiscard]] std::optional<openswmmvis::ColumnSpec> defaultSpec(int row) const;

    /*! Source Column text of row \p row's derived value, e.g. "(Auto: from geometry)".
     * @param[in] row Row of attributes().
     * @return Label, empty for a row that derives nothing.
     */
    [[nodiscard]] QString autoLabel(int row) const;

    /*! Rebuild rows for \p kind, preserving bindings whose target keys
     *  survive the kind switch, and re-list \p sourceFields in the
     *  combo delegate.
     * @param[in] kind Requested target type stored verbatim, registry supplies current row
     *   metadata.
     * @param[in] sourceFields Copied raw field-name list in delegate order, exact membership used
     *   to keep source bindings.
     * @note Each row starts from the prefill provider's binding for it (or unbound). An old
     *   binding with the same target key then wins: the whole binding when the kind is
     *   unchanged (a new source layer), only its source field when the kind changed (defaults
     *   differ between kinds). A source field absent from the new list is cleared. Nonbinding
     *   options preserved. End reset then mappingEdited always; no autoMatch, default
     *   conversion/source validation or engine write.
     */
    void reset(TargetKind kind, const QStringList &sourceFields);

    /*! Replace bindings wholesale (preset load). Field bindings whose
     *  source field is absent from the current layer are cleared and
     *  reported in \p droppedOut.
     * @param[in] bindings Borrowed replacement rows; first matching exact target key chosen for
     *   each existing target, unknown keys ignored.
     * @param[out] droppedOut Optional list APPENDED with absent nonempty source-field names, not
     *   cleared/deduplicated.
     * @note Reset table; each row takes the matching preset binding (default, derive flag and
     *   exact-present source field), or the prefill provider's binding when the preset has none
     *   for it. Missing source field cleared but default retained; mapped target rows/specs/options
     *   not replaced. Always mappingEdited after reset, no coercion/source write or validation
     *   gate.
     */
    void applyBindings(const QVector<AttributeBinding> &bindings,
                       QStringList *droppedOut = nullptr);

    /*! Case-insensitive auto-match of source fields to attribute keys /
     *  labels. Only fills rows that are currently unmapped. Returns the
     *  number of rows matched.
     * @return Count of rows newly assigned a field, zero emits no mappingEdited.
     * @note For sourceField-empty rows (even ones with default), choose FIRST source field matching
     *   key/translated label, comparing letters and digits only, case-insensitively (a GIS
     *   export's "Cross_section_Shape" matches "Cross-Section Shape"); name also accepts id. No
     *   exact-case priority pass. Preserve default, emit per-source-cell
     *   dataChanged then one mappingEdited if any, no source mutation.
     */
    int autoMatch();

    /**
     * @return Borrowed model-owned immutable value reference, valid until model destruction; later
     *   reset/edit changes contents. Copy before worker use. No notification/mutation.
     */
    [[nodiscard]] const ImportMapping &mapping() const { return m_mapping; }
    /*! Mutable access for the dialog's option widgets (endpoint /
     *  conflict flags live on the same value object). Views of THIS
     *  model are unaffected by those fields, so no signals fire.
     * @return Mutable model-owned value reference. Caller handles invalidating
     *   preview/notifications and preserves binding-row alignment with attributes; arbitrary
     *   vector/kind changes can violate methods indexed in parallel. Options-only mutations
     *   intentionally emit nothing. Not safe concurrent access.
     */
    [[nodiscard]] ImportMapping &mappingRef() { return m_mapping; }

    /**
     * @return Value copy of latest reset field list, order/duplicates/spelling unchanged; not live
     *   source schema query.
     */
    [[nodiscard]] QStringList sourceFields() const { return m_sourceFields; }
    /**
     * @return Borrowed owned target spec vector, invalidated by reset/reallocation/destruction; no
     *   source identity or persistent index guarantee.
     */
    [[nodiscard]] const QVector<TargetAttribute> &attributes() const { return m_attributes; }

    /*! Empty when every required row is satisfied; otherwise a
     *  human-readable reason (drives the dialog's inline error label +
     *  Preview/Import enablement).
     * @return First required mapping error, enforcing name source-column (constant forbidden), then
     *   every required row bound (column, derived or default), then fields-only link endpoints
     *   requirement. A conditional row counts only when its condition holds for the default of
     *   its controlling row; when that row is mapped to a column the planner checks each feature.
     *   Curve / series rows are not enforced: the planner warns per object instead, since a
     *   project may have no curve to pick yet. Empty when these MAPPING checks pass, not proof
     *   source values/geometry/names/default coercion/snap strategy can succeed. All endpoint
     *   strategies disabled can pass and later planner errors. No mutation.
     */
    [[nodiscard]] QString validationError() const;

    // QAbstractTableModel ---------------------------------------------
    /**
     * @param[in] parent Flat-table valid parent yields zero.
     * @return Cached attributes size for root, no engine/source query.
     */
    [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
    /**
     * @param[in] parent Flat-table valid parent yields zero.
     * @return Three Target/Source/Default columns for root, even zero rows.
     */
    [[nodiscard]] int columnCount(const QModelIndex &parent = {}) const override;
    /**
     * @param[in] idx Expected current model index, invalid/out-of-upper-row-range empty;
     *   foreign/stale indexes unsupported.
     * @param[in] role Display, Edit, DeriveRole, Font (bold required rows that apply), Foreground
     *   (grayed rows the default type / shape leaves unused) or ToolTip.
     * @return Target: label (geometry meaning for the default shape), unit and required bullet.
     *   Source: the field, the row's "(Auto: …)" label when it derives, else "(Default value)" or
     *   "(not mapped)". Default: Display = enum label, number to the column's decimals with unit,
     *   or name; Edit = the raw stored value for the editors. No source/engine read or mutation.
     */
    [[nodiscard]] QVariant data(const QModelIndex &idx, int role) const override;
    /**
     * @param[in] section Logical target/source/default column, other horizontal display empty.
     * @param[in] o Horizontal labels; other orientations delegated to QAbstractTableModel base.
     * @param[in] role DisplayRole labels only, other roles base.
     * @return Translated Target Attribute/Source Column/Default Value or base result, no source
     *   access.
     */
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation o, int role) const override;
    /**
     * @param[in] idx Index column inspected WITHOUT validity or row-bounds check; caller supplies
     *   current model index.
     * @return Enabled/selectable always, editable for Source/Default column numbers. Does not gate
     *   required/default/type validation or source lifetime. No mutation.
     */
    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex &idx) const override;
    /**
     * @param[in] idx Current model Source/Default cell, invalid/out-of-upper-row-range/other col
     *   rejected.
     * @param[in] value Source: exact field name, or empty / "(not mapped)" / "(Default value)"
     *   for the default (which also turns derivation off). Default: a value coerced to the row's
     *   type (number, enum code or label, name); blank clears it. DeriveRole: bool.
     * @param[in] role EditRole, or DeriveRole on the Source Column (true clears the field).
     * @return True when accepted; false for an unknown field, a value that does not coerce, or
     *   DeriveRole on a row that derives nothing.
     * @note Emits dataChanged for the whole table (a default can relabel or gray other rows) and
     *   mappingEdited. No engine/source write.
     */
    bool setData(const QModelIndex &idx, const QVariant &value, int role) override;

signals:
    /*! Emitted after any binding edit — the dialog revalidates.
     * @note Emitted after reset/applyBindings, actual autoMatch hits and accepted cell edits
     *   (default even equality), not mappingRef options changes. Requests dialog preview
     *   invalidation/revalidation; no engine/source effect by signal itself.
     */
    void mappingEdited();

private:
    /**
     * @param[in] kind Kind whose prefilled bindings are wanted.
     * @return The provider's bindings, or empty without a provider.
     */
    [[nodiscard]] QVector<AttributeBinding> prefill(TargetKind kind) const;

    /**
     * @return Target key → coerced default of every row without a source column: the values a
     *   row's condition and the geometry labels are judged by.
     */
    [[nodiscard]] QVariantMap defaultValues() const;

    /**
     * @param[in] ta Row.
     * @param[in] defaults Result of defaultValues().
     * @return False when ta's condition rules it out for the defaults of an unmapped controlling
     *   row; true otherwise (a mapped controller varies per feature).
     */
    [[nodiscard]] bool rowApplies(const TargetAttribute &ta, const QVariantMap &defaults) const;

    /**
     * @param[in] row Row index.
     * @param[in] defaults Result of defaultValues().
     * @return Target Column text: label, geometry meaning for the default shape, unit, and the
     *   required bullet.
     */
    [[nodiscard]] QString targetText(int row, const QVariantMap &defaults) const;

    /**
     * @param[in] row Row index.
     * @return Default Value text: enum label, number to the column's decimals with its unit,
     *   curve name ("*" as the ideal pump), or the text.
     */
    [[nodiscard]] QString defaultText(int row) const;

    ImportMapping m_mapping;
    QVector<TargetAttribute> m_attributes;
    QVector<std::optional<openswmmvis::ColumnSpec>> m_specs; ///< parallel to m_attributes
    QStringList m_sourceFields;
    PrefillProvider m_prefill;
    QString m_terrainName;
};

/*! Combo-box delegate for the Source Column cells: a leading "(Default value)" entry, an
 *  "(Auto: …)" entry on rows the import can compute, then the field names. */
class SourceFieldDelegate : public QStyledItemDelegate
{
    Q_OBJECT

public:
    /**
     * @param[in] model Optional borrowed RAW mapping model used to copy source fields when editor
     *   opens; must outlive delegate.
     * @param[in] parent Optional QObject owner; independent of model ownership.
     * @brief Store binding only, no editor/source mutation. GUI-thread delegate; parentless
     *   lifetime managed by caller.
     */
    explicit SourceFieldDelegate(ImportMappingModel *model, QObject *parent = nullptr);

    /**
     * @param[in] parent Optional QWidget owner for returned combo.
     * @param[in] opt Ignored style option, implementation unnamed.
     * @param[in] idx Ignored source index, implementation unnamed.
     * @return New noneditable combo: "(Default value)", the row's "(Auto: …)" entry when it
     *   derives a value, then the model's source field names; no model write. Caller/view owns
     *   editor.
     */
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &opt,
                          const QModelIndex &idx) const override;
    /**
     * @param[in] editor Optional borrowed combo, wrong/null ignored.
     * @param[in] idx Current cell EditRole string, exact-text lookup.
     * @note Select the bound field, else the Auto entry when the row derives, else the first
     *   entry. No model write.
     */
    void setEditorData(QWidget *editor, const QModelIndex &idx) const override;
    /**
     * @param[in] editor Optional borrowed combo, wrong/null no-op.
     * @param[in] model Optional mutable destination, null no-op; may differ from model used for
     *   choices.
     * @param[in] idx Current destination forwarded unchanged.
     * @note The Auto entry sets DeriveRole true; the first entry submits an empty QString (the
     *   default value); a field submits its name, all via setData. No own undo.
     */
    void setModelData(QWidget *editor, QAbstractItemModel *model,
                      const QModelIndex &idx) const override;

private:
    ImportMappingModel *m_model = nullptr;
};

/*! Delegate for the Default Value cells, matching the property grid's editors row by row: a
 *  spin box with the Attribute Table column's range, decimals and step for numeric rows, a combo
 *  of the accepted codes for enum rows (openswmmvis::createAttributeDelegate with
 *  ImportMappingModel::defaultSpec), the curve / time-series picker filtered to the row's kind
 *  for reference rows (DataObjectPickerEditor), and a line edit for text. */
class DefaultValueDelegate : public QStyledItemDelegate
{
    Q_OBJECT

public:
    /**
     * @param[in] model Borrowed mapping model; must outlive the delegate.
     * @param[in] layer Borrowed model layer whose curves and series the picker lists; guarded.
     * @param[in] parent Optional QObject owner.
     */
    DefaultValueDelegate(ImportMappingModel *model, SWMMModelLayer *layer,
                         QObject *parent = nullptr);

    /**
     * @param[in] row Row of the mapping model.
     * @return The attribute delegate that edits the row (owned by this delegate, rebuilt after a
     *   model reset), or null for reference and text rows.
     */
    [[nodiscard]] QStyledItemDelegate *rowDelegate(int row) const;

    /** @return The row's editor: the row delegate's, a DataObjectPickerEditor, or a line edit. */
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &opt,
                          const QModelIndex &idx) const override;
    /** @note Loads the cell's EditRole value; a picker gets a reference of the row's kind. */
    void setEditorData(QWidget *editor, const QModelIndex &idx) const override;
    /** @note Writes the edited value through setData (a picker writes the picked name). */
    void setModelData(QWidget *editor, QAbstractItemModel *model,
                      const QModelIndex &idx) const override;
    /** @note Forwards to the row delegate when there is one. */
    void updateEditorGeometry(QWidget *editor, const QStyleOptionViewItem &opt,
                              const QModelIndex &idx) const override;

private:
    ImportMappingModel *m_model = nullptr;
    QPointer<SWMMModelLayer> m_layer;
    mutable QHash<int, QStyledItemDelegate *> m_rows; ///< row → delegate; null = none
};

} // namespace openswmmvis::import

#endif // OPENSWMMVIS_UI_DIALOGS_IMPORT_IMPORTMAPPINGMODEL_H
