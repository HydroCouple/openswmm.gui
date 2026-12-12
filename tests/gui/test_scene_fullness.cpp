/**
 * @file      test_scene_fullness.cpp
 * @brief     3D globe viewer: how full each pipe is, as the 1D Profile Plot draws it (owner
 *            2026-12-09).
 * @details   workplans/3D_GLOBE_VIEWER_FULLNESS_EXTRUSION_2026-12-09.md, Part A, on
 *            tests/gui/data/scene_network_surcharge.inp run by the engine (DYNWAVE; J1 surcharged
 *            at periods 2 to 6):
 *            PF1. the results layer's "Pipe fullness (3D)" row, just before the cones' row: its
 *                 style's defaults and bounds, a repaint per edit, saved with the row, and a row
 *                 saved without a style keeps the defaults.
 *            PF2. each tube's floors, crowns and axis by the Profile Plot's rules, and the pieces
 *                 it is drawn with.
 *            PF3. at each step, the water in each tube up to the heads and the grade line over
 *                 the crowns, from the row's style.
 *            PF4. drawn: the water as wide as the cut capsule from above, the wall see-through
 *                 and tinted once where pieces meet, the grade line dashed up to the crossing.
 *            PF5. its page in the results layer's style dialog: the row's show, the fill and the
 *                 grade line's editors, live both ways with the style; Cancel restores it.
 *            PF9. (owner 2026-12-09) the grade line's custom dash list, the water's fill style
 *                 (Qt's brush patterns) and hatch color: in the style, the editor, the snapshot
 *                 and drawn as Qt draws them.
 *            Rendering needs a device with texture arrays (Metal on macOS); without one the
 *            offscreen cases skip. Images go to SCENE_TEST_OUTPUT/fullness.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "project/openswmmvisworkspace.h"
#include "render/isublayerhost.h"
#include "render/sublayers/pipefullnesssublayer.h"
#include "render/sublayers/surchargesublayer.h"
#include "map/mapcanvas.h"
#include "scene/geoframe.h"
#include "scene/globerenderer.h"
#include "scene/heightfield.h"
#include "scene/networkpass.h"
#include "scene/networksnapshot.h"
#include "scene/scenecameramodel.h"
#include "scene/tilepyramid.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/layerstyledialog.h"
#include "ui/widgets/colorbutton.h"
#include "ui/widgets/dashstylecombo.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QOffscreenSurface>
#include <QPainter>
#include <QPushButton>
#include <QSet>
#include <QSignalSpy>
#include <QTest>

#include <rhi/qrhi.h>

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_output.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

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
    const QString dir = QStringLiteral(SCENE_TEST_OUTPUT) + QStringLiteral("/fullness");
    QDir().mkpath(dir);
    return dir;
}

/*! \brief scene_network_surcharge.inp copied to outputDir()/run and run by the engine (as
 *         test_scene_network's R40 cases do). */
struct SurchargeRun {
    QString inp;
    QString out;

    bool run()
    {
        const QString folder = outputDir() + QStringLiteral("/run");
        if (!QDir().mkpath(folder))
            return false;
        inp = folder + QStringLiteral("/scene_network_surcharge.inp");
        out = folder + QStringLiteral("/scene_network_surcharge.out");
        QFile::remove(inp);
        if (!QFile::copy(fixture(QStringLiteral("scene_network_surcharge.inp")), inp))
            return false;
        return swmm_engine_run(
                   inp.toUtf8().constData(),
                   (folder + QStringLiteral("/scene_network_surcharge.rpt")).toUtf8().constData(),
                   out.toUtf8().constData(), nullptr) == 0;
    }
};

/*! \brief A plateau everywhere, one height tile for any tile asked (test_scene_network's). */
class PlateauHeights : public HeightTileProvider
{
public:
    explicit PlateauHeights(float height = 1000.0f) : m_height(height)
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

/*! \brief Each node's head per report period of \p out, read with the engine's reader. */
std::map<QString, std::vector<double>> headsByNode(const QString &out)
{
    std::map<QString, std::vector<double>> heads;
    SWMM_Output handle = swmm_output_open(out.toUtf8().constData());
    if (!handle)
        return heads;
    const int nodes = swmm_output_get_node_count(handle);
    const int periods = swmm_output_get_period_count(handle);
    std::vector<float> values(std::size_t(std::max(nodes, 0)));
    for (int p = 0; p < periods; ++p) {
        swmm_output_get_node_result(handle, p, SWMM_OUT_NODE_HEAD, values.data());
        for (int n = 0; n < nodes; ++n)
            heads[QString::fromUtf8(swmm_output_get_node_id(handle, n))].push_back(values[n]);
    }
    swmm_output_close(handle);
    return heads;
}

Vec3d toWorld(const Vec3d &anchor, const float (&offset)[3])
{
    return anchor + Vec3d(offset[0], offset[1], offset[2]);
}

QColor unpack(quint32 c)
{
    return QColor(int(c & 0xff), int((c >> 8) & 0xff), int((c >> 16) & 0xff), int(c >> 24));
}

/*! \brief A canvas position (EPSG:3857, the canvas CRS), as test_scene_network's. */
struct Place {
    const char *name;
    double x;
    double y;
};

/*! \brief \p place at \p height meters over the ellipsoid. */
Vec3d worldAt(const GeoFrame &frame, const Place &place, double height)
{
    Vec3d w;
    if (!frame.canvasToWorld(place.x, place.y, height, w))
        return Vec3d(qQNaN(), qQNaN(), qQNaN());
    return w;
}

int colorDistance(const QColor &a, const QColor &b)
{
    return std::max({std::abs(a.red() - b.red()), std::abs(a.green() - b.green()),
                     std::abs(a.blue() - b.blue())});
}

/*! \brief PF9: the water's fill styles, the editor's order: solid, then Qt's patterns. */
const Qt::BrushStyle kFillStyles[] = {
    Qt::SolidPattern,  Qt::Dense1Pattern, Qt::Dense2Pattern, Qt::Dense3Pattern,   Qt::Dense4Pattern,
    Qt::Dense5Pattern, Qt::Dense6Pattern, Qt::Dense7Pattern, Qt::HorPattern,      Qt::VerPattern,
    Qt::CrossPattern,  Qt::BDiagPattern,  Qt::FDiagPattern,  Qt::DiagCrossPattern};

/*! \brief Where Qt paints \p style over \p size from the origin: its brush on a transparent image. */
QImage qtBrushImage(Qt::BrushStyle style, const QSize &size)
{
    QImage image(size, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.fillRect(QRect(QPoint(0, 0), size), QBrush(Qt::black, style));
    return image;
}

/*! \brief PF9: Qt's 8x8 pattern of \p style as PipeFillPiece::hatch holds it (rows 0 to 3, then 4
 *         to 7; bit (row % 4) * 8 + column where Qt paints); solid: none. */
std::array<quint32, 2> qtHatchMask(Qt::BrushStyle style)
{
    std::array<quint32, 2> mask = {0u, 0u};
    if (style == Qt::SolidPattern)
        return mask;
    const QImage image = qtBrushImage(style, QSize(8, 8));
    for (int row = 0; row < 8; ++row)
        for (int column = 0; column < 8; ++column)
            if (qAlpha(image.pixel(column, row)) > 0)
                mask[std::size_t(row / 4)] |= 1u << ((row % 4) * 8 + column);
    return mask;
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

} // namespace

class TestSceneFullness : public QObject
{
    Q_OBJECT

    OpenSWMMVisWorkspace *m_ws = nullptr;

private slots:
    void initTestCase();
    void cleanupTestCase();
    void pipeFullnessRowFollowsItsStyle();
    void pipeFullnessEditorEditsTheRow();
    void conduitsCarryTheProfileFloorsAndCrowns();
    void pipeFullnessFollowsTheHeads();
    void pipesFillToTheirHeads();
    void theHglDashesOverASurchargedPipe();
    void theWaterTakesItsHatch();
    void waterFillsBoxesAndTroughs();
};

void TestSceneFullness::initTestCase()
{
    m_ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
    QVERIFY(m_ws);
}

void TestSceneFullness::cleanupTestCase()
{
    delete m_ws;
}

void TestSceneFullness::pipeFullnessRowFollowsItsStyle()
{
    // PF1: the row sits just before the cones' (which stay last); its style holds the water's
    // color, the wall's opacity and the dashed grade line's look, each bounded; an edit repaints
    // the layer (the 3D view rebuilds on it); the style is saved with the row by id, and a row
    // saved without one keeps the defaults.
    using OpenSWMM::Render::ISublayer;
    using OpenSWMM::Render::ISublayerHost;
    using OpenSWMM::Render::PipeFullnessStyle;
    SurchargeRun run;
    QVERIFY(run.run());
    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, run.inp, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    auto results = std::make_unique<SWMMResultsLayer>(run.out, layer, m_ws);
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));

    auto *row = results->pipeFullnessSublayer();
    QVERIFY2(row, "the results layer has no pipe fullness row");
    QCOMPARE(row->id(), QStringLiteral("results.pipeFullness3d"));
    QCOMPARE(row->displayName(), QStringLiteral("Pipe fullness (3D)"));
    QCOMPARE(row->kind(), ISublayer::LineKind);
    QVERIFY(row->isVisible());
    QCOMPARE(row->opacity(), 1.0);
    const QList<ISublayer *> rows = results->sublayers();
    const qsizetype at = rows.indexOf(row);
    QVERIFY(at >= 0);
    QCOMPARE(rows.value(at + 1), static_cast<ISublayer *>(results->surchargeSublayer()));
    QCOMPARE(rows.last(), static_cast<ISublayer *>(results->surchargeSublayer()));
    PipeFullnessStyle *style = row->fullnessStyle();
    QVERIFY(style);
    QCOMPARE(row->style(), static_cast<OpenSWMM::Render::SublayerStyle *>(style));

    // The defaults: the Profile Plot's HGL fill hue (opaque: the wall carries the translucency)
    // and pen, 2.2 px, Qt's dashes ({4, 2} line widths) with flat ends (owner 2026-12-09).
    QCOMPARE(style->fillColor(), QColor(0x55, 0xA8, 0xE6));
    QCOMPARE(style->wallOpacity(), 0.35);
    QVERIFY(style->showHgl());
    QCOMPARE(style->hglColor(), QColor(0x1F, 0x6F, 0xB7));
    QCOMPARE(style->hglWidth(), 2.2);
    QCOMPARE(style->hglPenStyle(), Qt::DashLine);
    QCOMPARE(style->hglDashScale(), 1.0);
    QCOMPARE(style->hglCapStyle(), Qt::FlatCap);
    // PF9: no custom list, a solid fill, the hatch in the grade line's blue.
    QVERIFY(style->hglCustomDash().isEmpty());
    QCOMPARE(style->fillBrushStyle(), Qt::SolidPattern);
    QCOMPARE(style->hatchColor(), QColor(0x1F, 0x6F, 0xB7));

    // The bounds; invalid colors and values that are not finite are ignored.
    style->setWallOpacity(0.0);
    QCOMPARE(style->wallOpacity(), 0.05);
    style->setWallOpacity(3.0);
    QCOMPARE(style->wallOpacity(), 1.0);
    style->setWallOpacity(qQNaN());
    QCOMPARE(style->wallOpacity(), 1.0);
    style->setHglWidth(0.1);
    QCOMPARE(style->hglWidth(), 0.5);
    style->setHglWidth(40.0);
    QCOMPARE(style->hglWidth(), 12.0);
    style->setHglDashScale(0.01);
    QCOMPARE(style->hglDashScale(), 0.25);
    style->setHglDashScale(100.0);
    QCOMPARE(style->hglDashScale(), 8.0);
    style->setHglDashScale(qQNaN());
    QCOMPARE(style->hglDashScale(), 8.0);
    style->setHglDashScale(1.0);
    // An unknown stroke and an unknown cap give the defaults; NoPen is kept; PF9: a custom stroke
    // is kept (its list draws it).
    style->setHglPenStyle(Qt::DotLine);
    style->setHglPenStyle(Qt::MPenStyle);
    QCOMPARE(style->hglPenStyle(), Qt::DashLine);
    style->setHglPenStyle(Qt::CustomDashLine);
    QCOMPARE(style->hglPenStyle(), Qt::CustomDashLine);
    style->setHglPenStyle(Qt::NoPen);
    QCOMPARE(style->hglPenStyle(), Qt::NoPen);
    style->setHglPenStyle(Qt::DashLine);
    style->setHglCapStyle(Qt::RoundCap);
    style->setHglCapStyle(Qt::MPenCapStyle);
    QCOMPARE(style->hglCapStyle(), Qt::FlatCap);
    style->setFillColor(QColor());
    QCOMPARE(style->fillColor(), QColor(0x55, 0xA8, 0xE6));
    style->setHglColor(QColor());
    QCOMPARE(style->hglColor(), QColor(0x1F, 0x6F, 0xB7));
    // PF9: a custom list is 1 to 4 dash and gap pairs in line widths, each finite and over 0;
    // another is refused, unchanged and without a repaint; an empty list clears it.
    {
        QSignalSpy changed(style, &OpenSWMM::Render::SublayerStyle::styleChanged);
        const QList<QList<qreal>> refused = {
            {4.0},        {4.0, 2.0, 1.0}, {4.0, 2.0, 1.0, 2.0, 1.0, 2.0, 1.0, 2.0, 1.0, 2.0},
            {4.0, 0.0},   {4.0, -2.0},     {4.0, qQNaN()},
            {qInf(), 2.0}};
        for (const QList<qreal> &list : refused)
            style->setHglCustomDash(list);
        QVERIFY(style->hglCustomDash().isEmpty());
        QCOMPARE(changed.count(), 0);
        style->setHglCustomDash({3.0, 1.0, 1.0, 1.0});
        QCOMPARE(style->hglCustomDash(), (QList<qreal>{3.0, 1.0, 1.0, 1.0}));
        QCOMPARE(changed.count(), 1);
        style->setHglCustomDash({4.0, 2.0, 1.0});
        QCOMPARE(style->hglCustomDash(), (QList<qreal>{3.0, 1.0, 1.0, 1.0}));
        QCOMPARE(changed.count(), 1);
        style->setHglCustomDash({});
        QVERIFY(style->hglCustomDash().isEmpty());
        style->setHglCustomDash({4.0, 2.0, 1.0, 2.0, 1.0, 2.0, 1.0, 2.0}); // four pairs: the bound
        QCOMPARE(style->hglCustomDash().size(), 8);
    }
    // PF9: the fill styles are solid and Qt's patterns; another gives solid. An invalid hatch
    // color is ignored.
    for (const Qt::BrushStyle fillStyle : kFillStyles) {
        style->setFillBrushStyle(fillStyle);
        QCOMPARE(style->fillBrushStyle(), fillStyle);
    }
    style->setFillBrushStyle(Qt::NoBrush);
    QCOMPARE(style->fillBrushStyle(), Qt::SolidPattern);
    style->setFillBrushStyle(Qt::DiagCrossPattern);
    style->setFillBrushStyle(Qt::LinearGradientPattern);
    QCOMPARE(style->fillBrushStyle(), Qt::SolidPattern);
    style->setHatchColor(QColor());
    QCOMPARE(style->hatchColor(), QColor(0x1F, 0x6F, 0xB7));

    // Each edit and each toggle repaints the layer.
    QSignalSpy repaint(results.get(), &SWMMResultsLayer::repaintRequested);
    const QColor water(10, 140, 200, 200);
    const QColor line(200, 30, 30);
    style->setFillColor(water);
    QCOMPARE(repaint.count(), 1);
    style->setWallOpacity(0.5);
    QCOMPARE(repaint.count(), 2);
    style->setShowHgl(false);
    QCOMPARE(repaint.count(), 3);
    style->setHglColor(line);
    QCOMPARE(repaint.count(), 4);
    style->setHglWidth(3.0);
    QCOMPARE(repaint.count(), 5);
    style->setHglPenStyle(Qt::DotLine);
    QCOMPARE(repaint.count(), 6);
    style->setHglPenStyle(Qt::DotLine); // the same value: no repaint
    QCOMPARE(repaint.count(), 6);
    style->setHglDashScale(2.0);
    QCOMPARE(repaint.count(), 7);
    style->setHglCapStyle(Qt::RoundCap);
    QCOMPARE(repaint.count(), 8);
    const QColor hatch(200, 20, 20, 180);
    style->setHglCustomDash({2.0, 1.0});
    QCOMPARE(repaint.count(), 9);
    style->setFillBrushStyle(Qt::BDiagPattern);
    QCOMPARE(repaint.count(), 10);
    style->setHatchColor(hatch);
    QCOMPARE(repaint.count(), 11);
    row->setOpacity(0.5);
    QCOMPARE(repaint.count(), 12);
    row->setVisible(false);
    QCOMPARE(repaint.count(), 13);
    row->setVisible(true);
    row->setOpacity(1.0);

    // Saved with the row, by id.
    const QJsonObject saved = ISublayerHost::saveSublayersToJson(*results);
    auto other = std::make_unique<SWMMResultsLayer>(run.out, layer, m_ws);
    QVERIFY(other->openResults(warnings, errors));
    ISublayerHost::loadSublayersFromJson(*other, saved);
    const PipeFullnessStyle *loaded = other->pipeFullnessSublayer()->fullnessStyle();
    QCOMPARE(loaded->fillColor().rgba(), water.rgba());
    QCOMPARE(loaded->wallOpacity(), 0.5);
    QVERIFY(!loaded->showHgl());
    QCOMPARE(loaded->hglColor().rgba(), line.rgba());
    QCOMPARE(loaded->hglWidth(), 3.0);
    QCOMPARE(loaded->hglPenStyle(), Qt::DotLine);
    QCOMPARE(loaded->hglDashScale(), 2.0);
    QCOMPARE(loaded->hglCapStyle(), Qt::RoundCap);
    QCOMPARE(loaded->hglCustomDash(), (QList<qreal>{2.0, 1.0}));
    QCOMPARE(loaded->fillBrushStyle(), Qt::BDiagPattern);
    QCOMPARE(loaded->hatchColor().rgba(), hatch.rgba());
    // PF9: a saved list or fill style the row cannot draw is ignored.
    {
        PipeFullnessStyle parsed;
        parsed.fromJson({{QStringLiteral("hglCustomDash"), QJsonArray{4.0, 2.0, 1.0}},
                         {QStringLiteral("fillBrushStyle"), int(Qt::TexturePattern)}});
        QVERIFY(parsed.hglCustomDash().isEmpty());
        QCOMPARE(parsed.fillBrushStyle(), Qt::SolidPattern);
    }
    // A row saved without a style keeps the defaults.
    QJsonObject bare = saved;
    QJsonArray list = bare.value(QStringLiteral("sublayers")).toArray();
    bool found = false;
    for (int i = 0; i < list.size(); ++i) {
        QJsonObject r = list.at(i).toObject();
        if (r.value(QStringLiteral("id")).toString() == row->id()) {
            QVERIFY(r.contains(QStringLiteral("style")));
            r.remove(QStringLiteral("style"));
            list.replace(i, r);
            found = true;
        }
    }
    QVERIFY(found);
    bare.insert(QStringLiteral("sublayers"), list);
    auto fresh = std::make_unique<SWMMResultsLayer>(run.out, layer, m_ws);
    QVERIFY(fresh->openResults(warnings, errors));
    ISublayerHost::loadSublayersFromJson(*fresh, bare);
    const PipeFullnessStyle *kept = fresh->pipeFullnessSublayer()->fullnessStyle();
    QCOMPARE(kept->fillColor(), QColor(0x55, 0xA8, 0xE6));
    QCOMPARE(kept->wallOpacity(), 0.35);
    QVERIFY(kept->showHgl());
    QCOMPARE(kept->hglPenStyle(), Qt::DashLine);
    QCOMPARE(kept->hglDashScale(), 1.0);
    QCOMPARE(kept->hglCapStyle(), Qt::FlatCap);
    QVERIFY(kept->hglCustomDash().isEmpty());
    QCOMPARE(kept->fillBrushStyle(), Qt::SolidPattern);
    QCOMPARE(kept->hatchColor(), QColor(0x1F, 0x6F, 0xB7));
    fresh.reset();
    other.reset();
    results.reset();
}

void TestSceneFullness::pipeFullnessEditorEditsTheRow()
{
    // PF5: the results layer's style dialog opened on the row shows the fill's page: the row's
    // show and opacity, a note that pipes fill only At inverts, the water's color and the wall's
    // opacity, then the grade line's show, color, width, stroke style, dash scale and caps (owner
    // 2026-12-09), live both ways with the style; the line's rows apply while it shows, the scale
    // and the caps to a dashed stroke. Cancel restores the style. PF9: a Custom stroke and its dash
    // pattern (refused unless 1 to 4 pairs), the water's fill style and its hatch color.
    using OpenSWMM::Render::PipeFullnessStyle;
    using openswmmvis::ui::ColorButton;
    SurchargeRun run;
    QVERIFY(run.run());
    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, run.inp, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    auto results = std::make_unique<SWMMResultsLayer>(run.out, window->modelLayer(), m_ws);
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    auto *row = results->pipeFullnessSublayer();
    QVERIFY(row && row->style());
    PipeFullnessStyle *style = row->fullnessStyle();

    auto dialog =
        std::make_unique<openswmmvis::ui::LayerStyleDialog>(results.get(), row->id(), nullptr);
    auto *page = dialog->findChild<QWidget *>(QStringLiteral("pipeFullnessPage"));
    QVERIFY2(page, "the dialog opened on the row shows no fullness page");
    // The cones' page is not mounted with it.
    QVERIFY(!dialog->findChild<QWidget *>(QStringLiteral("surchargeConePage")));
    auto *note = page->findChild<QLabel *>(QStringLiteral("pipeFullnessNote"));
    auto *fill = page->findChild<ColorButton *>(QStringLiteral("pipeFullnessFillColor"));
    auto *wall = page->findChild<QDoubleSpinBox *>(QStringLiteral("pipeFullnessWallOpacity"));
    auto *showHgl = page->findChild<QCheckBox *>(QStringLiteral("pipeFullnessShowHgl"));
    auto *hglColor = page->findChild<ColorButton *>(QStringLiteral("pipeFullnessHglColor"));
    auto *hglWidth = page->findChild<QDoubleSpinBox *>(QStringLiteral("pipeFullnessHglWidth"));
    auto *hglStroke =
        page->findChild<openswmmvis::ui::DashStyleCombo *>(QStringLiteral("pipeFullnessHglStroke"));
    auto *hglScale = page->findChild<QDoubleSpinBox *>(QStringLiteral("pipeFullnessHglDashScale"));
    auto *hglCap = page->findChild<QComboBox *>(QStringLiteral("pipeFullnessHglCap"));
    QVERIFY(note && fill && wall && showHgl && hglColor && hglWidth);
    QVERIFY2(hglStroke && hglScale && hglCap, "no stroke style, dash scale or caps");
    auto *hglPattern = page->findChild<QLineEdit *>(QStringLiteral("pipeFullnessHglDashPattern"));
    auto *fillBrush = page->findChild<QComboBox *>(QStringLiteral("pipeFullnessFillBrush"));
    auto *hatch = page->findChild<ColorButton *>(QStringLiteral("pipeFullnessHatchColor"));
    QVERIFY2(hglPattern && fillBrush && hatch, "no dash pattern, fill style or hatch color");
    QVERIFY(note->text().contains(QStringLiteral("At invert elevations")));
    QCheckBox *show = nullptr;
    for (QCheckBox *box : page->findChildren<QCheckBox *>())
        if (box->text() == QStringLiteral("Show how full each pipe is in the 3D view"))
            show = box;
    QVERIFY(show);
    QCOMPARE(wall->minimum(), PipeFullnessStyle::kMinWallOpacity);
    QCOMPARE(wall->maximum(), 1.0);
    QCOMPARE(wall->decimals(), 2);
    QCOMPARE(hglWidth->minimum(), PipeFullnessStyle::kMinHglWidth);
    QCOMPARE(hglWidth->maximum(), PipeFullnessStyle::kMaxHglWidth);
    QCOMPARE(hglWidth->suffix(), QStringLiteral(" px"));
    QCOMPARE(hglScale->minimum(), PipeFullnessStyle::kMinHglDashScale);
    QCOMPARE(hglScale->maximum(), PipeFullnessStyle::kMaxHglDashScale);
    QCOMPARE(hglScale->decimals(), 2);
    QCOMPARE(hglScale->suffix(), QStringLiteral(" x width"));
    QCOMPARE(hglCap->count(), 3);
    QCOMPARE(hglCap->itemData(0).toInt(), int(Qt::FlatCap));
    QCOMPARE(hglCap->itemData(1).toInt(), int(Qt::SquareCap));
    QCOMPARE(hglCap->itemData(2).toInt(), int(Qt::RoundCap));
    QVERIFY(hglStroke->findData(int(Qt::CustomDashLine)) >= 0);
    QCOMPARE(hglPattern->placeholderText(), QStringLiteral("4 2 1 2"));
    QCOMPARE(fillBrush->count(), int(std::size(kFillStyles)));
    for (int i = 0; i < fillBrush->count(); ++i)
        QCOMPARE(fillBrush->itemData(i).toInt(), int(kFillStyles[i]));

    // The style's values.
    QCOMPARE(fill->color().rgba(), PipeFullnessStyle::defaultFillColor().rgba());
    QCOMPARE(wall->value(), PipeFullnessStyle::kDefaultWallOpacity);
    QVERIFY(showHgl->isChecked());
    QCOMPARE(hglColor->color().rgba(), PipeFullnessStyle::defaultHglColor().rgba());
    QCOMPARE(hglWidth->value(), PipeFullnessStyle::kDefaultHglWidth);
    QCOMPARE(hglStroke->penStyle(), PipeFullnessStyle::kDefaultHglPenStyle);
    QCOMPARE(hglScale->value(), PipeFullnessStyle::kDefaultHglDashScale);
    QCOMPARE(hglCap->currentData().toInt(), int(PipeFullnessStyle::kDefaultHglCapStyle));
    QVERIFY(show->isChecked());
    QVERIFY(hglColor->isEnabled() && hglWidth->isEnabled() && hglStroke->isEnabled() &&
            hglScale->isEnabled() && hglCap->isEnabled());
    QVERIFY(hglPattern->text().isEmpty() && !hglPattern->isEnabled()); // not custom
    QCOMPARE(fillBrush->currentData().toInt(), int(Qt::SolidPattern));
    QCOMPARE(hatch->color().rgba(), PipeFullnessStyle::defaultHatchColor().rgba());
    QVERIFY(!hatch->isEnabled()); // a solid fill has no hatch

    // Edits reach the style and the row.
    fill->setColor(QColor(10, 200, 30));
    QCOMPARE(style->fillColor().rgba(), QColor(10, 200, 30).rgba());
    wall->setValue(0.6);
    QCOMPARE(style->wallOpacity(), 0.6);
    hglColor->setColor(QColor(200, 10, 30));
    QCOMPARE(style->hglColor().rgba(), QColor(200, 10, 30).rgba());
    hglWidth->setValue(4.5);
    QCOMPARE(style->hglWidth(), 4.5);
    hglScale->setValue(2.5);
    QCOMPARE(style->hglDashScale(), 2.5);
    hglCap->setCurrentIndex(2);
    QCOMPARE(style->hglCapStyle(), Qt::RoundCap);
    hglStroke->setPenStyle(Qt::DotLine);
    QCOMPARE(style->hglPenStyle(), Qt::DotLine);
    // PF9: a custom stroke takes its pattern from the field; one that is not 1 to 4 pairs is
    // refused: the style keeps its list and the field shows it again.
    hglStroke->setPenStyle(Qt::CustomDashLine);
    QCOMPARE(style->hglPenStyle(), Qt::CustomDashLine);
    QVERIFY(hglPattern->isEnabled() && hglScale->isEnabled() && hglCap->isEnabled());
    hglPattern->setText(QStringLiteral("3 1, 1 1"));
    emit hglPattern->editingFinished();
    QCOMPARE(style->hglCustomDash(), (QList<qreal>{3.0, 1.0, 1.0, 1.0}));
    QCOMPARE(hglPattern->text(), QStringLiteral("3 1 1 1"));
    hglPattern->setText(QStringLiteral("4 2 1"));
    emit hglPattern->editingFinished();
    QCOMPARE(style->hglCustomDash(), (QList<qreal>{3.0, 1.0, 1.0, 1.0}));
    QCOMPARE(hglPattern->text(), QStringLiteral("3 1 1 1"));
    QVERIFY2(hglPattern->toolTip().contains(QStringLiteral("refused")),
             qPrintable(hglPattern->toolTip()));
    fillBrush->setCurrentIndex(fillBrush->findData(int(Qt::BDiagPattern)));
    QCOMPARE(style->fillBrushStyle(), Qt::BDiagPattern);
    QVERIFY(hatch->isEnabled());
    hatch->setColor(QColor(220, 20, 20));
    QCOMPARE(style->hatchColor().rgba(), QColor(220, 20, 20).rgba());
    // A solid line has no dashes to scale or cap.
    hglStroke->setPenStyle(Qt::SolidLine);
    QCOMPARE(style->hglPenStyle(), Qt::SolidLine);
    QVERIFY(hglStroke->isEnabled() && !hglScale->isEnabled() && !hglCap->isEnabled());
    QVERIFY(!hglPattern->isEnabled());
    showHgl->setChecked(false);
    QVERIFY(!style->showHgl());
    QVERIFY(!hglColor->isEnabled() && !hglWidth->isEnabled() && !hglStroke->isEnabled() &&
            !hglScale->isEnabled() && !hglCap->isEnabled() && !hglPattern->isEnabled());
    show->setChecked(false);
    QVERIFY(!row->isVisible());
    show->setChecked(true);

    // The style's changes reach the editors.
    style->setFillColor(QColor(1, 2, 3));
    QCOMPARE(fill->color().rgba(), QColor(1, 2, 3).rgba());
    style->setWallOpacity(0.25);
    QCOMPARE(wall->value(), 0.25);
    style->setShowHgl(true);
    QVERIFY(showHgl->isChecked());
    QVERIFY(hglColor->isEnabled() && hglWidth->isEnabled() && hglStroke->isEnabled());
    QVERIFY(!hglScale->isEnabled() && !hglCap->isEnabled()); // still solid
    style->setHglWidth(6.0);
    QCOMPARE(hglWidth->value(), 6.0);
    style->setHglPenStyle(Qt::DashDotLine);
    QCOMPARE(hglStroke->penStyle(), Qt::DashDotLine);
    QVERIFY(hglScale->isEnabled() && hglCap->isEnabled());
    style->setHglDashScale(4.0);
    QCOMPARE(hglScale->value(), 4.0);
    style->setHglCapStyle(Qt::SquareCap);
    QCOMPARE(hglCap->currentData().toInt(), int(Qt::SquareCap));
    style->setHglCustomDash({2.0, 2.0});
    QCOMPARE(hglPattern->text(), QStringLiteral("2 2"));
    QVERIFY(!hglPattern->isEnabled()); // dash-dot, not custom
    style->setHglPenStyle(Qt::CustomDashLine);
    QVERIFY(hglPattern->isEnabled());
    style->setFillBrushStyle(Qt::SolidPattern);
    QCOMPARE(fillBrush->currentData().toInt(), int(Qt::SolidPattern));
    QVERIFY(!hatch->isEnabled());
    style->setHatchColor(QColor(5, 6, 7));
    QCOMPARE(hatch->color().rgba(), QColor(5, 6, 7).rgba());

    // Cancel restores the style.
    auto *buttons = dialog->findChild<QDialogButtonBox *>();
    QVERIFY(buttons && buttons->button(QDialogButtonBox::Cancel));
    buttons->button(QDialogButtonBox::Cancel)->click();
    QCOMPARE(style->fillColor(), PipeFullnessStyle::defaultFillColor());
    QCOMPARE(style->wallOpacity(), PipeFullnessStyle::kDefaultWallOpacity);
    QVERIFY(style->showHgl());
    QCOMPARE(style->hglColor(), PipeFullnessStyle::defaultHglColor());
    QCOMPARE(style->hglWidth(), PipeFullnessStyle::kDefaultHglWidth);
    QCOMPARE(style->hglPenStyle(), PipeFullnessStyle::kDefaultHglPenStyle);
    QCOMPARE(style->hglDashScale(), PipeFullnessStyle::kDefaultHglDashScale);
    QCOMPARE(style->hglCapStyle(), PipeFullnessStyle::kDefaultHglCapStyle);
    QVERIFY(style->hglCustomDash().isEmpty());
    QCOMPARE(style->fillBrushStyle(), Qt::SolidPattern);
    QCOMPARE(style->hatchColor(), PipeFullnessStyle::defaultHatchColor());
    dialog.reset();
    results.reset();
}

void TestSceneFullness::conduitsCarryTheProfileFloorsAndCrowns()
{
    // PF2: with a terrain and the network At inverts, each link drawn as a tube carries where
    // water stands in it by the Profile Plot's rules: a conduit's floors are its ends' inverts
    // plus their offsets, its crowns a full depth over them, its axis halfway; a weir's floor is
    // its crest at both ends and it has no crown. It also carries the pieces it is drawn with,
    // from its from-node to its to-node, each one of the chunk's link segments, on the axis at
    // its height as displayed. The levels stay in the engine's units at any exaggeration. The
    // flat network carries none.
    auto window = std::make_unique<SWMMVisProjectWindow>(
        m_ws, fixture(QStringLiteral("scene_network_surcharge.inp")), nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    const GeoFrame frame(window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());
    PlateauHeights plateau(0.0f);
    HeightField field;
    field.setProvider(&plateau);

    struct Expected {
        const char *name;
        const char *from;
        const char *to;
        double floor[2];
        double crown[2];
        double yFull;
        std::size_t pieces;
    };
    const double none = qQNaN();
    // C1 bends halfway along (two pieces of equal length); the others are straight.
    const Expected expected[] = {{"C1", "J1", "J2", {10.0, 9.0}, {11.0, 10.0}, 1.0, 2},
                                 {"C2", "J2", "O1", {9.0, 8.0}, {10.0, 9.0}, 1.0, 1},
                                 {"C3", "SU1", "J1", {11.0, 10.5}, {12.0, 11.5}, 1.0, 1},
                                 {"W1", "J2", "O2", {9.8, 9.8}, {none, none}, 0.4, 1}};
    for (const double exaggeration : {1.0, 3.0}) {
        field.setRelief(exaggeration, 0.0);
        const auto network = buildNetworkSnapshot(*layer, frame, &field);
        QVERIFY(network->elevated);
        QCOMPARE(network->metersPerLength, 1.0);
        QCOMPARE(network->conduits.size(), std::size(expected));
        for (const Expected &e : expected) {
            const NetworkConduit *conduit = nullptr;
            for (const NetworkConduit &c : network->conduits)
                if (c.feature < network->features.size() &&
                    featureName(*layer, network->features[c.feature]) == QLatin1String(e.name))
                    conduit = &c;
            QVERIFY2(conduit, e.name);
            QCOMPARE(network->features[conduit->feature].kind, NetworkFeature::Link);
            QCOMPARE(featureName(*layer, NetworkFeature{NetworkFeature::Node, conduit->node[0]}),
                     QLatin1String(e.from));
            QCOMPARE(featureName(*layer, NetworkFeature{NetworkFeature::Node, conduit->node[1]}),
                     QLatin1String(e.to));
            for (int end = 0; end < 2; ++end) {
                const QString where = QStringLiteral("%1 end %2 at exaggeration %3")
                                          .arg(QLatin1String(e.name))
                                          .arg(end)
                                          .arg(exaggeration);
                QVERIFY2(
                    std::abs(conduit->floor[end] - e.floor[end]) < 1e-9,
                    qPrintable(where +
                               QStringLiteral(": floor %1").arg(conduit->floor[end], 0, 'g', 12)));
                if (std::isnan(e.crown[end]))
                    QVERIFY2(std::isnan(conduit->crown[end]), qPrintable(where));
                else
                    QVERIFY2(std::abs(conduit->crown[end] - e.crown[end]) < 1e-9,
                             qPrintable(where + QStringLiteral(": crown %1")
                                                    .arg(conduit->crown[end], 0, 'g', 12)));
                QVERIFY2(std::abs(conduit->axis[end] - (e.floor[end] + 0.5 * e.yFull)) < 1e-9,
                         qPrintable(where));
            }
            QVERIFY2(std::abs(conduit->yFull - e.yFull) < 1e-9, e.name);
            QVERIFY2(std::abs(conduit->tube - e.yFull) < 1e-6, e.name);

            // The pieces run from 0 to 1 without a gap, each a drawn tube piece of the link, its
            // ends on the axis at their share of the length, as displayed.
            const std::vector<NetworkConduitPiece> &pieces = conduit->pieces;
            QCOMPARE(pieces.size(), e.pieces);
            QCOMPARE(pieces.front().t0, 0.0f);
            QVERIFY2(std::abs(pieces.back().t1 - 1.0f) < 1e-6f, e.name);
            if (e.pieces == 2)
                QVERIFY2(std::abs(pieces.front().t1 - 0.5f) < 1e-6f, e.name);
            for (std::size_t k = 0; k < pieces.size(); ++k) {
                const NetworkConduitPiece &piece = pieces[k];
                QVERIFY(piece.t1 > piece.t0);
                if (k > 0)
                    QCOMPARE(piece.t0, pieces[k - 1].t1);
                QVERIFY(piece.chunk < network->chunks.size());
                const NetworkChunk &chunk = network->chunks[piece.chunk];
                bool drawn = false;
                for (std::size_t s = chunk.outlineSegments; s < chunk.segments.size(); ++s) {
                    const NetworkSegment &segment = chunk.segments[s];
                    if (chunk.segmentFeatures[s] == conduit->feature &&
                        std::equal(segment.a, segment.a + 3, piece.a) &&
                        std::equal(segment.b, segment.b + 3, piece.b)) {
                        drawn = true;
                        QCOMPARE(segment.tube, conduit->tube);
                    }
                }
                QVERIFY2(drawn, qPrintable(QStringLiteral("%1 piece %2 is not a drawn segment")
                                               .arg(QLatin1String(e.name))
                                               .arg(k)));
                const auto axisAt = [&](double t) {
                    return conduit->axis[0] + (conduit->axis[1] - conduit->axis[0]) * t;
                };
                const double heightA =
                    GeoFrame::geodeticFromEcef(toWorld(chunk.anchor, piece.a)).height;
                const double heightB =
                    GeoFrame::geodeticFromEcef(toWorld(chunk.anchor, piece.b)).height;
                QVERIFY2(
                    std::abs(heightA - field.relief(axisAt(piece.t0))) < 0.01,
                    qPrintable(QStringLiteral("%1: %2 m").arg(QLatin1String(e.name)).arg(heightA)));
                QVERIFY2(
                    std::abs(heightB - field.relief(axisAt(piece.t1))) < 0.01,
                    qPrintable(QStringLiteral("%1: %2 m").arg(QLatin1String(e.name)).arg(heightB)));
            }
        }
    }
    // Neither the network without a terrain nor the one On surface has tubes.
    QVERIFY(buildNetworkSnapshot(*layer, frame)->conduits.empty());
    QVERIFY(
        buildNetworkSnapshot(*layer, frame, &field, NetworkPlacement::OnSurface)->conduits.empty());
}

void TestSceneFullness::pipeFullnessFollowsTheHeads()
{
    // PF3: at each step the water in each tube stands at the higher of each end node's head (read
    // here from the .out with the engine's reader) and the end's floor, straight between the ends,
    // in true meters over the axis whatever the exaggeration; a tube whose ends are both under
    // its fill's bottom holds none. Every tube's wall is see-through, nothing else's. Where the
    // head is over the crown the grade line runs over the tube at the head's height as displayed,
    // clipped where it crosses the crown (there it is at the crown), never over the weir (no
    // crown). The style's colors (times the row's and the layer's opacity), width and dash. None
    // with the row or the layer hidden, or with the flat network.
    using OpenSWMM::Render::PipeFullnessStyle;
    SurchargeRun run;
    QVERIFY(run.run());
    const std::map<QString, std::vector<double>> heads = headsByNode(run.out);
    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, run.inp, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    auto results = std::make_unique<SWMMResultsLayer>(run.out, layer, m_ws);
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    QVERIFY(heads.count(QStringLiteral("J1")));
    QCOMPARE(results->totalTimeSteps(), int(heads.at(QStringLiteral("J1")).size()));
    auto *row = results->pipeFullnessSublayer();
    QVERIFY(row);
    PipeFullnessStyle *style = row->fullnessStyle();
    const GeoFrame frame(window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());
    PlateauHeights plateau(0.0f);
    HeightField field;
    field.setProvider(&plateau);

    struct Fill {
        std::size_t chunk;
        const float *a;
        const float *b;
        double radius;
        double levelA;
        double levelB;
    };
    struct Line {
        std::size_t chunk;
        Vec3d a;
        Vec3d b;
        int caps;
    };
    int periodsWithLine = 0;
    int periodsWithoutLine = 0;
    int partFull = 0;
    int clippedEnds = 0;
    for (const double exaggeration : {1.0, 3.0}) {
        field.setRelief(exaggeration, 0.0);
        const auto network = buildNetworkSnapshot(*layer, frame, &field);
        QVERIFY(network->elevated);
        QCOMPARE(network->conduits.size(), std::size_t(4));
        const double mpl = network->metersPerLength;
        std::set<quint32> tubes;
        for (const NetworkConduit &c : network->conduits)
            tubes.insert(c.feature);
        for (int p = 0; p < results->totalTimeSteps(); ++p) {
            const QString when =
                QStringLiteral("period %1 at exaggeration %2").arg(p).arg(exaggeration);
            results->setCurrentTimeStep(p);
            const auto fullness = buildPipeFullness(*results, *network, frame, &field);
            QVERIFY2(fullness, qPrintable(when));
            QCOMPARE(fullness->networkRevision, network->revision);
            QCOMPARE(fullness->wallOpacity, float(style->wallOpacity()));
            QCOMPARE(fullness->walls.size(), network->features.size());
            for (std::size_t f = 0; f < network->features.size(); ++f)
                QVERIFY2(fullness->walls[f] == (tubes.count(quint32(f)) ? 1 : 0),
                         qPrintable(when + QStringLiteral(": feature %1").arg(f)));

            // What the profile draws, worked out here.
            std::vector<Fill> fills;
            std::vector<Line> lines;
            for (const NetworkConduit &c : network->conduits) {
                double hgl[2];
                for (int end = 0; end < 2; ++end) {
                    const QString node =
                        featureName(*layer, NetworkFeature{NetworkFeature::Node, c.node[end]});
                    QVERIFY2(heads.count(node), qPrintable(node));
                    hgl[end] = std::max(heads.at(node)[std::size_t(p)], c.floor[end]);
                }
                const double radius = 0.97 * 0.5 * c.tube;
                const double level[2] = {(hgl[0] - c.axis[0]) * mpl, (hgl[1] - c.axis[1]) * mpl};
                const auto levelAt = [&](double t) { return level[0] + (level[1] - level[0]) * t; };
                if (level[0] > -radius || level[1] > -radius)
                    for (const NetworkConduitPiece &piece : c.pieces)
                        fills.push_back({piece.chunk, piece.a, piece.b, radius, levelAt(piece.t0),
                                         levelAt(piece.t1)});
                if (std::abs(level[0]) < radius || std::abs(level[1]) < radius)
                    ++partFull;
                if (std::isnan(c.crown[0]) || std::isnan(c.crown[1]))
                    continue;
                const bool over[2] = {hgl[0] > c.crown[0], hgl[1] > c.crown[1]};
                if (!over[0] && !over[1])
                    continue;
                double lo = 0.0;
                double hi = 1.0;
                double crossing = -1.0;
                if (over[0] != over[1]) {
                    // buildHglFillTop's crossing.
                    crossing =
                        (c.crown[0] - hgl[0]) / ((hgl[1] - hgl[0]) - (c.crown[1] - c.crown[0]));
                    (over[0] ? hi : lo) = crossing;
                }
                const auto hglAt = [&](double t) { return hgl[0] + (hgl[1] - hgl[0]) * t; };
                const auto crownAt = [&](double t) {
                    return c.crown[0] + (c.crown[1] - c.crown[0]) * t;
                };
                for (const NetworkConduitPiece &piece : c.pieces) {
                    const double ta = std::max<double>(piece.t0, lo);
                    const double tb = std::min<double>(piece.t1, hi);
                    if (!(tb > ta))
                        continue;
                    const Vec3d anchor = network->chunks[piece.chunk].anchor;
                    const Vec3d a = toWorld(anchor, piece.a);
                    const Vec3d b = toWorld(anchor, piece.b);
                    // Over the axis point at t, at the head's height as displayed.
                    const auto lifted = [&](double t) {
                        const Vec3d axis = a + (b - a) * ((t - piece.t0) / (piece.t1 - piece.t0));
                        const GeoPoint g = GeoFrame::geodeticFromEcef(axis);
                        return GeoFrame::ecefFromGeodetic(g.lon, g.lat,
                                                          field.relief(hglAt(t) * mpl));
                    };
                    lines.push_back({piece.chunk, lifted(ta), lifted(tb),
                                     (ta == lo ? 1 : 0) + (tb == hi ? 2 : 0)});
                    // Where the line is clipped it is at the crown.
                    for (const double t : {ta, tb})
                        if (t == crossing) {
                            QVERIFY(std::abs(hglAt(t) - crownAt(t)) < 1e-9);
                            ++clippedEnds;
                        }
                }
            }

            // The snapshot holds exactly those.
            int fillCount = 0;
            int hglCount = 0;
            for (const PipeFullnessChunk &chunk : fullness->chunks) {
                QVERIFY(chunk.networkChunk < network->chunks.size());
                fillCount += int(chunk.fills.size());
                hglCount += int(chunk.hgl.size());
            }
            QCOMPARE(fullness->fillCount, fillCount);
            QCOMPARE(fullness->hglCount, hglCount);
            QVERIFY2(
                fillCount == int(fills.size()),
                qPrintable(
                    when +
                    QStringLiteral(": %1 fills, expected %2").arg(fillCount).arg(fills.size())));
            QVERIFY2(hglCount == int(lines.size()),
                     qPrintable(when + QStringLiteral(": %1 line pieces, expected %2")
                                           .arg(hglCount)
                                           .arg(lines.size())));
            for (const Fill &e : fills) {
                const PipeFillPiece *found = nullptr;
                for (const PipeFullnessChunk &chunk : fullness->chunks)
                    if (chunk.networkChunk == e.chunk)
                        for (const PipeFillPiece &fill : chunk.fills)
                            if (std::equal(fill.a, fill.a + 3, e.a) &&
                                std::equal(fill.b, fill.b + 3, e.b))
                                found = &fill;
                QVERIFY2(found, qPrintable(when + QStringLiteral(": a fill is missing")));
                QVERIFY(std::abs(found->radius - e.radius) < 1e-6);
                QVERIFY2(std::abs(found->levelA - e.levelA) < 1e-4 &&
                             std::abs(found->levelB - e.levelB) < 1e-4,
                         qPrintable(when + QStringLiteral(": levels %1, %2; expected %3, %4")
                                               .arg(found->levelA)
                                               .arg(found->levelB)
                                               .arg(e.levelA)
                                               .arg(e.levelB)));
                QCOMPARE(unpack(found->color), style->fillColor());
            }
            for (const Line &e : lines) {
                const NetworkSegment *found = nullptr;
                for (const PipeFullnessChunk &chunk : fullness->chunks) {
                    if (chunk.networkChunk != e.chunk)
                        continue;
                    const Vec3d anchor = network->chunks[chunk.networkChunk].anchor;
                    for (const NetworkSegment &segment : chunk.hgl)
                        if ((toWorld(anchor, segment.a) - e.a).length() < 0.01 &&
                            (toWorld(anchor, segment.b) - e.b).length() < 0.01)
                            found = &segment;
                }
                QVERIFY2(found,
                         qPrintable(when + QStringLiteral(": a grade line piece at %1 m "
                                                          "is missing")
                                               .arg(GeoFrame::geodeticFromEcef(e.a).height)));
                QCOMPARE(int(found->caps), e.caps);
                QCOMPARE(unpack(found->color), style->hglColor());
                QCOMPARE(found->width, float(style->hglWidth()));
                // Owner 2026-12-09: Qt's Dash (code 2), flat, its 6 widths long.
                QCOMPARE(found->pattern, 2.0f);
                QCOMPARE(found->dashCap, 0.0f);
                QCOMPARE(found->dash, float(6.0 * style->hglWidth() * style->hglDashScale()));
                QCOMPARE(found->tube, 0.0f);
                QCOMPARE(found->onSurface, 0.0f);
                QCOMPARE(found->selectedColor, 0u);
            }
            ++(lines.empty() ? periodsWithoutLine : periodsWithLine);
        }
    }
    QVERIFY(periodsWithLine >= 2 && periodsWithoutLine >= 2);
    QVERIFY(partFull > 0);
    QVERIFY(clippedEnds > 0);

    // The style and the opacities: at a period with the line.
    const auto network = buildNetworkSnapshot(*layer, frame, &field);
    int lined = -1;
    for (int p = 0; p < results->totalTimeSteps() && lined < 0; ++p) {
        results->setCurrentTimeStep(p);
        const auto fullness = buildPipeFullness(*results, *network, frame, &field);
        if (fullness && fullness->hglCount > 0)
            lined = p;
    }
    QVERIFY(lined >= 0);
    const QColor water(10, 140, 200);
    const QColor line(200, 30, 30);
    style->setFillColor(water);
    style->setHglColor(line);
    style->setHglWidth(3.0);
    style->setHglPenStyle(Qt::DashDotLine);
    style->setHglDashScale(2.0);
    style->setHglCapStyle(Qt::RoundCap);
    style->setWallOpacity(0.6);
    row->setOpacity(0.5);
    results->setOpacity(0.8);
    std::shared_ptr<const PipeFullnessSnapshot> styled =
        buildPipeFullness(*results, *network, frame, &field);
    QVERIFY(styled && styled->hglCount > 0 && styled->fillCount > 0);
    QCOMPARE(styled->wallOpacity, 0.6f);
    for (const PipeFullnessChunk &chunk : styled->chunks) {
        for (const PipeFillPiece &fill : chunk.fills) {
            QCOMPARE(unpack(fill.color).rgb(), water.rgb());
            QVERIFY2(std::abs(unpack(fill.color).alpha() - 102) <= 1,
                     qPrintable(QString::number(unpack(fill.color).alpha())));
        }
        for (const NetworkSegment &segment : chunk.hgl) {
            QCOMPARE(unpack(segment.color).rgb(), line.rgb());
            QVERIFY(std::abs(unpack(segment.color).alpha() - 102) <= 1);
            QCOMPARE(segment.width, 3.0f);
            QCOMPARE(segment.pattern, 4.0f); // Qt::DashDotLine
            QCOMPARE(segment.dashCap, 2.0f); // round
            QCOMPARE(segment.dash, 54.0f);   // its 9 widths of 3 px, twice
        }
    }
    row->setOpacity(1.0);
    results->setOpacity(1.0);
    // Without the line the water stays.
    style->setShowHgl(false);
    {
        const auto plain = buildPipeFullness(*results, *network, frame, &field);
        QVERIFY(plain);
        QCOMPARE(plain->hglCount, 0);
        QCOMPARE(plain->fillCount, styled->fillCount);
    }
    style->setShowHgl(true);
    // Nor with no pen; a solid one is code 1.
    style->setHglPenStyle(Qt::NoPen);
    {
        const auto plain = buildPipeFullness(*results, *network, frame, &field);
        QVERIFY(plain);
        QCOMPARE(plain->hglCount, 0);
        QCOMPARE(plain->fillCount, styled->fillCount);
    }
    style->setHglPenStyle(Qt::SolidLine);
    {
        const auto solid = buildPipeFullness(*results, *network, frame, &field);
        QVERIFY(solid && solid->hglCount > 0);
        for (const PipeFullnessChunk &chunk : solid->chunks)
            for (const NetworkSegment &segment : chunk.hgl)
                QCOMPARE(segment.pattern, 1.0f);
    }
    // PF9: a custom stroke is code 6 with its list (zeros after the last pair), its period the
    // list's widths times the width and the scale; without a list it is solid.
    style->setHglPenStyle(Qt::CustomDashLine);
    {
        const auto bare = buildPipeFullness(*results, *network, frame, &field);
        QVERIFY(bare && bare->hglCount > 0);
        for (const PipeFullnessChunk &chunk : bare->chunks)
            for (const NetworkSegment &segment : chunk.hgl)
                QCOMPARE(segment.pattern, 1.0f);
    }
    style->setHglCustomDash({3.0, 1.0, 1.0, 1.0});
    {
        const auto custom = buildPipeFullness(*results, *network, frame, &field);
        QVERIFY(custom && custom->hglCount > 0);
        const float expected[8] = {3.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        for (const PipeFullnessChunk &chunk : custom->chunks)
            for (const NetworkSegment &segment : chunk.hgl) {
                QCOMPARE(segment.pattern, 6.0f);
                QCOMPARE(segment.dash, 36.0f); // 6 widths of 3 px, twice
                QVERIFY(std::equal(segment.custom, segment.custom + 8, expected));
            }
    }
    style->setHglCustomDash({});
    style->setHglPenStyle(Qt::DashLine);
    // PF9: each piece of water carries its fill style's pattern, Qt's own 8x8 bits (none when
    // solid), and the hatch color at the water's opacities.
    {
        const QColor hatch(220, 20, 20, 200);
        style->setHatchColor(hatch);
        row->setOpacity(0.5);
        // Qt's patterns, read independently: a horizontal row, a vertical column, a checkerboard;
        // Dense1 paints most of the cell.
        const auto bits = [](const std::array<quint32, 2> &mask) {
            return std::popcount(mask[0]) + std::popcount(mask[1]);
        };
        QCOMPARE(bits(qtHatchMask(Qt::HorPattern)), 8);
        QCOMPARE(bits(qtHatchMask(Qt::VerPattern)), 8);
        QCOMPARE(bits(qtHatchMask(Qt::Dense4Pattern)), 32);
        QVERIFY(bits(qtHatchMask(Qt::Dense1Pattern)) > 48);
        for (const Qt::BrushStyle fillStyle : kFillStyles) {
            style->setFillBrushStyle(fillStyle);
            const auto hatched = buildPipeFullness(*results, *network, frame, &field);
            QVERIFY(hatched && hatched->fillCount > 0);
            const std::array<quint32, 2> mask = qtHatchMask(fillStyle);
            for (const PipeFullnessChunk &chunk : hatched->chunks)
                for (const PipeFillPiece &fill : chunk.fills) {
                    QVERIFY2(fill.hatch[0] == mask[0] && fill.hatch[1] == mask[1],
                             qPrintable(QStringLiteral("fill style %1: %2 %3, Qt's %4 %5")
                                            .arg(int(fillStyle))
                                            .arg(fill.hatch[0], 8, 16, QLatin1Char('0'))
                                            .arg(fill.hatch[1], 8, 16, QLatin1Char('0'))
                                            .arg(mask[0], 8, 16, QLatin1Char('0'))
                                            .arg(mask[1], 8, 16, QLatin1Char('0'))));
                    QCOMPARE(unpack(fill.hatchColor).rgb(), hatch.rgb());
                    QVERIFY2(std::abs(unpack(fill.hatchColor).alpha() - 100) <= 1,
                             qPrintable(QString::number(unpack(fill.hatchColor).alpha())));
                }
        }
        row->setOpacity(1.0);
        style->setFillBrushStyle(Qt::SolidPattern);
    }
    // None with the row or the layer hidden or transparent, or with the flat network.
    row->setVisible(false);
    QVERIFY(!buildPipeFullness(*results, *network, frame, &field));
    row->setVisible(true);
    row->setOpacity(0.0);
    QVERIFY(!buildPipeFullness(*results, *network, frame, &field));
    row->setOpacity(1.0);
    results->setVisible(false);
    QVERIFY(!buildPipeFullness(*results, *network, frame, &field));
    results->setVisible(true);
    QVERIFY(buildPipeFullness(*results, *network, frame, &field));
    const auto flat = buildNetworkSnapshot(*layer, frame);
    QVERIFY(!flat->elevated);
    QVERIFY(!buildPipeFullness(*results, *flat, frame, &field));
    results.reset();
}

void TestSceneFullness::pipesFillToTheirHeads()
{
    // PF4: seen from straight above, the water in C2 shows as wide as the capsule cut by its
    // surface at C2's middle: the surface's chord while the water is under the axis, the fill's
    // whole width once it is over (the wet wall beside it); checked at every kind of step the run
    // has, the full one where the water stands highest. C2 is never dry in it (a few centimeters stay, over the fill's 1.5 cm rim), so the
    // walls are read on a step's snapshot without its water: no water is drawn; the wall tints
    // the ground but less than the opaque pipe does; at full opacity it is the opaque pipe; and at
    // C1's bend, where two pieces share an end, it is tinted once, as along a piece. Images go to
    // SCENE_TEST_OUTPUT/fullness.
    using OpenSWMM::Render::PipeFullnessStyle;
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SurchargeRun run;
    QVERIFY(run.run());
    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, run.inp, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    // The arrowheads sit at the links' middles, where the pixels are read; the conduits gray.
    SWMMElementSymbol conduitSymbol = layer->conduitSymbol();
    conduitSymbol.showArrows = false;
    conduitSymbol.fillColor = QColor(128, 128, 128);
    layer->setConduitSymbol(conduitSymbol);
    auto results = std::make_unique<SWMMResultsLayer>(run.out, layer, m_ws);
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    PipeFullnessStyle *style = results->pipeFullnessSublayer()->fullnessStyle();
    const QColor magenta(255, 0, 255);
    style->setFillColor(magenta);
    style->setWallOpacity(0.05); // The water shows through all but untouched.
    style->setShowHgl(false);    // Over the pipe from above; theHglDashesOverASurchargedPipe.
    const GeoFrame frame(window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());
    PlateauHeights plateau(0.0f); // The pipes (8 to 12 m) stand over the ground.
    HeightField field;
    field.setProvider(&plateau);
    field.setRelief(1.0, 0.0);
    const auto network = buildNetworkSnapshot(*layer, frame, &field);
    QVERIFY(network->elevated);

    const Place middle = {"C2", 0.5 * (1161300.0 + 1161500.0), 7430000.0};
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldAt(frame, middle, 0.0), 20.0, 0.0, 0.0);
    const double pixelsPerMeter = camera.view().pixelsPerUnitAt(1.0);
    QVERIFY2(pixelsPerMeter > 16.0 && pixelsPerMeter < 40.0,
             qPrintable(QString::number(pixelsPerMeter)));
    const std::optional<QPointF> axisAt = camera.pixelAt(worldAt(frame, middle, 9.0));
    QVERIFY(axisAt);
    const QPoint axis(int(std::floor(axisAt->x())), int(std::floor(axisAt->y())));

    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(network);
    GlobeRenderer::FrameInput input = inputFor(camera);
    input.exaggeration = 1.0;
    input.worldBasemap = false;
    input.surfaceColor = QColor(244, 244, 240);
    const auto draw = [&](std::shared_ptr<const PipeFullnessSnapshot> fullness,
                          const QString &name) {
        pass->setFullness(std::move(fullness));
        const QImage image = drawOffscreen(*device.rhi, renderer, input);
        image.save(outputDir() + QStringLiteral("/%1.png").arg(name));
        return image;
    };
    // The water across C2 (north-south through its middle): its magenta pixels.
    const auto waterAcross = [&](const QImage &image) {
        int count = 0;
        for (int y = 0; y < image.height(); ++y) {
            const QColor c = image.pixelColor(axis.x(), y);
            if (c.red() > c.green() + 60 && c.blue() > c.green() + 60)
                ++count;
        }
        return count;
    };

    // C2's piece and its water's width at its middle, by the snapshot's levels.
    const NetworkConduit *c2 = nullptr;
    for (const NetworkConduit &c : network->conduits)
        if (featureName(*layer, network->features[c.feature]) == QLatin1String("C2"))
            c2 = &c;
    QVERIFY(c2 && c2->pieces.size() == 1);
    const NetworkConduitPiece &piece = c2->pieces.front();
    const auto fillOf = [&](const PipeFullnessSnapshot &fullness) -> const PipeFillPiece * {
        for (const PipeFullnessChunk &chunk : fullness.chunks)
            if (chunk.networkChunk == piece.chunk)
                for (const PipeFillPiece &fill : chunk.fills)
                    if (std::equal(fill.a, fill.a + 3, piece.a) &&
                        std::equal(fill.b, fill.b + 3, piece.b))
                        return &fill;
        return nullptr;
    };
    // The water's surface across the pipe, px: its chord, over the axis the whole width.
    const auto chordOf = [&](double level, double r) {
        return level > -r && level < r ? 2.0 * std::sqrt(r * r - level * level) * pixelsPerMeter
                                       : 0.0;
    };
    const auto widthOf = [&](const PipeFullnessSnapshot &fullness) {
        const PipeFillPiece *fill = fillOf(fullness);
        if (!fill)
            return 0.0;
        const double level = 0.5 * (fill->levelA + fill->levelB);
        return level >= 0.0 ? 2.0 * fill->radius * pixelsPerMeter : chordOf(level, fill->radius);
    };
    const double full = 2.0 * 0.97 * 0.5 * c2->tube * pixelsPerMeter;
    // The full step whose water stands highest over the axis: from above, the wet wall beside
    // its surface shows, the surface alone being narrower than the pipe by more than 4 px.
    int fullest = -1;
    double fullestLevel = 0.0;
    double fullestRadius = 0.0;
    for (int p = 0; p < results->totalTimeSteps(); ++p) {
        results->setCurrentTimeStep(p);
        const auto fullness = buildPipeFullness(*results, *network, frame, &field);
        QVERIFY(fullness);
        if (const PipeFillPiece *fill = fillOf(*fullness)) {
            const double level = 0.5 * (fill->levelA + fill->levelB);
            if (level >= 0.0 && (fullest < 0 || level > fullestLevel)) {
                fullest = p;
                fullestLevel = level;
                fullestRadius = fill->radius;
            }
        }
    }
    QVERIFY2(fullest >= 0 && full - chordOf(fullestLevel, fullestRadius) > 4.0,
             qPrintable(QStringLiteral("C2's highest water %1 m over its axis").arg(fullestLevel)));
    int partFull = 0;
    int filled = 0;
    std::set<int> kinds;
    std::vector<double> widths; // the part-full widths rendered
    for (int p = 0; p < results->totalTimeSteps(); ++p) {
        results->setCurrentTimeStep(p);
        const auto fullness = buildPipeFullness(*results, *network, frame, &field);
        QVERIFY(fullness);
        const double expected = widthOf(*fullness);
        const int kind = expected <= 0.0 ? 0 : (expected >= full - 0.5 ? 2 : 1);
        // Up to four part-full steps of distinct widths, the fullest step.
        if (kind == 0 || (kind == 2 && p != fullest))
            continue;
        if (kind == 1) {
            if (widths.size() >= 4 || std::any_of(widths.cbegin(), widths.cend(), [&](double w) {
                    return std::abs(w - expected) < 2.0;
                }))
                continue;
            widths.push_back(expected);
        }
        kinds.insert(kind);
        const QImage image = draw(fullness, QStringLiteral("fill_period_%1").arg(p));
        QVERIFY(!image.isNull());
        const int across = waterAcross(image);
        QVERIFY2(std::abs(across - expected) <= 2.5,
                 qPrintable(QStringLiteral("period %1: %2 px of water across C2, expected %3")
                                .arg(p)
                                .arg(across)
                                .arg(expected, 0, 'f', 1)));
        ++(kind == 1 ? partFull : filled);
    }
    QVERIFY2(partFull >= 1 && filled == 1,
             qPrintable(QStringLiteral("part full %1, full %2").arg(partFull).arg(filled)));
    // The step's walls without its water: no water drawn.
    const auto wallsOnly = [&]() -> std::shared_ptr<const PipeFullnessSnapshot> {
        const auto built = buildPipeFullness(*results, *network, frame, &field);
        if (!built)
            return nullptr;
        auto copy = std::make_shared<PipeFullnessSnapshot>(*built);
        for (PipeFullnessChunk &chunk : copy->chunks)
            chunk.fills.clear();
        copy->fillCount = 0;
        return copy;
    };
    {
        const QImage image = draw(wallsOnly(), QStringLiteral("fill_none"));
        QCOMPARE(waterAcross(image), 0);
    }

    // The wall over the ground: see-through at its opacity, opaque at 1.
    style->setWallOpacity(PipeFullnessStyle::kDefaultWallOpacity);
    GlobeRenderer plain;
    plain.setHeightProvider(&plateau);
    const QImage ground = drawOffscreen(*device.rhi, plain, input);
    QVERIFY(!ground.isNull());
    const QImage opaque = draw(nullptr, QStringLiteral("wall_opaque"));
    const QImage seeThrough = draw(wallsOnly(), QStringLiteral("wall_035"));
    QVERIFY(!opaque.isNull() && !seeThrough.isNull());
    QVERIFY(pass->stats().walled > 0);
    const QColor bare = ground.pixelColor(axis);
    const QColor tinted = seeThrough.pixelColor(axis);
    const QColor solid = opaque.pixelColor(axis);
    QVERIFY2(colorDistance(tinted, bare) > 8 && colorDistance(tinted, solid) > 24,
             qPrintable(QStringLiteral("the wall %1 over the ground %2; the opaque pipe %3")
                            .arg(tinted.name(), bare.name(), solid.name())));
    style->setWallOpacity(1.0);
    const QImage whole = draw(wallsOnly(), QStringLiteral("wall_100"));
    QVERIFY2(colorDistance(whole.pixelColor(axis), solid) <= 2,
             qPrintable(QStringLiteral("%1 at full opacity, the opaque pipe %2")
                            .arg(whole.pixelColor(axis).name(), solid.name())));
    style->setWallOpacity(PipeFullnessStyle::kDefaultWallOpacity);

    // C1's bend: on the axis where its two pieces meet the wall is tinted as along a piece.
    const Place bend = {"C1 bend", 1161150.0, 7429940.0};
    const Place along = {"C1 piece", 0.5 * (1161000.0 + 1161150.0), 0.5 * (7430000.0 + 7429940.0)};
    camera.lookAt(worldAt(frame, bend, 0.0), 20.0, 0.0, 0.0);
    input = inputFor(camera);
    input.exaggeration = 1.0;
    input.worldBasemap = false;
    input.surfaceColor = QColor(244, 244, 240);
    const QImage joint = draw(wallsOnly(), QStringLiteral("wall_joint"));
    const QImage jointGround = drawOffscreen(*device.rhi, plain, input);
    const auto pixelOf = [&](const Place &place) {
        const std::optional<QPointF> at = camera.pixelAt(worldAt(frame, place, 10.0));
        return at ? QPoint(int(std::floor(at->x())), int(std::floor(at->y()))) : QPoint(-1, -1);
    };
    // The piece's middle lies tens of meters from the bend, off this view, so its tint is read
    // beside the bend, 3 m along the first piece toward J1.
    const double back = 3.0 / (worldAt(frame, along, 10.0) - worldAt(frame, bend, 10.0)).length();
    const Place nearBend = {"C1 near the bend", bend.x + (along.x - bend.x) * back,
                            bend.y + (along.y - bend.y) * back};
    const QPoint atBend = pixelOf(bend);
    const QPoint atPiece = pixelOf(nearBend);
    QVERIFY(QRect(0, 0, 400, 300).contains(atBend) && QRect(0, 0, 400, 300).contains(atPiece));
    QVERIFY2(colorDistance(joint.pixelColor(atPiece), jointGround.pixelColor(atPiece)) > 8,
             "no wall over C1");
    QVERIFY2(
        colorDistance(joint.pixelColor(atBend), joint.pixelColor(atPiece)) <= 4,
        qPrintable(QStringLiteral("the bend %1, the piece %2: tinted twice")
                       .arg(joint.pixelColor(atBend).name(), joint.pixelColor(atPiece).name())));
    results.reset();
}

void TestSceneFullness::theHglDashesOverASurchargedPipe()
{
    // PF4: at a step whose head at J1 is over C1's crown and at J2 under it, the grade line runs
    // over C1 from J1 to where it crosses the crown, and stops there. Owner 2026-12-09: in Qt's
    // exact patterns, 4 px wide: Dash 16 on 8 off, Dot 4 on 8 off, DashDot long and short dashes
    // in turn, round caps half a width past each end; a square cap covers more than a round one,
    // a round more than a flat; solid is one run; no pen and no line draw nothing.
    // Seen from straight above around the crossing, the line lies over the pipe's axis, drawn
    // over it in red.
    using OpenSWMM::Render::PipeFullnessStyle;
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SurchargeRun run;
    QVERIFY(run.run());
    const std::map<QString, std::vector<double>> heads = headsByNode(run.out);
    const std::vector<double> &j1 = heads.at(QStringLiteral("J1"));
    const std::vector<double> &j2 = heads.at(QStringLiteral("J2"));
    int period = -1;
    for (int p = 0; p < int(j1.size()) && period < 0; ++p)
        if (j1[std::size_t(p)] > 11.5 && j2[std::size_t(p)] < 10.0)
            period = p;
    QVERIFY2(period >= 0, "no step surcharges J1 alone");

    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, run.inp, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    SWMMElementSymbol conduitSymbol = layer->conduitSymbol();
    conduitSymbol.showArrows = false;
    conduitSymbol.fillColor = QColor(128, 128, 128);
    layer->setConduitSymbol(conduitSymbol);
    auto results = std::make_unique<SWMMResultsLayer>(run.out, layer, m_ws);
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    results->setCurrentTimeStep(period);
    PipeFullnessStyle *style = results->pipeFullnessSublayer()->fullnessStyle();
    const QColor red(255, 0, 0);
    style->setHglColor(red);
    style->setFillColor(QColor(40, 90, 230));
    QCOMPARE(style->hglPenStyle(), Qt::DashLine);
    style->setHglWidth(4.0); // whole pixels for the runs below
    const GeoFrame frame(window->canvas()->canvasSRS());
    PlateauHeights plateau(0.0f);
    HeightField field;
    field.setProvider(&plateau);
    field.setRelief(1.0, 0.0);
    const auto network = buildNetworkSnapshot(*layer, frame, &field);
    QVERIFY(network->elevated);

    // Where C1's head crosses its crown.
    const NetworkConduit *c1 = nullptr;
    for (const NetworkConduit &c : network->conduits)
        if (featureName(*layer, network->features[c.feature]) == QLatin1String("C1"))
            c1 = &c;
    QVERIFY(c1);
    const double hgl0 = j1[std::size_t(period)];
    const double hgl1 = std::max(j2[std::size_t(period)], c1->floor[1]);
    const double crossing = (c1->crown[0] - hgl0) / ((hgl1 - hgl0) - (c1->crown[1] - c1->crown[0]));
    QVERIFY2(crossing > 0.1 && crossing < 1.0, qPrintable(QString::number(crossing)));

    // The view from above where the line crosses the crown, on the piece that holds it (C1 bends
    // halfway, its two pieces of equal length); the path is that piece's axis.
    const Place j1Place = {"J1", 1161000.0, 7430000.0};
    const Place bend = {"C1 bend", 1161150.0, 7429940.0};
    const Place j2Place = {"J2", 1161300.0, 7430000.0};
    const bool first = crossing <= 0.5;
    const Place from = first ? j1Place : bend;
    const Place to = first ? bend : j2Place;
    const double share = first ? crossing / 0.5 : (crossing - 0.5) / 0.5;
    const Place cross = {"C1 crossing", from.x + (to.x - from.x) * share,
                         from.y + (to.y - from.y) * share};
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldAt(frame, cross, 0.0), 80.0, 0.0, 0.0);
    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(network);
    GlobeRenderer::FrameInput input = inputFor(camera);
    input.exaggeration = 1.0;
    input.worldBasemap = false;
    input.surfaceColor = QColor(244, 244, 240);
    const auto draw = [&](const QString &name) {
        const auto fullness = buildPipeFullness(*results, *network, frame, &field);
        pass->setFullness(fullness);
        const QImage image = drawOffscreen(*device.rhi, renderer, input);
        image.save(outputDir() + QStringLiteral("/%1.png").arg(name));
        return image;
    };
    const auto isRed = [](const QColor &c) {
        return c.red() > c.green() + 80 && c.red() > c.blue() + 80;
    };
    const std::optional<QPointF> center = camera.pixelAt(worldAt(frame, cross, 10.0));
    const std::optional<QPointF> start = camera.pixelAt(worldAt(frame, from, 10.0));
    const std::optional<QPointF> end = camera.pixelAt(worldAt(frame, to, 10.0));
    QVERIFY(center && start && end);
    const QPointF direction =
        (*end - *start) / std::hypot(end->x() - start->x(), end->y() - start->y());
    const double pixelsPerMeter = camera.view().pixelsPerUnitAt(1.0);
    const double pieceMeters = (worldAt(frame, to, 10.0) - worldAt(frame, from, 10.0)).length();
    const double before = std::min(25.0, share * pieceMeters - 2.0);        // to the piece's start
    const double after = std::min(25.0, (1.0 - share) * pieceMeters - 2.0); // to its end
    QVERIFY2(before > 10.0, qPrintable(QString::number(before)));
    // The red runs along the axis from \p fromMeters to \p toMeters past the crossing, 1 px
    // steps: on runs positive, off runs negative.
    const auto runsAlong = [&](const QImage &image, double fromMeters, double toMeters) {
        std::vector<int> runs;
        for (double m = fromMeters; m <= toMeters; m += 1.0 / pixelsPerMeter) {
            const QPointF at = *center + direction * (m * pixelsPerMeter);
            const QPoint pixel(int(std::floor(at.x())), int(std::floor(at.y())));
            if (!QRect(QPoint(0, 0), image.size()).contains(pixel))
                break;
            const int sign = isRed(image.pixelColor(pixel)) ? 1 : -1;
            if (runs.empty() || (runs.back() > 0) != (sign > 0))
                runs.push_back(sign);
            else
                runs.back() += sign;
        }
        return runs;
    };

    // The interior runs (the first and last are partial) of \p name drawn before the crossing.
    const auto interior = [&](const QString &name) {
        const std::vector<int> runs = runsAlong(draw(name), -before, -1.0);
        return runs.size() > 2 ? std::vector<int>(runs.begin() + 1, runs.end() - 1)
                               : std::vector<int>();
    };
    // Every interior run is one of \p onLengths (dashes) or \p offLength (gaps), within 2 px.
    const auto expectRuns = [&](const QString &name, const std::vector<int> &onLengths,
                                int offLength) {
        const std::vector<int> runs = interior(name);
        QVERIFY2(runs.size() >= 3,
                 qPrintable(QStringLiteral("%1: %2 interior runs").arg(name).arg(runs.size())));
        std::vector<int> dashes;
        for (const int run : runs) {
            const int length = std::abs(run);
            if (run < 0) {
                QVERIFY2(std::abs(length - offLength) <= 2,
                         qPrintable(QStringLiteral("%1: a gap of %2 px").arg(name).arg(length)));
                continue;
            }
            bool known = false;
            for (const int on : onLengths)
                known = known || std::abs(length - on) <= 2;
            QVERIFY2(known,
                     qPrintable(QStringLiteral("%1: a dash of %2 px").arg(name).arg(length)));
            dashes.push_back(length);
        }
        QVERIFY2(!dashes.empty(), qPrintable(name + QStringLiteral(": no whole dash")));
        // Two dash lengths take turns.
        if (onLengths.size() == 2)
            for (std::size_t k = 1; k < dashes.size(); ++k)
                QVERIFY2(std::abs(dashes[k] - dashes[k - 1]) > 6,
                         qPrintable(name + QStringLiteral(": two like dashes in a row")));
    };

    const QImage dashed = draw(QStringLiteral("hgl_dash"));
    QVERIFY(!dashed.isNull());
    QVERIFY(pass->stats().hglSegments > 0);
    expectRuns(QStringLiteral("hgl_dash"), {16}, 8);
    if (after > 2.0) {
        // Past the crossing, none.
        const std::vector<int> past = runsAlong(dashed, 1.0, after);
        QVERIFY2(past.size() == 1 && past.front() < 0, "the line runs past the crossing");
    }
    style->setHglPenStyle(Qt::DotLine);
    expectRuns(QStringLiteral("hgl_dot"), {4}, 8);
    style->setHglPenStyle(Qt::DashDotLine);
    expectRuns(QStringLiteral("hgl_dashdot"), {16, 4}, 8);
    style->setHglPenStyle(Qt::DashLine);
    style->setHglDashScale(0.5);
    expectRuns(QStringLiteral("hgl_dash_half"), {8}, 4);
    style->setHglDashScale(1.0);
    style->setHglCapStyle(Qt::RoundCap);
    expectRuns(QStringLiteral("hgl_dash_round"), {20}, 4);
    style->setHglCapStyle(Qt::FlatCap);
    // PF9: a custom list "3 1 1 1": 12 and 4 px dashes in turn, 4 px gaps; at scale 2 twice as
    // long; with round caps each dash a width longer, each gap a width shorter.
    style->setHglPenStyle(Qt::CustomDashLine);
    style->setHglCustomDash({3.0, 1.0, 1.0, 1.0});
    expectRuns(QStringLiteral("hgl_custom"), {12, 4}, 4);
    style->setHglDashScale(2.0);
    expectRuns(QStringLiteral("hgl_custom_x2"), {24, 8}, 8);
    style->setHglCapStyle(Qt::RoundCap);
    expectRuns(QStringLiteral("hgl_custom_x2_round"), {28, 12}, 4);
    style->setHglCapStyle(Qt::FlatCap);
    style->setHglDashScale(1.0);
    style->setHglPenStyle(Qt::DashLine);

    // The caps' areas, 8 px wide: red pixels near the axis before the crossing.
    const auto redArea = [&](const QString &name) {
        const QImage image = draw(name);
        const QPointF across(-direction.y(), direction.x());
        QSet<quint64> red;
        for (double m = -before; m <= -1.0; m += 0.5 / pixelsPerMeter)
            for (double side = -8.0; side <= 8.0; side += 0.5) {
                const QPointF at = *center + direction * (m * pixelsPerMeter) + across * side;
                const QPoint pixel(int(std::floor(at.x())), int(std::floor(at.y())));
                if (QRect(QPoint(0, 0), image.size()).contains(pixel) &&
                    isRed(image.pixelColor(pixel)))
                    red.insert((quint64(quint32(pixel.x())) << 32) | quint32(pixel.y()));
            }
        return int(red.size());
    };
    style->setHglWidth(8.0);
    style->setHglCapStyle(Qt::FlatCap);
    const int flatArea = redArea(QStringLiteral("hgl_cap_flat"));
    style->setHglCapStyle(Qt::RoundCap);
    const int roundArea = redArea(QStringLiteral("hgl_cap_round"));
    style->setHglCapStyle(Qt::SquareCap);
    const int squareArea = redArea(QStringLiteral("hgl_cap_square"));
    QVERIFY2(flatArea + 20 < roundArea && roundArea + 8 < squareArea,
             qPrintable(QStringLiteral("flat %1, round %2, square %3 px")
                            .arg(flatArea)
                            .arg(roundArea)
                            .arg(squareArea)));
    style->setHglCapStyle(Qt::FlatCap);
    style->setHglWidth(4.0);

    style->setHglPenStyle(Qt::SolidLine);
    {
        const std::vector<int> runs = runsAlong(draw(QStringLiteral("hgl_solid")), -before, -1.0);
        QVERIFY2(runs.size() == 1 && runs.front() > 0,
                 qPrintable(QStringLiteral("%1 runs of a solid line").arg(runs.size())));
    }
    style->setHglPenStyle(Qt::NoPen);
    {
        const std::vector<int> runs = runsAlong(draw(QStringLiteral("hgl_nopen")), -before, -1.0);
        QVERIFY2(runs.size() == 1 && runs.front() < 0, "a line with no pen");
        QCOMPARE(pass->stats().hglSegments, 0);
    }
    style->setHglPenStyle(PipeFullnessStyle::kDefaultHglPenStyle);
    style->setShowHgl(false);
    {
        const std::vector<int> runs = runsAlong(draw(QStringLiteral("hgl_off")), -before, -1.0);
        QVERIFY2(runs.size() == 1 && runs.front() < 0, "a line without the line");
        QCOMPARE(pass->stats().hglSegments, 0);
    }
    results.reset();
}

void TestSceneFullness::theWaterTakesItsHatch()
{
    // PF9 (owner 2026-12-09: "hatched fill for the water", Qt's patterns over the water's color):
    // seen from straight above C2 at its fullest step, each pixel inside the water is the hatch's
    // (red) exactly where Qt paints the same brush over an image of the view's size from its
    // origin, and the water's (blue) elsewhere: backward and forward diagonals (which a flipped row
    // order swaps), cross, dense 1 and 4. A solid fill has no hatch. Images go to
    // SCENE_TEST_OUTPUT/fullness.
    using OpenSWMM::Render::PipeFullnessStyle;
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    SurchargeRun run;
    QVERIFY(run.run());
    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, run.inp, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    SWMMElementSymbol conduitSymbol = layer->conduitSymbol();
    conduitSymbol.showArrows = false;
    conduitSymbol.fillColor = QColor(128, 128, 128);
    layer->setConduitSymbol(conduitSymbol);
    auto results = std::make_unique<SWMMResultsLayer>(run.out, layer, m_ws);
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    PipeFullnessStyle *style = results->pipeFullnessSublayer()->fullnessStyle();
    style->setFillColor(QColor(40, 90, 230));
    style->setHatchColor(QColor(255, 0, 0));
    style->setWallOpacity(PipeFullnessStyle::kMinWallOpacity);
    style->setShowHgl(false);
    const GeoFrame frame(window->canvas()->canvasSRS());
    PlateauHeights plateau(0.0f);
    HeightField field;
    field.setProvider(&plateau);
    field.setRelief(1.0, 0.0);
    const auto network = buildNetworkSnapshot(*layer, frame, &field);
    QVERIFY(network->elevated);
    const NetworkConduit *c2 = nullptr;
    for (const NetworkConduit &c : network->conduits)
        if (featureName(*layer, network->features[c.feature]) == QLatin1String("C2"))
            c2 = &c;
    QVERIFY(c2 && c2->pieces.size() == 1);

    // The step whose water stands highest over C2's axis.
    int fullest = -1;
    double fullestLevel = -1e9;
    for (int p = 0; p < results->totalTimeSteps(); ++p) {
        results->setCurrentTimeStep(p);
        const auto fullness = buildPipeFullness(*results, *network, frame, &field);
        QVERIFY(fullness);
        for (const PipeFullnessChunk &chunk : fullness->chunks)
            for (const PipeFillPiece &fill : chunk.fills)
                if (std::equal(fill.a, fill.a + 3, c2->pieces.front().a) &&
                    0.5 * (fill.levelA + fill.levelB) > fullestLevel) {
                    fullest = p;
                    fullestLevel = 0.5 * (fill.levelA + fill.levelB);
                }
    }
    QVERIFY2(fullest >= 0 && fullestLevel > 0.0,
             qPrintable(QStringLiteral("C2's highest water %1 m over its axis").arg(fullestLevel)));
    results->setCurrentTimeStep(fullest);

    const Place middle = {"C2", 0.5 * (1161300.0 + 1161500.0), 7430000.0};
    SceneCameraModel camera;
    camera.setFrame(&frame);
    camera.setViewportSize({400, 300});
    camera.setMode(Mode::Plan);
    camera.lookAt(worldAt(frame, middle, 0.0), 20.0, 0.0, 0.0);
    const double pixelsPerMeter = camera.view().pixelsPerUnitAt(1.0);
    const std::optional<QPointF> axisAt = camera.pixelAt(worldAt(frame, middle, 9.0));
    QVERIFY(axisAt);
    // Inside the water: 30 px along C2 each way, and across it to 3 px inside the fill's edges.
    const int half = int(std::floor(0.97 * 0.5 * c2->tube * pixelsPerMeter)) - 3;
    QVERIFY2(half >= 6, qPrintable(QString::number(half)));
    const QRect inside(int(std::floor(axisAt->x())) - 30, int(std::floor(axisAt->y())) - half, 61,
                       2 * half + 1);
    QVERIFY(QRect(0, 0, 400, 300).contains(inside));

    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(network);
    GlobeRenderer::FrameInput input = inputFor(camera);
    input.exaggeration = 1.0;
    input.worldBasemap = false;
    input.surfaceColor = QColor(244, 244, 240);
    // The pixels inside the water that are the hatch's (red over blue), the others the water's.
    const auto hatchOf = [&](Qt::BrushStyle fillStyle, const char *name, QString *why) {
        style->setFillBrushStyle(fillStyle);
        pass->setFullness(buildPipeFullness(*results, *network, frame, &field));
        const QImage image = drawOffscreen(*device.rhi, renderer, input);
        image.save(outputDir() + QStringLiteral("/hatch_%1.png").arg(QLatin1String(name)));
        QImage hatched(image.size(), QImage::Format_ARGB32);
        hatched.fill(Qt::transparent);
        int water = 0;
        for (int y = inside.top(); y <= inside.bottom(); ++y)
            for (int x = inside.left(); x <= inside.right(); ++x) {
                const QColor c = image.pixelColor(x, y);
                if (c.red() > c.blue() + 60)
                    hatched.setPixelColor(x, y, Qt::black);
                else if (c.blue() > c.red() + 60)
                    ++water;
                else if (why->isEmpty())
                    *why = QStringLiteral("%1 at %2,%3 is neither").arg(c.name()).arg(x).arg(y);
            }
        if (water == 0 && why->isEmpty())
            *why = QStringLiteral("no water");
        return hatched;
    };
    for (const auto &[fillStyle, name] :
         {std::pair{Qt::BDiagPattern, "bdiag"}, std::pair{Qt::FDiagPattern, "fdiag"},
          std::pair{Qt::CrossPattern, "cross"}, std::pair{Qt::Dense1Pattern, "dense1"},
          std::pair{Qt::Dense4Pattern, "dense4"}}) {
        QString why;
        const QImage hatched = hatchOf(fillStyle, name, &why);
        QVERIFY2(why.isEmpty(), qPrintable(QLatin1String(name) + QStringLiteral(": ") + why));
        const QImage qt = qtBrushImage(fillStyle, hatched.size());
        int wrong = 0;
        QString first;
        for (int y = inside.top(); y <= inside.bottom(); ++y)
            for (int x = inside.left(); x <= inside.right(); ++x)
                if ((qAlpha(hatched.pixel(x, y)) > 0) != (qAlpha(qt.pixel(x, y)) > 0) &&
                    wrong++ == 0)
                    first = QStringLiteral("%1,%2").arg(x).arg(y);
        QVERIFY2(wrong == 0,
                 qPrintable(QStringLiteral("%1: %2 pixels differ from Qt's, first at %3")
                                .arg(QLatin1String(name))
                                .arg(wrong)
                                .arg(first)));
    }
    QString why;
    const QImage solid = hatchOf(Qt::SolidPattern, "solid", &why);
    QVERIFY2(why.isEmpty(), qPrintable(why));
    int red = 0;
    for (int y = inside.top(); y <= inside.bottom(); ++y)
        for (int x = inside.left(); x <= inside.right(); ++x)
            red += qAlpha(solid.pixel(x, y)) > 0 ? 1 : 0;
    QCOMPARE(red, 0);
    results.reset();
}

void TestSceneFullness::waterFillsBoxesAndTroughs()
{
    // N1: the water takes its link's section. scene_network_sections.inp fed 0.5 m3/s at A and at
    // D for its ten minutes (BOX and TRAP run to C, a dead end, and stand wet at the end; ELL runs
    // to the outfall): BOX's, TRAP's and ELL's fill pieces carry their sections 3 % inside the
    // link's (the fill's share, as its radius), and seen from straight above at the last step the
    // water across BOX's middle is the box's inner width, 0.97 x 2 m, whatever its level, across
    // TRAP's the trapezoid's width at the water's level (0.97 x 3 m once over its top), and across
    // ELL's the ellipse's chord at it (its whole 0.97 x 1.5 m once over its axis, the wet wall
    // beside). A round fill would be at most 0.97 x 1 m.
    using OpenSWMM::Render::PipeFullnessStyle;
    Device device = openDevice();
    if (!device.rhi)
        QSKIP("No QRhi device with texture arrays");
    const QString folder = outputDir() + QStringLiteral("/sections");
    QVERIFY(QDir().mkpath(folder));
    QFile source(fixture(QStringLiteral("scene_network_sections.inp")));
    QVERIFY(source.open(QIODevice::ReadOnly | QIODevice::Text));
    QByteArray text = source.readAll();
    text += "\n[INFLOWS]\n;;Node Constituent TimeSeries Type Mfactor Sfactor Baseline\n"
            "A FLOW \"\" FLOW 1.0 1.0 0.5\n"
            "D FLOW \"\" FLOW 1.0 1.0 0.5\n";
    const QString inp = folder + QStringLiteral("/scene_network_sections_wet.inp");
    const QString out = folder + QStringLiteral("/scene_network_sections_wet.out");
    {
        QFile copy(inp);
        QVERIFY(copy.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
        QVERIFY(copy.write(text) == text.size());
    }
    QFile::remove(out);
    QCOMPARE(swmm_engine_run(
                 inp.toUtf8().constData(),
                 (folder + QStringLiteral("/scene_network_sections_wet.rpt")).toUtf8().constData(),
                 out.toUtf8().constData(), nullptr),
             0);
    auto window = std::make_unique<SWMMVisProjectWindow>(m_ws, inp, nullptr);
    QList<QString> warnings, errors;
    QVERIFY2(window->loadModel(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    SWMMModelLayer *layer = window->modelLayer();
    QVERIFY(layer);
    SWMMElementSymbol conduitSymbol = layer->conduitSymbol();
    conduitSymbol.showArrows = false;
    conduitSymbol.fillColor = QColor(128, 128, 128);
    layer->setConduitSymbol(conduitSymbol);
    auto results = std::make_unique<SWMMResultsLayer>(out, layer, m_ws);
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join(QLatin1Char('\n'))));
    PipeFullnessStyle *style = results->pipeFullnessSublayer()->fullnessStyle();
    style->setFillColor(QColor(255, 0, 255));
    style->setWallOpacity(0.05);
    style->setShowHgl(false);
    const GeoFrame frame(window->canvas()->canvasSRS());
    QVERIFY(frame.isGlobe());
    PlateauHeights plateau(0.0f);
    HeightField field;
    field.setProvider(&plateau);
    field.setRelief(1.0, 0.0);
    const auto network = buildNetworkSnapshot(*layer, frame, &field);
    QVERIFY(network->elevated);
    results->setCurrentTimeStep(results->totalTimeSteps() - 1);
    const auto fullness = buildPipeFullness(*results, *network, frame, &field);
    QVERIFY(fullness);

    GlobeRenderer renderer;
    renderer.setHeightProvider(&plateau);
    auto ownedPass = std::make_unique<NetworkPass>();
    NetworkPass *pass = ownedPass.get();
    renderer.addPass(std::move(ownedPass));
    pass->setNetwork(network);
    pass->setFullness(fullness);

    struct Case {
        const char *link;
        Place middle;
        float section[3]; // kind, width, floor (m), 0.97 of the link's
    };
    const Case cases[] = {{"BOX", {"BOX", 1161100.0, 7430000.0}, {1.0f, 1.94f, 1.94f}},
                          {"TRAP", {"TRAP", 1161300.0, 7430000.0}, {2.0f, 2.91f, 0.97f}},
                          {"ELL", {"ELL", 1161250.0, 7430286.6}, {3.0f, 1.455f, 0.0f}}};
    for (const Case &c : cases) {
        const NetworkConduit *conduit = nullptr;
        for (const NetworkConduit &candidate : network->conduits)
            if (featureName(*layer, network->features[candidate.feature]) == QLatin1String(c.link))
                conduit = &candidate;
        QVERIFY2(conduit && conduit->pieces.size() == 1, c.link);
        const NetworkConduitPiece &piece = conduit->pieces.front();
        const PipeFillPiece *fill = nullptr;
        for (const PipeFullnessChunk &chunk : fullness->chunks)
            if (chunk.networkChunk == piece.chunk)
                for (const PipeFillPiece &candidate : chunk.fills)
                    if (std::equal(candidate.a, candidate.a + 3, piece.a) &&
                        std::equal(candidate.b, candidate.b + 3, piece.b))
                        fill = &candidate;
        QVERIFY2(fill, qPrintable(QStringLiteral("%1 holds no water").arg(QLatin1String(c.link))));
        for (int k = 0; k < 3; ++k)
            QVERIFY2(std::abs(fill->section[k] - c.section[k]) < 1e-5,
                     qPrintable(QStringLiteral("%1: section %2 %3 %4")
                                    .arg(QLatin1String(c.link))
                                    .arg(fill->section[0])
                                    .arg(fill->section[1])
                                    .arg(fill->section[2])));

        SceneCameraModel camera;
        camera.setFrame(&frame);
        camera.setViewportSize({400, 300});
        camera.setMode(Mode::Plan);
        camera.lookAt(worldAt(frame, c.middle, 0.0), 20.0, 0.0, 0.0);
        const double ppu = camera.view().pixelsPerUnitAt(1.0);
        GlobeRenderer::FrameInput input = inputFor(camera);
        input.exaggeration = 1.0;
        input.worldBasemap = false;
        input.surfaceColor = QColor(244, 244, 240);
        const QImage image = drawOffscreen(*device.rhi, renderer, input);
        QVERIFY(!image.isNull());
        image.save(folder + QStringLiteral("/%1_water.png").arg(QLatin1String(c.link)).toLower());
        const std::optional<QPointF> axisAt = camera.pixelAt(worldAt(frame, c.middle, 9.0));
        QVERIFY(axisAt);
        int water = 0;
        for (int y = 0; y < image.height(); ++y) {
            const QColor p = image.pixelColor(int(std::floor(axisAt->x())), y);
            if (p.red() > p.green() + 60 && p.blue() > p.green() + 60)
                ++water;
        }
        // The water's surface across the section at its level over the axis, or the section's
        // top once over it (the wet wall beside a lower surface is no wider in a box or a trough);
        // in the ellipse its chord, or its width over the axis.
        const double level = 0.5 * (fill->levelA + fill->levelB);
        const double hh = fill->radius;
        const double hw = 0.5 * fill->section[1];
        const double hf = 0.5 * fill->section[2];
        double half = hf + (hw - hf) * std::clamp((level + hh) / (2.0 * hh), 0.0, 1.0);
        if (fill->section[0] == 3.0f)
            half = level >= 0.0
                       ? hw
                       : (level > -hh ? hw * std::sqrt(1.0 - (level / hh) * (level / hh)) : 0.0);
        const double expected = 2.0 * half * ppu;
        qInfo("N1 water %s: level %.3f m over the axis, %d px across, %.1f expected", c.link, level,
              water, expected);
        QVERIFY2(std::abs(water - expected) <= 3.0,
                 qPrintable(QStringLiteral("%1: %2 px of water across, %3 expected (level %4 m)")
                                .arg(QLatin1String(c.link))
                                .arg(water)
                                .arg(expected)
                                .arg(level)));
    }
}

QTEST_MAIN(TestSceneFullness)
#include "test_scene_fullness.moc"
