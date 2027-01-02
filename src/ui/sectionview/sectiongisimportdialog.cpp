/**
 * @file      sectiongisimportdialog.cpp
 * @brief     Issue #19 — pick a line or polygon feature of a GIS file as a section's boundary.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/sectionview/sectiongisimportdialog.h"

#include "sectiongeometry/sectionconversion.h"
#include "sectiongeometry/sectiongeometryprovider.h"
#include "ui/sectionview/sectiongeometrycanvas.h"
#include "ui/theme/themehelpers.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QTableView>
#include <QVBoxLayout>

namespace openswmmvis::sectionview
{

namespace sg = sectiongeometry;

namespace
{
constexpr int kFeatureIdLabel = -1; // the "Label by" entry that names a feature by its id
}

SectionGisImportDialog::SectionGisImportDialog(QVector<sg::GisSectionLayer> layers,
                                               const QString &fileName, bool currentOpen,
                                               int unitSystem, const QString &projectUnit,
                                               QWidget *parent)
    : QDialog(parent), m_layers(std::move(layers)), m_currentOpen(currentOpen),
      m_projectUnit(projectUnit),
      m_preview(std::make_unique<sg::SectionGeometryProvider>(QStringLiteral("preview")))
{
    setObjectName(QStringLiteral("sectionGisImportDialog"));
    setWindowTitle(tr("Import Boundary: %1").arg(fileName));
    m_preview->setUnitSystem(unitSystem);

    m_layerCombo = new QComboBox(this);
    m_layerCombo->setObjectName(QStringLiteral("sectionGisLayer"));
    for (const sg::GisSectionLayer &layer : std::as_const(m_layers))
        m_layerCombo->addItem(layer.name);
    m_labelCombo = new QComboBox(this);
    m_labelCombo->setObjectName(QStringLiteral("sectionGisLabelField"));
    m_labelCombo->setToolTip(tr("The attribute that names each feature in the list"));

    m_features = new QStandardItemModel(0, 2, this);
    m_features->setHorizontalHeaderLabels({tr("Feature"), tr("Geometry")});
    m_featureView = new QTableView(this);
    m_featureView->setObjectName(QStringLiteral("sectionGisFeatures"));
    m_featureView->setAccessibleName(tr("Features"));
    m_featureView->setModel(m_features);
    m_featureView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_featureView->setSelectionMode(QAbstractItemView::SingleSelection);
    m_featureView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_featureView->verticalHeader()->hide();
    m_featureView->horizontalHeader()->setStretchLastSection(true);

    m_axesCombo = new QComboBox(this);
    m_axesCombo->setObjectName(QStringLiteral("sectionGisAxes"));
    m_axesCombo->addItem(tr("X → offset, Y → elevation"), int(sg::GisSectionAxes::XY));
    m_axesCombo->addItem(tr("Distance along the line → offset, Z → elevation"),
                         int(sg::GisSectionAxes::DistanceZ));
    m_axesCombo->setToolTip(tr("X and Y read a section drawn in section coordinates; distance "
                               "and Z read a surveyed line drawn on the map with elevations."));

    m_units = new QLabel(this);
    m_units->setObjectName(QStringLiteral("sectionGisUnits"));
    m_units->setWordWrap(true);

    m_canvas = new SectionGeometryCanvas(this);
    m_canvas->setObjectName(QStringLiteral("sectionGisPreview"));
    m_canvas->setAccessibleName(tr("Preview of the imported section"));
    m_canvas->setReadOnly(true);
    m_canvas->setUnitsSuffix(projectUnit);
    m_canvas->setProvider(m_preview.get());
    m_canvas->setMinimumSize(360, 240);
    m_message = new QLabel(this);
    m_message->setObjectName(QStringLiteral("sectionGisMessage"));
    m_message->setWordWrap(true);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_importButton = buttons->addButton(tr("Import"), QDialogButtonBox::AcceptRole);
    m_importButton->setObjectName(QStringLiteral("sectionGisImportButton"));
    m_importButton->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *form = new QFormLayout;
    form->addRow(tr("&Layer"), m_layerCombo);
    form->addRow(tr("La&bel by"), m_labelCombo);
    form->setRowVisible(m_layerCombo, m_layers.size() > 1);
    auto *picker = new QVBoxLayout;
    picker->addLayout(form);
    picker->addWidget(m_featureView, 1);
    auto *axesForm = new QFormLayout;
    axesForm->addRow(tr("&Coordinates"), m_axesCombo);
    picker->addLayout(axesForm);
    picker->addWidget(m_units);
    auto *preview = new QVBoxLayout;
    preview->addWidget(m_canvas, 1);
    preview->addWidget(m_message);
    auto *columns = new QHBoxLayout;
    columns->addLayout(picker, 2);
    columns->addLayout(preview, 3);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(columns, 1);
    layout->addWidget(buttons);

    connect(m_layerCombo, &QComboBox::currentIndexChanged, this,
            &SectionGisImportDialog::showLayer_);
    connect(m_labelCombo, &QComboBox::currentIndexChanged, this, &SectionGisImportDialog::relabel_);
    connect(m_featureView->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            &SectionGisImportDialog::showFeature_);
    connect(m_axesCombo, &QComboBox::currentIndexChanged, this,
            &SectionGisImportDialog::refreshPreview_);
    showLayer_();
}

SectionGisImportDialog::~SectionGisImportDialog()
{
    m_canvas->setProvider(nullptr); // the preview goes before the canvas, a child, is deleted
}

QVector<sg::SectionVertex> SectionGisImportDialog::vertices() const
{
    return m_vertices;
}

bool SectionGisImportDialog::openChannel() const noexcept
{
    return m_open;
}

QString SectionGisImportDialog::message() const
{
    return m_message->text();
}

const sg::GisSectionLayer *SectionGisImportDialog::layer_() const
{
    const int i = m_layerCombo->currentIndex();
    return i >= 0 && i < m_layers.size() ? &m_layers.at(i) : nullptr;
}

const sg::GisSectionFeature *SectionGisImportDialog::feature_() const
{
    const sg::GisSectionLayer *layer = layer_();
    const int row = m_featureView->currentIndex().row();
    return layer && row >= 0 && row < layer->features.size() ? &layer->features.at(row) : nullptr;
}

void SectionGisImportDialog::showLayer_()
{
    const sg::GisSectionLayer *layer = layer_();
    if (!layer)
        return;
    // Name features by the first attribute called something like "name", else by their id.
    QSignalBlocker block(m_labelCombo);
    m_labelCombo->clear();
    m_labelCombo->addItem(tr("Feature ID"), kFeatureIdLabel);
    int pick = 0;
    for (int i = 0; i < layer->fields.size(); ++i) {
        m_labelCombo->addItem(layer->fields.at(i), i);
        if (pick == 0 && layer->fields.at(i).contains(QLatin1String("name"), Qt::CaseInsensitive))
            pick = i + 1;
    }
    m_labelCombo->setCurrentIndex(pick);
    m_units->setText(
        tr("Layer unit: %1 · Project unit: %2. Coordinates are imported as the file stores them.")
            .arg(layer->unit.isEmpty() ? tr("not given") : layer->unit,
                 m_projectUnit.isEmpty() ? tr("not given") : m_projectUnit));
    m_features->removeRows(0, m_features->rowCount());
    for (int r = 0; r < layer->features.size(); ++r)
        m_features->appendRow({new QStandardItem, new QStandardItem});
    relabel_();
    m_featureView->setCurrentIndex(m_features->index(0, 0));
    m_featureView->selectRow(0);
}

void SectionGisImportDialog::relabel_()
{
    const sg::GisSectionLayer *layer = layer_();
    if (!layer)
        return;
    const int field = m_labelCombo->currentData().toInt();
    for (int r = 0; r < layer->features.size() && r < m_features->rowCount(); ++r) {
        const sg::GisSectionFeature &f = layer->features.at(r);
        QString label = field == kFeatureIdLabel ? QString() : f.values.value(field);
        if (label.isEmpty())
            label = tr("Feature %1").arg(f.fid);
        if (f.parts > 1)
            label = tr("%1 (part %2 of %3)").arg(label).arg(f.part).arg(f.parts);
        // Every listed feature has two points at least.
        QString geometry =
            (f.ring ? tr("Polygon, %1 points") : tr("Line, %1 points")).arg(f.points.size());
        if (f.hasZ)
            geometry += tr(", with Z");
        m_features->item(r, 0)->setText(label);
        m_features->item(r, 1)->setText(geometry);
    }
}

void SectionGisImportDialog::showFeature_()
{
    // Distance along a ring means nothing, and a line without z has no elevation to read by it;
    // a surveyed line with z is read that way unless the user says otherwise.
    const sg::GisSectionFeature *f = feature_();
    const bool distanceZ = f && !f->ring && f->hasZ;
    auto *items = qobject_cast<QStandardItemModel *>(m_axesCombo->model());
    const int dz = m_axesCombo->findData(int(sg::GisSectionAxes::DistanceZ));
    if (items && dz >= 0)
        items->item(dz)->setEnabled(distanceZ);
    {
        QSignalBlocker block(m_axesCombo);
        m_axesCombo->setCurrentIndex(m_axesCombo->findData(
            int(distanceZ ? sg::GisSectionAxes::DistanceZ : sg::GisSectionAxes::XY)));
    }
    refreshPreview_();
}

void SectionGisImportDialog::refreshPreview_()
{
    m_vertices.clear();
    const sg::GisSectionLayer *layer = layer_();
    const sg::GisSectionFeature *f = feature_();
    const auto axes = sg::GisSectionAxes(m_axesCombo->currentData().toInt());
    m_open = f && !f->ring ? true : m_currentOpen;
    QVector<sg::SectionVertex> boundary;
    QString message;
    if (!f) {
        message = tr("Pick a feature.");
    } else if (axes == sg::GisSectionAxes::DistanceZ && layer->geographic) {
        message = tr("Distance along the line needs projected coordinates; this layer's are in "
                     "degrees.");
    } else {
        boundary = sg::gisFeatureBoundary(*f, axes);
        if (boundary.isEmpty())
            message = tr("This feature has no height to make a section from.");
    }
    if (!boundary.isEmpty()) {
        const sg::FittedBoundary fit = sg::fitBoundaryToEngine(boundary, m_open);
        m_preview->setParams({fit.ok() ? fit.vertices : boundary, 1.0, m_open});
        const sg::SectionValidation &v = m_preview->validation();
        if (!fit.ok())
            message =
                v.message.isEmpty() ? tr("The engine cannot compile this boundary.") : v.message;
        else if (fit.simplified())
            message = tr("Simplified from %1 to %2 vertices to fit the engine's budget of %3 "
                         "pieces.")
                          .arg(fit.sourceCount)
                          .arg(fit.vertices.size())
                          .arg(v.piecesMax);
        else
            message = tr("%1 vertices, %2 of %3 pieces.")
                          .arg(fit.vertices.size())
                          .arg(v.piecesUsed)
                          .arg(v.piecesMax);
        if (fit.ok())
            m_vertices = fit.vertices;
    } else {
        m_preview->setParams({{}, 1.0, m_open});
    }
    m_message->setText(message);
    m_message->setStyleSheet(m_vertices.isEmpty() ? ui::theme::errorTextStyle() : QString());
    m_importButton->setEnabled(!m_vertices.isEmpty());
    m_canvas->zoomToExtents();
}

} // namespace openswmmvis::sectionview
