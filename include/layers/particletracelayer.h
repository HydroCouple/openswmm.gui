// GPL-3.0-or-later

/**
 * @file      particletracelayer.h
 * @brief     Map layer over a particle tracer sidecar file (`<results>.ptrace-<n>.h5`).
 *
 * The layer lives in the 2D Results group, reads one output frame at a time from the
 * sidecar and follows the frame cursor of the 2D results layer the trace was computed
 * from (SWMM2DResultsLayer::currentTimeChanged). Particles are painted as screen-size
 * markers through a QGraphicsItem; the style is one ParticleStyle shared by the Layer
 * Style dialog, the layer tree row and the legend (CLAUDE.md §5.1).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#pragma once
#include "layers/openswmmvislayer.h"
#include "output/particletracefile.h"
#include "render/isublayer.h"
#include "render/isublayerhost.h"
#include "render/sublayerstyle.h"
#include <QColor>
#include <QPainterPath>
#include <QPointer>
#include <QRectF>
#include <QVector>

class OGRCoordinateTransformation;
class QGraphicsItem;
class QPainter;
class SWMM2DResultsLayer;

namespace openswmmvis::particles
{

/** @brief Marker style of a particle trace layer. Phase 7 adds color and size by attribute. */
class ParticleStyle final : public OpenSWMM::Render::SublayerStyle
{
    Q_OBJECT
public:
    /** @brief What a particle stands on in the 3D view: the water at its true level (the bed plus
     *  the depth) where the view draws it, else the 2D mesh as drawn (the ground under a draped
     *  mesh, else the bed); or always the mesh as drawn. */
    enum class Surface3D { WaterSurface, Terrain };
    Q_ENUM(Surface3D)

private:
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY styleChanged)
    Q_PROPERTY(double sizePx READ sizePx WRITE setSizePx NOTIFY styleChanged)
    Q_PROPERTY(bool showStranded READ showStranded WRITE setShowStranded NOTIFY styleChanged)
    Q_PROPERTY(openswmmvis::particles::ParticleStyle::Surface3D surface3D READ surface3D WRITE
                   setSurface3D NOTIFY styleChanged)
    Q_PROPERTY(
        double heightOffset3D READ heightOffset3D WRITE setHeightOffset3D NOTIFY styleChanged)
    Q_CLASSINFO("group:color", "Markers")
    Q_CLASSINFO("group:sizePx", "Markers")
    Q_CLASSINFO("group:showStranded", "Markers")
    Q_CLASSINFO("group:surface3D", "3D")
    Q_CLASSINFO("group:heightOffset3D", "3D")
    Q_CLASSINFO("color", "Color")
    Q_CLASSINFO("sizePx", "Size (px)")
    Q_CLASSINFO("showStranded", "Show stranded")
    Q_CLASSINFO("surface3D", "Stands on")
    Q_CLASSINFO("heightOffset3D", "Height offset (m)")
public:
    explicit ParticleStyle(QObject *parent = nullptr) : SublayerStyle(parent) {}
    [[nodiscard]] QColor color() const { return m_color; }
    void setColor(const QColor &c);
    /** @return Marker diameter in logical pixels, [1, 40]. */
    [[nodiscard]] double sizePx() const { return m_sizePx; }
    void setSizePx(double v);
    /** @return Whether particles held on a dry cell are drawn. */
    [[nodiscard]] bool showStranded() const { return m_showStranded; }
    void setShowStranded(bool v);
    /** @return What the particles stand on in the 3D view. */
    [[nodiscard]] Surface3D surface3D() const { return m_surface3D; }
    void setSurface3D(Surface3D v);
    /** @return Height over that surface in the 3D view, display meters, [-100, 100]. */
    [[nodiscard]] double heightOffset3D() const { return m_heightOffset3D; }
    void setHeightOffset3D(double v);
    [[nodiscard]] QJsonObject toJson() const override;
    void fromJson(const QJsonObject &j) override;

private:
    QColor m_color = QColor(0xd6, 0x3a, 0x1f, 230);
    double m_sizePx = 4;
    bool m_showStranded = true;
    Surface3D m_surface3D = Surface3D::WaterSurface;
    double m_heightOffset3D = 0;
};

class ParticleTraceLayer;

/** @brief The tree row of the particle markers. */
class ParticleSublayer final : public OpenSWMM::Render::ISublayer
{
    Q_OBJECT
public:
    explicit ParticleSublayer(ParticleTraceLayer *owner);
    Kind kind() const override { return MarkerKind; }
    QString id() const override { return QStringLiteral("particles"); }
    QString displayName() const override;
    bool isVisible() const override { return m_visible; }
    void setVisible(bool v) override;
    qreal opacity() const override { return m_opacity; }
    void setOpacity(qreal v) override;
    bool isDynamic() const override { return true; }
    OpenSWMM::Render::SublayerStyle *style() override;
    QList<OpenSWMM::Render::LegendSymbolItem> legendSymbolItems() const override;
    /** @return Null: the layer paints through a QGraphicsItem. */
    QSGNode *buildOrUpdateNode(QSGNode *, const OpenSWMM::Render::SublayerContext &) override
    {
        return nullptr;
    }

private:
    ParticleTraceLayer *m_owner;
    bool m_visible = true;
    qreal m_opacity = 1;
};

/** @brief The tree row of the release geometry: the points, lines, polygons and cells the
 *  particles were released from, as recorded in the sidecar. A fixed style; no style bag. */
class ReleaseSublayer final : public OpenSWMM::Render::ISublayer
{
    Q_OBJECT
public:
    explicit ReleaseSublayer(QObject *owner) : ISublayer(owner) {}
    Kind kind() const override { return LineKind; }
    QString id() const override { return QStringLiteral("release"); }
    QString displayName() const override;
    bool isVisible() const override { return m_visible; }
    void setVisible(bool v) override;
    qreal opacity() const override { return m_opacity; }
    void setOpacity(qreal v) override;
    bool isDynamic() const override { return false; }
    OpenSWMM::Render::SublayerStyle *style() override { return nullptr; }
    QList<OpenSWMM::Render::LegendSymbolItem> legendSymbolItems() const override;
    /** @return Null: the layer paints through a QGraphicsItem. */
    QSGNode *buildOrUpdateNode(QSGNode *, const OpenSWMM::Render::SublayerContext &) override
    {
        return nullptr;
    }

private:
    bool m_visible = true;
    qreal m_opacity = 1;
};

class ParticleTraceLayer final : public OpenSWMMVisLayer, public OpenSWMM::Render::ISublayerHost
{
    Q_OBJECT
public:
    /**
     * @brief Open a sidecar file. isOpen() reports failure; error() says why.
     * @param[in] tracePath The `.ptrace-<n>.h5` written by runParticleTrace().
     * @param[in] workspace Optional QObject owner.
     * @note Reads the header and frame index; frame 0 is loaded when present. No CRS is
     *   bound here: the creator copies the 2D results layer's, as the 2D auto-load does.
     */
    explicit ParticleTraceLayer(const QString &tracePath,
                                OpenSWMMVisWorkspace *workspace = nullptr);
    ~ParticleTraceLayer() override;

    [[nodiscard]] bool isOpen() const { return m_reader.isOpen(); }
    [[nodiscard]] QString error() const { return m_error; }
    [[nodiscard]] QString tracePath() const { return m_path; }
    [[nodiscard]] const TraceFileHeader &header() const { return m_reader.header(); }
    [[nodiscard]] const ParticleTraceReader &reader() const { return m_reader; }
    /** @return True when @p resultsPath names the results file this trace was computed from:
     *   same file name, and either the same directory as the sidecar or the recorded path. */
    [[nodiscard]] bool belongsTo(const QString &resultsPath) const;

    [[nodiscard]] int frameCount() const { return m_reader.frameCount(); }
    [[nodiscard]] int currentFrame() const { return m_frameIndex; }
    /** @return The loaded output frame; empty before the first load. */
    [[nodiscard]] const ParticleFrameData &frame() const { return m_frame; }
    /** @brief Load output frame @p index; emits currentFrameChanged() and repaintRequested(). */
    void setCurrentFrame(int index);
    /** @brief Show the last output frame computed at or before results frame @p resultsFrame. */
    void setResultsFrame(int resultsFrame);

    /** @brief Follow a 2D results layer's frame cursor and coordinate scale; null unfollows. */
    void followResults(::SWMM2DResultsLayer *results);
    [[nodiscard]] ::SWMM2DResultsLayer *followedResults() const { return m_results; }

    [[nodiscard]] ParticleStyle *particleStyle() const { return m_style; }
    [[nodiscard]] ParticleSublayer *particleSublayer() const { return m_particles; }
    /** @return The release geometry's row, or null once that row is removed from the trace. */
    [[nodiscard]] ReleaseSublayer *releaseSublayer() const
    {
        return m_order.contains(m_release) ? m_release : nullptr;
    }
    /** @brief Take the release geometry's row out of the trace, or put it back where it was;
     *  emits childrenChanged() and repaintRequested(). The project saves the row gone. */
    void setReleaseRemoved(bool removed);
    /** @return Sublayer visibility, opacity and style, for the project file. */
    [[nodiscard]] QJsonObject savedStyle() const;
    void restoreStyle(const QJsonObject &j);

    // ISublayerHost
    QList<OpenSWMM::Render::ISublayer *> sublayers() const override;
    bool moveSublayer(int from, int to) override;
    void prepareSublayersJsonLoad(const QJsonObject &j) override;
    void saveSublayersJsonState(QJsonObject &j) const override;

    // OpenSWMMVisLayer
    QString sourceDescription() const override { return m_path; }
    QVector<QPair<QString, QString>> extendedMetadata() const override;
    std::vector<std::unique_ptr<openswmmvis::ui::ILayerStyleSubject>> styleSubjects() override;
    void populateScene(QGraphicsScene *scene, const MapExtent &canvasExtent,
                       const SpatialReferenceSystem *canvasSRS) override;
    void depopulateScene(QGraphicsScene *scene) override;

    /** @return Scene-space bounds of the mesh (Y flipped), valid after populateScene(). */
    [[nodiscard]] QRectF sceneBounds() const { return m_sceneBounds; }
    /** @return The loaded frame's particle positions in scene coordinates. */
    [[nodiscard]] const QVector<QPointF> &scenePoints() const { return m_scenePoints; }
    /** @return The release geometry in scene coordinates, as the map draws it: its points, its
     *  segments as open subpaths, and its triangles, polygons and merged cells as closed rings. */
    [[nodiscard]] const QVector<QPointF> &releasePoints() const { return m_releasePoints; }
    [[nodiscard]] const QPainterPath &releaseLines() const { return m_releaseLines; }
    [[nodiscard]] const QPainterPath &releaseAreas() const { return m_releaseAreas; }
    /** @brief Paint the release geometry and the loaded frame's markers in sublayer order;
     *  @p p is the scene painter. */
    void paint(QPainter *p) const;

signals:
    void currentFrameChanged(int index);

private:
    /** Model units per stored coordinate unit: the followed layer's, else the header's. */
    [[nodiscard]] double modelUnitsPerStored() const;
    void updateExtent();
    void projectFrame();
    /** Project the sidecar's release sources to the scene; cells need the followed layer. */
    void projectRelease();
    void paintRelease(QPainter *p) const;
    void paintParticles(QPainter *p) const;
    void resetTransform();

    QString m_path, m_error;
    ParticleTraceReader m_reader;
    ParticleFrameData m_frame;
    int m_frameIndex = -1;
    ParticleStyle *m_style;
    ParticleSublayer *m_particles;
    ReleaseSublayer *m_release;
    QList<OpenSWMM::Render::ISublayer *> m_order; ///< paint order, bottom first
    int m_releaseRow = 0;                         ///< where a removed release row goes back
    QPointer<::SWMM2DResultsLayer> m_results;     // `::`: the enumerator shadows the class here
    OGRCoordinateTransformation *m_transform = nullptr;
    bool m_transformValid = true;
    QRectF m_sceneBounds;
    QVector<QPointF> m_scenePoints;
    QVector<QPointF> m_releasePoints;            ///< scene
    QPainterPath m_releaseLines, m_releaseAreas; ///< scene
    QGraphicsItem *m_item = nullptr;
};

} // namespace openswmmvis::particles
