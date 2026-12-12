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
#include "render/intervalbinner.h"
#include "render/legendsymbolitem.h"
#include "render/symbolstyle.h"
#include "ui/dialogs/ilayerstylesubject.h"
#include <ogr_spatialref.h>
#include <QDir>
#include <QFileInfo>
#include <QGraphicsItem>
#include <QCoreApplication>
#include <QGraphicsScene>
#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <QPen>
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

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

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

QString text(const char *source)
{
    return QCoreApplication::translate("ParticleTraceLayer", source);
}

const MeshAttribute *findAttribute(const QVector<MeshAttribute> &list, const QByteArray &key)
{
    for (const MeshAttribute &a : list)
        if (a.key == key)
            return &a;
    return nullptr;
}

/** The color a row's style gives a value: by category, by class, along the ramp, or the no-data
 *  color; invalid for a hidden category. */
class ColorRule
{
public:
    ColorRule(const AttributeColoredStyle &style, const QColor &uniform, double lo, double hi,
              const QVector<double> &samples)
        : m_style(style), m_uniform(uniform), m_lo(lo), m_hi(hi > lo ? hi : lo + 1)
    {
        m_keyed = style.colorsByAttribute();
        m_category = m_keyed && style.colorsByCategory();
        m_classified = m_keyed && !m_category &&
                       style.scheme().mode() == ClassificationScheme::ClassMode::Classified;
        if (m_classified)
            m_edges = style.scheme().levelEdges(m_lo, m_hi, samples);
    }
    QColor operator()(double v) const
    {
        if (!m_keyed)
            return m_uniform;
        if (!std::isfinite(v))
            return m_style.noDataColor();
        if (m_category) {
            const int c = int(std::lround(v));
            return m_style.categoryVisible(c) ? m_style.categoryColorForValue(c) : QColor();
        }
        return m_classified ? m_style.scheme().colorForClassified(v, m_edges)
                            : m_style.scheme().colorForValue(v, m_lo, m_hi);
    }

private:
    const AttributeColoredStyle &m_style;
    QColor m_uniform;
    double m_lo, m_hi;
    bool m_keyed = false, m_category = false, m_classified = false;
    QVector<double> m_edges;
};

/** The finite range of @p values; false when there is none. */
bool finiteRange(const QVector<double> &values, double *lo, double *hi)
{
    bool any = false;
    for (double v : values) {
        if (!std::isfinite(v))
            continue;
        *lo = any ? std::min(*lo, v) : v;
        *hi = any ? std::max(*hi, v) : v;
        any = true;
    }
    return any;
}

void readSizeChannel(SizeChannel &channel, const QJsonValue &value, bool areaScaled)
{
    if (value.isObject())
        channel = SizeChannel::fromJson(value.toObject(), areaScaled);
}
} // namespace

// ---------------------------------------------------------------------------
// Attribute catalogs
// ---------------------------------------------------------------------------

const QVector<MeshAttribute> &particleAttributes()
{
    using K = MeshAttribute::Kind;
    static const QVector<MeshAttribute> list{
        {"age", text("Age (h)"), K::Numeric, false, true, text("Hours since the release.")},
        {"mass", text("Mass"), K::Numeric, false, true, text("Mass the particle carries.")},
        {"speed", text("Speed (m/s)"), K::Numeric, false, true,
         text("Water speed at the particle.")},
        {"depth", text("Water depth (m)"), K::Numeric, false, true,
         text("Water depth at the particle.")},
        {"source", text("Release source"), K::Category, false, true,
         text("The release geometry the particle came from.")},
        {"state", text("State"), K::Category, false, true,
         text("Moving, or held on a dry cell (stranded).")}};
    return list;
}

const QVector<MeshAttribute> &releaseAttributes()
{
    using K = MeshAttribute::Kind;
    static const QVector<MeshAttribute> list{
        {"source", text("Release source"), K::Category, false, true,
         text("Each release geometry on its own.")},
        {"kind", text("Kind"), K::Category, false, true,
         text("Point, line, triangle, cell or polygon.")},
        {"massReleased", text("Mass released"), K::Numeric, false, true,
         text("Mass the source released over the run.")},
        {"particlesReleased", text("Particles released"), K::Numeric, false, true,
         text("Particles the source released over the run.")}};
    return list;
}

const QVector<MeshAttribute> &concentrationAttributes()
{
    static const QVector<MeshAttribute> list{
        {"concentration", text("Concentration (mass/m\u00b3)"), MeshAttribute::Kind::Numeric, false,
         true, text("Mass the particles hold in the cell per m\u00b3 of its water.")}};
    return list;
}

// ---------------------------------------------------------------------------
// ParticleStyle
// ---------------------------------------------------------------------------

ParticleStyle::ParticleStyle(QObject *parent) : AttributeColoredStyle(MeshDomain::Vertex, parent)
{
    m_sizeChannel.areaScaled = true;
    m_sizeChannel.minPx = 3;
    m_sizeChannel.maxPx = 12;
}

const MeshAttribute *ParticleStyle::attribute() const
{
    return findAttribute(particleAttributes(), colorByAttributeKey());
}

QByteArray ParticleStyle::acceptedAttributeKey(const QByteArray &key) const
{
    return findAttribute(particleAttributes(), key) ? key : QByteArray();
}

void ParticleStyle::setShape(MarkerShape v)
{
    if (v == m_shape)
        return;
    m_shape = v;
    setDirty();
}

void ParticleStyle::setOutlineColor(const QColor &c)
{
    if (!c.isValid() || c == m_outlineColor)
        return;
    m_outlineColor = c;
    setDirty();
}

void ParticleStyle::setOutlineWidthPx(double v)
{
    v = std::clamp(v, 0., 10.);
    if (qFuzzyCompare(v + 1., m_outlineWidthPx + 1.))
        return;
    m_outlineWidthPx = v;
    setDirty();
}

void ParticleStyle::setSizeChannel(const SizeChannel &c)
{
    if (c == m_sizeChannel)
        return;
    m_sizeChannel = c;
    m_sizeChannel.areaScaled = true;
    setDirty();
}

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
    QJsonObject j{{"color", m_color.name(QColor::HexArgb)},
                  {"sizePx", m_sizePx},
                  {"showStranded", m_showStranded},
                  {"surface3D", m_surface3D == Surface3D::Terrain ? QStringLiteral("terrain")
                                                                  : QStringLiteral("water")},
                  {"heightOffset3D", m_heightOffset3D},
                  {"shape", markerShapeToString(m_shape)},
                  {"outlineColor", m_outlineColor.name(QColor::HexArgb)},
                  {"outlineWidthPx", m_outlineWidthPx},
                  {"sizeChannel", m_sizeChannel.toJson()}};
    writeAttributeJson(j);
    return j;
}

void ParticleStyle::fromJson(const QJsonObject &j)
{
    readAttributeJson(j);
    if (j.value("shape").isString())
        m_shape = markerShapeFromString(j.value("shape").toString());
    const QColor outline(j.value("outlineColor").toString());
    if (outline.isValid())
        m_outlineColor = outline;
    if (j.value("outlineWidthPx").isDouble())
        m_outlineWidthPx = std::clamp(j.value("outlineWidthPx").toDouble(), 0., 10.);
    readSizeChannel(m_sizeChannel, j.value("sizeChannel"), true);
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
// ReleaseStyle
// ---------------------------------------------------------------------------

ReleaseStyle::ReleaseStyle(QObject *parent) : AttributeColoredStyle(MeshDomain::Edge, parent)
{
    m_sizeChannel.areaScaled = true;
    m_sizeChannel.minPx = 7;
    m_sizeChannel.maxPx = 22;
    m_widthChannel.minPx = 1;
    m_widthChannel.maxPx = 6;
}

const MeshAttribute *ReleaseStyle::attribute() const
{
    return findAttribute(releaseAttributes(), colorByAttributeKey());
}

QByteArray ReleaseStyle::acceptedAttributeKey(const QByteArray &key) const
{
    return findAttribute(releaseAttributes(), key) ? key : QByteArray();
}

void ReleaseStyle::setColor(const QColor &c)
{
    if (!c.isValid() || c == m_color)
        return;
    m_color = c;
    setDirty();
}

void ReleaseStyle::setLineWidthPx(double v)
{
    v = std::clamp(v, .5, 20.);
    if (qFuzzyCompare(v, m_lineWidthPx))
        return;
    m_lineWidthPx = v;
    setDirty();
}

void ReleaseStyle::setLineStyle(Qt::PenStyle v)
{
    if (v == m_lineStyle)
        return;
    m_lineStyle = v;
    setDirty();
}

void ReleaseStyle::setHalo(bool v)
{
    if (v == m_halo)
        return;
    m_halo = v;
    setDirty();
}

void ReleaseStyle::setAreaOpacity(double v)
{
    v = std::clamp(v, 0., 1.);
    if (qFuzzyCompare(v + 1., m_areaOpacity + 1.))
        return;
    m_areaOpacity = v;
    setDirty();
}

void ReleaseStyle::setPointSizePx(double v)
{
    v = std::clamp(v, 2., 60.);
    if (qFuzzyCompare(v, m_pointSizePx))
        return;
    m_pointSizePx = v;
    setDirty();
}

void ReleaseStyle::setPointShape(MarkerShape v)
{
    if (v == m_pointShape)
        return;
    m_pointShape = v;
    setDirty();
}

void ReleaseStyle::setPointFill(const QColor &c)
{
    if (!c.isValid() || c == m_pointFill)
        return;
    m_pointFill = c;
    setDirty();
}

void ReleaseStyle::setSizeChannel(const SizeChannel &c)
{
    if (c == m_sizeChannel)
        return;
    m_sizeChannel = c;
    m_sizeChannel.areaScaled = true;
    setDirty();
}

void ReleaseStyle::setWidthChannel(const SizeChannel &c)
{
    if (c == m_widthChannel)
        return;
    m_widthChannel = c;
    m_widthChannel.areaScaled = false;
    setDirty();
}

QJsonObject ReleaseStyle::toJson() const
{
    QJsonObject j{{"color", m_color.name(QColor::HexArgb)},
                  {"lineWidthPx", m_lineWidthPx},
                  {"lineStyle", int(m_lineStyle)},
                  {"halo", m_halo},
                  {"areaOpacity", m_areaOpacity},
                  {"pointSizePx", m_pointSizePx},
                  {"pointShape", markerShapeToString(m_pointShape)},
                  {"pointFill", m_pointFill.name(QColor::HexArgb)},
                  {"sizeChannel", m_sizeChannel.toJson()},
                  {"widthChannel", m_widthChannel.toJson()}};
    writeAttributeJson(j);
    return j;
}

void ReleaseStyle::fromJson(const QJsonObject &j)
{
    readAttributeJson(j);
    const QColor c(j.value("color").toString());
    if (c.isValid())
        m_color = c;
    if (j.value("lineWidthPx").isDouble())
        m_lineWidthPx = std::clamp(j.value("lineWidthPx").toDouble(), .5, 20.);
    if (j.value("lineStyle").isDouble())
        m_lineStyle = Qt::PenStyle(std::clamp(j.value("lineStyle").toInt(), 1, 5));
    if (j.value("halo").isBool())
        m_halo = j.value("halo").toBool();
    if (j.value("areaOpacity").isDouble())
        m_areaOpacity = std::clamp(j.value("areaOpacity").toDouble(), 0., 1.);
    if (j.value("pointSizePx").isDouble())
        m_pointSizePx = std::clamp(j.value("pointSizePx").toDouble(), 2., 60.);
    if (j.value("pointShape").isString())
        m_pointShape = markerShapeFromString(j.value("pointShape").toString());
    const QColor fill(j.value("pointFill").toString());
    if (fill.isValid())
        m_pointFill = fill;
    readSizeChannel(m_sizeChannel, j.value("sizeChannel"), true);
    readSizeChannel(m_widthChannel, j.value("widthChannel"), false);
    setDirty();
}

// ---------------------------------------------------------------------------
// ConcentrationStyle
// ---------------------------------------------------------------------------

ConcentrationStyle::ConcentrationStyle(QObject *parent)
    : AttributeColoredStyle(MeshDomain::Cell, parent)
{
    setColorByAttributeKey("concentration");
}

const MeshAttribute *ConcentrationStyle::attribute() const
{
    return findAttribute(concentrationAttributes(), colorByAttributeKey());
}

QByteArray ConcentrationStyle::acceptedAttributeKey(const QByteArray &) const
{
    return QByteArrayLiteral("concentration");
}

void ConcentrationStyle::setHideZero(bool v)
{
    if (v == m_hideZero)
        return;
    m_hideZero = v;
    setDirty();
}

QJsonObject ConcentrationStyle::toJson() const
{
    QJsonObject j{{"hideZero", m_hideZero}};
    writeAttributeJson(j);
    return j;
}

void ConcentrationStyle::fromJson(const QJsonObject &j)
{
    readAttributeJson(j);
    if (j.value("hideZero").isBool())
        m_hideZero = j.value("hideZero").toBool();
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

const AttributeLegendInputs &ParticleSublayer::legendInputs() const
{
    return m_owner->particleLegendInputs();
}

QList<LegendSymbolItem> ParticleSublayer::legendSymbolItems() const
{
    const ParticleStyle *style = m_owner->particleStyle();
    QVariantMap props;
    props.insert(QStringLiteral("size"), style->sizePx());
    props.insert(QStringLiteral("shape"), int(style->shape()));
    if (style->outlineWidthPx() > 0) {
        SymbolProps::writeColor(props, QStringLiteral("outlineColor"), style->outlineColor());
        props.insert(QStringLiteral("outlineWidth"), style->outlineWidthPx());
    }
    if (style->colorsByAttribute())
        return attributeLegendRows(*style, legendInputs(), id(),
                                   attributeLegendTitle(*style, legendInputs()),
                                   SymbolLayerKind::SimpleMarker, props, style->color(), 1.);
    LegendSymbolItem item;
    item.sublayerId = id();
    item.classKey = QStringLiteral("single");
    item.label = displayName();
    SymbolLayer marker;
    marker.kind = SymbolLayerKind::SimpleMarker;
    marker.props = props;
    SymbolProps::writeColor(marker.props, QStringLiteral("fillColor"), style->color());
    item.symbol.layers.append(marker);
    return {item};
}

// ---------------------------------------------------------------------------
// ReleaseSublayer
// ---------------------------------------------------------------------------

ReleaseSublayer::ReleaseSublayer(ParticleTraceLayer *owner) : ISublayer(owner), m_owner(owner) {}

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

SublayerStyle *ReleaseSublayer::style()
{
    return m_owner->releaseStyle();
}

const AttributeLegendInputs &ReleaseSublayer::legendInputs() const
{
    return m_owner->releaseLegendInputs();
}

QList<LegendSymbolItem> ReleaseSublayer::legendSymbolItems() const
{
    const ReleaseStyle *style = m_owner->releaseStyle();
    QVariantMap props;
    props.insert(QStringLiteral("width"), style->lineWidthPx());
    if (style->colorsByAttribute())
        return attributeLegendRows(*style, legendInputs(), id(),
                                   attributeLegendTitle(*style, legendInputs()),
                                   SymbolLayerKind::SimpleLine, props, style->color(), 1.);
    return {legendSwatch(id(), QStringLiteral("single"), displayName(), style->color(), 1.,
                         SymbolLayerKind::SimpleLine, props)};
}

// ---------------------------------------------------------------------------
// ConcentrationSublayer
// ---------------------------------------------------------------------------

ConcentrationSublayer::ConcentrationSublayer(ParticleTraceLayer *owner)
    : ISublayer(owner), m_owner(owner)
{
}

QString ConcentrationSublayer::displayName() const
{
    return tr("Concentration");
}

void ConcentrationSublayer::setVisible(bool v)
{
    if (v == m_visible)
        return;
    m_visible = v;
    invalidate();
}

void ConcentrationSublayer::setOpacity(qreal v)
{
    v = std::clamp(v, 0., 1.);
    if (qFuzzyCompare(v, m_opacity))
        return;
    m_opacity = v;
    invalidate();
}

SublayerStyle *ConcentrationSublayer::style()
{
    return m_owner->concentrationStyle();
}

const AttributeLegendInputs &ConcentrationSublayer::legendInputs() const
{
    return m_owner->concentrationLegendInputs();
}

QList<LegendSymbolItem> ConcentrationSublayer::legendSymbolItems() const
{
    const ConcentrationStyle *style = m_owner->concentrationStyle();
    return attributeLegendRows(*style, legendInputs(), id(),
                               attributeLegendTitle(*style, legendInputs()),
                               SymbolLayerKind::SimpleFill, {}, style->noDataColor(), 1.);
}

// ---------------------------------------------------------------------------
// ParticleTraceLayer
// ---------------------------------------------------------------------------

ParticleTraceLayer::ParticleTraceLayer(const QString &tracePath, OpenSWMMVisWorkspace *workspace)
    : OpenSWMMVisLayer(QFileInfo(tracePath).completeBaseName(), workspace), m_path(tracePath),
      m_style(new ParticleStyle(this)), m_releaseStyle(new ReleaseStyle(this)),
      m_concentrationStyle(new ConcentrationStyle(this)), m_particles(new ParticleSublayer(this)),
      m_release(new ReleaseSublayer(this)), m_concentration(new ConcentrationSublayer(this)),
      m_order{m_concentration, m_release, m_particles}
{
    setLayerType(SWMMParticleTraceLayer);
    // The legend inputs follow the color attribute before the rows announce the change.
    connect(m_style, &SublayerStyle::styleChanged, this, &ParticleTraceLayer::refreshLegendInputs);
    connect(m_releaseStyle, &SublayerStyle::styleChanged, this,
            &ParticleTraceLayer::refreshLegendInputs);
    connect(m_concentrationStyle, &SublayerStyle::styleChanged, this,
            &ParticleTraceLayer::refreshLegendInputs);
    connect(m_style, &SublayerStyle::styleChanged, m_particles, &ISublayer::invalidate);
    connect(m_releaseStyle, &SublayerStyle::styleChanged, m_release, &ISublayer::invalidate);
    connect(m_concentrationStyle, &SublayerStyle::styleChanged, m_concentration,
            &ISublayer::invalidate);
    connect(m_particles, &ISublayer::invalidated, this, &OpenSWMMVisLayer::repaintRequested);
    connect(m_release, &ISublayer::invalidated, this, &OpenSWMMVisLayer::repaintRequested);
    connect(m_concentration, &ISublayer::invalidated, this, &OpenSWMMVisLayer::repaintRequested);
    if (!m_reader.open(tracePath, &m_error))
        return;
    projectRelease();
    const auto &schedule = m_reader.header().schedule;
    const QString mode = schedule.value("mode").toString();
    setName(tr("Particle trace %1 (%2)")
                .arg(QFileInfo(tracePath).completeBaseName().section(QLatin1String(".ptrace-"), 1),
                     mode == QLatin1String("constant") ? tr("constant release") : tr("pulse")));
    updateExtent();
    refreshLegendInputs();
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
    if (!m_reader.readConcentration(index, m_cellValues))
        m_cellValues.clear();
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

void ParticleTraceLayer::onSublayersJsonLoaded(const QJsonObject &j)
{
    for (const QJsonValue &row : j.value(QStringLiteral("sublayers")).toArray())
        if (row.toObject().value(QStringLiteral("id")).toString() == m_concentration->id())
            return;
    moveSublayer(int(m_order.indexOf(m_concentration)), 0);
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
    s.push_back(std::make_unique<openswmmvis::ui::LayerStyleSubject>(
        tr("Release geometry"), m_releaseStyle, QStringLiteral("release")));
    s.push_back(std::make_unique<openswmmvis::ui::LayerStyleSubject>(
        tr("Concentration"), m_concentrationStyle, QStringLiteral("concentration")));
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
    m_releaseShapes.clear();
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
        ReleaseShape shape;
        shape.sourceId = source.sourceId;
        shape.kind = source.kind;
        switch (source.kind) {
        case ReleaseSource::Kind::Point:
            shape.points.append(scene(source.points[0]));
            m_releasePoints.append(shape.points.front());
            break;
        case ReleaseSource::Kind::Segment:
            shape.lines.moveTo(scene(source.points[0]));
            shape.lines.lineTo(scene(source.points[1]));
            m_releaseLines.addPath(shape.lines);
            break;
        case ReleaseSource::Kind::Triangle:
            shape.area.addPolygon(QPolygonF(
                {scene(source.points[0]), scene(source.points[1]), scene(source.points[2])}));
            shape.area.closeSubpath();
            m_releaseAreas.addPath(shape.area);
            break;
        case ReleaseSource::Kind::Polygon: {
            QPolygonF ring;
            for (const QPointF &p : source.ring)
                ring.append(scene(p));
            shape.area.addPolygon(ring);
            shape.area.closeSubpath();
            m_releaseAreas.addPath(shape.area);
            break;
        }
        case ReleaseSource::Kind::Cell: {
            if (!m_results)
                break;
            // The results layer's display triangles are already in scene coordinates.
            const auto &first = m_results->cellTriRange();
            if (source.cell < 0 || size_t(source.cell) + 1 >= first.size())
                break;
            QPainterPath cell;
            for (int t = first[size_t(source.cell)];
                 t < first[size_t(source.cell) + 1] && t < m_results->m_sceneTris.size(); ++t) {
                const auto &tri = m_results->m_sceneTris[t];
                cell.addPolygon(QPolygonF({tri.a, tri.b, tri.c, tri.a}));
            }
            cells.addPath(cell);
            shape.area = cell.simplified();
            break;
        }
        }
        m_releaseShapes.append(shape);
    }
    if (!cells.isEmpty())
        m_releaseAreas.addPath(cells.simplified());
    refreshLegendInputs();
}

double ParticleTraceLayer::particleValue(const QByteArray &key, int i) const
{
    if (i < 0 || i >= m_frame.size())
        return kNaN;
    const auto k = size_t(i);
    if (key == "age")
        return m_frame.age[k] / 3600.;
    if (key == "mass")
        return m_frame.mass[k];
    if (key == "speed")
        return m_frame.speed[k];
    if (key == "depth")
        return m_frame.depth[k];
    if (key == "source")
        return m_frame.source[k];
    if (key == "state")
        return m_frame.state[k];
    return kNaN;
}

double ParticleTraceLayer::releaseValue(const QByteArray &key, int i) const
{
    if (i < 0 || i >= m_releaseShapes.size())
        return kNaN;
    const ReleaseShape &shape = m_releaseShapes[i];
    if (key == "source")
        return shape.sourceId;
    if (key == "kind")
        return int(shape.kind);
    if (key != "massReleased" && key != "particlesReleased")
        return kNaN;
    for (const QJsonValue &value : m_reader.header().released) {
        const QJsonObject totals = value.toObject();
        if (totals.value("source_id").toInt(-1) == shape.sourceId)
            return totals.value(key == "massReleased" ? "mass" : "particles").toDouble(kNaN);
    }
    return kNaN;
}

bool ParticleTraceLayer::particleRange(const QByteArray &key, double *lo, double *hi) const
{
    const auto &ranges = m_reader.ranges();
    const auto it = ranges.find(QString::fromUtf8(key));
    if (it == ranges.end() || !std::isfinite(it->second.first) ||
        !std::isfinite(it->second.second) || it->second.first > it->second.second)
        return false;
    const double scale = key == "age" ? 1. / 3600. : 1.;
    *lo = it->second.first * scale;
    *hi = it->second.second * scale;
    return true;
}

QVector<double> ParticleTraceLayer::particleSamples(const QByteArray &key) const
{
    if (const auto it = m_particleSamples.constFind(key); it != m_particleSamples.cend())
        return it.value();
    QVector<double> out;
    const int frames = frameCount();
    const int picks = std::min(frames, 8);
    ParticleFrameData data;
    for (int k = 0; k < picks; ++k) {
        const int index = picks == 1 ? 0 : int(std::lround(double(k) * (frames - 1) / (picks - 1)));
        if (!m_reader.readFrame(index, data))
            continue;
        const std::vector<float> *values = key == "age"     ? &data.age
                                           : key == "mass"  ? &data.mass
                                           : key == "speed" ? &data.speed
                                           : key == "depth" ? &data.depth
                                                            : nullptr;
        if (!values)
            break;
        const size_t stride = std::max<size_t>(1, values->size() / 2500);
        for (size_t i = 0; i < values->size(); i += stride)
            if (std::isfinite((*values)[i]))
                out.append(key == "age" ? (*values)[i] / 3600. : (*values)[i]);
    }
    m_particleSamples.insert(key, out);
    return out;
}

bool ParticleTraceLayer::releaseRange(const QByteArray &key, double *lo, double *hi) const
{
    return finiteRange(releaseSamples(key), lo, hi);
}

QVector<double> ParticleTraceLayer::releaseSamples(const QByteArray &key) const
{
    QVector<double> out;
    for (int i = 0; i < m_releaseShapes.size(); ++i)
        out.append(releaseValue(key, i));
    return out;
}

bool ParticleTraceLayer::concentrationRange(double *lo, double *hi) const
{
    const auto &ranges = m_reader.ranges();
    const auto it = ranges.find(QStringLiteral("concentration"));
    if (it != ranges.end() && std::isfinite(it->second.first) && std::isfinite(it->second.second) &&
        it->second.first < it->second.second) {
        *lo = it->second.first;
        *hi = it->second.second;
        return true;
    }
    return finiteRange(concentrationSamples(), lo, hi);
}

QVector<double> ParticleTraceLayer::concentrationSamples() const
{
    if (m_concentrationSamples)
        return *m_concentrationSamples;
    QVector<double> out;
    const int frames = frameCount();
    const int picks = std::min(frames, 8);
    std::vector<float> values;
    std::vector<float> held;
    for (int k = 0; k < picks; ++k) {
        const int index = picks == 1 ? 0 : int(std::lround(double(k) * (frames - 1) / (picks - 1)));
        if (!m_reader.readConcentration(index, values))
            continue;
        held.clear(); // the cells with mass
        for (float v : values)
            if (std::isfinite(v) && v > 0)
                held.push_back(v);
        const size_t stride = std::max<size_t>(1, held.size() / 2500);
        for (size_t i = 0; i < held.size(); i += stride)
            out.append(held[i]);
    }
    m_concentrationSamples = out;
    return out;
}

void ParticleTraceLayer::refreshLegendInputs()
{
    // Both rows' inputs hold for the whole run (stored ranges, spread samples, every category
    // that can occur), so a frame step changes none of them.
    const auto build = [](const AttributeColoredStyle &style, auto range, auto samples,
                          QVector<int> present, QStringList names) {
        AttributeLegendInputs in;
        if (!style.colorsByAttribute())
            return in;
        if (style.colorsByCategory()) {
            std::sort(present.begin(), present.end());
            present.erase(std::unique(present.begin(), present.end()), present.end());
            in.present = present;
            in.names = names;
            in.hasData = !present.isEmpty();
            return in;
        }
        in.hasRange = range(&in.lo, &in.hi);
        in.hasData = in.hasRange;
        if (in.hasRange)
            in.samples = samples();
        return in;
    };
    const QByteArray pKey = m_style->colorByAttributeKey();
    QVector<int> sources;
    int maxSource = 0;
    for (const ReleaseShape &shape : m_releaseShapes) {
        sources.append(shape.sourceId);
        maxSource = std::max(maxSource, shape.sourceId);
    }
    QStringList sourceNames;
    for (int id = 0; id <= maxSource; ++id)
        sourceNames.append(tr("Source %1").arg(id));
    m_particleInputs = build(
        *m_style, [&](double *lo, double *hi) { return particleRange(pKey, lo, hi); },
        [&] { return particleSamples(pKey); },
        pKey == "state" ? QVector<int>{int(ParticleState::Active), int(ParticleState::Stranded)}
                        : sources,
        pKey == "state"
            ? QStringList{tr("Pending"), tr("Moving"), tr("Stranded"), tr("Left the mesh"),
                          tr("Left to 1D"), tr("Expired"), tr("Unplaced")}
            : sourceNames);
    const QByteArray rKey = m_releaseStyle->colorByAttributeKey();
    QVector<int> kinds;
    for (const ReleaseShape &shape : m_releaseShapes)
        kinds.append(int(shape.kind));
    m_releaseInputs = build(
        *m_releaseStyle, [&](double *lo, double *hi) { return releaseRange(rKey, lo, hi); },
        [&] { return releaseSamples(rKey); }, rKey == "kind" ? kinds : sources,
        rKey == "kind"
            ? QStringList{tr("Point"), tr("Line"), tr("Triangle"), tr("Cell"), tr("Polygon")}
            : sourceNames);
    m_concentrationInputs = build(
        *m_concentrationStyle, [&](double *lo, double *hi) { return concentrationRange(lo, hi); },
        [&] { return concentrationSamples(); }, {}, {});
}

ParticleTraceLayer::Looks ParticleTraceLayer::particleLooks() const
{
    Looks out;
    const int n = m_frame.size();
    out.colors.fill(m_style->color(), n);
    out.sizes.fill(m_style->sizePx(), n);
    const QByteArray key = m_style->colorByAttributeKey();
    double lo = 0, hi = 1;
    if (!key.isEmpty() && !m_style->colorsByCategory() && !particleRange(key, &lo, &hi))
        lo = 0, hi = 1;
    const ColorRule color(*m_style, m_style->color(), lo, hi,
                          key.isEmpty() || m_style->colorsByCategory() ? QVector<double>{}
                                                                       : particleSamples(key));
    const SizeChannel &channel = m_style->sizeChannel();
    const QByteArray sizeKey = channel.attribute.toUtf8();
    double sLo = channel.userMin, sHi = channel.userMax;
    bool sized = channel.enabled && !sizeKey.isEmpty();
    if (sized && channel.rangeMode == RangeMode::FixedOverRun)
        sized = particleRange(sizeKey, &sLo, &sHi);
    if (sized && channel.rangeMode == RangeMode::PerFrameAutoStretch) {
        QVector<double> values;
        for (int i = 0; i < n; ++i)
            values.append(particleValue(sizeKey, i));
        sized = finiteRange(values, &sLo, &sHi);
    }
    for (int i = 0; i < n; ++i) {
        if (!m_style->showStranded() && m_frame.state[size_t(i)] != quint8(ParticleState::Active)) {
            out.colors[i] = QColor();
            continue;
        }
        if (!key.isEmpty())
            out.colors[i] = color(particleValue(key, i));
        if (sized) {
            const double px = channel.pixels(particleValue(sizeKey, i), sLo, sHi);
            if (std::isfinite(px))
                out.sizes[i] = px;
        }
    }
    return out;
}

QVector<QColor> ParticleTraceLayer::concentrationLooks() const
{
    const ConcentrationStyle *style = m_concentrationStyle;
    QVector<QColor> out(int(m_cellValues.size()));
    double lo = 0, hi = 1;
    if (!concentrationRange(&lo, &hi))
        lo = 0, hi = 1;
    const ColorRule color(*style, style->noDataColor(), lo, hi, concentrationSamples());
    for (int c = 0; c < out.size(); ++c) {
        const double v = m_cellValues[size_t(c)];
        if (v == 0 && style->hideZero())
            continue;
        out[c] = color(v);
    }
    return out;
}

ParticleTraceLayer::Looks ParticleTraceLayer::releaseLooks() const
{
    Looks out;
    const int n = m_releaseShapes.size();
    const ReleaseStyle *style = m_releaseStyle;
    out.colors.fill(style->color(), n);
    out.sizes.fill(style->lineWidthPx(), n);
    out.pointSizes.fill(style->pointSizePx(), n);
    const QByteArray key = style->colorByAttributeKey();
    double lo = 0, hi = 1;
    if (!key.isEmpty() && !style->colorsByCategory() && !releaseRange(key, &lo, &hi))
        lo = 0, hi = 1;
    const ColorRule color(*style, style->color(), lo, hi,
                          key.isEmpty() || style->colorsByCategory() ? QVector<double>{}
                                                                     : releaseSamples(key));
    const auto channelRange = [&](const SizeChannel &channel, double *cLo, double *cHi) {
        if (!channel.enabled || channel.attribute.isEmpty())
            return false;
        if (channel.rangeMode == RangeMode::FixedUser) {
            *cLo = channel.userMin;
            *cHi = channel.userMax;
            return true;
        }
        return releaseRange(channel.attribute.toUtf8(), cLo, cHi);
    };
    double wLo = 0, wHi = 1, pLo = 0, pHi = 1;
    const bool widthOn = channelRange(style->widthChannel(), &wLo, &wHi);
    const bool sizeOn = channelRange(style->sizeChannel(), &pLo, &pHi);
    for (int i = 0; i < n; ++i) {
        if (!key.isEmpty())
            out.colors[i] = color(releaseValue(key, i));
        if (widthOn) {
            const double px = style->widthChannel().pixels(
                releaseValue(style->widthChannel().attribute.toUtf8(), i), wLo, wHi);
            if (std::isfinite(px))
                out.sizes[i] = px;
        }
        if (sizeOn) {
            const double px = style->sizeChannel().pixels(
                releaseValue(style->sizeChannel().attribute.toUtf8(), i), pLo, pHi);
            if (std::isfinite(px))
                out.pointSizes[i] = px;
        }
    }
    return out;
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
    for (const ISublayer *part : m_order) {
        if (part == m_concentration)
            paintConcentration(p);
        else if (part == m_release)
            paintRelease(p);
        else
            paintParticles(p);
    }
}

void ParticleTraceLayer::paintConcentration(QPainter *p) const
{
    if (!m_concentration->isVisible() || m_cellValues.empty() || !m_results)
        return;
    const QVector<QColor> looks = concentrationLooks();
    const auto &first = m_results->cellTriRange();
    const auto &triangles = m_results->m_sceneTris;
    const qreal alpha = opacity() * m_concentration->opacity();
    p->save();
    // Aliased, as the 2D results fill their cells: no seams between a cell's triangles.
    p->setRenderHint(QPainter::Antialiasing, false);
    p->setPen(Qt::NoPen);
    QColor brush;
    for (int c = 0; c < looks.size() && size_t(c) + 1 < first.size(); ++c) {
        if (!looks[c].isValid())
            continue;
        QColor fill = looks[c];
        fill.setAlphaF(fill.alphaF() * alpha);
        if (fill != brush) {
            brush = fill;
            p->setBrush(brush);
        }
        for (int t = first[size_t(c)]; t < first[size_t(c) + 1] && t < triangles.size(); ++t) {
            const QPointF corners[3] = {triangles[t].a, triangles[t].b, triangles[t].c};
            p->drawPolygon(corners, 3);
        }
    }
    p->restore();
}

void ParticleTraceLayer::paintRelease(QPainter *p) const
{
    if (!m_release->isVisible() || m_releaseShapes.isEmpty())
        return;
    // Strokes over a light halo read on the depth colors and on imagery alike; areas are
    // tinted with their line color; points are filled markers in a colored outline.
    const qreal alpha = opacity() * m_release->opacity();
    const ReleaseStyle *style = m_releaseStyle;
    const Looks looks = releaseLooks();
    const auto withAlpha = [alpha](QColor c, qreal factor = 1.) {
        c.setAlphaF(c.alphaF() * factor * alpha);
        return c;
    };
    const auto pen = [](const QColor &color, qreal width, Qt::PenStyle dash = Qt::SolidLine) {
        QPen pen(color, width, dash);
        pen.setCosmetic(true); // screen-size strokes at every zoom
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        return pen;
    };
    const double scale = std::abs(p->worldTransform().m11());
    const double pxToScene = scale > 0 ? 1. / scale : 1.;
    QColor halo(Qt::white);
    halo.setAlphaF(.75 * alpha);
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    for (int i = 0; i < m_releaseShapes.size(); ++i) {
        const ReleaseShape &shape = m_releaseShapes[i];
        const QColor color = looks.colors[i];
        if (!color.isValid() || shape.area.isEmpty())
            continue;
        p->fillPath(shape.area, withAlpha(color, style->areaOpacity()));
    }
    for (bool haloPass : {true, false}) {
        if (haloPass && !style->halo())
            continue;
        for (int i = 0; i < m_releaseShapes.size(); ++i) {
            const ReleaseShape &shape = m_releaseShapes[i];
            const QColor color = looks.colors[i];
            if (!color.isValid() || (shape.area.isEmpty() && shape.lines.isEmpty()))
                continue;
            const qreal width = looks.sizes[i];
            const QPen stroke = haloPass ? pen(halo, width + 2.5)
                                         : pen(withAlpha(color), width, style->lineStyle());
            p->strokePath(shape.area, stroke);
            p->strokePath(shape.lines, stroke);
        }
    }
    for (int i = 0; i < m_releaseShapes.size(); ++i) {
        const ReleaseShape &shape = m_releaseShapes[i];
        const QColor color = looks.colors[i];
        if (!color.isValid())
            continue;
        const QPen outline = pen(withAlpha(color), 2.5);
        for (const QPointF &point : shape.points)
            drawMarkerShape(p, style->pointShape(), point, looks.pointSizes[i] * pxToScene,
                            QBrush(withAlpha(style->pointFill())), outline);
    }
    p->restore();
}

void ParticleTraceLayer::paintParticles(QPainter *p) const
{
    if (!m_particles->isVisible() || m_scenePoints.isEmpty())
        return;
    const qreal alpha = opacity() * m_particles->opacity();
    const Looks looks = particleLooks();
    const ParticleStyle *style = m_style;
    const int n = std::min<int>(m_scenePoints.size(), looks.colors.size());
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    if (style->shape() == MarkerShape::Circle && style->outlineWidthPx() <= 0) {
        // Round points, one pen per run of equal color and size: the fast path.
        QPen pen;
        pen.setCosmetic(true); // screen-size markers at every zoom
        pen.setCapStyle(Qt::RoundCap);
        QColor penColor;
        double penSize = -1;
        for (int i = 0; i < n; ++i) {
            if (!looks.colors[i].isValid())
                continue;
            if (looks.colors[i] != penColor || looks.sizes[i] != penSize) {
                penColor = looks.colors[i];
                penSize = looks.sizes[i];
                QColor c = penColor;
                c.setAlphaF(c.alphaF() * alpha);
                pen.setColor(c);
                pen.setWidthF(penSize);
                p->setPen(pen);
            }
            p->drawPoint(m_scenePoints[i]);
        }
    } else {
        const double scale = std::abs(p->worldTransform().m11());
        const double pxToScene = scale > 0 ? 1. / scale : 1.;
        QColor outlineColor = style->outlineColor();
        outlineColor.setAlphaF(outlineColor.alphaF() * alpha);
        QPen outline(outlineColor, style->outlineWidthPx());
        outline.setCosmetic(true);
        if (style->outlineWidthPx() <= 0)
            outline = Qt::NoPen;
        for (int i = 0; i < n; ++i) {
            if (!looks.colors[i].isValid())
                continue;
            QColor c = looks.colors[i];
            c.setAlphaF(c.alphaF() * alpha);
            drawMarkerShape(p, style->shape(), m_scenePoints[i], looks.sizes[i] * pxToScene,
                            QBrush(c), outline);
        }
    }
    p->restore();
}

} // namespace openswmmvis::particles
