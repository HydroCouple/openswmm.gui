// GPL-3.0-or-later

/**
 * @file      particletracelayer.cpp
 * @brief     Particle trace layer: frame loading, time sync, scene item, style, legend.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/particletracelayer.h"
#include "layers/swmm2dresultslayer.h"
#include "map/spatialreferencesystem.h"
#include "render/legendsymbolitem.h"
#include "render/symbolstyle.h"
#include "ui/dialogs/ilayerstylesubject.h"
#include <ogr_spatialref.h>
#include <QDir>
#include <QFileInfo>
#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <QPen>
#include <algorithm>
#include <cmath>

using namespace OpenSWMM::Render;

namespace openswmmvis::particles
{
namespace
{
class Item final : public QGraphicsItem
{
public:
    explicit Item(ParticleTraceLayer *layer) : layer(layer) {}
    QRectF boundingRect() const override { return layer->sceneBounds(); }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *) override
    {
        layer->paint(p);
    }
    ParticleTraceLayer *layer;
};

QRectF boundsOf(const QVector<QPointF> &points)
{
    QRectF r;
    bool first = true;
    for (const auto &p : points) {
        if (!std::isfinite(p.x()) || !std::isfinite(p.y()))
            continue;
        if (first) {
            r = QRectF(p, QSizeF(0, 0));
            first = false;
        } else {
            r.setLeft(std::min(r.left(), p.x()));
            r.setRight(std::max(r.right(), p.x()));
            r.setTop(std::min(r.top(), p.y()));
            r.setBottom(std::max(r.bottom(), p.y()));
        }
    }
    return r;
}
} // namespace

// ---------------------------------------------------------------------------
// ParticleStyle
// ---------------------------------------------------------------------------

void ParticleStyle::setColor(const QColor &c)
{
    if (!c.isValid() || c == m_color)
        return;
    m_color = c;
    setDirty();
}

void ParticleStyle::setSizePx(double v)
{
    v = std::clamp(v, 1., 40.);
    if (qFuzzyCompare(v, m_sizePx))
        return;
    m_sizePx = v;
    setDirty();
}

void ParticleStyle::setShowStranded(bool v)
{
    if (v == m_showStranded)
        return;
    m_showStranded = v;
    setDirty();
}

void ParticleStyle::setSurface3D(Surface3D v)
{
    if (v == m_surface3D)
        return;
    m_surface3D = v;
    setDirty();
}

void ParticleStyle::setHeightOffset3D(double v)
{
    v = std::clamp(v, -100., 100.);
    if (qFuzzyCompare(v + 1000., m_heightOffset3D + 1000.))
        return;
    m_heightOffset3D = v;
    setDirty();
}

QJsonObject ParticleStyle::toJson() const
{
    return {{"color", m_color.name(QColor::HexArgb)},
            {"sizePx", m_sizePx},
            {"showStranded", m_showStranded},
            {"surface3D", m_surface3D == Surface3D::Terrain ? QStringLiteral("terrain")
                                                            : QStringLiteral("water")},
            {"heightOffset3D", m_heightOffset3D}};
}

void ParticleStyle::fromJson(const QJsonObject &j)
{
    const QColor c(j.value("color").toString());
    if (c.isValid())
        m_color = c;
    if (j.value("sizePx").isDouble())
        m_sizePx = std::clamp(j.value("sizePx").toDouble(), 1., 40.);
    if (j.value("showStranded").isBool())
        m_showStranded = j.value("showStranded").toBool();
    if (j.value("surface3D").isString())
        m_surface3D = j.value("surface3D").toString() == QLatin1String("terrain")
                          ? Surface3D::Terrain
                          : Surface3D::WaterSurface;
    if (j.value("heightOffset3D").isDouble())
        m_heightOffset3D = std::clamp(j.value("heightOffset3D").toDouble(), -100., 100.);
    setDirty();
}

// ---------------------------------------------------------------------------
// ParticleSublayer
// ---------------------------------------------------------------------------

ParticleSublayer::ParticleSublayer(ParticleTraceLayer *owner) : ISublayer(owner), m_owner(owner) {}

QString ParticleSublayer::displayName() const
{
    return tr("Particles");
}

void ParticleSublayer::setVisible(bool v)
{
    if (v == m_visible)
        return;
    m_visible = v;
    invalidate();
}

void ParticleSublayer::setOpacity(qreal v)
{
    v = std::clamp(v, 0., 1.);
    if (qFuzzyCompare(v, m_opacity))
        return;
    m_opacity = v;
    invalidate();
}

SublayerStyle *ParticleSublayer::style()
{
    return m_owner->particleStyle();
}

QList<LegendSymbolItem> ParticleSublayer::legendSymbolItems() const
{
    LegendSymbolItem item;
    item.sublayerId = id();
    item.classKey = QStringLiteral("single");
    item.label = displayName();
    SymbolLayer marker;
    marker.kind = SymbolLayerKind::SimpleMarker;
    SymbolProps::writeColor(marker.props, QStringLiteral("fillColor"),
                            m_owner->particleStyle()->color());
    marker.props.insert(QStringLiteral("size"), m_owner->particleStyle()->sizePx());
    item.symbol.layers.append(marker);
    return {item};
}

// ---------------------------------------------------------------------------
// ReleaseSublayer
// ---------------------------------------------------------------------------

QString ReleaseSublayer::displayName() const
{
    return tr("Release geometry");
}

void ReleaseSublayer::setVisible(bool v)
{
    if (v == m_visible)
        return;
    m_visible = v;
    invalidate();
}

void ReleaseSublayer::setOpacity(qreal v)
{
    v = std::clamp(v, 0., 1.);
    if (qFuzzyCompare(v, m_opacity))
        return;
    m_opacity = v;
    invalidate();
}

QList<LegendSymbolItem> ReleaseSublayer::legendSymbolItems() const
{
    return {};
}

// ---------------------------------------------------------------------------
// ParticleTraceLayer
// ---------------------------------------------------------------------------

ParticleTraceLayer::ParticleTraceLayer(const QString &tracePath, OpenSWMMVisWorkspace *workspace)
    : OpenSWMMVisLayer(QFileInfo(tracePath).completeBaseName(), workspace), m_path(tracePath),
      m_style(new ParticleStyle(this)), m_particles(new ParticleSublayer(this)),
      m_release(new ReleaseSublayer(this)), m_order{m_release, m_particles}
{
    setLayerType(SWMMParticleTraceLayer);
    connect(m_style, &SublayerStyle::styleChanged, m_particles, &ISublayer::invalidate);
    connect(m_particles, &ISublayer::invalidated, this, &OpenSWMMVisLayer::repaintRequested);
    connect(m_release, &ISublayer::invalidated, this, &OpenSWMMVisLayer::repaintRequested);
    if (!m_reader.open(tracePath, &m_error))
        return;
    projectRelease();
    const auto &schedule = m_reader.header().schedule;
    const QString mode = schedule.value("mode").toString();
    setName(tr("Particle trace %1 (%2)")
                .arg(QFileInfo(tracePath).completeBaseName().section(QLatin1String(".ptrace-"), 1),
                     mode == QLatin1String("constant") ? tr("constant release") : tr("pulse")));
    updateExtent();
    if (frameCount() > 0)
        setCurrentFrame(0);
}

ParticleTraceLayer::~ParticleTraceLayer()
{
    resetTransform();
}

bool ParticleTraceLayer::belongsTo(const QString &resultsPath) const
{
    if (resultsPath.isEmpty() || !isOpen())
        return false;
    const QFileInfo mine(m_reader.header().resultsPath), theirs(resultsPath);
    if (mine.fileName() != theirs.fileName())
        return false;
    // The sidecar is written beside its results; the project folder may have moved since.
    return QDir::cleanPath(QFileInfo(m_path).absolutePath()) ==
               QDir::cleanPath(theirs.absolutePath()) ||
           mine.absoluteFilePath() == theirs.absoluteFilePath();
}

void ParticleTraceLayer::setCurrentFrame(int index)
{
    if (!isOpen() || index < 0 || index >= frameCount() || index == m_frameIndex)
        return;
    QString error;
    ParticleFrameData data;
    if (!m_reader.readFrame(index, data, &error)) {
        m_error = error;
        return;
    }
    m_frame = std::move(data);
    m_frameIndex = index;
    projectFrame();
    emit currentFrameChanged(index);
    emit repaintRequested();
}

void ParticleTraceLayer::setResultsFrame(int resultsFrame)
{
    if (!isOpen() || resultsFrame < 0 || frameCount() == 0)
        return;
    const auto &frames = m_reader.resultFrames();
    // The last output frame computed at or before this results frame; frame 0 before the first.
    auto it = std::upper_bound(frames.begin(), frames.end(), resultsFrame);
    const int index = it == frames.begin() ? 0 : int(std::distance(frames.begin(), it)) - 1;
    setCurrentFrame(index);
}

void ParticleTraceLayer::followResults(::SWMM2DResultsLayer *results)
{
    if (results == m_results)
        return;
    if (m_results)
        disconnect(m_results, nullptr, this, nullptr);
    m_results = results;
    updateExtent();
    projectRelease();
    if (!results)
        return;
    connect(results, &::SWMM2DResultsLayer::currentTimeChanged, this,
            &ParticleTraceLayer::setResultsFrame);
    connect(results, &::SWMM2DResultsLayer::sourceChanged, this, [this] {
        updateExtent();
        projectFrame();
        projectRelease();
        emit repaintRequested();
    });
    connect(results, &QObject::destroyed, this, [this] {
        m_results = nullptr;
        updateExtent();
        projectRelease();
    });
    if (results->currentTimeIndex() >= 0)
        setResultsFrame(results->currentTimeIndex());
}

QJsonObject ParticleTraceLayer::savedStyle() const
{
    return ISublayerHost::saveSublayersToJson(*this);
}

void ParticleTraceLayer::restoreStyle(const QJsonObject &j)
{
    ISublayerHost::loadSublayersFromJson(*this, j);
}

QList<ISublayer *> ParticleTraceLayer::sublayers() const
{
    return m_order;
}

bool ParticleTraceLayer::moveSublayer(int from, int to)
{
    if (from == to || from < 0 || to < 0 || from >= m_order.size() || to >= m_order.size())
        return false;
    m_order.move(from, to);
    emit repaintRequested();
    return true;
}

void ParticleTraceLayer::setReleaseRemoved(bool removed)
{
    const int row = m_order.indexOf(m_release);
    if (removed == (row < 0))
        return;
    if (removed) {
        m_releaseRow = row;
        m_order.removeAt(row);
    } else {
        m_order.insert(qBound(0, m_releaseRow, int(m_order.size())), m_release);
    }
    emit childrenChanged();
    emit repaintRequested();
}

void ParticleTraceLayer::prepareSublayersJsonLoad(const QJsonObject &j)
{
    setReleaseRemoved(j.value(QStringLiteral("releaseRemoved")).toBool());
}

void ParticleTraceLayer::saveSublayersJsonState(QJsonObject &j) const
{
    if (!releaseSublayer())
        j.insert(QStringLiteral("releaseRemoved"), true);
}

QVector<QPair<QString, QString>> ParticleTraceLayer::extendedMetadata() const
{
    QVector<QPair<QString, QString>> out;
    if (!isOpen()) {
        out.append({tr("Error"), m_error});
        return out;
    }
    const auto &h = m_reader.header();
    out.append({tr("Results file"), h.resultsPath});
    const QFileInfo results(h.resultsPath);
    if (results.exists() && results.size() != h.resultsSize)
        out.append({tr("Warning"), tr("The results file changed after this trace was computed")});
    out.append({tr("Output frames"), QString::number(frameCount())});
    out.append({tr("Particles"), QString::number(h.schedule.value("particle_count").toInt())});
    out.append({tr("Release"), h.schedule.value("mode").toString()});
    out.append({tr("Mesh cells"), QString::number(h.cellCount)});
    if (!m_results)
        out.append(
            {tr("Time cursor"),
             tr("No open 2D results layer for this file; showing frame %1").arg(m_frameIndex)});
    return out;
}

std::vector<std::unique_ptr<openswmmvis::ui::ILayerStyleSubject>>
ParticleTraceLayer::styleSubjects()
{
    std::vector<std::unique_ptr<openswmmvis::ui::ILayerStyleSubject>> s;
    s.push_back(std::make_unique<openswmmvis::ui::LayerStyleSubject>(tr("Particles"), m_style,
                                                                     QStringLiteral("particles")));
    return s;
}

double ParticleTraceLayer::modelUnitsPerStored() const
{
    if (m_results)
        return m_results->depthToMeshUnits();
    const double m = m_reader.header().metresPerModelUnit;
    return m > 0 && std::isfinite(m) ? 1. / m : 1.;
}

void ParticleTraceLayer::updateExtent()
{
    const QRectF e = m_reader.header().extent;
    if (!e.isValid())
        return;
    const double s = modelUnitsPerStored();
    setExtent(MapExtent(e.left() * s, e.top() * s, e.right() * s, e.bottom() * s));
}

void ParticleTraceLayer::resetTransform()
{
    if (m_transform)
        OGRCoordinateTransformation::DestroyCT(m_transform);
    m_transform = nullptr;
    m_transformValid = true;
}

void ParticleTraceLayer::projectFrame()
{
    const double s = modelUnitsPerStored();
    const int n = m_frame.size();
    std::vector<double> x(static_cast<size_t>(n)), y(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        x[size_t(i)] = m_frame.x[size_t(i)] * s;
        y[size_t(i)] = m_frame.y[size_t(i)] * s;
    }
    if (m_transform && n > 0)
        m_transform->Transform(n, x.data(), y.data());
    m_scenePoints.resize(n);
    for (int i = 0; i < n; ++i)
        m_scenePoints[i] = QPointF(x[size_t(i)], -y[size_t(i)]);
    if (!m_reader.header().extent.isValid())
        m_sceneBounds = boundsOf(m_scenePoints).adjusted(-1, -1, 1, 1);
}

void ParticleTraceLayer::projectRelease()
{
    m_releasePoints.clear();
    m_releaseLines = QPainterPath();
    m_releaseAreas = QPainterPath();
    const double s = modelUnitsPerStored();
    const auto scene = [&](QPointF p) {
        double x = p.x() * s, y = p.y() * s;
        if (m_transform)
            m_transform->Transform(1, &x, &y);
        return QPointF(x, -y);
    };
    QPainterPath cells; // display triangles, merged below so a cell shows no fan diagonals
    for (const QJsonValue &value : m_reader.header().sources) {
        const ReleaseSource source = sourceFromJson(value.toObject());
        switch (source.kind) {
        case ReleaseSource::Kind::Point:
            m_releasePoints.append(scene(source.points[0]));
            break;
        case ReleaseSource::Kind::Segment:
            m_releaseLines.moveTo(scene(source.points[0]));
            m_releaseLines.lineTo(scene(source.points[1]));
            break;
        case ReleaseSource::Kind::Triangle:
            m_releaseAreas.addPolygon(QPolygonF(
                {scene(source.points[0]), scene(source.points[1]), scene(source.points[2])}));
            m_releaseAreas.closeSubpath();
            break;
        case ReleaseSource::Kind::Polygon: {
            QPolygonF ring;
            for (const QPointF &p : source.ring)
                ring.append(scene(p));
            m_releaseAreas.addPolygon(ring);
            m_releaseAreas.closeSubpath();
            break;
        }
        case ReleaseSource::Kind::Cell: {
            if (!m_results)
                break;
            // The results layer's display triangles are already in scene coordinates.
            const auto &first = m_results->cellTriRange();
            if (source.cell < 0 || size_t(source.cell) + 1 >= first.size())
                break;
            for (int t = first[size_t(source.cell)];
                 t < first[size_t(source.cell) + 1] && t < m_results->m_sceneTris.size(); ++t) {
                const auto &tri = m_results->m_sceneTris[t];
                cells.addPolygon(QPolygonF({tri.a, tri.b, tri.c, tri.a}));
            }
            break;
        }
        }
    }
    if (!cells.isEmpty())
        m_releaseAreas.addPath(cells.simplified());
}

void ParticleTraceLayer::populateScene(QGraphicsScene *scene, const MapExtent &,
                                       const SpatialReferenceSystem *canvas)
{
    if (!scene || !isVisible() || !isOpen())
        return;
    resetTransform();
    if (srs() && canvas && !srs()->equals(*canvas)) {
        m_transform = srs()->createTransformationTo(*canvas);
        if (!m_transform) {
            m_transformValid = false;
            return;
        }
    }
    const QRectF e = m_reader.header().extent;
    if (e.isValid()) {
        const double s = modelUnitsPerStored();
        double x[4] = {e.left() * s, e.right() * s, e.right() * s, e.left() * s};
        double y[4] = {e.top() * s, e.top() * s, e.bottom() * s, e.bottom() * s};
        if (m_transform)
            m_transform->Transform(4, x, y);
        QVector<QPointF> corners;
        for (int i = 0; i < 4; ++i)
            corners.append(QPointF(x[i], -y[i]));
        m_sceneBounds = boundsOf(corners);
        const double margin = std::max({m_sceneBounds.width(), m_sceneBounds.height(), 1.}) * .05;
        m_sceneBounds.adjust(-margin, -margin, margin, margin);
    }
    projectFrame();
    projectRelease();
    auto *item = new Item(this);
    item->setData(0, QVariant::fromValue(reinterpret_cast<quintptr>(this)));
    item->setZValue(layerZValue());
    scene->addItem(item);
    m_item = item;
}

void ParticleTraceLayer::depopulateScene(QGraphicsScene *scene)
{
    OpenSWMMVisLayer::depopulateScene(scene);
    m_item = nullptr;
}

void ParticleTraceLayer::paint(QPainter *p) const
{
    for (const ISublayer *part : m_order)
        part == m_release ? paintRelease(p) : paintParticles(p);
}

void ParticleTraceLayer::paintRelease(QPainter *p) const
{
    if (!m_release->isVisible() ||
        (m_releasePoints.isEmpty() && m_releaseLines.isEmpty() && m_releaseAreas.isEmpty()))
        return;
    // Dark strokes over a light halo read on the depth colors and on imagery alike; points
    // are rings, unlike the solid particle markers.
    const qreal alpha = opacity() * m_release->opacity();
    QColor ink(0x1b, 0x1f, 0x2a), halo(Qt::white), fill(ink);
    ink.setAlphaF(.9 * alpha);
    halo.setAlphaF(.75 * alpha);
    fill.setAlphaF(.18 * alpha);
    const auto pen = [](const QColor &color, qreal width) {
        QPen pen(color, width);
        pen.setCosmetic(true); // screen-size strokes at every zoom
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        return pen;
    };
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    p->fillPath(m_releaseAreas, fill);
    for (const auto &[color, width] : {std::pair{halo, 4.5}, std::pair{ink, 2.}}) {
        p->strokePath(m_releaseAreas, pen(color, width));
        p->strokePath(m_releaseLines, pen(color, width));
    }
    p->setPen(pen(ink, 11));
    p->drawPoints(m_releasePoints.constData(), m_releasePoints.size());
    p->setPen(pen(halo, 6));
    p->drawPoints(m_releasePoints.constData(), m_releasePoints.size());
    p->restore();
}

void ParticleTraceLayer::paintParticles(QPainter *p) const
{
    if (!m_particles->isVisible() || m_scenePoints.isEmpty())
        return;
    QColor color = m_style->color();
    color.setAlphaF(color.alphaF() * opacity() * m_particles->opacity());
    QPen pen(color, m_style->sizePx());
    pen.setCosmetic(true); // screen-size markers at every zoom
    pen.setCapStyle(Qt::RoundCap);
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    p->setPen(pen);
    if (m_style->showStranded()) {
        p->drawPoints(m_scenePoints.constData(), m_scenePoints.size());
    } else {
        QVector<QPointF> active;
        active.reserve(m_scenePoints.size());
        for (int i = 0; i < m_scenePoints.size(); ++i)
            if (m_frame.state[size_t(i)] == quint8(ParticleState::Active))
                active.append(m_scenePoints[i]);
        p->drawPoints(active.constData(), active.size());
    }
    p->restore();
}

} // namespace openswmmvis::particles
