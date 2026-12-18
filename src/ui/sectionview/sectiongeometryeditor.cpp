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

#include "sectiongeometry/sectionboundarygis.h"
#include "sectiongeometry/sectionboundaryio.h"
#include "sectiongeometry/sectiongeometryprovider.h"
#include "sectiongeometry/sectiongeometryundocommands.h"
#include "ui/models/sectionvertextablemodel.h"
#include "ui/sectionview/parametricsection.h"
#include "ui/sectionview/sectiondepthscrubber.h"
#include "ui/sectionview/sectiongeometrycanvas.h"
#include "ui/sectionview/sectiongisimportdialog.h"
#include "ui/sectionview/sectionpoints.h"
#include "ui/sectionview/sectionstatusstrip.h"
#include "ui/util/fileopendialog.h"
#include "ui/widgets/sectionpropertieschartview.h"

#include <QAction>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSplitter>
#include <QTabWidget>
#include <QTableView>
#include <QUndoStack>
#include <QVBoxLayout>

namespace openswmmvis::sectionview
{

namespace
{
const QString kBoundaryFiles = QStringLiteral("sectionboundaries"); // file dialogs' folder memory

bool isDxf(const QString &path)
{
    return path.endsWith(QLatin1String(".dxf"), Qt::CaseInsensitive);
}

/*! A GIS file GDAL reads features from; anything else that is not DXF is read as CSV. */
bool isGis(const QString &path)
{
    static const QStringList kSuffixes{QStringLiteral("gpkg"),    QStringLiteral("shp"),
                                       QStringLiteral("geojson"), QStringLiteral("json"),
                                       QStringLiteral("kml"),     QStringLiteral("gml"),
                                       QStringLiteral("fgb"),     QStringLiteral("sqlite")};
    return kSuffixes.contains(QFileInfo(path).suffix(), Qt::CaseInsensitive);
}

/*! The outline the drawing shows, in project units: a boundary's vertices as they are; a source's
 *  points at its scale (a shape curve's full depth); a standard shape's engine outline. A derived
 *  outline holds each corner once: a point equal to the one before it (or, for the last, to the
 *  first) is dropped, and the element leaving it keeps its bulge. */
QVector<sectiongeometry::SectionVertex>
drawnOutline(const sectiongeometry::SectionGeometryProvider *provider,
             const ParametricSection *parametric, const SectionPoints *points)
{
    if (provider)
        return provider->vertices();
    QVector<sectiongeometry::SectionVertex> drawn;
    if (parametric) {
        drawn = outlineBoundary(parametric->outline());
    } else if (points) {
        const double scale = points->scale();
        for (sectiongeometry::SectionVertex v : points->boundary()) {
            v.x *= scale;
            v.y *= scale;
            drawn << v;
        }
    }
    QVector<sectiongeometry::SectionVertex> corners;
    for (const sectiongeometry::SectionVertex &v : std::as_const(drawn)) {
        if (!corners.isEmpty() && corners.back().x == v.x && corners.back().y == v.y)
            corners.back().bulge = v.bulge;
        else
            corners << v;
    }
    while (corners.size() > 1 && corners.front().x == corners.back().x &&
           corners.front().y == corners.back().y)
        corners.removeLast();
    return corners;
}
} // namespace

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
    // Each column as wide as its header and values. A dialog's layout restore keeps a column the
    // dialog sizes itself; any other it makes as wide as Qt's default, cutting "Segment length".
    m_tableView->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_tableView->setSelectionBehavior(QAbstractItemView::SelectRows);
    // One selection for the drawing and the table: row i is vertex i.
    m_canvas->setSelectionModel(m_tableView->selectionModel());
    m_chart = new ui::SectionPropertiesChartView(this);
    m_chart->setObjectName(QStringLiteral("sectionPropertiesChart"));
    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("sectionGeometryTabs"));
    // The Vertices page holds the table. Import (a boundary's) and Export (any section's outline)
    // sit at the right end of the tab bar, so a standard shape or a street, which have no
    // Vertices page, can be exported too.
    m_verticesPage = new QWidget(this);
    m_verticesPage->setObjectName(QStringLiteral("sectionVerticesPage"));
    m_fileButtons = new QWidget(m_tabs);
    auto *buttonsLayout = new QHBoxLayout(m_fileButtons);
    buttonsLayout->setContentsMargins(0, 0, 0, 0);
    m_importButton = new QPushButton(tr("Import…"), m_fileButtons);
    m_importButton->setObjectName(QStringLiteral("sectionImportButton"));
    m_importButton->setToolTip(
        tr("Replace the boundary with one from a CSV, DXF or GIS file (GeoPackage, shapefile, "
           "GeoJSON and others)"));
    auto *exportButton = new QPushButton(tr("Export…"), m_fileButtons);
    exportButton->setObjectName(QStringLiteral("sectionExportButton"));
    exportButton->setToolTip(tr("Write the section's outline to a CSV or DXF file"));
    for (QPushButton *button : {m_importButton, exportButton}) {
        button->setAutoDefault(false); // Enter in the table must not open a file dialog
        buttonsLayout->addWidget(button);
    }
    connect(m_importButton, &QPushButton::clicked, this, &SectionGeometryEditor::importFromFile_);
    connect(exportButton, &QPushButton::clicked, this, &SectionGeometryEditor::exportToFile_);
    auto *pageLayout = new QVBoxLayout(m_verticesPage);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->addWidget(m_tableView, 1);
    m_tabs->addTab(m_verticesPage, tr("Vertices"));
    m_tabs->addTab(m_chart, tr("Properties"));
    m_tabs->setCornerWidget(m_fileButtons, Qt::TopRightCorner);
    updateFileButtons_();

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
    m_tabs->setTabVisible(m_tabs->indexOf(m_verticesPage), true);
    updateFileButtons_();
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
    m_tabs->setTabVisible(m_tabs->indexOf(m_verticesPage), table != nullptr);
    updateFileButtons_();
    m_canvas->zoomToExtents();
}

void SectionGeometryEditor::showTable_(QAbstractItemModel *model, const QString &title)
{
    const int tab = m_tabs->indexOf(m_verticesPage);
    m_tabs->setTabText(tab, title);
    m_tableView->setAccessibleName(title);
    if (m_tableView->model() == model)
        return;
    QItemSelectionModel *old = m_tableView->selectionModel();
    m_tableView->setModel(model);
    // Again: the new model's columns take the header's default, which a layout restore resets.
    m_tableView->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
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
    m_tabs->setTabVisible(m_tabs->indexOf(m_verticesPage), false); // Properties comes to the front
    updateFileButtons_();
}

void SectionGeometryEditor::updateFileButtons_()
{
    // Import replaces a boundary's vertices; Export writes the outline of any section.
    m_importButton->setVisible(m_provider != nullptr);
    m_fileButtons->setVisible(source() != nullptr);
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
    m_undoStack = stack;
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
    m_unitsSuffix = suffix;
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

bool SectionGeometryEditor::importBoundary(const QString &path, QString *error)
{
    if (!m_provider) {
        *error = tr("Only a polygon boundary can be imported.");
        return false;
    }
    if (isGis(path))
        return importGisBoundary_(path, error);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = tr("Cannot open %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
        return false;
    }
    const QByteArray data = file.readAll();
    QVector<sectiongeometry::SectionVertex> vertices;
    if (isDxf(path)) {
        const QVector<sectiongeometry::DxfPolyline> lines =
            sectiongeometry::readBoundaryDxf(data, error);
        if (lines.isEmpty())
            return false;
        qsizetype pick = 0;
        if (lines.size() > 1) {
            QStringList items;
            for (qsizetype i = 0; i < lines.size(); ++i)
                items << tr("%1. Layer %2: %3 vertices, %4")
                             .arg(QString::number(i + 1), lines.at(i).layer,
                                  QString::number(lines.at(i).vertices.size()),
                                  lines.at(i).closed ? tr("closed") : tr("open"));
            bool ok = false;
            const QString chosen = QInputDialog::getItem(
                this, tr("Import Boundary"),
                tr("%1 has several polylines. Import which?").arg(QFileInfo(path).fileName()),
                items, 0, false, &ok);
            if (!ok)
                return false; // canceled: no reason to give
            pick = items.indexOf(chosen);
        }
        vertices = lines.at(pick).vertices;
    } else {
        vertices = sectiongeometry::readBoundaryCsv(QString::fromUtf8(data), error);
        if (vertices.isEmpty())
            return false;
    }
    if (m_undoStack)
        m_undoStack->push(new sectiongeometry::BulkSetVerticesCommand(m_provider, vertices,
                                                                      tr("Import Boundary")));
    else
        m_provider->setAllVertices(vertices);
    m_canvas->zoomToExtents();
    return true;
}

bool SectionGeometryEditor::importGisBoundary_(const QString &path, QString *error)
{
    const QVector<sectiongeometry::GisSectionLayer> layers =
        sectiongeometry::readBoundaryLayers(path, error);
    if (layers.isEmpty())
        return false;
    SectionGisImportDialog dialog(layers, QFileInfo(path).fileName(), m_provider->isOpen(),
                                  m_provider->unitSystem(), m_unitsSuffix, this);
    if (dialog.exec() != QDialog::Accepted || dialog.vertices().isEmpty())
        return false; // canceled: no reason to give
    // The vertices and, for a line, the open flag are one step.
    const bool open = dialog.openChannel();
    if (m_undoStack) {
        auto *step = new QUndoCommand(tr("Import Boundary"));
        new sectiongeometry::BulkSetVerticesCommand(m_provider, dialog.vertices(),
                                                    tr("Import Boundary"), step);
        if (open != m_provider->isOpen())
            new sectiongeometry::SetSectionFlagsCommand(m_provider, m_provider->scale(), open,
                                                        step);
        m_undoStack->push(step);
    } else {
        m_provider->setAllVertices(dialog.vertices());
        m_provider->setSectionFlags(m_provider->scale(), open);
    }
    m_canvas->zoomToExtents();
    return true;
}

bool SectionGeometryEditor::exportBoundary(const QString &path, QString *error)
{
    if (!source()) {
        *error = tr("There is no section to export.");
        return false;
    }
    commitOpenEditor();
    const QVector<sectiongeometry::SectionVertex> vertices =
        drawnOutline(m_provider.data(), m_parametric.data(), m_points.data());
    if (vertices.size() < 3) {
        *error = tr("The section has no outline to export.");
        return false;
    }
    const QByteArray bytes = isDxf(path) ? sectiongeometry::writeBoundaryDxf(vertices)
                                         : sectiongeometry::writeBoundaryCsv(vertices).toUtf8();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        *error = tr("Cannot write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
        return false;
    }
    return true;
}

void SectionGeometryEditor::importFromFile_()
{
    const QString path = ui::FileOpenDialog::getOpenFileName(
        kBoundaryFiles, this, tr("Import Boundary"), QString(),
        tr("Boundaries (*.csv *.txt *.dxf *.gpkg *.shp *.geojson "
           "*.json *.kml *.gml *.fgb *.sqlite);;All files (*)"));
    QString error;
    if (!path.isEmpty() && !importBoundary(path, &error) && !error.isEmpty())
        QMessageBox::warning(this, tr("Import Boundary"), error);
}

void SectionGeometryEditor::exportToFile_()
{
    const QString title = m_provider ? tr("Export Boundary") : tr("Export Outline");
    const QString start =
        QDir(ui::FileOpenDialog::startDirectory(kBoundaryFiles))
            .filePath(m_provider ? m_provider->name() + QStringLiteral(".csv") : QString());
    QString filter;
    QString path =
        QFileDialog::getSaveFileName(this, title, start, tr("CSV (*.csv);;DXF (*.dxf)"), &filter);
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path +=
            filter.contains(QLatin1String("dxf")) ? QStringLiteral(".dxf") : QStringLiteral(".csv");
    QString error;
    if (exportBoundary(path, &error))
        ui::FileOpenDialog::rememberSelection(kBoundaryFiles, {path});
    else
        QMessageBox::warning(this, title, error);
}

} // namespace openswmmvis::sectionview
