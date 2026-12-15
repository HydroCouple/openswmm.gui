/**
 * @file      imagerysymbologypanel.cpp
 * @brief     The Symbology of an imagery layer: the "Drape on" drop-down (stream I2).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/panels/imagerysymbologypanel.h"

#include "layers/scenesurface.h"

#include <QComboBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QStandardItemModel>
#include <QVBoxLayout>

namespace openswmmvis::ui
{

namespace
{

constexpr int kKindRole = Qt::UserRole;        ///< A row's SceneSurface::Kind.
constexpr int kTerrainRole = Qt::UserRole + 1; ///< A terrain row's file; empty otherwise.

SceneSurface surfaceOfRow(const QComboBox *combo, int row)
{
    SceneSurface surface;
    surface.kind = SceneSurface::Kind(combo->itemData(row, kKindRole).toInt());
    surface.terrainPath = combo->itemData(row, kTerrainRole).toString();
    return surface;
}

/*! \brief Adds a row; grayed with \p reason as its tooltip when \p reason is not empty. */
void addRow(QComboBox *combo, const QString &text, const SceneSurface &surface, const QString &tip,
            const QString &reason = {})
{
    combo->addItem(text);
    const int row = combo->count() - 1;
    combo->setItemData(row, int(surface.kind), kKindRole);
    combo->setItemData(row, surface.terrainPath, kTerrainRole);
    combo->setItemData(row, reason.isEmpty() ? tip : reason, Qt::ToolTipRole);
    if (!reason.isEmpty())
        if (auto *items = qobject_cast<QStandardItemModel *>(combo->model()))
            if (QStandardItem *item = items->item(row))
                item->setEnabled(false);
}

} // namespace

ImagerySymbologyPanel::ImagerySymbologyPanel(OpenSWMMVisLayer *layer, QWidget *parent)
    : QWidget(parent), m_layer(layer)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    auto *group = new QGroupBox(tr("3D display"), this);
    auto *form = new QFormLayout(group);
    m_combo = new QComboBox(group);
    m_combo->setToolTip(tr("The surface this layer's imagery lies on in the 3D view."));
    form->addRow(new QLabel(tr("Drape on"), group), m_combo);
    root->addWidget(group);
    root->addStretch(1);

    connect(m_combo, &QComboBox::currentIndexChanged, this, &ImagerySymbologyPanel::chosen);
    if (m_layer)
        connect(m_layer, &OpenSWMMVisLayer::sceneSurfaceChanged, this,
                &ImagerySymbologyPanel::refill);
    refill();
}

void ImagerySymbologyPanel::setTerrainDisplay(scene::TerrainDisplayModel *model)
{
    if (m_model == model)
        return;
    if (m_model)
        disconnect(m_model, nullptr, this, nullptr);
    m_model = model;
    if (m_model)
        connect(m_model, &scene::TerrainDisplayModel::groundChoicesChanged, this,
                &ImagerySymbologyPanel::refill);
    refill();
}

void ImagerySymbologyPanel::refill()
{
    using Kind = SceneSurface::Kind;
    const bool filling = std::exchange(m_filling, true);
    const SceneSurface current = m_layer ? m_layer->sceneSurface() : SceneSurface{};
    m_combo->clear();
    addRow(m_combo, tr("Follow the 3D Display's Ground"), SceneSurface{},
           tr("The imagery lies on the Ground chosen in the View tab's 3D Display group."));
    bool terrainOffered = false;
    if (m_model)
        for (const scene::TerrainChoice &choice : m_model->terrainChoices()) {
            terrainOffered = terrainOffered || choice.path == current.terrainPath;
            addRow(m_combo, tr("Terrain: %1").arg(choice.name),
                   SceneSurface{Kind::Terrain, choice.path},
                   tr("The imagery lies on this terrain: %1").arg(choice.path));
        }
    if (current.kind == Kind::Terrain && !terrainOffered)
        addRow(
            m_combo,
            tr("Terrain: %1 (not in this project)").arg(QFileInfo(current.terrainPath).fileName()),
            current, QString(),
            tr("This terrain is not in this project: the imagery follows the Ground until it "
               "is loaded again."));
    const bool mesh = m_model && m_model->meshAvailable();
    addRow(m_combo, tr("2D mesh bed"), SceneSurface{Kind::MeshBed},
           tr("The imagery lies on the 2D mesh's bed alone; the flat plane around the mesh keeps "
              "the surface color."),
           mesh ? QString() : tr("There is no 2D mesh in this project."));
    addRow(m_combo, tr("Flat plane"), SceneSurface{Kind::FlatPlane},
           tr("The imagery lies flat at the model's lowest elevation."));
    addRow(m_combo, tr("Not shown in 3D"), SceneSurface{Kind::Hidden},
           tr("The layer draws on the 2D map only."));
    for (int row = 0; row < m_combo->count(); ++row)
        if (surfaceOfRow(m_combo, row) == current) {
            m_combo->setCurrentIndex(row);
            break;
        }
    m_combo->setEnabled(m_layer != nullptr);
    m_filling = filling;
}

void ImagerySymbologyPanel::chosen(int row)
{
    if (m_filling || !m_layer || row < 0 || row >= m_combo->count())
        return;
    m_layer->setSceneSurface(surfaceOfRow(m_combo, row));
}

} // namespace openswmmvis::ui
