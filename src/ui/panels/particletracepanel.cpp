// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/panels/particletracepanel.h"
#include "layers/featurelayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/particletracelayer.h"
#include "layers/swmm2dresultslayer.h"
#include "map/mapcanvas.h"
#include "map/mapoverlay.h"
#include "map/spatialreferencesystem.h"
#include "map/tools/maptoolselect.h"
#include "output/particletracecontroller.h"
#include "scene/globeview.h"
#include "swmmvisprojectwindow.h"
#include "ui/theme/themehelpers.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPolygonF>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <limits>
#include <memory>
#include <ogr_geometry.h>
#include <ogrsf_frmts.h>

using openswmmvis::feature::Feature;
using openswmmvis::feature::GeometryType;
using openswmmvis::feature::Part;

namespace openswmmvis::particles
{
namespace
{
constexpr int kMaxTargets = 64; ///< the solver keeps one arrival bit per target

QDoubleSpinBox *doubleSpin(double min, double max, int decimals, double value,
                           const QString &suffix = {})
{
    auto *spin = new QDoubleSpinBox;
    spin->setRange(min, max);
    spin->setDecimals(decimals);
    spin->setValue(value);
    if (!suffix.isEmpty())
        spin->setSuffix(suffix);
    return spin;
}

void pointSource(const QPointF &p, int id, std::vector<ReleaseSource> &out)
{
    ReleaseSource s;
    s.kind = ReleaseSource::Kind::Point;
    s.points[0] = p;
    s.sourceId = id;
    out.push_back(s);
}

void lineSources(const QVector<QPointF> &pts, int id, std::vector<ReleaseSource> &out)
{
    for (int i = 0; i + 1 < pts.size(); ++i) {
        ReleaseSource s;
        s.kind = ReleaseSource::Kind::Segment;
        s.points[0] = pts[i];
        s.points[1] = pts[i + 1];
        s.sourceId = id;
        out.push_back(s);
    }
}

void polygonSource(const QVector<QPointF> &ring, int id, std::vector<ReleaseSource> &out)
{
    if (ring.size() < 3)
        return;
    ReleaseSource s;
    s.kind = ReleaseSource::Kind::Polygon;
    s.ring = ring;
    if (s.ring.size() > 3 && s.ring.first() == s.ring.last())
        s.ring.removeLast();
    s.sourceId = id;
    out.push_back(s);
}

/*! Append the release sources of an OGR geometry, recursing into collections. */
void ogrSources(const OGRGeometry *g, const std::function<QPointF(QPointF)> &to, int id,
                std::vector<ReleaseSource> &out)
{
    if (!g)
        return;
    const auto ring = [&](const OGRLineString *line) {
        QVector<QPointF> pts;
        pts.reserve(line->getNumPoints());
        for (int i = 0; i < line->getNumPoints(); ++i)
            pts.append(to(QPointF(line->getX(i), line->getY(i))));
        return pts;
    };
    switch (wkbFlatten(g->getGeometryType())) {
    case wkbPoint: {
        const auto *p = g->toPoint();
        pointSource(to(QPointF(p->getX(), p->getY())), id, out);
        break;
    }
    case wkbLineString:
        lineSources(ring(g->toLineString()), id, out);
        break;
    case wkbPolygon:
        if (const auto *exterior = g->toPolygon()->getExteriorRing())
            polygonSource(ring(exterior), id, out);
        break;
    case wkbMultiPoint:
    case wkbMultiLineString:
    case wkbMultiPolygon:
    case wkbGeometryCollection: {
        const auto *collection = g->toGeometryCollection();
        for (int i = 0; i < collection->getNumGeometries(); ++i)
            ogrSources(collection->getGeometryRef(i), to, id, out);
        break;
    }
    default:
        break;
    }
}
} // namespace

/*! The checked rows drawn on the map: the map tool paints only the shape being drawn, so this
 *  keeps a landed geometry in view whatever tool holds the map, until its row is unchecked or
 *  removed. Scene coordinates; cells draw nothing (the results layer keeps their geometry). */
class ParticleTracePanel::ReleaseOverlay final : public MapOverlay
{
public:
    struct Shape {
        bool visible = true;
        QVector<QPointF> points;
        QVector<QPolygonF> lines;
        QVector<QPolygonF> polygons;
    };
    std::vector<Shape> shapes; ///< one per panel row

    void paintOverlay(QPainter &p, const SceneToPixel &toPixel) const override
    {
        const QColor accent(0xd6, 0x3a, 0x1f, 230); // as the tool's preview
        QPen pen(accent);
        pen.setWidth(2);
        const auto pixels = [&toPixel](const QPolygonF &scene) {
            QPolygonF out;
            out.reserve(scene.size());
            for (const QPointF &sp : scene)
                out << toPixel(sp);
            return out;
        };
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        for (const Shape &shape : shapes) {
            if (!shape.visible)
                continue;
            p.setPen(pen);
            p.setBrush(QColor(accent.red(), accent.green(), accent.blue(), 40));
            for (const QPolygonF &ring : shape.polygons)
                p.drawPolygon(pixels(ring));
            p.setBrush(Qt::NoBrush);
            for (const QPolygonF &line : shape.lines)
                p.drawPolyline(pixels(line));
            p.setPen(Qt::NoPen);
            p.setBrush(accent);
            for (const QPointF &sp : shape.points)
                p.drawEllipse(toPixel(sp), 4., 4.);
        }
        p.restore();
    }
};

ParticleTracePanel::ParticleTracePanel(SWMMVisProjectWindow *project, QWidget *parent)
    : QWidget(parent), m_project(project), m_canvas(project->canvas()),
      m_controller(ParticleTraceController::forProject(project)),
      m_tool(new MapToolParticleRelease(project->canvas(), this)),
      m_overlay(std::make_unique<ReleaseOverlay>())
{
    setObjectName(QStringLiteral("particleTracePanel"));
    buildUi();

    connect(m_tool, &MapToolParticleRelease::shapeDrawn, this,
            [this](MapToolParticleRelease::Shape shape, const QVector<QPointF> &pts) {
                addSceneShape(shape, pts);
                if (shape != MapToolParticleRelease::Shape::Points) // points go on landing
                    endDrawing();
            });
    connect(m_tool, &MapToolParticleRelease::drawingEnded, this, &ParticleTracePanel::endDrawing);
    connect(m_tool, &OpenSWMMVisMapTool::activeChanged, this, &ParticleTracePanel::syncDrawButtons);
    connect(m_tool, &MapToolParticleRelease::statusMessageChanged, this,
            [this](const QString &text) { setStatus(text); });

    connect(m_controller, &ParticleTraceController::progress, this,
            [this](double fraction, const QString &stage) {
                setStatus(tr("%1 %2%").arg(stage).arg(int(fraction * 100)));
            });
    connect(m_controller, &ParticleTraceController::finished, this,
            [this](ParticleTraceLayer *layer, bool cancelled) {
                if (layer) {
                    setStatus(tr("Added %1.").arg(layer->name()));
                    if (!m_outputEdited)
                        m_output->setText(defaultOutputPath());
                } else {
                    setStatus(cancelled ? tr("Cancelled.")
                                        : tr("The run failed; see the message log."),
                              !cancelled);
                }
                updateControls();
            });
    connect(m_controller, &ParticleTraceController::busyChanged, this,
            &ParticleTracePanel::updateControls);
    if (auto *c = canvas()) {
        connect(c, &MapCanvas::layerAdded, this, &ParticleTracePanel::refreshLayers);
        connect(c, &MapCanvas::layerRemoved, this, &ParticleTracePanel::refreshLayers);
        c->addOverlay(m_overlay.get());
        connect(c, &MapCanvas::canvasSRSChanged, this, &ParticleTracePanel::rebuildOverlay);
    }
    refreshLayers();
}

ParticleTracePanel::~ParticleTracePanel()
{
    endDrawing();
    if (auto *c = canvas())
        c->removeOverlay(m_overlay.get());
}

MapOverlay *ParticleTracePanel::overlay() const
{
    return m_overlay.get();
}

MapCanvas *ParticleTracePanel::canvas() const
{
    return m_canvas.data();
}

void ParticleTracePanel::buildUi()
{
    // Left column: where the particles come from and where they are counted.
    auto *resultsBox = new QGroupBox(tr("2D results"));
    auto *resultsForm = new QFormLayout(resultsBox);
    m_resultsCombo = new QComboBox;
    m_resultsInfo = new QLabel;
    m_resultsInfo->setWordWrap(true);
    resultsForm->addRow(tr("Layer"), m_resultsCombo);
    resultsForm->addRow(m_resultsInfo);
    connect(m_resultsCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (index >= 0 && index < m_resultsLayers.size())
            setResults(m_resultsLayers[index]);
    });

    auto *sourceBox = new QGroupBox(tr("Release geometry"));
    auto *sourceLayout = new QVBoxLayout(sourceBox);
    m_sourceList = new QListWidget;
    m_sourceList->setSelectionMode(QAbstractItemView::ExtendedSelection);
    sourceLayout->addWidget(m_sourceList);
    m_addPoints = new QPushButton(tr("Add points"));
    m_addPoints->setObjectName(QStringLiteral("addPoints"));
    m_addLine = new QPushButton(tr("Draw line"));
    m_addLine->setObjectName(QStringLiteral("addLine"));
    m_addPolygon = new QPushButton(tr("Draw polygon"));
    m_addPolygon->setObjectName(QStringLiteral("addPolygon"));
    m_addCells = new QPushButton(tr("Selected cells"));
    m_addCells->setToolTip(tr("Release from the cells selected on the 2D results layer"));
    m_layerCombo = new QComboBox;
    m_addLayer = new QPushButton(tr("Add layer features"));
    m_removeSource = new QPushButton(tr("Remove"));
    m_removeSource->setObjectName(QStringLiteral("removeSource"));
    // Two columns: the dock is narrow.
    auto *sourceGrid = new QGridLayout;
    sourceGrid->addWidget(m_addPoints, 0, 0);
    sourceGrid->addWidget(m_addLine, 0, 1);
    sourceGrid->addWidget(m_addPolygon, 1, 0);
    sourceGrid->addWidget(m_addCells, 1, 1);
    sourceGrid->addWidget(m_layerCombo, 2, 0, 1, 2);
    sourceGrid->addWidget(m_addLayer, 3, 0);
    sourceGrid->addWidget(m_removeSource, 3, 1);
    sourceLayout->addLayout(sourceGrid);
    // A draw button stays pressed while its shape is being drawn; pressing it again stops.
    const auto drawWith = [this](QPushButton *button, MapToolParticleRelease::Shape shape) {
        button->setCheckable(true);
        connect(button, &QPushButton::clicked, this, [this, shape](bool checked) {
            if (checked)
                beginDrawing(shape);
            else
                endDrawing();
        });
    };
    drawWith(m_addPoints, MapToolParticleRelease::Shape::Points);
    drawWith(m_addLine, MapToolParticleRelease::Shape::Line);
    drawWith(m_addPolygon, MapToolParticleRelease::Shape::Polygon);
    connect(m_addCells, &QPushButton::clicked, this, [this] {
        if (!addSelectedCells())
            setStatus(tr("Select cells on the 2D results layer first."), true);
    });
    connect(m_addLayer, &QPushButton::clicked, this, [this] {
        const int index = m_layerCombo->currentIndex();
        if (index < 0 || index >= m_vectorLayers.size() || !m_vectorLayers[index])
            return;
        if (addLayerFeatures(m_vectorLayers[index]) == 0)
            setStatus(
                tr("%1 has no point, line or polygon features.").arg(m_vectorLayers[index]->name()),
                true);
    });
    connect(m_removeSource, &QPushButton::clicked, this, [this] {
        std::vector<int> rows;
        for (const auto *item : m_sourceList->selectedItems())
            rows.push_back(m_sourceList->row(item));
        std::sort(rows.rbegin(), rows.rend());
        for (int r : rows)
            if (r >= 0 && size_t(r) < m_rows.size())
                m_rows.erase(m_rows.begin() + r);
        refreshSourceList();
        rebuildOverlay();
        updateControls();
    });
    connect(m_sourceList, &QListWidget::itemSelectionChanged, this,
            &ParticleTracePanel::updateControls);
    // The check box turns a row on and off (drawn and released from) until it is removed.
    connect(m_sourceList, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        const int r = m_sourceList->row(item);
        if (r < 0 || size_t(r) >= m_rows.size())
            return;
        m_rows[size_t(r)].enabled = item->checkState() == Qt::Checked;
        if (size_t(r) < m_overlay->shapes.size())
            m_overlay->shapes[size_t(r)].visible = m_rows[size_t(r)].enabled;
        invalidateOverlay();
        updateControls();
    });

    auto *targetBox = new QGroupBox(tr("Arrival targets"));
    auto *targetLayout = new QVBoxLayout(targetBox);
    m_targetList = new QListWidget;
    targetLayout->addWidget(m_targetList);
    m_targetName = new QLineEdit;
    m_targetName->setPlaceholderText(tr("Target name"));
    targetLayout->addWidget(m_targetName);
    auto *targetRow = new QHBoxLayout;
    m_addTarget = new QPushButton(tr("Add selected cells"));
    m_removeTarget = new QPushButton(tr("Remove"));
    targetRow->addWidget(m_addTarget);
    targetRow->addWidget(m_removeTarget);
    targetLayout->addLayout(targetRow);
    connect(m_addTarget, &QPushButton::clicked, this, [this] {
        if (addSelectedCellsAsTarget(m_targetName->text().trimmed()))
            m_targetName->clear();
        else
            setStatus(tr("Select cells on the 2D results layer first."), true);
    });
    connect(m_removeTarget, &QPushButton::clicked, this, [this] {
        const int r = m_targetList->currentRow();
        if (r >= 0 && size_t(r) < m_targets.size())
            m_targets.erase(m_targets.begin() + r);
        refreshTargetList();
        updateControls();
    });
    connect(m_targetList, &QListWidget::itemSelectionChanged, this,
            &ParticleTracePanel::updateControls);

    auto *left = new QVBoxLayout;
    left->addWidget(resultsBox);
    left->addWidget(sourceBox, 1);
    left->addWidget(targetBox);

    // Right column: when, how much, how it spreads, how it is tracked, where it is saved.
    auto *scheduleBox = new QGroupBox(tr("Release"));
    auto *scheduleForm = new QFormLayout(scheduleBox);
    m_mode = new QComboBox;
    m_mode->addItems({tr("Pulse"), tr("Constant release")});
    m_startHours = doubleSpin(0, 1e6, 3, 0, tr(" h"));
    m_startLabel = new QLabel;
    auto *startRow = new QHBoxLayout;
    startRow->addWidget(m_startHours);
    startRow->addWidget(m_startLabel, 1);
    m_durationHours = doubleSpin(0, 1e6, 3, 0, tr(" h"));
    m_durationHours->setSpecialValueText(tr("Instantaneous"));
    m_mass = doubleSpin(0, 1e12, 4, 1);
    m_rate = doubleSpin(0, 1e12, 6, 1, tr(" /s"));
    m_massOrRate = new QStackedWidget;
    m_massOrRate->addWidget(m_mass);
    m_massOrRate->addWidget(m_rate);
    m_massOrRate->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_count = new QSpinBox;
    m_count->setRange(1, 10000000);
    m_count->setValue(1000);
    scheduleForm->addRow(tr("Mode"), m_mode);
    scheduleForm->addRow(tr("Start after results start"), startRow);
    scheduleForm->addRow(tr("Duration"), m_durationHours);
    auto *massLabel = new QLabel(tr("Mass"));
    scheduleForm->addRow(massLabel, m_massOrRate);
    scheduleForm->addRow(tr("Particles"), m_count);
    connect(m_mode, &QComboBox::currentIndexChanged, this, [this, massLabel](int index) {
        m_massOrRate->setCurrentIndex(index);
        massLabel->setText(index == 0 ? tr("Mass") : tr("Mass rate"));
        m_durationHours->setSpecialValueText(index == 0 ? tr("Instantaneous") : QString());
    });
    connect(m_startHours, &QDoubleSpinBox::valueChanged, this, &ParticleTracePanel::refreshTimes);

    auto *dispersionBox = new QGroupBox(tr("Dispersion"));
    auto *dispersionLayout = new QVBoxLayout(dispersionBox);
    m_dispersion = new QComboBox;
    m_dispersion->addItems({tr("Constant coefficients"), tr("Elder (depth and Manning's n)"),
                            tr("Saved eddy viscosity"),
                            tr("Fischer (width, depth and Manning's n)")});
    m_dispersionPages = new QStackedWidget;
    m_dispersionPages->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto *constantPage = new QWidget;
    auto *constantForm = new QFormLayout(constantPage);
    constantForm->setContentsMargins(0, 0, 0, 0);
    m_longitudinal = doubleSpin(0, 1e6, 5, 0, tr(" m²/s"));
    m_transverse = doubleSpin(0, 1e6, 5, 0, tr(" m²/s"));
    constantForm->addRow(tr("Longitudinal"), m_longitudinal);
    constantForm->addRow(tr("Transverse"), m_transverse);
    auto *elderPage = new QWidget;
    auto *elderForm = new QFormLayout(elderPage);
    elderForm->setContentsMargins(0, 0, 0, 0);
    m_elderL = doubleSpin(0, 1e4, 3, 5.93);
    m_elderT = doubleSpin(0, 1e4, 3, .15);
    elderForm->addRow(tr("Longitudinal factor"), m_elderL);
    elderForm->addRow(tr("Transverse factor"), m_elderT);
    auto *eddyPage = new QWidget;
    auto *eddyForm = new QFormLayout(eddyPage);
    eddyForm->setContentsMargins(0, 0, 0, 0);
    m_schmidt = doubleSpin(.01, 100, 3, 1);
    eddyForm->addRow(tr("Schmidt number"), m_schmidt);
    auto *fischerPage = new QWidget;
    auto *fischerForm = new QFormLayout(fischerPage);
    fischerForm->setContentsMargins(0, 0, 0, 0);
    m_fischerWidth = doubleSpin(.01, 1e6, 2, 10, tr(" m"));
    m_fischerWidth->setToolTip(tr("Channel width W of Fischer's longitudinal coefficient "
                                  "0.011 U²W²/(h u*); u* from the depth and Manning's n"));
    m_fischerT = doubleSpin(0, 1e4, 3, .6);
    m_fischerT->setToolTip(tr("Transverse coefficient as a multiple of u* h (0.6 for natural "
                              "streams, 0.15 for straight channels)"));
    fischerForm->addRow(tr("Channel width"), m_fischerWidth);
    fischerForm->addRow(tr("Transverse factor"), m_fischerT);
    for (auto *page : {constantPage, elderPage, eddyPage, fischerPage})
        m_dispersionPages->addWidget(page);
    dispersionLayout->addWidget(m_dispersion);
    dispersionLayout->addWidget(m_dispersionPages);
    connect(m_dispersion, &QComboBox::currentIndexChanged, m_dispersionPages,
            &QStackedWidget::setCurrentIndex);

    auto *trackingBox = new QGroupBox(tr("Tracking"));
    auto *trackingForm = new QFormLayout(trackingBox);
    m_decayPerDay = doubleSpin(0, 1e6, 5, 0, tr(" /d"));
    m_decayStranded = new QCheckBox(tr("Decay while stranded"));
    m_decayStranded->setChecked(true);
    m_maxLifeHours = doubleSpin(0, 1e6, 3, 0, tr(" h"));
    m_maxLifeHours->setSpecialValueText(tr("Unlimited"));
    m_maxStep = doubleSpin(0, 1e6, 1, 0, tr(" s"));
    m_maxStep->setSpecialValueText(tr("Frame interval"));
    m_stride = new QSpinBox;
    m_stride->setRange(1, 1000);
    m_seed = new QSpinBox;
    m_seed->setRange(1, std::numeric_limits<int>::max());
    m_dryDepth = doubleSpin(0, 10, 4, .001, tr(" m"));
    trackingForm->addRow(tr("First-order decay"), m_decayPerDay);
    trackingForm->addRow(QString(), m_decayStranded);
    trackingForm->addRow(tr("Maximum life"), m_maxLifeHours);
    trackingForm->addRow(tr("Maximum step"), m_maxStep);
    trackingForm->addRow(tr("Output every n frames"), m_stride);
    trackingForm->addRow(tr("Random seed"), m_seed);
    trackingForm->addRow(tr("Dry depth"), m_dryDepth);

    auto *outputBox = new QGroupBox(tr("Output"));
    auto *outputRow = new QHBoxLayout(outputBox);
    m_output = new QLineEdit;
    auto *browse = new QPushButton(tr("Browse…"));
    outputRow->addWidget(m_output, 1);
    outputRow->addWidget(browse);
    connect(browse, &QPushButton::clicked, this, &ParticleTracePanel::browseOutput);
    connect(m_output, &QLineEdit::textEdited, this, [this] { m_outputEdited = true; });

    m_status = new QLabel;
    m_status->setWordWrap(true);
    m_run = new QPushButton(tr("Run"));
    m_run->setObjectName(QStringLiteral("run"));
    m_cancel = new QPushButton(tr("Cancel run"));
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_run);
    buttons->addWidget(m_cancel);
    buttons->addStretch(1);
    connect(m_run, &QPushButton::clicked, this, &ParticleTracePanel::run);
    connect(m_cancel, &QPushButton::clicked, m_controller, &ParticleTraceController::cancel);

    // One column, top to bottom: the dock sits beside the map.
    auto *main = new QVBoxLayout(this);
    main->addLayout(left);
    main->addWidget(scheduleBox);
    main->addWidget(dispersionBox);
    main->addWidget(trackingBox);
    main->addWidget(outputBox);
    main->addWidget(m_status);
    main->addLayout(buttons);
    updateControls();
}

void ParticleTracePanel::refreshLayers()
{
    auto *c = canvas();
    m_resultsLayers.clear();
    m_vectorLayers.clear();
    const QSignalBlocker block(m_resultsCombo);
    m_resultsCombo->clear();
    m_layerCombo->clear();
    if (c) {
        for (OpenSWMMVisLayer *layer : c->layers()) {
            if (auto *results = qobject_cast<::SWMM2DResultsLayer *>(layer)) {
                m_resultsLayers.append(results);
                m_resultsCombo->addItem(results->name());
            } else if (qobject_cast<GISVectorLayer *>(layer)) {
                m_vectorLayers.append(layer);
                m_layerCombo->addItem(layer->name());
            }
        }
    }
    ::SWMM2DResultsLayer *keep = m_results;
    if (!keep || !m_resultsLayers.contains(keep))
        keep = m_project && m_project->active2DResultsLayer() &&
                       m_resultsLayers.contains(m_project->active2DResultsLayer())
                   ? m_project->active2DResultsLayer()
               : m_resultsLayers.isEmpty() ? nullptr
                                           : m_resultsLayers.first().data();
    setResults(keep);
}

::SWMM2DResultsLayer *ParticleTracePanel::results() const
{
    return m_results;
}

void ParticleTracePanel::setResults(::SWMM2DResultsLayer *results)
{
    if (m_results && m_results != results)
        disconnect(m_results, nullptr, this, nullptr);
    const bool changed = m_results != results;
    m_results = results;
    if (results && changed)
        connect(results, &::SWMM2DResultsLayer::highlightedCellsChanged, this,
                &ParticleTracePanel::updateControls);
    if (changed)
        rebuildOverlay(); // the rows' stored coordinates are read through the results layer
    const int index = results ? int(m_resultsLayers.indexOf(results)) : -1;
    if (m_resultsCombo->currentIndex() != index) {
        const QSignalBlocker block(m_resultsCombo);
        m_resultsCombo->setCurrentIndex(index);
    }
    if (!m_outputEdited || m_output->text().isEmpty())
        m_output->setText(defaultOutputPath());
    refreshTimes();
    updateControls();
}

QString ParticleTracePanel::resultsPath() const
{
    if (!m_results)
        return {};
    const QString recorded = m_results->property("snoopy_h5_path").toString();
    if (!recorded.isEmpty())
        return recorded;
    return m_results->source() ? m_results->source()->sourcePath() : QString();
}

QString ParticleTracePanel::defaultOutputPath() const
{
    const QString results = resultsPath();
    return results.isEmpty() ? QString() : defaultParticleTracePath(results);
}

QString ParticleTracePanel::outputPath() const
{
    return m_output->text().trimmed();
}

void ParticleTracePanel::setOutputPath(const QString &path)
{
    m_output->setText(path);
    m_outputEdited = !path.isEmpty();
}

void ParticleTracePanel::refreshTimes()
{
    const auto *source = m_results ? m_results->source() : nullptr;
    const int frames = source ? source->timeCount() : 0;
    if (frames <= 0) {
        m_resultsInfo->setText(m_results ? tr("No frames saved yet.")
                                         : tr("Open 2D results to release particles into."));
        m_startLabel->clear();
        return;
    }
    const QDateTime start = source->simTimeAt(0), end = source->simTimeAt(frames - 1);
    if (start.isValid() && end.isValid()) {
        const double hours = start.secsTo(end) / 3600.;
        m_startHours->setMaximum(std::max(hours, 0.));
        m_resultsInfo->setText(tr("%n frame(s), %1 to %2", nullptr, frames)
                                   .arg(start.toString(QStringLiteral("yyyy-MM-dd HH:mm")),
                                        end.toString(QStringLiteral("yyyy-MM-dd HH:mm"))));
        m_startLabel->setText(start.addSecs(qint64(m_startHours->value() * 3600))
                                  .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
    } else {
        m_resultsInfo->setText(tr("%n frame(s)", nullptr, frames));
        m_startLabel->clear();
    }
}

std::function<QPointF(QPointF)>
ParticleTracePanel::storedFrom(const SpatialReferenceSystem *from) const
{
    const double scale =
        m_results && m_results->depthToMeshUnits() > 0 ? 1. / m_results->depthToMeshUnits() : 1.;
    std::shared_ptr<OGRCoordinateTransformation> ct;
    if (from && m_results && m_results->srs() && !from->equals(*m_results->srs()))
        ct.reset(from->createTransformationTo(*m_results->srs()),
                 [](OGRCoordinateTransformation *t) { OGRCoordinateTransformation::DestroyCT(t); });
    return [ct, scale](QPointF p) {
        if (ct) {
            double x = p.x(), y = p.y();
            if (ct->Transform(1, &x, &y))
                p = QPointF(x, y);
        }
        return p * scale;
    };
}

std::function<QPointF(QPointF)> ParticleTracePanel::sceneFromStored() const
{
    // The inverse of storedFrom(canvas SRS): mesh units, then the canvas CRS, then y flipped.
    const double scale =
        m_results && m_results->depthToMeshUnits() > 0 ? m_results->depthToMeshUnits() : 1.;
    const SpatialReferenceSystem *to = canvas() ? canvas()->canvasSRS() : nullptr;
    std::shared_ptr<OGRCoordinateTransformation> ct;
    if (to && m_results && m_results->srs() && !m_results->srs()->equals(*to))
        ct.reset(m_results->srs()->createTransformationTo(*to),
                 [](OGRCoordinateTransformation *t) { OGRCoordinateTransformation::DestroyCT(t); });
    return [ct, scale](QPointF p) {
        p *= scale;
        if (ct) {
            double x = p.x(), y = p.y();
            if (ct->Transform(1, &x, &y))
                p = QPointF(x, y);
        }
        return QPointF(p.x(), -p.y());
    };
}

void ParticleTracePanel::rebuildOverlay()
{
    const auto to = sceneFromStored();
    m_overlay->shapes.clear();
    m_overlay->shapes.reserve(m_rows.size());
    for (const Row &row : m_rows) {
        ReleaseOverlay::Shape shape;
        shape.visible = row.enabled;
        for (const ReleaseSource &s : row.sources) {
            switch (s.kind) {
            case ReleaseSource::Kind::Point:
                shape.points.append(to(s.points[0]));
                break;
            case ReleaseSource::Kind::Segment:
                shape.lines.append(QPolygonF{to(s.points[0]), to(s.points[1])});
                break;
            case ReleaseSource::Kind::Polygon: {
                QPolygonF ring;
                ring.reserve(s.ring.size());
                for (const QPointF &p : s.ring)
                    ring << to(p);
                shape.polygons.append(ring);
                break;
            }
            case ReleaseSource::Kind::Cell: // the results layer keeps its cell geometry
            case ReleaseSource::Kind::Triangle:
                break;
            }
        }
        m_overlay->shapes.push_back(std::move(shape));
    }
    invalidateOverlay();
}

void ParticleTracePanel::invalidateOverlay()
{
    // Through the 3D view when the project has one: it repaints its overlay widget and the canvas.
    IMapSurface *surface = m_project ? m_project->globeView() : nullptr;
    if (!surface)
        surface = canvas();
    if (surface)
        surface->invalidate(IMapSurface::Overlay, QStringLiteral("particle-release-rows"));
}

void ParticleTracePanel::appendRow(Row row)
{
    m_rows.push_back(std::move(row));
    refreshSourceList();
    rebuildOverlay();
    updateControls();
}

void ParticleTracePanel::addSceneShape(MapToolParticleRelease::Shape shape,
                                       const QVector<QPointF> &scenePoints)
{
    if (scenePoints.isEmpty())
        return;
    const auto to = storedFrom(canvas() ? canvas()->canvasSRS() : nullptr);
    QVector<QPointF> stored;
    stored.reserve(scenePoints.size());
    for (const QPointF &scene : scenePoints)
        stored.append(to(QPointF(scene.x(), -scene.y())));
    const int id = m_nextSourceId++;
    Row row;
    switch (shape) {
    case MapToolParticleRelease::Shape::Points:
        for (const QPointF &p : stored)
            pointSource(p, id, row.sources);
        row.label = tr("#%1 %n point(s)", nullptr, stored.size()).arg(id);
        break;
    case MapToolParticleRelease::Shape::Line:
        lineSources(stored, id, row.sources);
        row.label = tr("#%1 line, %n vertices", nullptr, stored.size()).arg(id);
        break;
    case MapToolParticleRelease::Shape::Polygon:
        polygonSource(stored, id, row.sources);
        row.label = tr("#%1 polygon, %n vertices", nullptr, stored.size()).arg(id);
        break;
    }
    if (row.sources.empty()) {
        --m_nextSourceId;
        return;
    }
    appendRow(std::move(row));
}

bool ParticleTracePanel::addSelectedCells()
{
    if (!m_results || m_results->highlightedCells().isEmpty())
        return false;
    QList<int> cells(m_results->highlightedCells().begin(), m_results->highlightedCells().end());
    std::sort(cells.begin(), cells.end());
    const int id = m_nextSourceId++;
    Row row;
    for (int cell : cells) {
        ReleaseSource s;
        s.kind = ReleaseSource::Kind::Cell;
        s.cell = cell;
        s.sourceId = id;
        row.sources.push_back(s);
    }
    row.label = tr("#%1 %n selected cell(s)", nullptr, cells.size()).arg(id);
    appendRow(std::move(row));
    return true;
}

int ParticleTracePanel::addLayerFeatures(OpenSWMMVisLayer *layer)
{
    auto *vector = qobject_cast<GISVectorLayer *>(layer);
    if (!vector)
        return 0;
    const auto to = storedFrom(layer->srs());
    Row row;
    int added = 0;
    const int firstId = m_nextSourceId;
    const auto take = [&](std::vector<ReleaseSource> &geometry) {
        if (geometry.empty())
            return;
        const int id = m_nextSourceId++;
        for (auto &s : geometry) {
            s.sourceId = id;
            row.sources.push_back(std::move(s));
        }
        ++added;
    };
    if (auto *features = qobject_cast<FeatureLayer *>(vector)) {
        for (const Feature &f : features->allFeatures()) {
            std::vector<ReleaseSource> geometry;
            for (const Part &part : f.geometry.parts()) {
                QVector<QPointF> pts;
                pts.reserve(part.exterior.pts.size());
                for (const QPointF &p : part.exterior.pts)
                    pts.append(to(p));
                switch (f.geometry.type()) {
                case GeometryType::Point:
                case GeometryType::MultiPoint:
                    for (const QPointF &p : pts)
                        pointSource(p, 0, geometry);
                    break;
                case GeometryType::LineString:
                case GeometryType::MultiLineString:
                    lineSources(pts, 0, geometry);
                    break;
                case GeometryType::Polygon:
                case GeometryType::MultiPolygon:
                    polygonSource(pts, 0, geometry);
                    break;
                case GeometryType::None:
                    break;
                }
            }
            take(geometry);
        }
    } else if (OGRLayer *ogr = vector->ogrLayer()) {
        ogr->ResetReading();
        while (OGRFeature *f = ogr->GetNextFeature()) {
            std::vector<ReleaseSource> geometry;
            ogrSources(f->GetGeometryRef(), to, 0, geometry);
            OGRFeature::DestroyFeature(f);
            take(geometry);
        }
    }
    if (added == 0)
        return 0;
    row.label = added == 1 ? tr("#%1 %2: 1 feature").arg(firstId).arg(layer->name())
                           : tr("#%1-#%2 %3: %n features", nullptr, added)
                                 .arg(firstId)
                                 .arg(m_nextSourceId - 1)
                                 .arg(layer->name());
    appendRow(std::move(row));
    return added;
}

bool ParticleTracePanel::addSelectedCellsAsTarget(const QString &name)
{
    if (!m_results || m_results->highlightedCells().isEmpty())
        return false;
    if (int(m_targets.size()) >= kMaxTargets) {
        setStatus(tr("At most %1 arrival targets per run.").arg(kMaxTargets), true);
        return false;
    }
    ArrivalTarget target;
    target.name = name.isEmpty() ? tr("Target %1").arg(m_targets.size() + 1) : name;
    target.cells.assign(m_results->highlightedCells().begin(), m_results->highlightedCells().end());
    std::sort(target.cells.begin(), target.cells.end());
    m_targets.push_back(std::move(target));
    refreshTargetList();
    updateControls();
    return true;
}

void ParticleTracePanel::clearSources()
{
    m_rows.clear();
    refreshSourceList();
    rebuildOverlay();
    updateControls();
}

void ParticleTracePanel::refreshSourceList()
{
    const QSignalBlocker block(m_sourceList); // itemChanged is for the user's check boxes
    m_sourceList->clear();
    for (const Row &row : m_rows) {
        auto *item = new QListWidgetItem(row.label, m_sourceList);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(row.enabled ? Qt::Checked : Qt::Unchecked);
        item->setToolTip(tr("Checked: drawn on the map and released from. Unchecked: kept, off."));
    }
}

void ParticleTracePanel::refreshTargetList()
{
    m_targetList->clear();
    for (const ArrivalTarget &t : m_targets)
        m_targetList->addItem(tr("%1: %n cell(s)", nullptr, int(t.cells.size())).arg(t.name));
}

void ParticleTracePanel::updateControls()
{
    const bool busy = m_controller->busy();
    const bool ready = !busy && m_results;
    const bool selection = m_results && !m_results->highlightedCells().isEmpty();
    for (auto *b : {m_addPoints, m_addLine, m_addPolygon})
        b->setEnabled(ready);
    m_addCells->setEnabled(ready && selection);
    m_addTarget->setEnabled(ready && selection);
    m_addLayer->setEnabled(ready && m_layerCombo->count() > 0);
    m_removeSource->setEnabled(!busy && !m_sourceList->selectedItems().isEmpty());
    m_removeTarget->setEnabled(!busy && m_targetList->currentRow() >= 0);
    const bool anyOn =
        std::any_of(m_rows.begin(), m_rows.end(), [](const Row &row) { return row.enabled; });
    m_run->setEnabled(ready && anyOn);
    m_cancel->setEnabled(busy);
}

void ParticleTracePanel::beginDrawing(MapToolParticleRelease::Shape shape)
{
    auto *c = canvas();
    if (!c)
        return;
    m_tool->setShape(shape);
    if (c->activeTool() != m_tool)
        m_previousTool = c->activeTool();
    c->setActiveTool(m_tool);
    syncDrawButtons();
}

void ParticleTracePanel::syncDrawButtons()
{
    const bool drawing = m_tool->isActive();
    const auto shape = m_tool->shape();
    m_addPoints->setChecked(drawing && shape == MapToolParticleRelease::Shape::Points);
    m_addLine->setChecked(drawing && shape == MapToolParticleRelease::Shape::Line);
    m_addPolygon->setChecked(drawing && shape == MapToolParticleRelease::Shape::Polygon);
}

void ParticleTracePanel::endDrawing()
{
    auto *c = canvas();
    if (!c || c->activeTool() != m_tool) {
        if (m_addPoints) // the ribbon took the map: the buttons follow
            syncDrawButtons();
        return;
    }
    OpenSWMMVisMapTool *previous = m_previousTool.data();
    if (!previous && m_project)
        previous = m_project->selectTool();
    c->setActiveTool(previous == m_tool ? nullptr : previous);
}

void ParticleTracePanel::browseOutput()
{
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Save particle trace"), m_output->text(), tr("Particle trace (*.h5)"));
    if (!path.isEmpty())
        setOutputPath(path);
}

void ParticleTracePanel::setStatus(const QString &text, bool warning)
{
    m_status->setText(text);
    m_status->setStyleSheet(warning ? openswmmvis::ui::theme::errorTextStyle() : QString());
}

ParticleTraceRequest ParticleTracePanel::request() const
{
    ParticleTraceRequest r;
    r.resultsPath = resultsPath();
    r.outputPath = outputPath();
    for (const Row &row : m_rows)
        if (row.enabled)
            r.sources.insert(r.sources.end(), row.sources.begin(), row.sources.end());
    r.targets = m_targets;
    r.schedule.mode = m_mode->currentIndex() == 0 ? ReleaseMode::Pulse : ReleaseMode::Constant;
    r.schedule.start = m_startHours->value() * 3600;
    r.schedule.duration = m_durationHours->value() * 3600;
    r.schedule.mass = m_mass->value();
    r.schedule.rate = m_rate->value();
    r.schedule.particleCount = m_count->value();
    auto &d = r.settings.dispersion;
    d.source = DispersionSource(m_dispersion->currentIndex());
    d.longitudinal = m_longitudinal->value();
    d.transverse = m_transverse->value();
    d.elderLongitudinal = m_elderL->value();
    d.elderTransverse = m_elderT->value();
    d.schmidt = m_schmidt->value();
    d.fischerWidth = m_fischerWidth->value();
    d.fischerTransverse = m_fischerT->value();
    r.settings.decayRate = m_decayPerDay->value() / 86400.;
    r.settings.decayWhileStranded = m_decayStranded->isChecked();
    r.settings.maxLife = m_maxLifeHours->value() * 3600;
    r.settings.maxStep = m_maxStep->value();
    r.settings.outputStride = m_stride->value();
    r.settings.seed = quint64(m_seed->value());
    r.settings.dryDepth = m_dryDepth->value();
    return r;
}

void ParticleTracePanel::run()
{
    if (!m_results) {
        setStatus(tr("Choose a 2D results layer."), true);
        return;
    }
    const ParticleTraceRequest r = request();
    if (r.sources.empty()) {
        setStatus(m_rows.empty() ? tr("Add at least one release geometry.")
                                 : tr("Check at least one release geometry."),
                  true);
        return;
    }
    if (r.outputPath.isEmpty()) {
        setStatus(tr("Choose where to save the trace."), true);
        return;
    }
    if (QFileInfo::exists(r.outputPath)) {
        if (auto *c = canvas())
            for (OpenSWMMVisLayer *layer : c->layers())
                if (auto *trace = qobject_cast<ParticleTraceLayer *>(layer);
                    trace && QFileInfo(trace->tracePath()) == QFileInfo(r.outputPath)) {
                    setStatus(tr("%1 is open as layer %2; remove that layer or save elsewhere.")
                                  .arg(QFileInfo(r.outputPath).fileName(), trace->name()),
                              true);
                    return;
                }
        if (QMessageBox::question(this, tr("Replace file?"),
                                  tr("%1 exists. Replace it?").arg(r.outputPath)) !=
            QMessageBox::Yes)
            return;
    }
    QString error;
    if (!m_controller->start(r, m_results, &error)) {
        setStatus(error, true);
        return;
    }
    setStatus(tr("Starting…"));
    updateControls();
}

} // namespace openswmmvis::particles
