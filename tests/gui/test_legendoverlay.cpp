/**
 * @file test_legendoverlay.cpp
 * @brief The map legend box: its size, where each row is drawn, and its placement on the map.
 *
 * The geometry checks recompute the single-column legend from font metrics, the same way the
 * legend measured itself before the multi-column layout existed, so a change in the default
 * look shows up here. Images for review go to LEGEND_STYLING_OUTPUT
 * (tests/output/legend_styling_2026-11-15); they are written once, at the end.
 */

#include <QtTest/QtTest>

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFontMetrics>
#include <QImage>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QMetaProperty>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QTimer>
#include <QTabWidget>
#include <QToolButton>
#include <QTreeView>
#include <QMouseEvent>
#include <QUndoStack>

#include "layers/gisvectorlayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "map/legendcontent.h"
#include "map/legendstyleundorecorder.h"
#include "map/mapundostack.h"
#include "render/legendlayout.h"
#include "map/mapcanvas.h"
#include "map/mapextent.h"
#include "render/legendoverlaystyle.h"
#include "render/legendsymbolitem.h"
#include "render/classificationscheme.h"
#include "render/featureref.h"
#include "render/ifeaturerenderer.h"
#include "render/renderers/categorizedrenderer.h"
#include "render/renderers/graduatedrasterrenderer.h"
#include "render/renderers/singlebandpseudocolorrenderer.h"
#include "mesh/meshresult.h"
#include "render/sublayers/meshfillsublayer.h"
#include "render/sublayers/scalarfillsublayer.h"
#include "render/renderers/graduatedrenderer.h"
#include "render/renderers/singlesymbolrenderer.h"
#include "render/symbollayer.h"
#include "render/symbolstyle.h"
#include "render/renderers/unclassedcolorsrenderer.h"
#include "ui/dialogs/editors/classificationbindings.h"
#include "ui/dialogs/legendpropertiesdialog.h"
#include "ui/models/legenditemtreemodel.h"
#include "ui/models/legendlayertreemodel.h"
#include "ui/panels/propertiespanel.h"
#include "ui/widgets/colorbutton.h"
#include "ui/widgets/legendoverlay.h"

#include <memory>

using OpenSWMM::Render::CategorizedRenderer;
using OpenSWMM::Render::GraduatedRenderer;
using OpenSWMM::Render::LegendOverlayStyle;
using OpenSWMM::Render::LegendEntry;
using OpenSWMM::Render::LegendItemTree;
using OpenSWMM::Render::LegendNode;
using OpenSWMM::Render::LegendSymbolItem;
using OpenSWMM::Render::SingleSymbolRenderer;
using OpenSWMM::Render::SymbolLayer;
using OpenSWMM::Render::SymbolLayerKind;
using OpenSWMM::Render::SymbolStyle;
using openswmmvis::ui::LegendOverlay;

namespace
{

QString dataFile(const QString &name)
{
    return QStringLiteral(LEGEND_STYLING_DATA) + QLatin1Char('/') + name;
}

QString outDir()
{
    const QString dir = QStringLiteral(LEGEND_STYLING_OUTPUT);
    QDir().mkpath(dir);
    return dir;
}

SymbolStyle fill(const QColor &c)
{
    SymbolLayer layer;
    layer.kind = SymbolLayerKind::SimpleFill;
    OpenSWMM::Render::SymbolProps::writeColor(layer.props, QStringLiteral("fillColor"), c);
    return SymbolStyle{{layer}};
}

SymbolStyle marker(const QColor &c, double size)
{
    SymbolLayer layer;
    layer.kind = SymbolLayerKind::SimpleMarker;
    layer.props.insert(QStringLiteral("size"), size);
    OpenSWMM::Render::SymbolProps::writeColor(layer.props, QStringLiteral("fillColor"), c);
    return SymbolStyle{{layer}};
}

SymbolStyle line(const QColor &c, double width)
{
    SymbolLayer layer;
    layer.kind = SymbolLayerKind::SimpleLine;
    layer.props.insert(QStringLiteral("width"), width);
    OpenSWMM::Render::SymbolProps::writeColor(layer.props, QStringLiteral("color"), c);
    return SymbolStyle{{layer}};
}

/** Four layers on one map: a single symbol, three categories (fill, large marker, wide line),
 *  five graduated bins, and categories under a text-only sub-heading. */
struct LegendScene {
    std::unique_ptr<GISVectorLayer> single;
    std::unique_ptr<GISVectorLayer> kinds;
    std::unique_ptr<GISVectorLayer> values;
    std::unique_ptr<GISVectorLayer> sections;
    std::unique_ptr<MapCanvas> canvas;

    explicit LegendScene(QSize canvasSize)
    {
        const QString path = dataFile(QStringLiteral("legend_points.geojson"));
        single = std::make_unique<GISVectorLayer>(path);
        single->setName(QStringLiteral("Single layer"));
        single->setObjectName(QStringLiteral("single"));
        single->setRenderer(std::make_unique<SingleSymbolRenderer>(fill(QColor(220, 30, 30)),
                                                                   QStringLiteral("All points")));

        kinds = std::make_unique<GISVectorLayer>(path);
        kinds->setName(QStringLiteral("Point kinds"));
        kinds->setObjectName(QStringLiteral("kinds"));
        auto categorized = std::make_unique<CategorizedRenderer>();
        categorized->setClassifyAttribute(QStringLiteral("kind"));
        categorized->setCategories({{QStringLiteral("A"), QStringLiteral("Kind A (fill)"),
                                     fill(QColor(20, 160, 40))},
                                    {QStringLiteral("B"), QStringLiteral("Kind B (large marker)"),
                                     marker(QColor(30, 60, 220), 22)},
                                    {QStringLiteral("C"), QStringLiteral("Kind C (wide line)"),
                                     line(QColor(200, 0, 200), 4)}});
        kinds->setRenderer(std::move(categorized));

        values = std::make_unique<GISVectorLayer>(path);
        values->setName(QStringLiteral("Graduated values"));
        values->setObjectName(QStringLiteral("values"));
        auto graduated = std::make_unique<GraduatedRenderer>();
        graduated->setClassifyAttribute(QStringLiteral("value"));
        graduated->setBaseSymbol(fill(Qt::gray));
        values->setRenderer(std::move(graduated));

        sections = std::make_unique<GISVectorLayer>(path);
        sections->setName(QStringLiteral("Sectioned"));
        sections->setObjectName(QStringLiteral("sections"));
        auto sectioned = std::make_unique<CategorizedRenderer>();
        sectioned->setClassifyAttribute(QStringLiteral("kind"));
        sectioned->setCategories(
            {{QStringLiteral("header"), QStringLiteral("A section heading with a long name"),
              SymbolStyle{}},
             {QStringLiteral("A"), QStringLiteral("First"), fill(QColor(250, 160, 0))},
             {QStringLiteral("B"), QStringLiteral("Second"), fill(QColor(0, 170, 170))}});
        sections->setRenderer(std::move(sectioned));

        canvas = std::make_unique<MapCanvas>();
        canvas->resize(canvasSize);
        // Bottom of the stack first: the legend lists the top layer first.
        canvas->addLayer(sections.get(), false);
        canvas->addLayer(values.get(), false);
        canvas->addLayer(kinds.get(), false);
        canvas->addLayer(single.get(), false);
    }
    ~LegendScene()
    {
        // The canvas lets go of its layers before they are destroyed.
        while (!canvas->layers().isEmpty())
            canvas->takeLayer(0, false);
        canvas.reset();
    }
};

/** Two cells by two, tagged LAWN and PAD: enough for a categorical mesh row. */
mesh::MeshResult stripMesh()
{
    mesh::MeshResult result;
    for (const QPointF &p : {QPointF(0, 0), QPointF(1, 0), QPointF(2, 0), QPointF(0, 1),
                             QPointF(1, 1), QPointF(2, 1)}) {
        mesh::MeshVertex v;
        v.xy = p;
        v.z = 5.0 + p.x();
        result.vertices.append(v);
    }
    const int tris[4][3] = {{0, 1, 4}, {0, 4, 3}, {1, 2, 5}, {1, 5, 4}};
    for (int i = 0; i < 4; ++i) {
        mesh::MeshTriangle t;
        t.v0 = tris[i][0];
        t.v1 = tris[i][1];
        t.v2 = tris[i][2];
        t.mannings = 0.01 * (i + 1);
        t.tag = i < 2 ? QStringLiteral("LAWN") : QStringLiteral("PAD");
        result.triangles.append(t);
    }
    result.ok = true;
    return result;
}

/** Symbol slot size the single-column legend reserves for @p symbol. */
QSize legacySymbolExtent(const SymbolStyle &symbol, int fallback)
{
    QSize extent(fallback, fallback);
    for (const auto &pass : symbol.layers) {
        if (pass.kind == SymbolLayerKind::SimpleLine) {
            const int width = qCeil(std::max(0., pass.props.value("width", 1.).toDouble()));
            extent = extent.expandedTo(QSize(std::max(2 * fallback, 2 * width), width));
        } else if (pass.kind == SymbolLayerKind::SimpleMarker) {
            const int diameter = qCeil(std::max(0., pass.props.value("size", fallback).toDouble()));
            extent = extent.expandedTo(QSize(diameter, diameter));
        }
    }
    return extent;
}

struct Spot {
    QRect slot;
    QColor color;
    QString label;
};

struct Legacy {
    QSize box;
    QList<Spot> spots; ///< rows drawn with a one-pass symbol, in drawing order
    int contentHeight = 0;
};

/** The single-column legend's size and symbol slots, measured from font metrics. */
Legacy legacyLayout(const MapCanvas &canvas, const LegendOverlayStyle &style)
{
    const int padding = style.padding();
    const int rowSpacing = style.rowSpacing();
    const int swatch = style.swatchSize();
    const int maxLabel = style.maxLabelWidth();
    const QFontMetrics fm(style.itemFont());
    const QFontMetrics hfm(style.layerHeaderFont());
    const QFontMetrics tfm(style.titleFont());

    Legacy out;
    int contentW = 0;
    int y = padding;
    if (style.showTitle() && !style.title().isEmpty()) {
        contentW = std::min(tfm.horizontalAdvance(style.title()), maxLabel);
        y += tfm.height() + rowSpacing;
    }
    bool first = true;
    for (int i = canvas.layers().size() - 1; i >= 0; --i) {
        OpenSWMMVisLayer *layer = canvas.layers().at(i);
        if (!layer->isVisible())
            continue;
        const auto rows = openswmmvis::map::LegendContent::legendItemsFor(layer);
        int symbolW = swatch;
        for (const auto &row : rows)
            if (row.visible)
                symbolW = std::max(symbolW, legacySymbolExtent(row.symbol, swatch).width());
        if (!first)
            y += 6;
        first = false;
        contentW = std::max(contentW, std::min(hfm.horizontalAdvance(layer->name()), maxLabel));
        y += hfm.height();
        for (const auto &row : rows) {
            if (!row.visible)
                continue;
            const bool hasSwatch = !row.symbol.layers.isEmpty();
            const int labelW = std::min(fm.horizontalAdvance(row.effectiveLabel()), maxLabel);
            contentW = std::max(contentW, hasSwatch ? symbolW + 6 + labelW : labelW);
            const int rowH =
                std::max(fm.height(), legacySymbolExtent(row.symbol, swatch).height());
            if (row.symbol.layers.size() == 1)
                out.spots.append({QRect(padding, y, symbolW, rowH),
                                  OpenSWMM::Render::SymbolProps::firstColor(row.symbol),
                                  row.effectiveLabel()});
            y += rowH + rowSpacing;
        }
    }
    out.contentHeight = y + padding;
    int w = contentW + 2 * padding;
    int h = out.contentHeight;
    if (style.explicitWidth() > 0)
        w = style.explicitWidth();
    if (style.explicitHeight() > 0)
        h = style.explicitHeight();
    h = std::min(h, std::max(48, canvas.height() - 24));
    out.box = QSize(w, h);
    return out;
}

QImage drawn(QWidget *widget)
{
    QImage image(widget->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    widget->render(&image, QPoint(), QRegion(), QWidget::RenderFlags(QWidget::DrawChildren));
    return image.convertToFormat(QImage::Format_ARGB32);
}

bool near(const QColor &a, const QColor &b, int tol = 6)
{
    return std::abs(a.red() - b.red()) <= tol && std::abs(a.green() - b.green()) <= tol &&
           std::abs(a.blue() - b.blue()) <= tol;
}

QString describe(const QColor &c)
{
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(c.red())
        .arg(c.green())
        .arg(c.blue())
        .arg(c.alpha());
}

/** A renderer whose legend is a continuous blue-to-yellow ramp over 0..2 m: "< 0" and "> 2"
 *  rows around six samples, tagged as one ramp. */
class RampRenderer : public OpenSWMM::Render::IFeatureRenderer
{
public:
    static QColor at(double f) // the ramp, exactly
    {
        return QColor(int(std::lround(20 + f * (240 - 20))), int(std::lround(40 + f * (220 - 40))),
                      int(std::lround(200 + f * (30 - 200))));
    }
    QString rendererId() const override { return QStringLiteral("testRamp"); }
    SymbolStyle symbolFor(const OpenSWMM::Render::FeatureRef &, const QVariantMap &) const override
    {
        return fill(Qt::gray);
    }
    QList<LegendSymbolItem> legendSymbolItems() const override
    {
        QList<LegendSymbolItem> rows;
        LegendSymbolItem below;
        below.label = QStringLiteral("< 0 m");
        below.symbol = fill(QColor(0, 0, 0));
        rows.append(below);
        for (int i = 0; i < 6; ++i) {
            LegendSymbolItem row;
            row.label = QStringLiteral("%1 m").arg(i * 0.4);
            row.symbol = fill(at(i / 5.0));
            row.classKey = QString::number(i);
            rows.append(row);
        }
        LegendSymbolItem above;
        above.label = QStringLiteral("> 2 m");
        above.symbol = fill(QColor(255, 0, 0));
        rows.append(above);
        OpenSWMM::Render::LegendRampSpec spec;
        spec.lo = 0;
        spec.hi = 2;
        spec.unitsSuffix = QStringLiteral(" m");
        spec.title = QStringLiteral("Water depth");
        for (int k = 0; k <= 10; ++k)
            spec.stops.append({k / 10.0, at(k / 10.0)});
        spec.belowColor = QColor(0, 0, 0);
        spec.aboveColor = QColor(255, 0, 0);
        OpenSWMM::Render::tagLegendRamp(rows, 0, int(rows.size()), spec);
        return rows;
    }
    QJsonObject toJson() const override { return {}; }
    void fromJson(const QJsonObject &) override {}
    std::unique_ptr<IFeatureRenderer> clone() const override
    {
        return std::make_unique<RampRenderer>();
    }
};

/** A renderer whose legend is a pollutant's continuous ramp, as the 2D results layer describes
 *  one whose range was set by hand. */
class TracerRenderer : public RampRenderer
{
public:
    QList<LegendSymbolItem> legendSymbolItems() const override
    {
        QList<LegendSymbolItem> rows;
        for (int i = 0; i < 6; ++i) {
            LegendSymbolItem row;
            row.label = QStringLiteral("%1 [MG/L]").arg(0.5 + i * 4.9);
            row.symbol = fill(QColor("#e8893a"));
            row.classKey = QString::number(i);
            rows.append(row);
        }
        OpenSWMM::Render::LegendRampSpec spec;
        spec.lo = 0.5;
        spec.hi = 25;
        spec.title = QStringLiteral("Tracer");
        spec.units = QStringLiteral("MG/L");
        spec.unitsSuffix = QStringLiteral(" [MG/L]");
        spec.openTop = true;
        spec.stops = {{0.0, QColor("#ffd24a")}, {0.45, QColor("#e8893a")}, {1.0, QColor("#b00032")}};
        OpenSWMM::Render::tagLegendRamp(rows, 0, int(rows.size()), spec);
        return rows;
    }
    std::unique_ptr<IFeatureRenderer> clone() const override
    {
        return std::make_unique<TracerRenderer>();
    }
};

/** A renderer whose rows come from two sublayers (no heading rows) and one SWMM element type,
 *  with a plain row last: "a1", "a2" (sublayer "fill"), "lone" (sublayer "lines"), two
 *  Conduits classes, "plain". */
class SublayerRenderer : public OpenSWMM::Render::IFeatureRenderer
{
public:
    QString rendererId() const override { return QStringLiteral("testSublayers"); }
    SymbolStyle symbolFor(const OpenSWMM::Render::FeatureRef &, const QVariantMap &) const override
    {
        return fill(Qt::gray);
    }
    QList<LegendSymbolItem> legendSymbolItems() const override
    {
        const auto row = [](const QString &label, const QString &classKey,
                            const QString &sublayer) {
            LegendSymbolItem r;
            r.label = label;
            r.classKey = classKey;
            r.sublayerId = sublayer;
            r.symbol = fill(QColor(90, 120, 200));
            return r;
        };
        const QChar sep(0x1F);
        return {row(QStringLiteral("a1"), QStringLiteral("a1"), QStringLiteral("fill")),
                row(QStringLiteral("a2"), QStringLiteral("a2"), QStringLiteral("fill")),
                row(QStringLiteral("lone"), QStringLiteral("lone"), QStringLiteral("lines")),
                row(QStringLiteral("Conduits / 0 – 5"), QStringLiteral("Conduits") + sep + '0', {}),
                row(QStringLiteral("Conduits / 5 – 10"), QStringLiteral("Conduits") + sep + '1',
                    {}),
                row(QStringLiteral("plain"), QStringLiteral("plain"), {})};
    }
    QJsonObject toJson() const override { return {}; }
    void fromJson(const QJsonObject &) override {}
    std::unique_ptr<IFeatureRenderer> clone() const override
    {
        return std::make_unique<SublayerRenderer>();
    }
};

/** Labels of the legend's lines in drawing order, headings marked "#". */
QStringList lineLabels(const QList<LegendEntry> &entries)
{
    QStringList out;
    for (const auto &e : entries)
        out.append(e.kind == LegendEntry::Kind::GroupHeading ? QStringLiteral("#") + e.label
                                                             : e.label);
    return out;
}

QStringList headingLabels(const QList<LegendEntry> &entries)
{
    QStringList out;
    for (const auto &e : entries)
        if (e.kind == LegendEntry::Kind::GroupHeading)
            out.append(e.label);
    return out;
}

} // namespace

class TestLegendOverlay : public QObject
{
    Q_OBJECT

    QList<QPair<QString, QImage>> m_images; ///< written once, in cleanupTestCase()

    /** @brief Save a picture of one of the built-in looks, on a map-like background. */
    static void saveLook(const QString &name, const QImage &legend)
    {
        const QString dir = QStringLiteral(LEGEND_CARD_OUTPUT);
        QDir().mkpath(dir);
        QImage map(legend.size() + QSize(24, 24), QImage::Format_ARGB32);
        map.fill(QColor("#aebf93"));
        QPainter p(&map);
        p.drawImage(12, 12, legend);
        p.end();
        map.save(dir + QLatin1Char('/') + name + QStringLiteral(".png"));
    }

    /** @brief The legend is the measured size, anchored bottom-right 12 px in, with each
     *  row's symbol drawn in its slot. */
    void checkLegacyGeometry(const QString &name, LegendScene &scene, LegendOverlay &legend)
    {
        const Legacy expected = legacyLayout(*scene.canvas, *legend.style());
        QCOMPARE(legend.size(), expected.box);
        const QSize canvas = scene.canvas->size();
        QCOMPARE(legend.pos(), QPoint(canvas.width() - expected.box.width() - 12,
                                      canvas.height() - expected.box.height() - 12));
        const QImage image = drawn(&legend);
        m_images.append({name, image});
        int probed = 0;
        for (const Spot &spot : expected.spots) {
            if (spot.slot.bottom() >= image.height())
                continue; // scrolled out of the box
            const QColor got = image.pixelColor(spot.slot.center());
            QVERIFY2(near(got, spot.color),
                     qPrintable(QStringLiteral("%1: %2 at %3,%4 is %5, expected %6")
                                    .arg(name, spot.label)
                                    .arg(spot.slot.center().x())
                                    .arg(spot.slot.center().y())
                                    .arg(describe(got), describe(spot.color))));
            ++probed;
        }
        QVERIFY2(probed >= 3, qPrintable(name));
    }

private slots:
    void initTestCase()
    {
        // Own settings, so a default legend style saved by a developer cannot change results.
        QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMM-test"));
        QCoreApplication::setApplicationName(QStringLiteral("test_legendoverlay"));
    }

    void init()
    {
        // New legends start with the Classic look: the sizes expected here were measured on it.
        LegendOverlayStyle::setDefaultPreset(
            LegendOverlayStyle::builtinPreset(LegendOverlayStyle::BuiltinLook::Classic));
    }

    void cleanupTestCase()
    {
        LegendOverlayStyle::setDefaultPreset({});
        for (const auto &[name, image] : std::as_const(m_images))
            image.save(outDir() + QLatin1Char('/') + name + QStringLiteral(".png"));
    }

    /** @brief Default style: every layer, top first; symbol column per layer; sub-headings
     *  are text only. */
    void defaultLegendMatchesTheSingleColumnGeometry()
    {
        LegendScene scene(QSize(800, 700));
        LegendOverlay legend(scene.canvas.get());
        QCOMPARE(openswmmvis::map::LegendContent::legendItemsFor(scene.values.get()).size(), 5);
        checkLegacyGeometry(QStringLiteral("legacy_default"), scene, legend);
    }

    /** @brief A legend saved before the new settings (title, larger fonts, more padding and
     *  spacing, a larger swatch, a fixed width) keeps its single-column geometry: its
     *  sub-headings keep the item font and its title keeps the row spacing below it. */
    void styledLegendMatchesTheSingleColumnGeometry()
    {
        LegendScene scene(QSize(800, 900));
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        QFont title;
        title.setPointSize(18);
        title.setBold(true);
        QFont header;
        header.setPointSize(16);
        header.setItalic(true);
        QFont item;
        item.setPointSize(15);
        QJsonObject saved;
        saved[QStringLiteral("showTitle")] = true;
        saved[QStringLiteral("title")] = QStringLiteral("Legend title");
        saved[QStringLiteral("titleFont")] = OpenSWMM::Render::overlayFontToJson(title);
        saved[QStringLiteral("layerHeaderFont")] = OpenSWMM::Render::overlayFontToJson(header);
        saved[QStringLiteral("itemFont")] = OpenSWMM::Render::overlayFontToJson(item);
        saved[QStringLiteral("padding")] = 10;
        saved[QStringLiteral("rowSpacing")] = 4;
        saved[QStringLiteral("swatchSize")] = 18;
        saved[QStringLiteral("explicitWidth")] = 300;
        style->fromJson(saved);
        QCOMPARE(style->subheadingFont().pointSize(), 15);
        QCOMPARE(style->titleSpacing(), 4);
        QCOMPARE(style->marginTop(), 10);
        checkLegacyGeometry(QStringLiteral("legacy_styled"), scene, legend);
    }

    /** @brief On a short map the box stops 12 px from the top and bottom; the rows scroll. */
    void tallLegendIsCappedToTheMap()
    {
        LegendScene scene(QSize(800, 200));
        LegendOverlay legend(scene.canvas.get());
        const Legacy expected = legacyLayout(*scene.canvas, *legend.style());
        QVERIFY(expected.contentHeight > 176);
        QCOMPARE(legend.height(), 176);
        checkLegacyGeometry(QStringLiteral("legacy_capped"), scene, legend);
    }

    /** @brief Opacity fades the whole box (it used to have no effect on the legend). */
    void opacityFadesTheWholeBox()
    {
        LegendScene scene(QSize(800, 700));
        LegendOverlay legend(scene.canvas.get());
        legend.style()->setShowFrame(false);
        legend.style()->setBackgroundColor(QColor(255, 255, 255, 255));
        const QPoint padding(3, legend.height() / 2);
        QCOMPARE(drawn(&legend).pixelColor(padding).alpha(), 255);
        legend.style()->setOpacity(0.5);
        const QImage faded = drawn(&legend);
        m_images.append({QStringLiteral("opacity_half"), faded});
        QVERIFY2(std::abs(faded.pixelColor(padding).alpha() - 128) <= 2,
                 qPrintable(describe(faded.pixelColor(padding))));
    }

    /** @brief Two columns make the legend shorter and wider, with a line between them; a shadow
     *  grows the widget by its offset and is drawn outside the box. */
    void columnsSeparatorsAndShadowAreDrawn()
    {
        LegendScene scene(QSize(900, 700));
        LegendOverlay legend(scene.canvas.get());
        const QSize single = legend.size();
        LegendOverlayStyle *style = legend.style();
        style->setColumnCount(2);
        style->setShowColumnSeparators(true);
        style->setColumnSeparatorColor(QColor(255, 0, 0));
        style->setColumnSeparatorWidth(2);
        QVERIFY2(legend.height() < single.height() && legend.width() > single.width(),
                 qPrintable(QStringLiteral("%1x%2 vs %3x%4")
                                .arg(legend.width())
                                .arg(legend.height())
                                .arg(single.width())
                                .arg(single.height())));
        const QSize box = legend.size();
        // A label that fits its column is not shortened.
        {
            const auto entries =
                openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
            const auto layout = OpenSWMM::Render::LegendLayout::compute(entries, *style);
            for (const auto &b : layout.boxes)
                if (b.entryIndex >= 0)
                    QCOMPARE(b.lines.value(0), entries[b.entryIndex].label);
        }
        QImage image = drawn(&legend);
        int red = 0;
        const int midY = image.height() / 2;
        for (int x = 0; x < image.width(); ++x) {
            const QColor c = image.pixelColor(x, midY);
            if (c.red() > 200 && c.green() < 60 && c.blue() < 60)
                ++red;
        }
        QVERIFY2(red >= 1 && red <= 4, qPrintable(QString::number(red)));

        style->setShowShadow(true);
        style->setShadowColor(QColor(0, 0, 0, 255));
        style->setShadowOffsetX(5);
        style->setShadowOffsetY(5);
        QCOMPARE(legend.size(), box + QSize(5, 5));
        image = drawn(&legend);
        m_images.append({QStringLiteral("two_columns_shadow"), image});
        const QColor shadow = image.pixelColor(image.width() - 2, image.height() / 2);
        QVERIFY2(shadow.alpha() > 200 && shadow.red() < 40, qPrintable(describe(shadow)));
        const QColor inside = image.pixelColor(3, image.height() / 2);
        QVERIFY2(inside.red() > 200 && inside.green() > 200, qPrintable(describe(inside)));
        // The anchor places the widget, shadow included, 12 px in from the map's corner.
        QCOMPARE(legend.geometry().bottomRight(), QPoint(900 - 12 - 1, 700 - 12 - 1));
    }

    /** @brief Many settings at once, drawn for review: a centered wrapped title, wrapped and
     *  right-aligned labels, symbols on the right, zigzag lines, round fills, indents, a dashed
     *  frame and a gradient. */
    void showcaseOfTheNewSettings()
    {
        LegendScene scene(QSize(900, 900));
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        style->setShowTitle(true);
        style->setTitle(QStringLiteral("Drainage network legend with a long title"));
        QFont title;
        title.setPointSize(16);
        title.setBold(true);
        style->setTitleFont(title);
        style->setTitleAlignment(LegendOverlayStyle::TextAlignment::Center);
        style->setTitleSpacing(10);
        style->setLabelOverflow(LegendOverlayStyle::LabelOverflow::Wrap);
        style->setMaxLabelWidth(120);
        style->setLineSpacing(2);
        style->setColumnCount(2);
        style->setShowColumnSeparators(true);
        style->setSymbolPosition(LegendOverlayStyle::SymbolPosition::Right);
        style->setItemAlignment(LegendOverlayStyle::TextAlignment::Right);
        style->setLinePatchShape(LegendOverlayStyle::LinePatchShape::ZigZag);
        style->setAreaPatchShape(LegendOverlayStyle::AreaPatchShape::Ellipse);
        style->setSymbolWidth(24);
        style->setSymbolHeight(16);
        style->setSubheadingColor(QColor(150, 40, 40));
        QFont sub;
        sub.setItalic(true);
        style->setSubheadingFont(sub);
        style->setItemIndent(8);
        style->setGroupSpacing(12);
        style->setHeaderSpacing(4);
        style->setMarginLeft(14);
        style->setMarginRight(14);
        style->setFrameStyle(LegendOverlayStyle::FrameStyle::Dash);
        style->setFrameWidth(2);
        style->setBackgroundMode(LegendOverlayStyle::BackgroundMode::Gradient);
        style->setBackgroundColor(QColor(255, 255, 255, 240));
        style->setGradientEndColor(QColor(220, 235, 250, 240));
        style->setShowShadow(true);
        const QImage image = drawn(&legend);
        m_images.append({QStringLiteral("showcase"), image});
        QVERIFY(!image.isNull());
        QVERIFY(legend.width() > 200);
    }

    /** @brief A layer's heading can be renamed, drawn as a sub-heading or hidden, and the
     *  whole layer left out of the legend; a row can be renamed and hidden. */
    void layerAndRowSettingsChangeTheLegend()
    {
        LegendScene scene(QSize(800, 700));
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        const QString kinds = LegendOverlayStyle::itemKey(scene.kinds.get(), {});
        const QString values = LegendOverlayStyle::itemKey(scene.values.get(), {});
        const QString single = LegendOverlayStyle::itemKey(scene.single.get(), {});
        QVERIFY(!kinds.isEmpty() && kinds != values); // layers have their own ids

        LegendItemTree tree = style->itemTree();
        tree.ensureLayerNode(kinds).userLabel = QStringLiteral("Kinds (renamed)");
        tree.ensureLayerNode(values).heading = LegendNode::HeadingStyle::Hidden;
        tree.ensureLayerNode(single).visible = false;
        tree.ensureItemNode(kinds, QStringLiteral("0")).userLabel = QStringLiteral("A renamed");
        tree.ensureItemNode(kinds, QStringLiteral("2")).visible = false;
        style->setItemTree(tree);

        const auto entries =
            openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        QCOMPARE(headingLabels(entries),
                 (QStringList{QStringLiteral("Kinds (renamed)"), QStringLiteral("Sectioned")}));
        const QStringList labels = lineLabels(entries);
        QVERIFY(labels.contains(QStringLiteral("A renamed")));
        QVERIFY(!labels.contains(QStringLiteral("Kind C (wide line)")));
        QVERIFY(!labels.contains(QStringLiteral("All points")));
        QVERIFY(labels.contains(QStringLiteral("0 – 0.2"))); // rows of the headless layer stay

        tree = style->itemTree();
        tree.ensureLayerNode(kinds).heading = LegendNode::HeadingStyle::Subgroup;
        style->setItemTree(tree);
        const auto sub = openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        QCOMPARE(sub.first().kind, LegendEntry::Kind::Subheading);
        QCOMPARE(sub.first().label, QStringLiteral("Kinds (renamed)"));
        m_images.append({QStringLiteral("layer_settings"), drawn(&legend)});

        // Saved with the project and read back.
        LegendOverlayStyle read;
        read.fromJson(style->toJson());
        QVERIFY(read.itemTree() == style->itemTree());
    }

    /** @brief Taking over the order: the user's order, groups and text lines are shown; layers
     *  added to the map later are not; renderer rows that go away are dropped and new ones go
     *  after the stored ones. Following the map again restores map order and keeps renames. */
    void theUsersOrderGroupsAndText()
    {
        LegendScene scene(QSize(800, 700));
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        const auto before =
            openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);

        // Turning auto update off keeps what the legend shows.
        LegendItemTree tree =
            openswmmvis::map::LegendContent::currentTree(scene.canvas.get(), style);
        style->setAutoUpdate(false);
        style->setItemTree(tree);
        QCOMPARE(
            lineLabels(openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style)),
            lineLabels(before));

        // Reorder: the last layer first; a group around two layers; a text line at the end.
        tree = style->itemTree();
        QCOMPARE(tree.roots().size(), 4);
        tree.roots().move(3, 0); // Sectioned first
        LegendNode group;
        group.type = LegendNode::Type::Group;
        group.id = LegendItemTree::newNodeId();
        group.userLabel = QStringLiteral("Points");
        group.children = {tree.roots()[1], tree.roots()[2]}; // Single, Kinds
        tree.roots().remove(1, 2);
        tree.roots().insert(1, group);
        LegendNode text;
        text.type = LegendNode::Type::Text;
        text.id = LegendItemTree::newNodeId();
        text.userLabel = QStringLiteral("Source: test data");
        tree.roots().append(text);
        // Stored row order: Kind C before Kind A.
        LegendNode *kindsNode = tree.layerNode(LegendOverlayStyle::itemKey(scene.kinds.get(), {}));
        kindsNode->children.move(2, 0);
        style->setItemTree(tree);

        auto entries = openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        QCOMPARE(headingLabels(entries),
                 (QStringList{QStringLiteral("Sectioned"), QStringLiteral("Points"),
                              QStringLiteral("Single layer"), QStringLiteral("Point kinds"),
                              QStringLiteral("Graduated values")}));
        QCOMPARE(entries.last().kind, LegendEntry::Kind::Text);
        QCOMPARE(entries.last().label, QStringLiteral("Source: test data"));
        int kindsAt = -1;
        for (int i = 0; i < entries.size(); ++i)
            if (entries[i].label == QStringLiteral("Point kinds"))
                kindsAt = i;
        QCOMPARE(entries[kindsAt].depth, 1); // inside the group
        QCOMPARE(entries[kindsAt + 1].label, QStringLiteral("Kind C (wide line)"));
        m_images.append({QStringLiteral("users_order"), drawn(&legend)});

        // The renderer gains Kind D: it goes after the stored rows. A stored row the renderer
        // no longer has is skipped.
        auto *categorized = static_cast<CategorizedRenderer *>(scene.kinds->renderer());
        auto categories = categorized->categories();
        categories.append(
            {QStringLiteral("D"), QStringLiteral("Kind D"), fill(QColor(90, 90, 90))});
        categorized->setCategories(categories);
        LegendItemTree t2 = style->itemTree();
        t2.ensureItemNode(LegendOverlayStyle::itemKey(scene.kinds.get(), {}), QStringLiteral("99"))
            .userLabel = QStringLiteral("Gone");
        style->setItemTree(t2);
        entries = openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        QStringList kindRows;
        for (const auto &e : entries)
            if (e.layer == scene.kinds.get() && e.kind == LegendEntry::Kind::Symbol)
                kindRows.append(e.label);
        QCOMPARE(kindRows,
                 (QStringList{QStringLiteral("Kind C (wide line)"), QStringLiteral("Kind A (fill)"),
                              QStringLiteral("Kind B (large marker)"), QStringLiteral("Kind D")}));

        // A layer added to the map later is not in the user's legend.
        GISVectorLayer extra(dataFile(QStringLiteral("legend_points.geojson")));
        extra.setName(QStringLiteral("Added later"));
        scene.canvas->addLayer(&extra, false);
        entries = openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        QVERIFY(!headingLabels(entries).contains(QStringLiteral("Added later")));

        // Following the map again: map order, the new layer listed, no group or text.
        style->setAutoUpdate(true);
        entries = openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        QCOMPARE(headingLabels(entries).first(), QStringLiteral("Added later"));
        QVERIFY(!headingLabels(entries).contains(QStringLiteral("Points")));
        QCOMPARE(entries.last().kind, LegendEntry::Kind::Symbol);
        scene.canvas->takeLayer(scene.canvas->layers().indexOf(&extra), false);
    }

    /** @brief A column break starts a new column at its layer; a layer with sub-columns lays its
     *  rows side by side. */
    void columnBreaksAndSubColumns()
    {
        LegendScene scene(QSize(900, 700));
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        style->setColumnCount(3);
        LegendItemTree tree;
        tree.ensureLayerNode(LegendOverlayStyle::itemKey(scene.kinds.get(), {})).columnBreakBefore =
            true;
        LegendNode &values =
            tree.ensureLayerNode(LegendOverlayStyle::itemKey(scene.values.get(), {}));
        values.columnBreakBefore = true;
        values.itemColumns = 2;
        style->setItemTree(tree);
        const auto entries =
            openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        const auto layout = OpenSWMM::Render::LegendLayout::compute(entries, *style);
        QHash<QString, int> column;
        QHash<QString, QRectF> rect;
        for (const auto &box : layout.boxes)
            if (box.entryIndex >= 0) {
                column.insert(entries[box.entryIndex].label, box.column);
                rect.insert(entries[box.entryIndex].label, box.rect);
            }
        QCOMPARE(column.value(QStringLiteral("Single layer")), 0);
        QCOMPARE(column.value(QStringLiteral("Point kinds")), 1);
        QCOMPARE(column.value(QStringLiteral("Graduated values")), 2);
        // 0–0.2 and 0.2–0.4 side by side, 0.4–0.6 below the first.
        const QRectF a = rect.value(QStringLiteral("0 – 0.2"));
        const QRectF b = rect.value(QStringLiteral("0.2 – 0.4"));
        const QRectF c = rect.value(QStringLiteral("0.4 – 0.6"));
        QCOMPARE(a.top(), b.top());
        QVERIFY(b.left() > a.right());
        QCOMPARE(c.left(), a.left());
        QVERIFY(c.top() > a.bottom());
        m_images.append({QStringLiteral("breaks_and_subcolumns"), drawn(&legend)});
    }

    /** @brief The Legend dock lists the layers and rows in the legend's order, with the
     *  legend's labels and hidden rows unchecked. */
    void legendDockMatchesTheLegend()
    {
        LegendScene scene(QSize(800, 700));
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        openswmmvis::ui::LegendLayerTreeModel dock(scene.canvas.get());
        dock.setOverlayStyle(style);
        const auto dockLayers = [&dock]() {
            QStringList names;
            for (int r = 0; r < dock.rowCount(); ++r)
                names.append(dock.index(r, 0).data().toString());
            return names;
        };
        QCOMPARE(dockLayers(), headingLabels(openswmmvis::map::LegendContent::buildEntries(
                                   scene.canvas.get(), style)));

        LegendItemTree tree =
            openswmmvis::map::LegendContent::currentTree(scene.canvas.get(), style);
        tree.roots().move(0, 3);
        style->setAutoUpdate(false);
        style->setItemTree(tree);
        const auto entries =
            openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        QCOMPARE(dockLayers(), headingLabels(entries));
        QCOMPARE(dockLayers().last(), QStringLiteral("Single layer"));

        const QString kinds = LegendOverlayStyle::itemKey(scene.kinds.get(), {});
        style->setItemUserLabel(kinds, QStringLiteral("0"), QStringLiteral("Renamed A"));
        style->setItemVisible(kinds, QStringLiteral("1"), false);
        const int kindsRow = int(dockLayers().indexOf(QStringLiteral("Point kinds")));
        const QModelIndex kindsIndex = dock.index(kindsRow, 0);
        QCOMPARE(dock.index(0, 0, kindsIndex).data().toString(), QStringLiteral("Renamed A"));
        QCOMPARE(dock.index(1, 0, kindsIndex).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        // Checking it in the dock shows it in the legend again.
        QVERIFY(dock.setData(dock.index(1, 0, kindsIndex), Qt::Checked, Qt::CheckStateRole));
        QVERIFY(lineLabels(openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style))
                    .contains(QStringLiteral("Kind B (large marker)")));
    }

    /** @brief Row settings from an older file (keyed by the layer's object name) still apply,
     *  until the row is changed here. */
    void olderFileRowSettingsStillApply()
    {
        LegendScene scene(QSize(800, 700));
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        QJsonObject old;
        old[QStringLiteral("itemOverrides")] = QJsonObject{
            {QStringLiteral("kinds|1"), QJsonObject{{QStringLiteral("visible"), false}}},
            {QStringLiteral("kinds|0"),
             QJsonObject{{QStringLiteral("userLabel"), QStringLiteral("Old name")}}}};
        style->fromJson(old);
        QStringList labels =
            lineLabels(openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style));
        QVERIFY(!labels.contains(QStringLiteral("Kind B (large marker)")));
        QVERIFY(labels.contains(QStringLiteral("Old name")));
        style->setItemVisible(LegendOverlayStyle::itemKey(scene.kinds.get(), {}),
                              QStringLiteral("1"), true);
        labels =
            lineLabels(openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style));
        QVERIFY(labels.contains(QStringLiteral("Kind B (large marker)")));
    }

    /** @brief A continuous ramp is drawn as one color bar whose colors follow the ramp; a layer
     *  or the whole legend can show the sampled swatches instead. */
    void continuousRampsDrawAsAColorBar()
    {
        LegendScene scene(QSize(800, 1000));
        GISVectorLayer depth(dataFile(QStringLiteral("legend_points.geojson")));
        depth.setName(QStringLiteral("Depth"));
        depth.setRenderer(std::make_unique<RampRenderer>());
        scene.canvas->addLayer(&depth, false);
        const auto release = qScopeGuard(
            [&] { scene.canvas->takeLayer(scene.canvas->layers().indexOf(&depth), false); });
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        style->setRampShowTitle(true);

        auto entries = openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        QCOMPARE(entries[0].label, QStringLiteral("Depth"));
        QCOMPARE(entries[1].kind, LegendEntry::Kind::RampBar);
        QCOMPARE(entries[1].label, QStringLiteral("Water depth"));
        QCOMPARE(entries[2].kind, LegendEntry::Kind::GroupHeading); // no swatch rows

        // The bar's colors, sampled up its middle, follow the ramp (high at the top).
        const auto layout = OpenSWMM::Render::LegendLayout::compute(entries, *style);
        const QRectF bar = layout.boxes[1].barRect;
        const QImage image = drawn(&legend);
        m_images.append({QStringLiteral("ramp_vertical"), image});
        for (double f : {0.1, 0.3, 0.5, 0.7, 0.9}) {
            const QPoint at(int(bar.center().x()), int(bar.bottom() - f * bar.height()));
            const QColor got = image.pixelColor(at);
            QVERIFY2(near(got, RampRenderer::at(f), 8),
                     qPrintable(QStringLiteral("%1: %2 vs %3")
                                    .arg(f)
                                    .arg(describe(got), describe(RampRenderer::at(f)))));
        }
        // The end caps show the below- and above-range colors.
        const QColor top = image.pixelColor(int(bar.center().x()), int(bar.top()) - 4);
        const QColor bottom = image.pixelColor(int(bar.center().x()), int(bar.bottom()) + 4);
        QVERIFY2(near(top, QColor(255, 0, 0), 10), qPrintable(describe(top)));
        QVERIFY2(near(bottom, QColor(0, 0, 0), 10), qPrintable(describe(bottom)));

        style->setRampOrientation(LegendOverlayStyle::RampOrientation::Horizontal);
        style->setRampLength(220);
        m_images.append({QStringLiteral("ramp_horizontal"), drawn(&legend)});

        // Swatches for the whole legend, or for this layer.
        const QString key = LegendOverlayStyle::itemKey(&depth, {});
        style->setRampDisplay(LegendOverlayStyle::RampDisplay::Swatches);
        entries = openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        QCOMPARE(entries[1].label, QStringLiteral("< 0 m"));
        QCOMPARE(entries[8].label, QStringLiteral("> 2 m"));
        LegendItemTree tree = style->itemTree();
        tree.ensureLayerNode(key).ramp = LegendNode::RampChoice::Bar;
        style->setItemTree(tree);
        entries = openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        QCOMPARE(entries[1].kind, LegendEntry::Kind::RampBar);
        style->setRampDisplay(LegendOverlayStyle::RampDisplay::Bar);
        tree.ensureLayerNode(key).ramp = LegendNode::RampChoice::Swatches;
        style->setItemTree(tree);
        entries = openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        QCOMPARE(entries[1].kind, LegendEntry::Kind::Symbol);
    }

    /** @brief Raster and 2D depth fill renderers keep their legend rows and tag their continuous
     *  ramps;
     *  classified rows are not tagged. */
    void continuousRenderersTagTheirRamps()
    {
        using OpenSWMM::Render::ClassificationScheme;
        const auto sameRamp = [](const QList<LegendSymbolItem> &rows) {
            if (rows.isEmpty() || rows.first().rampId == 0 || !rows.first().ramp)
                return false;
            for (const auto &row : rows)
                if (row.rampId != rows.first().rampId)
                    return false;
            return rows.first().ramp->isValid();
        };

        OpenSWMM::Render::GraduatedRasterRenderer raster;
        raster.setDataRange(0.0, 100.0);
        auto rows = raster.legendSymbolItems();
        QCOMPARE(rows.size(), OpenSWMM::Render::GraduatedRasterRenderer::kContinuousLegendRows);
        QCOMPARE(rows.first().label, raster.scheme().formatValue(0.0));
        QVERIFY(sameRamp(rows));
        QCOMPARE(rows.first().ramp->lo, 0.0);
        QCOMPARE(rows.first().ramp->hi, 100.0);
        QCOMPARE(rows.first().ramp->stops.first().second, QColor(Qt::black));
        QCOMPARE(rows.first().ramp->stops.last().second, QColor(Qt::white));
        // "and above" only with a range set by hand: nothing is above the data's own maximum.
        QVERIFY(!rows.first().ramp->openTop);
        ClassificationScheme byHand = raster.scheme();
        byHand.setUseCustomRange(true);
        byHand.setRangeMin(0.0);
        byHand.setRangeMax(40.0);
        OpenSWMM::Render::GraduatedRasterRenderer clipped;
        clipped.setDataRange(0.0, 100.0);
        clipped.setScheme(byHand);
        QCOMPARE(clipped.legendSymbolItems().first().ramp->hi, 40.0);
        QVERIFY(clipped.legendSymbolItems().first().ramp->openTop);
        QCOMPARE(clipped.colorForValue(90.0, false), clipped.colorForValue(40.0, false));
        ClassificationScheme classes = raster.scheme();
        classes.setMode(ClassificationScheme::ClassMode::Classified);
        raster.setScheme(classes);
        for (const auto &row : raster.legendSymbolItems())
            QCOMPARE(row.rampId, 0);

        OpenSWMM::Render::SingleBandPseudoColorRenderer pseudo;
        pseudo.setRange(0.0, 10.0);
        pseudo.setStops({{0.0, QColor(255, 0, 0)}, {1.0, QColor(0, 0, 255)}});
        rows = pseudo.legendSymbolItems();
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.first().label, QStringLiteral("0"));
        QCOMPARE(rows.last().label, QStringLiteral("10"));
        QVERIFY(sameRamp(rows));

        OpenSWMM::Render::CellDepthFillSublayer fillLayer(QStringLiteral("cellFill"));
        auto *fillStyle = static_cast<OpenSWMM::Render::ScalarFillStyle *>(fillLayer.style());
        fillStyle->setClassified(false);
        fillStyle->setUseCustomRange(true);
        fillStyle->setRangeMin(0.0);
        fillStyle->setRangeMax(2.0);
        rows = fillLayer.legendSymbolItems();
        QVERIFY(rows.size() >= 6);
        QVERIFY(sameRamp(rows));
        QCOMPARE(rows.first().ramp->title, QStringLiteral("Depth"));
        QVERIFY(rows.first().ramp->openTop);
        fillStyle->setClassified(true);
        for (const auto &row : fillLayer.legendSymbolItems())
            QCOMPARE(row.rampId, 0);

        // A mesh attribute: its name, and the length unit only for a length.
        OpenSWMM::Render::MeshFillSublayer mesh(QStringLiteral("mesh.fill"));
        OpenSWMM::Render::AttributeLegendInputs in;
        in.hasRange = true;
        in.hi = 12.0;
        in.depthUnitLabel = QStringLiteral("ft");
        const std::pair<const char *, QString> attributes[] = {
            {"elevation", QStringLiteral("ft")}, {"mannings", QString()}};
        for (const auto &[key, units] : attributes) {
            mesh.fillStyle()->setColorByAttributeKey(key);
            mesh.setLegendInputs(in);
            rows = mesh.legendSymbolItems();
            QVERIFY2(sameRamp(rows), key);
            QCOMPARE(rows.first().ramp->title, OpenSWMM::Render::meshCellAttribute(key)->label);
            QCOMPARE(rows.first().ramp->units, units);
        }
    }

    /** @brief Legend edits are undo steps on the map's stack: separate edits undo one by one,
     *  a quick burst of one setting and a reset are one step each, a Legend dock edit and a drag
     *  are undoable, and settings loaded with a project are not an undo step. */
    void legendEditsAreUndoable()
    {
        LegendScene scene(QSize(800, 700));
        scene.canvas->show();
        QVERIFY(QTest::qWaitForWindowExposed(scene.canvas.get()));
        LegendOverlay legend(scene.canvas.get());
        legend.show();
        LegendOverlayStyle *style = legend.style();
        QUndoStack *stack = scene.canvas->undoStack();
        QVERIFY(stack);
        QVERIFY(openswmmvis::map::LegendStyleUndoRecorder::forStyle(style));
        const auto settle = [] { QCoreApplication::processEvents(); };
        const QJsonObject start = style->toJson();
        const int base = stack->index();

        style->setColumnCount(2);
        settle();
        style->setTitle(QStringLiteral("Undo me"));
        settle();
        style->setFrameStyle(LegendOverlayStyle::FrameStyle::Dash);
        settle();
        QCOMPARE(stack->index(), base + 3);
        stack->undo();
        QCOMPARE(style->frameStyle(), LegendOverlayStyle::FrameStyle::Solid);
        stack->undo();
        stack->undo();
        QCOMPARE(style->toJson(), start);
        stack->redo();
        stack->redo();
        stack->redo();
        QCOMPARE(style->columnCount(), 2);
        QCOMPARE(style->title(), QStringLiteral("Undo me"));
        settle();
        QCOMPARE(stack->index(), base + 3); // applying undo/redo records nothing

        // A spin box held down: one step.
        int count = stack->index();
        for (int i = 1; i <= 10; ++i) {
            style->setRowSpacing(2 + i);
            settle();
        }
        QCOMPARE(stack->index(), count + 1);
        stack->undo();
        QCOMPARE(style->rowSpacing(), 2);
        stack->redo();

        // A reset changes many settings: one step.
        count = stack->index();
        const QJsonObject beforeReset = style->toJson();
        style->resetToDefaults();
        settle();
        QCOMPARE(stack->index(), count + 1);
        stack->undo();
        QCOMPARE(style->toJson(), beforeReset);

        // A Legend dock edit.
        openswmmvis::ui::LegendLayerTreeModel dock(scene.canvas.get());
        dock.setOverlayStyle(style);
        const QString kinds = LegendOverlayStyle::itemKey(scene.kinds.get(), {});
        int kindsRow = -1;
        for (int r = 0; r < dock.rowCount(); ++r)
            if (dock.index(r, 0).data().toString() == QStringLiteral("Point kinds"))
                kindsRow = r;
        QVERIFY(kindsRow >= 0);
        QVERIFY(dock.setData(dock.index(0, 0, dock.index(kindsRow, 0)), Qt::Unchecked,
                             Qt::CheckStateRole));
        settle();
        QVERIFY(!style->itemOverride(kinds, QStringLiteral("0")).visible);
        stack->undo();
        QVERIFY(style->itemOverride(kinds, QStringLiteral("0")).visible);

        // A drag: one step that restores the anchor and the position together.
        count = stack->index();
        const QPoint startPos = legend.pos();
        const QPointF grab(legend.width() / 2.0, legend.height() / 2.0);
        QMouseEvent press(QEvent::MouseButtonPress, grab, legend.mapToGlobal(grab), Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&legend, &press);
        const QPointF to = grab + QPointF(-120, -90);
        QMouseEvent move(QEvent::MouseMove, to, legend.mapToGlobal(to), Qt::NoButton,
                         Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&legend, &move);
        QMouseEvent release(QEvent::MouseButtonRelease, to, legend.mapToGlobal(to), Qt::LeftButton,
                            Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&legend, &release);
        settle();
        QCOMPARE(style->anchor(), LegendOverlayStyle::Anchor::Free);
        QCOMPARE(legend.pos(), startPos + QPoint(-120, -90));
        QCOMPARE(stack->index(), count + 1);
        stack->undo();
        QCOMPARE(style->anchor(), LegendOverlayStyle::Anchor::BottomRight);
        QCOMPARE(legend.pos(), startPos);

        // Loading a project's legend is not an undo step.
        count = stack->index();
        LegendOverlayStyle saved;
        saved.setColumnCount(4);
        style->fromJson(saved.toJson());
        openswmmvis::map::LegendStyleUndoRecorder::forStyle(style)->resync();
        settle();
        QCOMPARE(stack->index(), count);
        QCOMPARE(style->columnCount(), 4);
    }

    /** @brief Every legend setting has a control in the Legend Properties dialog (named after
     *  the setting) that writes it, and each control follows changes made elsewhere. */
    void dialogControlsEditTheStyleAndFollowIt()
    {
        LegendOverlayStyle style;
        openswmmvis::ui::LegendPropertiesDialog dialog(&style);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        const QMetaObject &meta = LegendOverlayStyle::staticMetaObject;
        int checked = 0;
        for (int i = QObject::staticMetaObject.propertyCount(); i < meta.propertyCount(); ++i) {
            const QMetaProperty property = meta.property(i);
            const QString name = QString::fromLatin1(property.name());
            if (name == QLatin1String("autoUpdate"))
                continue; // the Items tab, which needs a map (itemsTabEditsTheTree)
            const QVariant before = property.read(&style);
            if (before.typeId() == QMetaType::QFont) {
                auto *size = dialog.findChild<QDoubleSpinBox *>(name + QStringLiteral(".size"));
                auto *bold = dialog.findChild<QCheckBox *>(name + QStringLiteral(".bold"));
                QVERIFY2(size && bold, qPrintable(name));
                size->setValue(19);
                bold->setChecked(!bold->isChecked());
                const QFont f = property.read(&style).value<QFont>();
                QCOMPARE(f.pointSizeF(), 19.0);
                QFont outside = f;
                outside.setPointSize(11);
                property.write(&style, outside);
                QTRY_COMPARE(size->value(), 11.0);
                ++checked;
                continue;
            }
            QWidget *control = dialog.findChild<QWidget *>(name);
            QVERIFY2(control, qPrintable(QStringLiteral("no control for ") + name));
            if (auto *box = qobject_cast<QCheckBox *>(control)) {
                box->setChecked(!box->isChecked());
                QCOMPARE(property.read(&style).toBool(), box->isChecked());
                property.write(&style, !box->isChecked());
                QTRY_COMPARE(box->isChecked(), property.read(&style).toBool());
            } else if (auto *spinBox = qobject_cast<QSpinBox *>(control)) {
                const int to = spinBox->value() == spinBox->maximum() ? spinBox->value() - 1
                                                                      : spinBox->value() + 1;
                spinBox->setValue(to);
                QCOMPARE(property.read(&style).toInt(), style.property(property.name()).toInt());
                QVERIFY2(property.read(&style) != before, qPrintable(name));
                property.write(&style, before);
                QTRY_COMPARE(spinBox->value(), before.toInt());
            } else if (auto *dbl = qobject_cast<QDoubleSpinBox *>(control)) {
                const double to = dbl->value() + dbl->singleStep() <= dbl->maximum()
                                      ? dbl->value() + dbl->singleStep()
                                      : dbl->value() - dbl->singleStep();
                dbl->setValue(to);
                QVERIFY2(std::abs(property.read(&style).toDouble() - to) < 1e-9, qPrintable(name));
                property.write(&style, before);
                QTRY_VERIFY(std::abs(dbl->value() - before.toDouble()) < 1e-9);
            } else if (auto *comboBox = qobject_cast<QComboBox *>(control)) {
                QVERIFY2(comboBox->count() >= 2, qPrintable(name));
                comboBox->setCurrentIndex((comboBox->currentIndex() + 1) % comboBox->count());
                QCOMPARE(property.read(&style).toInt(), comboBox->currentData().toInt());
                property.write(&style, before);
                QTRY_COMPARE(comboBox->currentData().toInt(), before.toInt());
            } else if (auto *colorButton = qobject_cast<openswmmvis::ui::ColorButton *>(control)) {
                colorButton->setColor(QColor(1, 2, 3, 4));
                QCOMPARE(property.read(&style).value<QColor>(), QColor(1, 2, 3, 4));
                property.write(&style, QColor(9, 8, 7));
                QTRY_COMPARE(colorButton->color(), QColor(9, 8, 7));
            } else if (auto *edit = qobject_cast<QLineEdit *>(control)) {
                edit->clear();
                QTest::keyClicks(edit, QStringLiteral("abc"));
                QCOMPARE(property.read(&style).toString(), QStringLiteral("abc"));
                property.write(&style, QStringLiteral("outside"));
                QTRY_COMPARE(edit->text(), QStringLiteral("outside"));
            } else {
                QFAIL(qPrintable(QStringLiteral("unknown control for ") + name));
            }
            ++checked;
        }
        QVERIFY(checked > 70);

        // Each tab, for review.
        auto *tabs = dialog.findChild<QTabWidget *>(QStringLiteral("legendTabs"));
        QVERIFY(tabs);
        for (int t = 0; t < tabs->count(); ++t) {
            tabs->setCurrentIndex(t);
            QCoreApplication::processEvents();
            m_images.append({QStringLiteral("dialog_tab_%1_%2").arg(t).arg(tabs->tabText(t)),
                             dialog.grab().toImage()});
        }
    }

    /** @brief The Items tab: taking over the order keeps what the legend shows; reorder, group,
     *  text lines and the selected item's settings write the legend tree; following the map
     *  again keeps the settings. */
    void itemsTabEditsTheTree()
    {
        LegendScene scene(QSize(800, 700));
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        openswmmvis::ui::LegendPropertiesDialog dialog(style, nullptr, scene.canvas.get());
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto *model = dialog.itemsModel();
        auto *view = dialog.findChild<QTreeView *>(QStringLiteral("legendItemsTree"));
        QVERIFY(model && view);
        QCOMPARE(model->rowCount(), 4);
        QCOMPARE(model->index(0, 0).data().toString(), QStringLiteral("Single layer"));
        // Structure buttons wait for the user's order.
        QVERIFY(!dialog.findChild<QPushButton *>(QStringLiteral("addGroup"))->isEnabled());

        const auto before =
            openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        dialog.findChild<QCheckBox *>(QStringLiteral("autoUpdate"))->setChecked(false);
        QVERIFY(!style->autoUpdate());
        QCOMPARE(
            lineLabels(openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style)),
            lineLabels(before));
        QTRY_VERIFY(dialog.findChild<QPushButton *>(QStringLiteral("addGroup"))->isEnabled());

        // Select "Point kinds" and move it up.
        const auto select = [&](const QString &label) {
            for (int r = 0; r < model->rowCount(); ++r)
                if (model->index(r, 0).data().toString() == label) {
                    view->setCurrentIndex(model->index(r, 0));
                    return true;
                }
            return false;
        };
        QVERIFY(select(QStringLiteral("Point kinds")));
        dialog.findChild<QPushButton *>(QStringLiteral("itemUp"))->click();
        QTRY_COMPARE(model->index(0, 0).data().toString(), QStringLiteral("Point kinds"));
        QCOMPARE(view->currentIndex().data().toString(), QStringLiteral("Point kinds"));

        // A group after it, then "Single layer" into the group.
        dialog.findChild<QPushButton *>(QStringLiteral("addGroup"))->click();
        QTRY_COMPARE(model->rowCount(), 5);
        QCOMPARE(model->index(1, 0).data().toString(), QStringLiteral("Group"));
        QVERIFY(model->setData(model->index(1, 0), QStringLiteral("Points"), Qt::EditRole));
        QTRY_COMPARE(model->index(1, 0).data().toString(), QStringLiteral("Points"));
        QVERIFY(select(QStringLiteral("Single layer")));
        dialog.findChild<QPushButton *>(QStringLiteral("itemIntoGroup"))->click();
        QTRY_COMPARE(model->rowCount(), 4);
        QCOMPARE(model->rowCount(model->index(1, 0)), 1);
        // A text line at the end.
        QVERIFY(select(QStringLiteral("Sectioned")));
        dialog.findChild<QPushButton *>(QStringLiteral("addText"))->click();
        QTRY_COMPARE(model->rowCount(), 5);
        QVERIFY(model->setData(model->index(4, 0), QStringLiteral("Data: test"), Qt::EditRole));
        auto entries = openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        QCOMPARE(headingLabels(entries),
                 (QStringList{QStringLiteral("Point kinds"), QStringLiteral("Points"),
                              QStringLiteral("Single layer"), QStringLiteral("Graduated values"),
                              QStringLiteral("Sectioned")}));
        QTRY_COMPARE(
            openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style).last().label,
            QStringLiteral("Data: test"));

        // The selected item's settings.
        QVERIFY(select(QStringLiteral("Graduated values")));
        auto *heading = dialog.findChild<QComboBox *>(QStringLiteral("nodeHeading"));
        heading->setCurrentIndex(heading->findData(int(LegendNode::HeadingStyle::Hidden)));
        dialog.findChild<QSpinBox *>(QStringLiteral("nodeItemColumns"))->setValue(2);
        dialog.findChild<QCheckBox *>(QStringLiteral("nodeColumnBreak"))->setChecked(true);
        const LegendNode *values =
            style->itemTree().layerNode(LegendOverlayStyle::itemKey(scene.values.get(), {}));
        QVERIFY(values);
        QCOMPARE(values->heading, LegendNode::HeadingStyle::Hidden);
        QCOMPARE(values->itemColumns, 2);
        QVERIFY(values->columnBreakBefore);
        // Uncheck a row: hidden in the legend.
        const QModelIndex kinds = model->index(0, 0);
        QVERIFY(model->setData(model->index(1, 0, kinds), Qt::Unchecked, Qt::CheckStateRole));
        QVERIFY(
            !lineLabels(openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style))
                 .contains(QStringLiteral("Kind B (large marker)")));
        m_images.append({QStringLiteral("dialog_items"), dialog.grab().toImage()});
        m_images.append({QStringLiteral("dialog_items_legend"), drawn(&legend)});

        // Following the map again: no group or text; the layer settings stay.
        dialog.findChild<QCheckBox *>(QStringLiteral("autoUpdate"))->setChecked(true);
        entries = openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
        QVERIFY(!headingLabels(entries).contains(QStringLiteral("Points")));
        QCOMPARE(style->itemTree()
                     .layerNode(LegendOverlayStyle::itemKey(scene.values.get(), {}))
                     ->itemColumns,
                 2);
    }

    /** @brief The GIS graduated, single-band raster and unclassed renderers keep their labels by
     *  default, follow their number format when it is set, save it, and the Layer Style binding
     *  carries it both ways. */
    void renderersOwnTheirNumberFormat()
    {
        using OpenSWMM::Render::NumberLabelFormat;
        using OpenSWMM::Render::SingleBandPseudoColorRenderer;
        using OpenSWMM::Render::UnclassedColorsRenderer;
        NumberLabelFormat twoDecimals;
        twoDecimals.mode = NumberLabelFormat::Mode::Decimals;
        twoDecimals.precision = 2;
        twoDecimals.suffix = QStringLiteral(" cms");

        // Graduated: "lo – hi" as QString::arg wrote it, until a format is set.
        GraduatedRenderer graduated;
        graduated.setRange(0.1234567, 98765.4321);
        for (const auto &row : graduated.legendSymbolItems())
            QCOMPARE(row.label,
                     QStringLiteral("%1 – %2").arg(row.range.first).arg(row.range.second));
        graduated.setNumberFormat(twoDecimals);
        QCOMPARE(graduated.legendSymbolItems().first().label,
                 QStringLiteral("0.12 – 19753.19 cms"));
        GraduatedRenderer reread;
        reread.fromJson(graduated.toJson());
        QCOMPARE(reread.numberFormat(), twoDecimals);
        QVERIFY(!GraduatedRenderer().toJson().contains(QStringLiteral("numberFormat")));

        // Single-band raster: QString::number(v) until a format is set; the bar carries it.
        SingleBandPseudoColorRenderer raster;
        raster.setRange(1.23456789, 45.6789012);
        raster.setStops({{0.0, Qt::blue}, {0.5, Qt::green}, {1.0, Qt::red}});
        auto rows = raster.legendSymbolItems();
        QCOMPARE(rows.first().label, QString::number(1.23456789));
        QCOMPARE(rows.last().label, QString::number(45.6789012));
        raster.setNumberFormat(twoDecimals);
        rows = raster.legendSymbolItems();
        QCOMPARE(rows.first().label, QStringLiteral("1.23 cms"));
        QVERIFY(rows.first().ramp && rows.first().ramp->numbers);
        QCOMPARE(*rows.first().ramp->numbers, twoDecimals);
        SingleBandPseudoColorRenderer rasterBack;
        rasterBack.fromJson(raster.toJson());
        QCOMPARE(rasterBack.numberFormat(), twoDecimals);

        // Unclassed: four significant figures until a format is set.
        UnclassedColorsRenderer unclassed;
        unclassed.setRamp(RasterColorRamp::viridis(0.0, 123.456789));
        for (const auto &row : unclassed.legendSymbolItems())
            QCOMPARE(row.label, QString::number(row.range.first, 'g', 4));
        unclassed.setNumberFormat(twoDecimals);
        QCOMPARE(unclassed.legendSymbolItems().last().label, QStringLiteral("123.46 cms"));
        QCOMPARE(dynamic_cast<UnclassedColorsRenderer *>(unclassed.clone().get())->numberFormat(),
                 twoDecimals);

        // Layer Style: the editor's scheme shows the renderer's format, and an edit reaches it.
        GraduatedRenderer live;
        std::unique_ptr<OpenSWMM::Render::IFeatureRenderer> installed;
        openswmmvis::ui::GraduatedRendererBinding binding(
            [&] { return &live; },
            [&](std::unique_ptr<OpenSWMM::Render::IFeatureRenderer> r) {
                installed = std::move(r);
            },
            {}, {});
        QCOMPARE(binding.scheme().numberFormat(), GraduatedRenderer::defaultNumberFormat());
        auto scheme = binding.scheme();
        scheme.setNumberFormat(twoDecimals);
        binding.setScheme(scheme);
        auto *got = dynamic_cast<GraduatedRenderer *>(installed.get());
        QVERIFY(got);
        QCOMPARE(got->numberFormat(), twoDecimals);
    }

    /** @brief The Numbers tab edits the selected layer's own number format: the renderer, the
     *  legend rows and the controls agree; a burst of edits is one undo step; a layer without
     *  numbers disables the tab. */
    void numbersTabEditsTheLayersOwnFormat()
    {
        using OpenSWMM::Render::NumberLabelFormat;
        LegendScene scene(QSize(800, 700));
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        QUndoStack *stack = scene.canvas->undoStack();
        QVERIFY(stack);
        openswmmvis::ui::LegendPropertiesDialog dialog(style, nullptr, scene.canvas.get());
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto *model = dialog.itemsModel();
        auto *view = dialog.findChild<QTreeView *>(QStringLiteral("legendItemsTree"));
        const auto select = [&](const QString &label) {
            for (int r = 0; r < model->rowCount(); ++r)
                if (model->index(r, 0).data().toString() == label) {
                    view->setCurrentIndex(model->index(r, 0));
                    return true;
                }
            return false;
        };
        auto *mode = dialog.findChild<QComboBox *>(QStringLiteral("numberMode"));
        auto *digits = dialog.findChild<QSpinBox *>(QStringLiteral("numberDigits"));
        auto *suffix = dialog.findChild<QLineEdit *>(QStringLiteral("numberSuffix"));
        QVERIFY(mode && digits && suffix);
        const auto valueLabels = [&] {
            QStringList out;
            for (const auto &e :
                 openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style))
                if (e.layer == scene.values.get() && e.kind == LegendEntry::Kind::Symbol)
                    out.append(e.label);
            return out;
        };

        QVERIFY(select(QStringLiteral("Point kinds"))); // categories: no numbers
        QVERIFY(!digits->isEnabled());
        QVERIFY(select(QStringLiteral("Graduated values")));
        QVERIFY(digits->isEnabled());
        QCOMPARE(digits->value(), 6);
        auto *graduated = dynamic_cast<GraduatedRenderer *>(scene.values->renderer());
        QVERIFY(graduated);

        const int base = stack->index();
        mode->setCurrentIndex(mode->findData(int(NumberLabelFormat::Mode::Decimals)));
        digits->setValue(1);
        suffix->setText(QStringLiteral(" m"));
        emit suffix->editingFinished();
        QCOMPARE(graduated->numberFormat().mode, NumberLabelFormat::Mode::Decimals);
        QCOMPARE(graduated->numberFormat().precision, 1);
        QCOMPARE(graduated->numberFormat().suffix, QStringLiteral(" m"));
        const QRegularExpression oneDecimal(QStringLiteral("^\\d+\\.\\d – \\d+\\.\\d m$"));
        const QStringList labels = valueLabels();
        QVERIFY(!labels.isEmpty());
        for (const QString &label : labels)
            QVERIFY2(oneDecimal.match(label).hasMatch(), qPrintable(label));
        QCOMPARE(stack->index(), base + 1); // one step for the burst
        dialog.findChild<QTabWidget *>(QStringLiteral("nodeTabs"))->setCurrentIndex(1);
        m_images.append({QStringLiteral("dialog_items_numbers"), dialog.grab().toImage()});

        stack->undo();
        QCOMPARE(graduated->numberFormat(), GraduatedRenderer::defaultNumberFormat());
        QTRY_COMPARE(digits->value(), 6); // the controls follow
        QCOMPARE(suffix->text(), QString());
        stack->redo();
        QCOMPARE(graduated->numberFormat().precision, 1);
    }

    /** @brief Turning a heading off in the legend takes its rows with it (the layer stays), and
     *  turning any row of a color bar off takes the bar off; the Items tab grays those rows. A
     *  heading's rows end at a row of another sublayer. */
    void headingsAndColorBarsTurnOffTheirRows()
    {
        using openswmmvis::map::LegendContent::buildEntries;
        using openswmmvis::map::LegendContent::LegendTreeItem;
        LegendScene scene(QSize(800, 1000));
        GISVectorLayer depth(dataFile(QStringLiteral("legend_points.geojson")));
        depth.setName(QStringLiteral("Depth"));
        depth.setRenderer(std::make_unique<RampRenderer>());
        scene.canvas->addLayer(&depth, false);
        const auto release = qScopeGuard(
            [&] { scene.canvas->takeLayer(scene.canvas->layers().indexOf(&depth), false); });
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        openswmmvis::ui::LegendItemTreeModel model(scene.canvas.get(), style);
        const auto layerIndex = [&](const QString &name) {
            for (int r = 0; r < model.rowCount(); ++r)
                if (model.index(r, 0).data().toString() == name)
                    return model.index(r, 0);
            return QModelIndex();
        };
        const auto rowIndex = [&](const QString &layer, int row) {
            return model.index(row, 0, layerIndex(layer));
        };
        const auto grayed = [](const QModelIndex &i) {
            return i.data(Qt::ForegroundRole).isValid();
        };
        const auto lines = [&] { return lineLabels(buildEntries(scene.canvas.get(), style)); };
        const auto hasBar = [&] {
            for (const auto &e : buildEntries(scene.canvas.get(), style))
                if (e.kind == LegendEntry::Kind::RampBar)
                    return true;
            return false;
        };
        const QString sectioned = QStringLiteral("Sectioned");
        const QString heading = QStringLiteral("A section heading with a long name");

        // The sub-heading of "Sectioned" holds its two rows; off, they go too, the layer stays.
        QCOMPARE(model.rowCount(layerIndex(sectioned)), 1);
        QCOMPARE(model.rowCount(rowIndex(sectioned, 0)), 2);
        const auto sectionRow = [&](int row) { return model.index(row, 0, rowIndex(sectioned, 0)); };
        QVERIFY(lines().contains(QStringLiteral("First")));
        QVERIFY(model.setData(rowIndex(sectioned, 0), Qt::Unchecked, Qt::CheckStateRole));
        QStringList now = lines();
        QVERIFY(now.contains(QStringLiteral("#Sectioned")));
        QVERIFY(!now.contains(heading));
        QVERIFY(!now.contains(QStringLiteral("First")));
        QVERIFY(!now.contains(QStringLiteral("Second")));
        QTRY_VERIFY(grayed(sectionRow(0)));
        QVERIFY(grayed(sectionRow(1)));
        m_images.append({QStringLiteral("heading_off_legend"), drawn(&legend)});
        // On again: all back.
        QVERIFY(model.setData(rowIndex(sectioned, 0), Qt::Checked, Qt::CheckStateRole));
        QTRY_VERIFY(!grayed(sectionRow(0)));
        QVERIFY(lines().contains(QStringLiteral("Second")));

        // One row of the color bar off: no bar; the bar's other rows gray out.
        QVERIFY(hasBar());
        QCOMPARE(model.rowCount(layerIndex(QStringLiteral("Depth"))), 8);
        QVERIFY(
            model.setData(rowIndex(QStringLiteral("Depth"), 3), Qt::Unchecked, Qt::CheckStateRole));
        QVERIFY(!hasBar());
        QVERIFY(lines().contains(QStringLiteral("#Depth")));
        QTRY_VERIFY(grayed(rowIndex(QStringLiteral("Depth"), 0)));
        QVERIFY(grayed(rowIndex(QStringLiteral("Depth"), 7)));
        QVERIFY(!grayed(rowIndex(QStringLiteral("Depth"), 3))); // its own check box shows it
        // As swatches, only that row is left out.
        style->setRampDisplay(LegendOverlayStyle::RampDisplay::Swatches);
        now = lines();
        QVERIFY(now.contains(QStringLiteral("< 0 m")));
        QVERIFY(now.contains(QStringLiteral("0.4 m")));
        QVERIFY(!now.contains(QStringLiteral("0.8 m")));
        QTRY_VERIFY(!grayed(rowIndex(QStringLiteral("Depth"), 0)));

        // A heading's rows end at the next heading or at a row of another sublayer.
        const auto row = [](const QString &sublayer, bool symbol, bool visible) {
            LegendTreeItem r;
            r.node.type = LegendNode::Type::Item;
            r.node.visible = visible;
            r.row.sublayerId = sublayer;
            if (symbol)
                r.row.symbol = fill(Qt::red);
            return r;
        };
        LegendTreeItem layer;
        layer.node.type = LegendNode::Type::Layer;
        layer.children = {row(QStringLiteral("depth"), false, false),
                          row(QStringLiteral("depth"), true, true),
                          row(QString(), true, true),
                          row(QStringLiteral("isolines"), true, true),
                          row(QStringLiteral("depth"), true, true),
                          row(QStringLiteral("velocity"), false, true),
                          row(QStringLiteral("velocity"), true, true)};
        QCOMPARE(openswmmvis::map::LegendContent::rowsHiddenWithOthers(layer, style),
                 (QList<bool>{false, true, true, false, false, false, false}));
    }

    /** @brief A saved look (style file) restores the look but not the title text, items,
     *  position or size; a file that is not a legend style is refused; the default look applies
     *  to new legends until the built-in one is restored. */
    void presetsAndTheDefaultLook()
    {
        LegendOverlayStyle style;
        openswmmvis::ui::LegendPropertiesDialog dialog(&style);
        style.setColumnCount(3);
        style.setShowShadow(true);
        style.setTitle(QStringLiteral("Mine"));
        style.setFreePosition(QPoint(40, 50));
        style.setItemVisible(QStringLiteral("L1"), QStringLiteral("0"), false);
        const QString file = outDir() + QStringLiteral("/look.oswlegend");
        QString error;
        QVERIFY2(dialog.savePreset(file, &error), qPrintable(error));

        LegendOverlayStyle other;
        openswmmvis::ui::LegendPropertiesDialog otherDialog(&other);
        other.setTitle(QStringLiteral("Theirs"));
        other.setFreePosition(QPoint(7, 8));
        QVERIFY2(otherDialog.loadPreset(file, &error), qPrintable(error));
        QCOMPARE(other.columnCount(), 3);
        QVERIFY(other.showShadow());
        QCOMPARE(other.title(), QStringLiteral("Theirs"));
        QCOMPARE(other.freePosition(), QPoint(7, 8));
        QVERIFY(other.itemOverride(QStringLiteral("L1"), QStringLiteral("0")).visible);

        const QString notStyle = outDir() + QStringLiteral("/not_a_style.oswlegend");
        QFile bad(notStyle);
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write(R"({"type": "something-else", "style": {"columnCount": 9}})");
        bad.close();
        QVERIFY(!otherDialog.loadPreset(notStyle, &error));
        QVERIFY(error.contains(QStringLiteral("not a legend style")));
        QCOMPARE(other.columnCount(), 3);

        LegendOverlayStyle::setDefaultPreset(style.presetJson());
        {
            LegendScene scene(QSize(800, 700));
            LegendOverlay fresh(scene.canvas.get());
            QCOMPARE(fresh.style()->columnCount(), 3);
            QVERIFY(fresh.style()->showShadow());
            QVERIFY(fresh.style()->title().isEmpty());
        }
        LegendOverlayStyle::setDefaultPreset({});
        {
            LegendScene scene(QSize(800, 700));
            LegendOverlay fresh(scene.canvas.get());
            QCOMPARE(fresh.style()->columnCount(), 1);
        }
    }

    /** @brief A new legend has the Card look: a horizontal bar in a white card, its title with
     *  the units above it, its two end values below it; a screen reader reads the same. The
     *  dialog's Presets menu switches to Classic and back, each as one undo step. */
    void cardIsTheDefaultAndClassicIsOneClickAway()
    {
        LegendOverlayStyle::setDefaultPreset({});
        LegendScene scene(QSize(900, 900));
        GISVectorLayer depth(dataFile(QStringLiteral("legend_points.geojson")));
        depth.setName(QStringLiteral("2D results"));
        depth.setRenderer(std::make_unique<TracerRenderer>());
        scene.canvas->addLayer(&depth, false);
        const auto release = qScopeGuard(
            [&] { scene.canvas->takeLayer(scene.canvas->layers().indexOf(&depth), false); });
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        QUndoStack *stack = scene.canvas->undoStack();
        const auto bar = [&] {
            const auto entries =
                openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style);
            const auto layout = OpenSWMM::Render::LegendLayout::compute(entries, *style);
            for (const auto &box : layout.boxes)
                if (!box.barRect.isEmpty())
                    return box;
            return OpenSWMM::Render::LegendLayoutResult::Box{};
        };
        const auto texts = [&] {
            QStringList out = bar().lines;
            for (const auto &[rect, text] : bar().tickLabels)
                out.append(text);
            return out;
        };

        QCOMPARE(texts(), (QStringList{QStringLiteral("Tracer, mg/L"), QStringLiteral("0.5"),
                                       QStringLiteral("25 and above")}));
        QCOMPARE(bar().barRect.size(), QSizeF(240, 12));
        QVERIFY(legend.summaryText().contains(
            QStringLiteral("2D results: Tracer, mg/L: 0.5 to 25 and above")));
        const QImage card = drawn(&legend);
        saveLook(QStringLiteral("card"), card);
        // The card is white (nearly opaque) and the bar runs from the low to the high color.
        const QPoint origin = bar().barRect.topLeft().toPoint();
        QVERIFY(near(card.pixelColor(origin + QPoint(3, 6)), QColor("#ffd24a"), 12));
        QVERIFY(near(card.pixelColor(origin + QPoint(236, 6)), QColor("#b00032"), 12));
        QCOMPARE(card.pixelColor(7, 20).alpha(), 237);

        openswmmvis::ui::LegendPropertiesDialog dialog(style, nullptr, scene.canvas.get());
        auto *menu = dialog.findChild<QToolButton *>(QStringLiteral("presets"))->menu();
        auto *toCard = dialog.findChild<QAction *>(QStringLiteral("lookCard"));
        auto *toClassic = dialog.findChild<QAction *>(QStringLiteral("lookClassic"));
        QVERIFY(menu && toCard && toClassic);
        emit menu->aboutToShow();
        QVERIFY(toCard->isChecked() && !toClassic->isChecked());
        QCoreApplication::processEvents();
        const QJsonObject start = style->toJson();
        const int steps = stack->index();
        toClassic->trigger();
        QCoreApplication::processEvents();
        QCOMPARE(stack->index(), steps + 1);
        QVERIFY(bar().barVertical);
        QCOMPARE(texts(),
                 (QStringList{QStringLiteral("0.5 [MG/L]"), QStringLiteral("6.625 [MG/L]"),
                              QStringLiteral("12.75 [MG/L]"), QStringLiteral("18.88 [MG/L]"),
                              QStringLiteral("25 [MG/L]")}));
        saveLook(QStringLiteral("classic"), drawn(&legend));
        emit menu->aboutToShow();
        QVERIFY(!toCard->isChecked() && toClassic->isChecked());
        stack->undo();
        QCOMPARE(style->toJson(), start);
        toClassic->trigger();
        toCard->trigger();
        QCOMPARE(style->toJson(), start);

        // One layer keeps a vertical bar with evenly spaced values; also after a save and reopen.
        LegendItemTree tree = style->itemTree();
        LegendNode &own = tree.ensureLayerNode(LegendOverlayStyle::itemKey(&depth, {}));
        own.rampSettings.orientation = 0;
        own.rampSettings.length = 120;
        own.rampSettings.valueLabels = 1;
        style->setItemTree(tree);
        const QJsonObject saved = style->toJson();
        style->setItemTree({});
        QVERIFY(!bar().barVertical);
        style->fromJson(saved);
        QVERIFY(bar().barVertical);
        QCOMPARE(bar().tickLabels.size(), 5);
        QCOMPARE(bar().lines, QStringList{QStringLiteral("Tracer, mg/L")});
        QCOMPARE(bar().tickLabels.first().second, QStringLiteral("0.5"));
        saveLook(QStringLiteral("card_one_vertical_layer"), drawn(&legend));

        // Narrower than the bar: the bar gets shorter, nothing is cut off.
        style->setItemTree({});
        style->setExplicitWidth(180);
        QCOMPARE(bar().barRect.width(), 180.0 - 2 * 14);
        saveLook(QStringLiteral("card_narrow"), drawn(&legend));
    }

    /** @brief The Properties panel shows the legend's settings in groups, and edits there write
     *  the legend. */
    void propertiesPanelGroupsTheLegend()
    {
        PropertiesPanel panel;
        panel.resize(420, 800);
        panel.show();
        LegendOverlayStyle style;
        panel.showStyleObject(&style, QStringLiteral("Legend"));
        auto *tree = panel.findChild<QTreeView *>();
        QAbstractItemModel *model = tree->model();
        QStringList groups;
        for (int r = 0; r < model->rowCount(); ++r)
            groups.append(model->index(r, 0).data().toString());
        for (const char *g : {"Title", "Columns", "Size", "Text", "Symbols", "Spacing", "Content",
                              "Color ramps", "General", "Margins", "Frame", "Background", "Shadow"})
            QVERIFY2(groups.contains(QString::fromLatin1(g)),
                     qPrintable(QString::fromLatin1(g) + QStringLiteral(" in ") +
                                groups.join(QStringLiteral(", "))));
        QModelIndex columns;
        for (int r = 0; r < model->rowCount() && !columns.isValid(); ++r) {
            const QModelIndex group = model->index(r, 0);
            for (int c = 0; c < model->rowCount(group); ++c)
                if (model->index(c, 0, group).data().toString() ==
                    QStringLiteral("Columns — Count"))
                    columns = model->index(c, 0, group);
        }
        QVERIFY(columns.isValid());
        QVERIFY(model->setData(columns.siblingAtColumn(1), 3, Qt::EditRole));
        QCOMPARE(style.columnCount(), 3);
        m_images.append({QStringLiteral("properties_panel"), panel.grab().toImage()});
    }

    /** @brief Feature counts follow each label; "only items in the map view" lists the rows with
     *  features in the view (a layer with none is left out, a layer that cannot count stays);
     *  drawing the legend never counts. */
    void onlyItemsInTheMapViewAndFeatureCounts()
    {
        LegendScene scene(QSize(800, 700));
        GISVectorLayer depth(dataFile(QStringLiteral("legend_points.geojson")));
        depth.setName(QStringLiteral("Depth"));
        depth.setRenderer(std::make_unique<RampRenderer>()); // cannot count
        scene.canvas->addLayer(&depth, false);
        const auto release = qScopeGuard(
            [&] { scene.canvas->takeLayer(scene.canvas->layers().indexOf(&depth), false); });
        // Views in map coordinates, from the points' extent: A (0,0) and (1,0), B (10,10) and
        // C (20,0) in degrees; the map may be in another CRS.
        const MapExtent all = scene.canvas->layerExtentInCanvasCRS(scene.kinds.get());
        const double w = all.xMax() - all.xMin();
        const double h = all.yMax() - all.yMin();
        QVERIFY(w > 0 && h > 0);
        const auto view = [&](double fx0, double fy0, double fx1, double fy1) {
            return MapExtent(all.xMin() + fx0 * w, all.yMin() + fy0 * h, all.xMin() + fx1 * w,
                             all.yMin() + fy1 * h);
        };
        scene.canvas->setExtent(view(-0.2, -0.2, 1.2, 1.2), false); // every point
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        const auto lines = [&] {
            return lineLabels(
                openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style));
        };
        Q_UNUSED(lines);

        int refreshes = legend.countRefreshes();
        style->setShowFeatureCounts(true);
        QTRY_VERIFY(legend.countRefreshes() > refreshes);
        QString text = legend.summaryText();
        QVERIFY2(text.contains(QStringLiteral("All points [4]")), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("Kind A (fill) [2]")), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("Kind B (large marker) [1]")), qPrintable(text));
        // Binned as the map draws them: 0.1 | 0.2 | 0.5 | 0.9.
        QVERIFY2(text.contains(QStringLiteral("0 – 0.2 [1]")), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("0.2 – 0.4 [1]")), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("0.6 – 0.8 [0]")), qPrintable(text));
        m_images.append({QStringLiteral("feature_counts"), drawn(&legend)});

        // Only the rows seen in the view: near the two A points.
        style->setShowFeatureCounts(false);
        style->setFilterByMapExtent(true);
        scene.canvas->setExtent(view(-0.05, -0.1, 0.1, 0.1), false);
        refreshes = legend.countRefreshes();
        QTRY_VERIFY(legend.countRefreshes() > refreshes);
        text = legend.summaryText();
        QVERIFY2(text.contains(QStringLiteral("Kind A (fill)")), qPrintable(text));
        QVERIFY2(!text.contains(QStringLiteral("Kind B")), qPrintable(text));
        QVERIFY2(!text.contains(QStringLiteral("Kind C")), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("0 – 0.2")), qPrintable(text));
        QVERIFY2(!text.contains(QStringLiteral("0.8 – 1")), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("Depth")), qPrintable(text)); // cannot count: listed
        m_images.append({QStringLiteral("only_in_view"), drawn(&legend)});

        // Near the B point.
        scene.canvas->setExtent(view(0.45, 0.9, 0.55, 1.1), false);
        refreshes = legend.countRefreshes();
        QTRY_VERIFY(legend.countRefreshes() > refreshes);
        text = legend.summaryText();
        QVERIFY2(text.contains(QStringLiteral("Kind B")), qPrintable(text));
        QVERIFY2(!text.contains(QStringLiteral("Kind A")), qPrintable(text));

        // Nowhere near a point: the counting layers are left out, the other stays.
        scene.canvas->setExtent(view(3.0, 3.0, 3.1, 3.1), false);
        refreshes = legend.countRefreshes();
        QTRY_VERIFY(legend.countRefreshes() > refreshes);
        text = legend.summaryText();
        QVERIFY2(!text.contains(QStringLiteral("Point kinds")), qPrintable(text));
        QVERIFY2(!text.contains(QStringLiteral("Single layer")), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("Depth")), qPrintable(text));

        // Drawing does not count.
        QTest::qWait(400);
        refreshes = legend.countRefreshes();
        for (int i = 0; i < 5; ++i)
            drawn(&legend);
        QCOMPARE(legend.countRefreshes(), refreshes);
    }

    /** @brief A layer's own color bar, text and count settings apply to that layer alone; the
     *  others follow the legend. */
    void layersHaveTheirOwnBarTextAndCounts()
    {
        using openswmmvis::map::LegendContent::buildEntries;
        LegendScene scene(QSize(900, 1300));
        GISVectorLayer depth(dataFile(QStringLiteral("legend_points.geojson")));
        depth.setName(QStringLiteral("Depth"));
        depth.setRenderer(std::make_unique<RampRenderer>());
        GISVectorLayer depth2(dataFile(QStringLiteral("legend_points.geojson")));
        depth2.setName(QStringLiteral("Depth 2"));
        depth2.setRenderer(std::make_unique<RampRenderer>());
        scene.canvas->addLayer(&depth, false);
        scene.canvas->addLayer(&depth2, false);
        const auto release = qScopeGuard([&] {
            scene.canvas->takeLayer(scene.canvas->layers().indexOf(&depth2), false);
            scene.canvas->takeLayer(scene.canvas->layers().indexOf(&depth), false);
        });
        const MapExtent all = scene.canvas->layerExtentInCanvasCRS(scene.kinds.get());
        const double w = all.xMax() - all.xMin();
        const double h = all.yMax() - all.yMin();
        const auto view = [&](double fx0, double fy0, double fx1, double fy1) {
            return MapExtent(all.xMin() + fx0 * w, all.yMin() + fy0 * h, all.xMin() + fx1 * w,
                             all.yMin() + fy1 * h);
        };
        scene.canvas->setExtent(view(-0.2, -0.2, 1.2, 1.2), false);
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        const auto pixels = [](const QImage &image, const std::function<bool(QColor)> &match) {
            int n = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    n += match(image.pixelColor(x, y)) ? 1 : 0;
            return n;
        };
        const auto green = [](QColor c) {
            return c.green() > 230 && c.red() < 40 && c.blue() < 40;
        };
        const auto blue = [](QColor c) { return c.blue() > 240 && c.red() < 15 && c.green() < 15; };
        const QImage before = drawn(&legend);
        QCOMPARE(pixels(before, green), 0);
        QCOMPARE(pixels(before, blue), 0);

        LegendItemTree tree = style->itemTree();
        {
            LegendNode &d = tree.ensureLayerNode(LegendOverlayStyle::itemKey(&depth, {}));
            d.rampSettings.orientation = 1;
            d.rampSettings.length = 200;
            d.rampSettings.tickCount = 3;
        }
        QFont big = style->itemFont();
        big.setPointSizeF(24);
        {
            LegendNode &k =
                tree.ensureLayerNode(LegendOverlayStyle::itemKey(scene.kinds.get(), {}));
            k.itemFont = big;
            k.itemColor = QColor(0, 255, 0);
            k.headingColor = QColor(0, 0, 255);
        }
        tree.ensureLayerNode(LegendOverlayStyle::itemKey(scene.single.get(), {})).featureCounts = 1;
        int refreshes = legend.countRefreshes();
        style->setItemTree(tree);

        // Color bars: Depth's own; Depth 2 the legend's.
        const auto entries = buildEntries(scene.canvas.get(), style);
        const auto layout = OpenSWMM::Render::LegendLayout::compute(entries, *style);
        const OpenSWMM::Render::LegendLayoutResult::Box *own = nullptr;
        const OpenSWMM::Render::LegendLayoutResult::Box *shared = nullptr;
        for (const auto &box : layout.boxes)
            if (box.entryIndex >= 0 && entries[box.entryIndex].kind == LegendEntry::Kind::RampBar)
                (entries[box.entryIndex].layer == &depth ? own : shared) = &box;
        QVERIFY(own && shared);
        QVERIFY(!own->barVertical);
        QCOMPARE(own->barRect.width(), 200.0);
        QCOMPARE(own->tickLabels.size(), 3);
        QVERIFY(shared->barVertical);
        QCOMPARE(shared->barRect.height(), qreal(style->rampLength()));
        QCOMPARE(int(shared->tickLabels.size()), style->rampTickCount());

        // Text: the kinds layer's rows are tall and green, its heading blue; others unchanged.
        const QFontMetrics bigFm(big);
        int kindsRows = 0;
        for (const auto &box : layout.boxes) {
            if (box.entryIndex < 0 || entries[box.entryIndex].kind != LegendEntry::Kind::Symbol)
                continue;
            const LegendEntry &e = entries[box.entryIndex];
            if (e.layer == scene.kinds.get()) {
                ++kindsRows;
                QVERIFY(box.rect.height() >= bigFm.height());
            } else if (e.layer == scene.single.get()) {
                QVERIFY(box.rect.height() < bigFm.height());
            }
        }
        QCOMPARE(kindsRows, 3);
        const QImage after = drawn(&legend);
        QVERIFY2(pixels(after, green) > 20, "the kinds rows are drawn in their own color");
        QVERIFY2(pixels(after, blue) > 5, "the kinds heading is drawn in its own color");
        m_images.append({QStringLiteral("layer_own_settings"), after});

        // Counts: only the single layer shows them.
        QTRY_VERIFY(legend.countRefreshes() > refreshes);
        QString text = legend.summaryText();
        QVERIFY2(text.contains(QStringLiteral("All points [4]")), qPrintable(text));
        QVERIFY2(!text.contains(QStringLiteral("Kind A (fill) [")), qPrintable(text));
        // Only the kinds layer lists just the rows in the map view.
        tree = style->itemTree();
        tree.ensureLayerNode(LegendOverlayStyle::itemKey(scene.kinds.get(), {})).mapExtentFilter =
            1;
        style->setItemTree(tree);
        scene.canvas->setExtent(view(-0.05, -0.1, 0.1, 0.1), false); // near the A points
        refreshes = legend.countRefreshes();
        QTRY_VERIFY(legend.countRefreshes() > refreshes);
        text = legend.summaryText();
        QVERIFY2(text.contains(QStringLiteral("Kind A (fill)")), qPrintable(text));
        QVERIFY2(!text.contains(QStringLiteral("Kind B")), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("0.8 – 1")), qPrintable(text)); // follows the legend
    }

    /** @brief The Color bar, Text and Counts tabs edit the selected layer's node. */
    void layerTabsEditTheNode()
    {
        LegendScene scene(QSize(800, 700));
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        openswmmvis::ui::LegendPropertiesDialog dialog(style, nullptr, scene.canvas.get());
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto *model = dialog.itemsModel();
        auto *view = dialog.findChild<QTreeView *>(QStringLiteral("legendItemsTree"));
        for (int r = 0; r < model->rowCount(); ++r)
            if (model->index(r, 0).data().toString() == QStringLiteral("Point kinds"))
                view->setCurrentIndex(model->index(r, 0));
        const QString key = LegendOverlayStyle::itemKey(scene.kinds.get(), {});
        const auto node = [&] { return style->itemTree().layerNode(key); };
        const auto pick = [&](const char *name, int value) {
            auto *box = dialog.findChild<QComboBox *>(QString::fromLatin1(name));
            QVERIFY2(box, name);
            box->setCurrentIndex(box->findData(value));
        };

        pick("nodeRampOrientation", 1);
        dialog.findChild<QSpinBox *>(QStringLiteral("nodeRampLength"))->setValue(180);
        pick("nodeRampEndCaps", 0);
        QVERIFY(node());
        QCOMPARE(node()->rampSettings.orientation, 1);
        QCOMPARE(node()->rampSettings.length, 180);
        QCOMPARE(node()->rampSettings.endCaps, 0);
        pick("nodeRampValueLabels", 1);
        QCOMPARE(node()->rampSettings.valueLabels, 1);

        auto *own = dialog.findChild<QCheckBox *>(QStringLiteral("nodeItem.own"));
        auto *size = dialog.findChild<QDoubleSpinBox *>(QStringLiteral("nodeItem.size"));
        QVERIFY(own && size);
        QVERIFY(!size->isEnabled());
        own->setChecked(true);
        QVERIFY(node()->itemFont.has_value());
        QTRY_VERIFY(size->isEnabled());
        size->setValue(18);
        QCOMPARE(node()->itemFont->pointSizeF(), 18.0);
        QVERIFY(node()->itemColor.isValid());

        pick("nodeCounts", 1);
        pick("nodeExtentFilter", 0);
        QCOMPARE(node()->featureCounts, 1);
        QCOMPARE(node()->mapExtentFilter, 0);
        auto *tabs = dialog.findChild<QTabWidget *>(QStringLiteral("nodeTabs"));
        for (int t = 2; t < tabs->count(); ++t) {
            tabs->setCurrentIndex(t);
            m_images.append({QStringLiteral("dialog_items_%1").arg(t), dialog.grab().toImage()});
        }
        // Back to the legend's: unchecking "Own" drops the font and color.
        own->setChecked(false);
        QVERIFY(!node()->itemFont.has_value());
        QVERIFY(!node()->itemColor.isValid());
    }

    /** @brief Clicking a layer's check box in the Items tab takes the whole layer (heading and
     *  rows) out of the legend while the map still draws it, also while the layer keeps
     *  repainting (an animated layer). */
    void clickingALayerCheckBoxHidesTheWholeLayer()
    {
        LegendScene scene(QSize(800, 700));
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        openswmmvis::ui::LegendPropertiesDialog dialog(style, nullptr, scene.canvas.get());
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto *model = dialog.itemsModel();
        auto *view = dialog.findChild<QTreeView *>(QStringLiteral("legendItemsTree"));
        const auto rowOf = [&](const QString &label) {
            for (int r = 0; r < model->rowCount(); ++r)
                if (model->index(r, 0).data().toString() == label)
                    return model->index(r, 0);
            return QModelIndex();
        };
        // The check box of a row, as the view's style places it.
        const auto checkBoxAt = [&](const QModelIndex &index) {
            QStyleOptionViewItem option;
            option.initFrom(view);
            option.rect = view->visualRect(index);
            option.features |= QStyleOptionViewItem::HasCheckIndicator;
            return view->style()
                ->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &option, view)
                .center();
        };
        const auto lines = [&] {
            return lineLabels(
                openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style));
        };
        const auto click = [&](const QString &label) {
            const QModelIndex index = rowOf(label);
            QVERIFY(index.isValid());
            QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, checkBoxAt(index));
        };

        QVERIFY(lines().contains(QStringLiteral("#Point kinds")));
        click(QStringLiteral("Point kinds"));
        QTRY_COMPARE(rowOf(QStringLiteral("Point kinds")).data(Qt::CheckStateRole).toInt(),
                     int(Qt::Unchecked));
        QStringList now = lines();
        QVERIFY2(!now.contains(QStringLiteral("#Point kinds")), qPrintable(now.join('|')));
        QVERIFY(!now.contains(QStringLiteral("Kind A (fill)")));
        QVERIFY(scene.kinds->isVisible()); // still on the map
        click(QStringLiteral("Point kinds"));
        QTRY_VERIFY(lines().contains(QStringLiteral("#Point kinds")));

        // An animated layer repaints all the time; the click still lands.
        QTimer repaint;
        connect(&repaint, &QTimer::timeout, scene.values.get(),
                [&] { emit scene.values->repaintRequested(); });
        repaint.start(5);
        QTest::qWait(50);
        QTest::mousePress(view->viewport(), Qt::LeftButton, {},
                          checkBoxAt(rowOf(QStringLiteral("Graduated values"))));
        QTest::qWait(30); // a repaint lands between press and release
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, {},
                            checkBoxAt(rowOf(QStringLiteral("Graduated values"))));
        QTRY_VERIFY(!lines().contains(QStringLiteral("#Graduated values")));
        repaint.stop();
    }

    /** @brief The Legend dock's layer rows have a check box that takes the whole layer out of
     *  the legend (the map still draws it), and its sub-heading rows one that takes their section
     *  out; a layer that only repaints does not reset the dock. */
    void legendDockTurnsWholeLayersAndHeadingsOff()
    {
        LegendScene scene(QSize(800, 700));
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        openswmmvis::ui::LegendLayerTreeModel dock(scene.canvas.get());
        dock.setOverlayStyle(style);
        const auto layerRow = [&](const QString &name) {
            for (int r = 0; r < dock.rowCount(); ++r)
                if (dock.index(r, 0).data().toString() == name)
                    return dock.index(r, 0);
            return QModelIndex();
        };
        const auto lines = [&] {
            return lineLabels(
                openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style));
        };

        // A whole layer.
        QModelIndex kinds = layerRow(QStringLiteral("Point kinds"));
        QVERIFY(dock.flags(kinds) & Qt::ItemIsUserCheckable);
        QCOMPARE(kinds.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        QVERIFY(dock.setData(kinds, Qt::Unchecked, Qt::CheckStateRole));
        QStringList now = lines();
        QVERIFY(!now.contains(QStringLiteral("#Point kinds")));
        QVERIFY(!now.contains(QStringLiteral("Kind A (fill)")));
        QVERIFY(now.contains(QStringLiteral("#Single layer")));
        QVERIFY(scene.kinds->isVisible()); // still on the map
        kinds = layerRow(QStringLiteral("Point kinds"));
        QCOMPARE(kinds.data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        QVERIFY(dock.setData(kinds, Qt::Checked, Qt::CheckStateRole));
        QVERIFY(lines().contains(QStringLiteral("#Point kinds")));

        // A sub-heading: its section goes with it, and its rows gray out in the dock.
        const QModelIndex sections = layerRow(QStringLiteral("Sectioned"));
        const QModelIndex heading = dock.index(0, 0, sections);
        QVERIFY(dock.flags(heading) & Qt::ItemIsUserCheckable);
        QVERIFY(dock.setData(heading, Qt::Unchecked, Qt::CheckStateRole));
        now = lines();
        QVERIFY(!now.contains(QStringLiteral("First")));
        QVERIFY(!now.contains(QStringLiteral("Second")));
        const QModelIndex headingNow = dock.index(0, 0, layerRow(QStringLiteral("Sectioned")));
        QCOMPARE(dock.rowCount(headingNow), 2); // the section's rows are under the heading
        QVERIFY(dock.index(0, 0, headingNow).data(Qt::ForegroundRole).isValid());

        // Repaints that change nothing leave the dock alone.
        QSignalSpy resets(&dock, &QAbstractItemModel::modelAboutToBeReset);
        for (int i = 0; i < 5; ++i)
            emit scene.values->repaintRequested();
        QCoreApplication::processEvents();
        QCOMPARE(resets.count(), 0);
    }

    /** @brief Both legend tree views list a layer's sublayers (and SWMM element types) under it,
     *  each over its rows, with a check box that shows or hides all of them (partly checked
     *  when some are hidden); single rows stay under the layer. */
    void sublayersAreTreeNodesWithCheckBoxes()
    {
        LegendScene scene(QSize(800, 900));
        GISVectorLayer parts(dataFile(QStringLiteral("legend_points.geojson")));
        parts.setName(QStringLiteral("Parts"));
        parts.setRenderer(std::make_unique<SublayerRenderer>());
        scene.canvas->addLayer(&parts, false);
        const auto release = qScopeGuard(
            [&] { scene.canvas->takeLayer(scene.canvas->layers().indexOf(&parts), false); });
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        const auto lines = [&] {
            return lineLabels(
                openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style));
        };
        openswmmvis::ui::LegendItemTreeModel items(scene.canvas.get(), style);
        openswmmvis::ui::LegendLayerTreeModel dock(scene.canvas.get());
        dock.setOverlayStyle(style);
        const auto layerIn = [](const QAbstractItemModel &m) {
            for (int r = 0; r < m.rowCount(); ++r)
                if (m.index(r, 0).data().toString() == QStringLiteral("Parts"))
                    return m.index(r, 0);
            return QModelIndex();
        };
        const auto shape = [](const QAbstractItemModel &m, const QModelIndex &layer) {
            QStringList out;
            for (int r = 0; r < m.rowCount(layer); ++r) {
                const QModelIndex e = m.index(r, 0, layer);
                QString text = e.data().toString();
                if (m.rowCount(e) > 0) {
                    QStringList kids;
                    for (int k = 0; k < m.rowCount(e); ++k)
                        kids.append(m.index(k, 0, e).data().toString());
                    text += QStringLiteral(" {") + kids.join(QStringLiteral(", ")) + '}';
                }
                out.append(text);
            }
            return out;
        };
        const QStringList expected{QStringLiteral("fill {a1, a2}"), QStringLiteral("lone"),
                                   QStringLiteral("Conduits {Conduits / 0 – 5, Conduits / 5 – 10}"),
                                   QStringLiteral("plain")};
        QCOMPARE(shape(items, layerIn(items)), expected);
        QCOMPARE(shape(dock, layerIn(dock)), expected);
        QVERIFY(items.isSublayer(items.index(0, 0, layerIn(items))));

        // The sublayer's check box: all its rows out, then back in.
        QVERIFY(items.setData(items.index(0, 0, layerIn(items)), Qt::Unchecked, Qt::CheckStateRole));
        QStringList now = lines();
        QVERIFY(!now.contains(QStringLiteral("a1")) && !now.contains(QStringLiteral("a2")));
        QVERIFY(now.contains(QStringLiteral("lone")));
        QTRY_COMPARE(items.index(0, 0, layerIn(items)).data(Qt::CheckStateRole).toInt(),
                     int(Qt::Unchecked));
        QTRY_COMPARE(dock.index(0, 0, layerIn(dock)).data(Qt::CheckStateRole).toInt(),
                     int(Qt::Unchecked));
        QVERIFY(dock.setData(dock.index(0, 0, layerIn(dock)), Qt::Checked, Qt::CheckStateRole));
        QVERIFY(lines().contains(QStringLiteral("a1")));
        // One element-type row hidden: the element type is partly checked.
        const QModelIndex conduits = dock.index(2, 0, layerIn(dock));
        QVERIFY(dock.setData(dock.index(1, 0, conduits), Qt::Unchecked, Qt::CheckStateRole));
        QCOMPARE(dock.index(2, 0, layerIn(dock)).data(Qt::CheckStateRole).toInt(),
                 int(Qt::PartiallyChecked));
        QTRY_COMPARE(items.index(2, 0, layerIn(items)).data(Qt::CheckStateRole).toInt(),
                     int(Qt::PartiallyChecked));
        QVERIFY(!lines().contains(QStringLiteral("Conduits / 5 – 10")));
        // Its rows can be reordered among themselves once the order is the user's.
        style->setAutoUpdate(false);
        style->setItemTree(openswmmvis::map::LegendContent::currentTree(scene.canvas.get(), style));
        QTRY_VERIFY(items.isManual());
        const QModelIndex fill = items.index(0, 0, layerIn(items));
        QVERIFY(items.moveBy(items.index(1, 0, fill), -1));
        QTRY_COMPARE(shape(items, layerIn(items)).first(), QStringLiteral("fill {a2, a1}"));
        QVERIFY(items.moveBy(items.index(3, 0, layerIn(items)), -2)); // "plain" up two places
        QTRY_COMPARE(shape(items, layerIn(items)).at(1), QStringLiteral("plain"));
        QCOMPARE(shape(items, layerIn(items)).first(), QStringLiteral("fill {a2, a1}"));
    }

    /** @brief A mesh attribute row added at run time shows in the legend dock and the overlay at
     *  once, its own style edits follow, and removing it drops its rows: the model subscribes
     *  the rows a host adds (childrenChanged) and each row's invalidated(). */
    void legendFollowsAddedMeshRow()
    {
        LegendScene scene(QSize(800, 900));
        SWMM2DMeshLayer mesh(stripMesh(), QStringLiteral("rows.2dm"));
        mesh.setName(QStringLiteral("Mesh"));
        scene.canvas->addLayer(&mesh, false);
        const auto release = qScopeGuard(
            [&] { scene.canvas->takeLayer(scene.canvas->layers().indexOf(&mesh), false); });
        LegendOverlay legend(scene.canvas.get());
        LegendOverlayStyle *style = legend.style();
        openswmmvis::ui::LegendLayerTreeModel dock(scene.canvas.get());
        dock.setOverlayStyle(style);
        const auto lines = [&] {
            return lineLabels(
                openswmmvis::map::LegendContent::buildEntries(scene.canvas.get(), style));
        };
        const auto layerIn = [&] {
            for (int r = 0; r < dock.rowCount(); ++r)
                if (dock.index(r, 0).data().toString() == QStringLiteral("Mesh"))
                    return dock.index(r, 0);
            return QModelIndex();
        };
        // The Tag row's entry: its categories grouped under the row's name.
        const auto tagEntry = [&] {
            const QModelIndex layer = layerIn();
            for (int r = 0; r < dock.rowCount(layer); ++r)
                if (const QModelIndex e = dock.index(r, 0, layer);
                    e.data().toString() == QStringLiteral("Tag"))
                    return e;
            return QModelIndex();
        };
        const auto children = [&](const QModelIndex &entry) {
            QStringList out;
            for (int r = 0; r < dock.rowCount(entry); ++r)
                out << dock.index(r, 0, entry).data().toString();
            return out;
        };
        QVERIFY(layerIn().isValid());
        QVERIFY(!tagEntry().isValid());
        QVERIFY(!lines().contains(QStringLiteral("PAD")));

        auto *row = mesh.addCellSublayer("tag");
        QVERIFY(row);
        const QString id = row->id();
        QTRY_VERIFY(tagEntry().isValid());
        QTRY_COMPARE(children(tagEntry()), (QStringList{"LAWN", "PAD"}));
        QVERIFY(lines().contains(QStringLiteral("PAD")));

        // The new row's own edit (invalidated(), no layer repaint) reaches the dock.
        row->fillStyle()->setCategoryLabel(1, QStringLiteral("Pavement"));
        QTRY_COMPARE(children(tagEntry()), (QStringList{"LAWN", "Pavement"}));
        QVERIFY(lines().contains(QStringLiteral("Pavement")));

        QVERIFY(mesh.removeMeshSublayer(id));
        QTRY_VERIFY(!tagEntry().isValid());
        QVERIFY(!lines().contains(QStringLiteral("Pavement")));
    }

    /** @brief Hidden layers and hidden rows leave no space. */
    void hiddenLayersAndRowsLeaveNoSpace()
    {
        LegendScene scene(QSize(800, 700));
        LegendOverlay legend(scene.canvas.get());
        scene.values->setVisible(false);
        legend.style()->setItemVisible(LegendOverlayStyle::itemKey(scene.kinds.get(), {}),
                                       QStringLiteral("1"), false);
        // The measure above does not apply row overrides; take the hidden 22 px marker row
        // out of its height.
        const Legacy expected = legacyLayout(*scene.canvas, *legend.style());
        const QFontMetrics fm(legend.style()->itemFont());
        const int hiddenRowH = std::max(fm.height(), 22) + legend.style()->rowSpacing();
        QCOMPARE(legend.height(), expected.box.height() - hiddenRowH);
        m_images.append({QStringLiteral("legacy_hidden"), drawn(&legend)});
    }
};

QTEST_MAIN(TestLegendOverlay)
#include "test_legendoverlay.moc"
