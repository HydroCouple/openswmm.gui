/**
 * @file      meshcategoryclasseditor.h
 * @brief     Class table for a CATEGORICAL mesh cell-fill attribute: one row per category present
 *            in the mesh with Show, Color, Value, Label and Cells columns, a palette chooser and a
 *            reset. Edits write straight to the MeshFillStyle (the model); the table re-reads the
 *            style and the sublayer's host-pushed categories whenever either changes.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_WIDGETS_MESHCATEGORYCLASSEDITOR_H
#define OPENSWMMVIS_UI_WIDGETS_MESHCATEGORYCLASSEDITOR_H

#include <QPointer>
#include <QWidget>

class QComboBox;
class QPushButton;
class QTableWidget;
class QTableWidgetItem;
class QTimer;

namespace OpenSWMM::Render
{
class AttributeColoredStyle;
class ISublayer;
struct AttributeLegendInputs;
} // namespace OpenSWMM::Render

namespace openswmmvis::ui
{

class MeshCategoryClassEditor : public QWidget
{
    Q_OBJECT

public:
    enum Column { ColShow = 0, ColColor, ColValue, ColLabel, ColCount, ColumnCount };

    /*! \brief Edit the categories of \p style, an attribute-colored cell, edge or vertex row
     *  style. \p inputs (the row's legend inputs, owned by \p sublayer and outliving this
     *  widget) lists the present values, their names and counts; \p sublayer's invalidated()
     *  schedules a refresh. */
    explicit MeshCategoryClassEditor(OpenSWMM::Render::ISublayer *sublayer,
                                     OpenSWMM::Render::AttributeColoredStyle *style,
                                     const OpenSWMM::Render::AttributeLegendInputs *inputs,
                                     QWidget *parent = nullptr);

    /*! Rebuild the rows from the present categories and the style's palette, overrides and
     *  hidden set. Skipped while a cell editor is open; re-run afterwards. */
    void refresh();

    [[nodiscard]] QTableWidget *table() const { return m_table; }
    [[nodiscard]] QComboBox *paletteCombo() const { return m_palette; }

signals:
    void edited();

private:
    void onItemChanged(QTableWidgetItem *item);
    void scheduleRefresh();

    QPointer<OpenSWMM::Render::ISublayer> m_sublayer;
    QPointer<OpenSWMM::Render::AttributeColoredStyle> m_style;
    const OpenSWMM::Render::AttributeLegendInputs *m_inputs = nullptr;
    QTableWidget *m_table = nullptr;
    QComboBox *m_palette = nullptr;
    QPushButton *m_reset = nullptr;
    QTimer *m_refreshTimer = nullptr;
    bool m_refreshing = false;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_WIDGETS_MESHCATEGORYCLASSEDITOR_H
