/**
 * @file      numberformatpropertydelegate.cpp
 * @brief     Property-grid editors for number-format rows (format combo, digits spin box,
 *            editable printf combo).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/delegates/numberformatpropertydelegate.h"

#include "plot/numberformat.h"

#include <qpropertyitem.h>
#include <qvariantpropertyItem.h>

#include <QComboBox>
#include <QLineEdit>
#include <QMetaClassInfo>
#include <QSpinBox>

namespace openswmmvis::ui
{

using openswmmvis::plot::NumberFormatMode;

namespace
{

// The order the format combo lists them: General first, Custom last.
constexpr NumberFormatMode kModeOrder[] = {NumberFormatMode::General,
                                           NumberFormatMode::Decimals,
                                           NumberFormatMode::SignificantFigures,
                                           NumberFormatMode::Scientific,
                                           NumberFormatMode::Engineering,
                                           NumberFormatMode::Thousands,
                                           NumberFormatMode::Custom};

/**
 * @brief The reflected property behind a value cell.
 * @param[in] index Model index from a QPropertyModel.
 * @return The property, or an invalid QMetaProperty for other cells.
 */
QMetaProperty propertyOf(const QModelIndex &index)
{
    if (!index.isValid() || index.column() != 1)
        return {};
    auto *item =
        qobject_cast<QVariantPropertyItem *>(static_cast<QPropertyItem *>(index.internalPointer()));
    return item ? item->metaProperty() : QMetaProperty();
}

/**
 * @brief Whether the class info \a key of \a meta lists \a name.
 * @param[in] meta Class declaring the property. @param[in] key Class-info key.
 * @param[in] name Property name.
 * @return True when the space-separated list holds the name.
 */
bool declares(const QMetaObject *meta, const char *key, const char *name)
{
    const int at = meta ? meta->indexOfClassInfo(key) : -1;
    if (at < 0)
        return false;
    const QByteArrayList names = QByteArray(meta->classInfo(at).value()).split(' ');
    return names.contains(QByteArray(name));
}

} // namespace

NumberFormatPropertyDelegate::NumberFormatPropertyDelegate(QObject *parent)
    : QPropertyItemDelegate(parent)
{
}

QString NumberFormatPropertyDelegate::modeLabel(int mode)
{
    switch (static_cast<NumberFormatMode>(mode)) {
    case NumberFormatMode::General:
        return tr("General (%g)");
    case NumberFormatMode::Decimals:
        return tr("Decimals");
    case NumberFormatMode::SignificantFigures:
        return tr("Significant figures");
    case NumberFormatMode::Scientific:
        return tr("Scientific");
    case NumberFormatMode::Engineering:
        return tr("Engineering");
    case NumberFormatMode::Thousands:
        return tr("Thousands separators");
    case NumberFormatMode::Custom:
        return tr("Custom");
    }
    return QString::number(mode);
}

QList<int> NumberFormatPropertyDelegate::modeOrder()
{
    QList<int> order;
    for (NumberFormatMode mode : kModeOrder)
        order << static_cast<int>(mode);
    return order;
}

NumberFormatPropertyDelegate::Row NumberFormatPropertyDelegate::rowOf(const QModelIndex &index)
{
    const QMetaProperty property = propertyOf(index);
    if (!property.isValid())
        return Row::Other;
    const QMetaObject *meta = property.enclosingMetaObject();
    if (property.isEnumType() && declares(meta, "numberFormatModes", property.name()))
        return Row::Mode;
    if (declares(meta, "numberFormatDigits", property.name()))
        return Row::Digits;
    if (declares(meta, "numberFormatSpecs", property.name()))
        return Row::Spec;
    return Row::Other;
}

QWidget *NumberFormatPropertyDelegate::createEditor(QWidget *parent,
                                                    const QStyleOptionViewItem &option,
                                                    const QModelIndex &index) const
{
    auto *self = const_cast<NumberFormatPropertyDelegate *>(this);
    switch (rowOf(index)) {
    case Row::Mode: {
        auto *combo = new QComboBox(parent);
        const QMetaEnum values = propertyOf(index).enumerator();
        for (NumberFormatMode mode : kModeOrder)
            if (values.valueToKey(static_cast<int>(mode)))
                combo->addItem(modeLabel(static_cast<int>(mode)), static_cast<int>(mode));
        // Live, like the stock enum editor: the chart follows the choice at once.
        connect(combo, &QComboBox::activated, self,
                [self, combo] { emit self->commitData(combo); });
        return combo;
    }
    case Row::Digits: {
        auto *spin = new QSpinBox(parent);
        spin->setRange(0, kMaxDigits);
        spin->setToolTip(tr("Digits after the point; significant figures for Significant "
                            "figures. General and Custom do not use it."));
        connect(spin, &QSpinBox::valueChanged, self, [self, spin] { emit self->commitData(spin); });
        return spin;
    }
    case Row::Spec: {
        auto *combo = new QComboBox(parent);
        combo->setEditable(true);
        combo->setInsertPolicy(QComboBox::NoInsert);
        combo->addItems(plot::standardFormatSpecs());
        combo->setToolTip(tr("printf format used when Number format is Custom, for example "
                             "%.2f or %.1f m. Text that is not one floating-point conversion "
                             "renders as %g."));
        connect(combo, &QComboBox::activated, self,
                [self, combo] { emit self->commitData(combo); });
        connect(combo->lineEdit(), &QLineEdit::editingFinished, self,
                [self, combo] { emit self->commitData(combo); });
        return combo;
    }
    case Row::Other:
        break;
    }
    return QPropertyItemDelegate::createEditor(parent, option, index);
}

void NumberFormatPropertyDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const
{
    switch (rowOf(index)) {
    case Row::Mode:
        if (auto *combo = qobject_cast<QComboBox *>(editor)) {
            const QSignalBlocker block(combo);
            combo->setCurrentIndex(combo->findData(index.data(Qt::EditRole).toInt()));
            return;
        }
        break;
    case Row::Digits:
        if (auto *spin = qobject_cast<QSpinBox *>(editor)) {
            const QSignalBlocker block(spin);
            spin->setValue(index.data(Qt::EditRole).toInt());
            return;
        }
        break;
    case Row::Spec:
        if (auto *combo = qobject_cast<QComboBox *>(editor)) {
            const QSignalBlocker block(combo);
            combo->setEditText(index.data(Qt::EditRole).toString());
            return;
        }
        break;
    case Row::Other:
        break;
    }
    QPropertyItemDelegate::setEditorData(editor, index);
}

void NumberFormatPropertyDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                                const QModelIndex &index) const
{
    switch (rowOf(index)) {
    case Row::Mode:
        if (auto *combo = qobject_cast<QComboBox *>(editor)) {
            model->setData(index, combo->currentData(), Qt::EditRole);
            return;
        }
        break;
    case Row::Digits:
        if (auto *spin = qobject_cast<QSpinBox *>(editor)) {
            model->setData(index, spin->value(), Qt::EditRole);
            return;
        }
        break;
    case Row::Spec:
        if (auto *combo = qobject_cast<QComboBox *>(editor)) {
            model->setData(index, combo->currentText().trimmed(), Qt::EditRole);
            return;
        }
        break;
    case Row::Other:
        break;
    }
    QPropertyItemDelegate::setModelData(editor, model, index);
}

void NumberFormatPropertyDelegate::initStyleOption(QStyleOptionViewItem *option,
                                                   const QModelIndex &index) const
{
    QPropertyItemDelegate::initStyleOption(option, index);
    if (rowOf(index) == Row::Mode)
        option->text = modeLabel(index.data(Qt::EditRole).toInt());
}

} // namespace openswmmvis::ui
