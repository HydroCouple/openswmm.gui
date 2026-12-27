/**
 * @file      terraintoolbar.cpp
 * @brief     Toolbar for selecting an active DTM raster and setting node/link invert offsets used
 *            during interactive editing.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "core/swmmunits.h"
#include "ui/toolbars/terraintoolbar.h"
#include "core/unitsystem.h"
#include "layers/gisrasterlayer.h"
#include "layers/openswmmvislayer.h"
#include "map/mapcanvas.h"
#include "ui/theme/iconfactory.h"
#include "ui/toolbars/ribbongroup.h"
#include "ui/widgets/overlaychrome.h" // overlayFixedFont: the spin box's fixed font (spec section 8)

#include <QAction>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QSizePolicy>
#include <QSlider>
#include <QStandardItemModel>

namespace swmmunits = openswmmvis::core::units;

static const int kNoneIndex = 0;
static const int kOnlineRole = Qt::UserRole + 1; // the DEM list's Mapterhorn, not a raster

TerrainToolbar::TerrainToolbar(const QString &title, QWidget *parent) : QToolBar(title, parent)
{
    setObjectName(QStringLiteral("toolBarTerrain"));
    setMovable(true);

    // Iteration 3 — the terrain controls live inside captioned ribbon
    // groups (its own contextual "Terrain" tab), not a flat toolbar
    // sliver: Active Terrain | Vertical Units | Invert Offsets, with a
    // trailing spacer left-packing the Fixed-width groups. Interface
    // modernization V3: each picker sits under a small hint label and the
    // two offsets take one row each, so the row holds at most two rows.
    using openswmmvis::ui::RibbonGroup;
    auto *groupTerrain = new RibbonGroup(tr("Active Terrain"), this);
    auto *groupUnits = new RibbonGroup(tr("Vertical Units"), this);
    auto *groupOffsets = new RibbonGroup(tr("Invert Offsets"), this);

    // ── DEM selector ──────────────────────────────────────────────────────────
    m_terrainCombo = new QComboBox(this);
    m_terrainCombo->setObjectName(QStringLiteral("terrainDemCombo"));
    m_terrainCombo->setToolTip(
        tr("Active terrain raster used for Z sampling and invert elevation estimation."));
    m_terrainCombo->setMinimumWidth(160);
    m_terrainCombo->setFixedHeight(openswmmvis::ui::kRibbonStackRowHeight);
    m_terrainCombo->setEnabled(false);
    m_terrainCombo->addItem(tr("(none)"), QVariant::fromValue<quintptr>(0));
    groupTerrain->addLabeledWidget(tr("DEM"), m_terrainCombo);

    m_saveOnlineAction =
        new QAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("SaveOnlineTerrain")),
                    tr("Save &Online Terrain as Raster…"), this);
    m_saveOnlineAction->setObjectName(QStringLiteral("actionSaveOnlineTerrain"));
    m_saveOnlineAction->setToolTip(
        tr("Download the worldwide terrain of an area and add it to the project as a raster, to "
           "make a rough 2D mesh from. The map needs a real-world coordinate system."));
    m_saveOnlineAction->setEnabled(false);
    groupTerrain->addAction(m_saveOnlineAction);

    // ── Vertical unit transformation chain: DEM unit → [factor] → model unit ──
    auto *unitChain = new QWidget(this);
    auto *unitRow = new QHBoxLayout(unitChain);
    unitRow->setContentsMargins(0, 0, 0, 0);
    m_verticalUnitCombo = new QComboBox(this);
    m_verticalUnitCombo->setToolTip(
        tr("Vertical unit of the DEM elevation values.\n"
           "Auto-detected from the raster CRS metadata; override when the\n"
           "detection is wrong (common for 3DEP data whose raster CRS reports\n"
           "geographic lat/lon but whose Z values are in meters)."));
    m_verticalUnitCombo->addItem(tr("m (meters)"), QStringLiteral("m"));
    m_verticalUnitCombo->addItem(tr("ft (feet)"), QStringLiteral("ft"));
    m_verticalUnitCombo->setFixedHeight(openswmmvis::ui::kRibbonStackRowHeight);
    m_verticalUnitCombo->setEnabled(false);
    unitRow->addWidget(m_verticalUnitCombo);

    // Conversion arrow: shows "m → ft" or "→ ft" etc.
    m_conversionLabel = new QLabel(this);
    m_conversionLabel->setMinimumWidth(60);
    unitRow->addWidget(m_conversionLabel);

    // User-editable conversion factor (auto-populated from unit combos).
    unitRow->addWidget(new QLabel(tr("\xc3\x97"), this)); // × symbol
    m_factorSpin = new QDoubleSpinBox(this);
    m_factorSpin->setRange(0.0001, 10000.0);
    m_factorSpin->setDecimals(6);
    m_factorSpin->setSingleStep(0.001);
    m_factorSpin->setValue(1.0);
    m_factorSpin->setMinimumWidth(90);
    m_factorSpin->setToolTip(tr("Multiplication factor applied to raw DEM elevation values to\n"
                                "convert them into model vertical units.\n"
                                "Auto-computed from the DEM unit and project flow units;\n"
                                "override here when the auto-detected value is incorrect.\n"
                                "ModelZ = DEM_Z \xc3\x97 factor"));
    m_factorSpin->setEnabled(false);
    unitRow->addWidget(m_factorSpin);
    groupUnits->addLabeledWidget(tr("Units"), unitChain);

    // ── Signed offsets in model vertical units, one 34 px row each ────────────
    auto *offsets = new QWidget(this);
    auto *offsetRows = new QGridLayout(offsets);
    offsetRows->setContentsMargins(0, 0, 0, 0);
    offsetRows->setHorizontalSpacing(8);
    offsetRows->setVerticalSpacing(4);
    const auto rowLabel = [offsets](const QString &text) {
        auto *label = new QLabel(text, offsets);
        label->setForegroundRole(QPalette::Mid); // hint token
        label->setMinimumWidth(74);
        return label;
    };
    for (int row = 0; row < 2; ++row)
        offsetRows->setRowMinimumHeight(row, openswmmvis::ui::kRibbonStackRowHeight);
    offsetRows->addWidget(rowLabel(tr("Node Δ")), 0, 0); // Δ (delta)
    m_nodeOffsetSpin = new QDoubleSpinBox(this);
    m_nodeOffsetSpin->setRange(-1e6, 1e6);
    m_nodeOffsetSpin->setDecimals(3);
    m_nodeOffsetSpin->setSingleStep(0.1);
    m_nodeOffsetSpin->setValue(0.0);
    m_nodeOffsetSpin->setToolTip(
        tr("Signed offset added to the converted DEM elevation to obtain the\n"
           "node invert elevation (model vertical units).\n"
           "InvertElev = DEM_Z \xc3\x97 factor + Δ\n"
           "Use a negative value to place the invert below the ground surface."));
    m_nodeOffsetSpin->setEnabled(false);
    offsetRows->addWidget(m_nodeOffsetSpin, 0, 1);
    m_nodeUnitLabel = new QLabel(this);
    m_nodeUnitLabel->setMinimumWidth(20);
    offsetRows->addWidget(m_nodeUnitLabel, 0, 2);

    offsetRows->addWidget(rowLabel(tr("Link Δ")), 1, 0); // Δ (delta)
    m_linkOffsetSpin = new QDoubleSpinBox(this);
    m_linkOffsetSpin->setRange(-1e6, 1e6);
    m_linkOffsetSpin->setDecimals(3);
    m_linkOffsetSpin->setSingleStep(0.1);
    m_linkOffsetSpin->setValue(0.0);
    m_linkOffsetSpin->setToolTip(
        tr("Signed offset added to the converted DEM elevation at each link\n"
           "endpoint.  Used to estimate upstream and downstream invert\n"
           "elevations and derive the conduit slope (model vertical units).\n"
           "InvertElev = DEM_Z \xc3\x97 factor + Δ"));
    m_linkOffsetSpin->setEnabled(false);
    offsetRows->addWidget(m_linkOffsetSpin, 1, 1);
    m_linkUnitLabel = new QLabel(this);
    m_linkUnitLabel->setMinimumWidth(20);
    offsetRows->addWidget(m_linkUnitLabel, 1, 2);
    groupOffsets->addWidget(offsets);

    // ── Profile group (iteration 4) — hosts the terrain profile-plot
    // action SWMMVis hands over via addProfileAction(), as a large face
    // like every other ribbon command (same idiom as MeshEditingToolbar's
    // groups).
    m_groupProfile = new RibbonGroup(tr("Profile"), this);

    // ── Terrain Display group (3D globe viewer P3, design spec section 8; owner 2026-12-09) ──
    // The ground opacity (how much the ground hides what lies under it; owner 2026-12-12),
    // hillshade and elevation tint of the 3D terrain. The controls edit the active
    // document's TerrainDisplayModel, the one the 3D view's terrain popover and the View tab's
    // 3D Display group (exaggeration, surface, network, world basemap, surface color) edit too;
    // disabled until setDisplayModel() binds one.
    m_groupDisplay = new RibbonGroup(tr("Terrain Display"), this);
    // Column 1: one inline row of 34, a 92-wide hint label (12) before the control.
    auto *column = new QWidget(this);
    auto *rows = new QGridLayout(column);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setHorizontalSpacing(6);
    rows->setVerticalSpacing(4); // The stack's gap: both columns' rows align.
    const auto hintLabel = [this, column](const QString &text) {
        auto *label = new QLabel(text, column);
        label->setForegroundRole(QPalette::Mid); // the ribbon's hint token
        QFont f = font();
        if (f.pointSizeF() > 0)
            f.setPointSizeF(f.pointSizeF() * 12.0 / 12.5);
        label->setFont(f);
        label->setFixedWidth(92);
        return label;
    };
    m_opacitySlider = new QSlider(Qt::Horizontal, column);
    m_opacitySlider->setObjectName(QStringLiteral("terrainDisplayOpacitySlider"));
    m_opacitySlider->setToolTip(tr("How much the ground hides what lies under it: at 100 % the "
                                   "network below the ground is hidden; lower values show it "
                                   "through."));
    m_opacitySlider->setRange(0, 100);
    m_opacitySlider->setValue(40); // the model's default (owner 2026-12-12)
    m_opacitySlider->setFixedWidth(96);
    // The value keeps the widest text's width, so the row never re-lays out while the slider
    // moves (owner 2026-12-12).
    m_opacityValue = new QLabel(QStringLiteral("100 %"), column);
    m_opacityValue->setObjectName(QStringLiteral("terrainDisplayOpacityValue"));
    m_opacityValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_opacityValue->setFixedWidth(m_opacityValue->sizeHint().width());
    m_opacityValue->setText(QStringLiteral("40 %"));
    QLabel *opacityHint = hintLabel(tr("Ground opacity")); // owner 2026-12-12
    opacityHint->setObjectName(QStringLiteral("terrainDisplayOpacityHint"));
    rows->addWidget(opacityHint, 0, 0);
    rows->addWidget(m_opacitySlider, 0, 1, Qt::AlignLeft | Qt::AlignVCenter);
    rows->addWidget(m_opacityValue, 0, 2, Qt::AlignLeft | Qt::AlignVCenter);
    rows->setRowMinimumHeight(0, openswmmvis::ui::kRibbonStackRowHeight);
    m_groupDisplay->addWidget(column);

    m_hillshadeAction = new QAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("MeshTerrain")), tr("Hillshade"), this);
    m_hillshadeAction->setObjectName(QStringLiteral("actionTerrainHillshade"));
    m_hillshadeAction->setCheckable(true);
    m_hillshadeAction->setChecked(true);
    m_hillshadeAction->setToolTip(
        tr("Shade the 3D terrain by the sun set under View ▸ 3D View ▸ Sun and Lighting."));
    m_tintAction = new QAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("ElevationBands")),
                               tr("Elevation Tint"), this);
    m_tintAction->setObjectName(QStringLiteral("actionTerrainElevationTint"));
    m_tintAction->setCheckable(true);
    m_tintAction->setToolTip(tr("Tint the 3D terrain by elevation."));
    m_groupDisplay->addStack({m_hillshadeAction, m_tintAction}); // column 2
    // Spec section 8: default fold priority, so the trailing group folds first. Folded, it lists
    // Hillshade and Elevation Tint; the opacity stays in the 3D view's popover.
    m_groupDisplay->foldToActions();
    m_groupDisplay->setEnabled(false);

    connect(m_opacitySlider, &QSlider::valueChanged, this, [this](int value) {
        m_opacityValue->setText(QStringLiteral("%1 %").arg(value));
        if (!m_syncingDisplay && m_displayModel)
            m_displayModel->setOpacity(value / 100.0);
    });
    connect(m_hillshadeAction, &QAction::toggled, this, [this](bool on) {
        if (!m_syncingDisplay && m_displayModel)
            m_displayModel->setHillshade(on);
    });
    connect(m_tintAction, &QAction::toggled, this, [this](bool on) {
        if (!m_syncingDisplay && m_displayModel)
            m_displayModel->setElevationTint(on);
    });
    // Mount the groups; leftover row width pools behind them.
    addWidget(groupTerrain);
    addWidget(groupUnits);
    addWidget(groupOffsets);
    addWidget(m_groupProfile);
    addWidget(m_groupDisplay);
    {
        auto *spacer = new QWidget(this);
        spacer->setObjectName(QStringLiteral("ribbonBarSpacer"));
        spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        spacer->setMinimumSize(0, 0);
        addWidget(spacer);
    }

    // Initialize unit labels and keep them in sync with the active project.
    updateUnitLabels();
    connect(UnitSystem::instance(), &UnitSystem::unitsChanged, this,
            [this]() { updateUnitLabels(); });

    connect(m_terrainCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &TerrainToolbar::onComboIndexChanged);

    connect(m_verticalUnitCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) {
                updateUnitLabels();
                emit verticalUnitChanged(verticalUnit());
            });

    connect(m_factorSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this](double) {
                // Factor was manually edited — notify consumers to re-read it.
                emit verticalUnitChanged(verticalUnit());
            });

    connect(m_nodeOffsetSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            &TerrainToolbar::nodeOffsetChanged);

    connect(m_linkOffsetSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            &TerrainToolbar::linkOffsetChanged);
}

void TerrainToolbar::autoDetectVerticalUnit()
{
    if (!m_verticalUnitCombo)
        return;
    GISRasterLayer *layer = activeTerrain();
    if (!layer)
        return; // no terrain — keep current selection

    const QString detected = layer->detectVerticalUnit();
    const int idx = m_verticalUnitCombo->findData(detected);
    if (idx >= 0) {
        QSignalBlocker b(m_verticalUnitCombo);
        m_verticalUnitCombo->setCurrentIndex(idx);
    }
}

void TerrainToolbar::updateUnitLabels()
{
    const QString modelUnit = UnitSystem::instance()->depthLabel();
    if (m_nodeUnitLabel)
        m_nodeUnitLabel->setText(modelUnit);
    if (m_linkUnitLabel)
        m_linkUnitLabel->setText(modelUnit);

    const QString demUnit = verticalUnit();
    if (m_conversionLabel) {
        const QString text = (demUnit == modelUnit) ? tr("→ %1").arg(modelUnit)
                                                    : tr("%1 → %2").arg(demUnit, modelUnit);
        m_conversionLabel->setText(text);
    }

    // Auto-populate the factor spin from unit combo + project units.
    // The signal blocker suppresses notification; this replaces a manual override too.
    if (m_factorSpin) {
        const double rasterToSI = (demUnit == QLatin1String("ft")) ? swmmunits::kFtToM : 1.0;
        const double modelToSI = UnitSystem::instance()->isSI() ? 1.0 : swmmunits::kFtToM;
        QSignalBlocker b(m_factorSpin);
        m_factorSpin->setValue(rasterToSI / modelToSI);
    }
}

GISRasterLayer *TerrainToolbar::activeTerrain() const
{
    if (!m_terrainCombo || m_terrainCombo->currentIndex() == kNoneIndex)
        return nullptr;
    const quintptr ptr = m_terrainCombo->currentData().value<quintptr>();
    return reinterpret_cast<GISRasterLayer *>(ptr);
}

double TerrainToolbar::nodeOffset() const
{
    return m_nodeOffsetSpin ? m_nodeOffsetSpin->value() : 0.0;
}

double TerrainToolbar::linkOffset() const
{
    return m_linkOffsetSpin ? m_linkOffsetSpin->value() : 0.0;
}

QString TerrainToolbar::verticalUnit() const
{
    if (!m_verticalUnitCombo)
        return QStringLiteral("m");
    return m_verticalUnitCombo->currentData().toString();
}

double TerrainToolbar::verticalToModelFactor() const
{
    if (m_factorSpin)
        return m_factorSpin->value();
    // Fallback when spin is not yet constructed.
    const double rasterToSI = (verticalUnit() == QLatin1String("ft")) ? swmmunits::kFtToM : 1.0;
    const double modelToSI = UnitSystem::instance()->isSI() ? 1.0 : swmmunits::kFtToM;
    return rasterToSI / modelToSI;
}

void TerrainToolbar::rebindCanvas(MapCanvas *canvas)
{
    // A null → null call still rebuilds: the QPointer goes null when the
    // canvas is destroyed and the combo must not keep naming its layers.
    if (m_canvas == canvas && canvas)
        return;

    // Null when the old canvas is already gone — nothing to disconnect.
    if (m_canvas) {
        disconnect(m_canvas, &MapCanvas::layerAdded, this, &TerrainToolbar::onLayerAdded);
        disconnect(m_canvas, &MapCanvas::layerRemoved, this, &TerrainToolbar::onLayerRemoved);
        disconnect(m_canvas, &QObject::destroyed, this, nullptr);
    }

    m_canvas = canvas;

    const bool active = (m_canvas != nullptr);
    if (m_canvas) {
        connect(m_canvas, &MapCanvas::layerAdded, this, &TerrainToolbar::onLayerAdded,
                Qt::UniqueConnection);
        connect(m_canvas, &MapCanvas::layerRemoved, this, &TerrainToolbar::onLayerRemoved,
                Qt::UniqueConnection);
        connect(m_canvas, &QObject::destroyed, this, [this]() { rebindCanvas(nullptr); });
    }
    m_terrainCombo->setEnabled(active);
    m_verticalUnitCombo->setEnabled(active);
    m_factorSpin->setEnabled(active);
    m_nodeOffsetSpin->setEnabled(active);
    m_linkOffsetSpin->setEnabled(active);

    rebuildCombo();
}

void TerrainToolbar::restoreState(const QString &terrainLayerPath, double nodeOff, double linkOff,
                                  const QString &vertUnit)
{
    {
        QSignalBlocker b(m_nodeOffsetSpin);
        m_nodeOffsetSpin->setValue(nodeOff);
    }
    {
        QSignalBlocker b(m_linkOffsetSpin);
        m_linkOffsetSpin->setValue(linkOff);
    }

    if (terrainLayerPath.isEmpty()) {
        QSignalBlocker b(m_terrainCombo);
        m_terrainCombo->setCurrentIndex(kNoneIndex);
    } else {
        // Find the raster layer whose filePath matches the stored path.
        bool found = false;
        for (int i = 1; i < m_terrainCombo->count(); ++i) {
            const quintptr ptr = m_terrainCombo->itemData(i).value<quintptr>();
            auto *layer = reinterpret_cast<GISRasterLayer *>(ptr);
            if (layer && layer->filePath() == terrainLayerPath) {
                QSignalBlocker b(m_terrainCombo);
                m_terrainCombo->setCurrentIndex(i);
                found = true;
                break;
            }
        }
        if (!found) {
            QSignalBlocker b(m_terrainCombo);
            m_terrainCombo->setCurrentIndex(kNoneIndex);
        }
    }

    m_shownIndex = m_terrainCombo->currentIndex();

    // Restore vertical unit; fall back to auto-detect if not saved.
    if (!vertUnit.isEmpty()) {
        const int idx = m_verticalUnitCombo->findData(vertUnit);
        if (idx >= 0) {
            QSignalBlocker b(m_verticalUnitCombo);
            m_verticalUnitCombo->setCurrentIndex(idx);
        }
    } else {
        autoDetectVerticalUnit();
    }
    updateUnitLabels();
}

void TerrainToolbar::onLayerAdded(OpenSWMMVisLayer *layer)
{
    if (!qobject_cast<GISRasterLayer *>(layer))
        return;
    rebuildCombo();
}

void TerrainToolbar::onLayerRemoved(OpenSWMMVisLayer *layer)
{
    if (!qobject_cast<GISRasterLayer *>(layer))
        return;

    // If the removed layer was active, reset to "(none)" before rebuilding.
    if (activeTerrain() == qobject_cast<GISRasterLayer *>(layer)) {
        QSignalBlocker b(m_terrainCombo);
        m_terrainCombo->setCurrentIndex(kNoneIndex);
        emit activeTerrainChanged(nullptr);
    }
    rebuildCombo();
}

void TerrainToolbar::onComboIndexChanged(int index)
{
    if (m_terrainCombo->itemData(index, kOnlineRole).toBool()) {
        // Not a raster yet: the list shows the terrain there is until the download is one.
        QSignalBlocker b(m_terrainCombo);
        m_terrainCombo->setCurrentIndex(m_shownIndex);
        emit onlineTerrainRequested();
        return;
    }
    m_shownIndex = index;
    // Remember a deliberate "(none)" pick so rebuildCombo never overrides
    // it with the auto-selection below.
    m_userChoseNone = (index == kNoneIndex);
    autoDetectVerticalUnit(); // update unit combo to match new terrain
    updateUnitLabels();
    emit activeTerrainChanged(activeTerrain());
    emit verticalUnitChanged(verticalUnit());
}

void TerrainToolbar::rebuildCombo()
{
    GISRasterLayer *previous = activeTerrain();

    QSignalBlocker b(m_terrainCombo);
    m_terrainCombo->clear();
    m_terrainCombo->addItem(tr("(none)"), QVariant::fromValue<quintptr>(0));
    m_shownIndex = kNoneIndex;

    if (!m_canvas)
        return;

    int restoreIndex = kNoneIndex;
    int firstRaster = kNoneIndex;
    for (OpenSWMMVisLayer *l : m_canvas->layers()) {
        auto *raster = qobject_cast<GISRasterLayer *>(l);
        if (!raster)
            continue;
        m_terrainCombo->addItem(raster->name(),
                                QVariant::fromValue<quintptr>(reinterpret_cast<quintptr>(raster)));
        if (raster == previous)
            restoreIndex = m_terrainCombo->count() - 1;
        if (firstRaster == kNoneIndex)
            firstRaster = m_terrainCombo->count() - 1;
    }
    m_terrainCombo->addItem(tr("Online terrain (Mapterhorn)"), QVariant::fromValue<quintptr>(0));
    m_terrainCombo->setItemData(m_terrainCombo->count() - 1, true, kOnlineRole);
    syncOnlineAvailable();

    // Iteration 4 — auto-select the first DEM when nothing is chosen yet,
    // so hover-Z sampling works the moment a raster is added. A deliberate
    // "(none)" pick (m_userChoseNone) is respected.
    if (restoreIndex == kNoneIndex && !m_userChoseNone)
        restoreIndex = firstRaster;

    m_terrainCombo->setCurrentIndex(restoreIndex);
    m_shownIndex = restoreIndex;

    // Emit only if the active layer actually changed. The combo signal is
    // blocked, so mirror onComboIndexChanged's unit refresh here.
    GISRasterLayer *current = activeTerrain();
    if (current != previous) {
        autoDetectVerticalUnit();
        updateUnitLabels();
        emit activeTerrainChanged(current);
        emit verticalUnitChanged(verticalUnit());
    }
}

void TerrainToolbar::addProfileAction(QAction *action)
{
    if (action && m_groupProfile)
        m_groupProfile->addAction(action);
}

void TerrainToolbar::setDisplayModel(openswmmvis::scene::TerrainDisplayModel *model)
{
    if (m_displayModel)
        disconnect(m_displayModel, nullptr, this, nullptr);
    m_displayModel = model;
    if (model) {
        connect(model, &openswmmvis::scene::TerrainDisplayModel::displayChanged, this,
                &TerrainToolbar::syncDisplayFromModel);
        syncDisplayFromModel();
        connect(model, &openswmmvis::scene::TerrainDisplayModel::groundChoicesChanged, this,
                &TerrainToolbar::syncOnlineAvailable);
    }
    syncOnlineAvailable();
    m_groupDisplay->setEnabled(model != nullptr);
}

void TerrainToolbar::syncOnlineAvailable()
{
    const bool available = m_displayModel && m_displayModel->onlineAvailable();
    m_saveOnlineAction->setEnabled(available);
    auto *items = qobject_cast<QStandardItemModel *>(m_terrainCombo->model());
    for (int i = 0; items && i < m_terrainCombo->count(); ++i) {
        if (!m_terrainCombo->itemData(i, kOnlineRole).toBool())
            continue;
        items->item(i)->setEnabled(available);
        m_terrainCombo->setItemData(
            i,
            available ? tr("Download the model's area from Mapterhorn and use it as the DEM. "
                           "Picked again, it is downloaded afresh.")
                      : tr("Online terrain needs a map with a real-world coordinate system."),
            Qt::ToolTipRole);
    }
}

void TerrainToolbar::syncDisplayFromModel()
{
    if (!m_displayModel)
        return;
    m_syncingDisplay = true;
    m_opacitySlider->setValue(qRound(m_displayModel->opacity() * 100.0));
    m_hillshadeAction->setChecked(m_displayModel->hillshade());
    m_tintAction->setChecked(m_displayModel->elevationTint());
    m_syncingDisplay = false;
}
