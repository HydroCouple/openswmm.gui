/**
 * @file      meshcategoryclasseditor.cpp
 * @brief     Class table for a categorical mesh cell-fill attribute.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/widgets/meshcategoryclasseditor.h"

#include "render/categoricalpalette.h"
#include "render/isublayer.h"
#include "render/sublayers/attributecoloredstyle.h"
#include "ui/widgets/colorcelldelegate.h"

#include <QApplication>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace openswmmvis::ui
{

namespace
{
constexpr int kValueRole = Qt::UserRole + 1; ///< The category's integer value on every item.
}

MeshCategoryClassEditor::MeshCategoryClassEditor(
    OpenSWMM::Render::ISublayer *sublayer, OpenSWMM::Render::AttributeColoredStyle *style,
    const OpenSWMM::Render::AttributeLegendInputs *inputs, QWidget *parent)
    : QWidget(parent), m_sublayer(sublayer), m_style(style), m_inputs(inputs)
{
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);

    auto *paletteRow = new QHBoxLayout;
    auto *paletteLabel = new QLabel(tr("Category &palette:"), this);
    m_palette = new QComboBox(this);
    m_palette->setObjectName(QStringLiteral("meshFillCategoryPalette"));
    m_palette->setAccessibleName(tr("Category palette"));
    m_palette->addItems(CategoricalPalette::builtinNames());
    m_palette->setToolTip(tr("Colors for the categories, in value order. A color picked in the "
                             "table overrides the palette for that category."));
    paletteLabel->setBuddy(m_palette);
    m_reset = new QPushButton(tr("Reset Colors"), this);
    m_reset->setObjectName(QStringLiteral("meshFillCategoryReset"));
    m_reset->setAccessibleName(tr("Reset category colors"));
    m_reset->setToolTip(tr("Drop every picked color and use the palette again."));
    paletteRow->addWidget(paletteLabel);
    paletteRow->addWidget(m_palette, 1);
    paletteRow->addWidget(m_reset);
    lay->addLayout(paletteRow);

    m_table = new QTableWidget(0, ColumnCount, this);
    m_table->setObjectName(QStringLiteral("meshFillCategoryTable"));
    m_table->setAccessibleName(tr("Categories"));
    m_table->setHorizontalHeaderLabels(
        {tr("Show"), tr("Color"), tr("Value"), tr("Label"), tr("Cells")});
    m_table->horizontalHeader()->setSectionResizeMode(ColLabel, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(ColValue, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(ColShow, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(ColColor, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(ColCount, QHeaderView::ResizeToContents);
    m_table->verticalHeader()->setVisible(false);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setItemDelegateForColumn(ColColor, new ColorCellDelegate(m_table));
    m_table->setToolTip(tr("One row per category present in the mesh. Uncheck Show to leave its "
                           "cells unpainted; double-click Color to pick a color; type a Label to "
                           "rename it in the legend and the cell labels."));
    lay->addWidget(m_table, 1);

    m_refreshTimer = new QTimer(this);
    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(0);
    connect(m_refreshTimer, &QTimer::timeout, this, &MeshCategoryClassEditor::refresh);

    connect(m_table, &QTableWidget::itemChanged, this, &MeshCategoryClassEditor::onItemChanged);
    connect(m_palette, &QComboBox::currentTextChanged, this, [this](const QString &name) {
        if (m_refreshing || !m_style || name.isEmpty())
            return;
        m_style->setCategoryPalette(name);
        emit edited();
    });
    connect(m_reset, &QPushButton::clicked, this, [this] {
        if (!m_style)
            return;
        m_style->resetCategoryColors();
        emit edited();
    });
    if (m_sublayer) {
        // The layer pushes the present categories after an edit, and the style
        // notifies on every change (including an undo/restore): both re-read.
        connect(m_sublayer, &OpenSWMM::Render::ISublayer::invalidated, this,
                &MeshCategoryClassEditor::scheduleRefresh);
    }
    refresh();
}

void MeshCategoryClassEditor::scheduleRefresh()
{
    if (!m_refreshTimer->isActive())
        m_refreshTimer->start();
}

void MeshCategoryClassEditor::refresh()
{
    if (!m_sublayer || !m_style || !m_inputs)
        return;
    // A rebuild would close an open cell editor under the user's fingers.
    if (QWidget *focus = QApplication::focusWidget();
        focus && focus != m_table && m_table->isAncestorOf(focus)) {
        m_refreshTimer->start();
        return;
    }
    const OpenSWMM::Render::AttributeColoredStyle *st = m_style;
    m_refreshing = true;
    {
        const QSignalBlocker block(m_palette);
        const int pi = m_palette->findText(st->categoryPalette(), Qt::MatchFixedString);
        m_palette->setCurrentIndex(pi >= 0 ? pi : 0);
    }
    m_reset->setEnabled(!st->categoryColors().isEmpty());

    const QVector<int> &present = m_inputs->present;
    const QHash<int, int> &counts = m_inputs->counts;
    const QSignalBlocker block(m_table);
    m_table->setRowCount(present.size());
    for (int row = 0; row < present.size(); ++row) {
        const int v = present[row];
        const QString name = m_inputs->categoryName(v);

        auto *show = new QTableWidgetItem;
        show->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
        show->setCheckState(st->categoryVisible(v) ? Qt::Checked : Qt::Unchecked);
        show->setData(kValueRole, v);
        show->setData(Qt::AccessibleTextRole, tr("Show %1").arg(name));
        m_table->setItem(row, ColShow, show);

        auto *color = new QTableWidgetItem;
        color->setFlags(Qt::ItemIsEnabled | Qt::ItemIsEditable | Qt::ItemIsSelectable);
        color->setData(Qt::BackgroundRole, st->categoryColorForValue(v));
        color->setData(Qt::AccessibleTextRole,
                       colorCellAccessibleText(st->categoryColorForValue(v)));
        color->setData(kValueRole, v);
        color->setToolTip(st->categoryColorOverride(v).isValid()
                              ? tr("Picked color (overrides the palette).")
                              : tr("Palette color."));
        m_table->setItem(row, ColColor, color);

        auto *value = new QTableWidgetItem(name);
        value->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        value->setData(kValueRole, v);
        m_table->setItem(row, ColValue, value);

        auto *label = new QTableWidgetItem(st->categoryLabels().value(v));
        label->setFlags(Qt::ItemIsEnabled | Qt::ItemIsEditable | Qt::ItemIsSelectable);
        label->setData(kValueRole, v);
        label->setToolTip(tr("Legend and label text; empty uses the value."));
        m_table->setItem(row, ColLabel, label);

        auto *count = new QTableWidgetItem(QString::number(counts.value(v, 0)));
        count->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        count->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        count->setData(kValueRole, v);
        m_table->setItem(row, ColCount, count);
    }
    m_refreshing = false;
}

void MeshCategoryClassEditor::onItemChanged(QTableWidgetItem *item)
{
    if (m_refreshing || !item || !m_style)
        return;
    OpenSWMM::Render::AttributeColoredStyle *st = m_style;
    const int v = item->data(kValueRole).toInt();
    switch (item->column()) {
    case ColShow:
        st->setCategoryHidden(v, item->checkState() != Qt::Checked);
        break;
    case ColColor:
        st->setCategoryColor(v, item->data(Qt::BackgroundRole).value<QColor>());
        break;
    case ColLabel:
        st->setCategoryLabel(v, item->text().trimmed());
        break;
    default:
        return;
    }
    emit edited();
}

} // namespace openswmmvis::ui
