/**
 * @file      numberformatpropertydelegate.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Property-grid editors for number-format rows: the format in a combo, its digit
 *            count in a spin box and the custom printf spec in an editable combo.
 *
 * A reflected object names its number-format rows with class info, each value a
 * space-separated list of Q_PROPERTY names:
 *
 *     Q_CLASSINFO("numberFormatModes", "xLabelFormatMode yLabelFormatMode")
 *     Q_CLASSINFO("numberFormatDigits", "xLabelPrecision yLabelPrecision")
 *     Q_CLASSINFO("numberFormatSpecs", "xLabelFormat yLabelFormat")
 *
 * A mode property is an enum whose values mirror plot::NumberFormatMode. Every other row keeps
 * the stock QPropertyItemDelegate editor.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_DELEGATES_NUMBERFORMATPROPERTYDELEGATE_H
#define OPENSWMMVIS_UI_DELEGATES_NUMBERFORMATPROPERTYDELEGATE_H

#include <qpropertyitemdelegate.h>

namespace openswmmvis::ui
{

/*! \brief QPropertyItemDelegate with number-format editors for the rows an object declares. */
class NumberFormatPropertyDelegate : public QPropertyItemDelegate
{
    Q_OBJECT

public:
    /*! \brief Largest digit count the spin box offers. */
    static constexpr int kMaxDigits = 10;

    /*! \brief Create the delegate.
     *  @param[in] parent Optional QObject owner. */
    explicit NumberFormatPropertyDelegate(QObject *parent = nullptr);

    /*! \brief Readable name of a format, for example "General (%g)" or "Significant figures".
     *  @param[in] mode A plot::NumberFormatMode value.
     *  @return The label; an unknown value returns its number. */
    static QString modeLabel(int mode);

    /*! \brief The formats in the order the format combo lists them: General first, Custom last.
     *  @return plot::NumberFormatMode values. */
    static QList<int> modeOrder();

    /*! \brief A combo, spin box or editable combo for declared rows; the stock editor otherwise.
     *  @param[in] parent Editor parent. @param[in] option Cell style. @param[in] index Cell.
     *  @return New editor owned by \a parent. */
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &option,
                          const QModelIndex &index) const override;

    /*! \brief Load the cell's value into an editor from createEditor().
     *  @param[in] editor The editor. @param[in] index The cell. */
    void setEditorData(QWidget *editor, const QModelIndex &index) const override;

    /*! \brief Write the editor's value to the model (EditRole).
     *  @param[in] editor The editor. @param[in,out] model Property model. @param[in] index Cell. */
    void setModelData(QWidget *editor, QAbstractItemModel *model,
                      const QModelIndex &index) const override;

protected:
    /*! \brief Show a declared mode row's value by its readable name.
     *  @param[in,out] option Style option to fill. @param[in] index Cell. */
    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override;

private:
    enum class Row { Other, Mode, Digits, Spec };

    /*! \brief Which declared row the value cell \a index is, if any. */
    static Row rowOf(const QModelIndex &index);
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_DELEGATES_NUMBERFORMATPROPERTYDELEGATE_H
