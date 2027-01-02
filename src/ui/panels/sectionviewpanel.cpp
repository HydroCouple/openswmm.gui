/**
 * @file      sectionviewpanel.cpp
 * @brief     Slices SP.4 / SP.5 (workplans/SECTION_PREVIEW_WORKPLAN.md).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/panels/sectionviewpanel.h"

#include "core/unitsystem.h"
#include "curve/curveprovider.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "sectiongeometry/sectiongeometryprovider.h"
#include "selection/selectionmanager.h"
#include "street/streetprovider.h"
#include "street/streetregistry.h"
#include "transect/transectprovider.h"
#include "transect/transectregistry.h"
#include "ui/properties/xsectshapegeom.h"
#include "ui/sectionview/parametricsection.h"
#include "ui/sectionview/sectiondepthscrubber.h"
#include "ui/sectionview/sectiongeometrycanvas.h"
#include "ui/sectionview/sectionmodelbuilders.h"
#include "ui/sectionview/sectionpreviewwidget.h"
#include "ui/sectionview/sectionstatusstrip.h"
#include "ui/sectionview/shapepoints.h"
#include "ui/sectionview/streetsection.h"
#include "ui/sectionview/transectpoints.h"

#include <openswmm/engine/openswmm_infrastructure.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_tables.h>

#include <QComboBox>
#include <QSignalBlocker>
#include <QHBoxLayout>
#include <QLabel>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include <cmath>
#include <optional>
#include <utility>

namespace openswmmvis::ui
{

using sectionview::DiagramUnits;
using sectionview::SectionDiagramModel;
using sectionview::SectionPreviewWidget;

namespace
{

/*! Unit context for the builders, read from the active project's UnitSystem.
 *  Falls back to SI when no project is bound (tests, empty app).
 * @return Copied GLOBAL UnitSystem SI/length label, default SI/m when singleton unavailable. Does
 *   not inspect bound project engine and caller must keep global project context coherent; no unit
 *   conversion/model mutation.
 */
DiagramUnits currentUnits()
{
    DiagramUnits u;
    if (auto *us = UnitSystem::instance()) {
        u.si = us->isSI();
        u.lengthLabel = us->lengthLabel();
    }
    return u;
}

constexpr int kShapeCurveType = 4; // swmm_table_get_type's CURVE_SHAPE

} // namespace

SectionViewPanel::SectionViewPanel(QWidget *parent) : QDockWidget(tr("Section View"), parent)
{
    setObjectName(QStringLiteral("dockWidgetSectionView"));
    buildUi();
    clearSelection();
}

SectionViewPanel::~SectionViewPanel() = default;

void SectionViewPanel::buildUi()
{
    auto *central = new QWidget(this);
    auto *vlay = new QVBoxLayout(central);
    vlay->setContentsMargins(4, 4, 4, 4);
    vlay->setSpacing(4);

    // Mode row — Section / Profile for links; hidden for everything else.
    auto *modeRow = new QHBoxLayout;
    modeRow->setSpacing(4);

    m_sectionBtn = new QToolButton(central);
    m_sectionBtn->setText(tr("&Section"));
    m_sectionBtn->setCheckable(true);
    m_sectionBtn->setChecked(true);
    m_sectionBtn->setToolTip(tr("Show the cross-section (1:1 true shape by default; change with "
                                "the V:H control)."));
    m_sectionBtn->setAccessibleName(tr("Show cross-section"));

    m_profileBtn = new QToolButton(central);
    m_profileBtn->setText(tr("&Profile"));
    m_profileBtn->setCheckable(true);
    m_profileBtn->setToolTip(tr("Show the longitudinal profile between the end nodes "
                                "(10:1 vertical exaggeration by default)."));
    m_profileBtn->setAccessibleName(tr("Show profile"));

    modeRow->addWidget(m_sectionBtn);
    modeRow->addWidget(m_profileBtn);
    modeRow->addStretch(1);

    // Link scale (V:H), held per mode. A cross-section is drawn at 1:1 by
    // default because any other ratio distorts the barrel's true shape; a
    // profile is drawn at 10:1 because a 0.25 % invert slope is invisible at
    // true scale. Auto is still offered: it fills the pane and STATES the
    // ratio it landed on, so the stretch is never silent. Nodes always fill
    // and carry no control.
    m_veLabel = new QLabel(tr("V:&H"), central);
    m_veCombo = new QComboBox(central);
    m_veCombo->setToolTip(tr("Scale of the link drawing (V:H), remembered per mode. 1:1 draws "
                             "the true shape (the section default); 10:1 is the profile "
                             "default; Auto fills the pane and states the achieved ratio on "
                             "the drawing."));
    m_veCombo->setAccessibleName(tr("Vertical exaggeration"));
    m_veLabel->setBuddy(m_veCombo);
    m_veCombo->addItem(tr("Auto"), 0.0);
    for (double ve : {1.0, 2.0, 5.0, 10.0, 20.0, 50.0})
        m_veCombo->addItem(tr("%1:1").arg(ve, 0, 'g', 3), ve);
    syncVeCombo();

    modeRow->addWidget(m_veLabel);
    modeRow->addWidget(m_veCombo);

    vlay->addLayout(modeRow);

    m_preview = new SectionPreviewWidget(central);
    m_preview->setPlaceholderText(tr("Select a node or link on the map to see its section."));

    // A link's cross-section: the section geometry editor's canvas, read-only, with the depth
    // scrubber filling it with water and the status strip's full values.
    m_canvasPage = new QWidget(central);
    m_canvasPage->setObjectName(QStringLiteral("sectionViewCanvasPage"));
    auto *page = new QVBoxLayout(m_canvasPage);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(4);
    m_header = new QLabel(m_canvasPage);
    m_header->setObjectName(QStringLiteral("sectionViewHeader"));
    m_header->setTextFormat(Qt::PlainText);
    m_header->setWordWrap(true);
    m_resultsLine = new QLabel(m_canvasPage);
    m_resultsLine->setObjectName(QStringLiteral("sectionViewResults"));
    m_resultsLine->setTextFormat(Qt::PlainText);
    m_resultsLine->setWordWrap(true);
    m_resultsLine->hide();
    m_canvas = new sectionview::SectionGeometryCanvas(m_canvasPage);
    m_canvas->setObjectName(QStringLiteral("sectionViewCanvas"));
    m_canvas->setAccessibleName(tr("Cross-section drawing"));
    m_canvas->setReadOnly(true);
    m_canvas->setVerticalExaggeration(m_sectionVe);
    m_scrubber = new sectionview::SectionDepthScrubber(m_canvasPage);
    m_scrubber->setObjectName(QStringLiteral("sectionViewDepth"));
    m_strip = new sectionview::SectionStatusStrip(m_canvasPage);
    m_strip->setObjectName(QStringLiteral("sectionViewStrip"));
    page->addWidget(m_header);
    page->addWidget(m_resultsLine);
    page->addWidget(m_canvas, 1);
    page->addWidget(m_scrubber);
    page->addWidget(m_strip);
    connect(m_scrubber, &sectionview::SectionDepthScrubber::depthChanged, m_canvas,
            &sectionview::SectionGeometryCanvas::setWaterDepth);

    m_stack = new QStackedWidget(central);
    m_stack->setObjectName(QStringLiteral("sectionViewStack"));
    m_stack->addWidget(m_preview);
    m_stack->addWidget(m_canvasPage);
    vlay->addWidget(m_stack, 1);

    setWidget(central);

    connect(m_sectionBtn, &QToolButton::clicked, this, [this]() { setMode(Mode::Section); });
    connect(m_profileBtn, &QToolButton::clicked, this, [this]() { setMode(Mode::Profile); });
    connect(m_veCombo, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i < 0)
            return;
        setVerticalExaggeration(m_veCombo->itemData(i).toDouble());
    });
}

void SectionViewPanel::setProject(SWMMModelLayer *layer)
{
    if (m_layer == layer)
        return;

    if (m_layer)
        disconnect(m_layer, &SWMMModelLayer::attributeChanged, this,
                   &SectionViewPanel::onObjectEditedExternally);

    m_layer = layer;

    if (m_layer)
        connect(m_layer, &SWMMModelLayer::attributeChanged, this,
                &SectionViewPanel::onObjectEditedExternally, Qt::UniqueConnection);

    clearSelection();
}

void SectionViewPanel::setMode(Mode mode)
{
    if (m_mode == mode) {
        updateModeButtons();
        return;
    }
    m_mode = mode;
    updateModeButtons();
    // Each mode carries its own ratio, so the combo has to follow the mode.
    syncVeCombo();
    refresh();
    // Section and profile are different drawings — carrying zoom across would
    // land the user somewhere arbitrary.
    m_preview->zoomToExtents();
}

void SectionViewPanel::updateModeButtons()
{
    const bool isLink = (m_objectType == SWMMObjectRef::Link);
    // Nodes have only one drawing, so the toggle would be a dead control.
    m_sectionBtn->setVisible(isLink);
    m_profileBtn->setVisible(isLink);
    m_sectionBtn->setChecked(isLink && m_mode == Mode::Section);
    m_profileBtn->setChecked(isLink && m_mode == Mode::Profile);

    // The scale control governs LINK drawings in both modes (SVX). Nodes
    // always fill the pane, so for them it would be a dead control.
    m_veLabel->setVisible(isLink);
    m_veCombo->setVisible(isLink);
}

void SectionViewPanel::setVerticalExaggeration(double ve)
{
    double &slot = (m_mode == Mode::Profile) ? m_profileVe : m_sectionVe;
    if (qFuzzyCompare(slot + 1.0, ve + 1.0))
        return;
    slot = ve;
    // The canvas draws the section only, so it holds the section's ratio (0 = its own).
    if (m_mode != Mode::Profile)
        m_canvas->setVerticalExaggeration(ve);

    // Keep the combo honest when the value is set programmatically — the same
    // state edited through two surfaces has to stay in step (CLAUDE.md §5.1).
    syncVeCombo();
    refresh();
}

void SectionViewPanel::setResultsLayer(SWMMResultsLayer *layer)
{
    if (m_results == layer)
        return;
    if (m_results)
        disconnect(m_results, nullptr, this, nullptr);
    m_results = layer;
    if (m_results) {
        // The slider's time, and a re-run or a live run's last records read into the same layer.
        connect(m_results, &SWMMResultsLayer::currentTimeStepChanged, this,
                &SectionViewPanel::showResultsDepth);
        connect(m_results, &SWMMResultsLayer::resultsOpened, this,
                &SectionViewPanel::showResultsDepth);
        connect(m_results, &SWMMResultsLayer::resultsFinalized, this,
                &SectionViewPanel::showResultsDepth);
    }
    showResultsDepth();
}

void SectionViewPanel::syncVeCombo()
{
    if (!m_veCombo)
        return;
    const int idx = m_veCombo->findData(verticalExaggeration());
    if (idx < 0 || idx == m_veCombo->currentIndex())
        return;
    // Signals blocked so this doesn't bounce straight back into
    // setVerticalExaggeration and overwrite the other mode's value.
    const QSignalBlocker block(m_veCombo);
    m_veCombo->setCurrentIndex(idx);
}

void SectionViewPanel::clearSelection()
{
    m_objectType = SWMMObjectRef::Unknown;
    m_objectName.clear();
    updateModeButtons();
    m_preview->setModel(SectionDiagramModel{});
    m_stack->setCurrentWidget(m_preview);
}

void SectionViewPanel::showObject(int objectType, const QString &name)
{
    const bool subjectChanged = (objectType != m_objectType) || (name != m_objectName);

    m_objectType = objectType;
    m_objectName = name;
    updateModeButtons();
    refresh();

    // A different object is a different drawing at a different scale, so the
    // previous zoom means nothing. Re-selecting the SAME object (e.g. a
    // selection signal re-fired after an edit) leaves the view alone.
    if (subjectChanged) {
        m_preview->zoomToExtents();
        m_canvas->zoomToExtents();
    }
}

void SectionViewPanel::onObjectEditedExternally(const QString &name)
{
    // A rename arrives as the NEW name, which won't match the displayed one;
    // that case is covered by the selection change that follows it.
    if (!m_objectName.isEmpty() && name == m_objectName)
        refresh();
}

void SectionViewPanel::refresh()
{
    if (!m_preview)
        return;

    SWMM_Engine engine = m_layer ? m_layer->engine() : nullptr;
    m_shownTransect.clear();
    if (!engine || m_objectName.isEmpty() || m_objectType == SWMMObjectRef::Unknown) {
        m_preview->setModel(SectionDiagramModel{});
        m_stack->setCurrentWidget(m_preview);
        return;
    }
    bool onCanvas = false;

    const DiagramUnits units = currentUnits();
    const QByteArray utf8 = m_objectName.toUtf8();

    switch (m_objectType) {
    case SWMMObjectRef::Link: {
        const int idx = swmm_link_index(engine, utf8.constData());
        if (idx < 0) {
            clearSelection();
            return;
        }
        if (m_mode == Mode::Profile) {
            SectionDiagramModel m = sectionview::buildLinkProfile(engine, idx, units);
            if (m_profileVe > 0.0) {
                // An explicit ratio (10:1 by default) overrides the builder's
                // automatic, which would otherwise pick a smaller value for a
                // reach that is already steep.
                m.verticalExaggeration = m_profileVe;
            } else {
                // SVX fill-canvas default: drop the builder's aspect target
                // and cap so the fit stretches to the pane; the achieved
                // ratio is still stated on the drawing.
                m.targetDrawnAspect = 0.0;
                m.maxVerticalExaggeration = 0.0;
            }
            m_preview->setModel(std::move(m));
        } else {
            SectionDiagramModel m = sectionview::buildLinkSection(engine, idx, units);
            // Drawn on the canvas when there is something to draw it from; the painted drawing
            // keeps a pump, a DUMMY link and a section the engine has not resolved.
            if (m.emptyText.isEmpty() && showOnCanvas(idx, m, units)) {
                onCanvas = true;
                break;
            }
            // A cross-section is drawn at 1:1 by default: stretching it to
            // fill a non-square pane misreports the barrel's shape, which is
            // the whole point of the drawing. The combo can still pin another
            // ratio, or Auto (0) to fill the pane; either way the achieved
            // V:H is STATED on the drawing, so the stretch is never silent.
            m.uniformScale = false;
            m.verticalExaggeration = m_sectionVe; // 0 = fill
            m.targetDrawnAspect = 0.0;
            m.maxVerticalExaggeration = 0.0;
            m.annotateExaggeration = true;
            m_preview->setModel(std::move(m));
        }
        break;
    }
    case SWMMObjectRef::Node: {
        const int idx = swmm_node_index(engine, utf8.constData());
        if (idx < 0) {
            clearSelection();
            return;
        }
        m_preview->setModel(sectionview::buildNodeProfile(engine, idx, units));
        break;
    }
    default: {
        // Subcatchments, gages and the non-spatial data objects have no
        // section drawing; say so rather than leaving the last one up.
        SectionDiagramModel m;
        m.title = m_objectName;
        m.emptyText = tr("No section view for this object type.");
        m_preview->setModel(m);
        break;
    }
    }
    m_stack->setCurrentWidget(onCanvas ? m_canvasPage : m_preview);
    showResultsDepth();
}

bool SectionViewPanel::showOnCanvas(int linkIdx, const SectionDiagramModel &painted,
                                    const DiagramUnits &units)
{
    SWMM_Engine engine = m_layer->engine();
    int shape = -1;
    double g[4]{};
    if (swmm_link_get_xsect(engine, linkIdx, &shape, &g[0], &g[1], &g[2], &g[3]) != SWMM_OK)
        return false;

    // The transect, shape and street copies are drawn in the units they were made in.
    if (units.si != m_copiesSi) {
        m_canvas->setPoints(nullptr);
        m_scrubber->setProvider(nullptr);
        m_strip->setProvider(nullptr);
        m_source = nullptr;
        delete m_transect; // and its points
        delete m_shapeCurve;
        delete m_street;
        m_transect = nullptr;
        m_transectPoints = nullptr;
        m_shapeCurve = nullptr;
        m_shapePoints = nullptr;
        m_street = nullptr;
        m_streetSection = nullptr;
        m_copiesSi = units.si;
    }

    const auto nameAt = [](const char *id) { return id ? QString::fromUtf8(id) : QString(); };
    const int ref = std::isfinite(g[0]) ? int(std::lround(g[0])) : -1;
    sectiongeometry::SectionSource *source = nullptr;
    if (shape == SWMM_XSECT_POLYGON) {
        bool open = false;
        const QVector<sectiongeometry::SectionVertex> boundary =
            sectionview::linkBoundary(engine, linkIdx, &open);
        if (boundary.isEmpty())
            return false;
        if (!m_polygon)
            m_polygon = new sectiongeometry::SectionGeometryProvider(QString(), this);
        m_polygon->setUnitSystem(units.si ? 1 : 0);
        if (!m_polygon->setParams({boundary, 1.0, open}))
            return false;
        if (m_canvas->provider() != m_polygon)
            m_canvas->setProvider(m_polygon);
        source = m_polygon;
    } else if (shape == kXsectIrregularId) {
        auto *registry =
            qobject_cast<transect::TransectRegistry *>(m_layer->ensureTransectRegistry());
        const QString name = ref >= 0 && ref < swmm_transect_count(engine)
                                 ? nameAt(swmm_transect_id(engine, ref))
                                 : QString();
        const transect::TransectProvider *live = registry ? registry->findByName(name) : nullptr;
        if (!live)
            return false;
        if (!m_transect) {
            m_transect = new transect::TransectProvider(QString(), this);
            m_transectPoints = new sectionview::TransectPoints(m_transect, units.si, m_transect);
        }
        m_transect->setParams(live->params());
        if (m_canvas->points() != m_transectPoints)
            m_canvas->setPoints(m_transectPoints);
        m_shownTransect = name;
        connect(registry, &transect::TransectRegistry::providerPointsChanged, this,
                &SectionViewPanel::onTransectEdited, Qt::UniqueConnection);
        connect(registry, &transect::TransectRegistry::providerMetadataChanged, this,
                &SectionViewPanel::onTransectEdited, Qt::UniqueConnection);
        source = m_transectPoints;
    } else if (shape == kXsectCustomId) {
        // The SHAPE curve as the engine holds it, at the conduit's full depth (geom1).
        const int curve = std::isfinite(g[1]) ? int(std::lround(g[1])) : -1;
        int type = -1, n = 0;
        if (curve < 0 || swmm_table_get_type(engine, curve, &type) != SWMM_OK ||
            type != kShapeCurveType || swmm_table_get_point_count(engine, curve, &n) != SWMM_OK ||
            n < 2)
            return false;
        QVector<curve::CurvePoint> points(n);
        for (int i = 0; i < n; ++i)
            if (swmm_table_get_point(engine, curve, i, &points[i].x, &points[i].y) != SWMM_OK)
                return false;
        if (!m_shapeCurve) {
            m_shapeCurve = new curve::CurveProvider(QString(), curve::CurveType::Shape, this);
            m_shapePoints =
                new sectionview::ShapePoints(m_shapeCurve, g[0], units.si, m_shapeCurve);
        }
        if (!m_shapeCurve->setParams({curve::CurveType::Shape, points}))
            return false;
        m_shapePoints->setFullDepth(g[0]);
        if (m_canvas->points() != m_shapePoints)
            m_canvas->setPoints(m_shapePoints);
        source = m_shapePoints;
    } else if (shape == kXsectStreetId) {
        auto *registry = qobject_cast<street::StreetRegistry *>(m_layer->ensureStreetRegistry());
        const QString name = ref >= 0 && ref < swmm_street_count(engine)
                                 ? nameAt(swmm_street_id(engine, ref))
                                 : QString();
        const street::StreetProvider *live = registry ? registry->findByName(name) : nullptr;
        if (!live)
            return false;
        if (!m_street) {
            m_street = new street::StreetProvider(QString(), this);
            m_streetSection = new sectionview::StreetSection(m_street, units.si, m_street);
        }
        m_street->setParams(live->params());
        if (m_canvas->points() != m_streetSection)
            m_canvas->setPoints(m_streetSection);
        source = m_streetSection;
    } else {
        if (!m_parametric)
            m_parametric = new sectionview::ParametricSection(this);
        m_parametric->setGeometry(shape, g[0], g[1], g[2], g[3], units.si);
        if (m_canvas->parametricSection() != m_parametric)
            m_canvas->setParametricSection(m_parametric);
        source = m_parametric;
    }

    if (source != m_source) {
        m_source = source;
        m_scrubber->setProvider(source);
        m_strip->setProvider(source);
    }
    m_canvas->setUnitsSuffix(units.lengthLabel);
    m_scrubber->setUnitsSuffix(units.lengthLabel);
    m_strip->setUnitsSuffix(units.lengthLabel);

    // The painted drawing's words: the link and its shape, then its end elevations.
    QStringList facts;
    for (const sectionview::DiagramLeader &leader : painted.leaders)
        facts << leader.text;
    int barrels = 1;
    if (swmm_link_get_barrels(engine, linkIdx, &barrels) == SWMM_OK && barrels > 1)
        facts << tr("Barrels %1").arg(barrels);
    QString header = painted.title;
    if (!painted.subtitle.isEmpty())
        header += QStringLiteral(" · ") + painted.subtitle;
    if (!facts.isEmpty())
        header += QLatin1Char('\n') + facts.join(QStringLiteral(" · "));
    m_header->setText(header);
    return true;
}

void SectionViewPanel::showResultsDepth()
{
    // Only a link's section on the canvas has water to fill.
    const std::optional<double> depth =
        m_results && m_stack->currentWidget() == m_canvasPage
            ? m_results->stepValue(1, QStringLiteral("depth"), m_objectName)
            : std::nullopt;
    m_resultsLine->setVisible(depth.has_value());
    if (!depth)
        return;
    m_scrubber->setDepth(*depth);
    m_resultsLine->setText(
        tr("%1 at %2: depth %3 %4")
            .arg(m_results->name(),
                 m_results->currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                 QString::number(*depth, 'f', 3), currentUnits().lengthLabel));
}

void SectionViewPanel::onTransectEdited(transect::TransectProvider *transect)
{
    if (transect && !m_shownTransect.isEmpty() && transect->name() == m_shownTransect)
        refresh();
}

} // namespace openswmmvis::ui
