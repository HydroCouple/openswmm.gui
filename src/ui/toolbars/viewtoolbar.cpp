/**
 * @file      viewtoolbar.cpp
 * @brief     The View ribbon tab's bar (include/ui/toolbars/viewtoolbar.h).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/toolbars/viewtoolbar.h"

#include "ui/theme/iconfactory.h"
#include "ui/toolbars/ribbongroup.h"
#include "ui/widgets/overlaychrome.h" // overlayFixedFont: the spin box's fixed font (spec section 8)

#include <QAction>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QSizePolicy>
#include <QSlider>
#include <QStandardItemModel>
#include <QToolButton>

#include <algorithm>
#include <utility>

namespace openswmmvis::ui
{

namespace
{

/*! \brief P4.7 (R23): Surface Color's icon, a rounded swatch of \p color; without one (the 2D
 *  map's background) white, outlined. */
QIcon surfaceSwatch(const QColor &color)
{
    QPixmap pixmap(32, 32);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor(0, 0, 0, 90), 2.0));
    painter.setBrush(color.isValid() ? color : QColor(Qt::white));
    painter.drawRoundedRect(QRectF(4, 4, 24, 24), 5, 5);
    return QIcon(pixmap);
}

constexpr int kTerrainPathRole =
    Qt::UserRole + 1; ///< A Ground row's terrain file; empty otherwise.

/*! \brief Grays \p row of \p combo with \p reason as its tooltip, or makes it selectable again
 *  with \p tip. */
void setRowApplies(QComboBox *combo, int row, const QString &reason, const QString &tip = {})
{
    if (auto *items = qobject_cast<QStandardItemModel *>(combo->model()))
        if (QStandardItem *item = items->item(row))
            item->setEnabled(reason.isEmpty());
    combo->setItemData(row, reason.isEmpty() ? tip : reason, Qt::ToolTipRole);
}

} // namespace

ViewToolbar::ViewToolbar(const QString &title, QWidget *parent) : QToolBar(title, parent)
{
    using scene::HeightSource;
    using scene::TerrainDisplayModel;
    setObjectName(QStringLiteral("toolBarView"));
    setMovable(true);

    m_groupRenderer = new RibbonGroup(tr("Renderer"), this);

    // ── 3D Display: the settings that apply with or without a terrain. Second in the row so it
    //    folds late (trailing groups fold first); folded, it lists World Basemap and Surface Color
    //    while the exaggeration and the ground opacity stay in the 3D view's popover.
    m_groupDisplay = new RibbonGroup(tr("3D Display"), this);
    m_exaggerationSpin = new QDoubleSpinBox(this);
    m_exaggerationSpin->setObjectName(QStringLiteral("terrainDisplayExaggerationSpin"));
    m_exaggerationSpin->setToolTip(tr("Vertical exaggeration of the 3D scene."));
    m_exaggerationSpin->setRange(TerrainDisplayModel::kMinExaggeration,
                                 TerrainDisplayModel::kMaxExaggeration);
    m_exaggerationSpin->setDecimals(1);
    m_exaggerationSpin->setSingleStep(0.5);
    m_exaggerationSpin->setSuffix(QStringLiteral("×"));
    m_exaggerationSpin->setKeyboardTracking(false);
    m_exaggerationSpin->setFont(overlayFixedFont(12.0));
    m_exaggerationSpin->setFixedSize(74, 26);
    m_groupDisplay->addLabeledWidget(tr("Exaggeration"), m_exaggerationSpin);

    m_surfaceCombo = new QComboBox(this);
    m_surfaceCombo->setObjectName(QStringLiteral("viewSurfaceCombo"));
    m_surfaceCombo->setToolTip(
        tr("The ground of the 3D view: a terrain of the project, the bed of its 2D mesh, or a "
           "flat plane at the lowest elevation of the model. Choosing a terrain also makes it the "
           "active terrain. A change of the ground's kind resets Network and 2D mesh to that "
           "ground's usual placements."));
    m_surfaceCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_surfaceCombo->setFixedHeight(kRibbonStackRowHeight);
    m_groupDisplay->addLabeledWidget(tr("Ground"), m_surfaceCombo);

    m_beyondCheck = new QCheckBox(tr("Online terrain"), this);
    m_beyondCheck->setObjectName(QStringLiteral("viewOnlineBeyondCheck"));
    m_beyondCheck->setFixedHeight(kRibbonStackRowHeight);
    m_groupDisplay->addLabeledWidget(tr("Beyond the terrain"), m_beyondCheck);

    // Owner 2026-12-12: how much the ground hides what lies under it; NetworkPass draws the hidden
    // network at 1 - it. The Terrain tab's slider edits the same value.
    auto *opacityBox = new QWidget(this);
    auto *opacityRow = new QHBoxLayout(opacityBox);
    opacityRow->setContentsMargins(0, 0, 0, 0);
    opacityRow->setSpacing(6);
    m_opacitySlider = new QSlider(Qt::Horizontal, opacityBox);
    m_opacitySlider->setObjectName(QStringLiteral("viewGroundOpacitySlider"));
    m_opacitySlider->setToolTip(tr("How much the ground hides what lies under it: at 100 % the "
                                   "network below the ground is hidden; lower values show it "
                                   "through."));
    m_opacitySlider->setRange(0, 100);
    m_opacitySlider->setValue(40); // the model's default
    m_opacitySlider->setFixedWidth(96);
    // The value keeps the widest text's width, so the group's row never re-lays out (jitters)
    // while the slider moves (owner 2026-12-12).
    m_opacityValue = new QLabel(QStringLiteral("100 %"), opacityBox);
    m_opacityValue->setObjectName(QStringLiteral("viewGroundOpacityValue"));
    m_opacityValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_opacityValue->setFixedWidth(m_opacityValue->sizeHint().width());
    m_opacityValue->setText(QStringLiteral("40 %"));
    opacityRow->addWidget(m_opacitySlider, 0, Qt::AlignVCenter);
    opacityRow->addWidget(m_opacityValue, 0, Qt::AlignVCenter);
    opacityBox->setFixedHeight(kRibbonStackRowHeight);
    m_groupDisplay->addLabeledWidget(tr("Ground opacity"), opacityBox);

    // P4.7 (R17): where a ground puts the network.
    m_networkCombo = new QComboBox(this);
    m_networkCombo->setObjectName(QStringLiteral("terrainNetworkPlacementCombo"));
    m_networkCombo->setToolTip(
        tr("Where the 3D view draws the network. On the ground drapes it with the 2D symbols, "
           "flat on the plane when that is the ground. At invert elevations stands it at the "
           "model's elevations, what the ground hides ghosted; with the ground see-through it is "
           "drawn on top."));
    m_networkCombo->addItem(tr("On the ground"));
    m_networkCombo->addItem(tr("At invert elevations"));
    m_networkCombo->addItem(tr("At invert elevations, ground see-through"));
    m_networkCombo->setFixedHeight(kRibbonStackRowHeight);
    m_groupDisplay->addLabeledWidget(tr("Network"), m_networkCombo);

    // Mesh drape (owner 2026-12-09): where the 2D mesh and its results go.
    m_meshCombo = new QComboBox(this);
    m_meshCombo->setObjectName(QStringLiteral("viewMeshPlacementCombo"));
    m_meshCombo->setToolTip(
        tr("Where the 3D view draws a 2D mesh and its results. On the ground paints the cells, "
           "the edges and the vertices onto the ground, so its bumps never cut them; arrows, "
           "streaks and particles follow the ground. At its bed elevations stands the mesh at its "
           "own bed, a terrain or not: where the bed differs from the terrain, the difference "
           "shows."));
    m_meshCombo->addItem(tr("On the ground"));
    m_meshCombo->addItem(tr("At its bed elevations"));
    m_meshCombo->setFixedHeight(kRibbonStackRowHeight);
    m_groupDisplay->addLabeledWidget(tr("2D mesh"), m_meshCombo);

    // P4.7 (R23): the bundled world under the 3D imagery (off by default) and the surface color
    // shown without it.
    m_worldAction =
        new QAction(IconFactory::icon(QStringLiteral("Globe")), tr("World Basemap"), this);
    m_worldAction->setObjectName(QStringLiteral("actionTerrainWorldBasemap"));
    m_worldAction->setCheckable(true);
    m_worldAction->setToolTip(tr("Show the bundled world map under the 3D imagery. Off, the "
                                 "surface color shows where no imagery covers."));
    m_surfaceAction = new QAction(surfaceSwatch(QColor()), tr("Surface Color"), this);
    m_surfaceAction->setObjectName(QStringLiteral("actionTerrainSurfaceColor"));
    m_surfaceAction->setToolTip(tr("Color of the 3D surface where no imagery covers it, without "
                                   "the world basemap. Until one is chosen, the 2D map's "
                                   "background."));
    // Owner 2026-12-09: the swatch's menu also returns the surface to the 2D map's background
    // (R23 had no way back once a color was chosen).
    m_chooseSurfaceAction = new QAction(tr("Choose Color…"), this);
    m_chooseSurfaceAction->setObjectName(QStringLiteral("actionTerrainSurfaceChooseColor"));
    m_followMapAction = new QAction(tr("Follow the Map Background"), this);
    m_followMapAction->setObjectName(QStringLiteral("actionTerrainSurfaceFollowMap"));
    m_followMapAction->setCheckable(true);
    m_followMapAction->setToolTip(tr("Color the 3D surface with the 2D map's background."));
    auto *surfaceMenu = new QMenu(this);
    surfaceMenu->addAction(m_chooseSurfaceAction);
    surfaceMenu->addAction(m_followMapAction);
    m_surfaceAction->setMenu(surfaceMenu);
    const QList<QToolButton *> stack = m_groupDisplay->addStack({m_worldAction, m_surfaceAction});
    if (stack.size() == 2)
        stack.at(1)->setPopupMode(QToolButton::MenuButtonPopup);
    m_groupDisplay->foldToActions();
    m_groupDisplay->setEnabled(false);

    m_groupView3D = new RibbonGroup(tr("3D View"), this);
    m_groupLighting = new RibbonGroup(tr("Lighting"), this);
    m_groupWindow = new RibbonGroup(tr("Window"), this);

    connect(m_exaggerationSpin, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        if (!m_syncingDisplay && m_displayModel)
            m_displayModel->setExaggeration(value);
    });
    connect(m_opacitySlider, &QSlider::valueChanged, this, [this](int value) {
        m_opacityValue->setText(QStringLiteral("%1 %").arg(value));
        if (!m_syncingDisplay && m_displayModel)
            m_displayModel->setOpacity(value / 100.0);
    });
    connect(m_surfaceCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (m_syncingDisplay || !m_displayModel || index < 0)
            return;
        const auto kind = HeightSource(m_surfaceCombo->itemData(index).toInt());
        if (kind == HeightSource::Terrain)
            m_displayModel->chooseTerrain(
                m_surfaceCombo->itemData(index, kTerrainPathRole).toString());
        else
            m_displayModel->setHeightSource(kind);
    });
    connect(m_beyondCheck, &QCheckBox::toggled, this, [this](bool on) {
        if (!m_syncingDisplay && m_displayModel)
            m_displayModel->setOnlineBeyond(on);
    });
    connect(m_networkCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (!m_syncingDisplay && m_displayModel && index >= 0)
            m_displayModel->setNetworkPlacement(scene::NetworkPlacement(index));
    });
    connect(m_meshCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (!m_syncingDisplay && m_displayModel && index >= 0)
            m_displayModel->setMeshPlacement(scene::MeshPlacement(index));
    });
    connect(m_worldAction, &QAction::toggled, this, [this](bool on) {
        if (!m_syncingDisplay && m_displayModel)
            m_displayModel->setWorldBasemap(on);
    });
    const auto chooseSurfaceColor = [this] {
        if (!m_displayModel)
            return;
        const QColor current = m_displayModel->surfaceColor();
        const QColor picked = QColorDialog::getColor(
            current.isValid() ? current : QColor(Qt::white), this, tr("3D Surface Color"));
        if (picked.isValid())
            m_displayModel->setSurfaceColor(picked);
    };
    connect(m_surfaceAction, &QAction::triggered, this, chooseSurfaceColor);
    connect(m_chooseSurfaceAction, &QAction::triggered, this, chooseSurfaceColor);
    connect(m_followMapAction, &QAction::triggered, this, [this] {
        if (m_displayModel)
            m_displayModel->setSurfaceColor(QColor());
        syncDisplayFromModel(); // checked again when chosen while already following
    });

    // Mount the groups; leftover row width pools behind them.
    addWidget(m_groupRenderer);
    addWidget(m_groupDisplay);
    addWidget(m_groupView3D);
    addWidget(m_groupLighting);
    addWidget(m_groupWindow);
    {
        auto *spacer = new QWidget(this);
        spacer->setObjectName(QStringLiteral("ribbonBarSpacer"));
        spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        spacer->setMinimumSize(0, 0);
        addWidget(spacer);
    }
}

void ViewToolbar::setDisplayModel(scene::TerrainDisplayModel *model)
{
    if (m_displayModel)
        disconnect(m_displayModel, nullptr, this, nullptr);
    m_displayModel = model;
    if (model) {
        connect(model, &scene::TerrainDisplayModel::displayChanged, this,
                &ViewToolbar::syncDisplayFromModel);
        connect(model, &scene::TerrainDisplayModel::sourceChanged, this,
                &ViewToolbar::syncDisplayFromModel);
        connect(model, &scene::TerrainDisplayModel::groundChoicesChanged, this,
                &ViewToolbar::syncDisplayFromModel);
        syncDisplayFromModel();
    }
    m_groupDisplay->setEnabled(model != nullptr);
}

void ViewToolbar::syncDisplayFromModel()
{
    if (!m_displayModel)
        return;
    m_syncingDisplay = true;
    m_exaggerationSpin->setValue(m_displayModel->exaggeration());
    m_opacitySlider->setValue(qRound(m_displayModel->opacity() * 100.0));
    rebuildGroundRows();
    syncOnlineBeyond();
    m_networkCombo->setCurrentIndex(int(m_displayModel->networkPlacement()));
    m_meshCombo->setCurrentIndex(int(m_displayModel->meshPlacement()));
    // The mesh on a ground that is its own bed is the mesh at its bed.
    setRowApplies(m_meshCombo, int(scene::MeshPlacement::Draped),
                  m_displayModel->heightSource() == scene::HeightSource::MeshBed
                      ? tr("The 2D mesh's bed is the ground: the mesh is drawn at its bed.")
                      : QString());
    m_worldAction->setChecked(m_displayModel->worldBasemap());
    m_surfaceAction->setIcon(surfaceSwatch(m_displayModel->surfaceColor()));
    m_followMapAction->setChecked(!m_displayModel->surfaceColor().isValid());
    m_syncingDisplay = false;
}

void ViewToolbar::syncOnlineBeyond()
{
    const bool terrain = m_displayModel->heightSource() == scene::HeightSource::Terrain &&
                         m_displayModel->hasTerrain();
    m_beyondCheck->setChecked(m_displayModel->onlineBeyond());
    m_beyondCheck->setEnabled(terrain && m_displayModel->onlineAvailable());
    m_beyondCheck->setToolTip(
        !terrain ? tr("Applies when the ground is a terrain of the project.")
        : !m_displayModel->onlineAvailable()
            ? tr("The map has no real-world coordinate system.")
            : tr("Where the terrain has no data, show worldwide heights downloaded from %1. "
                 "Elevations you assign and 2D meshes still take theirs from the project's own "
                 "terrains. The places you view that the terrain does not cover are sent to %1.")
                  .arg(scene::onlineTerrainSource().name));
}

void ViewToolbar::rebuildGroundRows()
{
    using scene::HeightSource;
    const HeightSource ground = m_displayModel->heightSource();
    // The document's terrains, with the active one when the document has not listed it.
    QList<scene::TerrainChoice> terrains = m_displayModel->terrainChoices();
    const scene::TerrainSource &active = m_displayModel->source();
    const auto isActive = [&](const scene::TerrainChoice &t) { return t.path == active.path; };
    if (m_displayModel->hasTerrain() && std::none_of(terrains.cbegin(), terrains.cend(), isActive))
        terrains.append({active.name, active.path});

    m_surfaceCombo->clear();
    int current = -1;
    for (const scene::TerrainChoice &terrain : std::as_const(terrains)) {
        m_surfaceCombo->addItem(tr("Terrain: %1").arg(terrain.name), int(HeightSource::Terrain));
        const int row = m_surfaceCombo->count() - 1;
        m_surfaceCombo->setItemData(row, terrain.path, kTerrainPathRole);
        if (ground == HeightSource::Terrain && (current < 0 || isActive(terrain)))
            current = row;
    }
    if (terrains.isEmpty()) {
        m_surfaceCombo->addItem(tr("Terrain"), int(HeightSource::Terrain));
        setRowApplies(m_surfaceCombo, 0,
                      tr("The project has no terrain. Add an elevation raster to the map to use "
                         "it as the ground."));
        if (ground == HeightSource::Terrain)
            current = 0;
    }
    m_surfaceCombo->addItem(tr("2D mesh bed"), int(HeightSource::MeshBed));
    setRowApplies(m_surfaceCombo, m_surfaceCombo->count() - 1,
                  m_displayModel->meshAvailable() ? QString() : tr("The project has no 2D mesh."),
                  tr("The bed of the 2D mesh; the flat plane outside the mesh."));
    if (ground == HeightSource::MeshBed)
        current = m_surfaceCombo->count() - 1;
    const QString service = scene::onlineTerrainSource().name;
    m_surfaceCombo->addItem(tr("Online terrain (%1)").arg(service), int(HeightSource::Online));
    setRowApplies(m_surfaceCombo, m_surfaceCombo->count() - 1,
                  m_displayModel->onlineAvailable()
                      ? QString()
                      : tr("The map has no real-world coordinate system."),
                  tr("Worldwide heights downloaded from %1, shown as the ground. Elevations you "
                     "assign and 2D meshes take theirs from the project's own terrains. The area "
                     "you view is sent to %1.")
                      .arg(service));
    if (ground == HeightSource::Online)
        current = m_surfaceCombo->count() - 1;
    m_surfaceCombo->addItem(tr("Flat plane (lowest model elevation)"),
                            int(HeightSource::ReferencePlane));
    if (ground == HeightSource::ReferencePlane)
        current = m_surfaceCombo->count() - 1;
    m_surfaceCombo->setCurrentIndex(current);
}

} // namespace openswmmvis::ui
