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
#include "render/markershape.h"
#include "render/sizechannel.h"
#include "render/sublayers/attributecoloredstyle.h"
#include "render/sublayerstyle.h"
#include <QColor>
#include <QHash>
#include <QPainterPath>
#include <QPointer>
#include <QRectF>
#include <QVector>

#include <optional>
#include <vector>

class OGRCoordinateTransformation;
class QGraphicsItem;
class QPainter;
class SWMM2DResultsLayer;

namespace openswmmvis::particles
{

/** @return What the particles row colors and sizes by: age (h), mass, speed (m/s), depth (m),
 *  then release source and state (categorical). Keys: age, mass, speed, depth, source, state. */
[[nodiscard]] const QVector<OpenSWMM::Render::MeshAttribute> &particleAttributes();
/** @return What the release geometry row colors and sizes by: release source and kind
 *  (categorical), then the mass and the particles each source released (numeric). Keys: source,
 *  kind, massReleased, particlesReleased. */
[[nodiscard]] const QVector<OpenSWMM::Render::MeshAttribute> &releaseAttributes();
/** @return What the concentration row colors by: the mass per m3 of water in each cell at the
 *  loaded frame. Key: concentration. */
[[nodiscard]] const QVector<OpenSWMM::Render::MeshAttribute> &concentrationAttributes();

/** @brief Marker style of a particle trace layer: one color, or a color by a particle attribute
 *  (a graduated scheme for numbers, a palette for categories); marker shape and outline; one
 *  size, or a size by a numeric attribute. */
class ParticleStyle final : public OpenSWMM::Render::AttributeColoredStyle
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
    explicit ParticleStyle(QObject *parent = nullptr);
    [[nodiscard]] const OpenSWMM::Render::MeshAttribute *attribute() const override;
    /** @return The color when no attribute colors the particles. */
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
    [[nodiscard]] OpenSWMM::Render::MarkerShape shape() const { return m_shape; }
    void setShape(OpenSWMM::Render::MarkerShape v);
    [[nodiscard]] QColor outlineColor() const { return m_outlineColor; }
    void setOutlineColor(const QColor &c);
    /** @return Outline width in logical pixels, [0, 10]; 0 draws no outline. */
    [[nodiscard]] double outlineWidthPx() const { return m_outlineWidthPx; }
    void setOutlineWidthPx(double v);
    /** @return Marker diameter by a numeric attribute; off: every marker is sizePx(). */
    [[nodiscard]] const OpenSWMM::Render::SizeChannel &sizeChannel() const { return m_sizeChannel; }
    void setSizeChannel(const OpenSWMM::Render::SizeChannel &c);
    [[nodiscard]] QJsonObject toJson() const override;
    void fromJson(const QJsonObject &j) override;

protected:
    [[nodiscard]] QByteArray acceptedAttributeKey(const QByteArray &key) const override;

private:
    QColor m_color = QColor(0xd6, 0x3a, 0x1f, 230);
    double m_sizePx = 4;
    bool m_showStranded = true;
    Surface3D m_surface3D = Surface3D::WaterSurface;
    double m_heightOffset3D = 0;
    OpenSWMM::Render::MarkerShape m_shape = OpenSWMM::Render::MarkerShape::Circle;
    QColor m_outlineColor = QColor(0x1b, 0x1f, 0x2a);
    double m_outlineWidthPx = 0;
    OpenSWMM::Render::SizeChannel m_sizeChannel;
};

/** @brief Style of a particle trace's release geometry: points as rings, lines and area outlines
 *  over a light halo, areas tinted with the line color. One color, or a color per source by a
 *  source attribute; point size and line width, each also by a numeric source attribute. */
class ReleaseStyle final : public OpenSWMM::Render::AttributeColoredStyle
{
    Q_OBJECT
public:
    explicit ReleaseStyle(QObject *parent = nullptr);
    [[nodiscard]] const OpenSWMM::Render::MeshAttribute *attribute() const override;
    /** @return Lines, area outlines and ring outlines when no attribute colors them. */
    [[nodiscard]] QColor color() const { return m_color; }
    void setColor(const QColor &c);
    /** @return Line and area outline width in logical pixels, [0.5, 20]. */
    [[nodiscard]] double lineWidthPx() const { return m_lineWidthPx; }
    void setLineWidthPx(double v);
    [[nodiscard]] Qt::PenStyle lineStyle() const { return m_lineStyle; }
    void setLineStyle(Qt::PenStyle v);
    /** @return Whether a light halo is drawn under the lines and outlines. */
    [[nodiscard]] bool halo() const { return m_halo; }
    void setHalo(bool v);
    /** @return Area tint as a fraction of the line color's opacity, [0, 1]. */
    [[nodiscard]] double areaOpacity() const { return m_areaOpacity; }
    void setAreaOpacity(double v);
    /** @return Release point marker diameter in logical pixels, [2, 60]. */
    [[nodiscard]] double pointSizePx() const { return m_pointSizePx; }
    void setPointSizePx(double v);
    [[nodiscard]] OpenSWMM::Render::MarkerShape pointShape() const { return m_pointShape; }
    void setPointShape(OpenSWMM::Render::MarkerShape v);
    /** @return The release points' fill, inside their colored outline. */
    [[nodiscard]] QColor pointFill() const { return m_pointFill; }
    void setPointFill(const QColor &c);
    /** @return Point diameter by a numeric source attribute. */
    [[nodiscard]] const OpenSWMM::Render::SizeChannel &sizeChannel() const { return m_sizeChannel; }
    void setSizeChannel(const OpenSWMM::Render::SizeChannel &c);
    /** @return Line and outline width by a numeric source attribute. */
    [[nodiscard]] const OpenSWMM::Render::SizeChannel &widthChannel() const
    {
        return m_widthChannel;
    }
    void setWidthChannel(const OpenSWMM::Render::SizeChannel &c);
    [[nodiscard]] QJsonObject toJson() const override;
    void fromJson(const QJsonObject &j) override;

protected:
    [[nodiscard]] QByteArray acceptedAttributeKey(const QByteArray &key) const override;

private:
    QColor m_color = QColor(0x1b, 0x1f, 0x2a, 230);
    double m_lineWidthPx = 2;
    Qt::PenStyle m_lineStyle = Qt::SolidLine;
    bool m_halo = true;
    double m_areaOpacity = .2;
    double m_pointSizePx = 11;
    OpenSWMM::Render::MarkerShape m_pointShape = OpenSWMM::Render::MarkerShape::Circle;
    QColor m_pointFill = QColor(255, 255, 255, 191); // white at 75 %, the old rings
    OpenSWMM::Render::SizeChannel m_sizeChannel, m_widthChannel;
};

/** @brief Style of a particle trace's concentration: each cell filled in the class of its mass per
 *  m3 of water, a graduated scheme as the 2D results' cells have. Cells without mass draw nothing
 *  unless shown (then in the class of zero). */
class ConcentrationStyle final : public OpenSWMM::Render::AttributeColoredStyle
{
    Q_OBJECT
public:
    explicit ConcentrationStyle(QObject *parent = nullptr);
    [[nodiscard]] const OpenSWMM::Render::MeshAttribute *attribute() const override;
    /** @return Whether cells without mass draw nothing; on by default. */
    [[nodiscard]] bool hideZero() const { return m_hideZero; }
    void setHideZero(bool v);
    [[nodiscard]] QJsonObject toJson() const override;
    void fromJson(const QJsonObject &j) override;

protected:
    /** Always the concentration: the row has no other attribute. */
    [[nodiscard]] QByteArray acceptedAttributeKey(const QByteArray &key) const override;

private:
    bool m_hideZero = true;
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
    /** @return The color attribute's range, samples and present categories in the loaded frame
     *  (the category editor reads them). */
    [[nodiscard]] const OpenSWMM::Render::AttributeLegendInputs &legendInputs() const;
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
 *  particles were released from, as recorded in the sidecar, styled by a ReleaseStyle. */
class ReleaseSublayer final : public OpenSWMM::Render::ISublayer
{
    Q_OBJECT
public:
    explicit ReleaseSublayer(ParticleTraceLayer *owner);
    Kind kind() const override { return LineKind; }
    QString id() const override { return QStringLiteral("release"); }
    QString displayName() const override;
    bool isVisible() const override { return m_visible; }
    void setVisible(bool v) override;
    qreal opacity() const override { return m_opacity; }
    void setOpacity(qreal v) override;
    bool isDynamic() const override { return false; }
    OpenSWMM::Render::SublayerStyle *style() override;
    QList<OpenSWMM::Render::LegendSymbolItem> legendSymbolItems() const override;
    /** @return The color attribute's range, samples and categories over the sources. */
    [[nodiscard]] const OpenSWMM::Render::AttributeLegendInputs &legendInputs() const;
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

/** @brief The tree row of the concentration: the cells of the followed 2D results filled by the
 *  mass per m3 of water the trace holds in them at the loaded frame, styled by a
 *  ConcentrationStyle. */
class ConcentrationSublayer final : public OpenSWMM::Render::ISublayer
{
    Q_OBJECT
public:
    explicit ConcentrationSublayer(ParticleTraceLayer *owner);
    Kind kind() const override { return FillKind; }
    QString id() const override { return QStringLiteral("concentration"); }
    QString displayName() const override;
    bool isVisible() const override { return m_visible; }
    void setVisible(bool v) override;
    qreal opacity() const override { return m_opacity; }
    void setOpacity(qreal v) override;
    bool isDynamic() const override { return true; }
    OpenSWMM::Render::SublayerStyle *style() override;
    QList<OpenSWMM::Render::LegendSymbolItem> legendSymbolItems() const override;
    /** @return The concentration's whole-run range and spread samples. */
    [[nodiscard]] const OpenSWMM::Render::AttributeLegendInputs &legendInputs() const;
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
    [[nodiscard]] ReleaseStyle *releaseStyle() const { return m_releaseStyle; }
    [[nodiscard]] ConcentrationStyle *concentrationStyle() const { return m_concentrationStyle; }
    [[nodiscard]] ParticleSublayer *particleSublayer() const { return m_particles; }
    [[nodiscard]] ConcentrationSublayer *concentrationSublayer() const { return m_concentration; }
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
    /** A project saved before the concentration row puts that row under the others. */
    void onSublayersJsonLoaded(const QJsonObject &j) override;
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
    /** @brief One release source as drawn: its scene geometry and the source it stands for. */
    struct ReleaseShape {
        int sourceId = 0;
        ReleaseSource::Kind kind = ReleaseSource::Kind::Point;
        QVector<QPointF> points; ///< a point source's point
        QPainterPath lines;      ///< a segment source's line
        QPainterPath area;       ///< a triangle, polygon or cell source's outline (closed)
    };
    /** @return The release sources in header order, as releasePoints/Lines/Areas merge them. */
    [[nodiscard]] const QVector<ReleaseShape> &releaseShapes() const { return m_releaseShapes; }
    /** @brief What a row's style makes of each feature: its color (invalid: not drawn, a hidden
     *  category or a stranded particle when those are hidden) and its size in logical pixels
     *  (a marker's diameter; for a release line or area, its line width). */
    struct Looks {
        QVector<QColor> colors;
        QVector<double> sizes;
        QVector<double> pointSizes; ///< release shapes: the point marker diameter
    };
    /** @return One entry per particle of the loaded frame, before the layer and row opacity. */
    [[nodiscard]] Looks particleLooks() const;
    /** @return One entry per release shape, before the layer and row opacity. */
    [[nodiscard]] Looks releaseLooks() const;
    /** @return Attribute @p key of particle @p i of the loaded frame; NaN when unknown. */
    [[nodiscard]] double particleValue(const QByteArray &key, int i) const;
    /** @return Attribute @p key of release shape @p i; NaN when unknown (a trace computed before
     *  the released totals were stored has no mass or particles released). */
    [[nodiscard]] double releaseValue(const QByteArray &key, int i) const;
    /** @return Range and samples of particle attribute @p key over the whole run: the stored
     *  ranges, and the values of up to eight frames spread over the run. */
    [[nodiscard]] bool particleRange(const QByteArray &key, double *lo, double *hi) const;
    [[nodiscard]] QVector<double> particleSamples(const QByteArray &key) const;
    [[nodiscard]] bool releaseRange(const QByteArray &key, double *lo, double *hi) const;
    [[nodiscard]] QVector<double> releaseSamples(const QByteArray &key) const;
    [[nodiscard]] const OpenSWMM::Render::AttributeLegendInputs &particleLegendInputs() const
    {
        return m_particleInputs;
    }
    [[nodiscard]] const OpenSWMM::Render::AttributeLegendInputs &releaseLegendInputs() const
    {
        return m_releaseInputs;
    }
    /** @return The loaded frame's mass per m3 of water in each cell of the results mesh (the
     *  file's cell order); empty before the first load or when the file has none. */
    [[nodiscard]] const std::vector<float> &cellConcentration() const { return m_cellValues; }
    /** @return One color per cell of the loaded frame, before the layer and row opacity;
     *  invalid where the cell draws nothing (no mass while the style hides those cells). */
    [[nodiscard]] QVector<QColor> concentrationLooks() const;
    /** @return The concentration's range over the whole run (stored by the run; a trace computed
     *  before that has the range of its samples) and its values with mass in up to eight frames
     *  spread over the run. */
    [[nodiscard]] bool concentrationRange(double *lo, double *hi) const;
    [[nodiscard]] QVector<double> concentrationSamples() const;
    [[nodiscard]] const OpenSWMM::Render::AttributeLegendInputs &concentrationLegendInputs() const
    {
        return m_concentrationInputs;
    }
    /** @brief Paint the concentration, the release geometry and the loaded frame's markers in
     *  sublayer order; @p p is the scene painter. */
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
    void paintConcentration(QPainter *p) const;
    void paintRelease(QPainter *p) const;
    void paintParticles(QPainter *p) const;
    void resetTransform();
    /** Recompute the rows' legend inputs; invalidates a row whose inputs changed. */
    void refreshLegendInputs();

    QString m_path, m_error;
    ParticleTraceReader m_reader;
    ParticleFrameData m_frame;
    int m_frameIndex = -1;
    ParticleStyle *m_style;
    ReleaseStyle *m_releaseStyle;
    ConcentrationStyle *m_concentrationStyle;
    ParticleSublayer *m_particles;
    ReleaseSublayer *m_release;
    ConcentrationSublayer *m_concentration;
    QList<OpenSWMM::Render::ISublayer *> m_order; ///< paint order, bottom first
    int m_releaseRow = 0;                         ///< where a removed release row goes back
    QPointer<::SWMM2DResultsLayer> m_results;     // `::`: the enumerator shadows the class here
    OGRCoordinateTransformation *m_transform = nullptr;
    bool m_transformValid = true;
    QRectF m_sceneBounds;
    QVector<QPointF> m_scenePoints;
    QVector<QPointF> m_releasePoints;            ///< scene
    QPainterPath m_releaseLines, m_releaseAreas; ///< scene
    QVector<ReleaseShape> m_releaseShapes;       ///< scene, header order
    std::vector<float> m_cellValues;             ///< the loaded frame's concentration per cell
    OpenSWMM::Render::AttributeLegendInputs m_particleInputs, m_releaseInputs,
        m_concentrationInputs;
    mutable QHash<QByteArray, QVector<double>> m_particleSamples;  ///< per key, read once
    mutable std::optional<QVector<double>> m_concentrationSamples; ///< read once
    QGraphicsItem *m_item = nullptr;
};

} // namespace openswmmvis::particles
