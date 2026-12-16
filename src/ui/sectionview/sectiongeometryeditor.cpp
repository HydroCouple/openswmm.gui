/**
 * @file      sectiongeometryeditor.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — the section geometry editor: canvas, depth scrubber, vertex table,
 *            properties chart and status strip on one provider and one undo stack.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/sectionview/sectiongeometryeditor.h"

#include "sectiongeometry/sectiongeometryprovider.h"
#include "ui/models/sectionvertextablemodel.h"
#include "ui/sectionview/parametricsection.h"
#include "ui/sectionview/sectiondepthscrubber.h"
#include "ui/sectionview/sectiongeometrycanvas.h"
#include "ui/sectionview/sectionpoints.h"
#include "ui/sectionview/sectionstatusstrip.h"
#include "ui/widgets/sectionpropertieschartview.h"

#include <QAction>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QSplitter>
#include <QTabWidget>
#include <QTableView>
#include <QUndoStack>
#include <QVBoxLayout>

namespace openswmmvis::sectionview
{

SectionGeometryEditor::SectionGeometryEditor(QWidget *parent) : QWidget(parent)
{
    m_canvas = new SectionGeometryCanvas(this);
    m_canvas->setObjectName(QStringLiteral("sectionGeometryCanvas"));
    m_scrubber = new SectionDepthScrubber(this);
    m_scrubber->setObjectName(QStringLiteral("sectionDepthScrubber"));
    auto *drawing = new QWidget(this);
    auto *drawingLayout = new QVBoxLayout(drawing);
    drawingLayout->setContentsMargins(0, 0, 0, 0);
    drawingLayout->addWidget(m_canvas, 1);
    drawingLayout->addWidget(m_scrubber);

    m_table = new ui::SectionVertexTableModel(this);
    m_tableView = new QTableView(this);
    m_tableView->setObjectName(QStringLiteral("sectionVertexTable"));
    m_tableView->setAccessibleName(tr("Vertices"));
    m_tableView->setModel(m_table);
    m_tableView->setSelectionBehavior(QAbstractItemView::SelectRows);
    // One selection for the drawing and the table: row i is vertex i.
    m_canvas->setSelectionModel(m_tableView->selectionModel());
    m_chart = new ui::SectionPropertiesChartView(this);
    m_chart->setObjectName(QStringLiteral("sectionPropertiesChart"));
    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("sectionGeometryTabs"));
    m_tabs->addTab(m_tableView, tr("Vertices"));
    m_tabs->addTab(m_chart, tr("Properties"));

    auto *split = new QSplitter(Qt::Vertical, this);
    split->setObjectName(QStringLiteral("sectionGeometrySplit")); // the host dialog keeps its sizes
    split->setChildrenCollapsible(false);
    split->addWidget(drawing);
    split->addWidget(m_tabs);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    // The stretch factors share only the space beyond the size hints: start at 3 : 2 as well, so
    // the Properties chart has room for its plot at the dialog's default size.
    split->setSizes({3000, 2000});

    m_strip = new SectionStatusStrip(this);
    m_strip->setObjectName(QStringLiteral("sectionStatusStrip"));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(split, 1);
    layout->addWidget(m_strip);

    // The depth the scrubber sets fills the canvas with water and marks the chart.
    connect(m_scrubber, &SectionDepthScrubber::depthChanged, this, [this](double depth) {
        m_canvas->setWaterDepth(depth);
        m_chart->setDepth(depth);
    });
}

SectionGeometryEditor::~SectionGeometryEditor() = default;

void SectionGeometryEditor::setProvider(sectiongeometry::SectionGeometryProvider *provider)
{
    m_provider = provider;
    m_parametric = nullptr;
    m_points = nullptr;
    showTable_(m_table, tr("Vertices"));
    m_canvas->setProvider(provider);
    m_scrubber->setProvider(provider);
    m_table->setProvider(provider);
    m_chart->setProvider(provider);
    m_strip->setProvider(provider);
    m_tabs->setTabVisible(m_tabs->indexOf(m_tableView), true);
    m_canvas->zoomToExtents();
}

void SectionGeometryEditor::setPoints(SectionPoints *points, QAbstractItemModel *table,
                                      const QString &title)
{
    m_provider = nullptr;
    m_parametric = nullptr;
    m_points = points;
    m_table->setProvider(nullptr);
    showTable_(table, title);
    m_canvas->setPoints(points);
    m_scrubber->setProvider(points);
    m_chart->setProvider(points);
    m_strip->setProvider(points);
    m_tabs->setTabVisible(m_tabs->indexOf(m_tableView), table != nullptr);
    m_canvas->zoomToExtents();
}

void SectionGeometryEditor::showTable_(QAbstractItemModel *model, const QString &title)
{
    const int tab = m_tabs->indexOf(m_tableView);
    m_tabs->setTabText(tab, title);
    m_tableView->setAccessibleName(title);
    if (m_tableView->model() == model)
        return;
    QItemSelectionModel *old = m_tableView->selectionModel();
    m_tableView->setModel(model);
    // One selection for the drawing and the table: row i is vertex i.
    m_canvas->setSelectionModel(m_tableView->selectionModel());
    delete old; // the view does not delete the selection model it replaces
}

sectiongeometry::SectionGeometryProvider *SectionGeometryEditor::provider() const
{
    return m_provider.data();
}

void SectionGeometryEditor::setParametricSection(ParametricSection *section)
{
    m_provider = nullptr;
    m_parametric = section;
    m_points = nullptr;
    m_table->setProvider(nullptr);
    m_canvas->setParametricSection(section);
    m_scrubber->setProvider(section);
    m_chart->setProvider(section);
    m_strip->setProvider(section);
    m_tabs->setTabVisible(m_tabs->indexOf(m_tableView), false); // Properties comes to the front
}

sectiongeometry::SectionSource *SectionGeometryEditor::source() const
{
    if (m_parametric)
        return m_parametric.data();
    if (m_points)
        return m_points.data();
    return m_provider.data();
}

void SectionGeometryEditor::setUndoStack(QUndoStack *stack)
{
    m_canvas->setUndoStack(stack);
    m_table->setUndoStack(stack);
    delete m_undo;
    delete m_redo;
    m_undo = m_redo = nullptr;
    if (!stack)
        return;
    m_undo = stack->createUndoAction(this);
    m_undo->setObjectName(QStringLiteral("sectionUndoAction"));
    m_undo->setShortcuts(QKeySequence::Undo);
    m_redo = stack->createRedoAction(this);
    m_redo->setObjectName(QStringLiteral("sectionRedoAction"));
    m_redo->setShortcuts(QKeySequence::Redo);
    for (QAction *action : {m_undo, m_redo}) {
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        addAction(action);
    }
}

void SectionGeometryEditor::setUnitsSuffix(const QString &suffix)
{
    m_canvas->setUnitsSuffix(suffix);
    m_scrubber->setUnitsSuffix(suffix);
    m_chart->setUnitsSuffix(suffix);
    m_strip->setUnitsSuffix(suffix);
    m_table->setUnitsSuffix(suffix.isEmpty() ? QString() : QStringLiteral("(%1)").arg(suffix));
}

void SectionGeometryEditor::commitOpenEditor()
{
    // Leaving the current cell commits its editor; the selection is kept.
    QItemSelectionModel *selection = m_tableView->selectionModel();
    const QModelIndex current = selection->currentIndex();
    if (!current.isValid())
        return;
    selection->setCurrentIndex(QModelIndex(), QItemSelectionModel::NoUpdate);
    selection->setCurrentIndex(current, QItemSelectionModel::NoUpdate);
}

} // namespace openswmmvis::sectionview
