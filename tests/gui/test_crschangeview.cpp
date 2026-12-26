/**
 * @file      test_crschangeview.cpp
 * @brief     A canvas CRS change re-frames the view in the NEW CRS.
 *
 * Before: "Re-render only", same-session undo/redo of a CRS change, and any
 * other MapCanvas::setCanvasSRS call kept the old extent — numbers that mean
 * nothing in the new CRS — so the network seemed to vanish. Now every CRS
 * change refits to the data (or, with no data layer, keeps looking at the same
 * place), and the refit is part of the CRS change's single undo step.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "map/spatialreferencesystem.h"

#include <QDir>
#include <QGuiApplication>
#include <QScreen>
#include <cpl_error.h>
#include <QTest>

namespace
{

/** @brief Locate the CRS-view regression model.
 * @return gage_assign_rdii.inp under SWMMVIS_GUI_TEST_DATA, defaulting to ".". */
QString fixturePath()
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
        .filePath(QStringLiteral("gage_assign_rdii.inp"));
}

/*! True when \p view contains \p data entirely. */
/** @brief Test complete axis-aligned extent containment.
 * @param[in] view Candidate view extent.
 * @param[in] data Data extent in the same coordinate system.
 * @return True only when both extents are valid and all four view bounds enclose data. */
bool frames(const MapExtent &view, const MapExtent &data)
{
    return view.isValid() && data.isValid() && view.xMin() <= data.xMin() &&
           view.xMax() >= data.xMax() && view.yMin() <= data.yMin() && view.yMax() >= data.yMax();
}

/** @brief Compute the arithmetic extent midpoint.
 * @param[in] e Extent whose numeric endpoints are averaged without validity checks.
 * @return Midpoint in the extent coordinate system. */
QPointF centre(const MapExtent &e)
{
    return {0.5 * (e.xMin() + e.xMax()), 0.5 * (e.yMin() + e.yMax())};
}

} // namespace

class TestCrsChangeView : public QObject
{
    Q_OBJECT
private slots:
    void renderOnlyChangeFramesDataInNewCrs();
    void basemapOnlyKeepsLookingAtTheSamePlace();
    void changeToLocalCrsAsksGdalForNoTransform();
    void localCrsInFeetMeasuresInMetres();
};

/** @brief Verify changing only canvas CRS refits projected data within the same undo transaction and restores framing through undo/redo. */
void TestCrsChangeView::renderOnlyChangeFramesDataInNewCrs()
{
    MapCanvas canvas;
    canvas.resize(800, 600);
    QVERIFY(canvas.setCanvasSRSByCode(QStringLiteral("EPSG"), 26985));

    auto *layer = new SWMMModelLayer(fixturePath(), nullptr);
    QList<QString> w, e;
    QVERIFY(layer->loadModel(w, e));
    layer->setSRS(SpatialReferenceSystem::fromAuthCode(QStringLiteral("EPSG"), 26985), true);
    canvas.addLayer(layer, false);
    canvas.zoomToFullExtent(false);
    QVERIFY(frames(canvas.extent(), canvas.layerExtentInCanvasCRS(layer)));

    MapUndoStack *stack = canvas.undoStack();
    const int before = stack->count();

    // "Re-render only": just the canvas CRS changes.
    QVERIFY(canvas.setCanvasSRSByCode(QStringLiteral("EPSG"), 3857));
    QCOMPARE(stack->count(), before + 1); // one step — the refit is part of it
    const MapExtent data3857 = canvas.layerExtentInCanvasCRS(layer);
    QVERIFY2(frames(canvas.extent(), data3857),
             "view must frame the data at its EPSG:3857 coordinates");

    stack->undo();
    QCOMPARE(canvas.canvasSRS()->toAuthority(), QStringLiteral("EPSG:26985"));
    QVERIFY(frames(canvas.extent(), canvas.layerExtentInCanvasCRS(layer)));

    stack->redo();
    QCOMPARE(canvas.canvasSRS()->toAuthority(), QStringLiteral("EPSG:3857"));
    QVERIFY(frames(canvas.extent(), canvas.layerExtentInCanvasCRS(layer)));
}

/** @brief Verify a no-data canvas CRS change preserves the Washington DC view at city scale rather than zooming to the world. */
void TestCrsChangeView::basemapOnlyKeepsLookingAtTheSamePlace()
{
    MapCanvas canvas;
    canvas.resize(800, 600);
    QVERIFY(canvas.setCanvasSRSByCode(QStringLiteral("EPSG"), 4326));
    // No data layers: a CRS change must not zoom out to the world.
    const MapExtent lonlat(-77.1, 38.8, -77.0, 38.9); // Washington, DC
    canvas.setExtent(lonlat, false);
    const QPointF c0 = centre(canvas.extent());

    QVERIFY(canvas.setCanvasSRSByCode(QStringLiteral("EPSG"), 3857));
    const MapExtent v = canvas.extent();
    QVERIFY(v.isValid());
    // DC in Web Mercator is about (-8.58e6, 4.69e6); the view stays near it
    // and at city scale, not world scale.
    const QPointF c = centre(v);
    QVERIFY2(std::abs(c.x() - (-8.58e6)) < 3.0e4 && std::abs(c.y() - 4.69e6) < 3.0e4,
             qPrintable(QStringLiteral("center %1,%2 (was %3,%4)")
                            .arg(c.x())
                            .arg(c.y())
                            .arg(c0.x())
                            .arg(c0.y())));
    QVERIFY(v.width() < 1.0e5);
}

namespace
{
int gdalErrors = 0;
void CPL_STDCALL countGdalError(CPLErr, CPLErrorNum, const char *)
{
    ++gdalErrors;
}
} // namespace

/** @brief Verify that moving a Web Mercator canvas to a model's local engineering CRS, as opening
 *  a model without a CRS does, raises no GDAL error for the view that cannot be carried over. */
void TestCrsChangeView::changeToLocalCrsAsksGdalForNoTransform()
{
    MapCanvas canvas;
    canvas.resize(800, 600);
    QVERIFY(canvas.setCanvasSRSByCode(QStringLiteral("EPSG"), 3857));
    canvas.setExtent(MapExtent(-8.59e6, 4.68e6, -8.57e6, 4.70e6), false);

    gdalErrors = 0;
    CPLPushErrorHandler(countGdalError);
    canvas.setCanvasSRS(SpatialReferenceSystem::localFromMapUnits(QStringLiteral("FEET")), true);
    CPLPopErrorHandler();
    QVERIFY(canvas.canvasSRS() && canvas.canvasSRS()->isLocal());
    QCOMPARE(gdalErrors, 0);
}

/** @brief Verify a model's local CRS in feet measures ground distance in meters: a foot per pixel
 *  is 0.3048 m per pixel (the scale bar and the 1:N scale read the same ground span), so feet are
 *  not labeled as meters, and a 1:N scale set on the canvas frames the feet per pixel it says. */
void TestCrsChangeView::localCrsInFeetMeasuresInMetres()
{
    MapCanvas canvas;
    canvas.resize(800, 600);
    canvas.setCanvasSRS(SpatialReferenceSystem::localFromMapUnits(QStringLiteral("FEET")), true);
    canvas.setExtent(MapExtent(0.0, 0.0, 800.0, 600.0), false);
    const double feetPerPixel = canvas.extent().width() / canvas.width();
    // As scaleDenominator() reads the DPI of a canvas in no window: the primary screen's.
    const double metresPerScreenPixel =
        0.0254 / QGuiApplication::primaryScreen()->logicalDotsPerInchX();
    const double expected = feetPerPixel * 0.3048006096012192 / metresPerScreenPixel;
    QVERIFY2(
        qAbs(canvas.scaleDenominator() / expected - 1.0) < 1e-9,
        qPrintable(
            QStringLiteral("1:%1, expected 1:%2").arg(canvas.scaleDenominator()).arg(expected)));

    canvas.setScaleDenominator(2.0 * canvas.scaleDenominator());
    QVERIFY(qAbs(canvas.extent().width() / canvas.width() - 2.0 * feetPerPixel) < 1e-9);
}

QTEST_MAIN(TestCrsChangeView)
#include "test_crschangeview.moc"
