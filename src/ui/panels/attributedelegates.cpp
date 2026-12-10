#include "ui/properties/datarecordsref.h"
/**
 * @file      attributedelegates.cpp
 * @brief     Shared edit delegates used by both the Attribute Table (Slice Z.1) and the Property
 *            Browser (Slice AG.3, future).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/panels/attributedelegates.h"
#include "ui/properties/usageeditbutton.h"

#include "ui/properties/linkcompoundeditbutton.h"
#include "ui/properties/linkcompoundeditref.h"
#include "ui/properties/nodecompoundeditbutton.h"
#include "ui/properties/nodecompoundeditref.h"
// ATTRIBUTE_EDITOR_WIRING follow-up (2026-06-04) — the same Compound
// delegate also serves DataObjectRef cells (pump curve picker) and
// UserFlagsEditRef cells (per-object User Flags), reusing the exact
// editor widgets the Property Browser registers for those metatypes.
#include "ui/properties/dataobjectpickereditor.h"
#include "ui/properties/dataobjectref.h"
#include "ui/properties/rainintervalref.h" // DA.2 parity — H:MM presets/helpers
#include "ui/properties/userflagseditbutton.h"
#include "ui/properties/subcatchcompoundeditbutton.h"
#include "ui/properties/subcatchcompoundeditref.h"
#include "ui/properties/userflagseditref.h"
#include "ui/dialogs/culvertcodedialog.h"
#include "ui/properties/culvertcodes.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QStandardItemModel>
#include "ui/properties/linkendpointcombobox.h"
#include "ui/panels/swmmattributetablemodel.h"
#include <QDoubleSpinBox>
#include <QFileDialog>
#include "ui/util/fileopendialog.h"
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QSpinBox>
#include <QSignalBlocker>
#include <QToolButton>

namespace openswmmvis
{

void editClickedMeshField(QAbstractItemView *view, const QModelIndex &index)
{
    if (QApplication::keyboardModifiers() != Qt::NoModifier ||
        !(index.flags() & Qt::ItemIsEditable))
        return;
    if (!view->indexWidget(index))
        view->edit(index);
    QWidget *editor = view->indexWidget(index);
    auto *combo = qobject_cast<QComboBox *>(editor);
    if (auto *picker = qobject_cast<DataObjectPickerEditor *>(editor))
        combo = picker->findChild<QComboBox *>();
    if (combo) {
        // Finish the edit on a user choice so dependent fields become editable immediately.
        QObject::connect(combo, &QComboBox::activated, view, qOverload<>(&QWidget::setFocus),
                         Qt::UniqueConnection);
        combo->showPopup();
    }
}

QStyledItemDelegate *createAttributeDelegate(const ColumnSpec &spec, QObject *parent)
{
    switch (spec.editor) {
    case EditorKind::Numeric:
        return new NumericDelegate(parent, spec.minValue, spec.maxValue, spec.decimals,
                                   columnStep(spec));
    case EditorKind::Integer:
        return new IntegerDelegate(parent, int(spec.minValue), int(spec.maxValue));
    case EditorKind::Enum:
        if (spec.setter == QLatin1String("link_culvert_code"))
            return new CulvertCodeDelegate(parent);
        return new EnumDelegate(parent, spec.enumValues);
    case EditorKind::LinkEndpoint:
        return new LinkEndpointDelegate(parent);
    case EditorKind::Interval:
        return new IntervalDelegate(parent);
    case EditorKind::FileBrowse:
        return new FileBrowseDelegate(parent, spec.fileFilter);
    case EditorKind::FileColumn:
        return new FileColumnDelegate(parent, kFileColumnOptionsRole);
    case EditorKind::Compound:
        return new CompoundEditDelegate(parent);
    default:
        return nullptr;
    }
}

// ---------------------------------------------------------------------------
// NumericDelegate
// ---------------------------------------------------------------------------

NumericDelegate::NumericDelegate(QObject *parent, double minimum, double maximum, int decimals,
                                 double step)
    : QStyledItemDelegate(parent), m_min(minimum), m_max(maximum), m_decimals(decimals),
      m_step(step)
{
}

QWidget *NumericDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem & /*opt*/,
                                       const QModelIndex & /*index*/) const
{
    auto *spin = new QDoubleSpinBox(parent);
    spin->setDecimals(m_decimals);
    spin->setRange(m_min, m_max);
    spin->setSingleStep(m_step > 0.0 ? m_step : std::pow(10.0, -m_decimals + 1));
    spin->setKeyboardTracking(false);
    QObject::connect(spin, &QDoubleSpinBox::valueChanged, spin,
                     [spin] { spin->setProperty("attributeValueEdited", true); });
    if (auto *line = spin->findChild<QLineEdit *>())
        QObject::connect(line, &QLineEdit::textEdited, spin,
                         [spin] { spin->setProperty("attributeValueEdited", true); });
    return spin;
}

void NumericDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const
{
    auto *spin = qobject_cast<QDoubleSpinBox *>(editor);
    if (!spin)
        return;
    bool ok = false;
    const double v = index.data(Qt::EditRole).toDouble(&ok);
    const QSignalBlocker blocker(spin);
    spin->setValue(ok ? v : 0.0);
    if (!ok)
        spin->clear();
    spin->setProperty("attributeValueEdited", false);
}

void NumericDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                   const QModelIndex &index) const
{
    auto *spin = qobject_cast<QDoubleSpinBox *>(editor);
    if (!spin)
        return;
    // Opening and leaving an editor must preserve both inherited values and
    // authored precision beyond the spin box's displayed decimals.
    if (!spin->property("attributeValueEdited").toBool())
        return;
    spin->interpretText(); // flush any pending typed value
    model->setData(index, spin->value(), Qt::EditRole);
}

// ---------------------------------------------------------------------------
// IntegerDelegate
// ---------------------------------------------------------------------------

IntegerDelegate::IntegerDelegate(QObject *parent, int minimum, int maximum)
    : QStyledItemDelegate(parent), m_min(minimum), m_max(maximum)
{
}

QWidget *IntegerDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem & /*opt*/,
                                       const QModelIndex & /*index*/) const
{
    auto *spin = new QSpinBox(parent);
    spin->setRange(m_min, m_max);
    spin->setKeyboardTracking(false);
    QObject::connect(spin, &QSpinBox::valueChanged, spin,
                     [spin] { spin->setProperty("attributeValueEdited", true); });
    if (auto *line = spin->findChild<QLineEdit *>())
        QObject::connect(line, &QLineEdit::textEdited, spin,
                         [spin] { spin->setProperty("attributeValueEdited", true); });
    return spin;
}

void IntegerDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const
{
    auto *spin = qobject_cast<QSpinBox *>(editor);
    if (!spin)
        return;
    bool ok = false;
    const int v = index.data(Qt::EditRole).toInt(&ok);
    const QSignalBlocker blocker(spin);
    spin->setValue(ok ? v : 0);
    if (!ok)
        spin->clear();
    spin->setProperty("attributeValueWasNull", !ok);
    spin->setProperty("attributeValueEdited", false);
}

void IntegerDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                   const QModelIndex &index) const
{
    auto *spin = qobject_cast<QSpinBox *>(editor);
    if (!spin)
        return;
    if (spin->property("attributeValueWasNull").toBool() &&
        !spin->property("attributeValueEdited").toBool())
        return;
    spin->interpretText();
    model->setData(index, spin->value(), Qt::EditRole);
}

// ---------------------------------------------------------------------------
// EnumDelegate
// ---------------------------------------------------------------------------

QWidget *LinkEndpointDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem &,
                                            const QModelIndex &) const
{
    auto *editor = new LinkEndpointComboBox(parent);
    auto *self = const_cast<LinkEndpointDelegate *>(this);
    connect(editor, &LinkEndpointComboBox::valueChanged, self,
            [self, editor] { emit self->commitData(editor); });
    return editor;
}

void LinkEndpointDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const
{
    if (auto *combo = qobject_cast<LinkEndpointComboBox *>(editor))
        combo->setValue(index.data(kLinkEndpointRole).value<LinkEndpointRef>());
}

void LinkEndpointDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                        const QModelIndex &index) const
{
    if (auto *combo = qobject_cast<LinkEndpointComboBox *>(editor))
        model->setData(index, combo->value().nodeName, Qt::EditRole);
}

EnumDelegate::EnumDelegate(QObject *parent, QVariantList values)
    : QStyledItemDelegate(parent), m_values(std::move(values))
{
}

QWidget *EnumDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem & /*opt*/,
                                    const QModelIndex &index) const
{
    auto *combo = new QComboBox(parent);
    for (const QVariant &v : m_values) {
        const QVariantList pair = v.toList();
        if (pair.size() != 2)
            continue;
        combo->addItem(pair[0].toString(), pair[1]);
    }
    const auto disabled = index.data(kDisabledEnumValuesRole).toList();
    if (auto *items = qobject_cast<QStandardItemModel *>(combo->model()))
        for (int row = 0; row < combo->count(); ++row)
            if (disabled.contains(combo->itemData(row)))
                items->item(row)->setEnabled(false);
    auto *self = const_cast<EnumDelegate *>(this);
    connect(combo, &QComboBox::activated, self,
            [self, combo] { emit self->commitData(combo); });
    return combo;
}

void EnumDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const
{
    auto *combo = qobject_cast<QComboBox *>(editor);
    if (!combo)
        return;
    const QVariant data = index.data(Qt::EditRole);
    const int idx = combo->findData(data);
    combo->setCurrentIndex(idx >= 0 ? idx : 0);
}

void EnumDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                const QModelIndex &index) const
{
    auto *combo = qobject_cast<QComboBox *>(editor);
    if (!combo)
        return;
    model->setData(index, combo->currentData(), Qt::EditRole);
}

// ---------------------------------------------------------------------------
// CulvertCodeDelegate
// ---------------------------------------------------------------------------

CulvertCodeCellButton::CulvertCodeCellButton(QWidget *parent) : QPushButton(parent)
{
    connect(this, &QPushButton::clicked, this, &CulvertCodeCellButton::choose);
}

void CulvertCodeCellButton::setCell(int code, const QString &label, const QVariant &conduit)
{
    m_code = code;
    m_chosen = -1;
    m_conduit = conduit;
    setText(tr("%1 — Edit…").arg(label));
}

void CulvertCodeCellButton::choose()
{
    int code = m_code;
    {
        ui::CulvertCodeDialog dialog(m_code, m_conduit.value<ui::CulvertConduit>(), this);
        if (dialog.exec() != QDialog::Accepted)
            return;
        code = dialog.selectedCode();
    }
    if (code == m_code)
        return;
    m_chosen = code;
    setText(tr("%1 — Edit…").arg(culvertCodeLabel(code)));
    emit chosen();
}

QWidget *CulvertCodeDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem & /*opt*/,
                                           const QModelIndex & /*index*/) const
{
    auto *button = new CulvertCodeCellButton(parent);
    auto *self = const_cast<CulvertCodeDelegate *>(this);
    connect(button, &CulvertCodeCellButton::chosen, self, [self, button] {
        emit self->commitData(button);
        emit self->closeEditor(button);
    });
    return button;
}

void CulvertCodeDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const
{
    if (auto *button = qobject_cast<CulvertCodeCellButton *>(editor)) {
        const QVariant code = index.data(Qt::EditRole);
        button->setCell(code.isValid() ? code.toInt() : -1, index.data(Qt::DisplayRole).toString(),
                        index.data(kCulvertConduitRole));
    }
}

void CulvertCodeDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                       const QModelIndex &index) const
{
    auto *button = qobject_cast<CulvertCodeCellButton *>(editor);
    if (button && button->chosenCode() >= 0)
        model->setData(index, button->chosenCode(), Qt::EditRole);
}

// ---------------------------------------------------------------------------
// IntervalDelegate
// ---------------------------------------------------------------------------

IntervalDelegate::IntervalDelegate(QObject *parent) : QStyledItemDelegate(parent) {}

QWidget *IntervalDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem & /*opt*/,
                                        const QModelIndex & /*index*/) const
{
    auto *combo = new QComboBox(parent);
    combo->setEditable(true); // legacy esComboEdit
    combo->setInsertPolicy(QComboBox::NoInsert);
    combo->addItems(rain_interval::presetsHMM());
    return combo;
}

void IntervalDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const
{
    auto *combo = qobject_cast<QComboBox *>(editor);
    if (!combo)
        return;
    combo->setCurrentText(index.data(Qt::EditRole).toString());
}

void IntervalDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                    const QModelIndex &index) const
{
    auto *combo = qobject_cast<QComboBox *>(editor);
    if (!combo)
        return;
    // The model's setter (gageIntervalSet) parses the H:MM clock string and
    // rejects malformed input, so we can hand it the raw text.
    model->setData(index, combo->currentText(), Qt::EditRole);
}

// ---------------------------------------------------------------------------
// CompoundEditDelegate
// ---------------------------------------------------------------------------

CompoundEditDelegate::CompoundEditDelegate(QObject *parent) : QStyledItemDelegate(parent) {}

QString CompoundEditDelegate::displayText(const QVariant &value, const QLocale & /*locale*/) const
{
    // §S.SC.1.c — Same delegate handles both node-side and link-side
    // compound cells. Dispatch on userType so each variant renders its
    // summary correctly without losing the "%1 — Edit…" affordance.
    if(value.userType()==qMetaTypeId<DataRecordsRef>())return tr("Edit keyed records…");
    if (value.userType() == qMetaTypeId<NodeCompoundEditRef>()) {
        const auto ref = value.value<NodeCompoundEditRef>();
        return ref.summary.isEmpty() ? tr("Edit…") : tr("%1 — Edit…").arg(ref.summary);
    }
    if (value.userType() == qMetaTypeId<LinkCompoundEditRef>()) {
        const auto ref = value.value<LinkCompoundEditRef>();
        return ref.summary.isEmpty() ? tr("Edit…") : tr("%1 — Edit…").arg(ref.summary);
    }
    if (value.userType() == qMetaTypeId<DataObjectRef>()) {
        const auto ref = value.value<DataObjectRef>();
        return ref.currentName.isEmpty() ? tr("(unassigned)") : ref.currentName;
    }
    if (value.userType() == qMetaTypeId<UserFlagsEditRef>()) {
        const auto ref = value.value<UserFlagsEditRef>();
        return ref.summary.isEmpty() ? tr("Edit…") : tr("%1 — Edit…").arg(ref.summary);
    }
    if (value.userType() == qMetaTypeId<SubcatchCompoundEditRef>()) {
        const auto ref = value.value<SubcatchCompoundEditRef>();
        return ref.summary.isEmpty() ? tr("Edit…") : tr("%1 — Edit…").arg(ref.summary);
    }
    if (value.userType() == qMetaTypeId<UsageEditRef>())
        return value.value<UsageEditRef>().summary;
    return value.toString();
}

QWidget *CompoundEditDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem & /*opt*/,
                                            const QModelIndex &index) const
{
    // §S.SC.1.c — The cell value's type drives which button widget
    // we build. The button's dialog is the source of truth for the
    // compound edit; the delegate only marshals values in/out.
    const QVariant v = index.data(Qt::EditRole);
    if(v.userType()==qMetaTypeId<DataRecordsRef>())return new DataRecordsButton(parent);
    if (v.userType() == qMetaTypeId<UsageEditRef>())
        return new UsageEditButton(parent);
    if (v.userType() == qMetaTypeId<LinkCompoundEditRef>())
        return new LinkCompoundEditButton(parent);
    if (v.userType() == qMetaTypeId<DataObjectRef>()) {
        auto *picker = new DataObjectPickerEditor(parent);
        auto *self = const_cast<CompoundEditDelegate *>(this);
        connect(picker, &DataObjectPickerEditor::valueChanged, self,
                [self, picker] { emit self->commitData(picker); });
        return picker;
    }
    if (v.userType() == qMetaTypeId<UserFlagsEditRef>())
        return new UserFlagsEditButton(parent);
    if (v.userType() == qMetaTypeId<SubcatchCompoundEditRef>())
        return new SubcatchCompoundEditButton(parent);
    return new NodeCompoundEditButton(parent);
}

void CompoundEditDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const
{
    const QVariant v = index.data(Qt::EditRole);
    if(auto *button=dynamic_cast<DataRecordsButton *>(editor)){button->setValue(v.value<DataRecordsRef>());return;}
    if (auto *button = qobject_cast<UsageEditButton *>(editor)) {
        button->setValue(v.value<UsageEditRef>());
        return;
    }
    if (auto *nb = qobject_cast<NodeCompoundEditButton *>(editor)) {
        if (v.userType() == qMetaTypeId<NodeCompoundEditRef>())
            nb->setValue(v.value<NodeCompoundEditRef>());
        return;
    }
    if (auto *lb = qobject_cast<LinkCompoundEditButton *>(editor)) {
        if (v.userType() == qMetaTypeId<LinkCompoundEditRef>())
            lb->setValue(v.value<LinkCompoundEditRef>());
        return;
    }
    if (auto *pe = qobject_cast<DataObjectPickerEditor *>(editor)) {
        if (v.userType() == qMetaTypeId<DataObjectRef>())
            pe->setValue(v.value<DataObjectRef>());
        return;
    }
    if (auto *fb = qobject_cast<UserFlagsEditButton *>(editor)) {
        if (v.userType() == qMetaTypeId<UserFlagsEditRef>())
            fb->setValue(v.value<UserFlagsEditRef>());
        return;
    }
    if (auto *sb = qobject_cast<SubcatchCompoundEditButton *>(editor)) {
        if (v.userType() == qMetaTypeId<SubcatchCompoundEditRef>())
            sb->setValue(v.value<SubcatchCompoundEditRef>());
        return;
    }
}

void CompoundEditDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                        const QModelIndex &index) const
{
    if(dynamic_cast<DataRecordsButton *>(editor))return;
    if (auto *button = qobject_cast<UsageEditButton *>(editor)) {
        model->setData(index, QVariant::fromValue(button->value()), Qt::EditRole);
        return;
    }
    // After the dialog closes, the button holds a refreshed ref with
    // an updated summary. The model's commitValueDirect() path uses
    // this only as a trigger to invalidate the row cache + emit
    // objectEdited; the actual engine writes happened inside the
    // dialog as the user committed each entry.
    if (auto *nb = qobject_cast<NodeCompoundEditButton *>(editor)) {
        model->setData(index, QVariant::fromValue(nb->value()), Qt::EditRole);
        return;
    }
    if (auto *lb = qobject_cast<LinkCompoundEditButton *>(editor)) {
        model->setData(index, QVariant::fromValue(lb->value()), Qt::EditRole);
        return;
    }
    // DataObjectRef (pump curve) is the exception: the picker carries
    // no setter callback, so this setData round-trip is what triggers
    // the engine write in commitValueDirect.
    if (auto *pe = qobject_cast<DataObjectPickerEditor *>(editor)) {
        model->setData(index, QVariant::fromValue(pe->value()), Qt::EditRole);
        return;
    }
    if (auto *fb = qobject_cast<UserFlagsEditButton *>(editor)) {
        model->setData(index, QVariant::fromValue(fb->value()), Qt::EditRole);
        return;
    }
    if (auto *sb = qobject_cast<SubcatchCompoundEditButton *>(editor)) {
        model->setData(index, QVariant::fromValue(sb->value()), Qt::EditRole);
        return;
    }
}

QVariantList EnumDelegate::makePairs(const QStringList &labels, const QVariantList &data)
{
    QVariantList out;
    const int n = std::min(labels.size(), data.size());
    for (int i = 0; i < n; ++i) {
        QVariantList pair;
        pair << labels[i] << data[i];
        out << QVariant(pair);
    }
    return out;
}

// ---------------------------------------------------------------------------
// FileBrowseDelegate (multi-column series files, spec §4 task 4)
// ---------------------------------------------------------------------------

namespace
{

/*! Composite editor: line edit (the committed value) + "…" browse button.
 *  Plain QWidget — no signals of its own, so no Q_OBJECT/moc needed. The
 *  file dialog is application-modal; Qt's item-delegate event filter keeps
 *  the editor alive while a modal child is open, so browsing does not
 *  trigger a premature commit. */
class FileBrowseEditor : public QWidget
{
public:
    /**
     * @param[in] parent Optional QWidget owner, caller/view manages editor lifetime.
     * @param[in] nameFilter Copied into click callback, passed unchanged to FileOpenDialog.
     * @brief Create owned line/browse layout and line focus proxy.
     * @note Browse synchronously opens persistent classified file chooser, starting at absolute
     *   directory of trimmed current path or default. Nonempty selection sets line text only;
     *   cancel preserves. No validation/opening file/model write, modal callback requires editor
     *   lifetime preserved by host delegate flow.
     */
    FileBrowseEditor(QWidget *parent, const QString &nameFilter)
        : QWidget(parent), m_edit(new QLineEdit(this))
    {
        setProperty("attributeFileBrowse", true);
        auto *lay = new QHBoxLayout(this);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(0);
        lay->addWidget(m_edit, /*stretch=*/1);
        auto *browse = new QToolButton(this);
        browse->setText(QStringLiteral("…"));
        browse->setToolTip(QObject::tr("Browse…"));
        lay->addWidget(browse);
        setFocusProxy(m_edit);
        QObject::connect(browse, &QToolButton::clicked, m_edit, [this, nameFilter]() {
            const QString start = m_edit->text().trimmed();
            const QString path = openswmmvis::ui::FileOpenDialog::getOpenFileName(
                openswmmvis::ui::FileOpenDialog::typeForFilter(nameFilter), window(),
                QObject::tr("Choose data file"),
                start.isEmpty() ? QString() : QFileInfo(start).absolutePath(), nameFilter);
            if (!path.isEmpty()) {
                m_edit->setText(path);
                m_edit->setModified(true);
                QMetaObject::invokeMethod(m_edit, "editingFinished");
            }
        });
    }

    /**
     * @return Borrowed composite-owned line edit storing eventual committed path. No ownership
     *   transfer or synchronization.
     */
    QLineEdit *lineEdit() const { return m_edit; }

private:
    QLineEdit *m_edit;
};

} // anonymous

FileBrowseDelegate::FileBrowseDelegate(QObject *parent, QString nameFilter)
    : QStyledItemDelegate(parent), m_nameFilter(std::move(nameFilter))
{
}

QWidget *FileBrowseDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem & /*opt*/,
                                          const QModelIndex & /*index*/) const
{
    auto *editor = new FileBrowseEditor(parent, m_nameFilter);
    auto *self = const_cast<FileBrowseDelegate *>(this);
    connect(editor->lineEdit(), &QLineEdit::editingFinished, self, [self, editor] {
        if (editor->lineEdit()->isModified()) emit self->commitData(editor);
    });
    return editor;
}

void FileBrowseDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const
{
    if (auto *fb = static_cast<FileBrowseEditor *>(editor)) {
        fb->lineEdit()->setText(index.data(Qt::EditRole).toString());
        fb->lineEdit()->setModified(false);
    }
}

void FileBrowseDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                      const QModelIndex &index) const
{
    if (auto *fb = static_cast<FileBrowseEditor *>(editor))
        if (fb->lineEdit()->isModified() && model->setData(index, fb->lineEdit()->text().trimmed(), Qt::EditRole))
            fb->lineEdit()->setModified(false);
}

// ---------------------------------------------------------------------------
// FileColumnDelegate (multi-column series files, spec §4 task 4)
// ---------------------------------------------------------------------------

FileColumnDelegate::FileColumnDelegate(QObject *parent, int optionsRole)
    : QStyledItemDelegate(parent), m_optionsRole(optionsRole)
{
}

QWidget *FileColumnDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem & /*opt*/,
                                          const QModelIndex &index) const
{
    auto *combo = new QComboBox(parent);
    combo->setEditable(true); // typable when the file is unreadable
    combo->setInsertPolicy(QComboBox::NoInsert);
    combo->addItems(index.data(m_optionsRole).toStringList());
    auto *self = const_cast<FileColumnDelegate *>(this);
    connect(combo, &QComboBox::activated, self, [self, combo] { emit self->commitData(combo); });
    connect(combo->lineEdit(), &QLineEdit::editingFinished, self, [self, combo] {
        if (combo->lineEdit()->isModified()) emit self->commitData(combo);
    });
    return combo;
}

void FileColumnDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const
{
    auto *combo = qobject_cast<QComboBox *>(editor);
    if (!combo)
        return;
    combo->setCurrentText(index.data(Qt::EditRole).toString());
    combo->lineEdit()->setModified(false);
}

void FileColumnDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                      const QModelIndex &index) const
{
    auto *combo = qobject_cast<QComboBox *>(editor);
    if (!combo)
        return;
    model->setData(index, combo->currentText().trimmed(), Qt::EditRole);
}

} // namespace openswmmvis
