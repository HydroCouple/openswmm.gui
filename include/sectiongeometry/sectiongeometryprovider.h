/**
 * @file      sectiongeometryprovider.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — MVC model for one POLYGON cross-section boundary.
 *
 * One SectionGeometryProvider holds one section's boundary: an ordered chain of vertices
 * (x, y, bulge), where vertex i joins vertex (i+1) mod n by a straight segment (bulge 0) or a
 * circular arc of sweep 4*atan(bulge) (the [CURVES] XPOLYGON and DXF convention). The canvas,
 * the vertex table, the properties chart and the status strip all bind to the same provider and
 * refresh through its signals.
 *
 * Scale and the open flag belong to the link that uses the boundary ([XSECTIONS] POLYGON row),
 * so the provider carries them only to evaluate the section; a registry provider (one per
 * XPOLYGON curve) persists only its vertices.
 *
 * Every computed number comes from the engine: after each change the provider asks
 * swmm_xsect_validate_boundary() for the verdict and builds the section with
 * swmm_xsect_create_polygon(), the code the solver routes with. A boundary the engine cannot use
 * (crossing chords, zero area, too many pieces) is kept and reported through validation(), so it
 * can be shown; only what can never be a section (a non-finite number, |bulge| > 1, a scale that
 * is not positive, an index out of range) is refused.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONGEOMETRY_SECTIONGEOMETRYPROVIDER_H
#define OPENSWMMVIS_SECTIONGEOMETRY_SECTIONGEOMETRYPROVIDER_H

#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>

namespace openswmmvis::sectiongeometry
{

/*! \brief One boundary vertex: its position and the bulge of the element leaving it. */
struct SectionVertex {
    double x = 0.0;     ///< Abscissa in the curve's length units.
    double y = 0.0;     ///< Ordinate in the curve's length units.
    double bulge = 0.0; ///< tan(sweep/4) of the element to the next vertex, in [-1, 1].
    bool operator==(const SectionVertex &o) const
    {
        return x == o.x && y == o.y && bulge == o.bulge;
    }
};

/*! \brief The engine's verdict on a boundary (swmm_xsect_validate_boundary). */
struct SectionValidation {
    int code = -1;    ///< 0 OK; the engine's boundary code otherwise; -1 before any check.
    QString codeName; ///< The engine's name for the code, e.g. "SELF_INTERSECTING".
    QString message;  ///< One sentence for the user; vertices and segments counted from 1.
    int element = -1; ///< Offending vertex, or first crossing segment (segment i leaves vertex i).
    int partner = -1; ///< Second crossing segment for SELF_INTERSECTING, else -1.
    int piecesUsed = 0; ///< Pieces the compiled section uses (0 when it did not compile).
    int piecesMax = 0;  ///< The compiler's piece budget.
    bool ok() const noexcept { return code == 0; }
};

/*! \brief Section values at one depth, in the provider's length units. */
struct SectionDepthProperties {
    double area = 0.0;
    double width = 0.0;
    double hydraulicRadius = 0.0;
};

/*! \brief Full-depth values (swmm_xsect_full_properties), in the provider's length units. */
struct SectionFullProperties {
    double depth = 0.0;
    double area = 0.0;
    double hydraulicRadius = 0.0;
    double maxWidth = 0.0;
    double sectionFactor = 0.0; ///< A*R^(2/3) when full.
    double maxFlowArea = 0.0;   ///< Area at which the flow is largest.
};

/*! \brief Distance between two vertices.
 * @param[in] a First vertex.
 * @param[in] b Second vertex.
 * @return Straight-line distance in the vertices' units. */
double chordLength(const SectionVertex &a, const SectionVertex &b);

/*! \brief Radius of the arc from \p a to \p b with \p a's bulge.
 * @param[in] a Start vertex; its bulge shapes the element.
 * @param[in] b End vertex.
 * @return Radius in the vertices' units; infinity for a straight segment. */
double arcRadius(const SectionVertex &a, const SectionVertex &b);

/*! \brief Length along the element from \p a to \p b: the arc length, or the chord when straight.
 * @param[in] a Start vertex; its bulge shapes the element.
 * @param[in] b End vertex.
 * @return Length in the vertices' units. */
double segmentLength(const SectionVertex &a, const SectionVertex &b);

/*! \brief Bulge of the minor arc of radius \p radius over a chord of length \p chord.
 * @param[in] chord Chord length (> 0).
 * @param[in] radius Arc radius; at least half the chord (a semicircle, bulge 1).
 * @param[in] sign Turning direction: >= 0 turns left (positive bulge), < 0 turns right.
 * @param[out] bulge Receives the bulge on success; unchanged on failure.
 * @return False when the chord is not positive, a value is not finite, or the radius is shorter
 *         than half the chord. */
bool bulgeForRadius(double chord, double radius, double sign, double *bulge);

/*! \brief The point halfway along the element from \p a to \p b (the chord's midpoint when
 *  straight). A positive bulge puts it to the right of the direction of travel.
 * @param[in] a Start vertex; its bulge shapes the element.
 * @param[in] b End vertex.
 * @return The midpoint in the vertices' units. */
QPointF elementMidpoint(const SectionVertex &a, const SectionVertex &b);

/*! \brief Bulge of the arc from \p a to \p b whose midpoint is offset from the chord as far as
 *  \p p is (the sagitta), so dragging an arc handle anywhere sets the bulge.
 * @param[in] a Start vertex (its own bulge is ignored).
 * @param[in] b End vertex.
 * @param[in] p Point the arc should bow toward, in the vertices' units.
 * @return Bulge clamped to [-1, 1]; 0 when the chord has no length. */
double bulgeThroughPoint(const SectionVertex &a, const SectionVertex &b, const QPointF &p);

/*! \brief Split the element from \p a to \p b at the point on it nearest \p p, keeping its shape.
 * @param[in] a Start vertex; its bulge shapes the element.
 * @param[in] b End vertex.
 * @param[in] p Point near the element.
 * @param[out] at Receives the split point on the element.
 * @param[out] bulgeFirst Receives the bulge from \p a to the split point.
 * @param[out] bulgeSecond Receives the bulge from the split point to \p b.
 * @return False when the nearest point is an end of the element or the element has no length. */
bool splitElement(const SectionVertex &a, const SectionVertex &b, const QPointF &p, QPointF *at,
                  double *bulgeFirst, double *bulgeSecond);

/*! \brief Distance from \p p to the element from \p a to \p b (to the arc itself, not its chord).
 * @return Distance in the vertices' units. */
double distanceToElement(const SectionVertex &a, const SectionVertex &b, const QPointF &p);

/*! \brief Points along the element from \p a to \p b, for drawing: \p a first, \p b left out,
 *  at most \p maxStepRadians of arc apart (a straight element gives \p a alone).
 * @return Points in the vertices' units. */
QVector<QPointF> sampleElement(const SectionVertex &a, const SectionVertex &b,
                               double maxStepRadians = 0.0654498469497873); // pi / 48

/*! \brief Exact bounds of the closed boundary, the extreme points of every arc included.
 * @param[in] vertices The boundary (the last vertex joins the first).
 * @return Bounding rectangle in the vertices' units (y up); null for no vertices. */
QRectF boundaryBounds(const QVector<SectionVertex> &vertices);

/*! \brief A section the editor's chart, depth scrubber and status strip can show: its
 *  engine-computed values and verdict, announced through sectionChanged(). A POLYGON boundary
 *  (SectionGeometryProvider) is one; a parametric shape is another. */
class SectionSource : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    /** @brief The engine's verdict on the current section. */
    virtual const SectionValidation &validation() const = 0;
    /** @brief Full-depth values; false without a section. */
    virtual bool fullProperties(SectionFullProperties *out) const = 0;
    /** @brief Area, top width and hydraulic radius at \p depth; false without a section. */
    virtual bool propertiesAtDepth(double depth, SectionDepthProperties *out) const = 0;

signals:
    /** @brief The engine recomputed validation() and the section after a change. */
    void sectionChanged();
};

class SectionGeometryProvider : public SectionSource
{
    Q_OBJECT

public:
    /**
     * @brief Create an empty boundary (it reports TOO_FEW_POINTS until it has three vertices).
     * @param[in] name Identifier copied verbatim; the registry keeps names unique.
     * @param[in] parent Optional QObject owner.
     */
    explicit SectionGeometryProvider(QString name, QObject *parent = nullptr);
    /** @brief Release the engine section this provider built. */
    ~SectionGeometryProvider() override;

    // ── Identity ────────────────────────────────────────────────────────────

    QString name() const noexcept { return m_name; }
    /** @brief Store a new name; rename through the registry so the engine follows. */
    void setName(QString newName);

    // ── Boundary ────────────────────────────────────────────────────────────

    int vertexCount() const noexcept { return int(m_vertices.size()); }
    /** @brief Vertex \p i (in range). */
    const SectionVertex &vertexAt(int i) const { return m_vertices.at(i); }
    const QVector<SectionVertex> &vertices() const noexcept { return m_vertices; }

    // ── Evaluation settings (the link's scale and open flag; project units) ──

    double scale() const noexcept { return m_scale; }
    bool isOpen() const noexcept { return m_open; }
    /** @return 0 for US units (ft), 1 for SI (m), as SWMM_UnitSystem. */
    int unitSystem() const noexcept { return m_unitSystem; }

    // ── Mutators: false (or -1) + mutationRejected() when refused ───────────

    /** @brief Replace every vertex. Refused when a value is not finite or |bulge| > 1. */
    bool setAllVertices(QVector<SectionVertex> vertices, QString *reasonOut = nullptr);
    /** @brief Move vertex \p i, keeping its bulge. The same position is a silent success. */
    bool setVertexAt(int i, double x, double y, QString *reasonOut = nullptr);
    /** @brief Set the bulge of the element leaving vertex \p i, in [-1, 1]. */
    bool setBulgeAt(int i, double bulge, QString *reasonOut = nullptr);
    /** @brief Make the element leaving vertex \p i an arc of \p radius, keeping its turning
     *  direction (a straight segment turns left). Refused below half the chord. */
    bool setArcRadiusAt(int i, double radius, QString *reasonOut = nullptr);
    /** @brief Insert \p v before vertex \p at (\p at == vertexCount() appends).
     *  @return The new vertex's index, or -1 when refused. */
    int insertVertex(int at, const SectionVertex &v, QString *reasonOut = nullptr);
    /** @brief Remove the vertices at \p indices; duplicates and indices out of range are ignored.
     *  Emits verticesRemoved once per vertex, highest index first, then one recompute. */
    void removeVerticesAt(QVector<int> indices);
    /** @brief Set the scale (finite, > 0) and the open flag the section is evaluated with. */
    bool setSectionFlags(double scale, bool open, QString *reasonOut = nullptr);
    /** @brief Set the unit system (0 US, 1 SI) the section is built in.
     *  @return False, and no change, for any other value. */
    bool setUnitSystem(int unitSystem);

    /*! Everything an editor changes but the name: its draft, and the before / after of one Apply. */
    struct Params {
        QVector<SectionVertex> vertices;
        double scale = 1.0;
        bool open = false;
        bool operator==(const Params &o) const;
        /*! Equal within \p relTol relative (absolute near zero) for every number. */
        bool sameAs(const Params &other, double relTol) const;
    };
    Params params() const;
    /** @brief Replace everything but the name at once; signals follow once the whole state is in
     *  place (vertices as removed + inserted). Refused like setAllVertices / setSectionFlags. */
    bool setParams(const Params &params, QString *reasonOut = nullptr);

    // ── Engine-computed state ───────────────────────────────────────────────

    /** @brief The engine's verdict on the current boundary. */
    const SectionValidation &validation() const noexcept override { return m_validation; }
    /** @brief True when the boundary compiled to a section the solver could use. */
    bool hasSection() const noexcept { return m_section != nullptr; }
    /** @brief Full-depth values; false without a section. */
    bool fullProperties(SectionFullProperties *out) const override;
    /** @brief Area, top width and hydraulic radius at \p depth; false without a section. */
    bool propertiesAtDepth(double depth, SectionDepthProperties *out) const override;

signals:
    void nameChanged(QString prev, QString now);
    /** @brief Vertices [first, first + count) changed position or bulge. */
    void verticesChanged(int first, int count);
    void verticesInserted(int at, int count);
    void verticesRemoved(int at, int count);
    /** @brief The scale or the open flag changed. */
    void flagsChanged();
    /** @brief A mutation was refused and nothing changed. */
    void mutationRejected(QString reason);

private:
    bool refuse_(const QString &reason, QString *reasonOut);
    /*! Re-ask the engine for the verdict and rebuild the section; emits sectionChanged(). */
    void recompute_();

    QString m_name;
    QVector<SectionVertex> m_vertices;
    double m_scale = 1.0;
    bool m_open = false;
    int m_unitSystem = 0;
    SectionValidation m_validation;
    void *m_section = nullptr; ///< SWMM_XSect owned by this provider, or null.
};

} // namespace openswmmvis::sectiongeometry

#endif // OPENSWMMVIS_SECTIONGEOMETRY_SECTIONGEOMETRYPROVIDER_H
