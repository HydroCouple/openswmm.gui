/**
 * @file      test_scene_mesh_bed.cpp
 * @brief     Scalability S4 (2026-12-12): the 2D mesh at its bed drawn by the cell locator. The
 *            locator's tables carry every vertex entry's displayed bed height (leafTables' fourth
 *            section, MeshLocatorLeaf::firstHeight); the bed's depth is drawn from them by one
 *            instanced draw per run of leaves (mesh_bed.vert: nothing per triangle on the GPU) and
 *            the locator paints the cells on that depth (mesh_locate.frag's bed mode: a pixel off
 *            the triangle's own bed plane, a terrain poking through, is left alone); the geometry
 *            the view builds at the bed is bare (MeshSnapshot::ownDepth: no chunks, the skirt
 *            alone), so a 10M-cell mesh costs the GUI thread no triangle. The per-triangle bed
 *            path (MeshGroundGeometry::Prism) stays as the picture oracle.
 * @details   theLocatorCarriesTheBedHeights: every entry's table height is the displayed bed
 *            (HeightField::relief) of its topology vertex (the ids' section) about the leaf's mid
 *            height, within a millimeter, exaggerated or not; the section's size and place.
 *            theBedGeometryIsBare: at the bed under the plane, a terrain or the mesh-bed Ground
 *            (its default placement), the Locator geometry has no chunks and owns its depth, with the
 *            same skirt walls, triangles, cells, edge slopes, cell edges and boundary as the
 *            Prism build's. theBedDrawsThroughTheLocator: offscreen, those three Grounds, three
 *            cameras: the pass draws the bed through the locator (Stats::bed, no cell triangle,
 *            the same skirt) and its picture is the per-triangle path's within S2's rule.
 *            theTerrainPokingThroughStaysTerrain: bumps crossing the bed under a terrain Ground:
 *            where the terrain stands above the bed the locator leaves it (the per-triangle
 *            path's picture is the oracle; without the bed-plane test the bumps would be painted
 *            as cells). theSkirtStillStands: a wall view under the plane: the walls stand in both
 *            paths, and taking the skirt away changes the locator's picture (rim walls off: the
 *            old skirt). fieldsDrawAtTheBed:
 *            a bands and an isolines layer at the bed match the per-triangle path's.
 *            theBedHasNoSeamPinholes (seams): two leaves' triangles meet along their seam, so
 *            no pixel inside the bed shows what lies under it, Plan or tilted.
 *            theSeamsHoldUpClose (seams): from a few meters over 300 m leaves, where a seam
 *            point lies millimeters from a leaf's own frame (UTM, Web Mercator), every cell is
 *            painted.
 *            Rim walls (G-D2b R, 2026-12-16): theRimHoldsUpClose: from a few meters over the
 *            rim, on the plane and on the mesh-bed Ground, no pixel inside the old picture's mesh
 *            shows the bare ground (a rim vertex has one place, the bed's corner and its wall's
 *            top). theWallsLookLikeTheSkirt: the locator's rim walls look like the old skirt
 *            (selected and coupled rim cells, the mesh-bed Ground) but along the rim's lines.
 *            cullingKeepsWhatTheViewSees (S4b): one pass draws the overview then a street, an
 *            orbit or the overview again: every leaf whose box shows on the screen is drawn, at
 *            least 30 % of them culled in the street (in the middle of the mesh), and the picture is a new unculled pass's
 *            to the bit. theDrawsStayConstant: the draws are the same in the street as in the
 *            overview while the triangles submitted fall. bedScale
 *            (GLOBE_MESH_H5, GLOBE_SCALE_OUT, GLOBE_SCALE_SIZE; locatorScale's shape): the mesh
 *            at its bed at scale as the view builds and draws it, under the plane and on the
 *            mesh-bed Ground: the GUI thread's builds, the locator, the frames at three views
 *            and along an orbit, the pass's memory; a JSON report and pictures.
 *            Lever B (2026-12-16; OPENSWMM_BED_VISIBILITY=0 runs every test without it):
 *            theNearLeavesPaintFromTheVisibilityBuffer: the near leaves paint from the pass's
 *            visibility buffer, B-F's leaf rule kept, their records submitted once instead of
 *            twice. visibilityMatchesForward: its pictures are B-F's forward paint's, every
 *            pixel once. theBufferKeepsTheNearestTriangle: likewise where the bed hides
 *            itself. theBufferFollowsAFieldChange: one pass, a field layer added, paints
 *            what a new forward pass paints. theBufferIsOnByDefault: a pass the test leaves
 *            alone paints from the buffer unless OPENSWMM_BED_VISIBILITY is 0.
 *            theShadersFitDirect3D11 (Windows readiness, 2026-12-16): every shader here fits
 *            Direct3D 11's 16 sampler slots a stage. aFailedBufferFallsBack: a buffer whose
 *            setup fails on the device paints forward, to the bit, and keeps none of its memory.
 *            theDrawsPassMetalsValidation (Metal sampler binding, depth format, 2026-12-19):
 *            the bed's, the far grids' and the visibility buffer's draws, rerun under Metal's
 *            API validation in a child, raise no error: no sampler past slot 15, and the decal
 *            target's depth in the frame's format.
 *            theTablesUploadFromTheLocator (long frames, 2026-12-19): the locator's tables, read
 *            back, hold each table, its tails and zeros to the row's end; the pass copied none.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "mesh_locator_harness.h"
#include "scene/globeview.h"

#include <QDirIterator>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QScopeGuard>
#include <QTest>
#include <QTimer>
#include <QtMath>

#include <cmath>
#include <algorithm>
#include <cstring>
#include <memory>
#include <limits>
#include <map>
#include <optional>
#include <set>

using namespace mesh_harness;
using Kind = MeshFieldLayer::Kind;

namespace
{

/*! \brief Opens the scene or ends the test: a skip without a device, a failure otherwise. */
#define OPEN_OR_END(scene)                                                                         \
    do {                                                                                           \
        QString error;                                                                             \
        if (!(scene).open(&error)) {                                                               \
            if (error.isEmpty())                                                                   \
                QSKIP("No QRhi device with texture arrays");                                       \
            QFAIL(qPrintable(error));                                                              \
        }                                                                                          \
    } while (false)

/*! \brief The Grounds the mesh stands at its bed under or on (the _data rows). */
enum Ground { PlaneAtBed = 0, TerrainAtBed = 1, MeshBedGround = 2, QuadsPlaneAtBed = 3 };

void groundRows()
{
    QTest::addColumn<int>("ground");
    QTest::addColumn<bool>("onGround");
    QTest::newRow("at the bed under the plane") << int(PlaneAtBed) << false;
    QTest::newRow("at the bed under a terrain") << int(TerrainAtBed) << false;
    QTest::newRow("at the bed on the mesh-bed Ground") << int(MeshBedGround) << false;
    QTest::newRow("quads in several leaves at the bed under the plane")
        << int(QuadsPlaneAtBed) << false;
}

/*! \brief Sets \p scene up for \p ground before open(): the terrain a plateau a meter under
 *         the bed's lowest point (the fixture's bed runs 10.0 to 10.18 m); the quads row the
 *         harness's 600 m of 5 m quads on a bumpy bed, in leaves of every fill. */
void setGround(Scene &scene, int ground)
{
    switch (Ground(ground)) {
    case PlaneAtBed:
        scene.plane = true;
        scene.placement = MeshPlacement::AtBed;
        break;
    case TerrainAtBed:
        scene.terrain = std::make_unique<PlateauHeights>(9.0f);
        scene.placement = MeshPlacement::AtBed;
        break;
    case MeshBedGround:
        scene.meshBed = true;
        scene.placement = MeshPlacement::AtBed; // the mesh-bed Ground's default placement
        break;
    case QuadsPlaneAtBed:
        // The harness's quads, 120 a side (600 m: leaves cut by their 300 m extent before their
        // 1,024 triangles, so leaves short of their slots lie between full ones) on a bumpy bed
        // (a record read past its leaf's count stands off the bed).
        scene.quads = true;
        scene.quadsAcross = 120;
        scene.quadsBedRelief = 2.0;
        scene.plane = true;
        scene.placement = MeshPlacement::AtBed;
        break;
    }
}

/*!
 * \brief S4c: sets \p scene up before open() for the far level of detail: the harness's quads,
 *        400 a side (2 km of 5 m quads in 320 leaves; the two rings along the rim never draw
 *        far) at their bed under the plane. \p bumpy: half-meter bumps every 33 m east and 50 m
 *        north, shown three times as high, which the far grid (its nodes about 14 m apart)
 *        cannot follow: tolerances of meters, so the tolerance decides; else one gentle 1 m
 *        wave: tolerances of millimeters, so the edge decides.
 */
void setFarQuads(Scene &scene, bool bumpy)
{
    scene.quads = true;
    scene.quadsAcross = 400;
    scene.quadsBedRelief = bumpy ? 0.5 : 1.0;
    scene.quadsBedWaves = bumpy ? 20.0 : 1.0;
    scene.plane = true;
    scene.placement = MeshPlacement::AtBed;
    if (bumpy)
        scene.relief.setRelief(3.0, scene.relief.baseHeight());
}

/*! \brief S4c: a leaf's spans under the camera and whether the rule draws it far. */
struct FarRule {
    double edgePixels = std::numeric_limits<double>::infinity();
    double tolerancePixels = std::numeric_limits<double>::infinity();
    bool far = false;
};

/*!
 * \brief S4c: whether leaf \p l may draw far: it and every leaf whose box meets its (the
 *        locator's list) have a far grid, so no leaf without one (off the mesh, or on its rim
 *        with the true skirt) meets a far leaf, and every near one that does has a backstop.
 */
bool mayDrawFar(const MeshLocatorSnapshot &locator, std::size_t l)
{
    const MeshLocatorLeaf &leaf = locator.leaves[l];
    if (leaf.gridTolerance < 0.0)
        return false;
    for (quint32 k = 0; k < leaf.meetingCount; ++k)
        if (locator.leaves[locator.meetingLeaves[leaf.firstMeeting + k]].gridTolerance < 0.0)
            return false;
    return true;
}

/*!
 * \brief S4c's rule for leaf \p l, from the camera's own primitives (never the pass's code): a
 *        leaf that may draw far (mayDrawFar) does when its longest edge spans at most one device pixel and
 *        its depth tolerance at most half of one, both at the nearest depth of the sphere about
 *        the box the locator draws (its band joined with \p bands'); a sphere reaching the near
 *        plane is never far.
 */
FarRule farRule(const MeshLocatorSnapshot &locator, const MeshLocatorBands *bands, std::size_t l,
                const CameraView &view, double devicePerLogical)
{
    const MeshLocatorLeaf &leaf = locator.leaves[l];
    double lo = leaf.minHeight;
    double hi = leaf.maxHeight;
    if (bands) {
        lo = std::min(lo, double(bands->minMax[2 * l]));
        hi = std::max(hi, double(bands->minMax[2 * l + 1]));
    }
    const std::array<double, 9> &m = leaf.toWorld;
    const Vec3d mx{m[0], m[1], m[2]};
    const Vec3d my{m[3], m[4], m[5]};
    const Vec3d mh{m[6], m[7], m[8]};
    const Vec3d center = leaf.anchor + mh * (0.5 * (lo + hi));
    const double radius =
        mx.length() * leaf.halfX + my.length() * leaf.halfY + mh.length() * 0.5 * (hi - lo);
    FarRule rule;
    double perMeter = 0.0;
    if (view.orthographic) {
        perMeter = view.pixelsPerUnitAt(1.0);
    } else {
        const double depth = (center - view.eye).dot(view.forward) - radius;
        if (depth <= view.nearPlane)
            return rule;
        perMeter = view.pixelsPerUnitAt(depth);
    }
    perMeter *= devicePerLogical;
    rule.edgePixels = leaf.longestEdge * std::max(mx.length(), my.length()) * perMeter;
    if (mayDrawFar(locator, l))
        rule.tolerancePixels = leaf.depthTolerance * mh.length() * perMeter;
    rule.far = rule.edgePixels <= 1.0 && rule.tolerancePixels <= 0.5;
    return rule;
}

float asFloat(quint32 word)
{
    float value = 0.0f;
    std::memcpy(&value, &word, sizeof value);
    return value;
}

/*!
 * \brief Every leaf entry's table height against the displayed bed of its vertex (the ids'
 *        section names it), and the fourth section's size and place.
 */
void checkHeights(const MeshLocatorSnapshot &locator, const MeshTopology &topology,
                  const HeightField &relief)
{
    std::size_t records = 0;
    std::size_t edges = 0;
    std::size_t entries = 0;
    std::size_t walls = 0;
    for (const MeshLocatorLeaf &leaf : locator.leaves) {
        records += leaf.triangleCount;
        edges += leaf.edgeCount;
        entries += leaf.vertexCount;
        walls += leaf.wallCount;
    }
    QVERIFY(entries > 0);
    // S4c: the far grids follow (after the rim walls' two words each), kFarGrid x kFarGrid words
    // a leaf.
    QCOMPARE(locator.leafTables.size(), records + edges + 2 * entries + 2 * walls +
                                            std::size_t(MeshLocatorSnapshot::kFarGrid) *
                                                MeshLocatorSnapshot::kFarGrid *
                                                locator.leaves.size());
    double worst = 0.0;
    for (const MeshLocatorLeaf &leaf : locator.leaves) {
        QVERIFY2(leaf.firstHeight >= records + edges + entries &&
                     leaf.firstHeight + leaf.vertexCount <= locator.leafTables.size(),
                 "a leaf's heights lie outside the tables' fourth section");
        for (quint32 e = 0; e < leaf.vertexCount; ++e) {
            const quint32 id = locator.leafTables[leaf.firstVertexId + e];
            QVERIFY(id < topology.bed.size());
            const double expected = relief.relief(topology.bed[id]) - leaf.midHeight;
            worst =
                std::max(worst, std::abs(double(asFloat(locator.leafTables[leaf.firstHeight + e])) -
                                         expected));
        }
    }
    QVERIFY2(
        worst <= 1e-3,
        qPrintable(
            QStringLiteral("a table height is %1 m off its vertex's displayed bed").arg(worst)));
}

/*! \brief Vectors a tolerance apart. */
bool near(const Vec3d &a, const Vec3d &b, double tolerance)
{
    return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z) <= tolerance;
}

/*!
 * \brief Lever B (2026-12-16): draws \p scene's \p input with the visibility buffer and by B-F's
 *        forward paint (pictures under \p dir) and checks they show the same: every pixel a
 *        color the forward picture shows at it or beside it, and, every cell in one half-clear
 *        green with no edges, no pixel inside the cells off by more than 24/255 from the forward
 *        picture there or its 3 x 3 median (visibilityMatchesForward says why).
 */
void compareVisibleWithForward(Scene &scene, const GlobeRenderer::FrameInput &input,
                               const QString &dir)
{
    const auto pair = [&](QImage *visible, QImage *forward, MeshPass::Stats *on,
                          MeshPass::Stats *off) {
        scene.visibility = true;
        const bool drew = scene.draw(input, 3, visible, on);
        scene.visibility = false;
        const bool drewForward = scene.draw(input, 3, forward, off);
        return drew && drewForward;
    };
    const auto close = [](QRgb a, QRgb b, int levels) {
        return std::abs(qRed(a) - qRed(b)) <= levels && std::abs(qGreen(a) - qGreen(b)) <= levels &&
               std::abs(qBlue(a) - qBlue(b)) <= levels;
    };
    QImage visible;
    QImage forward;
    MeshPass::Stats on;
    MeshPass::Stats off;
    QVERIFY(pair(&visible, &forward, &on, &off));
    visible.save(dir + QStringLiteral("/visible.png"));
    forward.save(dir + QStringLiteral("/forward.png"));
    QVERIFY(on.bed && off.bed);
    QVERIFY2(on.visibility, "the near leaves did not paint from the visibility buffer");
    QVERIFY(!off.visibility);
    QVERIFY2(on.forwardLeaves > 0, "no near leaf: the view tests nothing");
    int foreign = 0;
    QString firstForeign;
    for (int y = 1; y + 1 < visible.height(); ++y)
        for (int x = 1; x + 1 < visible.width(); ++x) {
            const QRgb c = visible.pixel(x, y);
            bool seen = false;
            for (int dy = -1; dy <= 1 && !seen; ++dy)
                for (int dx = -1; dx <= 1 && !seen; ++dx)
                    seen = close(c, forward.pixel(x + dx, y + dy), 4);
            if (!seen && foreign++ == 0)
                firstForeign = QStringLiteral("(%1, %2)").arg(x).arg(y);
        }
    // Half-clear green, no edges.
    auto green = std::make_shared<MeshColorsSnapshot>(*scene.colors);
    std::fill(green->colors.begin(), green->colors.end(), 0x8028e628u);
    green->edgeWidth = 0.0;
    green->edgeColor = QColor();
    scene.colors = green;
    QImage greenVisible;
    QImage greenForward;
    QVERIFY(pair(&greenVisible, &greenForward, nullptr, nullptr));
    greenVisible.save(dir + QStringLiteral("/green-visible.png"));
    greenForward.save(dir + QStringLiteral("/green-forward.png"));
    QImage plane;
    QVERIFY(scene.draw(input, 0, &plane, nullptr));
    const auto median = [](const QImage &image, int x, int y) {
        std::array<int, 9> r{}, g{}, b{};
        int n = 0;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx, ++n) {
                const QRgb c = image.pixel(x + dx, y + dy);
                r[n] = qRed(c);
                g[n] = qGreen(c);
                b[n] = qBlue(c);
            }
        for (auto *channel : {&r, &g, &b})
            std::nth_element(channel->begin(), channel->begin() + 4, channel->end());
        return qRgb(r[4], g[4], b[4]);
    };
    int cells = 0;
    int wrong = 0;
    QString firstWrong;
    for (int y = 1; y + 1 < greenForward.height(); ++y)
        for (int x = 1; x + 1 < greenForward.width(); ++x) {
            bool inside = true;
            for (int dy = -1; dy <= 1 && inside; ++dy)
                for (int dx = -1; dx <= 1 && inside; ++dx)
                    inside =
                        !close(greenForward.pixel(x + dx, y + dy), plane.pixel(x + dx, y + dy), 8);
            if (!inside)
                continue;
            ++cells;
            const QRgb c = greenVisible.pixel(x, y);
            if (!close(c, greenForward.pixel(x, y), 24) &&
                !close(c, median(greenForward, x, y), 24) && wrong++ == 0)
                firstWrong = QStringLiteral("(%1, %2)").arg(x).arg(y);
        }
    qInfo("%s: %d of %d leaves paint from the buffer (%d boxed, %d far); %d foreign px; %d px "
          "inside the cells, %d painted otherwise",
          qPrintable(QFileInfo(dir).fileName()), on.forwardLeaves, on.leaves, on.boxedLeaves,
          on.leavesFar, foreign, cells, wrong);
    QVERIFY2(cells > 10000, "the cells hardly show: the view tests nothing");
    QVERIFY2(wrong == 0, qPrintable(QStringLiteral("%1 pixels inside the cells painted otherwise "
                                                   "(a hole or twice), the first %2")
                                        .arg(wrong)
                                        .arg(firstWrong)));
    QVERIFY2(foreign == 0, qPrintable(QStringLiteral("%1 pixels show a color the forward paint "
                                                     "shows nowhere about them, the first %2")
                                          .arg(foreign)
                                          .arg(firstForeign)));
}

/*!
 * \brief Rim walls (G-D2b R, 2026-12-16): how many of \p locator's triangles use each mesh edge
 *        (a quad's diagonal is none), by its two vertices, the lower first: the rim's edges are
 *        those one triangle uses.
 */
std::map<std::pair<int, int>, int> meshEdgeUses(const MeshTopology &topology,
                                                const MeshLocatorSnapshot &locator)
{
    std::map<std::pair<int, int>, int> uses;
    for (std::size_t j = 0; j < locator.records(); ++j) {
        const std::array<int, 3> &t = topology.triangles[locator.topologyTriangle(j)];
        for (int k = 0; k < 3; ++k) {
            const int a = t[std::size_t((k + 1) % 3)];
            const int b = t[std::size_t((k + 2) % 3)];
            if (topology.edgeIndex.find(a, b) != kNoMeshEdge)
                ++uses[{std::min(a, b), std::max(a, b)}];
        }
    }
    return uses;
}

/*! \brief Rim walls: the largest of the three channels' differences between \p a and \p b. */
int channelsApart(QRgb a, QRgb b)
{
    return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                     std::abs(qBlue(a) - qBlue(b))});
}

} // namespace

class TestSceneMeshBed : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    // Metal sampler binding (2026-12-19): first, before this process holds the quads fixtures
    // open (mesh_locator_harness.h): its child writes them too
    void theDrawsPassMetalsValidation();
    void theLocatorCarriesTheBedHeights();
    void theBedGeometryIsBare_data();
    void theBedGeometryIsBare();
    void theBedDrawsThroughTheLocator_data();
    void theBedDrawsThroughTheLocator();
    void theTerrainPokingThroughStaysTerrain();
    void theSkirtStillStands();
    void fieldsDrawAtTheBed();
    // S4b: the leaves out of the view are culled
    void cullingKeepsWhatTheViewSees_data();
    void cullingKeepsWhatTheViewSees();
    void theDrawsStayConstant();
    void theBedDrawsWithTheFullShader();
    // S4c: the leaves whose cells are under a pixel draw a grid of their bed
    void aFarLeafDrawsItsGrid_data();
    void aFarLeafDrawsItsGrid();
    void farMatchesNear_data();
    void farMatchesNear();
    // Step F (2026-12-17): the first paint of each draw takes a pixel (the decal target's stencil)
    void aPixelIsPaintedOnce_data();
    void aPixelIsPaintedOnce();
    void theThirdFieldStillDraws_data();
    void theThirdFieldStillDraws();
    void aTargetWithoutAStencilStillPaints();
    void aPlanViewShowsEveryCell_data();
    void aPlanViewShowsEveryCell();
    void theBedHasNoSeamPinholes();
    void theSeamsHoldUpClose_data();
    void theSeamsHoldUpClose();
    // Rim walls (G-D2b R, 2026-12-16): the bed's edge and its walls share their corners
    void theRimHoldsUpClose_data();
    void theRimHoldsUpClose();
    void theWallsLookLikeTheSkirt_data();
    void theWallsLookLikeTheSkirt();
    // Bed fix B-F (2026-12-15): the near leaves paint their own triangles at their bed
    void theNearLeavesDrawForward();
    void forwardMatchesTheBoxes_data();
    void forwardMatchesTheBoxes();
    // Lever B (2026-12-16): they paint from a visibility buffer, their triangles drawn once
    void theNearLeavesPaintFromTheVisibilityBuffer();
    void visibilityMatchesForward_data();
    void visibilityMatchesForward();
    void theBufferKeepsTheNearestTriangle();
    void theBufferFollowsAFieldChange();
    void theBufferIsOnByDefault();
    void theShadersFitDirect3D11();
    void aFailedBufferFallsBack();
    void bedScale();
    // Scalability S5b (2026-12-12): the GUI thread at the view's first display, at scale
    void firstDisplayInTheView();
    // Long frames (2026-12-19): the tables go up from the locator's own memory
    void theTablesUploadFromTheLocator();
    // Long frames Step 2 (2026-12-20): the tables go up over frames
    void theTablesUploadOverFrames();
    // C-6 M2 (2026-12-25): a slim copy of the uploaded locator draws from the GPU's tables
    void aSlimLocatorDrawsTheUploadedTables();
    // Long frames Step 3 (2026-12-20): the per-cell textures fill with the tables; the pipelines
    // are made while they fill
    void theCellTexturesFillWithTheTables();
    void thePipelinesAreMadeWhileTheTablesFill();
    void theCellTexturesFillRowByRow();
};

void TestSceneMeshBed::initTestCase()
{
    QDir().mkpath(QStringLiteral(SCENE_TEST_OUTPUT));
}

void TestSceneMeshBed::theLocatorCarriesTheBedHeights()
{
    Scene scene;
    setGround(scene, PlaneAtBed);
    OPEN_OR_END(scene);
    QVERIFY(scene.locator);
    checkHeights(*scene.locator, scene.topology, scene.relief);
    if (QTest::currentTestFailed())
        return;
    // The displayed bed, not the raw one: exaggerated twice about 5 m the heights follow the
    // relief (a raw bed would sit 5 m under the exaggerated mid height).
    scene.relief.setRelief(2.0, 5.0);
    const std::shared_ptr<const MeshLocatorSnapshot> exaggerated =
        buildMeshLocator(scene.topology, *scene.frame, &scene.relief);
    QVERIFY(exaggerated);
    checkHeights(*exaggerated, scene.topology, scene.relief);
    if (QTest::currentTestFailed())
        return;
    const MeshLocatorLeaf &plain = scene.locator->leaves.front();
    const MeshLocatorLeaf &raised = exaggerated->leaves.front();
    QVERIFY2(std::abs(raised.midHeight - (5.0 + 2.0 * (plain.midHeight - 5.0))) < 1e-6,
             "the exaggerated leaf's mid height is not the plain one's exaggerated");
}

void TestSceneMeshBed::theBedGeometryIsBare_data()
{
    groundRows();
}

void TestSceneMeshBed::theBedGeometryIsBare()
{
    QFETCH(int, ground);
    QFETCH(bool, onGround);
    Scene scene;
    setGround(scene, ground);
    OPEN_OR_END(scene);
    const MeshSnapshot &prism = *scene.ground;
    const MeshSnapshot &bare = *scene.bare;
    QCOMPARE(prism.onGround, onGround);
    QCOMPARE(bare.onGround, onGround);
    QVERIFY2(bare.ownDepth, "the Locator geometry at the bed does not own its depth");
    QVERIFY2(!prism.ownDepth, "the per-triangle geometry claims its own depth");
    QVERIFY2(bare.chunks.empty(),
             qPrintable(QStringLiteral("the Locator geometry at the bed carries %1 chunks")
                            .arg(bare.chunks.size())));
    QVERIFY(!prism.chunks.empty());
    QVERIFY(bare.vertexWorld.empty());
    // What the colors, the selection, the catchments and the pick read: the Prism build's.
    QCOMPARE(bare.triangles, prism.triangles);
    QCOMPARE(bare.cellCount, prism.cellCount);
    QCOMPARE(bare.geomRevision, prism.geomRevision);
    QVERIFY(bare.triangles > 0 && bare.cellCount > 0);
    QVERIFY2(bare.edgeSlopes == prism.edgeSlopes, "the edge slopes differ");
    QVERIFY2(bare.cellEdges == prism.cellEdges, "the cells' edges differ");
    QVERIFY2(bare.boundaryLoopsCanvas == prism.boundaryLoopsCanvas, "the boundary differs");
    QVERIFY2(std::abs(bare.meanHeight - prism.meanHeight) < 1e-6,
             qPrintable(QStringLiteral("mean height %1 against the Prism build's %2")
                            .arg(bare.meanHeight)
                            .arg(prism.meanHeight)));
    // The skirt: the same walls from the boundary down to the base (none on the ground).
    QCOMPARE(bare.skirt.size(), prism.skirt.size());
    QCOMPARE(bare.skirt.empty(), onGround);
    for (std::size_t c = 0; c < bare.skirt.size(); ++c) {
        const MeshChunk &a = bare.skirt[c];
        const MeshChunk &b = prism.skirt[c];
        QVERIFY2(near(a.anchor, b.anchor, 1e-6), "a skirt chunk's anchor differs");
        QCOMPARE(a.vertices.size(), b.vertices.size());
        for (std::size_t i = 0; i < a.vertices.size(); ++i) {
            const MeshVertex &u = a.vertices[i];
            const MeshVertex &v = b.vertices[i];
            QVERIFY2(std::hypot(u.position[0] - v.position[0], u.position[1] - v.position[1],
                                u.position[2] - v.position[2]) <= 1e-3f,
                     "a skirt vertex stands elsewhere");
            QCOMPARE(u.packed, v.packed);
            QCOMPARE(u.triangle, v.triangle);
            QVERIFY(u.edges[0] == v.edges[0] && u.edges[1] == v.edges[1] &&
                    u.edges[2] == v.edges[2]);
        }
    }
}

void TestSceneMeshBed::theBedDrawsThroughTheLocator_data()
{
    groundRows();
}

void TestSceneMeshBed::theBedDrawsThroughTheLocator()
{
    QFETCH(int, ground);
    QFETCH(bool, onGround);
    Scene scene;
    setGround(scene, ground);
    OPEN_OR_END(scene);
    int skirt = -1; // the per-triangle path's skirt triangles, checked first in each view
    scene.compareViews(
        QStringLiteral("bed-") + QString::fromLatin1(QTest::currentDataTag())
                                     .replace(QLatin1Char(' '), QLatin1Char('_')),
        [&](const MeshPass::Stats &s, const char *who) {
            if (std::strcmp(who, "the triangles") == 0) {
                skirt = s.skirtTriangles;
                QCOMPARE(s.skirtTriangles > 0, !onGround);
                return;
            }
            QVERIFY2(s.triangles == 0,
                     qPrintable(QStringLiteral("%1 drew %2 cell triangles at the bed")
                                    .arg(QLatin1String(who))
                                    .arg(s.triangles)));
            QVERIFY2(s.leaves > 0, "the locator drew no leaf");
            QVERIFY2(s.trianglesSubmitted > 0, "the bed draw submitted nothing");
            QCOMPARE(s.skirtTriangles, skirt);
        },
        3, true);
}

void TestSceneMeshBed::theTerrainPokingThroughStaysTerrain()
{
    // Bumps of half a meter every 15 m about 10.09 m, the middle of the fixture's bed (10.0 to
    // 10.18 m): the terrain stands above the bed over about half the cells and under it over
    // the rest. The per-triangle path leaves the terrain where it is nearer by depth; the
    // locator must leave it by the bed plane of the triangle under the pixel.
    Scene scene;
    scene.terrain = std::make_unique<BumpHeights>(10.09, 0.5, 15.0, 9.0, 55.0, 0.0, 1.0);
    scene.placement = MeshPlacement::AtBed;
    OPEN_OR_END(scene);
    int above = 0;
    int below = 0;
    for (std::size_t v = 0; v < scene.topology.scene.size(); ++v) {
        double lon = 0.0;
        double lat = 0.0;
        const QPointF &p = scene.topology.scene[v];
        QVERIFY(scene.frame->canvasToGeodetic(p.x(), -p.y(), lon, lat));
        const double terrain = scene.relief.heightAt(lon, lat);
        const double bed = scene.topology.bed[v];
        if (terrain > bed + 0.02)
            ++above;
        else if (terrain < bed - 0.02)
            ++below;
    }
    const int vertices = int(scene.topology.scene.size());
    qInfo("terrain above the bed at %d of %d vertices, below at %d", above, vertices, below);
    QVERIFY2(above > vertices / 6 && below > vertices / 6,
             "the bumps do not cross the bed: the premise of this test");
    scene.compareViews(
        QStringLiteral("bed-terrain_poking_through"),
        [](const MeshPass::Stats &s, const char *who) {
            if (std::strcmp(who, "the locator") == 0)
                QVERIFY2(s.triangles == 0, "the locator path drew cell triangles");
        },
        3, true);
}

void TestSceneMeshBed::theSkirtStillStands()
{
    // The mesh 10 m over the plane: its walls, seen from the south-west at a shallow tilt, stand
    // in both paths' pictures, and the locator path without its skirt shows a different picture.
    Scene scene;
    setGround(scene, PlaneAtBed);
    // Rim walls (G-D2b R, 2026-12-16): the old skirt, as it stands wherever the locator draws no
    // walls (theWallsLookLikeTheSkirt compares the two).
    scene.rimWalls = false;
    OPEN_OR_END(scene);
    // The fixture is dry (every cell unfilled): the walls take the cells' colors, so fill them.
    {
        auto filled = std::make_shared<MeshColorsSnapshot>(*scene.colors);
        std::fill(filled->colors.begin(), filled->colors.end(), 0xff4080b0u);
        filled->revision += 1000;
        scene.colors = filled;
    }
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/bed-skirt");
    QDir().mkpath(dir);
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.corner, 60.0, 70.0, 70.0);
    int skirt = -1;
    scene.compareView(
        dir, "wall",
        [&](const MeshPass::Stats &s, const char *who) {
            if (std::strcmp(who, "the triangles") == 0) {
                skirt = s.skirtTriangles;
                QVERIFY2(skirt > 0, "the per-triangle path has no skirt");
                return;
            }
            QCOMPARE(s.skirtTriangles, skirt);
            QVERIFY2(s.triangles == 0, "the locator path drew cell triangles");
        },
        3, true);
    if (QTest::currentTestFailed())
        return;
    const GlobeRenderer::FrameInput input = scene.frameInput();
    QImage with;
    QImage without;
    MeshPass::Stats walls;
    MeshPass::Stats none;
    QVERIFY(scene.draw(input, 3, &with, &walls));
    auto bare = std::make_shared<MeshSnapshot>(*scene.bare);
    bare->skirt.clear();
    bare->revision += 1000;
    const std::shared_ptr<const MeshSnapshot> kept = scene.bare;
    scene.bare = bare;
    QVERIFY(scene.draw(input, 3, &without, &none));
    scene.bare = kept;
    without.save(dir + QStringLiteral("/wall-no-skirt.png"));
    QVERIFY(walls.skirtTriangles > 0 && none.skirtTriangles == 0 && none.bed);
    const int wall = differing(boxBlurred(with), boxBlurred(without), 8);
    qInfo("the skirt's pixels: %d", wall);
    QVERIFY2(wall > 500, "taking the skirt away changed the picture by almost nothing");
}

void TestSceneMeshBed::fieldsDrawAtTheBed()
{
    // The fills left to the fields (fieldsApart), the fields synthetic: the fixture is dry.
    Scene scene;
    setGround(scene, PlaneAtBed);
    OPEN_OR_END(scene);
    scene.colors = scene.plainColors(true);
    QVERIFY(scene.colors);
    auto fields = std::make_shared<MeshFieldsSnapshot>();
    fields->layers.push_back(syntheticField(scene.topology, Kind::Bands));
    fields->layers.push_back(syntheticField(scene.topology, Kind::Isolines));
    fields->triangles = scene.topology.triangles.size();
    fields->geomRevision = scene.ground->geomRevision;
    fields->revision = 2000u;
    scene.fields = fields;
    scene.compareViews(
        QStringLiteral("bed-fields"),
        [](const MeshPass::Stats &s, const char *who) {
            QVERIFY2(s.fieldLayers == 2, qPrintable(QStringLiteral("%1 drew %2 field layers, not 2")
                                                        .arg(QLatin1String(who))
                                                        .arg(s.fieldLayers)));
        },
        3, true);
}

void TestSceneMeshBed::cullingKeepsWhatTheViewSees_data()
{
    QTest::addColumn<int>("view");
    QTest::addColumn<int>("leastCulledPercent");
    QTest::newRow("street") << 1 << 30;
    QTest::newRow("orbit") << 2 << 0;
    QTest::newRow("overview") << 0 << 0;
}

void TestSceneMeshBed::cullingKeepsWhatTheViewSees()
{
    // S4b: one pass draws the overview, then the row's view (the leaves drawn follow the
    // camera); every leaf whose box shows on the screen (sampled 9 x 9 x 3) is drawn; the
    // picture is the one a new pass draws with culling off, to the bit.
    QFETCH(int, view);
    QFETCH(int, leastCulledPercent);
    Scene scene;
    setGround(scene, QuadsPlaneAtBed);
    OPEN_OR_END(scene);
    const std::size_t leaves = scene.locator->leaves.size();
    QVERIFY2(leaves >= 8, qPrintable(QStringLiteral("%1 leaves").arg(leaves)));
    scene.camera.setMode(Mode::Perspective);
    const auto aim = [&](int which) {
        if (which == 0)
            scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
        else if (which == 1) // in the middle at street level: half the mesh lies behind
            scene.camera.lookAt(scene.center, 60.0, 35.0, 70.0);
        else
            scene.camera.lookAt(scene.center, 0.25 * scene.diagonal, 37.0, 60.0);
    };
    QImage culled;
    MeshPass::Stats on;
    std::vector<quint32> drawn;
    {
        GlobeRenderer renderer;
        renderer.setHeightProvider(scene.provider());
        auto owned = std::make_unique<MeshPass>();
        MeshPass *mesh = owned.get();
        renderer.addPass(std::move(owned));
        scene.configure(*mesh, 3);
        aim(0);
        QVERIFY(scene.settle(renderer, scene.frameInput(), nullptr));
        aim(view);
        QVERIFY(scene.settle(renderer, scene.frameInput(), &culled));
        on = mesh->stats();
        drawn = mesh->drawnLeavesForTests();
        renderer.release();
    }
    scene.culling = false;
    QImage whole;
    MeshPass::Stats off;
    QVERIFY(scene.draw(scene.frameInput(), 3, &whole, &off));
    scene.culling = true;
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/culling-") +
                        QString::fromLatin1(QTest::currentDataTag());
    QDir().mkpath(dir);
    culled.save(dir + QStringLiteral("/culled.png"));
    whole.save(dir + QStringLiteral("/whole.png"));
    differenceImage(culled, whole, 0).save(dir + QStringLiteral("/difference.png"));
    QVERIFY(on.bed && on.locator && off.bed && off.locator);
    qInfo("%s: %d of %zu leaves drawn, %d culled; %lld triangles submitted (%lld unculled)",
          QTest::currentDataTag(), on.leaves, leaves, on.leavesCulled,
          (long long)on.trianglesSubmitted, (long long)off.trianglesSubmitted);
    QCOMPARE(off.leavesCulled, 0);
    QCOMPARE(std::size_t(off.leaves), leaves);
    QCOMPARE(std::size_t(on.leaves) + std::size_t(on.leavesCulled), leaves);
    QCOMPARE(std::size_t(on.leaves), drawn.size());
    QVERIFY2(std::adjacent_find(drawn.begin(), drawn.end(),
                                [](quint32 a, quint32 b) { return a >= b; }) == drawn.end(),
             "the leaves drawn are not in increasing order");
    QVERIFY2(on.leavesCulled * 100 >= leastCulledPercent * int(leaves),
             qPrintable(QStringLiteral("%1 of %2 leaves culled, under %3 %")
                            .arg(on.leavesCulled)
                            .arg(leaves)
                            .arg(leastCulledPercent)));
    const CameraView camera = scene.frameInput().view;
    for (std::size_t l = 0; l < leaves; ++l) {
        if (std::binary_search(drawn.begin(), drawn.end(), quint32(l)))
            continue;
        const MeshLocatorLeaf &leaf = scene.locator->leaves[l];
        const double lo = std::min(leaf.minHeight, double(scene.bands->minMax[2 * l]));
        const double hi = std::max(leaf.maxHeight, double(scene.bands->minMax[2 * l + 1]));
        const std::array<double, 9> &m = leaf.toWorld;
        bool seen = false;
        for (int i = 0; i < 9 && !seen; ++i)
            for (int j = 0; j < 9 && !seen; ++j)
                for (int k = 0; k < 3 && !seen; ++k) {
                    const double x = leaf.halfX * (i / 4.0 - 1.0);
                    const double y = leaf.halfY * (j / 4.0 - 1.0);
                    const double h = lo + (hi - lo) * (k / 2.0);
                    const Vec3d world = leaf.anchor + Vec3d{m[0] * x + m[3] * y + m[6] * h,
                                                            m[1] * x + m[4] * y + m[7] * h,
                                                            m[2] * x + m[5] * y + m[8] * h};
                    const std::optional<QPointF> pixel = camera.pixelAt(world);
                    seen = pixel && pixel->x() >= 0.0 && pixel->y() >= 0.0 &&
                           pixel->x() < camera.viewport.width() &&
                           pixel->y() < camera.viewport.height();
                }
        QVERIFY2(!seen,
                 qPrintable(QStringLiteral("leaf %1 shows on the screen but was culled").arg(l)));
    }
    const int differ = differing(culled, whole, 0);
    QVERIFY2(differ == 0,
             qPrintable(QStringLiteral("%1 pixels differ from the unculled picture").arg(differ)));
}

void TestSceneMeshBed::theBedDrawsWithTheFullShader()
{
    // 4K quads fps (2026-12-15): at the bed the locator keeps mesh_locate.frag whole (its ground
    // variant has no bed mode).
    Scene scene;
    setGround(scene, PlaneAtBed);
    OPEN_OR_END(scene);
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    MeshPass::Stats stats;
    QVERIFY(scene.draw(scene.frameInput(), 3, nullptr, &stats));
    QVERIFY2(stats.locator && stats.bed, "the locator did not draw at the bed");
    QCOMPARE(stats.locatorShader, 1);
}

void TestSceneMeshBed::theDrawsStayConstant()
{
    // S4b: the leaves drawn come from one list on the GPU (a leaf index per instance), so the
    // draws do not grow with what the view culls, and the triangles submitted fall with it.
    Scene scene;
    setGround(scene, QuadsPlaneAtBed);
    OPEN_OR_END(scene);
    scene.camera.setMode(Mode::Perspective);
    MeshPass::Stats overview;
    MeshPass::Stats street;
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    QVERIFY(scene.draw(scene.frameInput(), 3, nullptr, &overview));
    scene.camera.lookAt(scene.center, 60.0, 35.0, 70.0); // street level in the middle
    QVERIFY(scene.draw(scene.frameInput(), 3, nullptr, &street));
    qInfo("overview: %d draws, %lld triangles, %d leaves; street: %d draws, %lld triangles, %d "
          "leaves",
          overview.draws, (long long)overview.trianglesSubmitted, overview.leaves, street.draws,
          (long long)street.trianglesSubmitted, street.leaves);
    QVERIFY(overview.bed && street.bed);
    QCOMPARE(street.draws, overview.draws);
    QVERIFY2(street.trianglesSubmitted < overview.trianglesSubmitted,
             "the street view submits as many triangles as the overview");
}

void TestSceneMeshBed::aFarLeafDrawsItsGrid_data()
{
    QTest::addColumn<bool>("bumpy");
    QTest::newRow("gentle bed") << false;
    QTest::newRow("bumpy bed") << true;
}

void TestSceneMeshBed::aFarLeafDrawsItsGrid()
{
    // S4c: over a sweep of plan and tilted views drawn by one pass, the leaves drawn by their
    // far grid are exactly those the rule (recomputed here from the camera) admits, and the bed
    // draws the grids' triangles for them instead of their own. On the gentle bed the edge
    // decides: leaves whose edge spans one to two pixels and others half to one both occur, so
    // a rule twice too loose or too strict shows. On the bumps the tolerance decides: leaves
    // whose edge is under a pixel but whose grid strays past half of one occur.
    QFETCH(bool, bumpy);
    Scene scene;
    setFarQuads(scene, bumpy);
    OPEN_OR_END(scene);
    const MeshLocatorSnapshot &locator = *scene.locator;
    QVERIFY2(locator.leaves.size() >= 40,
             qPrintable(QStringLiteral("%1 leaves").arg(locator.leaves.size())));
    constexpr qint64 kGridTriangles = MeshLocatorSnapshot::kFarGridTriangles;
    GlobeRenderer renderer;
    renderer.setHeightProvider(scene.provider());
    auto owned = std::make_unique<MeshPass>();
    MeshPass *mesh = owned.get();
    renderer.addPass(std::move(owned));
    scene.configure(*mesh, 3);
    const auto release = qScopeGuard([&] { renderer.release(); });
    struct View {
        Mode mode;
        double distance; // diagonals
    };
    const std::vector<View> views = {
        {Mode::Plan, 1.5},        {Mode::Plan, 2.0},        {Mode::Plan, 3.0},
        {Mode::Plan, 4.0},        {Mode::Plan, 5.0},        {Mode::Plan, 6.0},
        {Mode::Plan, 8.0},        {Mode::Plan, 12.0},       {Mode::Perspective, 1.0},
        {Mode::Perspective, 2.0}, {Mode::Perspective, 3.0}, {Mode::Perspective, 5.0},
        {Mode::Perspective, 8.0}};
    int far = 0;
    int near = 0;
    int looser = 0;    // a far grid, its tolerance in, its edge over one pixel but within two
    int stricter = 0;  // a far grid, its tolerance in, its edge within half a pixel to one
    int strays = 0;    // a far grid, its edge in, its tolerance over half a pixel
    int backstops = 0; // near leaves drawing a grid under their triangles: a far one meets them
    for (const View &v : views) {
        scene.camera.setMode(v.mode);
        if (v.mode == Mode::Plan)
            scene.camera.lookAt(scene.center, v.distance * scene.diagonal, 0.0, 0.0);
        else
            scene.camera.lookAt(scene.center, v.distance * scene.diagonal, 30.0, 55.0);
        const GlobeRenderer::FrameInput input = scene.frameInput();
        QVERIFY(scene.settle(renderer, input, nullptr));
        const MeshPass::Stats stats = mesh->stats();
        const QString where =
            QStringLiteral("%1 at %2 diagonals")
                .arg(v.mode == Mode::Plan ? QStringLiteral("plan") : QStringLiteral("perspective"))
                .arg(v.distance);
        QVERIFY2(stats.bed && stats.locator, qPrintable(where));
        const std::vector<quint32> drawn = mesh->drawnLeavesForTests();
        const std::vector<quint32> drawnFar = mesh->farLeavesForTests();
        QCOMPARE(std::size_t(stats.leavesFar), drawnFar.size());
        QVERIFY2(std::adjacent_find(drawnFar.begin(), drawnFar.end(),
                                    [](quint32 a, quint32 b) { return a >= b; }) == drawnFar.end(),
                 qPrintable(where + QStringLiteral(": the far leaves are not increasing")));
        QVERIFY2(std::includes(drawn.begin(), drawn.end(), drawnFar.begin(), drawnFar.end()),
                 qPrintable(where + QStringLiteral(": a far leaf is not drawn")));
        // The backstops: the drawn near leaves with a grid of their own whose box meets a far
        // leaf's.
        std::vector<quint32> backstop;
        for (quint32 l : drawn) {
            const MeshLocatorLeaf &leaf = locator.leaves[l];
            if (leaf.gridTolerance < 0.0 || std::binary_search(drawnFar.begin(), drawnFar.end(), l))
                continue;
            for (quint32 k = 0; k < leaf.meetingCount; ++k)
                if (std::binary_search(drawnFar.begin(), drawnFar.end(),
                                       locator.meetingLeaves[leaf.firstMeeting + k])) {
                    backstop.push_back(l);
                    break;
                }
        }
        QVERIFY2(mesh->backstopLeavesForTests() == backstop,
                 qPrintable(where + QStringLiteral(": %1 backstop grids drawn, %2 near leaves "
                                                   "meet a far one")
                                        .arg(mesh->backstopLeavesForTests().size())
                                        .arg(backstop.size())));
        QCOMPARE(std::size_t(stats.leavesBackstop), backstop.size());
        backstops += int(backstop.size());
        const double devicePerLogical =
            double(scene.target->color->pixelSize().height()) / input.view.viewport.height();
        qint64 triangles = 0;
        double fewest = std::numeric_limits<double>::infinity();
        double most = 0.0;
        double tolerant = 0.0; // the largest tolerance in pixels of an eligible leaf
        double tolerantMeters = 0.0;
        for (quint32 l : drawn) {
            const FarRule rule =
                farRule(locator, scene.bands.get(), l, input.view, devicePerLogical);
            const bool asFar = std::binary_search(drawnFar.begin(), drawnFar.end(), l);
            QVERIFY2(asFar == rule.far,
                     qPrintable(where +
                                QStringLiteral(": leaf %1 drawn %2, the rule says %3 "
                                               "(edge %4 px, tolerance %5 px)")
                                    .arg(l)
                                    .arg(asFar ? QStringLiteral("far") : QStringLiteral("near"))
                                    .arg(rule.far ? QStringLiteral("far") : QStringLiteral("near"))
                                    .arg(rule.edgePixels)
                                    .arg(rule.tolerancePixels)));
            triangles += asFar ? kGridTriangles : qint64(locator.leaves[l].triangleCount);
            (asFar ? far : near) += 1;
            fewest = std::min(fewest, rule.edgePixels);
            most = std::max(most, rule.edgePixels);
            if (!mayDrawFar(locator, l))
                continue;
            tolerant = std::max(tolerant, rule.tolerancePixels);
            tolerantMeters = std::max(tolerantMeters, locator.leaves[l].depthTolerance);
            if (rule.tolerancePixels <= 0.5 && rule.edgePixels > 1.0 && rule.edgePixels <= 2.0)
                ++looser;
            if (rule.tolerancePixels <= 0.5 && rule.edgePixels > 0.5 && rule.edgePixels <= 1.0)
                ++stricter;
            if (rule.edgePixels <= 1.0 && rule.tolerancePixels > 0.5)
                ++strays;
        }
        qInfo("%s: %zu leaves drawn, %zu far; edges %.2f to %.2f px; tolerances up to %.3f m, "
              "%.2f px; bed %lld triangles",
              qPrintable(where), drawn.size(), drawnFar.size(), fewest, most, tolerantMeters,
              tolerant, (long long)stats.bedTriangles);
        QCOMPARE(stats.bedTriangles, triangles + kGridTriangles * qint64(backstop.size()));
    }
    qInfo("over the sweep: %d drawn far, %d near (%d with a backstop); %d one to two pixels, %d "
          "half to one, %d straying",
          far, near, backstops, looser, stricter, strays);
    QVERIFY2(far > 0, "no leaf was drawn far in the whole sweep");
    QVERIFY2(near > 0, "no leaf was drawn near in the whole sweep");
    if (bumpy) {
        // The gentle bed's near leaves leave the mesh, so they never draw a backstop.
        QVERIFY2(backstops > 0, "no near leaf drew a backstop: the sweep mixes nothing");
        QVERIFY2(strays > 0, "no leaf strays past half a pixel: the tolerance decides nothing");
    } else {
        QVERIFY2(looser > 0, "no leaf's edge spans one to two pixels: a looser rule shows nowhere");
        QVERIFY2(stricter > 0, "no leaf's edge spans half a pixel to one: a stricter rule shows "
                               "nowhere");
    }
}

void TestSceneMeshBed::farMatchesNear_data()
{
    QTest::addColumn<bool>("bumpy");
    QTest::addColumn<bool>("tilted");
    QTest::addColumn<double>("distance"); // diagonals
    QTest::newRow("gentle bed from above") << false << false << 3.0;
    QTest::newRow("gentle bed tilted") << false << true << 2.0;
    QTest::newRow("bumps from above") << true << false << 4.0;
    // G-D2b (2026-12-17): compact leaves draw every leaf that may draw far from 2.6
    // diagonals on and none at 1.8; at 2.2 the view mixes the two.
    QTest::newRow("bumps tilted") << true << true << 2.2;
}

void TestSceneMeshBed::farMatchesNear()
{
    // S4c (the plan's gate): the far grids change nothing a pixel shows. The picture with the
    // far grids and the one with every leaf's true triangles, both under a 3 x 3 box blur,
    // differ by at most 2/255 in any channel. From above every leaf that may draw far does;
    // tilted, the near part of the mesh draws its triangles and the far part its grids.
    QFETCH(bool, bumpy);
    QFETCH(bool, tilted);
    QFETCH(double, distance);
    Scene scene;
    setFarQuads(scene, bumpy);
    OPEN_OR_END(scene);
    scene.camera.setMode(tilted ? Mode::Perspective : Mode::Plan);
    scene.camera.lookAt(scene.center, distance * scene.diagonal, tilted ? 30.0 : 0.0,
                        tilted ? 55.0 : 0.0);
    const GlobeRenderer::FrameInput input = scene.frameInput();
    QImage ground;
    QImage withFar;
    QImage withoutFar;
    MeshPass::Stats on;
    MeshPass::Stats off;
    QVERIFY(scene.draw(input, 0, &ground, nullptr));
    QVERIFY(scene.draw(input, 3, &withFar, &on));
    scene.far = false;
    QVERIFY(scene.draw(input, 3, &withoutFar, &off));
    scene.far = true;
    const QImage blurredFar = boxBlurred(withFar);
    const QImage blurredNear = boxBlurred(withoutFar);
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/far-") +
                        QString::fromLatin1(QTest::currentDataTag()).replace(QLatin1Char(' '), '_');
    QDir().mkpath(dir);
    withFar.save(dir + QStringLiteral("/far.png"));
    withoutFar.save(dir + QStringLiteral("/near.png"));
    differenceImage(blurredFar, blurredNear, 2).save(dir + QStringLiteral("/difference.png"));
    int largest = 0;
    for (int y = 0; y < blurredFar.height(); ++y)
        for (int x = 0; x < blurredFar.width(); ++x) {
            const QRgb a = blurredFar.pixel(x, y);
            const QRgb b = blurredNear.pixel(x, y);
            largest = std::max({largest, std::abs(qRed(a) - qRed(b)),
                                std::abs(qGreen(a) - qGreen(b)), std::abs(qBlue(a) - qBlue(b))});
        }
    const int over = differing(blurredFar, blurredNear, 2);
    const int shown = differing(withoutFar, ground, 4);
    qInfo("%s: %d of %d leaves far; bed %lld triangles (%lld without); the mesh on %d px; %d "
          "blurred px past 2/255, the largest difference %d",
          QTest::currentDataTag(), on.leavesFar, on.leaves, (long long)on.bedTriangles,
          (long long)off.bedTriangles, shown, over, largest);
    QVERIFY(on.bed && off.bed);
    QCOMPARE(off.leavesFar, 0);
    QVERIFY2(shown > 2000, "the mesh hardly shows: the view tests nothing");
    QVERIFY2(on.leavesFar > 0, "no leaf drawn far: the view tests nothing");
    if (tilted) {
        // Mixed: leaves that may draw far (a grid of their own) drawn near too, every leaf drawn.
        int eligible = 0;
        for (std::size_t l = 0; l < scene.locator->leaves.size(); ++l)
            eligible += mayDrawFar(*scene.locator, l) ? 1 : 0;
        QCOMPARE(std::size_t(on.leaves), scene.locator->leaves.size());
        QVERIFY2(on.leavesFar < eligible,
                 "every leaf that may draw far does: the view mixes nothing");
    }
    QVERIFY2(on.bedTriangles < off.bedTriangles, "the far grids saved no triangles");
    QVERIFY2(over == 0, qPrintable(QStringLiteral("%1 blurred pixels differ by more than 2/255 "
                                                  "(the largest by %2)")
                                       .arg(over)
                                       .arg(largest)));
}

void TestSceneMeshBed::aPixelIsPaintedOnce_data()
{
    farMatchesNear_data();
}

void TestSceneMeshBed::aPixelIsPaintedOnce()
{
    // Step F (owner 2026-12-17, the stencil): a pixel whose center lies on the edge two leaves
    // share (a north-up plan view lines whole pixel columns up with such edges) was taken by
    // both: two far boxes, or a far box and a near leaf's own triangles, each inside its
    // search's tolerance. A translucent cell color went on twice there and showed brighter:
    // single pixels at today's leaves, a line along compact leaves' straight edges. The decal
    // target's stencil lets the first paint of each draw take a pixel. farMatchesNear's views,
    // every cell one green without edges, at alpha 0, 255 and 128: painted once, the half
    // picture is half the opaque one over the alpha-0 one (what lies under the mesh) within
    // 3/255 (rounding); painted twice, it is off by a quarter of the green's contrast there.
    QFETCH(bool, bumpy);
    QFETCH(bool, tilted);
    QFETCH(double, distance);
    Scene scene;
    setFarQuads(scene, bumpy);
    OPEN_OR_END(scene);
    if (!scene.device.rhi->isTextureFormatSupported(QRhiTexture::D32FS8))
        QSKIP("no D32FS8 depth-stencil texture on this device: paints may overlap there");
    scene.camera.setMode(tilted ? Mode::Perspective : Mode::Plan);
    scene.camera.lookAt(scene.center, distance * scene.diagonal, tilted ? 30.0 : 0.0,
                        tilted ? 55.0 : 0.0);
    const GlobeRenderer::FrameInput input = scene.frameInput();
    const auto green = [&](quint32 alpha) {
        auto colors = std::make_shared<MeshColorsSnapshot>(*scene.colors);
        std::fill(colors->colors.begin(), colors->colors.end(), (alpha << 24) | 0x0028e628u);
        colors->edgeWidth = 0.0;
        colors->edgeColor = QColor();
        return colors;
    };
    QImage under;
    QImage opaque;
    QImage half;
    MeshPass::Stats stats;
    scene.colors = green(0x00u);
    QVERIFY(scene.draw(input, 3, &under, nullptr));
    scene.colors = green(0xffu);
    QVERIFY(scene.draw(input, 3, &opaque, nullptr));
    scene.colors = green(0x80u);
    QVERIFY(scene.draw(input, 3, &half, &stats));
    const double a = 128.0 / 255.0;
    const auto blend = [a](int o, int u) { return a * o + (1.0 - a) * u; };
    int cells = 0;
    int twice = 0;
    QString first;
    for (int y = 0; y < half.height(); ++y)
        for (int x = 0; x < half.width(); ++x) {
            const QRgb o = opaque.pixel(x, y);
            const QRgb u = under.pixel(x, y);
            if (channelsApart(o, u) <= 8)
                continue; // no cell here
            ++cells;
            const QRgb h = half.pixel(x, y);
            const double off = std::max({std::abs(qRed(h) - blend(qRed(o), qRed(u))),
                                         std::abs(qGreen(h) - blend(qGreen(o), qGreen(u))),
                                         std::abs(qBlue(h) - blend(qBlue(o), qBlue(u)))});
            if (off > 3.0 && twice++ == 0)
                first = QStringLiteral("(%1, %2), %3 off").arg(x).arg(y).arg(off, 0, 'f', 1);
        }
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/once-") +
                        QString::fromLatin1(QTest::currentDataTag()).replace(QLatin1Char(' '), '_');
    QDir().mkpath(dir);
    under.save(dir + QStringLiteral("/under.png"));
    opaque.save(dir + QStringLiteral("/opaque.png"));
    half.save(dir + QStringLiteral("/half.png"));
    qInfo("%s: %d of %d leaves far; %d px of cells, %d painted twice", QTest::currentDataTag(),
          stats.leavesFar, stats.leaves, cells, twice);
    QVERIFY(stats.bed && stats.leavesFar > 0);
    QVERIFY2(cells > 2000, "the cells hardly show: the view tests nothing");
    QVERIFY2(twice == 0,
             qPrintable(
                 QStringLiteral("%1 pixels painted twice, the first at %2").arg(twice).arg(first)));
    QVERIFY2(stats.stencil, "the paints ran without the decal target's stencil");
}

void TestSceneMeshBed::theThirdFieldStillDraws_data()
{
    QTest::addColumn<bool>("bed");
    QTest::newRow("at the bed, near and far") << true;
    QTest::newRow("on the ground") << false;
}

void TestSceneMeshBed::theThirdFieldStillDraws()
{
    // Step F: the locator paints once per two field layers, each draw a whole repaint over the
    // last, and the stencil's reference goes up by one a draw, so each draw takes every pixel
    // again. Three layers (two draws): the third shows over the two.
    QFETCH(bool, bed);
    Scene scene;
    if (bed)
        setFarQuads(scene, true);
    OPEN_OR_END(scene);
    scene.colors = scene.plainColors(true);
    QVERIFY(scene.colors);
    const auto layers = [&](int count) {
        auto fields = std::make_shared<MeshFieldsSnapshot>();
        fields->layers.push_back(syntheticField(scene.topology, Kind::Bands));
        fields->layers.push_back(syntheticField(scene.topology, Kind::Isolines));
        if (count > 2)
            fields->layers.push_back(syntheticField(scene.topology, Kind::Colors));
        fields->triangles = scene.topology.triangles.size();
        fields->geomRevision = scene.ground->geomRevision;
        fields->revision = 2000u + quint64(count);
        return fields;
    };
    scene.camera.setMode(Mode::Perspective);
    if (bed) // farMatchesNear's bumps tilted: near and far leaves
        scene.camera.lookAt(scene.center, 2.2 * scene.diagonal, 30.0, 55.0);
    else // compareViews' overview
        scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    const GlobeRenderer::FrameInput input = scene.frameInput();
    QImage ground;
    QImage two;
    QImage three;
    MeshPass::Stats stats;
    QVERIFY(scene.draw(input, 0, &ground, nullptr));
    scene.fields = layers(2);
    QVERIFY(scene.draw(input, 3, &two, nullptr));
    scene.fields = layers(3);
    QVERIFY(scene.draw(input, 3, &three, &stats));
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/third-field-") +
                        QString::fromLatin1(QTest::currentDataTag()).replace(QLatin1Char(' '), '_');
    QDir().mkpath(dir);
    two.save(dir + QStringLiteral("/two.png"));
    three.save(dir + QStringLiteral("/three.png"));
    const int shown = differing(two, ground, 4);
    const int changed = differing(three, two, 8);
    qInfo("%s: the mesh on %d px, the third layer changes %d", QTest::currentDataTag(), shown,
          changed);
    QCOMPARE(stats.fieldLayers, 3);
    QVERIFY2(shown > 2000, "the mesh hardly shows: the view tests nothing");
    // The third layer repaints the whole mesh; a draw the stencil turned away would change
    // only the edge lines the last draw paints.
    QVERIFY2(changed > shown / 2,
             qPrintable(QStringLiteral("the third field layer changes %1 of the mesh's %2 pixels")
                            .arg(changed)
                            .arg(shown)));
}

void TestSceneMeshBed::aTargetWithoutAStencilStillPaints()
{
    // Step F: a device without D32FS8 keeps the decal target's D32F depth and paints as before
    // the stencil (seam pixels may take two paints there). The renderer told to do without one:
    // no stencil in the stats, the bed drawn near and far, the picture the stencil's under the
    // 3 x 3 blur (farMatchesNear's bumps tilted, where no pixel takes two paints).
    Scene scene;
    setFarQuads(scene, true);
    OPEN_OR_END(scene);
    const bool supported = scene.device.rhi->isTextureFormatSupported(QRhiTexture::D32FS8);
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 2.2 * scene.diagonal, 30.0, 55.0);
    const GlobeRenderer::FrameInput input = scene.frameInput();
    QImage ground;
    QImage with;
    QImage without;
    MeshPass::Stats on;
    MeshPass::Stats off;
    QVERIFY(scene.draw(input, 0, &ground, nullptr));
    QVERIFY(scene.draw(input, 3, &with, &on));
    scene.decalStencil = false;
    QVERIFY(scene.draw(input, 3, &without, &off));
    scene.decalStencil.reset();
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/no-stencil");
    QDir().mkpath(dir);
    with.save(dir + QStringLiteral("/with.png"));
    without.save(dir + QStringLiteral("/without.png"));
    const int shown = differing(without, ground, 4);
    const int over = differing(boxBlurred(without), boxBlurred(with), 2);
    qInfo("the mesh on %d px without the stencil; %d blurred px past 2/255", shown, over);
    QCOMPARE(on.stencil, supported);
    QVERIFY2(!off.stencil, "told to do without, the paints still used a stencil");
    QVERIFY(off.bed && off.leavesFar > 0 && off.leavesFar < off.leaves);
    QVERIFY2(shown > 2000, "the mesh hardly shows without the stencil");
    QVERIFY2(over == 0,
             qPrintable(QStringLiteral("%1 blurred pixels differ by more than 2/255").arg(over)));
}

void TestSceneMeshBed::aPlanViewShowsEveryCell_data()
{
    QTest::addColumn<bool>("bumpy");
    QTest::newRow("gentle bed") << false;
    QTest::newRow("bumps") << true;
}

void TestSceneMeshBed::aPlanViewShowsEveryCell()
{
    // S4: in a Plan (orthographic) view the depth range runs to the horizon, so one float32 step
    // of the stored depth is centimeters there, more than the bed test's millimeter and 1e-5 of
    // the distance close in, and the bed's depth lands under its own plane by up to about three
    // steps (the bias and its take-back round too): the bed test takes the step, or the plane
    // shows through the cells. Every cell filled in one green (alike in either channel order),
    // no edges; Plan views close in (without the fix 1,322 to 175,679 such pixels a view). A
    // hole: a pixel inside the triangles' own picture (draw 1, the per-triangle bed path: no bed
    // test), its eight neighbors too, that the locator leaves showing the plane. Closer still
    // (0.6 diagonals) the bumps showed a seam pinhole of S4a's, a ray through the sliver between
    // two leaves' copies of a seam, a separate defect (theBedHasNoSeamPinholes).
    QFETCH(bool, bumpy);
    Scene scene;
    setFarQuads(scene, bumpy);
    OPEN_OR_END(scene);
    auto green = std::make_shared<MeshColorsSnapshot>(*scene.colors);
    std::fill(green->colors.begin(), green->colors.end(), 0xff28e628u);
    green->edgeWidth = 0.0;
    green->edgeColor = QColor();
    scene.colors = green;
    const auto isCell = [](QRgb c) { return qGreen(c) > std::max(qRed(c), qBlue(c)) + 40; };
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/plan-") +
                        QString::fromLatin1(QTest::currentDataTag()).replace(QLatin1Char(' '), '_');
    QDir().mkpath(dir);
    int cells = 0;
    int holes = 0;
    QString first;
    for (double distance : {1.0, 1.5}) {
        scene.camera.setMode(Mode::Plan);
        scene.camera.lookAt(scene.center, distance * scene.diagonal, 0.0, 0.0);
        const GlobeRenderer::FrameInput input = scene.frameInput();
        QImage triangles;
        QImage located;
        MeshPass::Stats stats;
        QVERIFY(scene.draw(input, 1, &triangles, nullptr));
        QVERIFY(scene.draw(input, 3, &located, &stats));
        QVERIFY2(stats.bed && stats.locator, "the locator did not draw the bed");
        int here = 0;
        int shown = 0;
        for (int y = 1; y + 1 < triangles.height(); ++y)
            for (int x = 1; x + 1 < triangles.width(); ++x) {
                bool inside = true;
                for (int dy = -1; dy <= 1 && inside; ++dy)
                    for (int dx = -1; dx <= 1 && inside; ++dx)
                        inside = isCell(triangles.pixel(x + dx, y + dy));
                if (!inside)
                    continue;
                ++shown;
                if (isCell(located.pixel(x, y)))
                    continue;
                ++here;
                if (first.isEmpty())
                    first = QStringLiteral("(%1, %2) at %3 diagonals").arg(x).arg(y).arg(distance);
            }
        const QString name = QStringLiteral("/%1").arg(distance);
        triangles.save(dir + name + QStringLiteral("-triangles.png"));
        located.save(dir + name + QStringLiteral("-located.png"));
        qInfo("%s, Plan at %.1f diagonals: %d px inside the cells, %d showing the plane",
              QTest::currentDataTag(), distance, shown, here);
        cells += shown;
        holes += here;
    }
    QVERIFY2(cells > 100000, "the cells hardly show: the views test nothing");
    QVERIFY2(holes == 0, qPrintable(QStringLiteral("%1 pixels inside the cells show the plane, "
                                                   "the first %2")
                                        .arg(holes)
                                        .arg(first)));
}

void TestSceneMeshBed::theNearLeavesDrawForward()
{
    // Bed fix B-F (2026-12-15): at its bed a near leaf paints its own triangles (the locator's
    // shading at the pixels they cover, kept where the frame's depth lies on their plane) rather
    // than a box whose every pixel searches the leaf's bins. Boxes draw only where a grid's
    // depth may show, which only the box's search paints: for the far leaves, and for the near
    // ones whose box meets a far one's (those paint only past the bed test's own tolerance).
    // Over a sweep of plan and tilted views drawn by one pass, the forward-shaded leaves are
    // exactly the drawn near ones, and the boxes those the rule (recomputed here from the pass's
    // far list and the locator's meeting lists) names; off for tests, none is forward-shaded.
    Scene scene;
    setFarQuads(scene, false);
    OPEN_OR_END(scene);
    const MeshLocatorSnapshot &locator = *scene.locator;
    GlobeRenderer renderer;
    renderer.setHeightProvider(scene.provider());
    auto owned = std::make_unique<MeshPass>();
    MeshPass *mesh = owned.get();
    renderer.addPass(std::move(owned));
    scene.configure(*mesh, 3);
    const auto release = qScopeGuard([&] { renderer.release(); });
    int forward = 0;
    int boxedNear = 0; // near leaves whose boxes draw too: the rule is exercised
    for (const auto &[plan, distance] : std::vector<std::pair<bool, double>>{
             {true, 1.0}, {true, 3.0}, {true, 6.0}, {false, 1.0}, {false, 2.0}, {false, 5.0}}) {
        scene.camera.setMode(plan ? Mode::Plan : Mode::Perspective);
        scene.camera.lookAt(scene.center, distance * scene.diagonal, plan ? 0.0 : 30.0,
                            plan ? 0.0 : 55.0);
        const GlobeRenderer::FrameInput input = scene.frameInput();
        QVERIFY(scene.settle(renderer, input, nullptr));
        const MeshPass::Stats stats = mesh->stats();
        const QString where =
            QStringLiteral("%1 at %2 diagonals")
                .arg(plan ? QStringLiteral("plan") : QStringLiteral("perspective"))
                .arg(distance);
        QVERIFY2(stats.bed && stats.locator, qPrintable(where));
        const std::vector<quint32> drawn = mesh->drawnLeavesForTests();
        const std::vector<quint32> far = mesh->farLeavesForTests();
        std::vector<quint32> near;
        int meetingFar = 0;
        for (quint32 l : drawn) {
            if (std::binary_search(far.begin(), far.end(), l))
                continue;
            near.push_back(l);
            const MeshLocatorLeaf &leaf = locator.leaves[l];
            for (quint32 k = 0; k < leaf.meetingCount; ++k)
                if (std::binary_search(far.begin(), far.end(),
                                       locator.meetingLeaves[leaf.firstMeeting + k])) {
                    ++meetingFar;
                    break;
                }
        }
        QVERIFY2(mesh->forwardLeavesForTests() == near,
                 qPrintable(where + QStringLiteral(": %1 leaves forward-shaded, %2 near ones")
                                        .arg(mesh->forwardLeavesForTests().size())
                                        .arg(near.size())));
        QCOMPARE(std::size_t(stats.forwardLeaves), near.size());
        QCOMPARE(stats.boxedLeaves, int(far.size()) + meetingFar);
        forward += stats.forwardLeaves;
        boxedNear += meetingFar;
    }
    qInfo("%d leaves forward-shaded over the sweep; %d near ones boxed beside their triangles",
          forward, boxedNear);
    QVERIFY2(forward > 0, "no leaf forward-shaded: the near leaves still search their boxes");
    QVERIFY2(boxedNear > 0, "no near leaf meets a far one: the sweep tests nothing of the rule");
    mesh->setForwardForTests(false);
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 2.0 * scene.diagonal, 30.0, 55.0);
    QVERIFY(scene.settle(renderer, scene.frameInput(), nullptr));
    QCOMPARE(mesh->stats().forwardLeaves, 0);
    QVERIFY(mesh->forwardLeavesForTests().empty());
}

void TestSceneMeshBed::forwardMatchesTheBoxes_data()
{
    QTest::addColumn<bool>("bumpy");
    QTest::addColumn<bool>("tilted");
    QTest::addColumn<double>("distance"); // diagonals
    QTest::newRow("gentle bed from above, close") << false << false << 1.0;
    QTest::newRow("gentle bed from above") << false << false << 1.5;
    QTest::newRow("gentle bed tilted") << false << true << 2.0;
    QTest::newRow("bumps from above") << true << false << 1.0;
    QTest::newRow("bumps tilted") << true << true << 1.0;
    // Far leaves in view: their boxes, and the near ones meeting them boxed beside their
    // triangles (farMatchesNear's views).
    QTest::newRow("gentle bed from above, far") << false << false << 3.0;
    QTest::newRow("bumps tilted, far") << true << true << 3.4;
}

void TestSceneMeshBed::forwardMatchesTheBoxes()
{
    // Bed fix B-F (2026-12-15): the near leaves' triangles paint what the boxes painted, every
    // pixel once. With the scene's colors and edges, every pixel of the forward picture shows a
    // color the boxes show at it or beside it (a pixel center on a cell's edge may go to either
    // cell; at the bumps the boxes' search takes the triangle across an edge at a few pixels,
    // whose shading then stands out from all eight neighbors). Every cell in one half-clear
    // green with no edges, no pixel inside the boxes' cells differs by more than 24/255 from
    // what the boxes painted there once: a hole shows the plane (pixels on a seam between a
    // forward-shaded leaf and a boxed one did, when only the leaves meeting no far one were
    // forward-shaded), a pixel painted twice the green over itself. Once: the boxes' own pixel,
    // or where two boxes both painted it (along a seam between leaves, the green over itself
    // unlike all its neighbors) the median of its 3 x 3.
    QFETCH(bool, bumpy);
    QFETCH(bool, tilted);
    QFETCH(double, distance);
    Scene scene;
    setFarQuads(scene, bumpy);
    OPEN_OR_END(scene);
    scene.camera.setMode(tilted ? Mode::Perspective : Mode::Plan);
    scene.camera.lookAt(scene.center, distance * scene.diagonal, tilted ? 30.0 : 0.0,
                        tilted ? 55.0 : 0.0);
    const GlobeRenderer::FrameInput input = scene.frameInput();
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/forward-") +
                        QString::fromLatin1(QTest::currentDataTag()).replace(QLatin1Char(' '), '_');
    QDir().mkpath(dir);
    const auto pair = [&](QImage *forward, QImage *boxes, MeshPass::Stats *on,
                          MeshPass::Stats *off) {
        const bool drew = scene.draw(input, 3, forward, on);
        scene.forward = false;
        const bool drewBoxes = scene.draw(input, 3, boxes, off);
        scene.forward = true;
        return drew && drewBoxes;
    };
    const auto close = [](QRgb a, QRgb b, int levels) {
        return std::abs(qRed(a) - qRed(b)) <= levels && std::abs(qGreen(a) - qGreen(b)) <= levels &&
               std::abs(qBlue(a) - qBlue(b)) <= levels;
    };
    QImage forward;
    QImage boxes;
    MeshPass::Stats on;
    MeshPass::Stats off;
    QVERIFY(pair(&forward, &boxes, &on, &off));
    forward.save(dir + QStringLiteral("/forward.png"));
    boxes.save(dir + QStringLiteral("/boxes.png"));
    QVERIFY(on.bed && off.bed);
    QVERIFY2(on.forwardLeaves > 0, "no leaf forward-shaded: the view tests nothing");
    QCOMPARE(off.forwardLeaves, 0);
    int foreign = 0;
    QString firstForeign;
    for (int y = 1; y + 1 < forward.height(); ++y)
        for (int x = 1; x + 1 < forward.width(); ++x) {
            const QRgb c = forward.pixel(x, y);
            bool seen = false;
            for (int dy = -1; dy <= 1 && !seen; ++dy)
                for (int dx = -1; dx <= 1 && !seen; ++dx)
                    seen = close(c, boxes.pixel(x + dx, y + dy), 4);
            if (!seen && foreign++ == 0)
                firstForeign = QStringLiteral("(%1, %2)").arg(x).arg(y);
        }
    // Half-clear green, no edges.
    auto green = std::make_shared<MeshColorsSnapshot>(*scene.colors);
    std::fill(green->colors.begin(), green->colors.end(), 0x8028e628u);
    green->edgeWidth = 0.0;
    green->edgeColor = QColor();
    scene.colors = green;
    QImage greenForward;
    QImage greenBoxes;
    QVERIFY(pair(&greenForward, &greenBoxes, nullptr, nullptr));
    greenForward.save(dir + QStringLiteral("/green-forward.png"));
    greenBoxes.save(dir + QStringLiteral("/green-boxes.png"));
    QImage plane;
    QVERIFY(scene.draw(input, 0, &plane, nullptr));
    const auto median = [](const QImage &image, int x, int y) {
        std::array<int, 9> r{}, g{}, b{};
        int n = 0;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx, ++n) {
                const QRgb c = image.pixel(x + dx, y + dy);
                r[n] = qRed(c);
                g[n] = qGreen(c);
                b[n] = qBlue(c);
            }
        for (auto *channel : {&r, &g, &b})
            std::nth_element(channel->begin(), channel->begin() + 4, channel->end());
        return qRgb(r[4], g[4], b[4]);
    };
    int cells = 0;
    int wrong = 0;
    int twiceByBoxes = 0;
    QString firstWrong;
    for (int y = 1; y + 1 < greenBoxes.height(); ++y)
        for (int x = 1; x + 1 < greenBoxes.width(); ++x) {
            bool inside = true;
            for (int dy = -1; dy <= 1 && inside; ++dy)
                for (int dx = -1; dx <= 1 && inside; ++dx)
                    inside =
                        !close(greenBoxes.pixel(x + dx, y + dy), plane.pixel(x + dx, y + dy), 8);
            if (!inside)
                continue;
            ++cells;
            const QRgb once = median(greenBoxes, x, y);
            if (!close(greenBoxes.pixel(x, y), once, 24))
                ++twiceByBoxes;
            const QRgb c = greenForward.pixel(x, y);
            if (!close(c, greenBoxes.pixel(x, y), 24) && !close(c, once, 24) && wrong++ == 0)
                firstWrong = QStringLiteral("(%1, %2)").arg(x).arg(y);
        }
    qInfo("%s: %d of %d leaves forward-shaded (%d boxed, %d far); %d foreign px; %d px inside the "
          "cells, %d painted otherwise (%d the boxes painted twice)",
          QTest::currentDataTag(), on.forwardLeaves, on.leaves, on.boxedLeaves, on.leavesFar,
          foreign, cells, wrong, twiceByBoxes);
    QVERIFY2(cells > 10000, "the cells hardly show: the view tests nothing");
    QVERIFY2(wrong == 0, qPrintable(QStringLiteral("%1 pixels inside the cells painted otherwise "
                                                   "(a hole or twice), the first %2")
                                        .arg(wrong)
                                        .arg(firstWrong)));
    QVERIFY2(foreign == 0, qPrintable(QStringLiteral("%1 pixels show a color the boxes show "
                                                     "nowhere about them, the first %2")
                                          .arg(foreign)
                                          .arg(firstForeign)));
}

void TestSceneMeshBed::theNearLeavesPaintFromTheVisibilityBuffer()
{
    // Lever B (2026-12-16): with the visibility buffer, a near leaf's triangles are drawn once,
    // into the pass's own id and depth target before the frame's main pass, and one full-screen
    // draw paints each pixel from its triangle, where B-F rasterized them a second time. Over
    // theNearLeavesDrawForward's sweep, each view drawn by one pass without the buffer and then
    // with it: with it the near leaves paint from the buffer (Stats::visibility), B-F's rule
    // still names the leaves that paint themselves and the boxed ones, the bed's own triangles
    // are the same, and at least the near leaves' records fewer triangles are submitted (the
    // second rasterization gone; a full-screen draw is one triangle).
    Scene scene;
    setFarQuads(scene, false);
    OPEN_OR_END(scene);
    const MeshLocatorSnapshot &locator = *scene.locator;
    GlobeRenderer renderer;
    renderer.setHeightProvider(scene.provider());
    auto owned = std::make_unique<MeshPass>();
    MeshPass *mesh = owned.get();
    renderer.addPass(std::move(owned));
    scene.configure(*mesh, 3);
    const auto release = qScopeGuard([&] { renderer.release(); });
    int painted = 0;
    for (const auto &[plan, distance] : std::vector<std::pair<bool, double>>{
             {true, 1.0}, {true, 3.0}, {true, 6.0}, {false, 1.0}, {false, 2.0}, {false, 5.0}}) {
        scene.camera.setMode(plan ? Mode::Plan : Mode::Perspective);
        scene.camera.lookAt(scene.center, distance * scene.diagonal, plan ? 0.0 : 30.0,
                            plan ? 0.0 : 55.0);
        const GlobeRenderer::FrameInput input = scene.frameInput();
        const QString where =
            QStringLiteral("%1 at %2 diagonals")
                .arg(plan ? QStringLiteral("plan") : QStringLiteral("perspective"))
                .arg(distance);
        mesh->setVisibilityForTests(false);
        QVERIFY(scene.settle(renderer, input, nullptr));
        const MeshPass::Stats forward = mesh->stats();
        const std::vector<quint32> forwardLeaves = mesh->forwardLeavesForTests();
        mesh->setVisibilityForTests(true);
        QVERIFY(scene.settle(renderer, input, nullptr));
        const MeshPass::Stats stats = mesh->stats();
        QVERIFY2(stats.bed && stats.locator, qPrintable(where));
        QVERIFY2(!forward.visibility,
                 qPrintable(where + QStringLiteral(": off, still the buffer")));
        QVERIFY2(stats.visibility,
                 qPrintable(where + QStringLiteral(": the near leaves did not paint from the "
                                                   "visibility buffer")));
        QVERIFY2(mesh->forwardLeavesForTests() == forwardLeaves,
                 qPrintable(where + QStringLiteral(": other leaves paint themselves")));
        QCOMPARE(stats.forwardLeaves, forward.forwardLeaves);
        QCOMPARE(stats.boxedLeaves, forward.boxedLeaves);
        QCOMPARE(stats.bedTriangles, forward.bedTriangles);
        qint64 nearRecords = 0;
        for (quint32 l : forwardLeaves)
            nearRecords += locator.leaves[l].triangleCount;
        QVERIFY2(forward.trianglesSubmitted - stats.trianglesSubmitted >= nearRecords - 8,
                 qPrintable(where + QStringLiteral(": %1 triangles submitted with the buffer, %2 "
                                                   "without; the near leaves hold %3")
                                        .arg(stats.trianglesSubmitted)
                                        .arg(forward.trianglesSubmitted)
                                        .arg(nearRecords)));
        painted += stats.forwardLeaves;
    }
    QVERIFY2(painted > 0, "no near leaf over the sweep: it tests nothing");
}

void TestSceneMeshBed::visibilityMatchesForward_data()
{
    forwardMatchesTheBoxes_data();
}

void TestSceneMeshBed::visibilityMatchesForward()
{
    // Lever B (2026-12-16): the visibility buffer paints what B-F's forward paint painted, every
    // pixel once, at forwardMatchesTheBoxes' views (near leaves alone, and far ones in view with
    // their boxes). With the scene's colors and edges, every pixel shows a color the forward
    // picture shows at it or beside it (a line's anti-aliasing may move by a fraction of a pixel:
    // the buffer's derivatives are the bed plane's, the forward paint's the rasterizer's). Every
    // cell in one half-clear green with no edges, no pixel inside the cells differs by more than
    // 24/255 from the forward picture there or the median of its 3 x 3 (where the boxes paint a
    // far leaf's seam pixel twice, as B-F does): a hole shows the plane, a pixel painted twice
    // the green over itself.
    QFETCH(bool, bumpy);
    QFETCH(bool, tilted);
    QFETCH(double, distance);
    Scene scene;
    setFarQuads(scene, bumpy);
    OPEN_OR_END(scene);
    scene.camera.setMode(tilted ? Mode::Perspective : Mode::Plan);
    scene.camera.lookAt(scene.center, distance * scene.diagonal, tilted ? 30.0 : 0.0,
                        tilted ? 55.0 : 0.0);
    const GlobeRenderer::FrameInput input = scene.frameInput();
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/visibility-") +
                        QString::fromLatin1(QTest::currentDataTag()).replace(QLatin1Char(' '), '_');
    QDir().mkpath(dir);
    compareVisibleWithForward(scene, input, dir);
}

void TestSceneMeshBed::theBufferKeepsTheNearestTriangle()
{
    // Lever B (2026-12-16): where the bed hides itself (30 m bumps every 100 m, seen from 15
    // degrees above the horizon), the buffer keeps each pixel's nearest triangle, as B-F's depth
    // test does: its pictures are the forward paint's.
    Scene scene;
    scene.quads = true;
    scene.quadsBedRelief = 30.0;
    scene.plane = true;
    scene.placement = MeshPlacement::AtBed;
    OPEN_OR_END(scene);
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 1.2 * scene.diagonal, 30.0, 75.0);
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/visibility-steep");
    QDir().mkpath(dir);
    compareVisibleWithForward(scene, scene.frameInput(), dir);
}

void TestSceneMeshBed::theBufferFollowsAFieldChange()
{
    // Lever B (2026-12-16): the paint's bindings follow the locator's. One pass at the bed with
    // the buffer draws one field layer (bands), then two (bands and isolines: the second layer's
    // textures and block take their bindings in place); its picture is a new forward pass's of
    // the two, both ways: every pixel of each a color the other shows at it or beside it (a
    // missing isoline is a band color where the forward picture shows only the line).
    Scene scene;
    setGround(scene, PlaneAtBed);
    OPEN_OR_END(scene);
    scene.colors = scene.plainColors(true);
    QVERIFY(scene.colors);
    const auto fieldsOf = [&](int layers, quint64 revision) {
        auto fields = std::make_shared<MeshFieldsSnapshot>();
        fields->layers.push_back(syntheticField(scene.topology, Kind::Bands));
        if (layers > 1)
            fields->layers.push_back(syntheticField(scene.topology, Kind::Isolines));
        fields->triangles = scene.topology.triangles.size();
        fields->geomRevision = scene.ground->geomRevision;
        fields->revision = revision;
        return fields;
    };
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 1.0 * scene.diagonal, 30.0, 45.0);
    const GlobeRenderer::FrameInput input = scene.frameInput();
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/visibility-fields");
    QDir().mkpath(dir);

    scene.visibility = true;
    scene.fields = fieldsOf(1, 3000u);
    GlobeRenderer renderer;
    renderer.setHeightProvider(scene.provider());
    auto owned = std::make_unique<MeshPass>();
    MeshPass *mesh = owned.get();
    renderer.addPass(std::move(owned));
    scene.configure(*mesh, 3); // the Locator geometry, as fieldsDrawAtTheBed
    QVERIFY(scene.settle(renderer, input, nullptr));
    QVERIFY2(mesh->stats().visibility && mesh->stats().fieldLayers == 1,
             "the first frame did not paint one layer from the buffer");
    scene.fields = fieldsOf(2, 3001u);
    mesh->setFields(scene.fields);
    QImage visible;
    QVERIFY(scene.settle(renderer, input, &visible));
    const MeshPass::Stats on = mesh->stats();
    renderer.release();
    QVERIFY2(on.visibility && on.fieldLayers == 2,
             "the second frame did not paint two layers from the buffer");

    scene.visibility = false;
    QImage forward;
    MeshPass::Stats off;
    QVERIFY(scene.draw(input, 3, &forward, &off));
    QVERIFY(!off.visibility && off.fieldLayers == 2);
    visible.save(dir + QStringLiteral("/visible.png"));
    forward.save(dir + QStringLiteral("/forward.png"));
    const auto close = [](QRgb a, QRgb b) {
        return std::abs(qRed(a) - qRed(b)) <= 4 && std::abs(qGreen(a) - qGreen(b)) <= 4 &&
               std::abs(qBlue(a) - qBlue(b)) <= 4;
    };
    const auto foreignIn = [&](const QImage &a, const QImage &b, QString *first) {
        int n = 0;
        for (int y = 1; y + 1 < a.height(); ++y)
            for (int x = 1; x + 1 < a.width(); ++x) {
                bool seen = false;
                for (int dy = -1; dy <= 1 && !seen; ++dy)
                    for (int dx = -1; dx <= 1 && !seen; ++dx)
                        seen = close(a.pixel(x, y), b.pixel(x + dx, y + dy));
                if (!seen && n++ == 0)
                    *first = QStringLiteral("(%1, %2)").arg(x).arg(y);
            }
        return n;
    };
    QString firstVisible;
    QString firstForward;
    const int inVisible = foreignIn(visible, forward, &firstVisible);
    const int inForward = foreignIn(forward, visible, &firstForward);
    qInfo("a field layer added: %d px of the buffer's picture and %d of the forward one show a "
          "color the other shows nowhere about them",
          inVisible, inForward);
    QVERIFY2(inVisible == 0 && inForward == 0,
             qPrintable(QStringLiteral("%1 px of the buffer's picture (the first %2) and %3 of the "
                                       "forward one (the first %4) differ")
                            .arg(inVisible)
                            .arg(firstVisible)
                            .arg(inForward)
                            .arg(firstForward)));
}

void TestSceneMeshBed::theBufferIsOnByDefault()
{
    // Lever B (2026-12-16, on by default by the owner's choice): a pass the test leaves alone
    // paints the near leaves from the visibility buffer unless OPENSWMM_BED_VISIBILITY, read when
    // the pass is made, is 0; at 0 they paint forward (B-F).
    const char *const name = "OPENSWMM_BED_VISIBILITY";
    const bool wasSet = qEnvironmentVariableIsSet(name);
    const QByteArray saved = qgetenv(name);
    const auto restore = qScopeGuard([&] {
        if (wasSet)
            qputenv(name, saved);
        else
            qunsetenv(name);
    });
    Scene scene;
    setFarQuads(scene, false);
    OPEN_OR_END(scene);
    scene.visibility.reset(); // the pass's own default
    scene.camera.setMode(Mode::Plan);
    scene.camera.lookAt(scene.center, 1.0 * scene.diagonal, 0.0, 0.0);
    const GlobeRenderer::FrameInput input = scene.frameInput();
    for (const auto &[value, on] :
         std::vector<std::pair<const char *, bool>>{{nullptr, true}, {"1", true}, {"0", false}}) {
        if (value)
            qputenv(name, value);
        else
            qunsetenv(name);
        const QString where = QStringLiteral("%1 %2").arg(QString::fromLatin1(name),
                                                          value ? QString::fromLatin1(value)
                                                                : QStringLiteral("unset"));
        MeshPass::Stats stats;
        QVERIFY2(scene.draw(input, 3, nullptr, &stats), qPrintable(where));
        QVERIFY2(stats.bed && stats.forwardLeaves > 0,
                 qPrintable(where + QStringLiteral(": no near leaf paints: it tests nothing")));
        QVERIFY2(stats.visibility == on,
                 qPrintable(where + (on ? QStringLiteral(": the buffer is off")
                                        : QStringLiteral(": the buffer is still on"))));
    }
}

void TestSceneMeshBed::theShadersFitDirect3D11()
{
    // Windows readiness (2026-12-16): on Windows the view draws with Direct3D 11, which compiles a
    // shader's HLSL when its pipeline is made and has 16 sampler slots a stage
    // (D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT). Every shader this test draws with (the mesh's
    // locator variants among them) asks for at most 16 samplers, in slots 0 to 15: a shader past
    // them does not build there, or draws without its textures, which no Metal or OpenGL run
    // shows.
    const QShaderKey hlsl(QShader::HlslShader, QShaderVersion(50));
    QDirIterator files(QStringLiteral(":/scene/shaders"), {QStringLiteral("*.qsb")});
    int checked = 0;
    QStringList over;
    while (files.hasNext()) {
        const QString path = files.next();
        const QString name = QFileInfo(path).fileName();
        QFile file(path);
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(path));
        const QShader shader = QShader::fromSerialized(file.readAll());
        QVERIFY2(shader.isValid(), qPrintable(name));
        QVERIFY2(shader.availableShaders().contains(hlsl), qPrintable(name + ": no HLSL 50"));
        int samplers = 0;
        int highest = -1;
        const QShader::NativeResourceBindingMap map = shader.nativeResourceBindingMap(hlsl);
        for (auto it = map.cbegin(); it != map.cend(); ++it)
            if (it.value().second >= 0) {
                ++samplers;
                highest = std::max(highest, it.value().second);
            }
        if (samplers > 16 || highest > 15)
            over << QStringLiteral("%1: %2 samplers, the highest in slot %3")
                        .arg(name)
                        .arg(samplers)
                        .arg(highest);
        ++checked;
    }
    QVERIFY2(checked >= 4, "the test's shaders are not in its resources");
    QVERIFY2(over.isEmpty(), qPrintable(over.join(QStringLiteral("; "))));
}

void TestSceneMeshBed::theDrawsPassMetalsValidation()
{
    // Metal sampler binding (2026-12-19): a draw, not only each shader (theShadersFitDirect3D11),
    // keeps to 16 sampler slots a stage. A stage whose shader uses no resources (mesh_bed.frag,
    // mesh_bed_visible.frag, depth_copy.vert) has no binding map, and Qt's Metal and Direct3D 11
    // backends then bind each resource visible to it in the slot of its binding number: the
    // locator's reach 18. Depth format (2026-12-19): what draws after the decal paints draws in
    // the decal target with the pipelines built for the frame, so the decal target's depth takes
    // the frame's format (GlobeRenderer::newFrameDepth). Metal's API validation reports either.
    // The bed's, the far grids' and the visibility buffer's slots run again under it in a child,
    // the buffer on then off, its errors logged rather than fatal; it may report none.
#ifndef Q_OS_MACOS
    QSKIP("Metal's API validation runs on macOS only");
#endif
    for (const char *visibility : {"1", "0"}) {
        const QString where =
            QStringLiteral("OPENSWMM_BED_VISIBILITY %1").arg(QLatin1String(visibility));
        QProcess child;
        child.setProcessChannelMode(QProcess::MergedChannels);
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("MTL_DEBUG_LAYER"), QStringLiteral("1"));
        environment.insert(QStringLiteral("MTL_DEBUG_LAYER_ERROR_MODE"), QStringLiteral("nslog"));
        environment.insert(QStringLiteral("OPENSWMM_BED_VISIBILITY"), QLatin1String(visibility));
        child.setProcessEnvironment(environment);
        child.start(QCoreApplication::applicationFilePath(),
                    {QStringLiteral("theBedDrawsThroughTheLocator"),
                     QStringLiteral("farMatchesNear"), QStringLiteral("visibilityMatchesForward")});
        QVERIFY2(child.waitForStarted(), qPrintable(where));
        const bool finished = child.waitForFinished(120000);
        if (!finished) {
            child.kill();
            child.waitForFinished();
        }
        const QByteArray output = child.readAll();
        QVERIFY2(finished, qPrintable(where + QStringLiteral(": the child did not finish")));
        QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
                 qPrintable(where + QStringLiteral(": the child failed\n") +
                            QString::fromLocal8Bit(output.right(2000))));
        QVERIFY2(output.contains("Metal API Validation Enabled"),
                 qPrintable(where + QStringLiteral(": the child ran without Metal's validation: "
                                                   "it tests nothing")));
        // Each error Metal logs opens with a line ending "Validation", its detail on the next.
        const QList<QByteArray> lines = output.split('\n');
        QStringList errors;
        for (qsizetype i = 0; i + 1 < lines.size(); ++i)
            if (lines[i].trimmed().endsWith("Validation"))
                errors << QString::fromLatin1(lines[i].trimmed() + " / " + lines[i + 1].trimmed());
        QVERIFY2(errors.isEmpty(),
                 qPrintable(where + QStringLiteral(": %1 errors, the first: ").arg(errors.size()) +
                            (errors.isEmpty() ? QString() : errors.first())));
    }
}

void TestSceneMeshBed::aFailedBufferFallsBack()
{
    // Windows readiness (2026-12-16): when the visibility buffer cannot be set up on a device (an
    // R32UI target, a shader Direct3D's compiler refuses, a pipeline that does not build), the pass
    // paints the near leaves forward (B-F) and keeps none of the buffer's memory. A pass with the
    // buffer on whose paint pipeline fails draws the forward paint's picture to the bit.
    Scene scene;
    setFarQuads(scene, false);
    OPEN_OR_END(scene);
    scene.camera.setMode(Mode::Plan);
    scene.camera.lookAt(scene.center, 1.0 * scene.diagonal, 0.0, 0.0);
    const GlobeRenderer::FrameInput input = scene.frameInput();
    scene.visibility = true;
    GlobeRenderer renderer;
    renderer.setHeightProvider(scene.provider());
    auto owned = std::make_unique<MeshPass>();
    MeshPass *mesh = owned.get();
    renderer.addPass(std::move(owned));
    scene.configure(*mesh, 3);
    mesh->setVisibilityFailureForTests(true);
    QImage failed;
    QVERIFY(scene.settle(renderer, input, &failed));
    const MeshPass::Stats stats = mesh->stats();
    qint64 kept = 0;
    for (const auto &[part, bytes] : mesh->ownedBytesByPart())
        if (std::strcmp(part, "visibility") == 0)
            kept = bytes;
    renderer.release();
    QVERIFY2(stats.bed && stats.forwardLeaves > 0, "no near leaf paints: it tests nothing");
    QVERIFY2(!stats.visibility, "the failed buffer still paints");
    QVERIFY2(kept == 0, qPrintable(QStringLiteral("the failed buffer keeps %1 bytes").arg(kept)));
    scene.visibility = false;
    QImage forward;
    QVERIFY(scene.draw(input, 3, &forward, nullptr));
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/visibility-failed");
    QDir().mkpath(dir);
    failed.save(dir + QStringLiteral("/failed.png"));
    forward.save(dir + QStringLiteral("/forward.png"));
    QVERIFY2(failed == forward, "the fallback's picture is not the forward paint's");
}

void TestSceneMeshBed::theBedHasNoSeamPinholes()
{
    // Seams (owner 2026-12-12): each leaf's frame put its own copy of a seam vertex a hair from
    // its neighbor's (mesh_bed.vert), and a ray through the sliver showed what lies under the
    // bed: in the bumps' Plan view at 0.6 diagonals, 2 px 4 m and more under it. A shared
    // vertex now has one place in every leaf (MeshLocatorSnapshot::seamPoints). The bumps,
    // near leaves only (the far grids off), every cell in one green, no edges; Plan views close
    // in and tilted ones around. A hole: a pixel inside the triangles' own picture (draw 1, the
    // per-triangle bed path), its eight neighbors too, that the locator leaves not green.
    Scene scene;
    setFarQuads(scene, true);
    scene.far = false;
    OPEN_OR_END(scene);
    auto green = std::make_shared<MeshColorsSnapshot>(*scene.colors);
    std::fill(green->colors.begin(), green->colors.end(), 0xff28e628u);
    green->edgeWidth = 0.0;
    green->edgeColor = QColor();
    scene.colors = green;
    const auto isCell = [](QRgb c) { return qGreen(c) > std::max(qRed(c), qBlue(c)) + 40; };
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/seams");
    QDir().mkpath(dir);
    struct View {
        Mode mode;
        double distance; // diagonals
        double heading;
        double tilt;
    };
    const View views[] = {
        {Mode::Plan, 0.4, 0.0, 0.0},           {Mode::Plan, 0.6, 0.0, 0.0},
        {Mode::Plan, 0.8, 0.0, 0.0},           {Mode::Perspective, 0.6, 30.0, 55.0},
        {Mode::Perspective, 1.0, 120.0, 55.0}, {Mode::Perspective, 2.0, 210.0, 55.0},
        {Mode::Perspective, 1.0, 300.0, 70.0}};
    int cells = 0;
    int holes = 0;
    QString first;
    for (const View &view : views) {
        scene.camera.setMode(view.mode);
        scene.camera.lookAt(scene.center, view.distance * scene.diagonal, view.heading, view.tilt);
        const GlobeRenderer::FrameInput input = scene.frameInput();
        QImage triangles;
        QImage located;
        MeshPass::Stats stats;
        QVERIFY(scene.draw(input, 1, &triangles, nullptr));
        QVERIFY(scene.draw(input, 3, &located, &stats));
        QVERIFY2(stats.bed && stats.locator, "the locator did not draw the bed");
        const QString name =
            QStringLiteral("%1 at %2 diagonals, heading %3, tilt %4")
                .arg(view.mode == Mode::Plan ? QStringLiteral("Plan") : QStringLiteral("tilted"))
                .arg(view.distance)
                .arg(view.heading)
                .arg(view.tilt);
        int here = 0;
        int shown = 0;
        for (int y = 1; y + 1 < triangles.height(); ++y)
            for (int x = 1; x + 1 < triangles.width(); ++x) {
                bool inside = true;
                for (int dy = -1; dy <= 1 && inside; ++dy)
                    for (int dx = -1; dx <= 1 && inside; ++dx)
                        inside = isCell(triangles.pixel(x + dx, y + dy));
                if (!inside)
                    continue;
                ++shown;
                if (isCell(located.pixel(x, y)))
                    continue;
                ++here;
                if (first.isEmpty())
                    first = QStringLiteral("(%1, %2), %3").arg(x).arg(y).arg(name);
            }
        const QString file = dir + QStringLiteral("/%1-%2-%3")
                                       .arg(view.mode == Mode::Plan ? QStringLiteral("plan")
                                                                    : QStringLiteral("tilted"))
                                       .arg(view.distance)
                                       .arg(view.heading);
        triangles.save(file + QStringLiteral("-triangles.png"));
        located.save(file + QStringLiteral("-located.png"));
        qInfo("%s: %d px inside the cells, %d not green", qPrintable(name), shown, here);
        cells += shown;
        holes += here;
    }
    QVERIFY2(cells > 100000, "the cells hardly show: the views test nothing");
    QVERIFY2(holes == 0, qPrintable(QStringLiteral("%1 pixels inside the cells are not green, "
                                                   "the first %2")
                                        .arg(holes)
                                        .arg(first)));
}

void TestSceneMeshBed::theSeamsHoldUpClose_data()
{
    QTest::addColumn<QString>("model");
    QTest::addColumn<QPointF>("origin");
    QTest::newRow("UTM 32 N") << QStringLiteral("globe3d_mesh/mesh2d.inp")
                              << QPointF(499870.0, 6099870.0);
    QTest::newRow("Web Mercator") << QStringLiteral("globe3d_mesh/mesh2d_3857.inp")
                                  << QPointF(1000000.0, 7404000.0);
}

void TestSceneMeshBed::theSeamsHoldUpClose()
{
    // Seams: over 300 m leaves a leaf's frame (a linearization about its center) drops by
    // millimeters toward its box's edge, so a seam point, placed by its first leaf, lies
    // millimeters from where a neighbor leaf's own frame puts that corner, more than the bed
    // test's millimeter up close: the search takes a seam corner at its seam point, its height
    // the seam point's in the leaf's frame, or cells by the seam go unpainted. A seam point
    // also lies past its leaf's box now and then, its triangle with it (in Web Mercator, whose
    // scale changes across a leaf, by millimeters): the box drawn and the box test take the
    // slack, or that sliver goes unpainted (a Plan view's rays run along the box's walls). 70 x
    // 70 quads of 30 units on bumps, near leaves only, every cell green, no edges; from two and
    // four meters, straight down and tilted, over the seam point farthest in height from a
    // leaf's own frame and the one farthest past its leaf's box, and Plan views over the
    // latter. A hole: a pixel inside the triangles' own picture (draw 1), its eight neighbors
    // too, that the locator leaves not green.
    QFETCH(QString, model);
    QFETCH(QPointF, origin);
    Scene scene;
    scene.model = model;
    scene.quadsOrigin = origin;
    scene.quads = true;
    scene.quadsAcross = 70;
    scene.quadsStep = 30.0;
    scene.quadsBedRelief = 2.0;
    scene.plane = true;
    scene.placement = MeshPlacement::AtBed;
    scene.far = false;
    OPEN_OR_END(scene);
    auto green = std::make_shared<MeshColorsSnapshot>(*scene.colors);
    std::fill(green->colors.begin(), green->colors.end(), 0xff28e628u);
    green->edgeWidth = 0.0;
    green->edgeColor = QColor();
    scene.colors = green;
    // The two seam points, each in a leaf's frame as the GPU has it (the anchor a float about
    // the locator's).
    const MeshLocatorSnapshot &locator = *scene.locator;
    double rise = 0.0;
    double past = 0.0;
    Vec3d riseAt;
    Vec3d pastAt;
    for (const MeshLocatorLeaf &leaf : locator.leaves) {
        const Vec3d rel = leaf.anchor - locator.anchor;
        const Vec3d anchorF{double(float(rel.x)), double(float(rel.y)), double(float(rel.z))};
        const std::array<double, 9> &r = leaf.fromWorld;
        for (quint32 k = 0; k < leaf.seamCount; ++k) {
            const float *s = locator.seamPoints.data() + 4 * (std::size_t(leaf.firstSeam) + k);
            const Vec3d point{double(s[0]), double(s[1]), double(s[2])};
            const Vec3d d = point - anchorF;
            const double lx = r[0] * d.x + r[1] * d.y + r[2] * d.z;
            const double ly = r[3] * d.x + r[4] * d.y + r[5] * d.z;
            const double lh = r[6] * d.x + r[7] * d.y + r[8] * d.z;
            float own = 0.0f;
            std::memcpy(&own, &locator.leafTables[std::size_t(leaf.firstHeight) + k], sizeof own);
            if (std::abs(lh - double(own)) > rise) {
                rise = std::abs(lh - double(own));
                riseAt = locator.anchor + point;
            }
            const double beyond = std::max(std::abs(lx) - leaf.halfX, std::abs(ly) - leaf.halfY);
            if (beyond > past) {
                past = beyond;
                pastAt = locator.anchor + point;
            }
        }
    }
    qInfo("a seam point %.2f mm in height from a leaf's own frame; one %.3f mm past its box",
          1000.0 * rise, 1000.0 * past);
    // The bed test's tolerance from four meters: a millimeter and 1e-5 of the distance; the box
    // test's: a millimeter.
    QVERIFY2(rise > 0.0012 || past > 0.001, "every seam point within the bed test's tolerance "
                                            "of its leaves' frames and within the box test's "
                                            "of its box: the views test nothing");
    const auto isCell = [](QRgb c) { return qGreen(c) > std::max(qRed(c), qBlue(c)) + 40; };
    const QString dir =
        QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/seams-close-") +
        QString::fromLatin1(QTest::currentDataTag()).replace(QLatin1Char(' '), QLatin1Char('_'));
    QDir().mkpath(dir);
    int cells = 0;
    int holes = 0;
    QString first;
    for (int target = 0; target < 3; ++target)
        for (double range : {2.0, 4.0})
            for (double tilt : {0.0, 40.0}) {
                if (target == 2 && tilt > 0.0)
                    continue; // a Plan view looks straight down
                scene.camera.setMode(target == 2 ? Mode::Plan : Mode::Perspective);
                scene.camera.lookAt(target == 0 ? riseAt : pastAt, range, 60.0, tilt);
                const GlobeRenderer::FrameInput input = scene.frameInput();
                QImage triangles;
                QImage located;
                MeshPass::Stats stats;
                QVERIFY(scene.draw(input, 1, &triangles, nullptr));
                QVERIFY(scene.draw(input, 3, &located, &stats));
                QVERIFY2(stats.bed && stats.locator, "the locator did not draw the bed");
                const QString name = QStringLiteral("%1%2 m over the seam point %3, tilt %4")
                                         .arg(target == 2 ? QStringLiteral("Plan, ") : QString())
                                         .arg(range)
                                         .arg(target == 0 ? QStringLiteral("off in height")
                                                          : QStringLiteral("past its box"))
                                         .arg(tilt);
                int here = 0;
                int shown = 0;
                for (int y = 1; y + 1 < triangles.height(); ++y)
                    for (int x = 1; x + 1 < triangles.width(); ++x) {
                        bool inside = true;
                        for (int dy = -1; dy <= 1 && inside; ++dy)
                            for (int dx = -1; dx <= 1 && inside; ++dx)
                                inside = isCell(triangles.pixel(x + dx, y + dy));
                        if (!inside)
                            continue;
                        ++shown;
                        if (isCell(located.pixel(x, y)))
                            continue;
                        ++here;
                        if (first.isEmpty())
                            first = QStringLiteral("(%1, %2), %3").arg(x).arg(y).arg(name);
                    }
                const QString file = dir + QStringLiteral("/%1-%2-%3")
                                               .arg(target == 0   ? QStringLiteral("height")
                                                    : target == 1 ? QStringLiteral("past")
                                                                  : QStringLiteral("plan-past"))
                                               .arg(range)
                                               .arg(tilt);
                triangles.save(file + QStringLiteral("-triangles.png"));
                located.save(file + QStringLiteral("-located.png"));
                qInfo("%s: %d px inside the cells, %d not green", qPrintable(name), shown, here);
                cells += shown;
                holes += here;
            }
    QVERIFY2(cells > 100000, "the cells hardly show: the views test nothing");
    QVERIFY2(holes == 0, qPrintable(QStringLiteral("%1 pixels inside the cells are not green, "
                                                   "the first %2")
                                        .arg(holes)
                                        .arg(first)));
}

void TestSceneMeshBed::theRimHoldsUpClose_data()
{
    QTest::addColumn<QString>("model");
    QTest::addColumn<QPointF>("origin");
    QTest::addColumn<bool>("meshBed");
    for (const bool meshBed : {false, true}) {
        const char *ground = meshBed ? "the mesh-bed Ground" : "the plane";
        QTest::addRow("UTM 32 N, %s", ground)
            << QStringLiteral("globe3d_mesh/mesh2d.inp") << QPointF(499870.0, 6099870.0) << meshBed;
        QTest::addRow("Web Mercator, %s", ground) << QStringLiteral("globe3d_mesh/mesh2d_3857.inp")
                                                  << QPointF(1000000.0, 7404000.0) << meshBed;
    }
}

void TestSceneMeshBed::theRimHoldsUpClose()
{
    // Rim walls (G-D2b R, 2026-12-16; workplans/G_D2B_RIM_AND_WALLS_DESIGN_2026-12-16.md): the
    // bed drew a rim corner by its leaf's flat frame, up to millimeters off the exact place where
    // the skirt's top stood, and up close the background showed through the slit between them
    // (989 pixels over a west-rim vertex two leaves share, 2 m off at tilt 40). A rim vertex has
    // its one place now, the bed's corner and its wall's top alike. theSeamsHoldUpClose's fixture
    // (70 x 70 quads of 30 units on 2 m bumps, near leaves only, no edges), on the plane and on
    // the mesh-bed Ground, over the rim vertex whose stored place lies farthest from its exact
    // place and over the west-rim vertex two leaves share that lies farthest past a leaf's box;
    // from 2 and 4 m, straight down and at tilt 40 toward and away from the mesh. A hole: a pixel
    // the old picture (cells and skirt, draw 1) shows as mesh, its eight neighbors too (each more
    // than 8/255 from the bare ground, draw 0), where the locator's (draw 3) shows the bare ground
    // (within 2/255 of it).
    QFETCH(QString, model);
    QFETCH(QPointF, origin);
    QFETCH(bool, meshBed);
    Scene scene;
    scene.model = model;
    scene.quadsOrigin = origin;
    scene.quads = true;
    scene.quadsAcross = 70;
    scene.quadsStep = 30.0;
    scene.quadsBedRelief = 2.0;
    scene.plane = !meshBed;
    scene.meshBed = meshBed;
    scene.placement = MeshPlacement::AtBed;
    scene.far = false;
    OPEN_OR_END(scene);
    auto green = std::make_shared<MeshColorsSnapshot>(*scene.colors);
    std::fill(green->colors.begin(), green->colors.end(), 0xff28e628u);
    green->edgeWidth = 0.0;
    green->edgeColor = QColor();
    scene.colors = green;
    const MeshLocatorSnapshot &locator = *scene.locator;
    const MeshTopology &topology = scene.topology;
    const auto vertices = std::size_t(topology.scene.size());
    // The rim's vertices: the ends of the mesh edges one located triangle alone has.
    std::vector<char> onRim(vertices, 0);
    for (const auto &[edge, count] : meshEdgeUses(topology, locator))
        if (count == 1)
            onRim[std::size_t(edge.first)] = onRim[std::size_t(edge.second)] = 1;
    // Each vertex's first leaf (its stored place is by that leaf's frame, at HEAD and with the
    // walls) and how many leaves use it.
    std::vector<int> firstLeafOf(vertices, -1);
    std::vector<int> leavesOf(vertices, 0);
    for (int l = 0; l < int(locator.leaves.size()); ++l) {
        const MeshLocatorLeaf &leaf = locator.leaves[std::size_t(l)];
        for (quint32 k = 0; k < leaf.vertexCount; ++k) {
            const auto v = std::size_t(locator.leafTables[std::size_t(leaf.firstVertexId) + k]);
            if (firstLeafOf[v] < 0)
                firstLeafOf[v] = l;
            ++leavesOf[v];
        }
    }
    // Each rim vertex's stored place, as the locator places a seam (its first leaf's frame at
    // its xy and height), against its exact place.
    std::map<std::size_t, Vec3d> placeOf;
    double off = 0.0;
    Vec3d offAt;
    QPointF offScene;
    for (int l = 0; l < int(locator.leaves.size()); ++l) {
        const MeshLocatorLeaf &leaf = locator.leaves[std::size_t(l)];
        const std::array<double, 9> &m = leaf.toWorld;
        for (quint32 k = 0; k < leaf.vertexCount; ++k) {
            const auto v = std::size_t(locator.leafTables[std::size_t(leaf.firstVertexId) + k]);
            if (!onRim[v] || firstLeafOf[v] != l)
                continue;
            const QPointF q = topology.scene[qsizetype(v)];
            float own = 0.0f;
            std::memcpy(&own, &locator.leafTables[std::size_t(leaf.firstHeight) + k], sizeof own);
            const double lx = double(float(q.x() - locator.originX)) - leaf.centerX;
            const double ly = double(float(q.y() - locator.originY)) - leaf.centerY;
            const double lh = double(own);
            const Vec3d place = leaf.anchor + Vec3d{m[0] * lx + m[3] * ly + m[6] * lh,
                                                    m[1] * lx + m[4] * ly + m[7] * lh,
                                                    m[2] * lx + m[5] * ly + m[8] * lh};
            Vec3d exact;
            QVERIFY(scene.frame->canvasToWorld(q.x(), -q.y(), leaf.midHeight + lh, exact));
            placeOf[v] = place;
            if ((place - exact).length() > off) {
                off = (place - exact).length();
                offAt = place;
                offScene = q;
            }
        }
    }
    // The west-rim vertex two leaves share farthest past a leaf's box (G2's diagnostic target).
    double west = std::numeric_limits<double>::max();
    for (const QPointF &q : topology.scene)
        west = std::min(west, q.x());
    double past = -1.0;
    Vec3d pastAt;
    QPointF pastScene;
    for (const MeshLocatorLeaf &leaf : locator.leaves) {
        const std::array<double, 9> &r = leaf.fromWorld;
        for (quint32 k = 0; k < leaf.vertexCount; ++k) {
            const auto v = std::size_t(locator.leafTables[std::size_t(leaf.firstVertexId) + k]);
            const QPointF q = topology.scene[qsizetype(v)];
            if (!onRim[v] || leavesOf[v] < 2 || q.x() != west)
                continue;
            const Vec3d d = placeOf.at(v) - leaf.anchor;
            const double lx = r[0] * d.x + r[1] * d.y + r[2] * d.z;
            const double ly = r[3] * d.x + r[4] * d.y + r[5] * d.z;
            const double beyond = std::max(std::abs(lx) - leaf.halfX, std::abs(ly) - leaf.halfY);
            if (beyond > past) {
                past = beyond;
                pastAt = placeOf.at(v);
                pastScene = q;
            }
        }
    }
    qInfo("a rim vertex's stored place %.2f mm from its exact place; a west-rim vertex two "
          "leaves share %.3f mm past a leaf's box",
          1000.0 * off, 1000.0 * past);
    QVERIFY2(off > 0.0012, "every rim vertex's stored place within the bed test's tolerance of "
                           "its exact place: the views test nothing");
    QVERIFY2(past > -1.0, "no west-rim vertex two leaves share");
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/rim-close-") +
                        QString::fromLatin1(QTest::currentDataTag())
                            .replace(QLatin1Char(' '), QLatin1Char('_'))
                            .remove(QLatin1Char(','));
    QDir().mkpath(dir);
    int mesh = 0;
    int beyond = 0;
    int holes = 0;
    bool walled = true;
    QString first;
    const struct {
        Vec3d at;
        QPointF q;
        const char *name;
        const char *file;
    } targets[] = {{offAt, offScene, "farthest from its exact place", "off"},
                   {pastAt, pastScene, "on the west rim past a leaf's box", "west"}};
    for (const auto &target : targets) {
        // The heading toward the mesh's middle (scene y runs south).
        const double toward = qRadiansToDegrees(
            std::atan2(locator.originX - target.q.x(), target.q.y() - locator.originY));
        for (const double range : {2.0, 4.0})
            for (int look = 0; look < 3; ++look) { // straight down, toward the mesh, away from it
                scene.camera.setMode(Mode::Perspective);
                scene.camera.lookAt(target.at, range, look == 2 ? toward + 180.0 : toward,
                                    look == 0 ? 0.0 : 40.0);
                const GlobeRenderer::FrameInput input = scene.frameInput();
                QImage ground;
                QImage triangles;
                QImage located;
                MeshPass::Stats stats;
                QVERIFY(scene.draw(input, 0, &ground, nullptr));
                QVERIFY(scene.draw(input, 1, &triangles, nullptr));
                QVERIFY(scene.draw(input, 3, &located, &stats));
                QVERIFY2(stats.bed && stats.locator, "the locator did not draw the bed");
                walled = walled && stats.wallLeaves > 0 && !stats.skirtDrawn;
                const QString name =
                    QStringLiteral("%1 m over the rim vertex %2, %3")
                        .arg(range)
                        .arg(QLatin1String(target.name))
                        .arg(look == 0   ? QStringLiteral("straight down")
                             : look == 1 ? QStringLiteral("tilt 40 toward the mesh")
                                         : QStringLiteral("tilt 40 away from it"));
                int shown = 0;
                int outside = 0;
                int here = 0;
                for (int y = 1; y + 1 < triangles.height(); ++y)
                    for (int x = 1; x + 1 < triangles.width(); ++x) {
                        if (channelsApart(triangles.pixel(x, y), ground.pixel(x, y)) <= 8) {
                            ++outside;
                            continue;
                        }
                        bool inside = true;
                        for (int dy = -1; dy <= 1 && inside; ++dy)
                            for (int dx = -1; dx <= 1 && inside; ++dx)
                                inside = channelsApart(triangles.pixel(x + dx, y + dy),
                                                       ground.pixel(x + dx, y + dy)) > 8;
                        if (!inside)
                            continue;
                        ++shown;
                        if (channelsApart(located.pixel(x, y), ground.pixel(x, y)) > 2)
                            continue;
                        ++here;
                        if (first.isEmpty())
                            first = QStringLiteral("(%1, %2), %3").arg(x).arg(y).arg(name);
                    }
                const QString file = dir + QStringLiteral("/%1-%2-%3")
                                               .arg(QLatin1String(target.file))
                                               .arg(range)
                                               .arg(look == 0   ? QStringLiteral("down")
                                                    : look == 1 ? QStringLiteral("toward")
                                                                : QStringLiteral("away"));
                ground.save(file + QStringLiteral("-ground.png"));
                triangles.save(file + QStringLiteral("-triangles.png"));
                located.save(file + QStringLiteral("-located.png"));
                qInfo("%s: %d px inside the mesh, %d past it, %d show the bare ground",
                      qPrintable(name), shown, outside, here);
                mesh += shown;
                beyond += outside;
                holes += here;
            }
    }
    QVERIFY2(mesh > 100000, "the mesh hardly shows: the views test nothing");
    QVERIFY2(beyond > 10000, "the ground past the rim hardly shows: the views test nothing");
    QVERIFY2(holes == 0, qPrintable(QStringLiteral("%1 pixels inside the mesh show the bare "
                                                   "ground, the first %2")
                                        .arg(holes)
                                        .arg(first)));
    QVERIFY2(walled, "a locator draw drew no wall or still drew the old skirt");
}

void TestSceneMeshBed::theWallsLookLikeTheSkirt_data()
{
    QTest::addColumn<int>("ground");
    QTest::newRow("the plane") << 0;
    QTest::newRow("the plane, rim cells selected and coupled") << 1;
    QTest::newRow("the mesh-bed Ground") << 2;
}

void TestSceneMeshBed::theWallsLookLikeTheSkirt()
{
    // Rim walls (G-D2b R, 2026-12-16): at the bed the locator draws its own walls along the rim
    // in place of the old skirt, painted by the skirt's rule: the cell's color lit on the wall's
    // normal, the coupled and selected fills, no edges, fields or ring; on the mesh-bed Ground,
    // ground (the decal's). The harness's 600 m of 5 m quads on 2 m bumps (several leaves), each
    // cell its own color, no edges; the overview, then an oblique and a street view from outside
    // the mesh at its highest rim vertex, walls on against walls off (the old skirt): within 2/255
    // outside a pixel of the rim's lines (where the mesh or the skirt starts in the old picture: a
    // top moves by up to millimeters); next to a color change in the old picture (a cell's border)
    // a pixel may take a neighbor's color.
    QFETCH(int, ground);
    Scene scene;
    scene.quads = true;
    scene.quadsAcross = 120;
    scene.quadsBedRelief = 2.0;
    scene.plane = ground != 2;
    scene.meshBed = ground == 2;
    scene.placement = MeshPlacement::AtBed;
    OPEN_OR_END(scene);
    auto colors = std::make_shared<MeshColorsSnapshot>(*scene.colors);
    for (std::size_t c = 0; c < colors->colors.size(); ++c)
        colors->colors[c] =
            qRgba(60 + int(c * 37 % 160), 60 + int(c * 91 % 160), 60 + int(c * 53 % 160), 255);
    colors->edgeWidth = 0.0;
    colors->edgeColor = QColor();
    colors->revision += 1000;
    scene.colors = colors;
    if (ground == 1) {
        // The rim cells (a located triangle's mesh edge no other has), every other one selected,
        // every third coupled (filled 255, 140, 0 at alpha 90).
        const std::map<std::pair<int, int>, int> uses =
            meshEdgeUses(scene.topology, *scene.locator);
        std::set<int> rimCells;
        for (std::size_t j = 0; j < scene.locator->records(); ++j) {
            const quint32 t = scene.locator->topologyTriangle(j);
            const std::array<int, 3> &tri = scene.topology.triangles[t];
            for (int k = 0; k < 3; ++k) {
                const auto it = uses.find(
                    {std::min(tri[std::size_t((k + 1) % 3)], tri[std::size_t((k + 2) % 3)]),
                     std::max(tri[std::size_t((k + 1) % 3)], tri[std::size_t((k + 2) % 3)])});
                if (it != uses.end() && it->second == 1)
                    rimCells.insert(scene.topology.triangleCell[t]);
            }
        }
        auto selection = std::make_shared<MeshSelectionSnapshot>(*scene.selection);
        const int cells = scene.loaded.results->cellCount();
        selection->cellCount = cells;
        selection->flags.assign(std::size_t(cells), 0);
        selection->selectedCount = 0;
        selection->coupledCells = 0;
        selection->coupledFill = 255u | (140u << 8) | (90u << 24);
        int n = 0;
        for (const int c : rimCells) {
            if (n % 2 == 0) {
                selection->flags[std::size_t(c)] |= 1;
                ++selection->selectedCount;
            }
            if (n % 3 == 0) {
                selection->flags[std::size_t(c)] |= 2;
                ++selection->coupledCells;
            }
            ++n;
        }
        selection->revision += 1000;
        scene.selection = selection;
        QVERIFY2(selection->selectedCount > 10 && selection->coupledCells > 10, "few rim cells");
    }
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/walls-skirt-") +
                        QString::fromLatin1(QTest::currentDataTag())
                            .replace(QLatin1Char(' '), QLatin1Char('_'))
                            .remove(QLatin1Char(','));
    QDir().mkpath(dir);
    // Walls off with the skirt taken away: where the skirt shows.
    auto noSkirt = std::make_shared<MeshSnapshot>(*scene.bare);
    noSkirt->skirt.clear();
    noSkirt->revision += 1000;
    const std::shared_ptr<const MeshSnapshot> kept = scene.bare;
    // The views over the rim: the overview, then an oblique and a street view from outside the
    // mesh at the rim vertex whose bed stands highest (its wall the tallest), looking in toward
    // the mesh's middle (the harness's corner lies a fifth of the way in, where no wall shows).
    const MeshTopology &topology = scene.topology;
    const MeshLocatorSnapshot &locator = *scene.locator;
    std::vector<char> onRim(std::size_t(topology.scene.size()), 0);
    for (const auto &[edge, count] : meshEdgeUses(topology, locator))
        if (count == 1)
            onRim[std::size_t(edge.first)] = onRim[std::size_t(edge.second)] = 1;
    double highest = -std::numeric_limits<double>::max();
    Vec3d rim;
    QPointF rimScene;
    for (const MeshLocatorLeaf &leaf : locator.leaves)
        for (quint32 k = 0; k < leaf.vertexCount; ++k) {
            const auto v = std::size_t(locator.leafTables[std::size_t(leaf.firstVertexId) + k]);
            float own = 0.0f;
            std::memcpy(&own, &locator.leafTables[std::size_t(leaf.firstHeight) + k], sizeof own);
            const double bed = leaf.midHeight + double(own);
            const QPointF q = topology.scene[qsizetype(v)];
            Vec3d at;
            if (onRim[v] && bed > highest && scene.frame->canvasToWorld(q.x(), -q.y(), bed, at)) {
                highest = bed;
                rim = at;
                rimScene = q;
            }
        }
    QVERIFY2(highest > -std::numeric_limits<double>::max(), "no rim vertex placed");
    const double toward = qRadiansToDegrees(
        std::atan2(locator.originX - rimScene.x(), rimScene.y() - locator.originY));
    const struct {
        const char *name;
        Vec3d target;
        double range;
        double heading;
        double tilt;
    } views[] = {{"overview", scene.center, 0.7 * scene.diagonal, 7.0, 8.0},
                 {"oblique", rim, 60.0, toward, 70.0},
                 {"street", rim, 8.0, toward, 75.0}};
    for (const auto &view : views) {
        scene.camera.setMode(Mode::Perspective);
        scene.camera.lookAt(view.target, view.range, view.heading, view.tilt);
        const GlobeRenderer::FrameInput input = scene.frameInput();
        QImage bare;
        QImage on;
        QImage off;
        QImage without;
        MeshPass::Stats onStats;
        MeshPass::Stats offStats;
        QVERIFY(scene.draw(input, 0, &bare, nullptr));
        scene.rimWalls = true;
        QVERIFY(scene.draw(input, 3, &on, &onStats));
        scene.rimWalls = false;
        QVERIFY(scene.draw(input, 3, &off, &offStats));
        scene.bare = noSkirt;
        QVERIFY(scene.draw(input, 3, &without, nullptr));
        scene.bare = kept;
        scene.rimWalls.reset();
        const QString file = dir + QLatin1Char('/') + QLatin1String(view.name);
        bare.save(file + QStringLiteral("-ground.png"));
        on.save(file + QStringLiteral("-walls.png"));
        off.save(file + QStringLiteral("-skirt.png"));
        without.save(file + QStringLiteral("-neither.png"));
        // The rim's lines: where the old picture's mesh (off from the bare ground) or skirt (off
        // from the picture without it) starts or ends, a pixel each side.
        const int w = off.width();
        const int h = off.height();
        std::vector<char> isMesh(std::size_t(w) * std::size_t(h), 0);
        std::vector<char> isSkirt(std::size_t(w) * std::size_t(h), 0);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const auto i = std::size_t(y) * std::size_t(w) + std::size_t(x);
                isMesh[i] = channelsApart(off.pixel(x, y), bare.pixel(x, y)) > 2;
                isSkirt[i] = channelsApart(off.pixel(x, y), without.pixel(x, y)) > 2;
            }
        int worst = 0;
        int over = 0;
        int skirtPixels = 0;
        QPoint worstAt;
        for (int y = 1; y + 1 < h; ++y)
            for (int x = 1; x + 1 < w; ++x) {
                const auto i = std::size_t(y) * std::size_t(w) + std::size_t(x);
                skirtPixels += isSkirt[i] ? 1 : 0;
                bool line = false;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const auto j = std::size_t(y + dy) * std::size_t(w) + std::size_t(x + dx);
                        line = line || isMesh[j] != isMesh[i] || isSkirt[j] != isSkirt[i];
                    }
                if (line)
                    continue;
                int d = channelsApart(on.pixel(x, y), off.pixel(x, y));
                // Next to a color change in the old picture (a cell's border; on the wall where
                // a top moves by millimeters) a pixel may take its neighbor's color.
                bool edge = false;
                int near = d;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        edge =
                            edge || channelsApart(off.pixel(x + dx, y + dy), off.pixel(x, y)) > 2;
                        near = std::min(near,
                                        channelsApart(on.pixel(x, y), off.pixel(x + dx, y + dy)));
                    }
                if (edge)
                    d = near;
                over += d > 2 ? 1 : 0;
                if (d > worst) {
                    worst = d;
                    worstAt = QPoint(x, y);
                }
            }
        qInfo("%s: the skirt shows on %d px; off the rim's lines walls and skirt differ by over "
              "2/255 on %d px, at most %d/255 at (%d, %d)",
              view.name, skirtPixels, over, worst, worstAt.x(), worstAt.y());
        // Under the mesh-bed Ground skirt and walls are ground, the color of the ground they
        // stand on: no picture tells where they stand (the plane rows' same views show it).
        if (std::strcmp(view.name, "overview") != 0 && ground != 2)
            QVERIFY2(skirtPixels > 300, qPrintable(QStringLiteral("%1: the skirt hardly shows: the "
                                                                  "view tests nothing")
                                                       .arg(QLatin1String(view.name))));
        QVERIFY2(worst <= 2, qPrintable(QStringLiteral("%1: walls and skirt differ by %2/255 at "
                                                       "(%3, %4), %5 px over 2/255")
                                            .arg(QLatin1String(view.name))
                                            .arg(worst)
                                            .arg(worstAt.x())
                                            .arg(worstAt.y())
                                            .arg(over)));
        QVERIFY2(onStats.wallLeaves > 0 && !onStats.skirtDrawn,
                 "with the walls on the locator drew no wall or still drew the old skirt");
        QVERIFY2(offStats.wallLeaves == 0 && offStats.skirtDrawn,
                 "with the walls off the locator drew walls or no skirt");
    }
}

void TestSceneMeshBed::bedScale()
{
    // Scalability S4: the mesh at its bed at scale as the view builds and draws it after S4a:
    // the bare geometry (GUI thread), the topology copy (GUI), the locator with its heights (the
    // worker's), the bands, the colors; then the frames at three views and along an orbit under
    // the plane Ground, and the same views on the mesh-bed Ground (the ground decal on). The S0
    // bed rows (the per-triangle path) are the comparison.
    const QString h5 = qEnvironmentVariable("GLOBE_MESH_H5");
    if (h5.isEmpty())
        QSKIP("Set GLOBE_MESH_H5 to a 2D results file (tests/tools/make_synthetic_2d_project.py).");
    const QString inp = modelFor(h5);
    QVERIFY2(QFileInfo::exists(inp), qPrintable(QStringLiteral("no model at %1").arg(inp)));
    Device device = openDevice(QRhi::EnableTimestamps);
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    QRhi &rhi = *device.rhi;
    const QSize size = frameSize();
    QJsonObject report;
    report.insert(QStringLiteral("h5"), h5);
    report.insert(QStringLiteral("backend"), QString::fromUtf8(rhi.backendName()));
    report.insert(QStringLiteral("adapter"), QString::fromUtf8(rhi.driverInfo().deviceName));
    report.insert(QStringLiteral("frameWidth"), size.width());
    report.insert(QStringLiteral("frameHeight"), size.height());

    const qint64 footprintStart = footprintBytes();
    QElapsedTimer clock;
    clock.start();
    Loaded loaded;
    QString error;
    QVERIFY2(loaded.open(inp, h5, &error), qPrintable(error));
    report.insert(QStringLiteral("loadMs"), msSince(clock));
    report.insert(QStringLiteral("loadFootprintMiB"), mib(footprintBytes() - footprintStart));
    SWMM2DResultsLayer *results = loaded.results;
    report.insert(QStringLiteral("cells"), results->cellCount());
    GeoFrame frame(loaded.window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());

    // The plane Ground (no terrain), the mesh at its bed: GlobeView::rebuildMesh builds the
    // geometry bare on the GUI thread.
    HeightField relief;
    relief.setMeshPlacement(MeshPlacement::AtBed);
    LayerMeshBed bedProvider;
    bedProvider.setResults(results, &frame);
    const qint64 footprintLoaded = footprintBytes();
    // S5a (2026-12-12): the topology read once (its edges indexed with it), the bare geometry
    // and the locator (with the bed heights, S4a; on the worker) both built from it, as
    // GlobeView::rebuildMesh does. Before S5a bareSnapshotMs held a topology read of its own.
    clock.restart();
    const MeshTopology topology = meshTopology(*results);
    const double topologyMs = msSince(clock);
    report.insert(QStringLiteral("topologyCopyMs"), topologyMs);
    // S5b: the layer's arrays alone, as a hand-out to a worker would copy them on the GUI thread
    // (the scene vertices are an implicitly shared QVector: no copy).
    clock.restart();
    {
        const std::vector<double> bed = results->vertexBedElevations();
        const std::vector<std::array<int, 3>> triangles = results->triVertexIndices();
        const std::vector<int> triangleCell = results->triCellMap();
        const std::vector<int> cellTriangle0 = results->cellTriRange();
        const std::vector<std::array<int, 4>> cells = results->cellVertexIndices();
        report.insert(QStringLiteral("arraysCopied"),
                      qint64(bed.size() + triangles.size() + triangleCell.size() +
                             cellTriangle0.size() + cells.size()));
    }
    report.insert(QStringLiteral("arraysCopyMs"), msSince(clock));
    clock.restart();
    const std::shared_ptr<const MeshSnapshot> bare =
        buildMeshSnapshot(topology, frame, &relief, MeshGroundGeometry::Locator);
    const double bareMs = msSince(clock);
    report.insert(QStringLiteral("bareSnapshotMs"), bareMs);
    QVERIFY(bare && !bare->onGround && bare->ownDepth && bare->chunks.empty());
    report.insert(QStringLiteral("skirtTriangles"), qint64(bare->skirt.size()));
    clock.restart();
    const std::shared_ptr<const MeshLocatorSnapshot> locator =
        buildMeshLocator(topology, frame, &relief);
    const double locatorMs = msSince(clock);
    report.insert(QStringLiteral("locatorBuildMs"), locatorMs);
    QVERIFY(locator);
    report.insert(QStringLiteral("locatorLeaves"), qint64(locator->leaves.size()));
    report.insert(QStringLiteral("locatorTableMiB"), mib(qint64(locator->gpuBytes())));
    clock.restart();
    const std::shared_ptr<const MeshLocatorBands> bands = buildMeshLocatorBands(*locator, relief);
    const double bandsMs = msSince(clock);
    report.insert(QStringLiteral("bandsBuildMs"), bandsMs);
    QVERIFY(bands);
    clock.restart();
    const std::shared_ptr<const MeshColorsSnapshot> colors =
        buildMeshColors(*results, nullptr, bare.get(), true);
    const double colorsMs = msSince(clock);
    report.insert(QStringLiteral("colorsMs"), colorsMs);
    clock.restart();
    const std::shared_ptr<const MeshFieldsSnapshot> fields = buildMeshFields(*results);
    const double fieldsMs = msSince(clock);
    report.insert(QStringLiteral("fieldsMs"), fieldsMs);
    // S5b: the fields as the view builds them with the values on the GPU (S3), when the layer
    // has them.
    report.insert(QStringLiteral("fastSurfaceValues"), results->fastSurfaceValues() != nullptr);
    clock.restart();
    const std::shared_ptr<const MeshFieldsSnapshot> fieldsOnGpu = buildMeshFields(*results, true);
    report.insert(QStringLiteral("fieldsOnGpuMs"), msSince(clock));
    clock.restart();
    const std::shared_ptr<const MeshSelectionSnapshot> selection =
        buildMeshSelection(*results, nullptr, bare.get(), &frame, &relief);
    const double selectionMs = msSince(clock);
    report.insert(QStringLiteral("selectionMs"), selectionMs);
    QVERIFY(colors);
    report.insert(QStringLiteral("filledCells"), filledCells(*colors));
    report.insert(QStringLiteral("buildsFootprintMiB"), mib(footprintBytes() - footprintLoaded));
    const double guiMs = bareMs + topologyMs + bandsMs + colorsMs + fieldsMs + selectionMs;
    report.insert(QStringLiteral("guiBuildMs"), guiMs);
    qInfo("builds: bare %.0f ms, topology %.0f, locator %.0f (worker), bands %.0f, colors %.0f, "
          "fields %.0f, selection %.0f; GUI %.0f ms",
          bareMs, topologyMs, locatorMs, bandsMs, colorsMs, fieldsMs, selectionMs, guiMs);

    Target target(rhi, size);
    QVERIFY(target.ok);
    const MapExtent extent = loaded.window->canvas()->layerExtentInCanvasCRS(results);
    QVERIFY(extent.isValid());
    const double cx = 0.5 * (extent.xMin() + extent.xMax());
    const double cy = 0.5 * (extent.yMin() + extent.yMax());
    const double diagonal =
        std::hypot(extent.xMax() - extent.xMin(), extent.yMax() - extent.yMin());
    // The cameras' targets on the bed.
    const auto onBed = [&](double x, double y, Vec3d &world) {
        double lon = 0.0;
        double lat = 0.0;
        if (!frame.canvasToGeodetic(x, y, lon, lat))
            return false;
        const std::optional<double> bed = bedProvider.bedAt(lon, lat);
        return frame.canvasToWorld(x, y, relief.relief(bed.value_or(bedProvider.maxBed())), world);
    };
    Vec3d center;
    Vec3d corner;
    QVERIFY(onBed(cx, cy, center));
    QVERIFY(onBed(extent.xMin() + 40.0, extent.yMin() + 40.0, corner));
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize(size);
    const QString dir = qEnvironmentVariable("GLOBE_SCALE_OUT", QStringLiteral(SCENE_TEST_OUTPUT));
    QDir().mkpath(dir);
    const QString name = QFileInfo(QFileInfo(h5).path()).fileName();
    const QString label = QStringLiteral("%1-%2x%3").arg(name).arg(size.width()).arg(size.height());

    GlobeRenderer renderer;
    MeshPass *located = nullptr;
    {
        auto owned = std::make_unique<MeshPass>();
        located = owned.get();
        renderer.addPass(std::move(owned));
        located->setMesh(bare);
        located->setLocator(locator);
        located->setLocatorBands(bands);
        located->setColors(colors);
        located->setFields(fields);
        located->setEdgeStyle(colors->edgeWidth, colors->edgeColor);
        located->setSelection(selection);
    }
    const auto release = qScopeGuard([&] { renderer.release(); });
    bool meshBedGround = false;
    const auto frameInput = [&] {
        GlobeRenderer::FrameInput input = inputFor(camera);
        if (meshBedGround) {
            input.meshBedGround = true;
            input.meshBedTop = relief.relief(bedProvider.maxBed());
        }
        return input;
    };
    const auto view = [&](QJsonObject &into, const char *which) {
        const GlobeRenderer::FrameInput input = frameInput();
        const double first = target.frame(renderer, input);
        QVERIFY(first >= 0.0);
        QVERIFY2(located->stats().bed && located->stats().locator,
                 "the pass did not draw the bed through the locator");
        for (int i = 0; i < 60 && renderer.stats().pending; ++i)
            QVERIFY(target.frame(renderer, input) >= 0.0);
        constexpr int kFrames = 20;
        std::vector<double> wall, gpu, record;
        QImage picture;
        for (int i = 0; i < kFrames; ++i) {
            const double ms = target.frame(renderer, input, i == kFrames - 1 ? &picture : nullptr);
            QVERIFY(ms >= 0.0);
            wall.push_back(ms);
            gpu.push_back(renderer.stats().gpuMs);
            record.push_back(renderer.stats().recordMs);
        }
        picture.save(dir + QStringLiteral("/bed-%1-%2%3.png")
                               .arg(label, QLatin1String(which),
                                    meshBedGround ? QStringLiteral("-meshBedGround") : QString()));
        const MeshPass::Stats &s = located->stats();
        QJsonObject out;
        out.insert(QStringLiteral("firstFrameMs"), first);
        out.insert(QStringLiteral("wallMedianMs"), median(wall));
        out.insert(QStringLiteral("wallMaxMs"), *std::max_element(wall.begin(), wall.end()));
        out.insert(QStringLiteral("gpuMedianMs"), median(gpu));
        out.insert(QStringLiteral("recordMedianMs"), median(record));
        out.insert(QStringLiteral("leaves"), s.leaves);
        out.insert(QStringLiteral("draws"), s.draws);
        out.insert(QStringLiteral("trianglesSubmitted"), qint64(s.trianglesSubmitted));
        out.insert(QStringLiteral("skirtTriangles"), s.skirtTriangles);
        out.insert(QStringLiteral("visibility"), s.visibility); // lever B: which way it painted
        out.insert(QStringLiteral("passOwnedMiB"), mib(s.ownedBytes));
        QJsonObject parts; // quads memory: where passOwnedMiB goes
        for (const auto &[name, bytes] : located->ownedBytesByPart())
            parts.insert(QLatin1String(name), mib(bytes));
        out.insert(QStringLiteral("passOwnedPartsMiB"), parts);
        out.insert(QStringLiteral("eyeAltitudeM"), camera.eyeAltitude());
        into.insert(QLatin1String(which), out);
        qInfo("%s%s: first %.1f ms, then %.1f ms (max %.1f, gpu %.1f, record %.1f), %d leaves, "
              "%d draws, %lld triangles, %.0f MiB",
              which, meshBedGround ? " on the mesh-bed Ground" : "", first, median(wall),
              *std::max_element(wall.begin(), wall.end()), median(gpu), median(record), s.leaves,
              s.draws, static_cast<long long>(s.trianglesSubmitted), mib(s.ownedBytes));
    };
    const auto save = [&] {
        QFile file(dir + QStringLiteral("/bed-%1.json").arg(label));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return false;
        file.write(QJsonDocument(report).toJson(QJsonDocument::Indented));
        return true;
    };
    const auto views = [&](QJsonObject &into) {
        camera.setMode(Mode::Plan);
        camera.lookAt(center, 0.7 * diagonal, 0.0, 0.0);
        view(into, "overview");
        if (QTest::currentTestFailed())
            return;
        camera.setMode(Mode::Perspective);
        camera.lookAt(corner, 60.0, 35.0, 70.0);
        view(into, "street");
        if (QTest::currentTestFailed())
            return;
        camera.lookAt(center, 0.25 * diagonal, 45.0, 60.0);
        view(into, "orbit");
        if (QTest::currentTestFailed())
            return;
        // The orbit as navigation: 24 headings, every frame a camera move.
        std::vector<double> wall;
        for (int i = 0; i <= 24; ++i) {
            camera.lookAt(center, 0.25 * diagonal, 15.0 * i, 60.0);
            const double ms = target.frame(renderer, frameInput());
            QVERIFY(ms >= 0.0);
            wall.push_back(ms);
        }
        into.insert(QStringLiteral("orbitMedianMs"), median(wall));
        qInfo("orbit%s: %.1f ms a frame", meshBedGround ? " on the mesh-bed Ground" : "",
              median(wall));
    };
    // (a) Under the plane.
    views(report);
    if (QTest::currentTestFailed())
        return;
    const double firstFrameMs = report.value(QStringLiteral("overview"))
                                    .toObject()
                                    .value(QStringLiteral("firstFrameMs"))
                                    .toDouble();
    report.insert(QStringLiteral("firstDisplayMs"), guiMs + locatorMs + firstFrameMs);
    QVERIFY(save());
    // (b) On the mesh-bed Ground: the bed is ground (the ground decal paints it; the same
    // geometry and locator: at its bed the mesh builds the same under either Ground).
    meshBedGround = true;
    QJsonObject onBedGround;
    views(onBedGround);
    if (QTest::currentTestFailed())
        return;
    report.insert(QStringLiteral("meshBedGround"), onBedGround);
    report.insert(QStringLiteral("framesFootprintMiB"), mib(footprintBytes() - footprintStart));
    QVERIFY(save());
}

QTEST_MAIN(TestSceneMeshBed)
void TestSceneMeshBed::firstDisplayInTheView()
{
    // S5b (2026-12-12), a measurement: what the 3D view's first display of a large mesh at its
    // bed costs the GUI thread, once the layer has loaded on the 2D Canvas (its load is the
    // layer's). A 1 ms timer on the GUI thread records the longest gap between its ticks (the
    // longest block) from just before the switch to the 3D Scene until the geometry, its colors
    // and its locator are there, and the time to each. Offscreen the view draws no frame: the
    // first frame's uploads are bedScale's.
    const QString h5 = qEnvironmentVariable("GLOBE_MESH_H5");
    if (h5.isEmpty())
        QSKIP("Set GLOBE_MESH_H5 to a 2D results file (tests/tools/make_synthetic_2d_project.py).");
    const QString inp = modelFor(h5);
    QVERIFY2(QFileInfo::exists(inp), qPrintable(QStringLiteral("no model at %1").arg(inp)));
    Loaded loaded;
    QString error;
    // S5e E3: the layer fits its frames off the GUI thread, as the app's does.
    QVERIFY2(loaded.open(inp, h5, &error, true), qPrintable(error));
    QVERIFY(loaded.window->mapRenderer() == SWMMVisProjectWindow::MapRenderer::Canvas2D);
    QElapsedTimer clock;
    clock.start();
    double last = 0.0;
    double longest = 0.0;
    double longestAt = 0.0;
    QTimer probe;
    probe.setTimerType(Qt::PreciseTimer);
    probe.setInterval(1);
    connect(&probe, &QTimer::timeout, this, [&] {
        const double now = msSince(clock);
        if (now - last > longest) {
            longest = now - last;
            longestAt = last;
        }
        last = now;
    });
    probe.start();
    QEventLoop settle;
    QTimer::singleShot(200, &settle, &QEventLoop::quit);
    settle.exec();
    const double idleLongest = longest; // the probe's own floor with nothing to do
    longest = 0.0;
    // S5e E3: which surface the 2D layer shows (fast, regional or neither) at the switch and when
    // the geometry lands decides whether the fields read the values on the GPU or the corners.
    const auto regime = [&] {
        QJsonObject at;
        at.insert(QStringLiteral("fast"), loaded.results->fastSurfacePublished());
        at.insert(QStringLiteral("fastValues"), loaded.results->fastSurfaceValues() != nullptr);
        at.insert(QStringLiteral("regional"), loaded.results->regionalHydraulicsPublished());
        at.insert(QStringLiteral("regionCells"),
                  qint64(loaded.results->hydraulicRegionCellCount()));
        at.insert(QStringLiteral("deferred"), loaded.results->sceneTriangleDepthsDeferred());
        return at;
    };
    const QJsonObject regimeAtSwitch = regime();
    QJsonObject regimeAtGeometry;
    const double switchAt = msSince(clock);
    loaded.window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
    const double switchMs = msSince(clock) - switchAt;
    GlobeView *globe = loaded.window->globeView();
    QVERIFY(globe);
    double geometryMs = -1.0;
    double colorsMs = -1.0;
    double locatorMs = -1.0;
    QEventLoop loop;
    QTimer check;
    check.setInterval(2);
    connect(&check, &QTimer::timeout, this, [&] {
        const double now = msSince(clock) - switchAt;
        if (geometryMs < 0.0 && globe->mesh()) {
            geometryMs = now;
            regimeAtGeometry = regime();
        }
        if (colorsMs < 0.0 && globe->mesh() && globe->meshColors())
            colorsMs = now;
        if (locatorMs < 0.0 && globe->meshLocator())
            locatorMs = now;
        if (geometryMs >= 0.0 && colorsMs >= 0.0 && locatorMs >= 0.0)
            loop.quit();
    });
    check.start();
    QTimer::singleShot(600000, &loop, &QEventLoop::quit);
    loop.exec();
    probe.stop();
    check.stop();
    QJsonObject report;
    report.insert(QStringLiteral("h5"), h5);
    report.insert(QStringLiteral("cells"), loaded.results->cellCount());
    report.insert(QStringLiteral("idleLongestMs"), idleLongest);
    report.insert(QStringLiteral("switchMs"), switchMs);
    report.insert(QStringLiteral("longestGuiBlockMs"), longest);
    report.insert(QStringLiteral("longestGuiBlockStartMs"), longestAt - switchAt);
    report.insert(QStringLiteral("geometryMs"), geometryMs);
    report.insert(QStringLiteral("colorsMs"), colorsMs);
    report.insert(QStringLiteral("locatorMs"), locatorMs);
    report.insert(QStringLiteral("geometryBuilds"), qint64(globe->meshGeometryBuilds()));
    report.insert(QStringLiteral("locatorBuilds"), qint64(globe->meshLocatorBuilds()));
    report.insert(QStringLiteral("bare"), globe->mesh() && globe->mesh()->ownDepth);
    report.insert(QStringLiteral("regimeAtSwitch"), regimeAtSwitch);
    report.insert(QStringLiteral("regimeAtGeometry"), regimeAtGeometry);
    report.insert(QStringLiteral("regimeAtEnd"), regime());
    qInfo().noquote() << QJsonDocument(report).toJson(QJsonDocument::Compact);
    const QString dir = qEnvironmentVariable("GLOBE_SCALE_OUT", QStringLiteral(SCENE_TEST_OUTPUT));
    QFile file(dir + QStringLiteral("/first-display-%1.json").arg(QFileInfo(h5).dir().dirName()));
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        file.write(QJsonDocument(report).toJson(QJsonDocument::Indented));
    QVERIFY2(geometryMs >= 0.0 && colorsMs >= 0.0 && locatorMs >= 0.0,
             "the first display did not complete within 600 s");
}

void TestSceneMeshBed::theTablesUploadFromTheLocator()
{
    // Long frames (2026-12-19): the locator's tables go to their textures from the snapshot's
    // own memory, row-aligned pieces of each table, with nothing copied by the pass (at 10M
    // quads it copied ~849 MiB into padded buffers on the GUI thread, most of a 1.5 s frame).
    // Every texel arrives as before: each table, then (the vertices) the seam points and the
    // walls' feet, then zeros to the end of the last row.
    Scene scene;
    scene.quads = true;
    scene.quadsAcross = 70;
    scene.quadsStep = 30.0;
    scene.quadsBedRelief = 2.0;
    scene.plane = true;
    scene.placement = MeshPlacement::AtBed;
    OPEN_OR_END(scene);
    const MeshLocatorSnapshot &locator = *scene.locator;
    constexpr std::size_t kWidth = std::size_t(MeshPass::kLocatorTableWidth);
    QVERIFY2(!locator.seamPoints.empty() && !locator.wallFeet.empty(),
             "no seam points or walls' feet: the tails are not tested");
    QVERIFY2((locator.leafVertexXY.size() / 4) % kWidth != 0,
             "the seam points start a row: the piece within a row is not tested");

    GlobeRenderer renderer;
    auto owned = std::make_unique<MeshPass>();
    MeshPass *mesh = owned.get();
    renderer.addPass(std::move(owned));
    scene.configure(*mesh, 3); // the bare geometry and the locator, at the bed
    QVERIFY(scene.target->frame(renderer, scene.frameInput()) >= 0.0);
    const MeshPass::Stats stats = mesh->stats();
    QVERIFY2(stats.locator && stats.uploadedLocator, "the first frame did not write the tables");

    // What a texture must hold: the pieces one after another, zeros to the end of the row.
    const auto expected = [&](std::size_t texelBytes,
                              std::initializer_list<std::pair<const void *, std::size_t>> pieces) {
        std::size_t bytes = 0;
        for (const auto &piece : pieces)
            bytes += piece.second;
        const std::size_t texels = bytes / texelBytes;
        const std::size_t rows = std::max<std::size_t>(1, (texels + kWidth - 1) / kWidth);
        QByteArray want(qsizetype(rows * kWidth * texelBytes), '\0');
        std::size_t at = 0;
        for (const auto &piece : pieces) {
            std::memcpy(want.data() + at, piece.first, piece.second);
            at += piece.second;
        }
        return want;
    };
    QRhi &rhi = *scene.device.rhi;
    const auto readBack = [&](QRhiTexture *texture) {
        QRhiReadbackResult result;
        QRhiCommandBuffer *commands = nullptr;
        if (!texture || rhi.beginOffscreenFrame(&commands) != QRhi::FrameOpSuccess)
            return QByteArray();
        QRhiResourceUpdateBatch *batch = rhi.nextResourceUpdateBatch();
        batch->readBackTexture(QRhiReadbackDescription(texture), &result);
        commands->resourceUpdate(batch);
        rhi.endOffscreenFrame();
        return result.data;
    };
    const auto bytesOf = [](const auto &v) {
        return std::pair<const void *, std::size_t>(v.data(), v.size() * sizeof(v[0]));
    };
    const struct {
        const char *name;
        MeshPass::LocatorTable table;
        QByteArray want;
    } textures[] = {
        {"vertices", MeshPass::LocatorTable::Vertices,
         expected(16, {bytesOf(locator.leafVertexXY), bytesOf(locator.seamPoints),
                       bytesOf(locator.wallFeet)})},
        {"triangles", MeshPass::LocatorTable::Triangles,
         expected(16, {bytesOf(locator.triangleWords)})},
        {"bins", MeshPass::LocatorTable::Bins, expected(8, {bytesOf(locator.bins)})},
        {"candidates", MeshPass::LocatorTable::Candidates,
         expected(4, {bytesOf(locator.candidates)})},
        {"tables", MeshPass::LocatorTable::Tables, expected(4, {bytesOf(locator.leafTables)})},
    };
    for (const auto &texture : textures) {
        const QByteArray got = readBack(mesh->locatorTableForTests(texture.table));
        QVERIFY2(got.size() == texture.want.size(),
                 qPrintable(QStringLiteral("%1: %2 bytes read back, want %3")
                                .arg(QLatin1String(texture.name))
                                .arg(got.size())
                                .arg(texture.want.size())));
        const auto differs = std::mismatch(got.cbegin(), got.cend(), texture.want.cbegin());
        QVERIFY2(differs.first == got.cend(),
                 qPrintable(QStringLiteral("%1: the first difference at byte %2")
                                .arg(QLatin1String(texture.name))
                                .arg(differs.first - got.cbegin())));
    }
    // And the pass copied none of it.
    QVERIFY2(stats.stagedBytes == 0,
             qPrintable(QStringLiteral("the pass copied %1 bytes to upload the tables")
                            .arg(stats.stagedBytes)));
    renderer.release();
}

void TestSceneMeshBed::theTablesUploadOverFrames()
{
    // Long frames Step 2 (2026-12-20): a locator's tables go up over frames, at most the upload
    // budget a frame (whole rows, one at least), and the locator draws only once every table is
    // whole: until then the pass draws what it draws with no locator. A newer locator arriving
    // part way starts over and is what ends up. At 10M quads the ~849 MiB went up in one frame
    // (580 ms after Step 1).
    Scene scene;
    scene.quads = true;
    scene.quadsAcross = 70;
    scene.quadsStep = 30.0;
    scene.quadsBedRelief = 2.0;
    scene.plane = true;
    scene.placement = MeshPlacement::AtBed;
    OPEN_OR_END(scene);
    // A newer locator of the same cells, its vertices elsewhere.
    Scene moved;
    moved.quads = true;
    moved.quadsAcross = 70;
    moved.quadsStep = 31.0;
    moved.quadsBedRelief = 2.0;
    moved.plane = true;
    moved.placement = MeshPlacement::AtBed;
    OPEN_OR_END(moved);
    QCOMPARE(moved.locator->cellCount, scene.locator->cellCount);
    QCOMPARE(moved.locator->triangles, scene.locator->triangles);
    // The overview: the whole mesh in the picture.
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    const GlobeRenderer::FrameInput input = scene.frameInput();

    // The references: no locator, and the locator whole in one frame (the default budget).
    QImage none, whole;
    QVERIFY(scene.draw(input, 4, &none, nullptr));
    QVERIFY(scene.draw(input, 3, &whole, nullptr));
    QVERIFY2(differing(whole, none, 8) > 1000, "the locator adds nothing to the picture");

    QRhi &rhi = *scene.device.rhi;
    const auto readBack = [&](QRhiTexture *texture) {
        QRhiReadbackResult result;
        QRhiCommandBuffer *commands = nullptr;
        if (!texture || rhi.beginOffscreenFrame(&commands) != QRhi::FrameOpSuccess)
            return QByteArray();
        QRhiResourceUpdateBatch *batch = rhi.nextResourceUpdateBatch();
        batch->readBackTexture(QRhiReadbackDescription(texture), &result);
        commands->resourceUpdate(batch);
        rhi.endOffscreenFrame();
        return result.data;
    };
    const auto tablesOf = [&](const MeshPass &pass) {
        std::vector<QByteArray> tables;
        for (const MeshPass::LocatorTable table :
             {MeshPass::LocatorTable::Vertices, MeshPass::LocatorTable::Triangles,
              MeshPass::LocatorTable::Bins, MeshPass::LocatorTable::Candidates,
              MeshPass::LocatorTable::Tables})
            tables.push_back(readBack(pass.locatorTableForTests(table)));
        return tables;
    };
    // A locator's tables as one frame writes them (theTablesUploadFromTheLocator checks those).
    const auto inOneFrame = [&](const Scene &from) {
        GlobeRenderer renderer;
        renderer.setHeightProvider(scene.provider());
        auto owned = std::make_unique<MeshPass>();
        MeshPass *mesh = owned.get();
        renderer.addPass(std::move(owned));
        scene.configure(*mesh, 3);
        mesh->setLocator(from.locator);
        std::vector<QByteArray> tables;
        if (scene.target->frame(renderer, input) >= 0.0 && !mesh->stats().uploadsPending)
            tables = tablesOf(*mesh);
        renderer.release();
        return tables;
    };
    const std::vector<QByteArray> sceneTables = inOneFrame(scene);
    const std::vector<QByteArray> movedTables = inOneFrame(moved);
    QVERIFY2(sceneTables.size() == 5 && movedTables.size() == 5, "a one-frame upload failed");
    QVERIFY2(sceneTables[0] != movedTables[0], "the newer locator's vertices are the same");

    // A budget of one row of a 16-byte table.
    constexpr qint64 kBudget = qint64(MeshPass::kLocatorTableWidth) * 16;
    GlobeRenderer renderer;
    renderer.setHeightProvider(scene.provider());
    auto owned = std::make_unique<MeshPass>();
    MeshPass *mesh = owned.get();
    renderer.addPass(std::move(owned));
    mesh->setUploadBudget(kBudget);
    scene.configure(*mesh, 3);
    // Frames until the tables are whole: each within the budget, the locator undrawn until then.
    const auto fill = [&](const char *what, int *frames) {
        MeshPass::Stats stats;
        *frames = 0;
        do {
            QImage shown;
            QVERIFY(scene.target->frame(renderer, input, &shown) >= 0.0);
            stats = mesh->stats();
            ++*frames;
            QVERIFY2(stats.locatorBytes <= kBudget,
                     qPrintable(QStringLiteral("%1, frame %2: %3 bytes of tables (budget %4)")
                                    .arg(QLatin1String(what))
                                    .arg(*frames)
                                    .arg(stats.locatorBytes)
                                    .arg(kBudget)));
            if (stats.uploadsPending) {
                QVERIFY2(!stats.locator, "the locator drew before its tables were whole");
                QCOMPARE(differing(shown, none, 2), 0);
            }
        } while (stats.uploadsPending && *frames < 400);
        QVERIFY2(!stats.uploadsPending, "the tables never became whole");
        QVERIFY2(stats.locator, "the whole locator did not draw");
        qInfo("%s: %d frames under the budget", what, *frames);
    };

    // Two frames of the first locator: part way, not drawn.
    for (int frame = 1; frame <= 2; ++frame) {
        QImage shown;
        QVERIFY(scene.target->frame(renderer, input, &shown) >= 0.0);
        const MeshPass::Stats stats = mesh->stats();
        QVERIFY2(stats.uploadsPending,
                 qPrintable(QStringLiteral("the tables were whole after frame %1: the budget "
                                           "sliced nothing")
                                .arg(frame)));
        QVERIFY2(stats.locatorBytes > 0 && stats.locatorBytes <= kBudget,
                 qPrintable(QStringLiteral("frame %1: %2 bytes of tables (budget %3)")
                                .arg(frame)
                                .arg(stats.locatorBytes)
                                .arg(kBudget)));
        QVERIFY2(!stats.locator, "the locator drew before its tables were whole");
        QCOMPARE(differing(shown, none, 2), 0);
    }
    // The newer one arrives: it starts over, and its tables are what end up.
    mesh->setLocator(moved.locator);
    int frames = 0;
    fill("the newer locator", &frames);
    if (QTest::currentTestFailed())
        return;
    QVERIFY2(frames >= 3, "the budget sliced nothing");
    QVERIFY2(tablesOf(*mesh) == movedTables, "the tables are not the newer locator's");

    // Back to the first: whole under the budget, it looks as it does whole in one frame.
    mesh->setLocator(scene.locator);
    fill("the first locator again", &frames);
    if (QTest::currentTestFailed())
        return;
    QVERIFY2(tablesOf(*mesh) == sceneTables, "the tables are not the first locator's");
    QImage shown;
    QVERIFY(scene.target->frame(renderer, input, &shown) >= 0.0);
    QCOMPARE(differing(shown, whole, 2), 0);
    renderer.release();
}

void TestSceneMeshBed::aSlimLocatorDrawsTheUploadedTables()
{
    // C-6 M2 (2026-12-25): once a locator's tables are whole on the GPU the view keeps a slim
    // copy of it (the leaves and counts the frames read, no tables: 0.95 GB at 10M quads). The
    // pass draws the slim copy of the revision it holds as before, uploading nothing. After a
    // release (a device reset) it has no tables to draw from: it draws as with no locator,
    // uploads nothing and says it wants the whole locator back.
    Scene scene;
    scene.quads = true;
    scene.quadsAcross = 70;
    scene.quadsStep = 30.0;
    scene.quadsBedRelief = 2.0;
    scene.plane = true;
    scene.placement = MeshPlacement::AtBed;
    OPEN_OR_END(scene);
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    const GlobeRenderer::FrameInput input = scene.frameInput();
    QImage none, whole;
    QVERIFY(scene.draw(input, 4, &none, nullptr));
    QVERIFY(scene.draw(input, 3, &whole, nullptr));
    QVERIFY2(differing(whole, none, 8) > 1000, "the locator adds nothing to the picture");

    // The slim copy: the same revision and leaves, no tables.
    const std::shared_ptr<const MeshLocatorSnapshot> slim = slimMeshLocator(*scene.locator);
    QVERIFY(slim && slim->slim);
    QCOMPARE(slim->revision, scene.locator->revision);
    QCOMPARE(slim->leaves.size(), scene.locator->leaves.size());
    QCOMPARE(slim->hasWalls(), scene.locator->hasWalls());
    QVERIFY2(slim->leafVertexXY.empty() && slim->triangleWords.empty() &&
                 slim->leafTables.empty() && slim->bins.empty() && slim->candidates.empty() &&
                 slim->seamPoints.empty() && slim->wallFeet.empty() && slim->leafGridBins.empty() &&
                 slim->leafGridLeaves.empty(),
             "the slim copy holds tables");

    GlobeRenderer renderer;
    renderer.setHeightProvider(scene.provider());
    auto owned = std::make_unique<MeshPass>();
    MeshPass *mesh = owned.get();
    renderer.addPass(std::move(owned));
    scene.configure(*mesh, 3);
    mesh->setLocator(scene.locator);
    QImage shown;
    QVERIFY(scene.target->frame(renderer, input, &shown) >= 0.0);
    QVERIFY2(mesh->stats().locator, "the whole locator did not draw");
    QCOMPARE(mesh->stats().locatorRevision, scene.locator->revision);
    const MeshPass::Stats wholeStats = mesh->stats();
    QVERIFY2(wholeStats.wallLeaves > 0, "the scene draws no rim walls");

    // The slim copy of that revision: the same picture, nothing uploaded.
    mesh->setLocator(slim);
    QVERIFY(scene.target->frame(renderer, input, &shown) >= 0.0);
    MeshPass::Stats stats = mesh->stats();
    QVERIFY2(stats.locator, "the slim copy of the uploaded locator did not draw");
    QCOMPARE(stats.locatorBytes, qint64(0));
    QVERIFY(!stats.locatorWantsFull);
    // The rim walls as from the whole locator, not the old skirt (which looks the same).
    QCOMPARE(stats.wallLeaves, wholeStats.wallLeaves);
    QCOMPARE(stats.skirtDrawn, wholeStats.skirtDrawn);
    QCOMPARE(differing(shown, whole, 2), 0);

    // A device reset: the GPU has no tables, and the slim copy has none to upload.
    renderer.release();
    QVERIFY(scene.target->frame(renderer, input, &shown) >= 0.0);
    stats = mesh->stats();
    QVERIFY2(stats.locatorWantsFull, "the pass does not ask for the whole locator back");
    QVERIFY2(!stats.locator, "the pass drew a locator it has no tables for");
    QCOMPARE(stats.locatorBytes, qint64(0));
    QCOMPARE(differing(shown, none, 2), 0);

    // The whole locator again: its tables go up and it draws.
    mesh->setLocator(scene.locator);
    QVERIFY(scene.target->frame(renderer, input, &shown) >= 0.0);
    stats = mesh->stats();
    QVERIFY(stats.locator && !stats.locatorWantsFull);
    QCOMPARE(differing(shown, whole, 2), 0);
    renderer.release();
}

void TestSceneMeshBed::theCellTexturesFillWithTheTables()
{
    // Long frames Step 3 (2026-12-20): while a locator's tables fill (nothing of the mesh drawn),
    // the per-cell textures (the cells' colors, the selection's flags, the edges' colors and
    // widths, the edge slopes) fill too, within the same frame budget and from their snapshots'
    // own memory (no copies); the locator draws first once its tables and those textures are
    // whole. A newer style arriving part way starts its textures over and is what ends up. Once
    // drawn, a restyle goes up whole in its frame, still with no copies, and a one-cell selection
    // change writes one row of flags. At 10M quads ~130 MB of them went up whole, copied three
    // times, in the frame the locator first drew (46-104 ms).
    Scene scene;
    scene.quads = true;
    scene.quadsAcross = 70;
    scene.quadsStep = 30.0;
    scene.quadsBedRelief = 2.0;
    scene.plane = true;
    scene.placement = MeshPlacement::AtBed;
    OPEN_OR_END(scene);
    const std::size_t cells = std::size_t(scene.bare->cellCount);
    const std::size_t edges = scene.bare->edgeSlopes.size();
    const std::size_t row = std::size_t(MeshPass::kCellTextureWidth);
    QVERIFY2(cells > 2 * row && edges > 2 * row, "too few cells or edges for several rows");
    // Style A: each cell its own color, each edge its own stroke.
    auto styleA = std::make_shared<MeshColorsSnapshot>(*scene.colors);
    for (std::size_t c = 0; c < styleA->colors.size(); ++c)
        styleA->colors[c] =
            qRgba(60 + int(c * 37 % 160), 60 + int(c * 91 % 160), 60 + int(c * 53 % 160), 255);
    styleA->edgeColors.resize(edges);
    styleA->edgeWidths.resize(edges);
    for (std::size_t e = 0; e < edges; ++e) {
        styleA->edgeColors[e] = qRgba(int(e * 29 % 256), 20, int(e * 71 % 256), 255);
        styleA->edgeWidths[e] = 1.0f + float(e % 3);
    }
    styleA->slopeStrokes = {};
    styleA->revision += 1000;
    // Style B: other cell colors, the edges by the slope rule (the edge slopes go up).
    auto styleB = std::make_shared<MeshColorsSnapshot>(*styleA);
    for (std::size_t c = 0; c < styleB->colors.size(); ++c)
        styleB->colors[c] =
            qRgba(60 + int(c * 53 % 160), 60 + int(c * 37 % 160), 60 + int(c * 91 % 160), 255);
    styleB->edgeColors.clear();
    styleB->edgeWidths.clear();
    std::vector<float> slopes = scene.bare->edgeSlopes;
    std::nth_element(slopes.begin(), slopes.begin() + std::ptrdiff_t(slopes.size() / 2),
                     slopes.end());
    styleB->slopeStrokes.on = true;
    styleB->slopeStrokes.split = slopes[slopes.size() / 2]; // half the edges each way
    styleB->slopeStrokes.thinColor = 0xff303030u;
    styleB->slopeStrokes.wideColor = 0xff2060ffu;
    styleB->slopeStrokes.thinWidth = 1.0f;
    styleB->slopeStrokes.wideWidth = 3.0f;
    styleB->revision += 2000;
    // Every 97th cell selected: flags in every row.
    auto selection = std::make_shared<MeshSelectionSnapshot>(*scene.selection);
    selection->cellCount = int(cells);
    selection->flags.assign(cells, 0);
    selection->selectedCount = 0;
    for (std::size_t c = 0; c < cells; c += 97) {
        selection->flags[c] |= 1;
        ++selection->selectedCount;
    }
    selection->revision += 1000;
    scene.selection = selection;
    // The overview: the whole mesh in the picture.
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    const GlobeRenderer::FrameInput input = scene.frameInput();

    // The references: no locator, and each style whole in one frame (the default budget).
    QImage none, wholeA, wholeB;
    QVERIFY(scene.draw(input, 4, &none, nullptr));
    scene.colors = styleA;
    QVERIFY(scene.draw(input, 3, &wholeA, nullptr));
    scene.colors = styleB;
    QVERIFY(scene.draw(input, 3, &wholeB, nullptr));
    QVERIFY2(differing(wholeA, wholeB, 8) > 1000, "the styles look alike");
    QVERIFY2(differing(wholeA, none, 8) > 1000, "the locator adds nothing to the picture");

    // A budget of one row of a 16-byte table; style A first.
    constexpr qint64 kBudget = qint64(MeshPass::kLocatorTableWidth) * 16;
    GlobeRenderer renderer;
    renderer.setHeightProvider(scene.provider());
    auto owned = std::make_unique<MeshPass>();
    MeshPass *mesh = owned.get();
    renderer.addPass(std::move(owned));
    mesh->setUploadBudget(kBudget);
    scene.colors = styleA;
    scene.configure(*mesh, 3);
    // Frames until the locator draws: each within the budget and copying nothing, the mesh
    // undrawn while anything is pending; style B arrives once the per-cell textures are part way.
    bool restyled = false;
    int frames = 0;
    MeshPass::Stats stats;
    QImage shown;
    do {
        QVERIFY(scene.target->frame(renderer, input, &shown) >= 0.0);
        stats = mesh->stats();
        ++frames;
        QVERIFY2(stats.locatorBytes + stats.cellBytes <= kBudget,
                 qPrintable(QStringLiteral("frame %1: %2 bytes of tables and %3 of per-cell "
                                           "textures (budget %4)")
                                .arg(frames)
                                .arg(stats.locatorBytes)
                                .arg(stats.cellBytes)
                                .arg(kBudget)));
        QVERIFY2(stats.stagedBytes == 0,
                 qPrintable(QStringLiteral("frame %1: the pass copied %2 bytes to upload")
                                .arg(frames)
                                .arg(stats.stagedBytes)));
        if (stats.uploadsPending) {
            QVERIFY2(!stats.locator, "the locator drew before its textures were whole");
            QCOMPARE(differing(shown, none, 2), 0);
            if (!restyled && stats.cellBytes > 0) {
                mesh->setColors(styleB);
                mesh->setEdgeStyle(styleB->edgeWidth, styleB->edgeColor);
                restyled = true;
            }
        }
    } while (stats.uploadsPending && frames < 400);
    QVERIFY2(restyled, "no frame wrote part of the per-cell textures while the tables filled");
    QVERIFY2(!stats.uploadsPending, "the textures never became whole");
    QVERIFY2(stats.locator, "the whole locator did not draw");
    qInfo("%d frames under the budget", frames);
    shown.save(QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/cells-filled-B.png"));
    wholeB.save(QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/cells-whole-B.png"));
    QCOMPARE(differing(shown, wholeB, 2), 0);
    const QImage filledB = shown; // compared below with B drawn the whole way

    // Drawn: a restyle goes up whole in its frame (the budget is for the fill), copying nothing.
    mesh->setColors(styleA);
    mesh->setEdgeStyle(styleA->edgeWidth, styleA->edgeColor);
    QVERIFY(scene.target->frame(renderer, input, &shown) >= 0.0);
    stats = mesh->stats();
    QVERIFY2(stats.uploadedColors && !stats.uploadsPending,
             "the restyle did not go up whole in its frame");
    QVERIFY2(stats.stagedBytes == 0,
             qPrintable(QStringLiteral("the restyle copied %1 bytes").arg(stats.stagedBytes)));
    QCOMPARE(differing(shown, wholeA, 2), 0);
    // And back to B the same way: B's whole upload shows what the fill showed (the references
    // above were drawn by fresh passes, whose first frame fills too, so they share the fill's
    // slips).
    mesh->setColors(styleB);
    mesh->setEdgeStyle(styleB->edgeWidth, styleB->edgeColor);
    QVERIFY(scene.target->frame(renderer, input, &shown) >= 0.0);
    QVERIFY2(!mesh->stats().uploadsPending, "the restyle to B did not go up whole in its frame");
    QCOMPARE(differing(shown, filledB, 2), 0);

    // A one-cell selection change writes the one row of flags it touches.
    auto clicked = std::make_shared<MeshSelectionSnapshot>(*selection);
    clicked->flags[cells / 2] ^= 1;
    clicked->selectedCount += (clicked->flags[cells / 2] & 1) ? 1 : -1;
    clicked->revision += 1000;
    mesh->setSelection(clicked);
    QVERIFY(scene.target->frame(renderer, input) >= 0.0);
    stats = mesh->stats();
    QVERIFY(stats.uploadedSelection);
    QCOMPARE(stats.uploadedBytes, qint64(row));
    renderer.release();
}

void TestSceneMeshBed::thePipelinesAreMadeWhileTheTablesFill()
{
    // Long frames Step 3 (2026-12-20): what a locator's first drawn frame needs made (its
    // bindings, its pipeline, the bed's, the forward paint's, the visibility buffer's) is made
    // in the frames its tables fill, one step a frame, so the frame it first draws makes no
    // pipeline. On a first launch after a build or a driver update, and on Windows, making a
    // pipeline compiles its shaders.
    Scene scene;
    scene.quads = true;
    scene.quadsAcross = 70;
    scene.quadsStep = 30.0;
    scene.quadsBedRelief = 2.0;
    scene.plane = true;
    scene.placement = MeshPlacement::AtBed;
    OPEN_OR_END(scene);
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    const GlobeRenderer::FrameInput input = scene.frameInput();
    QImage whole;
    MeshPass::Stats one;
    QVERIFY(scene.draw(input, 3, &whole, &one));
    QVERIFY2(one.bed && one.locator, "the locator did not draw the bed");

    constexpr qint64 kBudget = qint64(MeshPass::kLocatorTableWidth) * 16;
    GlobeRenderer renderer;
    renderer.setHeightProvider(scene.provider());
    auto owned = std::make_unique<MeshPass>();
    MeshPass *mesh = owned.get();
    renderer.addPass(std::move(owned));
    mesh->setUploadBudget(kBudget);
    scene.configure(*mesh, 3);
    int made = 0; // pipelines made while the tables filled
    int most = 0; // the most made in one of those frames
    int frames = 0;
    MeshPass::Stats stats;
    do {
        QVERIFY(scene.target->frame(renderer, input) >= 0.0);
        stats = mesh->stats();
        ++frames;
        if (stats.uploadsPending) {
            QVERIFY2(!stats.locator, "the locator drew before its textures were whole");
            made += stats.pipelinesMade;
            most = std::max(most, stats.pipelinesMade);
        }
    } while (stats.uploadsPending && frames < 400);
    QVERIFY2(stats.locator && !stats.uploadsPending, "the locator never drew");
    qInfo("%d frames; %d pipelines made while the tables filled, at most %d a frame", frames, made,
          most);
    QVERIFY2(made > 0, "no pipeline was made while the tables filled");
    // One step a frame: the largest, the visibility buffer's, makes three.
    QVERIFY2(most <= 3, qPrintable(QStringLiteral("%1 pipelines made in one frame").arg(most)));
    QVERIFY2(stats.pipelinesMade == 0,
             qPrintable(QStringLiteral("the frame the locator first drew made %1 pipelines")
                            .arg(stats.pipelinesMade)));
    // Nor the next; it looks as the locator does whole in one frame.
    QImage shown;
    QVERIFY(scene.target->frame(renderer, input, &shown) >= 0.0);
    QCOMPARE(mesh->stats().pipelinesMade, 0);
    QCOMPARE(differing(shown, whole, 2), 0);
    renderer.release();
}

void TestSceneMeshBed::theCellTexturesFillRowByRow()
{
    // Long frames Step 3 (2026-12-20): with the least budget the tables go up a row a frame,
    // then the per-cell textures a row a frame, so every texture goes on part way through its
    // data: each row holds its own cells' (edges') data, as when one frame writes them all.
    Scene scene;
    scene.quads = true;
    scene.quadsAcross = 70;
    scene.quadsStep = 30.0;
    scene.quadsBedRelief = 2.0;
    scene.plane = true;
    scene.placement = MeshPlacement::AtBed;
    OPEN_OR_END(scene);
    const std::size_t cells = std::size_t(scene.bare->cellCount);
    const std::size_t edges = scene.bare->edgeSlopes.size();
    const std::size_t row = std::size_t(MeshPass::kCellTextureWidth);
    QVERIFY2(cells > 2 * row && edges > 2 * row, "too few cells or edges for several rows");
    // Each cell its own color, each edge its own stroke, every 97th cell selected.
    auto colors = std::make_shared<MeshColorsSnapshot>(*scene.colors);
    for (std::size_t c = 0; c < colors->colors.size(); ++c)
        colors->colors[c] =
            qRgba(60 + int(c * 37 % 160), 60 + int(c * 91 % 160), 60 + int(c * 53 % 160), 255);
    colors->edgeColors.resize(edges);
    colors->edgeWidths.resize(edges);
    for (std::size_t e = 0; e < edges; ++e) {
        colors->edgeColors[e] = qRgba(int(e * 29 % 256), 20, int(e * 71 % 256), 255);
        colors->edgeWidths[e] = 1.0f + float(e % 3);
    }
    colors->slopeStrokes = {};
    colors->revision += 1000;
    auto selection = std::make_shared<MeshSelectionSnapshot>(*scene.selection);
    selection->cellCount = int(cells);
    selection->flags.assign(cells, 0);
    selection->selectedCount = 0;
    for (std::size_t c = 0; c < cells; c += 97) {
        selection->flags[c] |= 1;
        ++selection->selectedCount;
    }
    selection->revision += 1000;
    scene.colors = colors;
    scene.selection = selection;
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    const GlobeRenderer::FrameInput input = scene.frameInput();

    // The reference: one frame writes every row (the default budget).
    QImage whole;
    QVERIFY(scene.draw(input, 3, &whole, nullptr));

    // The least budget: after the tables, one row of one per-cell texture a frame.
    GlobeRenderer renderer;
    renderer.setHeightProvider(scene.provider());
    auto owned = std::make_unique<MeshPass>();
    MeshPass *mesh = owned.get();
    renderer.addPass(std::move(owned));
    mesh->setUploadBudget(1);
    scene.configure(*mesh, 3);
    int frames = 0;
    int rowFrames = 0;
    MeshPass::Stats stats;
    QImage shown;
    do {
        QVERIFY(scene.target->frame(renderer, input, &shown) >= 0.0);
        stats = mesh->stats();
        ++frames;
        if (stats.cellBytes > 0) {
            ++rowFrames;
            QVERIFY2(stats.locatorBytes == 0 && stats.cellBytes <= qint64(row) * 4,
                     qPrintable(QStringLiteral("frame %1: %2 bytes of per-cell textures, %3 of "
                                               "tables (one row at most, after the tables)")
                                    .arg(frames)
                                    .arg(stats.cellBytes)
                                    .arg(stats.locatorBytes)));
        }
        if (stats.uploadsPending)
            QVERIFY2(!stats.locator, "the locator drew before its textures were whole");
    } while (stats.uploadsPending && frames < 400);
    QVERIFY2(!stats.uploadsPending && stats.locator, "the locator did not draw");
    // Colors 3 rows, edge colors and widths 5 each, flags 3: each in its own frame.
    QVERIFY2(rowFrames >= 16,
             qPrintable(QStringLiteral("%1 frames wrote per-cell rows").arg(rowFrames)));
    qInfo("%d frames, %d of them one row of a per-cell texture", frames, rowFrames);
    QCOMPARE(differing(shown, whole, 2), 0);
    renderer.release();
}

#include "test_scene_mesh_bed.moc"
