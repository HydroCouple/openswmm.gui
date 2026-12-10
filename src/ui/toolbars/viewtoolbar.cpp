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
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QMenu>
#include <QPainter>
#include <QSizePolicy>
#include <QToolButton>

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
    //    while the exaggeration stays in the 3D view's popover.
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
        tr("Where the 3D view takes the ground from. Automatic: the active terrain, else a 2D "
           "mesh's bed, else a reference plane at the lowest elevation of the model. Mesh bed and "
           "Reference plane force that choice; the terrain is then not used."));
    m_surfaceCombo->addItem(tr("Automatic"));
    m_surfaceCombo->addItem(tr("Mesh bed"));
    m_surfaceCombo->addItem(tr("Reference plane"));
    m_surfaceCombo->setFixedHeight(kRibbonStackRowHeight);
    m_groupDisplay->addLabeledWidget(tr("Surface"), m_surfaceCombo);

    // P4.7 (R17): where a ground puts the network.
    m_networkCombo = new QComboBox(this);
    m_networkCombo->setObjectName(QStringLiteral("terrainNetworkPlacementCombo"));
    m_networkCombo->setToolTip(
        tr("How the 3D view draws the network. Automatic drapes it on the ground (a terrain or a "
           "2D mesh) and stands it at its inverts over the reference plane. On surface drapes it "
           "with the 2D symbols, or lays it flat on the plane. At inverts stands it at the "
           "model's elevations, what the ground hides ghosted; see-through draws it on top."));
    m_networkCombo->addItem(tr("Automatic"));
    m_networkCombo->addItem(tr("On surface"));
    m_networkCombo->addItem(tr("At inverts"));
    m_networkCombo->addItem(tr("At inverts, see-through"));
    m_networkCombo->setFixedHeight(kRibbonStackRowHeight);
    m_groupDisplay->addLabeledWidget(tr("Network"), m_networkCombo);

    // Mesh drape (owner 2026-12-09): where the 2D mesh and its results go.
    m_meshCombo = new QComboBox(this);
    m_meshCombo->setObjectName(QStringLiteral("viewMeshPlacementCombo"));
    m_meshCombo->setToolTip(
        tr("How the 3D view draws a 2D mesh and its results. Automatic drapes them on the "
           "terrain and stands them at the mesh's bed without one. Draped paints the cells, the "
           "edges and the vertices onto the ground, so its bumps never cut them; arrows, streaks "
           "and particles follow the ground. At bed elevations stands the mesh at its own bed, "
           "a terrain or not."));
    m_meshCombo->addItem(tr("Automatic"));
    m_meshCombo->addItem(tr("Draped"));
    m_meshCombo->addItem(tr("At bed elevations"));
    m_meshCombo->setFixedHeight(kRibbonStackRowHeight);
    m_groupDisplay->addLabeledWidget(tr("Mesh"), m_meshCombo);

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
    connect(m_surfaceCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (!m_syncingDisplay && m_displayModel && index >= 0)
            m_displayModel->setHeightSource(HeightSource(index));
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
    m_surfaceCombo->setCurrentIndex(int(m_displayModel->heightSource()));
    m_networkCombo->setCurrentIndex(int(m_displayModel->networkPlacement()));
    m_meshCombo->setCurrentIndex(int(m_displayModel->meshPlacement()));
    m_worldAction->setChecked(m_displayModel->worldBasemap());
    m_surfaceAction->setIcon(surfaceSwatch(m_displayModel->surfaceColor()));
    m_followMapAction->setChecked(!m_displayModel->surfaceColor().isValid());
    m_syncingDisplay = false;
}

} // namespace openswmmvis::ui
