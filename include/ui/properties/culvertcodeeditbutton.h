/**
 * @file      culvertcodeeditbutton.h
 * @brief     The conduit "Culvert Code" Property Browser cell: a "label — Edit…" button that opens
 *            the culvert code chooser.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Registered against the `CulvertCodeRef` metatype via
 * `QPropertyItemDelegate::registerCustomTypeEditorCreator`. The button opens CulvertCodeDialog on
 * the conduit's code with its barrel; OK with another code writes it immediately through
 * `SWMMModelLayer::applyLinkCulvertCode` (or the bare engine setter when no layer is bound, as in
 * tests), then emits `valueChanged()` so the delegate's setModelData round-trip refreshes the
 * row. Cancel writes nothing.
 * Workplan: workplans/CULVERT_CODE_EDITOR_2026-12-06.md
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef CULVERTCODEEDITBUTTON_H
#define CULVERTCODEEDITBUTTON_H

#include <QPointer>
#include <QWidget>

#include "ui/properties/culvertcoderef.h"

class QPushButton;

class CulvertCodeEditButton : public QWidget
{
    Q_OBJECT
    /*! USER true so QStyledItemDelegate uses this property for the
     *  setEditorData / setModelData round-trip. */
    Q_PROPERTY(CulvertCodeRef value READ value WRITE setValue USER true NOTIFY valueChanged)

public:
    /**
     * @brief Create the Culvert Code cell editor.
     * @param[in] parent Optional owning widget; construct and operate on the GUI thread.
     */
    explicit CulvertCodeEditButton(QWidget *parent = nullptr);

    /**
     * @brief Read the editor's current value for the delegate commit round trip.
     * @return Value copy; the engine and layer pointers stay borrowed.
     */
    [[nodiscard]] CulvertCodeRef value() const { return m_ref; }
    /**
     * @brief Bind a cell value and show its code's label, without writing anything.
     * @param[in] ref Value copied into the widget; its engine and layer must outlive the edit.
     */
    void setValue(const CulvertCodeRef &ref);

signals:
    /**
     * @brief The chooser was accepted with another code and the code was written.
     */
    void valueChanged();

private slots:
    /**
     * @brief Open the chooser; on OK with another code write it and emit valueChanged.
     * @details No engine, no link name, an unresolved link or a layer destroyed meanwhile is a
     *   no-op.
     */
    void onClicked();

private:
    void refreshLabel();

    CulvertCodeRef m_ref;
    QPointer<SWMMModelLayer> m_owner;
    QPushButton *m_btn = nullptr;
};

#endif // CULVERTCODEEDITBUTTON_H
