/**
 * @file      swmm2dmeshqsgrenderer.h
 * @brief     Qt scene graph rendering of 2D mesh geometry.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 *
 * Qt Quick Scene Graph renderer for SWMM2DMeshLayer.  Replaces the
 * per-triangle QPainter path in MeshGraphicsItem::paint() with batched
 * GPU geometry passes, eliminating O(N) QPainter state changes.
 *
 * Rendering (one node group per mesh style row, see SceneNodes):
 *   Pass 1 — filled triangles per cell row: QSGGeometry::ColoredPoint2D +
 *             QSGVertexColorMaterial.  Per-vertex colors encode the row's
 *             attribute (bed elevation or any cell column) × hillshade,
 *             computed once per geometry/zoom change and reused on pan.
 *   Pass 4 / 3 — the cell row's filled contours and contour lines
 *             (marching triangles over the elevation or attribute corners).
 *   Pass 2 — edges per edge row: two QSGGeometryNode (thin/wide) for the
 *             legacy slope look, or one per-vertex-colored node when the row
 *             colors / sizes by an attribute; thick-segment quads
 *             (DrawTriangles) so line widths are consistent across RHI
 *             backends (Metal/Vulkan/D3D11).
 *   Pass 5 — markers per vertex row, colored / sized by an attribute.
 *
 * QSG-2D-1M (2026-07-05) — re-architected for ~1M-cell meshes:
 *   - Dirty domains (Qsg2DDirtyState) replace the single m_contentDirty:
 *     pan is matrix-only, zoom rebuilds only across LOD-key changes, and a
 *     selection change rebuilds only the §V overlay nodes.
 *   - A deterministic LOD policy (Qsg2DLodPolicy) gates dense passes: at
 *     Far zoom the fill switches to the layer's coarse overview
 *     (m_overviewTris — the same aggregate the CPU painter uses), and the
 *     wireframe / vertex markers / contour labels are suppressed.
 *   - Content is culled to a coverage rect larger than the viewport; pans
 *     inside it stay matrix-only, leaving it triggers one LOD rebuild.
 *   - OPENSWMM_RENDER_PERF=1 logs per-sync dirty reasons and per-pass
 *     built-vertex / uploaded-byte counters (Qsg2DRenderStats).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef SWMM2DMESHQSGRENDERER_H
#define SWMM2DMESHQSGRENDERER_H

#include "contour/marchingtriangles.h"
#include "map/mapextent.h"
#include "render/colorramp.h"
#include "render/qsg2ddirtystate.h"
#include "render/qsg2dlodpolicy.h"

#include <QByteArray>
#include <QHash>
#include <QPointer>
#include <QQuickItem>
#include <QRectF>
#include <QSet>
#include <QString>

#include <limits>
#include <vector>

class QSGTexture;
class QSGGeometryNode;
class QSGTransformNode;
class SWMM2DMeshLayer;

class SWMM2DMeshQSGRenderer : public QQuickItem
{
    Q_OBJECT

public:
    /**
     * @brief Create an unbound ItemHasContents item with initial dirty rendering state.
     * @param[in] parent Optional Qt Quick visual parent; Qt item ownership rules apply.
     * @note Configuration runs on GUI thread; node/resource callbacks run in scene-graph context.
     *   Host must serialize mutable layer geometry/style/selection access with sync callbacks; no
     *   background snapshot or locking here. Construction creates no mesh, GPU nodes or engine
     *   objects.
     */
    explicit SWMM2DMeshQSGRenderer(QQuickItem *parent = nullptr);
    /**
     * @brief Schedule cached label textures for deferred destruction and release item-owned value
     *   caches/connections.
     * @note Does not destroy the borrowed model. Qt owns the returned scene graph. Deferred texture
     *   deletion relies on the texture owning thread processing DeferredDelete events; destruction
     *   does not wait for completion.
     */
    ~SWMM2DMeshQSGRenderer() override;

    /**
     * @param[in] layer Optional borrowed mesh layer guarded by QPointer; null removes binding.
     * @brief Bind repaint/style notifications and invalidate geometry/selection/coverage state.
     * @note Equal pointer no-op. Disconnects old layer and all its current sublayers from this
     *   item. New edge/BC invalidations explicitly mark Style, while catch-all repaint is
     *   classified at sync using geometry and selection snapshots. Clears label texture cache,
     *   resets geometry epoch/selection snapshots/coverage/LOD key, marks Layer dirty and schedules
     *   update. Pointer change does not bump contentRevision.
     * @note No engine mutation or ownership transfer, no explicit destroyed-to-update hook. Host
     *   must redraw after layer destruction and supply coherent native-to-scene caches and item
     *   opacity/visibility.
     */
    void setLayer(SWMM2DMeshLayer *layer);
    /**
     * @param[in] extent Canvas-map bounds before scene Y inversion; copied without validation.
     * @brief Record changed view bounds, classify fuzzy width/height change as zoom, and schedule
     *   update.
     * @note Equality no-op. Geometry is not built here; sync uses LOD key and cached coverage to
     *   choose a rebuild or transform-only update. Does not bump contentRevision, reproject source
     *   geometry or change item dimensions.
     */
    void setMapExtent(const MapExtent &extent);

    /*! Monotonic counter bumped every time an external change marks this
     *  renderer's content dirty. MapCanvas compares it against the value
     *  recorded when it last grabbed the QSG framebuffer, so a change that
     *  arrives after the canvas cleared its own dirty flag still forces a
     *  regrab instead of compositing a stale frame. Extent and layer-pointer
     *  changes are keyed separately by the canvas and do not bump this.
     * @return External-change counter, incremented by noteContentChanged; layer identity/extent
     *   changes excluded and wrap is unchecked. It does not indicate GPU completion or cache
     *   validity on its own.
     */
    [[nodiscard]] quint64 contentRevision() const noexcept { return m_contentRev; }

protected:
    /**
     * @param[in] oldNode Optional previous transform root owned by Qt and created by this renderer.
     *   Deleted if invalid state, or replaced if it differs from stored root.
     * @brief Synchronize anchored mesh passes from coherent layer caches, current styles,
     *   highlights, extent and item size.
     * @return Root transferred back to Qt ownership, or null after deleting previous tree for
     *   missing layer, invalid extent or nonpositive item width/height. Unnamed UpdatePaintNodeData
     *   is ignored. Layer visibility/overall opacity are host responsibilities, not tested/applied
     *   here.
     * @note Render-resource context only; no concurrent model mutation. New/different root
     *   recreates named pass handles and marks Layer dirty. Every callback updates map-to-item
     *   transform with anchor-relative float geometry. Same-LOD views inside cached coverage reuse
     *   geometry; builds use viewport plus half-viewport margin and geometry-bbox anchor.
     * @note Geometry/Style/LOD rebuild fill, bands, edges, contours and markers;
     *   Geometry/Selection/LOD rebuild highlighted cells, edge slots and vertices. Selection alone
     *   does not retessellate static passes. Far fill uses overview plus native cells at least16
     *   square pixels; BC ring and enabled elevation contours survive dense-wireframe suppression.
     *   Markers/labels obey LOD, selection remains exact at every LOD.
     * @note Fill RGB caches include geometry/style/attribute revisions, classification range,
     *   attribute key, hillshade inputs, ramp and categorical palette identity; alpha is applied
     *   during upload. Isolines/bands cache marching-triangle output by geometry/range/level
     *   count/scheme revision. Geometry buffers split at 65532 vertices; selection invalid indices
     *   are skipped. No engine writes or completion/failure status is returned for individual
     *   passes.
     * @note Offscreen-bbox path empties ordinary fill/line/label/node/selection passes and
     *   invalidates built coverage/LOD without consuming pending dirtiness. Label texture caches
     *   are per row and keyed by the formatted text; a color / opacity / font change empties
     *   the row's cache, a DPR change does not.
     */
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;

private:
    /*! Mark content dirty from an external signal: bump the revision the
     *  canvas polls, then schedule the QQuickItem update.
     * @note Increments revision and schedules update only; caller must set the corresponding dirty
     *   domain first. No cache clearing, geometry build or model write. Serialized with host
     *   framebuffer revision queries.
     */
    void noteContentChanged()
    {
        ++m_contentRev;
        update();
    }

    QPointer<SWMM2DMeshLayer> m_layer;
    quint64 m_contentRev = 0;
    MapExtent m_extent;

    /*! Scene nodes of one cell row (a MeshFillSublayer). The row's fill and filled contours
     *  draw under the wireframe (\c under, a child of SceneNodes::cellsUnder), its contour
     *  lines and their labels above the boundary ring (\c over, a child of cellsOver) and its
     *  cell value labels last (\c labels, a child of cellLabels). The scene graph owns the
     *  nodes through the container parents; syncRowNodes() in updatePaintNode creates a
     *  group per new row and prunes the group of a removed row. */
    struct CellRowNodes {
        QSGNode *under = nullptr;
        QSGGeometryNode *tri = nullptr;     // Pass 1: fill
        QSGGeometryNode *isoband = nullptr; // Pass 4: filled contours (per-vertex color)
        QSGNode *over = nullptr;
        QSGGeometryNode *contour = nullptr; // Pass 3: contour lines
        QSGNode *contourLabels = nullptr;   // Pass 3b: one texture node per level
        QSGNode *labels = nullptr;          // Pass 3c: cell value labels
    };
    /*! Scene nodes of one edge row (a MeshEdgeSublayer): the unkeyed legacy look draws the
     *  thin and wide (slope emphasis) wireframe as two flat nodes; a row colored or sized by
     *  an attribute draws per-vertex colors into \c colored. */
    struct EdgeRowNodes {
        QSGNode *group = nullptr;
        QSGGeometryNode *thin = nullptr;
        QSGGeometryNode *wide = nullptr;
        QSGGeometryNode *colored = nullptr;
    };

    /*! Named handles to every child of the scene root, populated when the
     *  root is (re)built in updatePaintNode. Replaces the old positional
     *  nextSibling() re-walk, which silently static_cast a plain QSGNode to
     *  QSGGeometryNode (memory corruption, not a loud failure) whenever the
     *  construction order drifted. m_sceneRoot guards staleness: when the
     *  scene graph hands us a different (or null) root, the whole tree and
     *  these pointers are rebuilt together. Pointers are owned by the scene
     *  graph via the root's child list — never delete individually.
     *
     *  Root child order, fixed whatever the row count (tests index it):
     *  cellsUnder(0), edgeRows(1), edgeWall(2), edgeBc[0..5](3–8), cellsOver(9),
     *  vertexRows(10), coupledMark(11), coupledCellFill(12), coupledCellOutline(13),
     *  roofCellFill(14), roofCellOutline(15), gwMark(16), selTri(17), selEdge(18),
     *  selVert(19), cellLabels(20). Inside each
     *  container the rows follow SWMM2DMeshLayer::sublayers() — the first row at the bottom. */
    struct SceneNodes {
        QSGNode *cellsUnder = nullptr;       // every cell row's fill + filled contours
        QSGNode *edgeRows = nullptr;         // every edge row's wireframe
        QSGGeometryNode *edgeWall = nullptr; // boundary Wall edges in the BC Wall color
        QSGGeometryNode *edgeBc[6] = {}; // non-Wall BC types
        QSGNode *cellsOver = nullptr;    // every cell row's contour lines + their labels
        QSGNode *vertexRows = nullptr;   // every vertex row's markers
        QSGGeometryNode *coupledMark = nullptr;
        QSGGeometryNode *coupledCellFill = nullptr;
        QSGGeometryNode *coupledCellOutline = nullptr;
        QSGGeometryNode *roofCellFill = nullptr;
        QSGGeometryNode *roofCellOutline = nullptr;
        QSGGeometryNode *gwMark = nullptr; // R7 groundwater sources / node beds
        QSGGeometryNode *selTri = nullptr;
        QSGGeometryNode *selEdge = nullptr;
        QSGGeometryNode *selVert = nullptr;
        QSGNode *cellLabels = nullptr; // every cell row's value labels; last so they read on top
        QHash<QString, CellRowNodes> cellRows;            ///< by row id
        QHash<QString, EdgeRowNodes> edgeRowNodes;        ///< by row id
        QHash<QString, QSGGeometryNode *> vertexRowNodes; ///< by row id
    };
    SceneNodes m_nodes;
    QSGTransformNode *m_sceneRoot = nullptr;

    // Fixed scene-space anchor (bbox center) — keeps float vertex coords
    // small even in UTM coordinates; stable across pans. Recomputed only
    // when the geometry domain is dirty.
    double m_anchorX = 0.0;
    double m_anchorY = 0.0;

    // ── QSG-2D-1M dirty/LOD state ──────────────────────────────────────
    OpenSWMM::Render::Qsg2DDirtyState m_dirty;

    /*! LOD content key + coverage rect of the last content build. Zoom
     *  within the same key and pans inside the coverage are matrix-only. */
    quint64 m_builtLodKey = ~quint64(0);
    QRectF m_builtCoverage;
    int m_lastBucket = -1;
    int m_lastZoomStep = std::numeric_limits<int>::min();

    /*! Snapshots for classifying the layer's catch-all repaintRequested
     *  into Geometry / Selection / Style domains. */
    quint64 m_lastGeomRev = ~quint64(0);
    quint64 m_lastAttrRev = ~quint64(0);
    quint64 m_lastBcRev = ~quint64(0);
    QSet<int> m_lastSelVerts;
    QSet<QString> m_lastBlownOut; ///< blown-out lid set the markers were built for
    QSet<int> m_lastSelEdges;
    QSet<int> m_lastSelTris;

    // ── Per-row caches ───────────────────────────────────────────────────
    // Everything a cell row's passes compute that is invariant under pan and
    // zoom, keyed by the row id so a row's edit never recomputes its
    // neighbors. Entries outlive a root rebuild (the nodes die with the
    // tree, the caches do not) and go with the row when it is removed.
    struct CellRowCache {
        // ── Pass 1 per-triangle fill-color cache ──────────────────────
        // The ramp branch of Pass 1 computes, for every visible triangle,
        // a ramp sample × hillshade lighting × alpha blend. The RGB part is
        // invariant under pan and zoom (it depends on the geometry, the
        // classification range, the ramp and the hillshade direction), so
        // it is cached per scene triangle, packed as 0x01RRGGBB (bit 24 marks
        // a written entry so a black triangle differs from "not computed").
        // Alpha stays outside the key: the sublayer opacity applies at
        // upload. The key folds in geomRevision, the style and scheme
        // revisions, attrRevision (a per-cell edit), the attribute key, the
        // classification range (the attribute's span, or the elevation span
        // in elevation mode), the hillshade inputs and the legacy ramp.
        // Lazy: off-screen triangles stay 0 until they become visible.
        bool fillValid = false;
        quint64 fillRev = 0;
        QByteArray fillAttrKey;
        double fillZMin = 0.0;
        double fillZMax = 0.0;
        double fillAzimuth = 0.0;
        double fillAltitude = 0.0;
        double fillZExag = 0.0;
        double fillShadowFloor = 0.0;
        double fillStrength = 0.0;
        RasterColorRamp fillRamp;
        std::vector<quint32> fillRgb; ///< packed 0x01RRGGBB; 0 = not yet computed

        // ── Contour-geometry caches (Pass 4 bands, Pass 3 lines) ─────
        // Marching-triangles output depends on the scene triangles, the
        // anchor (which moves with the mesh, not the view), the contoured
        // attribute's corner values and the levels. Key: (geomRevision, and
        // attrRevision for an attribute row), attribute key, value range,
        // level count, scheme revision (and the smooth / flat choice).
        quint64 bandRev = 0;
        QByteArray bandKey;
        double bandMin = 0.0;
        double bandMax = 0.0;
        int bandCount = -1;
        quint64 bandScheme = 0;
        bool bandSmooth = true;
        std::vector<OpenSWMM::Contour::IsoBandPolygon> bands;

        quint64 isoRev = 0;
        QByteArray isoKey;
        double isoMin = 0.0;
        double isoMax = 0.0;
        int isoLevels = -1;
        quint64 isoScheme = 0;
        std::vector<OpenSWMM::Contour::IsoLineSegment> segs;

        // ── Label texture caches (Pass 3b contour labels, 3c cell labels) ──
        // Keyed by the rendered text; the style string (color, opacity, font,
        // halo) they were drawn with empties the cache on a change. QSGTexture
        // ownership is ours: released with deleteLater() because textures must
        // die on the QQuickWindow's render thread.
        QHash<QString, QSGTexture *> contourLabelTextures;
        QString contourLabelStyle;
        QHash<QString, QSGTexture *> cellLabelTextures;
        QString cellLabelStyle;
    };
    QHash<QString, CellRowCache> m_cellRowCaches;

    /**
     * @brief Call deleteLater on every cached nonnull label texture of every row, then discard
     *   the cache entries immediately.
     * @note Does not delete label scene nodes, wait for GPU use/deletion, or guarantee the owning
     *   thread processes deferred events. Host coordinates render-resource lifetime when
     *   rebinding/destroying; no model mutation.
     */
    void clearLabelTextureCache();
    /** @brief Release one row's label textures (deleteLater) and drop its cache entry. */
    void dropRowCache(const QString &rowId);
};

#endif // SWMM2DMESHQSGRENDERER_H
