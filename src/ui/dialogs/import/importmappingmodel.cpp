/**
 * @file      importmappingmodel.cpp
 * @brief     FEATURE_LAYER_TO_SWMM_IMPORT — QAbstractTableModel over the attribute mapping table.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/import/importmappingmodel.h"
#include "ui/dialogs/import/importplanning.h"

#include "layers/swmmmodellayer.h"
#include "ui/panels/attributedelegates.h"
#include "ui/properties/dataobjectpickereditor.h"
#include "ui/properties/dataobjectref.h"
#include "ui/properties/xsectshapegeom.h"

#include <QApplication>
#include <QComboBox>
#include <QFont>
#include <QLineEdit>
#include <QLocale>
#include <QPalette>

namespace openswmmvis::import
{

namespace
{

using openswmmvis::ColumnSpec;
using openswmmvis::EditorKind;

/*! The model layer category of a target kind, whose Attribute Table schema gives the editors. */
SWMMModelLayer::Category categoryFor(TargetKind kind)
{
    switch (kind) {
    case TargetKind::Junction:
        return SWMMModelLayer::CatJunctions;
    case TargetKind::Outfall:
        return SWMMModelLayer::CatOutfalls;
    case TargetKind::Storage:
        return SWMMModelLayer::CatStorage;
    case TargetKind::Divider:
        return SWMMModelLayer::CatDividers;
    case TargetKind::RainGage:
        return SWMMModelLayer::CatRainGages;
    case TargetKind::Conduit:
        return SWMMModelLayer::CatConduits;
    case TargetKind::Pump:
        return SWMMModelLayer::CatPumps;
    case TargetKind::Orifice:
        return SWMMModelLayer::CatOrifices;
    case TargetKind::Weir:
        return SWMMModelLayer::CatWeirs;
    case TargetKind::Outlet:
        return SWMMModelLayer::CatOutlets;
    }
    return SWMMModelLayer::CatJunctions;
}

/*! The Default Value editor spec of one row (see ImportMappingModel::defaultSpec). */
std::optional<ColumnSpec> specFor(TargetKind kind, const TargetAttribute &ta)
{
    if (ta.refKind >= 0 || ta.adapterProperty.isEmpty())
        return std::nullopt;
    const std::optional<ColumnSpec> column =
        openswmmvis::columnSpecForSetter(categoryFor(kind), ta.setterTag);
    if (!ta.enumChoices.isEmpty()) {
        // Offer exactly the codes the import accepts, under the table's labels where it has them.
        ColumnSpec e = column.value_or(ColumnSpec{});
        e.editor = EditorKind::Enum;
        QVariantList values;
        for (const EnumChoice &c : ta.enumChoices) {
            QString label = c.label;
            if (column)
                for (const QVariant &pair : column->enumValues) {
                    const QVariantList p = pair.toList();
                    if (p.size() == 2 && p.at(1).toInt() == c.code) {
                        label = p.at(0).toString();
                        break;
                    }
                }
            values.append(QVariant(QVariantList{label, c.code}));
        }
        e.enumValues = values;
        return e;
    }
    if (ta.type == QMetaType::QString)
        return std::nullopt;
    if (column && (column->editor == EditorKind::Numeric || column->editor == EditorKind::Integer))
        return column;
    ColumnSpec n; // a numeric row the table has no numeric column for (heat rows)
    n.editor = ta.type == QMetaType::Int ? EditorKind::Integer : EditorKind::Numeric;
    return n;
}

/*! Label of \p code among \p ta's choices. */
QString choiceLabel(const TargetAttribute &ta, int code)
{
    for (const EnumChoice &c : ta.enumChoices)
        if (c.code == code)
            return c.label;
    return QString::number(code);
}

} // namespace

// ===========================================================================
// ImportMappingModel
// ===========================================================================

ImportMappingModel::ImportMappingModel(QObject *parent) : QAbstractTableModel(parent) {}

QVector<AttributeBinding> ImportMappingModel::prefill(TargetKind kind) const
{
    return m_prefill ? m_prefill(kind) : QVector<AttributeBinding>();
}

/*! The binding for \p key in \p bindings, or null. */
static const AttributeBinding *findBinding(const QVector<AttributeBinding> &bindings,
                                           const QString &key)
{
    for (const AttributeBinding &b : bindings)
        if (b.targetKey == key)
            return &b;
    return nullptr;
}

void ImportMappingModel::reset(TargetKind kind, const QStringList &sourceFields)
{
    beginResetModel();

    // Preserve bindings for keys shared between the old and new kind
    // (e.g. "name", "invertElev" when flipping Junction → Outfall).
    const QVector<AttributeBinding> old = m_mapping.bindings;
    const bool sameKind = !m_attributes.isEmpty() && m_mapping.kind == kind;
    const QVector<AttributeBinding> start = prefill(kind);

    m_mapping.kind = kind;
    m_mapping.bindings.clear();
    m_attributes = ImportTargetRegistry::attributesFor(kind);
    m_specs.clear();
    for (const TargetAttribute &ta : m_attributes)
        m_specs.append(specFor(kind, ta));
    m_sourceFields = sourceFields;

    for (const TargetAttribute &ta : m_attributes) {
        AttributeBinding b;
        b.targetKey = ta.key;
        if (const AttributeBinding *p = findBinding(start, ta.key))
            b = *p;
        if (const AttributeBinding *ob = findBinding(old, ta.key)) {
            if (sameKind)
                b = *ob;
            else
                b.sourceField = ob->sourceField;
            if (!b.sourceField.isEmpty() && !m_sourceFields.contains(b.sourceField))
                b.sourceField.clear(); // field gone with layer switch
        }
        m_mapping.bindings.append(b);
    }

    endResetModel();
    emit mappingEdited();
}

void ImportMappingModel::applyBindings(const QVector<AttributeBinding> &bindings,
                                       QStringList *droppedOut)
{
    beginResetModel();
    const QVector<AttributeBinding> start = prefill(m_mapping.kind);
    for (AttributeBinding &row : m_mapping.bindings) {
        const AttributeBinding *in = findBinding(bindings, row.targetKey);
        const AttributeBinding *p = in ? nullptr : findBinding(start, row.targetKey);
        row.sourceField.clear();
        row.defaultValue = in ? in->defaultValue : p ? p->defaultValue : QVariant();
        row.derive = in ? in->derive : p ? p->derive : false;
        if (in && !in->sourceField.isEmpty()) {
            if (m_sourceFields.contains(in->sourceField))
                row.sourceField = in->sourceField;
            else if (droppedOut)
                *droppedOut << in->sourceField;
        }
    }
    endResetModel();
    emit mappingEdited();
}

/*! \p s lowercased with everything but letters and digits removed, so "Cross_section_Shape"
 *  (a GIS export's field) matches the label "Cross-Section Shape". */
static QString matchKey(const QString &s)
{
    QString out;
    out.reserve(s.size());
    for (const QChar c : s)
        if (c.isLetterOrNumber())
            out.append(c.toLower());
    return out;
}

int ImportMappingModel::autoMatch()
{
    int matched = 0;
    for (int r = 0; r < m_mapping.bindings.size(); ++r) {
        AttributeBinding &b = m_mapping.bindings[r];
        if (!b.sourceField.isEmpty())
            continue;
        const TargetAttribute &ta = m_attributes.at(r);
        const QString key = matchKey(ta.key), label = matchKey(ta.label);
        for (const QString &f : m_sourceFields) {
            const QString field = matchKey(f);
            const bool hit =
                (!field.isEmpty() && (field == key || field == label)) ||
                (ta.key == QLatin1String("name") &&
                 (QString::compare(f, QLatin1String("id"), Qt::CaseInsensitive) == 0 ||
                  QString::compare(f, QLatin1String("name"), Qt::CaseInsensitive) == 0));
            if (hit) {
                b.sourceField = f;
                ++matched;
                const QModelIndex i = index(r, SourceCol);
                emit dataChanged(i, i);
                break;
            }
        }
    }
    if (matched)
        emit mappingEdited();
    return matched;
}

QString ImportMappingModel::validationError() const
{
    const QVariantMap defaults = defaultValues();
    for (int r = 0; r < m_attributes.size(); ++r) {
        const TargetAttribute &ta = m_attributes.at(r);
        if (!ta.required || ta.refKind >= 0)
            continue;
        if (!ta.whenKey.isEmpty()) {
            const AttributeBinding *control = m_mapping.binding(ta.whenKey);
            if (control && !control->sourceField.isEmpty())
                continue; // varies per feature: the planner checks each one
            if (!ImportTargetRegistry::applies(ta, defaults))
                continue;
        }
        const AttributeBinding *b = m_mapping.binding(ta.key);
        // The unique identifier must come from a column (a constant
        // default would collide on every feature after the first).
        if (ta.key == QLatin1String("name")) {
            if (!b || b->sourceField.isEmpty())
                return tr("Map a source column to \"%1\" — every imported "
                          "object needs a unique identifier.")
                    .arg(ta.label);
        } else if (!b || !b->isBound()) {
            return tr("Required attribute \"%1\" is not mapped.").arg(ta.label);
        }
    }

    // Fields-only endpoint strategy needs at least the two columns.
    if (ImportTargetRegistry::isLinkKind(m_mapping.kind) && m_mapping.endpointsFromFields &&
        !m_mapping.endpointsSnap && !m_mapping.autoCreateJunctions) {
        const AttributeBinding *f = m_mapping.binding(QStringLiteral("fromNode"));
        const AttributeBinding *t = m_mapping.binding(QStringLiteral("toNode"));
        if (!f || f->sourceField.isEmpty() || !t || t->sourceField.isEmpty())
            return tr("\"Use attribute columns\" is the only endpoint "
                      "strategy enabled — map both From Node and To Node "
                      "columns.");
    }
    return {};
}

int ImportMappingModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_attributes.size();
}

int ImportMappingModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColCount;
}

void ImportMappingModel::setTerrainName(const QString &name)
{
    if (m_terrainName == name)
        return;
    m_terrainName = name;
    if (!m_attributes.isEmpty())
        emit dataChanged(index(0, 0), index(m_attributes.size() - 1, ColCount - 1));
}

std::optional<openswmmvis::ColumnSpec> ImportMappingModel::defaultSpec(int row) const
{
    return row >= 0 && row < m_specs.size() ? m_specs.at(row) : std::nullopt;
}

QString ImportMappingModel::autoLabel(int row) const
{
    if (row < 0 || row >= m_attributes.size())
        return {};
    const Derivation d = m_attributes.at(row).derive;
    if (d == Derivation::GeometryLength)
        return tr("(Auto: from geometry)");
    if (!ImportTargetRegistry::isTerrainDerivation(d))
        return {};
    return m_terrainName.isEmpty() ? tr("(Auto: from terrain)")
                                   : tr("(Auto: terrain \"%1\")").arg(m_terrainName);
}

QVariantMap ImportMappingModel::defaultValues() const
{
    QVariantMap defaults;
    for (const TargetAttribute &ta : m_attributes) {
        const AttributeBinding *b = m_mapping.binding(ta.key);
        if (!b || !b->sourceField.isEmpty() || !b->defaultValue.isValid())
            continue;
        bool ok = true;
        const QVariant v = coerceValue(b->defaultValue, ta, &ok);
        if (ok && v.isValid())
            defaults.insert(ta.key, v);
    }
    return defaults;
}

bool ImportMappingModel::rowApplies(const TargetAttribute &ta, const QVariantMap &defaults) const
{
    if (ta.whenKey.isEmpty())
        return true;
    const AttributeBinding *control = m_mapping.binding(ta.whenKey);
    if (control && !control->sourceField.isEmpty())
        return true; // varies per feature
    return ImportTargetRegistry::applies(ta, defaults);
}

QString ImportMappingModel::targetText(int row, const QVariantMap &defaults) const
{
    const TargetAttribute &ta = m_attributes.at(row);
    QString text = ta.label;

    // Geometry rows say what the default shape makes of them, as the property grid does.
    static const QStringList kGeoms = {QStringLiteral("geom1"), QStringLiteral("geom2"),
                                       QStringLiteral("geom3"), QStringLiteral("geom4")};
    const int ordinal = kGeoms.indexOf(ta.key) + 1;
    if (ordinal > 0) {
        int shape = -1;
        if (m_mapping.kind == TargetKind::Weir) {
            if (defaults.contains(QStringLiteral("weirType")))
                shape =
                    openswmmvis::weirXsectShape(defaults.value(QStringLiteral("weirType")).toInt());
        } else if (defaults.contains(QStringLiteral("xsectShape"))) {
            shape = defaults.value(QStringLiteral("xsectShape")).toInt();
        }
        const QString meaning =
            shape >= 0 ? openswmmvis::xsectGeomLabel(shape, ordinal) : QString();
        if (!meaning.isEmpty())
            text = tr("Geom%1: %2").arg(ordinal).arg(meaning);
    }

    if (const auto &spec = m_specs.at(row); spec && spec->editor != EditorKind::Enum) {
        const QString unit = openswmmvis::columnUnitLabel(spec->unit);
        if (!unit.isEmpty())
            text += QStringLiteral(" (%1)").arg(unit);
    }
    return ta.required ? tr("%1 •").arg(text) : text;
}

QString ImportMappingModel::defaultText(int row) const
{
    const TargetAttribute &ta = m_attributes.at(row);
    const AttributeBinding *b = m_mapping.binding(ta.key);
    if (!b || !b->defaultValue.isValid())
        return {};
    if (ta.refKind == kRefPumpCurve && b->defaultValue.toString() == QLatin1String("*"))
        return tr("* (ideal pump)");
    bool ok = true;
    const QVariant v = coerceValue(b->defaultValue, ta, &ok);
    if (!ok || !v.isValid())
        return b->defaultValue.toString();
    const std::optional<ColumnSpec> &spec = m_specs.at(row);
    if (spec && spec->editor == EditorKind::Enum) {
        for (const QVariant &pair : spec->enumValues) {
            const QVariantList p = pair.toList();
            if (p.size() == 2 && p.at(1).toInt() == v.toInt())
                return p.at(0).toString();
        }
        return choiceLabel(ta, v.toInt());
    }
    if (spec && spec->editor == EditorKind::Numeric) {
        const QString unit = openswmmvis::columnUnitLabel(spec->unit);
        const QString number = QLocale().toString(v.toDouble(), 'f', spec->decimals);
        return unit.isEmpty() ? number : QStringLiteral("%1 %2").arg(number, unit);
    }
    return v.toString();
}

QVariant ImportMappingModel::data(const QModelIndex &idx, int role) const
{
    if (!idx.isValid() || idx.row() >= m_attributes.size())
        return {};
    const int row = idx.row();
    const TargetAttribute &ta = m_attributes.at(row);
    const AttributeBinding *b = m_mapping.binding(ta.key);
    const bool mapped = b && !b->sourceField.isEmpty();
    const bool derived = b && b->derive && ta.derive != Derivation::None;

    switch (role) {
    case Qt::DisplayRole:
    case Qt::EditRole:
        switch (idx.column()) {
        case TargetCol:
            return targetText(row, defaultValues());
        case SourceCol:
            if (mapped)
                return b->sourceField;
            if (derived)
                return autoLabel(row);
            return b && b->defaultValue.isValid() ? tr("(Default value)") : tr("(not mapped)");
        case DefaultCol:
            if (role == Qt::EditRole)
                return b ? b->defaultValue : QVariant();
            return defaultText(row);
        }
        break;

    case DeriveRole:
        return derived;

    case Qt::FontRole:
        if (idx.column() == TargetCol && ta.required && rowApplies(ta, defaultValues())) {
            QFont f;
            f.setBold(true);
            return f;
        }
        break;

    case Qt::ForegroundRole:
        // A row the default type / shape leaves unused is shown but grayed, like the property
        // grid's inactive rows.
        if (!rowApplies(ta, defaultValues()))
            return QApplication::palette().color(QPalette::Disabled, QPalette::Text);
        break;

    case Qt::ToolTipRole: {
        QStringList tips;
        if (idx.column() == TargetCol) {
            if (!ta.whenKey.isEmpty()) {
                const TargetAttribute control =
                    ImportTargetRegistry::attribute(m_mapping.kind, ta.whenKey);
                QStringList codes;
                for (const int c : ta.whenCodes)
                    codes << choiceLabel(control, c);
                tips << tr("Used only when %1 is %2.")
                            .arg(control.label, codes.join(QStringLiteral(", ")));
            }
            if (ta.key == QLatin1String("outfallStage"))
                tips << tr("Writing a fixed stage switches the outfall "
                           "type to FIXED (engine invariant).");
            if (ta.refKind >= 0)
                tips << tr("The name of a curve or time series of the project.");
            else if (ta.enumChoices.isEmpty())
                tips << tr("Values are written in the project's unit system.");
            if (ta.required)
                tips << tr("SWMM requires this value for a new object.");
        } else if (idx.column() == SourceCol || idx.column() == DefaultCol) {
            if (ta.derive == Derivation::GeometryLength)
                tips << tr("Auto: the length of the drawn link, from its from-node through its "
                           "vertices to its to-node, as the map measures it.");
            else if (ImportTargetRegistry::isTerrainDerivation(ta.derive))
                tips << tr("Auto: from the active terrain with the Terrain toolbar's vertical "
                           "factor and offsets, as the Add Node and Add Link tools use them.");
            if (derived)
                tips << tr("The Default Value is used where the value cannot be computed.");
            if (mapped)
                tips << tr("Blank cells use %1.")
                            .arg(derived ? tr("the computed value, then the Default Value")
                                         : tr("the Default Value"));
            if (idx.column() == DefaultCol && ta.refKind == kRefPumpCurve)
                tips << tr("No curve (or \"*\") is the ideal pump.");
        }
        if (!tips.isEmpty())
            return tips.join(QLatin1Char('\n'));
        break;
    }

    default:
        break;
    }
    return {};
}

QVariant ImportMappingModel::headerData(int section, Qt::Orientation o, int role) const
{
    if (o != Qt::Horizontal || role != Qt::DisplayRole)
        return QAbstractTableModel::headerData(section, o, role);
    switch (section) {
    case TargetCol:
        return tr("Target Attribute");
    case SourceCol:
        return tr("Source Column");
    case DefaultCol:
        return tr("Default Value");
    }
    return {};
}

Qt::ItemFlags ImportMappingModel::flags(const QModelIndex &idx) const
{
    Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    if (idx.column() == SourceCol || idx.column() == DefaultCol)
        f |= Qt::ItemIsEditable;
    return f;
}

bool ImportMappingModel::setData(const QModelIndex &idx, const QVariant &value, int role)
{
    if ((role != Qt::EditRole && role != DeriveRole) || !idx.isValid() ||
        idx.row() >= m_attributes.size())
        return false;

    const TargetAttribute &ta = m_attributes.at(idx.row());
    AttributeBinding &b = m_mapping.ensureBinding(ta.key);

    if (role == DeriveRole) {
        if (idx.column() != SourceCol || (value.toBool() && ta.derive == Derivation::None))
            return false;
        b.derive = value.toBool();
        if (b.derive)
            b.sourceField.clear();
    } else if (idx.column() == SourceCol) {
        QString field = value.toString();
        if (field == tr("(not mapped)") || field == tr("(Default value)"))
            field.clear();
        if (!field.isEmpty() && !m_sourceFields.contains(field))
            return false;
        if (field.isEmpty())
            b.derive = false; // "(Default value)": the column and the computed value are off
        else if (b.sourceField == field)
            return true;
        b.sourceField = field;
    } else if (idx.column() == DefaultCol) {
        // Typed like the property grid: a number, an enum code or label, or a name.
        const bool blank =
            !value.isValid() || value.isNull() ||
            (value.typeId() == QMetaType::QString && value.toString().trimmed().isEmpty());
        if (blank) {
            b.defaultValue = QVariant();
        } else {
            bool ok = true;
            const QVariant v = coerceValue(value, ta, &ok);
            if (!ok)
                return false;
            b.defaultValue = v;
        }
    } else {
        return false;
    }

    // A default or a type can change other rows' labels, graying and bold.
    emit dataChanged(index(0, 0), index(m_attributes.size() - 1, ColCount - 1));
    emit mappingEdited();
    return true;
}

// ===========================================================================
// SourceFieldDelegate
// ===========================================================================

SourceFieldDelegate::SourceFieldDelegate(ImportMappingModel *model, QObject *parent)
    : QStyledItemDelegate(parent), m_model(model)
{
}

QWidget *SourceFieldDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem &,
                                           const QModelIndex &idx) const
{
    auto *combo = new QComboBox(parent);
    combo->addItem(tr("(Default value)"));
    combo->setItemData(0, tr("Write the Default Value (blank: the object's creation default)."),
                       Qt::ToolTipRole);
    if (m_model) {
        const QString autoText = m_model->autoLabel(idx.row());
        if (!autoText.isEmpty())
            combo->addItem(autoText, QStringLiteral("auto"));
        combo->addItems(m_model->sourceFields());
    }
    return combo;
}

void SourceFieldDelegate::setEditorData(QWidget *editor, const QModelIndex &idx) const
{
    auto *combo = qobject_cast<QComboBox *>(editor);
    if (!combo)
        return;
    const QString current = idx.data(Qt::EditRole).toString();
    int i = -1;
    if (idx.data(ImportMappingModel::DeriveRole).toBool() &&
        (!m_model || !m_model->sourceFields().contains(current)))
        i = combo->findData(QStringLiteral("auto"));
    else
        i = combo->findText(current);
    combo->setCurrentIndex(i >= 0 ? i : 0);
}

void SourceFieldDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                       const QModelIndex &idx) const
{
    auto *combo = qobject_cast<QComboBox *>(editor);
    if (!combo || !model)
        return;
    if (combo->currentData().toString() == QLatin1String("auto"))
        model->setData(idx, true, ImportMappingModel::DeriveRole);
    else
        model->setData(idx, combo->currentIndex() == 0 ? QString() : combo->currentText(),
                       Qt::EditRole);
}

// ===========================================================================
// DefaultValueDelegate
// ===========================================================================

DefaultValueDelegate::DefaultValueDelegate(ImportMappingModel *model, SWMMModelLayer *layer,
                                           QObject *parent)
    : QStyledItemDelegate(parent), m_model(model), m_layer(layer)
{
    // Rows change with the kind: drop the row delegates (later, an editor may still be open).
    if (m_model)
        connect(m_model, &QAbstractItemModel::modelReset, this, [this]() {
            for (QStyledItemDelegate *d : std::as_const(m_rows))
                if (d)
                    d->deleteLater();
            m_rows.clear();
        });
}

QStyledItemDelegate *DefaultValueDelegate::rowDelegate(int row) const
{
    if (!m_model)
        return nullptr;
    const auto it = m_rows.constFind(row);
    if (it != m_rows.constEnd())
        return it.value();
    QStyledItemDelegate *d = nullptr;
    if (const std::optional<openswmmvis::ColumnSpec> spec = m_model->defaultSpec(row))
        d = openswmmvis::createAttributeDelegate(*spec, const_cast<DefaultValueDelegate *>(this));
    m_rows.insert(row, d);
    return d;
}

QWidget *DefaultValueDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem &opt,
                                            const QModelIndex &idx) const
{
    if (!m_model || idx.row() >= m_model->attributes().size())
        return nullptr;
    if (m_model->attributes().at(idx.row()).refKind >= 0)
        return new DataObjectPickerEditor(parent);
    if (QStyledItemDelegate *d = rowDelegate(idx.row()))
        return d->createEditor(parent, opt, idx);
    return new QLineEdit(parent);
}

void DefaultValueDelegate::setEditorData(QWidget *editor, const QModelIndex &idx) const
{
    if (auto *picker = qobject_cast<DataObjectPickerEditor *>(editor)) {
        DataObjectRef ref;
        ref.layer = m_layer;
        ref.engine = m_layer ? m_layer->engine() : nullptr;
        ref.kind = static_cast<DataObjectRef::Kind>(m_model->attributes().at(idx.row()).refKind);
        const QString name = idx.data(Qt::EditRole).toString();
        ref.currentName = name == QLatin1String("*") ? QString() : name;
        picker->setValue(ref);
        return;
    }
    if (QStyledItemDelegate *d = rowDelegate(idx.row()))
        d->setEditorData(editor, idx);
    else if (auto *line = qobject_cast<QLineEdit *>(editor))
        line->setText(idx.data(Qt::EditRole).toString());
}

void DefaultValueDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                        const QModelIndex &idx) const
{
    if (auto *picker = qobject_cast<DataObjectPickerEditor *>(editor)) {
        model->setData(idx, picker->value().currentName, Qt::EditRole);
        return;
    }
    if (QStyledItemDelegate *d = rowDelegate(idx.row())) {
        d->setModelData(editor, model, idx);
        return;
    }
    if (auto *line = qobject_cast<QLineEdit *>(editor))
        model->setData(idx, line->text(), Qt::EditRole);
}

void DefaultValueDelegate::updateEditorGeometry(QWidget *editor, const QStyleOptionViewItem &opt,
                                                const QModelIndex &idx) const
{
    if (QStyledItemDelegate *d = rowDelegate(idx.row()))
        d->updateEditorGeometry(editor, opt, idx);
    else
        QStyledItemDelegate::updateEditorGeometry(editor, opt, idx);
}

} // namespace openswmmvis::import
