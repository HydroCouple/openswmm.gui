/**
 * @file      test_scene_extrusion.cpp
 * @brief     3D globe viewer: subcatchments extruded to a height that encodes an attribute or a
 *            result at the step (owner 2026-12-09).
 * @details   workplans/3D_GLOBE_VIEWER_FULLNESS_EXTRUSION_2026-12-09.md, Part B, on
 *            tests/gui/data/scene_network.inp (S1: 2 ha, 50 % impervious):
 *            EX1. the Subcatchments symbol's "Extrusion (3D)" fields: saved with the project, and
 *                 a symbol editor group for that kind only, live both ways with the layer.
 *            EX1/EX3. the prisms: S1's cap is its 2D fill's triangles, its walls two per ring edge,
 *                 the rims in the kind's outline; none while off or hidden.
 *            EX2. the heights: over a plateau the cap at the mean ground, the walls under the
 *                 lowest, the lift the value's height (proportional, fixed, sqrt, log; exaggerated
 *                 with the relief); a result at the step over the run's range.
 *            EX4. the cap at its height in its exact fill color, the wall shaded (offscreen).
 *            EX5. on, the subcatchments' ground decal (fill and ring, W) is left out; the outlet
 *                 line stays.
 *            EX6. the prism under a pixel.
 *            Rendering needs a device with texture arrays (Metal on macOS); without one the
 *            offscreen case skips.
 *            Images and saved projects go to SCENE_TEST_OUTPUT/extrusion.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmmelementsymboladapter.h"
#include "layers/swmmmodellayer.h"
#include "project/openswmmvisworkspace.h"
#include "project/projectserializer.h"
#include "layers/swmmresultslayer.h"
#include "map/mapcanvas.h"
#include "render/subcatchmentgeometry.h"
#include "render/sublayers/feature/featuresublayer.h"
#include "render/sublayers/feature/featuresublayerstyle.h"
#include "scene/catchmentsnapshot.h"
#include "scene/extrusionpass.h"
#include "scene/extrusionsnapshot.h"
#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/heightfield.h"
#include "scene/networksnapshot.h"
#include "scene/scenecameramodel.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/editors/swmmelementsymboleditor.h"
#include "ui/widgets/colorbutton.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QGroupBox>
#include <QOffscreenSurface>
#include <QScopeGuard>
#include <QTest>

#include <rhi/qrhi.h>

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_output.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <set>

using namespace openswmmvis::scene;
using Mode = SceneCameraModel::Mode;

namespace
{

QString fixture(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."))).filePath(name);
}

QString outputDir()
{
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/extrusion");
    QDir().mkpath(dir);
    return dir;
}

/*! \brief A canvas position (EPSG:3857, the canvas CRS), as test_scene_network's. */
struct Place {
    const char *name;
    double x;
    double y;
};
/*! \brief scene_network.inp's S1, a 150 x 150 canvas-unit square. */
constexpr Place kOutline[] = {{"S1", 1160800.0, 7429800.0},
                              {"S1", 1160950.0, 7429800.0},
                              {"S1", 1160950.0, 7429950.0},
                              {"S1", 1160800.0, 7429950.0}};

/*! \brief \p place at \p height meters over the ellipsoid. */
Vec3d worldAt(const GeoFrame &frame, const Place &place, double height)
{
    Vec3d w;
    if (!frame.canvasToWorld(place.x, place.y, height, w))
        return Vec3d(qQNaN(), qQNaN(), qQNaN());
    return w;
}

QColor unpack(quint32 c)
{
    return QColor(int(c & 0xff), int((c >> 8) & 0xff), int((c >> 16) & 0xff), int(c >> 24));
}

int colorDistance(const QColor &a, const QColor &b)
{
    return std::max({std::abs(a.red() - b.red()), std::abs(a.green() - b.green()),
                     std::abs(a.blue() - b.blue())});
}

struct Device {
    std::unique_ptr<QOffscreenSurface> surface;
    std::unique_ptr<QRhi> rhi; // Last, so it goes first.
};

/*! \brief test_scene_network.cpp's device: Metal on macOS, else GL with texture arrays. */
Device openDevice()
{
    Device device;
#if defined(Q_OS_MACOS)
    QRhiMetalInitParams metal;
    device.rhi.reset(QRhi::create(QRhi::Metal, &metal));
#endif
    if (!device.rhi) {
        QSurfaceFormat format = QSurfaceFormat::defaultFormat();
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        device.surface.reset(QRhiGles2InitParams::newFallbackSurface(format));
        QRhiGles2InitParams gles;
        gles.format = format;
        gles.fallbackSurface = device.surface.get();
        device.rhi.reset(QRhi::create(QRhi::OpenGLES2, &gles));
    }
    if (device.rhi && !device.rhi->isFeatureSupported(QRhi::TextureArrays))
        device.rhi.reset();
    return device;
}

/*! \brief test_scene_network.cpp's offscreen draw: frames until no upload is pending. */
QImage drawOffscreen(QRhi &rhi, GlobeRenderer &renderer, const GlobeRenderer::FrameInput &input)
{
    const QSize size = input.view.viewport;
    std::unique_ptr<QRhiTexture> color(
        rhi.newTexture(QRhiTexture::RGBA8, size, 1,
                       QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
    std::unique_ptr<QRhiTexture> depth(
        rhi.newTexture(QRhiTexture::D32F, size, 1, QRhiTexture::RenderTarget));
    std::unique_ptr<QRhiRenderBuffer> depthBuffer;
    if (!color->create())
        return {};
    QRhiTextureRenderTargetDescription description{QRhiColorAttachment(color.get())};
    if (rhi.isTextureFormatSupported(QRhiTexture::D32F) && depth->create()) {
        description.setDepthTexture(depth.get());
    } else {
        depthBuffer.reset(rhi.newRenderBuffer(QRhiRenderBuffer::DepthStencil, size, 1));
        if (!depthBuffer->create())
            return {};
        description.setDepthStencilBuffer(depthBuffer.get());
    }
    std::unique_ptr<QRhiTextureRenderTarget> target(rhi.newTextureRenderTarget(description));
    std::unique_ptr<QRhiRenderPassDescriptor> pass(target->newCompatibleRenderPassDescriptor());
    target->setRenderPassDescriptor(pass.get());
    if (!target->create())
        return {};

    QImage image;
    for (int frame = 0; frame < 200; ++frame) {
        QRhiCommandBuffer *commands = nullptr;
        if (rhi.beginOffscreenFrame(&commands) != QRhi::FrameOpSuccess)
            return {};
        if (!renderer.render(&rhi, commands, target.get(), input)) {
            rhi.endOffscreenFrame();
            return {};
        }
        QRhiReadbackResult readback;
        QRhiResourceUpdateBatch *batch = rhi.nextResourceUpdateBatch();
        batch->readBackTexture(QRhiReadbackDescription(color.get()), &readback);
        commands->resourceUpdate(batch);
        rhi.endOffscreenFrame();
        image =
            QImage(reinterpret_cast<const uchar *>(readback.data.constData()),
                   readback.pixelSize.width(), readback.pixelSize.height(), QImage::Format_RGBA8888)
                .copy();
        if (rhi.isYUpInFramebuffer())
            image = image.flipped(Qt::Vertical);
        if (!renderer.stats().pending)
            break;
    }
    renderer.release();
    return image;
}

GlobeRenderer::FrameInput inputFor(const SceneCameraModel &camera)
{
    GlobeRenderer::FrameInput input;
    input.view = camera.view();
    input.globe = camera.frame()->isGlobe();
    input.eyeAltitude = camera.eyeAltitude();
    input.range = camera.range();
    input.target = camera.target();
    input.zenith = camera.frame()->upAt(input.view.eye);
    input.devicePixelRatio = 1.0;
    return input;
}

/*! \brief test_scene_network.cpp's plateau: one height tile at \p height for any tile asked. */
class PlateauHeights : public HeightTileProvider
{
public:
    explicit PlateauHeights(float height) : m_height(height)
    {
        m_tile = std::make_shared<HeightTile>();
        auto &t = *m_tile;
        t.texels.assign(size_t(HeightTile::kSize * HeightTile::kSize * HeightTile::kChannels),
                        0.0f);
        for (int k = 0; k < HeightTile::kSize * HeightTile::kSize; ++k) {
            t.texels[size_t(k * HeightTile::kChannels)] = height;
            t.texels[size_t(k * HeightTile::kChannels + 1)] = 1.0f;
        }
        t.minHeight = t.maxHeight = height;
        t.anyValid = true;
    }
    std::shared_ptr<const HeightTile> heightTile(const TileId &, bool) override { return m_tile; }
    int maxDataZoom() const override { return 10; }
    double maxCachedHeight() const override { return m_height; }
    quint64 revision() const override { return 1; }

private:
    float m_height;
    std::shared_ptr<HeightTile> m_tile;
};

/*! \brief A height tile that climbs \p step meters per texel eastward from \p west: under S1 (a
 *         quarter of a texel wide) a straight slope, HeightField::heightAt being bilinear. */
class RampHeights : public HeightTileProvider
{
public:
    RampHeights(float west, float step) : m_top(west + step * float(HeightTile::kSize - 1))
    {
        m_tile = std::make_shared<HeightTile>();
        auto &t = *m_tile;
        t.texels.assign(size_t(HeightTile::kSize * HeightTile::kSize * HeightTile::kChannels),
                        0.0f);
        for (int j = 0; j < HeightTile::kSize; ++j)
            for (int i = 0; i < HeightTile::kSize; ++i) {
                const size_t k = size_t((j * HeightTile::kSize + i) * HeightTile::kChannels);
                t.texels[k] = west + step * float(i);
                t.texels[k + 1] = 1.0f;
            }
        t.minHeight = west;
        t.maxHeight = m_top;
        t.anyValid = true;
    }
    std::shared_ptr<const HeightTile> heightTile(const TileId &, bool) override { return m_tile; }
    int maxDataZoom() const override { return 10; }
    double maxCachedHeight() const override { return m_top; }
    quint64 revision() const override { return 1; }

private:
    float m_top;
    std::shared_ptr<HeightTile> m_tile;
};

/*! \brief scene_network.inp with its subcatchments reported (the engine writes their series only
 *         then), copied to outputDir()/run and run by the engine. */
struct Run {
    QString inp;
    QString out;

    bool run()
    {
        const QString folder = outputDir() + QStringLiteral("/run");
        if (!QDir().mkpath(folder))
            return false;
        inp = folder + QStringLiteral("/scene_network_subcatchments.inp");
        out = folder + QStringLiteral("/scene_network_subcatchments.out");
        QFile source(fixture(QStringLiteral("scene_network.inp")));
        if (!source.open(QIODevice::ReadOnly))
            return false;
        QByteArray text = source.readAll();
        text.replace("[REPORT]\n", "[REPORT]\nSUBCATCHMENTS ALL\n");
        QFile copy(inp);
        if (!copy.open(QIODevice::WriteOnly | QIODevice::Truncate) || copy.write(text) < 0)
            return false;
        copy.close();
        return swmm_engine_run(inp.toUtf8().constData(),
                               (folder + QStringLiteral("/scene_network_subcatchments.rpt"))
                                   .toUtf8()
                                   .constData(),
                               out.toUtf8().constData(), nullptr) == 0;
    }
};

} // namespace

class TestSceneExtrusion : public QObject
{
    Q_OBJECT

    OpenSWMMVisWorkspace *m_ws = nullptr;
    SWMMVisProjectWindow *m_window = nullptr;
    SWMMModelLayer *m_layer = nullptr;
    std::unique_ptr<GeoFrame> m_frame;

private slots:
    void initTestCase();
    void cleanupTestCase();
    void extrusionSurvivesTheProject();
    void extrusionEditorEditsTheLayer();
    void extrusionFollowsTheStyle();
    void subcatchmentsRiseToTheirValues();
    void extrusionTakesTheResultAtTheStep();
    void theCapStandsAtItsHeight();
    void extrusionIsPickedUnderThePixel();
    void extrusionHidesTheGroundOutline();
};

void TestSceneExtrusion::initTestCase()
{
    m_ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
    m_window =
        new SWMMVisProjectWindow(m_ws, fixture(QStringLiteral("scene_network.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(m_window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    m_window->resize(900, 700);
    m_window->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_window));
    m_layer = m_window->modelLayer();
    QVERIFY(m_layer);
    QVERIFY(m_window->canvas());
    m_frame = std::make_unique<GeoFrame>(m_window->canvas()->canvasSRS());
    QVERIFY(m_frame->isGlobe());
}

void TestSceneExtrusion::cleanupTestCase()
{
    m_frame.reset();
    delete m_window;
    delete m_ws;
}

void TestSceneExtrusion::extrusionSurvivesTheProject()
{
    // EX1: the extrusion is part of the Subcatchments symbol, saved with the layer's style in the
    // project (the kind renderers) and read back; a project saved before it keeps the defaults.
    QFile source(fixture(QStringLiteral("scene_network.inp")));
    QVERIFY(source.open(QIODevice::ReadOnly));
    const QString path = outputDir() + QStringLiteral("/scene_network_extrusion.inp");
    const QString oswp = outputDir() + QStringLiteral("/scene_network_extrusion.oswp");
    QFile::remove(path);
    QFile::remove(oswp);
    QVERIFY(source.copy(path));

    // The defaults: off, by area, linear, 0 to 50 m over the values' span.
    const SWMMElementSymbol defaults = m_layer->subcatchmentSymbol();
    QVERIFY(!defaults.extrusionEnabled);
    QCOMPARE(defaults.extrusionSource, 0);
    QCOMPARE(defaults.extrusionAttribute, QStringLiteral("area"));
    QCOMPARE(defaults.extrusionTransform, 0);
    QCOMPARE(defaults.extrusionMinMeters, 0.0);
    QCOMPARE(defaults.extrusionMaxMeters, 50.0);
    QVERIFY(!defaults.extrusionFixedRange);

    SWMMElementSymbol styled;
    QString error;
    {
        auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, path, nullptr);
        QList<QString> warnings, errors;
        QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
        styled = window->modelLayer()->subcatchmentSymbol();
        styled.extrusionEnabled = true;
        styled.extrusionSource = 1;
        styled.extrusionAttribute = QStringLiteral("impervPct");
        styled.extrusionTransform = 2;
        styled.extrusionMinMeters = 2.5;
        styled.extrusionMaxMeters = 120.0;
        styled.extrusionFixedRange = true;
        styled.extrusionRangeMin = -3.25;
        styled.extrusionRangeMax = 7.5;
        window->modelLayer()->setSubcatchmentSymbol(styled);
        QVERIFY2(ProjectSerializer::saveToFile(oswp, window.get(), &error), qPrintable(error));
    }
    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, path, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    QVERIFY(!window->modelLayer()->subcatchmentSymbol().extrusionEnabled);
    QVERIFY2(ProjectSerializer::applyFromFile(oswp, window.get(), &error), qPrintable(error));
    const SWMMElementSymbol back = window->modelLayer()->subcatchmentSymbol();
    QCOMPARE(back.extrusionEnabled, true);
    QCOMPARE(back.extrusionSource, 1);
    QCOMPARE(back.extrusionAttribute, QStringLiteral("impervPct"));
    QCOMPARE(back.extrusionTransform, 2);
    QCOMPARE(back.extrusionMinMeters, 2.5);
    QCOMPARE(back.extrusionMaxMeters, 120.0);
    QCOMPARE(back.extrusionFixedRange, true);
    QCOMPARE(back.extrusionRangeMin, -3.25);
    QCOMPARE(back.extrusionRangeMax, 7.5);
    // The fill the 2D view draws is unchanged by it.
    QCOMPARE(back.fillColor.rgba(), styled.fillColor.rgba());
}

void TestSceneExtrusion::extrusionEditorEditsTheLayer()
{
    // EX1: the model layer's symbol editor has an "Extrusion (3D)" group for the Subcatchments
    // only, live both ways with the layer; the attribute applies to the Attribute source and the
    // range to the fixed range.
    using openswmmvis::scene::kExtrusionAttributes;
    using openswmmvis::ui::SwmmElementSymbolEditor;
    const SWMMElementSymbol subcatchment = m_layer->subcatchmentSymbol();
    const auto restore = qScopeGuard([&] { m_layer->setSubcatchmentSymbol(subcatchment); });
    SwmmElementSymbolEditor editor(
        m_layer->elementSymbolAdapter(QStringLiteral("model.subcatchments")));
    editor.show();
    auto *group = editor.findChild<QGroupBox *>(QStringLiteral("extrusionGroup"));
    QVERIFY2(group, "the editor has no extrusion group");
    QCOMPARE(group->title(), QStringLiteral("Extrusion (3D)"));
    QVERIFY(!group->isHidden());
    // A node, a link and the gages: no group.
    for (const char *other : {"model.junctions", "model.conduits", "model.raingages"}) {
        SwmmElementSymbolEditor otherEditor(m_layer->elementSymbolAdapter(QLatin1String(other)));
        otherEditor.show();
        auto *otherGroup = otherEditor.findChild<QGroupBox *>(QStringLiteral("extrusionGroup"));
        QVERIFY2(!otherGroup || otherGroup->isHidden(), other);
    }
    auto *show = editor.findChild<QCheckBox *>(QStringLiteral("extrusionShow"));
    auto *sourceBox = editor.findChild<QComboBox *>(QStringLiteral("extrusionSource"));
    auto *attribute = editor.findChild<QComboBox *>(QStringLiteral("extrusionAttribute"));
    auto *transform = editor.findChild<QComboBox *>(QStringLiteral("extrusionTransform"));
    auto *minHeight = editor.findChild<QDoubleSpinBox *>(QStringLiteral("extrusionMinHeight"));
    auto *maxHeight = editor.findChild<QDoubleSpinBox *>(QStringLiteral("extrusionMaxHeight"));
    auto *fixed = editor.findChild<QCheckBox *>(QStringLiteral("extrusionFixedRange"));
    auto *rangeMin = editor.findChild<QDoubleSpinBox *>(QStringLiteral("extrusionRangeMin"));
    auto *rangeMax = editor.findChild<QDoubleSpinBox *>(QStringLiteral("extrusionRangeMax"));
    QVERIFY(show && sourceBox && attribute && transform && minHeight && maxHeight && fixed &&
            rangeMin && rangeMax);
    QVERIFY(group->isAncestorOf(show) && group->isAncestorOf(rangeMax));
    QCOMPARE(show->text(), QStringLiteral("Extrude by value"));
    QCOMPARE(sourceBox->count(), 2);
    QCOMPARE(sourceBox->itemText(0), QStringLiteral("Attribute"));
    QCOMPARE(sourceBox->itemText(1), QStringLiteral("Result"));
    QCOMPARE(attribute->count(), int(kExtrusionAttributes.size()));
    for (int i = 0; i < attribute->count(); ++i)
        QCOMPARE(attribute->itemData(i).toString(),
                 QString::fromLatin1(kExtrusionAttributes[std::size_t(i)].key));
    QCOMPARE(transform->count(), 3);
    QCOMPARE(transform->itemText(0), QStringLiteral("Linear"));
    QCOMPARE(transform->itemText(1), QStringLiteral("Square root"));
    QCOMPARE(transform->itemText(2), QStringLiteral("Logarithmic"));
    for (QDoubleSpinBox *spin : {minHeight, maxHeight}) {
        QCOMPARE(spin->minimum(), 0.0);
        QCOMPARE(spin->maximum(), 10000.0);
        QCOMPARE(spin->decimals(), 1);
        QCOMPARE(spin->suffix(), QStringLiteral(" m"));
    }
    for (QDoubleSpinBox *spin : {rangeMin, rangeMax}) {
        QCOMPARE(spin->minimum(), -1e9);
        QCOMPARE(spin->maximum(), 1e9);
        QCOMPARE(spin->decimals(), 4);
    }

    // The layer's values.
    QVERIFY(!show->isChecked());
    QCOMPARE(sourceBox->currentIndex(), 0);
    QCOMPARE(attribute->currentData().toString(), QStringLiteral("area"));
    QCOMPARE(transform->currentIndex(), 0);
    QCOMPARE(minHeight->value(), 0.0);
    QCOMPARE(maxHeight->value(), 50.0);
    QVERIFY(!fixed->isChecked());
    // The attribute applies to the Attribute source, the range to the fixed range.
    QVERIFY(attribute->isEnabled());
    QVERIFY(!rangeMin->isEnabled() && !rangeMax->isEnabled());

    // Edits reach the layer.
    show->setChecked(true);
    QVERIFY(m_layer->subcatchmentSymbol().extrusionEnabled);
    attribute->setCurrentIndex(attribute->findData(QStringLiteral("slope")));
    QCOMPARE(m_layer->subcatchmentSymbol().extrusionAttribute, QStringLiteral("slope"));
    transform->setCurrentIndex(1);
    QCOMPARE(m_layer->subcatchmentSymbol().extrusionTransform, 1);
    minHeight->setValue(5.0);
    QCOMPARE(m_layer->subcatchmentSymbol().extrusionMinMeters, 5.0);
    maxHeight->setValue(75.5);
    QCOMPARE(m_layer->subcatchmentSymbol().extrusionMaxMeters, 75.5);
    fixed->setChecked(true);
    QVERIFY(m_layer->subcatchmentSymbol().extrusionFixedRange);
    QVERIFY(rangeMin->isEnabled() && rangeMax->isEnabled());
    rangeMin->setValue(-1.5);
    QCOMPARE(m_layer->subcatchmentSymbol().extrusionRangeMin, -1.5);
    rangeMax->setValue(12.25);
    QCOMPARE(m_layer->subcatchmentSymbol().extrusionRangeMax, 12.25);
    sourceBox->setCurrentIndex(1);
    QCOMPARE(m_layer->subcatchmentSymbol().extrusionSource, 1);
    QVERIFY(!attribute->isEnabled());

    // The layer's changes reach the editor.
    SWMMElementSymbol changed = m_layer->subcatchmentSymbol();
    changed.extrusionSource = 0;
    changed.extrusionAttribute = QStringLiteral("nPerv");
    changed.extrusionMaxMeters = 30.0;
    changed.extrusionFixedRange = false;
    m_layer->setSubcatchmentSymbol(changed);
    QCOMPARE(sourceBox->currentIndex(), 0);
    QCOMPARE(attribute->currentData().toString(), QStringLiteral("nPerv"));
    QCOMPARE(maxHeight->value(), 30.0);
    QVERIFY(attribute->isEnabled());
    QVERIFY(!rangeMin->isEnabled() && !rangeMax->isEnabled());

    // The adapter keeps the source and transform in range.
    SwmmElementSymbolAdapter *adapter =
        m_layer->elementSymbolAdapter(QStringLiteral("model.subcatchments"));
    adapter->setExtrusionSource(7);
    QCOMPARE(m_layer->subcatchmentSymbol().extrusionSource, 0);
    adapter->setExtrusionTransform(-1);
    QCOMPARE(m_layer->subcatchmentSymbol().extrusionTransform, 0);

    // No other kind has the group.
    for (const char *id : {"model.junctions", "model.outfalls", "model.storage", "model.dividers",
                           "model.virtualjunctions", "model.inletjunctions",
                           "model.inletconnectors", "model.conduits", "model.pumps",
                           "model.orifices", "model.weirs", "model.outlets", "model.raingages"}) {
        SwmmElementSymbolEditor other(m_layer->elementSymbolAdapter(QLatin1String(id)));
        auto *none = other.findChild<QGroupBox *>(QStringLiteral("extrusionGroup"));
        QVERIFY2(!none || none->isHidden(), id);
    }
}

void TestSceneExtrusion::extrusionFollowsTheStyle()
{
    // EX1/EX3: no prisms while the extrusion is off or the kind or the layer is hidden; on, S1's
    // cap is its 2D fill's triangles and its walls two triangles per ring edge, the rims (the
    // slabs' sides, the walls' tops) in the kind's outline; the prism's color is the kind's fill,
    // with the kind's and the layer's opacity; a maximum under the minimum lifts to the minimum.
    const SWMMElementSymbol symbol = m_layer->subcatchmentSymbol();
    const double opacity = m_layer->opacity();
    const auto restore = qScopeGuard([&] {
        m_layer->setSubcatchmentSymbol(symbol);
        m_layer->setOpacity(opacity);
        m_layer->setShowSubcatchments(true);
        m_layer->setVisible(true);
    });
    QVERIFY(!buildExtrusionSnapshot(*m_layer, *m_frame, nullptr));
    SWMMElementSymbol on = symbol;
    on.extrusionEnabled = true;
    on.fillColor = QColor(200, 100, 50);
    on.outlineColor = QColor(10, 20, 30, 200);
    on.outlineWidth = 2.5;
    m_layer->setSubcatchmentSymbol(on);
    m_layer->setOpacity(0.5);
    const auto geometry = buildExtrusionSnapshot(*m_layer, *m_frame, nullptr);
    QVERIFY2(geometry, "no prisms with the extrusion on");
    QCOMPARE(int(geometry->features.size()), 1);
    QCOMPARE(geometry->features[0].index, 0);
    QCOMPARE(geometry->outlineWidth, 2.5);
    QCOMPARE(geometry->outlineColor.rgb(), QColor(10, 20, 30).rgb());
    QCOMPARE(geometry->outlineColor.alpha(), 100);

    QVector<QPointF> s1;
    for (const Place &p : kOutline)
        s1.append(QPointF(p.x, p.y));
    const int capTriangles =
        int(OpenSWMM::Render::SubcatchmentGeometry::triangulate(s1).size()) / 3;
    QVERIFY(capTriangles > 0);
    int caps = 0;
    int walls = 0;
    int rimmedCaps = 0;
    int rimmedWalls = 0;
    for (const ExtrusionChunk &chunk : geometry->chunks) {
        QCOMPARE(chunk.vertices.size() % 3, std::size_t(0));
        for (std::size_t v = 0; v < chunk.vertices.size(); v += 3) {
            const quint32 packed = chunk.vertices[v].packed;
            const quint32 rims = (packed >> kExtrusionEdgeShift) & 7u;
            for (std::size_t k = 0; k < 3; ++k) {
                QCOMPARE(chunk.vertices[v + k].packed & kMaxExtrusionFeatures, 0u);
                QCOMPARE((chunk.vertices[v + k].packed >> kExtrusionCornerShift) & 3u, quint32(k));
                QCOMPARE((chunk.vertices[v + k].packed >> kExtrusionEdgeShift) & 7u, rims);
            }
            if (packed & kExtrusionWallBit) {
                ++walls;
                rimmedWalls += rims == 4u ? 1 : 0;
                QVERIFY(rims == 4u || rims == 0u);
            } else {
                ++caps;
                QVERIFY(packed & kExtrusionLiftBit);
                rimmedCaps += rims != 0u ? 1 : 0;
            }
        }
    }
    QCOMPARE(caps, capTriangles);
    QCOMPARE(walls, 2 * 4);
    QCOMPARE(rimmedWalls, 4);           // each ring edge's top
    QCOMPARE(rimmedCaps, capTriangles); // the square's one slab: each triangle has one side

    auto values = buildExtrusionValues(*m_layer, nullptr, *geometry, *m_frame, nullptr);
    QVERIFY(values);
    QCOMPARE(values->geometryRevision, geometry->revision);
    QCOMPARE(values->featureCount, 1);
    QCOMPARE(unpack(values->colors[0]), QColor(200, 100, 50, 128));
    QCOMPARE(values->texels[3], 50.0f); // S1 alone: proportional, the top of the range

    // A maximum under the minimum lifts every prism to the minimum.
    on.extrusionMinMeters = 60.0;
    on.extrusionMaxMeters = 10.0;
    m_layer->setSubcatchmentSymbol(on);
    values = buildExtrusionValues(*m_layer, nullptr, *geometry, *m_frame, nullptr);
    QCOMPARE(values->heights[0], 60.0);

    // Off, the kind hidden, the layer hidden: none.
    m_layer->setShowSubcatchments(false);
    QVERIFY(!buildExtrusionSnapshot(*m_layer, *m_frame, nullptr));
    m_layer->setShowSubcatchments(true);
    m_layer->setVisible(false);
    QVERIFY(!buildExtrusionSnapshot(*m_layer, *m_frame, nullptr));
    m_layer->setVisible(true);
    on.extrusionEnabled = false;
    m_layer->setSubcatchmentSymbol(on);
    QVERIFY(!buildExtrusionSnapshot(*m_layer, *m_frame, nullptr));
}

void TestSceneExtrusion::subcatchmentsRiseToTheirValues()
{
    // EX2/EX3: over a 30 m plateau the cap stands at the mean ground (30 m) and the walls reach a
    // meter under the lowest (29 m); the lift is the height the value maps to: S1 alone, its area
    // (2 ha) is the top of a proportional range, 50 m; with the relief exaggerated three times the
    // ground and the lift are too (90 m, 150 m). A fixed range 0..4 puts 2 at half (25 m), its
    // square root at 70.7 % (35.355 m), its log1p at 68.3 % (34.13 m). Each attribute reads the
    // engine's value. On a slope the cap stands at the MEAN ground, not the lowest. Without a
    // terrain the prism stands on the surface (0 m).
    const SWMMElementSymbol symbol = m_layer->subcatchmentSymbol();
    const auto restore = qScopeGuard([&] { m_layer->setSubcatchmentSymbol(symbol); });
    SWMMElementSymbol on = symbol;
    on.extrusionEnabled = true;
    m_layer->setSubcatchmentSymbol(on);
    PlateauHeights plateau(30.0f);
    HeightField field;
    field.setProvider(&plateau);

    const auto heightOf = [&](const ExtrusionChunk &chunk, const ExtrusionVertex &v) {
        double x = 0.0;
        double y = 0.0;
        double h = 0.0;
        m_frame->worldToCanvas(chunk.anchor + Vec3d(v.position[0], v.position[1], v.position[2]), x,
                               y, h);
        return h;
    };
    const auto check = [&](const ExtrusionSnapshot &geometry, double base, double floor) {
        QCOMPARE(int(geometry.features.size()), 1);
        QVERIFY2(std::abs(geometry.features[0].base - base) < 0.01,
                 qPrintable(QString::number(geometry.features[0].base)));
        QVERIFY2(std::abs(geometry.features[0].floor - floor) < 0.01,
                 qPrintable(QString::number(geometry.features[0].floor)));
        for (const ExtrusionChunk &chunk : geometry.chunks)
            for (const ExtrusionVertex &v : chunk.vertices) {
                const double expected = (v.packed & kExtrusionLiftBit) ? base : floor;
                QVERIFY2(
                    std::abs(heightOf(chunk, v) - expected) < 0.01,
                    qPrintable(
                        QStringLiteral("%1, expected %2").arg(heightOf(chunk, v)).arg(expected)));
            }
    };
    auto geometry = buildExtrusionSnapshot(*m_layer, *m_frame, &field);
    QVERIFY(geometry);
    check(*geometry, 30.0, 29.0);
    Vec3d center;
    QVERIFY(m_frame->canvasToWorld(1160875.0, 7429875.0, 30.0, center));
    const Vec3d up = m_frame->upAt(center);
    QVERIFY((geometry->features[0].up - up).length() < 1e-9);
    auto values = buildExtrusionValues(*m_layer, nullptr, *geometry, *m_frame, &field);
    QCOMPARE(values->values[0], 2.0);
    QCOMPARE(values->heights[0], 50.0);
    QCOMPARE(values->texels[3], 50.0f);
    QVERIFY(std::abs(values->texels[0] - up.x) < 1e-6 &&
            std::abs(values->texels[1] - up.y) < 1e-6 && std::abs(values->texels[2] - up.z) < 1e-6);

    // The relief exaggerated: the ground and the lift alike.
    field.setRelief(3.0, 0.0);
    geometry = buildExtrusionSnapshot(*m_layer, *m_frame, &field);
    check(*geometry, 90.0, 89.0);
    values = buildExtrusionValues(*m_layer, nullptr, *geometry, *m_frame, &field);
    QCOMPARE(values->heights[0], 50.0);
    QCOMPARE(values->texels[3], 150.0f);
    field.setRelief(1.0, 0.0);
    geometry = buildExtrusionSnapshot(*m_layer, *m_frame, &field);

    // A fixed range and the transforms.
    const struct {
        int transform;
        double height;
    } scales[] = {{0, 25.0}, {1, 50.0 * std::sqrt(0.5)}, {2, 50.0 * std::log(3.0) / std::log(5.0)}};
    on.extrusionFixedRange = true;
    on.extrusionRangeMin = 0.0;
    on.extrusionRangeMax = 4.0;
    for (const auto &scale : scales) {
        on.extrusionTransform = scale.transform;
        m_layer->setSubcatchmentSymbol(on);
        values = buildExtrusionValues(*m_layer, nullptr, *geometry, *m_frame, &field);
        QVERIFY2(std::abs(values->heights[0] - scale.height) < 1e-3,
                 qPrintable(QStringLiteral("transform %1: %2, expected %3")
                                .arg(scale.transform)
                                .arg(values->heights[0])
                                .arg(scale.height)));
        QCOMPARE(values->low, 0.0);
        QCOMPARE(values->high, 4.0);
    }
    on.extrusionTransform = 0;
    on.extrusionFixedRange = false;

    // Each attribute is the engine's (scene_network.inp's S1).
    const struct {
        const char *key;
        double value;
    } attributes[] = {{"area", 2.0},      {"width", 150.0},  {"slope", 0.5},
                      {"impervPct", 50},  {"nImperv", 0.01}, {"nPerv", 0.1},
                      {"dsImperv", 0.05}, {"dsPerv", 0.05},  {"unknown", 2.0}};
    for (const auto &attribute : attributes) {
        on.extrusionAttribute = QLatin1String(attribute.key);
        m_layer->setSubcatchmentSymbol(on);
        values = buildExtrusionValues(*m_layer, nullptr, *geometry, *m_frame, &field);
        QVERIFY2(
            std::abs(values->values[0] - attribute.value) < 1e-9,
            qPrintable(
                QStringLiteral("%1: %2").arg(QLatin1String(attribute.key)).arg(values->values[0])));
    }

    // On a slope: the cap at the mean ground under S1, between its lowest and highest corner (the
    // samples weigh the west and east sides about evenly); the walls a meter and a tenth of the
    // drop under the lowest corner.
    RampHeights ramp(30.0f, 200.0f);
    HeightField sloped;
    sloped.setProvider(&ramp);
    geometry = buildExtrusionSnapshot(*m_layer, *m_frame, &sloped);
    QVERIFY(geometry);
    double lowest = std::numeric_limits<double>::infinity();
    double highest = -std::numeric_limits<double>::infinity();
    for (const QPointF &corner : {QPointF(1160800.0, 7429800.0), QPointF(1160950.0, 7429800.0),
                                  QPointF(1160950.0, 7429950.0), QPointF(1160800.0, 7429950.0)}) {
        double lon = 0.0;
        double lat = 0.0;
        QVERIFY(m_frame->canvasToGeodetic(corner.x(), corner.y(), lon, lat));
        lowest = std::min(lowest, sloped.heightAt(lon, lat));
        highest = std::max(highest, sloped.heightAt(lon, lat));
    }
    QVERIFY2(highest - lowest > 20.0,
             qPrintable(QStringLiteral("a drop of %1 m under S1").arg(highest - lowest)));
    const double share = (geometry->features[0].base - lowest) / (highest - lowest);
    QVERIFY2(share > 0.3 && share < 0.7,
             qPrintable(QStringLiteral("the cap at %1 of the drop").arg(share)));
    check(*geometry, geometry->features[0].base, lowest - (1.0 + 0.1 * (highest - lowest)));

    // Without a terrain: on the surface.
    geometry = buildExtrusionSnapshot(*m_layer, *m_frame, nullptr);
    check(*geometry, 0.0, 0.0);

    // Datum (owner 2026-12-09): over the reference plane (a height field without a terrain or a
    // mesh) the prism stands on the plane, its lift exaggerated about it like the network.
    HeightField plane;
    plane.setRelief(3.0, 10.0);
    geometry = buildExtrusionSnapshot(*m_layer, *m_frame, &plane);
    QVERIFY(geometry);
    check(*geometry, 10.0, 9.0);
    values = buildExtrusionValues(*m_layer, nullptr, *geometry, *m_frame, &plane);
    QVERIFY(values->heights[0] > 0.0);
    QCOMPARE(values->texels[3], float(3.0 * values->heights[0]));
}

void TestSceneExtrusion::extrusionTakesTheResultAtTheStep()
{
    // EX2: with the Result source the height follows the results layer's polygon row's variable
    // (runoff) at the step, over the run's range once scanned (never the scan's placeholder); a
    // step changes the values, not the geometry; the color is the row's at the step; the results
    // hidden: the model's fill, every prism at the minimum; the row hidden: the minimum too.
    Run run;
    QVERIFY(run.run());
    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, run.inp, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    SWMMElementSymbol on = layer->subcatchmentSymbol();
    on.extrusionEnabled = true;
    on.extrusionSource = 1;
    layer->setSubcatchmentSymbol(on);
    auto results = std::make_unique<SWMMResultsLayer>(run.out, layer, m_ws);
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    OpenSWMM::Render::FeatureSublayer *row =
        results->featureSublayer(SWMMModelLayer::CatSubcatchments);
    QVERIFY(row && row->polygonStyle());
    row->setVisible(true);
    row->polygonStyle()->setAttribute(QStringLiteral("runoff"));
    QCOMPARE(results->subcatchOutCode(QStringLiteral("runoff")), int(SWMM_OUT_SUBCATCH_RUNOFF));

    const auto geometry = buildExtrusionSnapshot(*layer, *m_frame, nullptr);
    QVERIFY(geometry);
    const int periods = results->totalTimeSteps();
    QVERIFY(periods > 2);
    std::vector<double> runoff(std::size_t(periods), 0.0);
    {
        SWMM_Output handle = results->outputHandle();
        const int count = swmm_output_get_subcatch_count(handle);
        QCOMPARE(count, 1);
        for (int p = 0; p < periods; ++p) {
            float value = 0.0f;
            QCOMPARE(swmm_output_get_subcatch_result(handle, p, SWMM_OUT_SUBCATCH_RUNOFF, &value),
                     0);
            runoff[std::size_t(p)] = value;
        }
    }
    const double runMax = *std::max_element(runoff.begin(), runoff.end());
    const double runMin = *std::min_element(runoff.begin(), runoff.end());
    QVERIFY(runMax > 0.0);

    // The run's range arrives from the scan; until then the step's own span.
    results->setCurrentTimeStep(0);
    QTRY_VERIFY(
        buildExtrusionValues(*layer, results.get(), *geometry, *m_frame, nullptr)->rangeFromRun);
    std::set<float> lifts;
    for (int p = 0; p < periods; ++p) {
        results->setCurrentTimeStep(p);
        const auto values =
            buildExtrusionValues(*layer, results.get(), *geometry, *m_frame, nullptr);
        QCOMPARE(values->geometryRevision, geometry->revision);
        QVERIFY(values->rangeFromRun);
        QCOMPARE(values->low, runMin);
        QCOMPARE(values->high, runMax);
        QVERIFY2(std::abs(values->values[0] - runoff[std::size_t(p)]) < 1e-9,
                 qPrintable(QStringLiteral("period %1").arg(p)));
        const double t = std::clamp(runoff[std::size_t(p)] / runMax, 0.0, 1.0); // proportional
        QVERIFY2(std::abs(values->heights[0] - 50.0 * t) < 1e-6,
                 qPrintable(QStringLiteral("period %1: %2, expected %3")
                                .arg(p)
                                .arg(values->heights[0])
                                .arg(50.0 * t)));
        lifts.insert(values->texels[3]);
        // The color: the row's at the step, with the results' opacity.
        const QVector<QColor> shown = results->displayedColors(SWMMModelLayer::CatSubcatchments);
        if (!shown.isEmpty() && shown[0].isValid()) {
            QColor expected = shown[0];
            expected.setAlpha(int(std::lround(expected.alpha() * results->opacity())));
            QCOMPARE(unpack(values->colors[0]).rgba(), expected.rgba()); // any color spec
        }
    }
    QVERIFY(lifts.size() >= 2);

    // The results hidden: the model's fill, the minimum.
    results->setCurrentTimeStep(
        int(std::max_element(runoff.begin(), runoff.end()) - runoff.begin()));
    results->setVisible(false);
    auto values = buildExtrusionValues(*layer, results.get(), *geometry, *m_frame, nullptr);
    QCOMPARE(values->heights[0], 0.0);
    QCOMPARE(unpack(values->colors[0]), on.fillColor);
    results->setVisible(true);
    // The row hidden: the minimum.
    row->setVisible(false);
    values = buildExtrusionValues(*layer, results.get(), *geometry, *m_frame, nullptr);
    QCOMPARE(values->heights[0], 0.0);
}

void TestSceneExtrusion::theCapStandsAtItsHeight()
{
    // EX4: over a 30 m plateau, seen from the east tilted 60 degrees, S1's cap stands 50 m up
    // (80 m) in its fill's exact color (a level cap keeps it), its east wall under it is shaded
    // (the sun is in the northwest) and the ground 200 m east is untouched. A 0 m prism (min =
    // max = 0) still draws its cap over the terrain it lies on.
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const SWMMElementSymbol symbol = m_layer->subcatchmentSymbol();
    const auto restore = qScopeGuard([&] { m_layer->setSubcatchmentSymbol(symbol); });
    SWMMElementSymbol on = symbol;
    on.extrusionEnabled = true;
    on.fillColor = QColor(200, 60, 40);
    on.outlineWidth = 0.0;
    m_layer->setSubcatchmentSymbol(on);
    PlateauHeights plateau(30.0f);
    HeightField field;
    field.setProvider(&plateau);
    auto geometry = buildExtrusionSnapshot(*m_layer, *m_frame, &field);
    auto values = buildExtrusionValues(*m_layer, nullptr, *geometry, *m_frame, &field);
    QVERIFY(geometry && values);

    const Place center{"S1", 1160875.0, 7429875.0};
    const Place wall{"S1", 1160950.0, 7429875.0};   // the east wall's middle
    const Place beyond{"S1", 1161300.0, 7429875.0}; // some 200 m east
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Ortho);
    camera.lookAt(worldAt(*m_frame, center, 55.0), 500.0, 270.0, 60.0);
    const GlobeRenderer::FrameInput input = inputFor(camera);
    const auto pixelOf = [&](const Place &place, double height) {
        const std::optional<QPointF> at = camera.pixelAt(worldAt(*m_frame, place, height));
        return at ? QPoint(int(std::floor(at->x())), int(std::floor(at->y()))) : QPoint(-1, -1);
    };
    const QPoint top = pixelOf(center, 80.0);
    const QPoint side = pixelOf(wall, 55.0);
    const QPoint ground = pixelOf(beyond, 30.0);
    for (const QPoint &p : {top, side, ground})
        QVERIFY(QRect(0, 0, 400, 300).contains(p));

    GlobeRenderer plain;
    plain.setHeightProvider(&plateau);
    const QImage without = drawOffscreen(*device.rhi, plain, input);
    QVERIFY(!without.isNull());
    without.save(outputDir() + QStringLiteral("/cap_without.png"));
    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    auto ownedPass = std::make_unique<ExtrusionPass>();
    ExtrusionPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setGeometry(geometry);
    pass->setValues(values);
    const QImage with = drawOffscreen(*device.rhi, renderer, input);
    QVERIFY(!with.isNull());
    with.save(outputDir() + QStringLiteral("/cap.png"));

    const QColor fill = on.fillColor;
    QVERIFY2(
        colorDistance(with.pixelColor(top), fill) <= 8,
        qPrintable(
            QStringLiteral("cap %1, expected %2").arg(with.pixelColor(top).name(), fill.name())));
    const QColor shaded = with.pixelColor(side);
    QVERIFY2(colorDistance(shaded, fill) > 24 && shaded.lightness() < fill.lightness() &&
                 colorDistance(shaded, without.pixelColor(side)) > 24,
             qPrintable(QStringLiteral("wall %1, fill %2, background %3")
                            .arg(shaded.name(), fill.name(), without.pixelColor(side).name())));
    QVERIFY(colorDistance(with.pixelColor(ground), without.pixelColor(ground)) <= 2);

    // A 0 m prism lies on the terrain and still wins over it.
    on.extrusionMaxMeters = 0.0;
    m_layer->setSubcatchmentSymbol(on);
    values = buildExtrusionValues(*m_layer, nullptr, *geometry, *m_frame, &field);
    QCOMPARE(values->texels[3], 0.0f);
    pass->setValues(values);
    const QImage flat = drawOffscreen(*device.rhi, renderer, input);
    flat.save(outputDir() + QStringLiteral("/cap_flat.png"));
    const QPoint onGround = pixelOf(center, 30.0);
    QVERIFY2(colorDistance(flat.pixelColor(onGround), fill) <= 8,
             qPrintable(QStringLiteral("flat cap %1, expected %2")
                            .arg(flat.pixelColor(onGround).name(), fill.name())));
}

void TestSceneExtrusion::extrusionIsPickedUnderThePixel()
{
    // EX6: the ray through a pixel meets S1's prism: from above at the cap (80 m over the 30 m
    // plateau); past its east side, nothing; tilted, its wall; tilted through the cap by its west
    // edge, the cap (the nearest hit: the ray goes on into the west wall).
    const SWMMElementSymbol symbol = m_layer->subcatchmentSymbol();
    const auto restore = qScopeGuard([&] { m_layer->setSubcatchmentSymbol(symbol); });
    SWMMElementSymbol on = symbol;
    on.extrusionEnabled = true;
    m_layer->setSubcatchmentSymbol(on);
    PlateauHeights plateau(30.0f);
    HeightField field;
    field.setProvider(&plateau);
    const auto geometry = buildExtrusionSnapshot(*m_layer, *m_frame, &field);
    const auto values = buildExtrusionValues(*m_layer, nullptr, *geometry, *m_frame, &field);
    QVERIFY(geometry && values);
    const Place center{"S1", 1160875.0, 7429875.0};
    const Place east{"S1", 1161050.0, 7429875.0};
    SceneCameraModel camera;
    camera.setFrame(m_frame.get());
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldAt(*m_frame, center, 30.0), 400.0, 0.0, 0.0);
    std::optional<QPointF> at = camera.pixelAt(worldAt(*m_frame, center, 80.0));
    QVERIFY(at);
    auto pick = pickExtrusion(*geometry, *values, camera.view(), *at);
    QVERIFY2(pick, "nothing under the cap's pixel");
    QCOMPARE(pick->index, 0);
    double x = 0.0;
    double y = 0.0;
    double h = 0.0;
    QVERIFY(m_frame->worldToCanvas(pick->world, x, y, h));
    QVERIFY2(std::abs(h - 80.0) < 0.05, qPrintable(QString::number(h)));
    at = camera.pixelAt(worldAt(*m_frame, east, 30.0));
    QVERIFY(at);
    QVERIFY(!pickExtrusion(*geometry, *values, camera.view(), *at));
    // Tilted from the east: the east wall's middle.
    camera.setMode(Mode::Ortho);
    camera.lookAt(worldAt(*m_frame, center, 55.0), 500.0, 270.0, 60.0);
    at = camera.pixelAt(worldAt(*m_frame, Place{"S1", 1160950.0, 7429875.0}, 55.0));
    QVERIFY(at);
    pick = pickExtrusion(*geometry, *values, camera.view(), *at);
    QVERIFY(pick);
    QCOMPARE(pick->index, 0);
    QVERIFY(m_frame->worldToCanvas(pick->world, x, y, h));
    QVERIFY2(std::abs(h - 55.0) < 1.0, qPrintable(QString::number(h)));
    at = camera.pixelAt(worldAt(*m_frame, Place{"S1", 1160810.0, 7429875.0}, 80.0));
    QVERIFY(at);
    pick = pickExtrusion(*geometry, *values, camera.view(), *at);
    QVERIFY(pick);
    QVERIFY(m_frame->worldToCanvas(pick->world, x, y, h));
    QVERIFY2(std::abs(h - 80.0) < 0.05 && std::abs(x - 1160810.0) < 0.5,
             qPrintable(QStringLiteral("%1, %2").arg(x, 0, 'f', 2).arg(h)));
}

void TestSceneExtrusion::extrusionHidesTheGroundOutline()
{
    // EX5: with the extrusion on, the subcatchments' ground decal (W: S1's fill and its ring in
    // one geometry, test_scene_catchments) is left out: the prism draws the cap in the fill and
    // its rim in the outline. The network never carries S1's ring now, on or off; S1's outlet
    // line to J1 (R12) stays either way. Off, the decal is back.
    const SWMMElementSymbol symbol = m_layer->subcatchmentSymbol();
    const auto restore = qScopeGuard([&] { m_layer->setSubcatchmentSymbol(symbol); });
    // The outline pen's width, unlike the outlet line's 3 px: it tells the two apart.
    constexpr float kEdgeWidth = 1.25f;
    struct Pieces {
        int edges = 0;
        int other = 0;
    };
    const auto s1Pieces = [&] {
        Pieces out;
        const auto network =
            buildNetworkSnapshot(*m_layer, *m_frame, nullptr, NetworkPlacement::OnSurface);
        if (!network)
            return Pieces{-1, -1};
        for (const NetworkChunk &chunk : network->chunks)
            for (std::size_t s = 0; s < chunk.outlineSegments; ++s) {
                const NetworkFeature &feature = network->features[chunk.segmentFeatures[s]];
                if (feature.kind != NetworkFeature::Subcatchment || feature.index != 0)
                    continue;
                ++(chunk.segments[s].width == kEdgeWidth ? out.edges : out.other);
            }
        return out;
    };
    SWMMElementSymbol off = symbol;
    off.extrusionEnabled = false;
    off.outlineWidth = kEdgeWidth;
    m_layer->setSubcatchmentSymbol(off);
    const Pieces flat = s1Pieces();
    QCOMPARE(flat.edges, 0); // the ring is the decal's
    QVERIFY2(flat.other >= 1, "S1's outlet line");
    QVERIFY(buildCatchmentDecal(*m_layer, *m_frame, nullptr));

    SWMMElementSymbol on = off;
    on.extrusionEnabled = true;
    m_layer->setSubcatchmentSymbol(on);
    const Pieces extruded = s1Pieces();
    QCOMPARE(extruded.edges, 0);
    QCOMPARE(extruded.other, flat.other);
    QVERIFY(!buildCatchmentDecal(*m_layer, *m_frame, nullptr));

    m_layer->setSubcatchmentSymbol(off);
    QCOMPARE(s1Pieces().edges, 0);
    QVERIFY(buildCatchmentDecal(*m_layer, *m_frame, nullptr));
}

QTEST_MAIN(TestSceneExtrusion)
#include "test_scene_extrusion.moc"
