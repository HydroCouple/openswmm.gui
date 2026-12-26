/**
 * @file      test_meshprofileoverlay.cpp
 * @brief     The profile overlay draws its marker on the map and in the 3D view only while the
 *            marker is shown; the path is drawn either way.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include "map/meshprofileoverlay.h"

#include <QImage>
#include <QPainter>
#include <QtTest>

#include <cmath>

namespace {

// Scene (x, y) -> pixel (x + 20, y + 60): the path runs along y = 0 across the image.
QPointF toPixel(const QPointF &scene)
{
    return {scene.x() + 20.0, scene.y() + 60.0};
}

QPointF toElevation(const QPointF &scene, double meters)
{
    return {scene.x() + 20.0, 60.0 - meters};
}

/** Pixels within a small distance of \p color (antialiased edges blend, the core does not). */
int pixelsNear(const QImage &image, const QColor &color)
{
    int count = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x) {
            const QColor c = image.pixelColor(x, y);
            if (c.alpha() > 200 && std::abs(c.red() - color.red()) < 24 &&
                std::abs(c.green() - color.green()) < 24 && std::abs(c.blue() - color.blue()) < 24)
                ++count;
        }
    return count;
}

MeshProfileOverlay makeOverlay()
{
    MeshProfileOverlay overlay;
    overlay.setPolyline({{0.0, 0.0}, {160.0, 0.0}});
    overlay.setArrowChainage(80.0);
    overlay.setMarkerLabel(QStringLiteral("80 m"));
    return overlay;
}

QImage paint2D(const MeshProfileOverlay &overlay)
{
    QImage image(200, 120, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    overlay.paint(p, toPixel);
    return image;
}

QImage paint3D(const MeshProfileOverlay &overlay)
{
    QImage image(200, 120, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    overlay.paint3D(p, toPixel, toElevation);
    return image;
}

} // namespace

class TestMeshProfileOverlay : public QObject
{
    Q_OBJECT

private slots:
    /** A new overlay shows its marker, as the 2D and terrain profiles always did. */
    void markerIsShownByDefault()
    {
        const MeshProfileOverlay overlay;
        QVERIFY(overlay.markerVisible());
    }

    /** Hidden: no marker on the map, the path still drawn, the chainage kept. */
    void hiddenMarkerLeavesTheLineOnTheMap()
    {
        MeshProfileOverlay overlay = makeOverlay();
        const QImage shown = paint2D(overlay);
        QVERIFY(pixelsNear(shown, overlay.markerColor()) > 20);
        QVERIFY(pixelsNear(shown, overlay.lineColor()) > 100);

        overlay.setMarkerVisible(false);
        QVERIFY(!overlay.markerVisible());
        const QImage hidden = paint2D(overlay);
        QCOMPARE(pixelsNear(hidden, overlay.markerColor()), 0);
        QVERIFY(pixelsNear(hidden, overlay.lineColor()) > 100);
        QCOMPARE(overlay.arrowChainage(), 80.0);

        overlay.setMarkerVisible(true);
        QCOMPARE(paint2D(overlay), shown);
    }

    /** Hidden: no pin and no water-table drop in the 3D view; the path still drawn. */
    void hiddenMarkerLeavesTheLineIn3D()
    {
        MeshProfileOverlay overlay = makeOverlay();
        overlay.setMarkerWaterTable(20.0);
        const QImage shown = paint3D(overlay);
        QVERIFY(pixelsNear(shown, overlay.markerColor()) > 20);
        QVERIFY(pixelsNear(shown, QColor(0x0E, 0x7C, 0x66)) > 5); // the drop to the water table

        overlay.setMarkerVisible(false);
        const QImage hidden = paint3D(overlay);
        QCOMPARE(pixelsNear(hidden, overlay.markerColor()), 0);
        QCOMPARE(pixelsNear(hidden, QColor(0x0E, 0x7C, 0x66)), 0);
        QVERIFY(pixelsNear(hidden, overlay.lineColor()) > 100);
    }

    /** The 1D profile's overlay draws no line; hidden, it draws nothing at all. */
    void markerOnlyOverlayDrawsNothingWhenHidden()
    {
        MeshProfileOverlay overlay = makeOverlay();
        overlay.setDrawLine(false);
        overlay.setMarkerVisible(false);
        QImage blank(200, 120, QImage::Format_ARGB32_Premultiplied);
        blank.fill(Qt::transparent);
        QCOMPARE(paint2D(overlay), blank);
        QCOMPARE(paint3D(overlay), blank);
    }
};

QTEST_MAIN(TestMeshProfileOverlay)
#include "test_meshprofileoverlay.moc"
