/**
 * @file      roofdeliverydialog.cpp
 * @brief     Deliver subcatchments' runoff to 2D mesh cells.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/dialogs/roofdeliverydialog.h"

#include "core/unitsystem.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "mesh/meshobjectref.h"
#include "selection/selectionmanager.h"
#include "ui/panels/swmmattributetablemodel.h"

#include <openswmm/engine/openswmm_subcatchments.h>

#include <QAction>
#include <QApplication>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace openswmmvis::ui
{
namespace
{
enum RoofColumn { NameColumn, NowColumn, ReceivesColumn, StatusColumn };
enum CellColumn { CellNumberColumn, ShareColumn };

QTableWidgetItem *readOnlyItem(const QString &text)
{
    auto *item = new QTableWidgetItem(text);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    item->setToolTip(text);
    return item;
}

/// Every selected cell of @p mesh, ascending.
QVector<int> selectedCells(const SelectionManager *selection, const SWMM2DMeshLayer *mesh)
{
    QVector<int> cells;
    if (selection && mesh)
        for (const SWMMObjectRef &ref : selection->selection()) {
            QString key;
            int cell = -1;
            if (ref.objectType == SWMMObjectRef::MeshCell &&
                mesh::MeshObjectRef::parseCell(ref, &key, &cell) &&
                key == mesh::MeshObjectRef::layerKey(mesh->sourcePath()))
                cells.append(cell);
        }
    std::sort(cells.begin(), cells.end());
    return cells;
}
} // namespace

RoofDeliveryDialog::RoofDeliveryDialog(SWMMModelLayer *model, SWMM2DMeshLayer *mesh,
                                       SelectionManager *selection, const QStringList &names,
                                       QWidget *parent)
    : QDialog(parent), m_model(model), m_mesh(mesh), m_selection(selection), m_names(names)
{
    UnitSystem units; // the model's own, which need not be the active project's
    if (m_model && m_model->engine())
        units.syncFromEngine(m_model->engine());
    m_lengthUnit = units.lengthLabel();

    setWindowTitle(tr("Deliver Runoff to 2D Mesh Cells"));
    setObjectName(QStringLiteral("RoofDeliveryDialog")); // DialogLayoutWatcher keeps its size
    resize(720, 520);

    auto *lay = new QVBoxLayout(this);
    auto *intro = new QLabel(tr("Send runoff straight onto the 2D mesh instead of to a node or a "
                                "subcatchment. Use it for roofs: the building is a hole in the "
                                "mesh, and its runoff lands on the cells around the hole."),
                             this);
    intro->setWordWrap(true);
    lay->addWidget(intro);

    m_roofs = new QTableWidget(int(m_names.size()), 4, this);
    m_roofs->setObjectName(QStringLiteral("roofTable"));
    m_roofs->setHorizontalHeaderLabels(
        {tr("Subcatchment"), tr("Outlet now"), tr("Receives"), tr("Status")});
    m_roofs->verticalHeader()->hide();
    m_roofs->horizontalHeader()->setStretchLastSection(true);
    m_roofs->setColumnWidth(ReceivesColumn, 160); // "12 cells, 1234.5 ft of edge"
    m_roofs->setSelectionBehavior(QAbstractItemView::SelectRows);
    lay->addWidget(m_roofs, 1);

    m_auto = new QRadioButton(tr("&Automatic: the cells around the building, by edge length"),
                              this);
    m_auto->setObjectName(QStringLiteral("roofAutomatic"));
    m_auto->setToolTip(tr("The run finds the cells, so this keeps working when the mesh changes."));
    m_chosen = new QRadioButton(tr("&Chosen cells"), this);
    m_chosen->setObjectName(QStringLiteral("roofChosen"));
    m_chosen->setEnabled(m_names.size() == 1 && m_mesh);
    m_chosen->setToolTip(m_names.size() == 1
                             ? tr("Name the cells and the share each one gets. Choose them again "
                                  "after a new mesh is generated.")
                             : tr("Cells are chosen for one subcatchment at a time."));
    lay->addWidget(m_auto);
    lay->addWidget(m_chosen);

    m_cellPanel = new QWidget(this);
    auto *cellLay = new QHBoxLayout(m_cellPanel);
    cellLay->setContentsMargins(24, 0, 0, 0);
    m_cells = new QTableWidget(0, 2, m_cellPanel);
    m_cells->setObjectName(QStringLiteral("roofCells"));
    m_cells->setHorizontalHeaderLabels({tr("Cell"), tr("Share")});
    m_cells->verticalHeader()->hide();
    m_cells->horizontalHeader()->setStretchLastSection(true);
    cellLay->addWidget(m_cells, 1);
    auto *side = new QVBoxLayout;
    m_pick = new QPushButton(tr("&Pick on map"), m_cellPanel);
    m_pick->setObjectName(QStringLiteral("roofPick"));
    m_pick->setCheckable(true);
    m_pick->setEnabled(m_selection);
    m_pick->setToolTip(tr("Click cells on the map, or drag a box. Shift adds, Ctrl toggles. The "
                          "list follows the selection until you click this button again."));
    auto *remove = new QPushButton(tr("&Remove"), m_cellPanel);
    auto *even = new QPushButton(tr("Split &evenly"), m_cellPanel);
    even->setObjectName(QStringLiteral("roofSplitEven"));
    auto *byEdge = new QPushButton(tr("Split by edge &length"), m_cellPanel);
    byEdge->setObjectName(QStringLiteral("roofSplitEdge"));
    byEdge->setToolTip(tr("Share by each cell's edge length on a building or the mesh boundary."));
    m_total = new QLabel(m_cellPanel);
    for (QWidget *w : {static_cast<QWidget *>(m_pick), static_cast<QWidget *>(remove),
                       static_cast<QWidget *>(even), static_cast<QWidget *>(byEdge),
                       static_cast<QWidget *>(m_total)})
        side->addWidget(w);
    side->addStretch();
    cellLay->addLayout(side);
    lay->addWidget(m_cellPanel, 1);

    m_summary = new QLabel(this);
    m_summary->setObjectName(QStringLiteral("roofSummary"));
    m_summary->setWordWrap(true);
    lay->addWidget(m_summary);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    m_apply = buttons->addButton(tr("Apply"), QDialogButtonBox::AcceptRole);
    auto *show = buttons->addButton(tr("&Show on map"), QDialogButtonBox::ActionRole);
    show->setEnabled(m_selection);
    lay->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    connect(m_apply, &QPushButton::clicked, this, [this] {
        QString error;
        if (apply(&error))
            close();
        else
            QMessageBox::warning(this, windowTitle(), error);
    });
    connect(show, &QPushButton::clicked, this, [this] { selectOnMap(true); });
    connect(m_auto, &QRadioButton::toggled, this, [this] { refresh(); });
    connect(m_cells, &QTableWidget::itemChanged, this, [this] {
        if (!m_filling)
            refresh();
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        QVector<QPair<int, double>> kept;
        const auto rows = chosenCells();
        for (int i = 0; i < rows.size(); ++i)
            if (!m_cells->item(i, 0)->isSelected() && !m_cells->item(i, 1)->isSelected())
                kept.append(rows[i]);
        fillCells(kept);
    });
    connect(even, &QPushButton::clicked, this,
            [this] { setShares(QVector<double>(m_cells->rowCount(), 1)); });
    connect(byEdge, &QPushButton::clicked, this, [this] {
        QVector<int> cells;
        for (const auto &row : chosenCells())
            cells.append(row.first);
        if (m_mesh)
            setShares(roof::openEdgeLengths(m_mesh->mesh(), cells));
    });
    connect(m_pick, &QPushButton::toggled, this, [this](bool on) {
        if (!on)
            return;
        selectOnMap(false);
        // The app's own cell picker; it writes the shared selection this dialog follows.
        for (QWidget *window : QApplication::topLevelWidgets())
            if (auto *action = window->findChild<QAction *>(QStringLiteral("actionPick2DCells"))) {
                action->setChecked(true);
                break;
            }
    });
    if (m_selection)
        connect(m_selection, &SelectionManager::selectionChanged, this, [this] {
            if (m_pick->isChecked())
                setChosenCells(selectedCells(m_selection, m_mesh));
        });
    if (m_model) {
        connect(m_model, &SWMMModelLayer::engineAboutToClose, this, &QDialog::close);
        connect(m_model, &SWMMModelLayer::modelEdited, this, [this] { refresh(); });
        connect(m_model, &QObject::destroyed, this, &QDialog::close);
    }
    if (m_mesh)
        connect(m_mesh, &SWMM2DMeshLayer::meshEditsChanged, this, [this] { refresh(); });

    DataObjectRef now;
    if (m_model && m_model->engine() && m_names.size() == 1)
        now = roof::readOutlet(
            m_model->engine(), m_model,
            swmm_subcatch_index(m_model->engine(), m_names.first().toUtf8().constData()));
    fillCells(now.outletCells);
    (now.outletCells.isEmpty() || !m_mesh ? m_auto : m_chosen)->setChecked(true);
    refresh();
}

void RoofDeliveryDialog::fillCells(const QVector<QPair<int, double>> &rows)
{
    m_filling = true;
    m_cells->setRowCount(int(rows.size()));
    for (int i = 0; i < rows.size(); ++i) {
        auto *cell = readOnlyItem(QString::number(rows[i].first));
        cell->setData(Qt::UserRole, rows[i].first);
        m_cells->setItem(i, CellNumberColumn, cell);
        auto *share = new QTableWidgetItem(QString::number(rows[i].second, 'g', 6));
        share->setData(Qt::UserRole, rows[i].second); // kept exactly while the text is untouched
        share->setData(Qt::UserRole + 1, share->text());
        m_cells->setItem(i, ShareColumn, share);
    }
    m_filling = false;
    refresh();
}

QVector<QPair<int, double>> RoofDeliveryDialog::chosenCells() const
{
    QVector<QPair<int, double>> rows;
    for (int i = 0; i < m_cells->rowCount(); ++i) {
        const auto *share = m_cells->item(i, ShareColumn);
        const bool typed = share->text() != share->data(Qt::UserRole + 1).toString();
        rows.append({m_cells->item(i, CellNumberColumn)->data(Qt::UserRole).toInt(),
                     typed ? share->text().toDouble() : share->data(Qt::UserRole).toDouble()});
    }
    return rows;
}

void RoofDeliveryDialog::setChosenCells(const QVector<int> &cells)
{
    QVector<QPair<int, double>> rows;
    for (const int cell : cells)
        rows.append({cell, 1.0 / cells.size()});
    if (m_chosen->isEnabled())
        m_chosen->setChecked(true);
    fillCells(rows);
}

void RoofDeliveryDialog::setShares(const QVector<double> &weights)
{
    const double sum = std::accumulate(weights.cbegin(), weights.cend(), 0.0);
    auto rows = chosenCells();
    if (!(sum > 0) || rows.size() != weights.size()) {
        m_summary->setText(tr("None of these cells has an edge on a building or the boundary."));
        return;
    }
    // A cell without a share gets no runoff, so it leaves the list.
    QVector<QPair<int, double>> kept;
    for (int i = 0; i < rows.size(); ++i)
        if (weights[i] > 0)
            kept.append({rows[i].first, weights[i] / sum});
    fillCells(kept);
}

void RoofDeliveryDialog::refresh()
{
    if (m_filling)
        return;
    const SWMM_Engine engine = m_model ? m_model->engine() : nullptr;
    const bool chosen = m_chosen->isChecked();
    m_cellPanel->setVisible(chosen);
    if (!chosen)
        m_pick->setChecked(false);

    QVector<int> indices;
    for (const QString &name : std::as_const(m_names))
        indices.append(engine ? swmm_subcatch_index(engine, name.toUtf8().constData()) : -1);
    m_automatic = m_mesh && engine && !chosen
                      ? roof::automaticCells(engine, m_mesh->mesh(), indices)
                      : QVector<roof::Receiving>(m_names.size());

    const auto rows = chosenCells();
    double total = 0;
    bool valid = !rows.isEmpty();
    for (const auto &row : rows) {
        total += row.second;
        valid = valid && row.second > 0;
    }
    valid = valid && std::abs(total - 1) <= 1e-6;
    m_total->setText(tr("Total: %1").arg(QString::number(total, 'g', 6)));

    m_problems = QStringList(m_names.size(), QString());
    const auto outlets = roof::cellOutlets(engine);
    QHash<int, int> roofsInHole;
    for (const auto &r : std::as_const(m_automatic))
        if (r.hole >= 0)
            ++roofsInHole[r.hole];
    for (int i = 0; i < m_names.size(); ++i) {
        QString receives, note;
        if (indices[i] < 0)
            m_problems[i] = tr("It no longer exists.");
        else if (!m_mesh)
            m_problems[i] = tr("The model has no 2D mesh.");
        else if (const QString limit = roof::limitText(engine, indices[i]); !limit.isEmpty())
            m_problems[i] = limit;
        else if (chosen) {
            receives = tr("%1 cells").arg(rows.size());
            if (!valid)
                m_problems[i] = rows.isEmpty() ? tr("Choose at least one cell.")
                                               : tr("Shares must be above 0 and add up to 1.");
        } else {
            const auto &r = m_automatic[i];
            m_problems[i] = roof::problemText(r);
            if (m_problems[i].isEmpty())
                receives = tr("%1 cells, %2 %3 of edge")
                               .arg(r.cells.size())
                               .arg(QString::number(r.perimeter, 'f', 1), m_lengthUnit);
            if (roofsInHole.value(r.hole) > 1)
                note = tr("Ready. It shares a mesh hole with another roof, so its runoff spreads "
                          "around the whole hole.");
        }
        if (note.isEmpty())
            note = tr("Ready");
        const QString now =
            indices[i] < 0 ? QString()
            : outlets.contains(indices[i])
                ? roof::cellsLabel()
                : roof::outletLabel(roof::readOutlet(engine, m_model, indices[i]));
        m_roofs->setItem(i, NameColumn, readOnlyItem(m_names[i]));
        m_roofs->setItem(i, NowColumn, readOnlyItem(now.isEmpty() ? tr("(none)") : now));
        m_roofs->setItem(i, ReceivesColumn, readOnlyItem(receives));
        m_roofs->setItem(i, StatusColumn,
                         readOnlyItem(m_problems[i].isEmpty() ? note : m_problems[i]));
    }

    const int ready = int(readyNames().size());
    const int left = int(m_names.size()) - ready;
    m_apply->setEnabled(ready > 0);
    m_summary->setText(left == 0 ? tr("Ready: %1.").arg(ready)
                                 : tr("Ready: %1. Apply leaves the other %2 as they are.")
                                       .arg(ready)
                                       .arg(left));
}

QStringList RoofDeliveryDialog::readyNames() const
{
    QStringList names;
    for (int i = 0; i < m_names.size(); ++i)
        if (m_problems.value(i).isEmpty())
            names.append(m_names[i]);
    return names;
}

void RoofDeliveryDialog::selectOnMap(bool zoom)
{
    if (!m_selection || !m_mesh)
        return;
    QSet<SWMMObjectRef> refs;
    if (m_chosen->isChecked()) {
        for (const auto &row : chosenCells())
            refs.insert(mesh::MeshObjectRef::cell(m_mesh->sourcePath(), row.first));
    } else {
        for (const auto &r : std::as_const(m_automatic))
            for (const auto &row : r.cells)
                refs.insert(mesh::MeshObjectRef::cell(m_mesh->sourcePath(), row.first));
    }
    m_selection->select(refs);
    if (zoom && m_model && m_model->editCanvas())
        m_model->editCanvas()->zoomToSelection();
}

bool RoofDeliveryDialog::apply(QString *error)
{
    const QStringList names = readyNames();
    if (!m_model || !m_model->engine() || names.isEmpty()) {
        if (error)
            *error = tr("No subcatchment is ready.");
        return false;
    }
    const DataObjectRef outlet =
        roof::cellsOutlet(m_model->engine(), m_model,
                          m_chosen->isChecked() ? chosenCells() : QVector<QPair<int, double>>());
    SWMMAttributeTableModel table;
    table.setSource(m_model, SWMMModelLayer::CatSubcatchments);
    MapCanvas *canvas = m_model->editCanvas();
    return table.applyScalarEdits(names, {{QStringLiteral("Outlet"), QVariant::fromValue(outlet)}},
                                  canvas ? canvas->undoStack() : nullptr, error);
}

} // namespace openswmmvis::ui
