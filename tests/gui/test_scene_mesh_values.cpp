/**
 * @file      test_scene_mesh_values.cpp
 * @brief     Scalability S3: the 2D results' values on the GPU in the fast-surface regime (meshes
 *            above SWMM2DResultsLayer's fast-surface threshold, drawn on the Ground by the cell
 *            locator): the layer publishes its per-cell and per-vertex values beside the corners
 *            (FastSurfaceValues), the view hands them to the mesh pass as one values snapshot
 *            (MeshValuesSnapshot), and the locator shades the depth displays from them through a
 *            ramp look-up table, so a step uploads the values alone and no per-triangle arrays.
 * @details   theFastSurfacePublishesItsValues: a fast frame's fastSceneCorners() are its
 *            vertexDepth at the shown cells' corners (NaN elsewhere) bitwise, its cellDepth the
 *            frame's cell depths; a fitted frame publishes none; the real threshold without the
 *            test seam. theRampTableMatchesTheSampler: the 1,024-texel ramp sampled as the shader
 *            samples it is within two levels of ClassificationColorSampler::valueColor over a
 *            sweep (linear, log, inverted, custom range, below and above colors).
 *            depthFieldsOnTheGpuCarryNoArrays: buildMeshFields(layer, true) in the fast regime
 *            makes every depth display a VertexDepth or CellDepth layer with no arrays, equal in
 *            its levels and limits to the corners layer, and the flat depth passes layers too, so
 *            buildMeshColors(..., valuesOnGpu) steps with nothing; expanded back to corners
 *            (meshFieldAsCorners) they match today's corners layers and flat fills.
 *            theLocatorShadesTheValuesLikeTheCorners: the GPU picture of each source and kind
 *            against the same layers expanded to corners on the CPU, by the existing 1 % /
 *            8-level blurred rule. aStepUploadsTheValuesOnly: a new values revision uploads at
 *            most 8 bytes a cell and 4 a vertex plus the blocks, no colors and no geometry; a new
 *            fields snapshot over the same values uploads no per-cell bytes.
 *            uploadsAreSlicedAndTheLatestStepWins: under a small budget the old step stays on
 *            screen until the new one is whole, and a newer step arriving mid-way is the one shown.
 *            aDepthStepLeavesTheCellColorsAlone: in the view, on the mesh-bed Ground in the fast
 *            regime, a step refreshes the values and the fields and leaves the cell colors (the
 *            same object, no build); at the bed the step recolors as before.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "mesh_locator_harness.h"
#include "render/classificationcolorsampler.h"
#include "render/classificationscheme.h"
#include "render/sublayers/contourbandsublayer.h"
#include "render/sublayers/isolinesublayer.h"
#include "render/sublayers/scalarfillsublayer.h"
#include "scene/globesceneitem.h"
#include "scene/globeview.h"
#include "scene/terraindisplaymodel.h"

#include <QTest>

#include <cstring>
#include <limits>
#include <memory>
#include <vector>

using namespace mesh_harness;
using FastSurfaceValues = SWMM2DResultsLayer::FastSurfaceValues;
using Source = MeshFieldLayer::Source;
using Kind = MeshFieldLayer::Kind;

namespace
{

constexpr int kWetTime = 5; ///< globe3d_mesh's last frame: 70 % of the cells are wet.
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

QString fixture(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
        .filePath(QStringLiteral("globe3d_mesh/") + name);
}

bool sameBits(float a, float b)
{
    return std::memcmp(&a, &b, sizeof(float)) == 0;
}

/*! \brief The largest channel difference of two premultiplied pixels. */
int levelsApart(QRgb a, QRgb b)
{
    return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                     std::abs(qBlue(a) - qBlue(b)), std::abs(qAlpha(a) - qAlpha(b))});
}

/*! \brief packColor()'s straight RGBA8 premultiplied, a Format_ARGB32_Premultiplied pixel. */
QRgb premultipliedOfPacked(quint32 rgba)
{
    return qPremultiply(qRgba(int(rgba & 0xffu), int((rgba >> 8) & 0xffu),
                              int((rgba >> 16) & 0xffu), int(rgba >> 24)));
}

/*! \brief A fast frame of the layer at \p time: the seam lowers the threshold under the fixture. */
bool showFastFrame(SWMM2DResultsLayer &layer, int time)
{
    layer.setCurrentTimeIndex(time);
    return QTest::qWaitFor(
        [&] {
            return layer.currentTimeIndex() == time && !layer.surfaceBusy() &&
                   layer.fastSceneCorners() && layer.fastSurfaceValues() &&
                   layer.fastSurfaceValues()->frame == time;
        },
        30000);
}

/*!
 * \brief Synthetic fast-surface values over \p topology: a wave of signed depths across the
 *        vertices (negative along the west edge: a waterline), a disk of hidden cells about the
 *        middle, a square of cells without a depth in the south-west corner (6 % of the cells,
 *        past the shading rows' tolerance of 1 % of the footprint), every other cell's
 *        depth the mean of its corners plus \p offset.
 */
std::shared_ptr<FastSurfaceValues> syntheticValues(const MeshTopology &topology, double offset)
{
    auto out = std::make_shared<FastSurfaceValues>();
    double minX = 1e300, minY = 1e300, maxX = -1e300, maxY = -1e300;
    for (const QPointF &p : topology.scene) {
        minX = std::min(minX, p.x());
        maxX = std::max(maxX, p.x());
        minY = std::min(minY, p.y());
        maxY = std::max(maxY, p.y());
    }
    const auto unit = [&](const QPointF &p) {
        return QPointF((p.x() - minX) / std::max(maxX - minX, 1e-9),
                       (p.y() - minY) / std::max(maxY - minY, 1e-9));
    };
    out->vertexDepth.resize(topology.scene.size());
    for (int v = 0; v < topology.scene.size(); ++v) {
        const QPointF uw = unit(topology.scene[v]);
        out->vertexDepth[std::size_t(v)] = float(
            offset + 1.2 * (uw.x() + 0.25 * std::sin(8.0 * uw.x()) * std::cos(6.0 * uw.y())) - 0.3);
    }
    const auto n = std::size_t(topology.cellCount);
    out->cellDepth.assign(n, kNaN);
    out->shown.assign(n, 1);
    for (std::size_t c = 0; c < n; ++c) {
        double sum = 0.0;
        int count = 0;
        QPointF center;
        for (int v : topology.cells[c]) {
            if (v < 0)
                continue;
            sum += out->vertexDepth[std::size_t(v)];
            center += unit(topology.scene[v]);
            ++count;
        }
        if (count == 0)
            continue;
        center /= count;
        out->cellDepth[c] = float(sum / count);
        if (std::hypot(center.x() - 0.5, center.y() - 0.5) < 0.15)
            out->shown[c] = 0;
        if (center.x() < 0.25 && center.y() < 0.25)
            out->cellDepth[c] = kNaN;
    }
    return out;
}

quint64 g_revision = 1000;

std::shared_ptr<const MeshValuesSnapshot>
snapshotOf(const std::shared_ptr<FastSurfaceValues> &values, const MeshTopology &topology, int time)
{
    auto out = std::make_shared<MeshValuesSnapshot>();
    out->values = values;
    out->cellCount = topology.cellCount;
    out->vertexCount = topology.scene.size();
    out->time = time;
    out->frameRevision = quint64(time) + 1;
    out->geomRevision = topology.geomRevision;
    out->revision = ++g_revision;
    return out;
}

/*! \brief A scheme's continuous ramp over [0, 1.2] as a field ramp, at opacity 0.9. */
MeshFieldRamp rampOf(const OpenSWMM::Render::ClassificationScheme &scheme)
{
    const OpenSWMM::Render::ClassificationColorSampler colors(scheme, 0.0, 1.2);
    return buildFieldRamp(colors, 0.9);
}

/*!
 * \brief One display of \p source and \p kind over the synthetic values, no arrays. A Colors
 *        layer's ramp by \p style: 0 linear over the data range [0, 1.2]; 1 logarithmic, with an
 *        above color; 2 logarithmic over the custom range [0.25, 0.9] with the outer colors (the
 *        ramp's floor, the range minimum, lies above its start, the log floor); 3 linear over
 *        that custom range with the outer colors (the wave passes both ends).
 */
MeshFieldLayer sourceLayer(Source source, Kind kind, int style = 0)
{
    MeshFieldLayer layer;
    layer.source = source;
    layer.kind = kind;
    layer.rowId = QStringLiteral("values-%1-%2").arg(int(source)).arg(int(kind));
    layer.cutoff = source == Source::CellDepth ? 0.05 : 0.0;
    if (kind == Kind::Colors) {
        OpenSWMM::Render::ClassificationScheme scheme;
        scheme.setBelowColor(QColor(200, 40, 40, 230));
        if (style == 1 || style == 2)
            scheme.setLogScale(true);
        if (style >= 1)
            scheme.setAboveColor(QColor(250, 250, 250, 255));
        if (style >= 2) {
            scheme.setUseCustomRange(true);
            scheme.setRangeMin(0.25);
            scheme.setRangeMax(0.9);
        }
        const OpenSWMM::Render::ClassificationColorSampler colors(scheme, 0.0, 1.2);
        layer.ramp = buildFieldRamp(colors, 0.9);
        layer.lowerLimit = colors.lowerBound();
        layer.belowColor = qPremultiply(QColor(200, 40, 40, int(230 * 0.9)).rgba());
    } else if (kind == Kind::Bands) {
        layer.levels = {0.2, 0.4, 0.6, 0.8};
        for (int i = 0; i < 5; ++i)
            layer.levelColors.push_back(
                qPremultiply(QColor::fromHsvF(0.6 - 0.12 * i, 0.85, 0.95, 0.9).rgba()));
        layer.lowerLimit = 0.0;
    } else {
        for (int i = 1; i <= 9; ++i) {
            layer.levels.push_back(0.1 * i);
            layer.halfWidths.push_back(1.0f);
        }
        layer.levelColors = {qPremultiply(qRgba(10, 10, 60, 240))};
    }
    return layer;
}

std::shared_ptr<const MeshFieldsSnapshot> fieldsOf(std::vector<MeshFieldLayer> layers,
                                                   const MeshTopology &topology, int time)
{
    auto out = std::make_shared<MeshFieldsSnapshot>();
    out->layers = std::move(layers);
    out->triangles = topology.triangles.size();
    out->time = time;
    out->frameRevision = quint64(time) + 1;
    out->geomRevision = topology.geomRevision;
    out->revision = ++g_revision;
    return out;
}

/*! \brief The scene's cells with no fill: the fields' pixels are the picture. */
std::shared_ptr<const MeshColorsSnapshot> unfilled(const MeshColorsSnapshot &colors)
{
    auto out = std::make_shared<MeshColorsSnapshot>(colors);
    std::fill(out->colors.begin(), out->colors.end(), 0u);
    out->revision = ++g_revision;
    return out;
}

/*!
 * \brief The locator drawing (the Locator geometry, S2 B3) kept across frames: the mesh pass
 *        holds its textures, so a step's sliced uploads can be watched frame by frame.
 */
struct Session {
    Scene &scene;
    GlobeRenderer renderer;
    MeshPass *mesh = nullptr;

    explicit Session(Scene &s) : scene(s)
    {
        renderer.setHeightProvider(scene.heights());
        auto owned = std::make_unique<MeshPass>();
        mesh = owned.get();
        renderer.addPass(std::move(owned));
        mesh->setMesh(scene.bare);
        mesh->setLocator(scene.locator);
        mesh->setLocatorBands(scene.bands);
        mesh->setColors(scene.colors);
        mesh->setEdgeStyle(scene.colors->edgeWidth, scene.colors->edgeColor);
        mesh->setSelection(scene.selection);
    }
    ~Session() { renderer.release(); }

    /*! \brief One frame; \p stats the mesh pass's after it. */
    bool frame(const GlobeRenderer::FrameInput &input, QImage *image, MeshPass::Stats *stats)
    {
        const bool ok = scene.target->frame(renderer, input, image) >= 0.0;
        if (stats)
            *stats = mesh->stats();
        return ok;
    }

    /*! \brief Frames until nothing is pending (at most \p most), each frame's stats to \p frames. */
    bool settle(const GlobeRenderer::FrameInput &input, int most,
                std::vector<MeshPass::Stats> *frames = nullptr)
    {
        for (int i = 0; i < most; ++i) {
            MeshPass::Stats stats;
            if (!frame(input, nullptr, &stats))
                return false;
            if (frames)
                frames->push_back(stats);
            if (!renderer.stats().pending && !stats.uploadsPending)
                return true;
        }
        return false;
    }
};

/*! \brief The locator drawing of \p fields over \p values (null: none), as Scene::draw's 3. */
bool drawValues(Scene &scene, const GlobeRenderer::FrameInput &input,
                const std::shared_ptr<const MeshValuesSnapshot> &values,
                const std::shared_ptr<const MeshFieldsSnapshot> &fields, QImage *image,
                MeshPass::Stats *stats)
{
    Session session(scene);
    session.mesh->setValues(values);
    session.mesh->setFields(fields);
    if (!session.settle(input, 60))
        return false;
    return session.frame(input, image, stats);
}

} // namespace

class TestSceneMeshValues : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void theFastSurfacePublishesItsValues();
    void theRampTableMatchesTheSampler_data();
    void theRampTableMatchesTheSampler();
    void depthFieldsOnTheGpuCarryNoArrays();
    void theLocatorShadesTheValuesLikeTheCorners_data();
    void theLocatorShadesTheValuesLikeTheCorners();
    void aStepUploadsTheValuesOnly();
    void uploadsAreSlicedAndTheLatestStepWins();
    // Long frames Step 3 (2026-12-20): not in the locator's first frame
    void theValuesWaitForTheLocatorsFirstFrame();
    // The marks cleared while a new mesh's cells load
    void theMarksMayGoWhileTheCellsLoad();
    void aDepthStepLeavesTheCellColorsAlone();
    void aCornerStepRedrawsOnTheTerrain_data();
    void aCornerStepRedrawsOnTheTerrain();
    void theStepCapturedIsTheLayers_data();
    void theStepCapturedIsTheLayers();
};

void TestSceneMeshValues::initTestCase()
{
    QDir().mkpath(QStringLiteral(SCENE_TEST_OUTPUT));
}

void TestSceneMeshValues::theFastSurfacePublishesItsValues()
{
    // S3 Slice A: the fast surface's worker keeps what it computes (the signed depth per vertex,
    // the shown cells, the frame's cell depths) and the layer publishes it with the frame, so
    // the 3D view can upload the values instead of expanding them per display triangle.
    Loaded loaded;
    QString error;
    const bool opened = loaded.open(fixture(QStringLiteral("mesh2d.inp")),
                                    fixture(QStringLiteral("mesh2d.2d.h5")), &error);
    if (!opened && error.isEmpty())
        QSKIP("no fixture");
    QVERIFY2(opened, qPrintable(error));
    SWMM2DResultsLayer &layer = *loaded.results;
    layer.setAsyncSurface(true);
    layer.setCurrentTimeIndex(kWetTime);
    QVERIFY(QTest::qWaitFor(
        [&] { return layer.currentTimeIndex() == kWetTime && !layer.surfaceBusy(); }, 30000));
    // 800 cells: the fitted surface; no fast corners, no values.
    QVERIFY2(!layer.fastSceneCorners(), "a small mesh displayed a fast surface");
    QVERIFY2(!layer.fastSurfaceValues(), "a fitted frame published values");

    // The seam: the fixture is now above the threshold, and the next frame is a fast surface.
    layer.setFastSurfaceCellsForTests(100);
    QVERIFY2(showFastFrame(layer, 0), "no fast frame at step 0");
    QVERIFY2(showFastFrame(layer, kWetTime), "no fast frame at the wet step");
    const std::shared_ptr<const FastSurfaceValues> values = layer.fastSurfaceValues();
    QVERIFY(values);
    QCOMPARE(values->frame, kWetTime);
    const auto cells = std::size_t(layer.cellCount());
    QCOMPARE(values->cellDepth.size(), cells);
    QCOMPARE(values->shown.size(), cells);
    QCOMPARE(values->vertexDepth.size(), layer.vertexBedElevations().size());

    // The invariant: the published corners are the vertex depths at the shown cells' corners,
    // bitwise, NaN elsewhere; the cell depths are the records' depths.
    const std::vector<std::array<float, 3>> &corners = *layer.fastSceneCorners();
    const std::vector<std::array<int, 3>> &tris = layer.triVertexIndices();
    const std::vector<int> &cellOf = layer.triCellMap();
    const std::vector<int> &range = layer.cellTriRange();
    QCOMPARE(corners.size(), tris.size());
    int shown = 0;
    int hidden = 0;
    for (std::size_t t = 0; t < tris.size(); ++t) {
        const int c = cellOf[t];
        QVERIFY(c >= 0 && std::size_t(c) < cells);
        for (std::size_t k = 0; k < 3; ++k) {
            const float expected =
                values->shown[std::size_t(c)] ? values->vertexDepth[std::size_t(tris[t][k])] : kNaN;
            QVERIFY2(sameBits(corners[t][k], expected),
                     qPrintable(QStringLiteral("triangle %1 corner %2: %3 published, %4 expected")
                                    .arg(t)
                                    .arg(k)
                                    .arg(double(corners[t][k]))
                                    .arg(double(expected))));
        }
    }
    int waterline = 0;
    for (float d : values->vertexDepth)
        if (std::isfinite(d) && d < 0.0f)
            ++waterline;
    for (std::size_t c = 0; c < cells; ++c) {
        (values->shown[c] ? shown : hidden)++;
        QVERIFY2(sameBits(values->cellDepth[c], layer.sceneTriangleDepth(range[c])),
                 qPrintable(QStringLiteral("cell %1: depth %2 published, %3 displayed")
                                .arg(c)
                                .arg(double(values->cellDepth[c]))
                                .arg(double(layer.sceneTriangleDepth(range[c])))));
    }
    qInfo("%d shown cells, %d hidden, %d waterline vertices", shown, hidden, waterline);
    QVERIFY2(shown > 0 && hidden > 0, "the wet step has no shown or no hidden cell");
    QVERIFY2(waterline > 0, "no waterline vertex (a negative depth) at the wet step");

    // Another step: the values follow the frame (a new object; the old one stays whole).
    QVERIFY2(showFastFrame(layer, 1), "no fast frame at step 1");
    const auto later = layer.fastSurfaceValues();
    QVERIFY(later && later != values);
    QCOMPARE(later->frame, 1);
    QCOMPARE(values->frame, kWetTime);

    // The real threshold: 501 x 501 quads (251,001 cells, all wet) publish values with no seam.
    // The fast surface is the worker path (setAsyncSurface, the app's); the synchronous first
    // frame is fitted on the GUI thread whatever the size, so the step to frame 1 is the test.
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/grid501");
    QDir().mkpath(dir);
    const QString h5 = particletrace_fixture::writeResults(dir, QStringLiteral("grid501.2d.h5"),
                                                           501, 501, QPointF(), 2, 60.0, false,
                                                           QPointF(499000.0, 6099000.0), 5.0, 5.0)
                           .path;
    Loaded large;
    QElapsedTimer clock;
    clock.start();
    QVERIFY2(large.open(fixture(QStringLiteral("mesh2d.inp")), h5, &error), qPrintable(error));
    QCOMPARE(large.results->cellCount(), 501 * 501);
    qInfo("251,001 quads loaded and displayed in %.1f s", clock.elapsed() / 1000.0);
    large.results->setAsyncSurface(true);
    clock.restart();
    QVERIFY2(showFastFrame(*large.results, 1),
             "251,001 cells did not take the fast surface at step 1");
    qInfo("251,001 quads: step 1 as a fast surface, with its values, in %.1f s",
          clock.elapsed() / 1000.0);
    const auto big = large.results->fastSurfaceValues();
    QVERIFY2(big, "the fast surface above the threshold published no values");
    QCOMPARE(big->cellDepth.size(), std::size_t(501 * 501));
    QCOMPARE(big->vertexDepth.size(), std::size_t(502 * 502));
}

void TestSceneMeshValues::theRampTableMatchesTheSampler_data()
{
    QTest::addColumn<bool>("logScale");
    QTest::addColumn<bool>("inverted");
    QTest::addColumn<bool>("customRange");
    QTest::addColumn<bool>("outerColors");
    QTest::newRow("linear") << false << false << false << false;
    QTest::newRow("log") << true << false << false << false;
    QTest::newRow("inverted") << false << true << false << false;
    QTest::newRow("custom-range") << false << false << true << false;
    QTest::newRow("below-above") << false << false << false << true;
    QTest::newRow("log-custom-outer") << true << false << true << true;
}

void TestSceneMeshValues::theRampTableMatchesTheSampler()
{
    // S3 Slice C: a row's continuous ramp goes to the GPU as 1,024 premultiplied texels over
    // the ramp's positions (inversion baked in), sampled with linear filtering at the value's
    // position (linear, or logarithmic from the log floor), raised to where the ramp starts;
    // above the range the above color when there is one. Within two levels of the sampler
    // 2D's smooth fill reads, over a sweep past both ends of the range.
    QFETCH(bool, logScale);
    QFETCH(bool, inverted);
    QFETCH(bool, customRange);
    QFETCH(bool, outerColors);
    OpenSWMM::Render::ClassificationScheme scheme;
    scheme.setLogScale(logScale);
    scheme.setInvertRamp(inverted);
    if (customRange) {
        scheme.setUseCustomRange(true);
        scheme.setRangeMin(0.25);
        scheme.setRangeMax(0.9);
    }
    if (outerColors) {
        scheme.setBelowColor(QColor(220, 30, 30, 200));
        scheme.setAboveColor(QColor(240, 240, 240, 255));
    }
    const OpenSWMM::Render::ClassificationColorSampler colors(scheme, 0.0, 1.2);
    const double opacity = 0.85;
    const MeshFieldRamp ramp = buildFieldRamp(colors, opacity);
    QCOMPARE(int(ramp.colors.size()), MeshFieldRamp::kTexels);
    QCOMPARE(ramp.logFloor > 0.0, logScale);
    const auto faded = [opacity](QColor color) {
        if (color.isValid())
            color.setAlphaF(float(color.alphaF() * opacity));
        return color;
    };
    const double lowCut = colors.lowerBound();
    const double lo = ramp.low;
    const double hi = ramp.high;
    QVERIFY(hi > lo);
    int worst = 0;
    double worstAt = 0.0;
    for (int i = 0; i <= 10000; ++i) {
        const double v = lo - 0.3 * (hi - lo) + (i / 10000.0) * 1.6 * (hi - lo);
        const double raised = std::max(v, lowCut); // the smooth fill's corner value
        const QRgb expected = qPremultiply(faded(colors.valueColor(raised)).rgba());
        const QRgb got = fieldRampColor(ramp, raised);
        const int apart = levelsApart(got, expected);
        if (apart > worst) {
            worst = apart;
            worstAt = raised;
        }
    }
    qInfo("%s: worst %d levels at %.5f over [%.3f, %.3f], log floor %.5f", QTest::currentDataTag(),
          worst, worstAt, lo, hi, ramp.logFloor);
    QVERIFY2(worst <= 2,
             qPrintable(QStringLiteral("%1 levels apart at %2").arg(worst).arg(worstAt)));
    if (outerColors) {
        // Above the range the above color itself, premultiplied at the opacity.
        QCOMPARE(ramp.above, qPremultiply(faded(QColor(240, 240, 240, 255)).rgba()));
        QCOMPARE(fieldRampColor(ramp, hi + 1.0), ramp.above);
    } else {
        QCOMPARE(ramp.above, QRgb(0));
    }
}

void TestSceneMeshValues::depthFieldsOnTheGpuCarryNoArrays()
{
    // S3 Slice C/D: in the fast regime the depth displays go to the GPU as layers that read the
    // values textures: the smooth fill and the isolines from the vertex depths, the flat cell
    // fill and the flat contour bands from the cell depths. No per-triangle array; the levels,
    // limits and colors as the corners layers carry them; expanded back to corners they are the
    // corners layers, and the flat fills the cell colors 2D paints. The cell colors then hold
    // nothing that steps with time.
    Loaded loaded;
    QString error;
    const bool opened = loaded.open(fixture(QStringLiteral("mesh2d.inp")),
                                    fixture(QStringLiteral("mesh2d.2d.h5")), &error);
    if (!opened && error.isEmpty())
        QSKIP("no fixture");
    QVERIFY2(opened, qPrintable(error));
    SWMM2DResultsLayer &layer = *loaded.results;
    layer.setAsyncSurface(true);
    layer.setFastSurfaceCellsForTests(100);
    // A dry depth inside the depth range: the cells under it are dry to 2D's painted fill and to
    // the cell layer's cutoff alike.
    layer.setDryDepth(0.02);
    QVERIFY2(showFastFrame(layer, kWetTime), "no fast frame at the wet step");
    auto *cellsRow = layer.cellDepthFillSublayer();
    auto *smoothRow = layer.smoothDepthFillSublayer();
    auto *bandsRow = layer.contourBandSublayer();
    auto *linesRow = layer.isolineSublayer();
    QVERIFY(cellsRow && smoothRow && bandsRow && linesRow);
    QVERIFY(cellsRow->fillStyle() && smoothRow->fillStyle() && bandsRow->bandStyle() &&
            linesRow->isolineStyle());
    cellsRow->setVisible(true);
    smoothRow->setVisible(true);
    smoothRow->fillStyle()->setClassified(false);
    bandsRow->setVisible(true);
    bandsRow->bandStyle()->setSmoothBands(false); // flat: per cell
    linesRow->setVisible(true);

    const std::shared_ptr<const MeshFieldsSnapshot> corners = buildMeshFields(layer);
    const std::shared_ptr<const MeshFieldsSnapshot> gpu = buildMeshFields(layer, true);
    QVERIFY(corners && gpu);
    // Today: the smooth fill (the first display drawn per pixel), the flat bands over it as a
    // flat layer, the lines; the cell fill under the first field is in the cell colors.
    QCOMPARE(corners->layers.size(), std::size_t(3));
    QCOMPARE(corners->layers[0].rowId, smoothRow->id());
    QCOMPARE(corners->layers[1].rowId, bandsRow->id());
    QCOMPARE(corners->layers[2].rowId, linesRow->id());
    for (const MeshFieldLayer &field : corners->layers)
        QCOMPARE(field.source, Source::Corners);
    // On the GPU: every depth display, the flat ones from the cell depths.
    QCOMPARE(gpu->layers.size(), std::size_t(4));
    QCOMPARE(gpu->layers[0].rowId, cellsRow->id());
    QCOMPARE(gpu->layers[1].rowId, smoothRow->id());
    QCOMPARE(gpu->layers[2].rowId, bandsRow->id());
    QCOMPARE(gpu->layers[3].rowId, linesRow->id());
    QCOMPARE(gpu->layers[0].source, Source::CellDepth);
    QCOMPARE(gpu->layers[1].source, Source::VertexDepth);
    QCOMPARE(gpu->layers[2].source, Source::CellDepth);
    QCOMPARE(gpu->layers[3].source, Source::VertexDepth);
    QCOMPARE(gpu->layers[2].kind, Kind::Bands);
    QCOMPARE(gpu->layers[3].kind, Kind::Isolines);
    for (const MeshFieldLayer &field : gpu->layers) {
        QVERIFY2(field.values.empty() && field.colors.empty(),
                 qPrintable(field.rowId + QStringLiteral(" carries per-triangle arrays")));
        if (field.kind == Kind::Colors)
            QCOMPARE(int(field.ramp.colors.size()), MeshFieldRamp::kTexels);
    }
    QCOMPARE(gpu->time, kWetTime);
    QCOMPARE(gpu->frameRevision, layer.frameRevision());

    // The vertex layers carry the corners layers' levels and limits.
    const auto sameRules = [](const MeshFieldLayer &a, const MeshFieldLayer &b) {
        QCOMPARE(a.kind, b.kind);
        QCOMPARE(a.levels, b.levels);
        QCOMPARE(a.levelColors, b.levelColors);
        QCOMPARE(a.halfWidths, b.halfWidths);
        QCOMPARE(a.cutoff, b.cutoff);
        QCOMPARE(a.lowerLimit, b.lowerLimit);
        QCOMPARE(a.upperLimit, b.upperLimit);
        QCOMPARE(a.belowColor, b.belowColor);
    };
    sameRules(gpu->layers[1], corners->layers[0]);
    if (QTest::currentTestFailed())
        return;
    sameRules(gpu->layers[3], corners->layers[2]);
    if (QTest::currentTestFailed())
        return;

    // Expanded back to corners over the published values: the smooth fill's values bitwise, its
    // corner colors through the table within two levels of 2D's sampler; the lines' values.
    const MeshTopology topology = meshTopology(layer);
    QCOMPARE(topology.triangles.size(), corners->triangles);
    const std::shared_ptr<const FastSurfaceValues> values = layer.fastSurfaceValues();
    QVERIFY(values);
    const MeshFieldLayer smooth = meshFieldAsCorners(gpu->layers[1], *values, topology);
    QCOMPARE(smooth.source, Source::Corners);
    QCOMPARE(smooth.values.size(), corners->layers[0].values.size());
    QCOMPARE(smooth.colors.size(), corners->layers[0].colors.size());
    int worst = 0;
    for (std::size_t t = 0; t < smooth.values.size(); ++t)
        for (std::size_t k = 0; k < 3; ++k) {
            QVERIFY2(
                sameBits(smooth.values[t][k], corners->layers[0].values[t][k]),
                qPrintable(QStringLiteral("smooth value at triangle %1 corner %2").arg(t).arg(k)));
            worst =
                std::max(worst, levelsApart(smooth.colors[t][k], corners->layers[0].colors[t][k]));
        }
    qInfo("smooth fill corner colors through the table: worst %d levels", worst);
    QVERIFY2(worst <= 2, "the expanded smooth fill's corner colors are off the corners layer's");
    const MeshFieldLayer lines = meshFieldAsCorners(gpu->layers[3], *values, topology);
    QCOMPARE(lines.values.size(), corners->layers[2].values.size());
    for (std::size_t t = 0; t < lines.values.size(); ++t)
        for (std::size_t k = 0; k < 3; ++k)
            QVERIFY(sameBits(lines.values[t][k], corners->layers[2].values[t][k]));

    // The flat displays expanded: shaded at each triangle's centroid they are the cell colors
    // 2D paints (the cell fill as buildMeshColors bakes it; the flat bands as today's flat layer).
    const std::shared_ptr<const MeshColorsSnapshot> painted =
        buildMeshColors(layer, nullptr, nullptr, true);
    QVERIFY(painted);
    QVERIFY2(painted->stepsWithTime, "the painted cell fill does not step with time");
    QVERIFY2(filledCells(*painted) > 0, "2D paints no cell fill at the wet step");
    const MeshFieldLayer cellFill = meshFieldAsCorners(gpu->layers[0], *values, topology);
    const MeshFieldLayer flatBands = meshFieldAsCorners(gpu->layers[2], *values, topology);
    const std::array<QPointF, 3> unitCorners{QPointF(0, 0), QPointF(1, 0), QPointF(0, 1)};
    const QPointF centroid(1.0 / 3.0, 1.0 / 3.0);
    int worstFill = 0;
    int worstBands = 0;
    int filled = 0;
    for (std::size_t t = 0; t < topology.triangles.size(); ++t) {
        const int c = topology.triangleCell[t];
        const QRgb expected = premultipliedOfPacked(painted->colors[std::size_t(c)]);
        const QRgb fill = shadeMeshField(cellFill, t, unitCorners, centroid);
        worstFill = std::max(worstFill, levelsApart(fill, expected));
        if (qAlpha(fill) > 0)
            ++filled;
        const QRgb bands = shadeMeshField(flatBands, t, unitCorners, centroid);
        const QRgb todayBands = shadeMeshField(corners->layers[1], t, unitCorners, centroid);
        worstBands = std::max(worstBands, levelsApart(bands, todayBands));
    }
    qInfo("flat cell fill from the cell depths: worst %d levels over %d filled triangles; flat "
          "bands: worst %d levels",
          worstFill, filled, worstBands);
    QVERIFY(filled > 0);
    QVERIFY2(worstFill <= 2, "the cell fill from the cell depths is off 2D's painted cells");
    QVERIFY2(worstBands <= 2, "the flat bands from the cell depths are off today's flat layer");

    {
        // Dry cells are not drawn: cells at or under the dry depth with a depth above zero exist
        // in the fixture, and the cell layer's cutoff is the dry depth.
        int dryWet = 0;
        for (std::size_t c = 0; c < values->cellDepth.size(); ++c)
            if (values->cellDepth[c] > 0.0f && values->cellDepth[c] <= 0.02f && values->shown[c])
                ++dryWet;
        qInfo("%d shown cells between 0 and the dry depth", dryWet);
        QVERIFY2(dryWet > 0, "the fixture has no cell between 0 and the dry depth");
        QCOMPARE(gpu->layers[0].cutoff, 0.02);
    }

    // The cell fill classified over a custom range with the outer colors: cells between the dry
    // depth and the range's start take the below color as 2D paints them (cellDepthField's dry
    // band), cells over the range the above color.
    {
        OpenSWMM::Render::ClassificationScheme scheme = cellsRow->fillStyle()->scheme();
        scheme.setUseCustomRange(true);
        scheme.setRangeMin(0.1);
        scheme.setRangeMax(0.5);
        scheme.setBelowColor(QColor(200, 40, 40, 230));
        scheme.setAboveColor(QColor(250, 250, 250, 255));
        cellsRow->fillStyle()->setScheme(scheme);
        cellsRow->fillStyle()->setClassified(true);
        const std::shared_ptr<const MeshFieldsSnapshot> classified = buildMeshFields(layer, true);
        QVERIFY(classified && classified->layers.size() == 4);
        QCOMPARE(classified->layers[0].source, Source::CellDepth);
        QCOMPARE(classified->layers[0].kind, Kind::Bands);
        QVERIFY(classified->layers[0].values.empty() && classified->layers[0].colors.empty());
        const std::shared_ptr<const MeshColorsSnapshot> paintedClasses =
            buildMeshColors(layer, nullptr, nullptr, true);
        QVERIFY(paintedClasses);
        const MeshFieldLayer classFill =
            meshFieldAsCorners(classified->layers[0], *values, topology);
        int worst = 0;
        int below = 0;
        int filledClasses = 0;
        for (std::size_t t = 0; t < topology.triangles.size(); ++t) {
            const int c = topology.triangleCell[t];
            const QRgb expected = premultipliedOfPacked(paintedClasses->colors[std::size_t(c)]);
            const QRgb fill = shadeMeshField(classFill, t, unitCorners, centroid);
            worst = std::max(worst, levelsApart(fill, expected));
            if (qAlpha(fill) > 0)
                ++filledClasses;
            if (values->cellDepth[std::size_t(c)] > 0.02f &&
                values->cellDepth[std::size_t(c)] < 0.1f && values->shown[std::size_t(c)])
                ++below;
        }
        qInfo("classified cell fill: worst %d levels over %d filled triangles, %d below the range",
              worst, filledClasses, below);
        QVERIFY2(below > 0, "no cell between the dry depth and the range");
        QVERIFY2(worst <= 2, "the classified cell fill is off 2D's painted cells");
        cellsRow->fillStyle()->setClassified(false);
    }

    // The layer's opacity fades the ramp the GPU shades with, as it fades the corner colors.
    {
        layer.setOpacity(0.5);
        const std::shared_ptr<const MeshFieldsSnapshot> faded = buildMeshFields(layer, true);
        QVERIFY(faded && faded->layers.size() == 4);
        const MeshFieldRamp &full = gpu->layers[1].ramp;
        const MeshFieldRamp &half = faded->layers[1].ramp;
        QCOMPARE(half.colors.size(), full.colors.size());
        int worst = 0;
        for (std::size_t i = 0; i < full.colors.size(); ++i)
            worst = std::max(
                worst, std::abs(qAlpha(half.colors[i]) - qRound(qAlpha(full.colors[i]) * 0.5)));
        qInfo("ramp alpha at layer opacity 0.5: worst %d levels off half", worst);
        QVERIFY2(qAlpha(full.colors[512]) > 100, "the full ramp is nearly transparent");
        QVERIFY2(worst <= 1, "the layer opacity does not fade the ramp");
        layer.setOpacity(1.0);
    }

    // With the values on the GPU the cell colors hold nothing of the step.
    const std::shared_ptr<const MeshColorsSnapshot> still =
        buildMeshColors(layer, nullptr, nullptr, true, false, true);
    QVERIFY(still);
    QVERIFY2(!still->stepsWithTime, "the cell colors still step with time");
    QCOMPARE(filledCells(*still), 0);
}

void TestSceneMeshValues::theLocatorShadesTheValuesLikeTheCorners_data()
{
    QTest::addColumn<QList<int>>("sources");
    QTest::addColumn<QList<int>>("kinds");
    QTest::addColumn<int>("style");
    const int vertex = int(Source::VertexDepth);
    const int cell = int(Source::CellDepth);
    const int colors = int(Kind::Colors);
    const int bands = int(Kind::Bands);
    const int lines = int(Kind::Isolines);
    QTest::newRow("vertex-colors") << QList<int>{vertex} << QList<int>{colors} << 0;
    QTest::newRow("vertex-colors-log") << QList<int>{vertex} << QList<int>{colors} << 1;
    QTest::newRow("vertex-colors-log-range") << QList<int>{vertex} << QList<int>{colors} << 2;
    QTest::newRow("vertex-colors-range") << QList<int>{vertex} << QList<int>{colors} << 3;
    QTest::newRow("vertex-bands") << QList<int>{vertex} << QList<int>{bands} << 0;
    QTest::newRow("vertex-isolines") << QList<int>{vertex} << QList<int>{lines} << 0;
    QTest::newRow("cell-colors") << QList<int>{cell} << QList<int>{colors} << 0;
    QTest::newRow("cell-colors-range") << QList<int>{cell} << QList<int>{colors} << 3;
    QTest::newRow("cell-bands") << QList<int>{cell} << QList<int>{bands} << 0;
    QTest::newRow("three-sources")
        << QList<int>{cell, vertex, vertex} << QList<int>{bands, colors, lines} << 0;
}

void TestSceneMeshValues::theLocatorShadesTheValuesLikeTheCorners()
{
    // S3 Slice C: mesh_locate.frag reads a VertexDepth layer's three corner depths through the
    // record's vertex ids and a CellDepth layer's depth through the cell, shades them by the
    // field rules (the ramp table for Colors) and draws nothing where the cell is hidden or no
    // corner is above the cutoff: the picture of the same displays expanded to corners on the
    // CPU, from the three cameras, by the existing rule.
    QFETCH(QList<int>, sources);
    QFETCH(QList<int>, kinds);
    QFETCH(int, style);
    Scene scene;
    scene.quads = true;
    QString error;
    const bool opened = scene.open(&error);
    if (!opened && error.isEmpty())
        QSKIP("no device or fixture");
    QVERIFY2(opened, qPrintable(error));
    scene.colors = unfilled(*scene.colors);
    const std::shared_ptr<FastSurfaceValues> values = syntheticValues(scene.topology, 0.0);
    const std::shared_ptr<const MeshValuesSnapshot> snapshot =
        snapshotOf(values, scene.topology, 0);
    std::vector<MeshFieldLayer> gpuLayers;
    std::vector<MeshFieldLayer> cpuLayers;
    for (int i = 0; i < sources.size(); ++i) {
        gpuLayers.push_back(sourceLayer(Source(sources[i]), Kind(kinds[i]), style));
        cpuLayers.push_back(meshFieldAsCorners(gpuLayers.back(), *values, scene.topology));
        QCOMPARE(cpuLayers.back().source, Source::Corners);
        QCOMPARE(cpuLayers.back().values.size(), scene.topology.triangles.size());
    }
    const auto gpuFields = fieldsOf(gpuLayers, scene.topology, 0);
    const auto cpuFields = fieldsOf(cpuLayers, scene.topology, 0);

    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/shade-") +
                        QLatin1String(QTest::currentDataTag());
    QDir().mkpath(dir);
    const auto compare = [&](const char *view) {
        const GlobeRenderer::FrameInput input = inputFor(scene.camera);
        QImage bare, fromCorners, fromValues;
        MeshPass::Stats corners, located;
        QVERIFY2(scene.draw(input, 0, &bare, nullptr), "the terrain did not draw");
        QVERIFY2(drawValues(scene, input, nullptr, cpuFields, &fromCorners, &corners),
                 "the corners did not draw");
        QVERIFY2(drawValues(scene, input, snapshot, gpuFields, &fromValues, &located),
                 "the values did not draw");
        QVERIFY2(corners.locator && located.locator, "a drawing did not use the locator");
        QCOMPARE(corners.fieldLayers, sources.size());
        QCOMPARE(located.fieldLayers, sources.size());
        QVERIFY2(!located.uploadsPending, "the values were still uploading at the last frame");
        fromCorners.save(dir + QStringLiteral("/%1-corners.png").arg(QLatin1String(view)));
        fromValues.save(dir + QStringLiteral("/%1-values.png").arg(QLatin1String(view)));
        differenceImage(fromValues, fromCorners, 8)
            .save(dir + QStringLiteral("/%1-difference.png").arg(QLatin1String(view)));
        const QImage bareBlur = boxBlurred(bare);
        const QImage cornersBlur = boxBlurred(fromCorners);
        const QImage valuesBlur = boxBlurred(fromValues);
        const int footprint = differing(cornersBlur, bareBlur, 2);
        const int differ = differing(valuesBlur, cornersBlur, 8);
        qInfo("%s: footprint %d px, %d differ by more than 8 levels blurred (%.2f %%; %d raw)",
              view, footprint, differ, footprint > 0 ? 100.0 * differ / footprint : 0.0,
              differing(fromValues, fromCorners, 8));
        QVERIFY2(footprint > 1000, "the corners painted almost nothing");
        QVERIFY2(differ <= footprint / 100,
                 qPrintable(QStringLiteral("%1: %2 of %3 footprint pixels differ")
                                .arg(QLatin1String(view))
                                .arg(differ)
                                .arg(footprint)));
    };
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    compare("overview");
    if (QTest::currentTestFailed())
        return;
    scene.camera.lookAt(scene.corner, 60.0, 35.0, 70.0);
    compare("street");
    if (QTest::currentTestFailed())
        return;
    scene.camera.lookAt(scene.center, 0.25 * scene.diagonal, 37.0, 60.0);
    compare("orbit");
}

void TestSceneMeshValues::aStepUploadsTheValuesOnly()
{
    // S3 Slice B: a step is a new values snapshot: the pass writes the cell values (8 bytes a
    // cell) and the vertex depths (4 a vertex) and the field blocks and ramps, no cell colors,
    // no geometry, no locator tables. A new fields snapshot over the same values (a style
    // change) writes the blocks and ramps alone: no per-cell byte.
    Scene scene;
    scene.quads = true;
    QString error;
    const bool opened = scene.open(&error);
    if (!opened && error.isEmpty())
        QSKIP("no device or fixture");
    QVERIFY2(opened, qPrintable(error));
    scene.colors = unfilled(*scene.colors);
    const int cells = scene.topology.cellCount;
    const int vertices = scene.topology.scene.size();
    const qint64 perLayer = 32 * 1024; // the Field block and the ramp, with room to spare
    const auto layers = [&] {
        return std::vector<MeshFieldLayer>{sourceLayer(Source::VertexDepth, Kind::Colors),
                                           sourceLayer(Source::CellDepth, Kind::Bands)};
    };
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);

    Session session(scene);
    session.mesh->setValues(snapshotOf(syntheticValues(scene.topology, 0.0), scene.topology, 0));
    session.mesh->setFields(fieldsOf(layers(), scene.topology, 0));
    QVERIFY2(session.settle(input, 60), "the first step never settled");

    // The step.
    std::vector<MeshPass::Stats> frames;
    session.mesh->setValues(snapshotOf(syntheticValues(scene.topology, 0.3), scene.topology, 1));
    session.mesh->setFields(fieldsOf(layers(), scene.topology, 1));
    QVERIFY2(session.settle(input, 60, &frames), "the step never settled");
    qint64 uploaded = 0;
    bool values = false;
    for (const MeshPass::Stats &s : frames) {
        uploaded += s.uploadedBytes;
        values = values || s.uploadedValues;
        QVERIFY2(!s.uploadedColors, "the step wrote the cell colors");
        QVERIFY2(!s.uploadedGeometry, "the step wrote the geometry");
        QVERIFY2(!s.uploadedLocator, "the step wrote the locator's tables");
        QVERIFY2(!s.uploadedSelection, "the step wrote the selection");
    }
    const qint64 valueBytes = 8 * qint64(cells) + 4 * qint64(vertices);
    qInfo("step: %zu frames, %lld bytes uploaded for %d cells and %d vertices (values %lld)",
          frames.size(), uploaded, cells, vertices, valueBytes);
    QVERIFY2(values, "the step uploaded no values");
    QVERIFY2(uploaded <= valueBytes + 2 * perLayer,
             qPrintable(QStringLiteral("%1 bytes uploaded at the step, over %2")
                            .arg(uploaded)
                            .arg(valueBytes + 2 * perLayer)));

    // A style change over the same values.
    frames.clear();
    std::vector<MeshFieldLayer> restyled = layers();
    restyled[0] = sourceLayer(Source::VertexDepth, Kind::Colors, true);
    session.mesh->setFields(fieldsOf(restyled, scene.topology, 1));
    QVERIFY2(session.settle(input, 60, &frames), "the style change never settled");
    uploaded = 0;
    for (const MeshPass::Stats &s : frames) {
        uploaded += s.uploadedBytes;
        QVERIFY2(!s.uploadedValues, "the style change wrote the values");
        QVERIFY2(!s.uploadedColors, "the style change wrote the cell colors");
    }
    qInfo("style change: %zu frames, %lld bytes uploaded", frames.size(), uploaded);
    QVERIFY2(uploaded <= 2 * perLayer,
             qPrintable(QStringLiteral("%1 bytes uploaded at a style change").arg(uploaded)));
}

void TestSceneMeshValues::uploadsAreSlicedAndTheLatestStepWins()
{
    // S3 Slice B: the values go up in slices of at most the upload budget a frame, into back
    // textures; the drawing reads the old step until the new one is whole, and a newer step
    // arriving mid-way restarts the slices: it is the one shown at the end. Once with a layer
    // read from the vertex depths and once from the cell depths: the cells' rows go up first,
    // and a vertex layer reads them for the hidden bit alone (the same at every step), so a
    // newer step continuing an older one's slices shows only through the cell layer.
    Scene scene;
    scene.quads = true;
    QString error;
    const bool opened = scene.open(&error);
    if (!opened && error.isEmpty())
        QSKIP("no device or fixture");
    QVERIFY2(opened, qPrintable(error));
    scene.colors = unfilled(*scene.colors);
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    const auto step = [&](double offset, int time) {
        return snapshotOf(syntheticValues(scene.topology, offset), scene.topology, time);
    };
    const auto first = step(0.0, 0);
    const auto second = step(0.4, 1);
    const auto third = step(0.8, 2);
    const auto latestWins = [&](Source source, const char *tag) {
        const std::vector<MeshFieldLayer> layers{sourceLayer(source, Kind::Colors)};
        const auto fields = fieldsOf(layers, scene.topology, 0);

        // The references: each step whole, under the default budget.
        QImage firstWhole, thirdWhole;
        QVERIFY(drawValues(scene, input, first, fields, &firstWhole, nullptr));
        QVERIFY(drawValues(scene, input, third, fields, &thirdWhole, nullptr));
        QVERIFY2(differing(firstWhole, thirdWhole, 8) > 1000, "the steps look alike");

        Session session(scene);
        session.mesh->setUploadBudget(8 * 1024); // 3,600 cells x 4 B + 3,721 vertices x 4 B: frames
        session.mesh->setValues(first);
        session.mesh->setFields(fields);
        std::vector<MeshPass::Stats> frames;
        QVERIFY2(session.settle(input, 60, &frames), "the first step never settled");
        qInfo("%s: the first step took %zu frames under the budget", tag, frames.size());
        QVERIFY2(frames.size() >= 3, "the budget sliced nothing");
        QImage shown;
        QVERIFY(session.frame(input, &shown, nullptr));
        QCOMPARE(differing(shown, firstWhole, 2), 0);

        // The second step: one frame in, still the first on screen.
        session.mesh->setValues(second);
        MeshPass::Stats stats;
        QVERIFY(session.frame(input, &shown, &stats));
        QVERIFY2(stats.uploadsPending, "the second step went up in one frame");
        QVERIFY2(stats.uploadedValues, "the second step's first frame uploaded nothing");
        QCOMPARE(differing(shown, firstWhole, 2), 0);

        // The third arrives before the second is whole: the first stays shown until the third
        // is, and the third is whole, no row of the second in it.
        session.mesh->setValues(third);
        QVERIFY(session.frame(input, &shown, &stats));
        QVERIFY2(stats.uploadsPending, "the third step went up in one frame");
        QCOMPARE(differing(shown, firstWhole, 2), 0);
        frames.clear();
        QVERIFY2(session.settle(input, 60, &frames), "the third step never settled");
        QVERIFY(session.frame(input, &shown, &stats));
        QVERIFY(!stats.uploadsPending);
        shown.save(QStringLiteral(SCENE_TEST_OUTPUT) +
                   QStringLiteral("/sliced-third-%1.png").arg(QLatin1String(tag)));
        thirdWhole.save(QStringLiteral(SCENE_TEST_OUTPUT) +
                        QStringLiteral("/sliced-third-whole-%1.png").arg(QLatin1String(tag)));
        QCOMPARE(differing(shown, thirdWhole, 2), 0);

        // The values dropped (the layer left the fast regime, or the results): the layer draws
        // nothing and no released texture stays bound: the drawing of no values at all.
        QImage none;
        QVERIFY(drawValues(scene, input, nullptr, fields, &none, nullptr));
        session.mesh->setValues(nullptr);
        QVERIFY(session.frame(input, &shown, &stats));
        QVERIFY(!stats.uploadsPending);
        QVERIFY(session.frame(input, &shown, &stats));
        QCOMPARE(differing(shown, none, 2), 0);
        QVERIFY2(differing(none, thirdWhole, 8) > 1000, "the dropped values still show");
    };
    latestWins(Source::VertexDepth, "vertex");
    if (QTest::currentTestFailed())
        return;
    latestWins(Source::CellDepth, "cell");
}

void TestSceneMeshValues::theValuesWaitForTheLocatorsFirstFrame()
{
    // Long frames Step 3 (2026-12-20): a step's values go up from the frame after the locator
    // first draws, never in a frame that wrote the locator's tables or the per-cell textures:
    // at 10M quads that frame carried a slice of them (~8 ms of the 46-104 ms).
    Scene scene;
    scene.quads = true;
    QString error;
    const bool opened = scene.open(&error);
    if (!opened && error.isEmpty())
        QSKIP("no device or fixture");
    QVERIFY2(opened, qPrintable(error));
    scene.colors = unfilled(*scene.colors);
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    const auto values = snapshotOf(syntheticValues(scene.topology, 0.0), scene.topology, 0);
    const std::vector<MeshFieldLayer> layers{sourceLayer(Source::CellDepth, Kind::Colors)};
    const auto fields = fieldsOf(layers, scene.topology, 0);
    QImage whole;
    QVERIFY(drawValues(scene, input, values, fields, &whole, nullptr));

    // The default budget: a fixture this small fills in a frame.
    Session session(scene);
    session.mesh->setValues(values);
    session.mesh->setFields(fields);
    std::vector<MeshPass::Stats> frames;
    QVERIFY2(session.settle(input, 60, &frames), "the step never settled");
    bool drew = false;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const MeshPass::Stats &s = frames[i];
        QVERIFY2(!s.uploadedValues || (s.locatorBytes == 0 && s.cellBytes == 0),
                 qPrintable(QStringLiteral("frame %1 wrote values with %2 bytes of tables and %3 "
                                           "of per-cell textures")
                                .arg(i + 1)
                                .arg(s.locatorBytes)
                                .arg(s.cellBytes)));
        if (s.locator && !drew) {
            drew = true;
            QVERIFY2(!s.uploadedValues, "the frame the locator first drew wrote values");
        }
    }
    QVERIFY2(drew, "the locator never drew");
    QImage shown;
    QVERIFY(session.frame(input, &shown, nullptr));
    QCOMPARE(differing(shown, whole, 2), 0);
}

void TestSceneMeshValues::theMarksMayGoWhileTheCellsLoad()
{
    // A new mesh's per-cell textures go up over several frames, and until they are whole the pass
    // still counts the old marks (selected edges, the boundary conditions' ring). The selection
    // cleared with the new mesh left those counts reading a snapshot that was gone: a crash.
    Scene scene;
    scene.quads = true;
    QString error;
    const bool opened = scene.open(&error);
    if (!opened && error.isEmpty())
        QSKIP("no device or fixture");
    QVERIFY2(opened, qPrintable(error));
    scene.camera.setMode(Mode::Perspective);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 7.0, 8.0);
    const GlobeRenderer::FrameInput input = inputFor(scene.camera);
    const int edges = int(scene.bare->edgeSlopes.size());
    QVERIFY(edges > 0);
    auto marks = std::make_shared<MeshSelectionSnapshot>(*scene.selection);
    marks->edgeFlags.assign(std::size_t(edges), quint8(1 | 1 << 1)); // selected, ring code 1
    marks->selectedEdges = edges;
    marks->ringEdges = edges;
    marks->revision = ++g_revision;

    Session session(scene);
    session.mesh->setUploadBudget(8 * 1024);
    session.mesh->setSelection(marks);
    QVERIFY2(session.settle(input, 200), "the first mesh never settled");
    QCOMPARE(session.mesh->stats().selectedEdges, edges);
    QCOMPARE(session.mesh->stats().ringEdges, edges);

    // The mesh built again (an edit, another placement), its marks cleared at the same time.
    const auto locator = buildMeshLocator(scene.topology, *scene.frame, &scene.relief);
    session.mesh->setMesh(buildMeshSnapshot(*scene.loaded.results, *scene.frame, &scene.relief,
                                            MeshGroundGeometry::Locator));
    session.mesh->setLocator(locator);
    session.mesh->setLocatorBands(buildMeshLocatorBands(*locator, scene.relief));
    session.mesh->setSelection(nullptr);
    std::vector<MeshPass::Stats> frames;
    QVERIFY2(session.settle(input, 200, &frames), "the second mesh never settled");
    QVERIFY2(frames.size() >= 3, "the budget sliced nothing");
    QCOMPARE(frames.back().selectedEdges, 0);
    QCOMPARE(frames.back().ringEdges, 0);
}

void TestSceneMeshValues::aDepthStepLeavesTheCellColorsAlone()
{
    // S3 Slice D: in the view, with the mesh on the Ground (its bed) in the fast regime, a step
    // refreshes the values snapshot and the fields (no arrays) and leaves the cell colors as
    // they are: the same object, no color build. S4 (2026-12-12): at the bed the geometry is
    // bare and owns its depth, the locator paints it, so the step takes the values there too.
    OpenSWMMVisWorkspace *ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
    auto *window = new SWMMVisProjectWindow(ws, fixture(QStringLiteral("mesh2d.inp")), nullptr);
    QList<QString> warnings, errors;
    if (!QFileInfo::exists(fixture(QStringLiteral("mesh2d.inp"))))
        QSKIP("no fixture");
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    window->resize(900, 700);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
    GlobeView *globe = window->globeView();
    QTest::qWait(50);
    QVERIFY(globe && globe->frame() && globe->frame()->isGlobe());
    auto source = std::make_unique<HDF5Mesh2DSource>();
    QVERIFY(source->open(fixture(QStringLiteral("mesh2d.2d.h5"))));
    auto *results = new SWMM2DResultsLayer(QStringLiteral("2D Results"), nullptr);
    results->setFallbackCoordinateScale(1.0);
    results->setFastSurfaceCellsForTests(100); // the fixture's 800 cells take the fast surface
    results->setAsyncSurface(true);
    results->setSource(std::move(source));
    results->setSRS(new SpatialReferenceSystem(*window->modelLayer()->srs(), results), true);
    window->canvas()->addLayer(results, false);
    QVERIFY(QTest::qWaitFor([&] { return results->cellCount() == 800; }, 10000));
    QVERIFY(QTest::qWaitFor([&] { return globe->mesh() && globe->meshColors(); }, 10000));

    // On the Ground (the bed): the locator, and the values with the first fast frame.
    TerrainDisplayModel *display = window->terrainDisplay();
    display->setMeshPlacement(MeshPlacement::Draped);
    QTRY_VERIFY2(globe->mesh() && globe->mesh()->onGround, "the mesh is not on the ground");
    QTRY_VERIFY2(globe->meshLocator() != nullptr, "no locator on the ground");
    QVERIFY2(showFastFrame(*results, 1), "no fast frame at step 1");
    QTRY_VERIFY2(globe->meshValues() && globe->meshValues()->time == 1,
                 "the view holds no values of step 1");
    const std::shared_ptr<const MeshColorsSnapshot> before = globe->meshColors();
    QVERIFY(before);
    QVERIFY2(!before->stepsWithTime, "the cell colors step with time on the ground");
    const quint64 builds = globe->meshColorBuilds();

    // The step.
    QVERIFY2(showFastFrame(*results, kWetTime), "no fast frame at the wet step");
    QTRY_VERIFY2(globe->meshValues() && globe->meshValues()->time == kWetTime,
                 "the view did not take the step's values");
    QVERIFY2(globe->meshColors() == before, "the step rebuilt the cell colors");
    QCOMPARE(globe->meshColorBuilds(), builds);
    const auto fields = globe->meshFields();
    QVERIFY2(fields, "no fields at the wet step");
    QCOMPARE(fields->time, kWetTime);
    for (const MeshFieldLayer &field : fields->layers) {
        QVERIFY2(field.source != Source::Corners,
                 qPrintable(field.rowId + QStringLiteral(" is a corners layer on the ground")));
        QVERIFY2(field.values.empty() && field.colors.empty(),
                 qPrintable(field.rowId + QStringLiteral(" carries arrays")));
    }
    QCOMPARE(globe->meshValues()->values, results->fastSurfaceValues());
    QTest::qWait(100);
    QVERIFY2(globe->sceneItem()->meshValues() == globe->meshValues(),
             "the item does not hold the values");

    // At the bed (S4): the bare geometry owns its depth, the locator paints it from the values:
    // the values follow the placement, the step takes them and leaves the colors alone.
    display->setMeshPlacement(MeshPlacement::AtBed);
    QTRY_VERIFY(globe->mesh() && !globe->mesh()->onGround);
    QVERIFY2(globe->mesh()->ownDepth && globe->mesh()->chunks.empty(),
             "the geometry at the bed carries triangles");
    QTRY_VERIFY2(globe->meshLocator() != nullptr, "no locator at the bed");
    QTRY_VERIFY2(globe->meshValues() && globe->meshValues()->time == kWetTime,
                 "the view holds no values at the bed");
    const auto atBed = globe->meshColors();
    QVERIFY(atBed);
    QVERIFY2(!atBed->stepsWithTime, "the cell colors step with time at the bed");
    const quint64 bedBuilds = globe->meshColorBuilds();
    QVERIFY2(showFastFrame(*results, 2), "no fast frame at step 2");
    QTRY_VERIFY2(globe->meshValues() && globe->meshValues()->time == 2,
                 "the step at the bed did not take the values");
    QVERIFY2(globe->meshColors() == atBed, "the step at the bed rebuilt the cell colors");
    QCOMPARE(globe->meshColorBuilds(), bedBuilds);
    if (const auto bedFields = globe->meshFields())
        for (const MeshFieldLayer &field : bedFields->layers)
            QVERIFY2(field.source != Source::Corners && field.values.empty(),
                     qPrintable(field.rowId + QStringLiteral(" is a corners layer at the bed")));
    delete window;
}

void TestSceneMeshValues::aCornerStepRedrawsOnTheTerrain_data()
{
    QTest::addColumn<double>("opacity");
    QTest::addColumn<bool>("tint");
    QTest::newRow("solid ground") << 1.0 << false;
    // The owner's Bellinge display: a see-through ground, hillshade and the elevation tint.
    QTest::newRow("see-through tinted ground") << 0.45 << true;
}

void TestSceneMeshValues::aCornerStepRedrawsOnTheTerrain()
{
    QFETCH(double, opacity);
    QFETCH(bool, tint);
    // Owner 2026-12-12 (live run, mesh Draped on a terrain, below the fast regime): the 3D time
    // advanced while the depth stayed. A step there is new cell colors and new corner fields
    // (the arrays) on the pass that drew the last step: the picture must be the step's, as a
    // fresh pass draws it.
    Scene scene;
    QString error;
    const bool opened = scene.open(&error);
    if (!opened && error.isEmpty())
        QSKIP("no device or fixture");
    QVERIFY2(opened, qPrintable(error));
    SWMM2DResultsLayer &results = *scene.loaded.results;
    const auto stepTo = [&](int time) {
        results.setCurrentTimeIndex(time);
        return QTest::qWaitFor(
            [&] { return results.currentTimeIndex() == time && !results.surfaceBusy(); }, 30000);
    };
    struct Step {
        std::shared_ptr<const MeshColorsSnapshot> colors;
        std::shared_ptr<const MeshFieldsSnapshot> fields;
    };
    const auto stepAt = [&](int time) {
        Step step;
        if (!stepTo(time))
            return step;
        step.colors = scene.plainColors(true);
        step.fields = buildMeshFields(results, false);
        return step;
    };
    const Step before = stepAt(kWetTime - 1);
    const Step after = stepAt(kWetTime);
    QVERIFY2(before.colors && before.fields && after.colors && after.fields, "no step");
    QVERIFY2(!after.fields->layers.empty(), "no field at the wet step");
    for (const MeshFieldLayer &field : after.fields->layers)
        QVERIFY2(field.source == Source::Corners,
                 qPrintable(field.rowId + QStringLiteral(" is not a corners layer")));
    scene.camera.setMode(Mode::Plan);
    scene.camera.lookAt(scene.center, 0.7 * scene.diagonal, 0.0, 0.0);
    GlobeRenderer::FrameInput input = inputFor(scene.camera);
    input.opacity = opacity;
    input.hillshade = true;
    input.elevationTint = tint;
    const auto drawn = [&](Session &session, const Step &step, QImage *image) {
        session.mesh->setColors(step.colors);
        session.mesh->setEdgeStyle(step.colors->edgeWidth, step.colors->edgeColor);
        session.mesh->setFields(step.fields);
        return session.settle(input, 60) && session.frame(input, image, nullptr);
    };
    QImage fresh;
    QImage first;
    QImage stepped;
    {
        scene.colors = after.colors;
        Session session(scene);
        QVERIFY2(drawn(session, after, &fresh), "the fresh pass drew nothing");
        QVERIFY2(session.mesh->stats().locator, "not drawn by the locator");
    }
    {
        scene.colors = before.colors;
        Session session(scene);
        QVERIFY2(drawn(session, before, &first), "the first step drew nothing");
        QVERIFY2(drawn(session, after, &stepped), "the step drew nothing");
    }
    const QString dir =
        QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/corner_step/") +
        QString::fromLatin1(QTest::currentDataTag()).replace(QLatin1Char(' '), QLatin1Char('_'));
    QDir().mkpath(dir);
    fresh.save(dir + QStringLiteral("/fresh.png"));
    first.save(dir + QStringLiteral("/first.png"));
    stepped.save(dir + QStringLiteral("/stepped.png"));
    const int shown = differing(first, fresh, 2);
    const int stale = differing(stepped, fresh, 2);
    qInfo("the step changes %d pixels; the stepped pass differs from a fresh one at %d", shown,
          stale);
    QVERIFY2(shown > 200, "the two steps look alike: no test");
    QVERIFY2(stale == 0, "the pass that drew the last step does not show this one");
}

QTEST_MAIN(TestSceneMeshValues)
void TestSceneMeshValues::theStepCapturedIsTheLayers_data()
{
    QTest::addColumn<bool>("fast");
    QTest::newRow("fitted") << false;
    QTest::newRow("fast") << true;
}

void TestSceneMeshValues::theStepCapturedIsTheLayers()
{
    // Scalability S5e (2026-12-13): the water's levels were built from the layer in the 3D view's
    // pass at every step (0.6 s of the GUI thread at 10M cells). A worker builds them from what
    // the step gives, taken on the GUI thread: each cell's depth and velocity as its first
    // display triangle carries them, bit for bit, in both regimes; a fast surface's depths are
    // its own, not a copy.
    QFETCH(bool, fast);
    Loaded loaded;
    QString error;
    const bool opened = loaded.open(fixture(QStringLiteral("mesh2d.inp")),
                                    fixture(QStringLiteral("mesh2d.2d.h5")), &error);
    if (!opened && error.isEmpty())
        QSKIP("no fixture");
    QVERIFY2(opened, qPrintable(error));
    SWMM2DResultsLayer &layer = *loaded.results;
    layer.setAsyncSurface(true);
    layer.setCurrentTimeIndex(kWetTime);
    QVERIFY(QTest::qWaitFor(
        [&] { return layer.currentTimeIndex() == kWetTime && !layer.surfaceBusy(); }, 30000));
    if (fast) {
        layer.setFastSurfaceCellsForTests(100);
        QVERIFY2(showFastFrame(layer, 0), "no fast frame at step 0");
        QVERIFY2(showFastFrame(layer, kWetTime), "no fast frame at the wet step");
    } else {
        QVERIFY2(!layer.fastSurfaceValues(), "the fitted frame is a fast surface");
    }

    const WaterStep step = captureWaterStep(layer);
    QCOMPARE(step.time, kWetTime);
    QCOMPARE(step.frameRevision, layer.frameRevision());
    QCOMPARE(step.geomRevision, layer.geomRevision());
    QCOMPARE(step.dryDepth, layer.dryDepth());
    const int cells = layer.cellCount();
    QVERIFY2(step.depth && step.depth->size() == std::size_t(cells), "the step has no depths");
    if (fast)
        QVERIFY2(step.depth->data() == layer.fastSurfaceValues()->cellDepth.data(),
                 "the fast surface's depths were copied");
    const std::vector<int> &range = layer.cellTriRange();
    int moving = 0;
    int wet = 0;
    for (int c = 0; c < cells; ++c) {
        if (range[std::size_t(c) + 1] <= range[std::size_t(c)])
            continue; // no triangle: no depth to carry (the levels skip the cell)
        const int t = range[std::size_t(c)];
        const SWMM2DResultsLayer::SceneTri &tri = layer.m_sceneTris[t];
        QVERIFY2(sameBits((*step.depth)[std::size_t(c)], layer.sceneTriangleDepth(t)),
                 qPrintable(QStringLiteral("cell %1's depth is not its triangle's").arg(c)));
        const float vx = step.velocity ? (*step.velocity)[0][std::size_t(c)] : 0.0f;
        const float vy = step.velocity ? (*step.velocity)[1][std::size_t(c)] : 0.0f;
        QVERIFY2(sameBits(vx, tri.vx) && sameBits(vy, tri.vy),
                 qPrintable(QStringLiteral("cell %1's velocity is not its triangle's").arg(c)));
        if (tri.vx != 0.0f || tri.vy != 0.0f)
            ++moving;
        if (layer.sceneTriangleDepth(t) > 0.0f)
            ++wet;
    }
    // A fast frame's triangles carry no velocity (its cells have no fitted surface, which the
    // layer's velocities ask for): there the depths are what is checked.
    QVERIFY2(wet > 0 && (fast || moving > 0),
             qPrintable(QStringLiteral("%1 wet and %2 moving cells: nothing was checked")
                            .arg(wet)
                            .arg(moving)));

    // 2026-12-27: the step also carries the surface the layer displays, and the water's levels
    // are that surface in both regimes: a fast surface's values are shared, a fitted surface's
    // corner depths copied. At every vertex the water stands at the mean of the corner depths
    // the cells drawn there display, and a vertex of no drawn cell has no water.
    QVERIFY2(fast ? step.fast == layer.fastSurfaceValues() && !step.corners
                  : step.corners && !step.fast,
             "the step does not carry the displayed surface");
    const auto levels = buildWaterLevels(layer, step);
    QVERIFY(levels);
    const std::vector<std::array<float, 3>> *fastCorners = layer.fastSceneCorners();
    QCOMPARE(fastCorners != nullptr, fast);
    const auto &tris = layer.triVertexIndices();
    const std::size_t vertices = layer.vertexBedElevations().size();
    std::vector<double> sum(vertices, 0.0);
    std::vector<int> shares(vertices, 0);
    for (int c = 0; c < cells; ++c)
        for (const int v : layer.cellVertexIndices()[std::size_t(c)])
            for (int t = range[std::size_t(c)]; v >= 0 && t < range[std::size_t(c) + 1]; ++t) {
                const SWMM2DResultsLayer::SceneTri &tri = layer.m_sceneTris[t];
                const std::array<float, 3> shown =
                    fastCorners ? (*fastCorners)[std::size_t(t)]
                                : std::array<float, 3>{tri.dv0, tri.dv1, tri.dv2};
                const std::array<int, 3> &at = tris[std::size_t(t)];
                const auto k = std::size_t(std::find(at.begin(), at.end(), v) - at.begin());
                if (k < 3 && std::isfinite(shown[0]) && std::isfinite(shown[1]) &&
                    std::isfinite(shown[2])) {
                    sum[std::size_t(v)] += double(shown[k]);
                    ++shares[std::size_t(v)];
                    break;
                }
            }
    int with = 0;
    int without = 0;
    for (std::size_t v = 0; v < vertices; ++v) {
        const float *texel = &levels->texels[v * 4];
        if (shares[v] == 0) {
            QVERIFY2(texel[3] == 0.0f && !std::isfinite(texel[0]),
                     qPrintable(QStringLiteral("vertex %1 of no drawn cell has water").arg(v)));
            ++without;
            continue;
        }
        QVERIFY2(texel[3] == 1.0f && std::abs(double(texel[0]) - sum[v] / shares[v]) < 1e-5,
                 qPrintable(QStringLiteral("vertex %1 stands %2 m deep, its cells display %3 m")
                                .arg(v)
                                .arg(texel[0])
                                .arg(sum[v] / shares[v])));
        ++with;
    }
    QVERIFY2(with > 0 && without > 0,
             qPrintable(QStringLiteral("%1 vertices with water, %2 without: one side unchecked")
                            .arg(with)
                            .arg(without)));

    // Read-only: the next frame computes its own; the step keeps what it was taken with (a
    // fast frame has no flux: its triangles' velocities are wiped, and the step has none).
    QVERIFY2(fast || step.velocity, "the flowing step has no velocities");
    const std::vector<float> depth = *step.depth;
    const std::array<std::vector<float>, 2> velocity =
        step.velocity ? *step.velocity : std::array<std::vector<float>, 2>{};
    if (fast) {
        QVERIFY2(showFastFrame(layer, 1), "no fast frame at step 1");
    } else {
        layer.setCurrentTimeIndex(1);
        QVERIFY(QTest::qWaitFor(
            [&] { return layer.currentTimeIndex() == 1 && !layer.surfaceBusy(); }, 30000));
    }
    const WaterStep next = captureWaterStep(layer);
    QVERIFY2(!step.velocity || next.velocity != step.velocity,
             "the next frame kept the step's velocities");
    const auto same = [](const std::vector<float> &a, const std::vector<float> &b) {
        return a.size() == b.size() &&
               std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
    };
    QVERIFY2(same(*step.depth, depth), "the next frame changed the step's depths");
    QVERIFY2(!step.velocity ||
                 (same((*step.velocity)[0], velocity[0]) && same((*step.velocity)[1], velocity[1])),
             "the next frame changed the step's velocities");
}

#include "test_scene_mesh_values.moc"
