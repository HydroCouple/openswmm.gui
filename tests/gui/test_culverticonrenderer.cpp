/**
 * @file      test_culverticonrenderer.cpp
 * @brief     The culvert inlet drawings: each view shows what the code's HDS-5 description says
 *            (flare and skew angles, how the barrel ends, its edge), every code paints a tile in
 *            light and dark palettes, and different inlets paint different tiles.
 *
 * Workplan: workplans/CULVERT_CODE_EDITOR_2026-12-06.md
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QtTest>

#include "ui/properties/culvertcodes.h"
#include "ui/sectionview/culverticonrenderer.h"

#include <QPainter>

#include <cmath>
#include <map>
#include <tuple>

using namespace openswmmvis::sectionview;

namespace
{
QPalette lightPalette()
{
    QPalette p;
    p.setColor(QPalette::Window, QColor(0xf4, 0xf6, 0xf9));
    p.setColor(QPalette::Base, Qt::white);
    p.setColor(QPalette::WindowText, QColor(0x1b, 0x24, 0x30));
    p.setColor(QPalette::Text, QColor(0x1b, 0x24, 0x30));
    p.setColor(QPalette::Mid, QColor(0x9a, 0xa4, 0xb1));
    p.setColor(QPalette::Accent, QColor(0x0a, 0x66, 0xc2));
    p.setColor(QPalette::Highlight, QColor(0xcf, 0xe2, 0xf6));
    return p;
}

QPalette darkPalette()
{
    QPalette p;
    p.setColor(QPalette::Window, QColor(0x1e, 0x22, 0x28));
    p.setColor(QPalette::Base, QColor(0x15, 0x18, 0x1c));
    p.setColor(QPalette::WindowText, QColor(0xe6, 0xe9, 0xef));
    p.setColor(QPalette::Text, QColor(0xe6, 0xe9, 0xef));
    p.setColor(QPalette::Mid, QColor(0x5c, 0x64, 0x70));
    p.setColor(QPalette::Accent, QColor(0x5a, 0xa9, 0xff));
    p.setColor(QPalette::Highlight, QColor(0x23, 0x3a, 0x55));
    return p;
}

/*! Angle of @p line in degrees, counterclockwise from +x, with y up. */
double angleOf(const QLineF &line)
{
    return std::atan2(line.dy(), line.dx()) * 180.0 / M_PI;
}

/*! Everything that changes a drawing; codes equal in all of it may share one. */
using InletKey =
    std::tuple<int, int, int, int, double, int, double, double, double, double, bool, bool, bool>;
InletKey keyOf(const CulvertInletInfo &i)
{
    return {int(i.barrel), int(i.material),   int(i.end),   int(i.edge),   i.edgeAngleDeg,
            int(i.flare),  i.flareFromDeg,    i.flareToDeg, i.skewFromDeg, i.skewToDeg,
            i.topBevel,    i.offsetWingwalls, i.roughThroat};
}

QImage tile(int code, const QPalette &palette)
{
    return culvertCodeIcon(code, QSize(112, 84), palette).pixmap(QSize(112, 84), 2.0).toImage();
}

int opaquePixels(const QImage &image)
{
    int n = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            n += qAlpha(image.pixel(x, y)) > 40 ? 1 : 0;
    return n;
}

/*! Pixels in @p area of @p image that differ clearly from @p background. */
int inkIn(const QImage &image, const QRectF &area, QColor background)
{
    int n = 0;
    const QRect r = area.toAlignedRect().intersected(image.rect());
    for (int y = r.top(); y <= r.bottom(); ++y)
        for (int x = r.left(); x <= r.right(); ++x) {
            const QColor c = QColor::fromRgb(image.pixel(x, y));
            n += (qAbs(c.red() - background.red()) + qAbs(c.green() - background.green()) +
                  qAbs(c.blue() - background.blue())) > 60
                     ? 1
                     : 0;
        }
    return n;
}

QString outputDir()
{
    return qEnvironmentVariable("SWMMVIS_CULVERT_TILE_OUTPUT");
}
} // namespace

class TestCulvertIconRenderer : public QObject
{
    Q_OBJECT

private slots:
    /*! Plan for wingwalls, skewed headwalls and tapered inlets seen from above; section for the
     *  rest, slope-tapered included (its depression is in the section). */
    void tileViewTellsVariantsApart()
    {
        for (const CulvertInletInfo &inlet : culvertInlets()) {
            const bool plan = inlet.end == CulvertEnd::FlaredWingwalls ||
                              inlet.end == CulvertEnd::SkewedHeadwall ||
                              inlet.end == CulvertEnd::SideTapered ||
                              inlet.end == CulvertEnd::TaperedThroat;
            QVERIFY2(culvertTileView(inlet) == (plan ? CulvertView::Plan : CulvertView::Section),
                     qPrintable(QString::number(inlet.code)));
        }
    }

    void planWingwallsFollowTheFlare_data()
    {
        QTest::addColumn<int>("code");
        for (int code : {9, 10, 11, 12, 13, 21, 22, 23, 24, 25, 26})
            QTest::newRow(qPrintable(QString::number(code))) << code;
    }

    /*! Two wingwalls, one each side, starting at the face and turned from the barrel's side walls
     *  by the flare (0 straight upstream, 90 in line with the headwall); a range or alternative
     *  also draws its other bound; offset wingwalls start clear of the barrel edge. */
    void planWingwallsFollowTheFlare()
    {
        QFETCH(int, code);
        const CulvertInletInfo *inlet = culvertInlet(code);
        QVERIFY(inlet);
        const CulvertPlanGeometry plan = culvertPlanGeometry(*inlet);
        const auto check = [&](const std::vector<QLineF> &walls, double flare, const char *which) {
            QVERIFY2(walls.size() == 2, which);
            for (const QLineF &wall : walls) {
                const double side = wall.p1().y() > 0 ? 1.0 : -1.0;
                QVERIFY2(qAbs(wall.p1().x()) < 0.35, which);
                // Mirror the right wall onto the left, then measure from straight upstream (180)
                // turning outward (toward smaller angles).
                const QLineF left(wall.p1().x(), side * wall.p1().y(), wall.p2().x(),
                                  side * wall.p2().y());
                const double turned = 180.0 - angleOf(left);
                QVERIFY2(qAbs(turned - flare) < 0.5,
                         qPrintable(QStringLiteral("%1 %2: %3 deg, want %4")
                                        .arg(code)
                                        .arg(which)
                                        .arg(turned)
                                        .arg(flare)));
                const double gap = qAbs(wall.p1().y()) - 0.5;
                if (inlet->offsetWingwalls)
                    QVERIFY2(gap > 0.05, qPrintable(QStringLiteral("%1: not offset").arg(code)));
                else
                    QVERIFY2(qAbs(gap) < 0.15, qPrintable(QStringLiteral("%1: offset").arg(code)));
            }
        };
        check(plan.walls, inlet->flareFromDeg, "walls");
        if (inlet->flare == CulvertFlare::Range || inlet->flare == CulvertFlare::Either)
            check(plan.altWalls, inlet->flareToDeg, "other bound");
        else
            QVERIFY(plan.altWalls.empty());
    }

    void planHeadwallFollowsTheSkew_data()
    {
        QTest::addColumn<int>("code");
        QTest::addColumn<double>("skew");
        QTest::newRow("1 square") << 1 << 0.0;
        QTest::newRow("14 square") << 14 << 0.0;
        QTest::newRow("17") << 17 << 45.0;
        QTest::newRow("18") << 18 << 30.0;
        QTest::newRow("19") << 19 << 15.0;
        QTest::newRow("20 range, drawn at its largest") << 20 << 45.0;
        QTest::newRow("23 skewed barrel") << 23 << 30.0;
    }

    /*! The headwall crosses the barrel at the skew angle (0: square across it). */
    void planHeadwallFollowsTheSkew()
    {
        QFETCH(int, code);
        QFETCH(double, skew);
        const CulvertInletInfo *inlet = culvertInlet(code);
        QVERIFY(inlet);
        const QLineF headwall = culvertPlanGeometry(*inlet).headwall;
        QVERIFY(!headwall.isNull());
        // Square across the barrel is along y (90 or -90); skew turns it from there.
        double fromSquare = qAbs(qAbs(angleOf(headwall)) - 90.0);
        QVERIFY2(qAbs(fromSquare - skew) < 0.5,
                 qPrintable(QStringLiteral("%1 deg, want %2").arg(fromSquare).arg(skew)));
    }

    /*! Projecting and mitered barrels have no headwall in plan. */
    void projectingAndMiteredHaveNoHeadwall()
    {
        for (int code : {3, 5, 6, 28, 29, 37, 38, 46, 47})
            QVERIFY2(culvertPlanGeometry(*culvertInlet(code)).headwall.isNull(),
                     qPrintable(QString::number(code)));
    }

    /*! The section shows how the barrel ends: flush with a headwall, sticking out past the fill
     *  slope, or cut to the slope; a slope-tapered inlet dips below the invert. */
    void sectionShowsHowTheBarrelEnds()
    {
        for (const CulvertInletInfo &inlet : culvertInlets()) {
            const CulvertSectionGeometry s = culvertSectionGeometry(inlet);
            const QString what = QString::number(inlet.code);
            QVERIFY2(!s.slope.isNull() && !s.crown.isNull() && !s.invert.isNull(),
                     qPrintable(what));
            QVERIFY2(s.slope.p2().y() > s.slope.p1().y(), qPrintable(what + ": slope not rising"));
            // Where the fill slope reaches crown height.
            const double t = (1.0 - s.slope.p1().y()) / (s.slope.p2().y() - s.slope.p1().y());
            const double slopeAtCrown = s.slope.p1().x() + t * s.slope.dx();
            switch (inlet.end) {
            case CulvertEnd::Projecting:
                QVERIFY2(s.wall.isEmpty(), qPrintable(what));
                QVERIFY2(s.crown.p1().x() < slopeAtCrown - 0.2,
                         qPrintable(what + ": does not project"));
                break;
            case CulvertEnd::Mitered: {
                QVERIFY2(s.wall.isEmpty(), qPrintable(what));
                const QLineF end(s.invert.p1(), s.crown.p1());
                QVERIFY2(qAbs(angleOf(end) - angleOf(s.slope)) < 1.0,
                         qPrintable(what + ": end not cut to the slope"));
                break;
            }
            case CulvertEnd::Headwall:
            case CulvertEnd::FlaredWingwalls:
            case CulvertEnd::SkewedHeadwall:
                QVERIFY2(!s.wall.isEmpty(), qPrintable(what + ": no headwall"));
                QVERIFY2(qAbs(s.crown.p1().x()) < 0.05, qPrintable(what + ": not flush"));
                break;
            default:
                break;
            }
            QVERIFY2(s.depression.isEmpty() == (inlet.end != CulvertEnd::SlopeTapered),
                     qPrintable(what + ": depression"));
            if (!s.depression.isEmpty())
                QVERIFY2(s.depression.boundingRect().top() < -0.05,
                         qPrintable(what + ": depression not below the invert"));
            const bool detailed =
                inlet.edge != CulvertEdge::Square && inlet.edge != CulvertEdge::ThinWall;
            QVERIFY2(s.edgeDetail.isEmpty() == !detailed, qPrintable(what + ": edge detail"));
        }
    }

    /*! A bevel is cut at its angle to the barrel axis (45 unless HDS-5 gives one). */
    void bevelsAreCutAtTheirAngle()
    {
        for (const CulvertInletInfo &inlet : culvertInlets()) {
            if (inlet.edge != CulvertEdge::Bevel)
                continue;
            const QPolygonF detail = culvertSectionGeometry(inlet).edgeDetail;
            QVERIFY(detail.size() >= 3);
            const double want = inlet.edgeAngleDeg > 0 ? inlet.edgeAngleDeg : 45.0;
            bool found = false;
            for (int i = 0; i + 1 < detail.size() && !found; ++i) {
                const double a = qAbs(angleOf(QLineF(detail[i], detail[i + 1])));
                const double fromAxis = qMin(a, 180.0 - a);
                found = qAbs(fromAxis - want) < 0.5;
            }
            QVERIFY2(found,
                     qPrintable(QStringLiteral("%1: no %2 deg cut").arg(inlet.code).arg(want)));
        }
    }

    /*! Every code and "no culvert" paint a tile in light and dark palettes, the two differ, and
     *  inlets that differ in any drawn attribute paint different tiles. */
    void everyCodePaintsADistinctTile()
    {
        std::map<InletKey, QImage> byKey;
        QList<QImage> lights;
        const QImage none = tile(0, lightPalette());
        QVERIFY2(opaquePixels(none) > 200, "no-culvert tile is blank");
        for (const CulvertInletInfo &inlet : culvertInlets()) {
            const QImage light = tile(inlet.code, lightPalette());
            const QImage dark = tile(inlet.code, darkPalette());
            const QString what = QString::number(inlet.code);
            QVERIFY2(opaquePixels(light) > 200, qPrintable(what + ": blank light tile"));
            QVERIFY2(opaquePixels(dark) > 200, qPrintable(what + ": blank dark tile"));
            QVERIFY2(light != dark, qPrintable(what + ": tile ignores the palette"));
            QVERIFY2(light != none, qPrintable(what + ": same as no culvert"));
            const InletKey key = keyOf(inlet);
            for (const auto &[other, image] : byKey)
                if (other != key)
                    QVERIFY2(image != light, qPrintable(what + ": same tile as a different inlet"));
            byKey.emplace(key, light);
        }
    }

    /*! The preview draws all three views, for an inlet and for "no culvert". */
    void previewPaintsEveryView()
    {
        const QRectF area(0, 0, 900, 600);
        for (int code : {0, 1, 6, 9, 17, 50, 56}) {
            QImage image(area.size().toSize(), QImage::Format_ARGB32);
            const QColor background = lightPalette().color(QPalette::Base);
            image.fill(background);
            QPainter p(&image);
            paintCulvertPreview(p, area, culvertInlet(code), lightPalette(),
                                {QStringLiteral("D 3.00 ft"), QStringLiteral("B 5.00 ft")});
            p.end();
            const CulvertPreviewLayout layout = culvertPreviewLayout(area);
            for (const auto &[name, rect] :
                 {std::pair{"front", layout.front}, std::pair{"plan", layout.plan},
                  std::pair{"section", layout.section}}) {
                QVERIFY2(!rect.isEmpty() && area.contains(rect), name);
                QVERIFY2(inkIn(image, rect, background) > 400,
                         qPrintable(QStringLiteral("%1: empty %2 view").arg(code).arg(name)));
            }
            if (!outputDir().isEmpty())
                image.save(QDir(outputDir()).filePath(QStringLiteral("preview-%1.png").arg(code)));
        }
    }

    /*! Review sheets of every tile, light and dark (only with SWMMVIS_CULVERT_TILE_OUTPUT). */
    void writeTileSheets()
    {
        if (outputDir().isEmpty())
            QSKIP("SWMMVIS_CULVERT_TILE_OUTPUT not set");
        QVERIFY(QDir().mkpath(outputDir()));
        for (const auto &[name, palette] :
             {std::pair{"light", lightPalette()}, std::pair{"dark", darkPalette()}}) {
            const int columns = 8, cell = 240, rows = (58 + columns - 1) / columns;
            QImage sheet(columns * cell, rows * (cell * 3 / 4 + 24), QImage::Format_ARGB32);
            sheet.fill(palette.color(QPalette::Base));
            QPainter p(&sheet);
            p.setPen(palette.color(QPalette::WindowText));
            for (int code = 0; code <= 57; ++code) {
                const int x = (code % columns) * cell, y = (code / columns) * (cell * 3 / 4 + 24);
                p.drawImage(QRect(x + 8, y + 4, 224, 168), tile(code, palette));
                p.drawText(QRect(x, y + 172, cell, 20), Qt::AlignCenter,
                           code ? QStringLiteral("%1  %2").arg(code).arg(culvertInlet(code)->chart)
                                : QStringLiteral("(none)"));
            }
            p.end();
            QVERIFY(
                sheet.save(QDir(outputDir()).filePath(QStringLiteral("tiles-%1.png").arg(name))));
        }
    }
};

QTEST_MAIN(TestCulvertIconRenderer)
#include "test_culverticonrenderer.moc"
