/**
 * @file      test_saved_view.cpp
 * @brief     The map view a revision keeps (G16): what it takes of the project settings, what
 *            restoring it replaces and keeps, and how it is described.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/savedview.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

using openswmmvis::history::viewOf;
using openswmmvis::history::viewSummary;
using openswmmvis::history::withView;

namespace
{

QJsonArray extent(double x0, double y0, double x1, double y1)
{
    return QJsonArray{x0, y0, x1, y1};
}

/// Project settings as ProjectSerializer writes them, with a view and with what is not one.
QJsonObject settings(const QJsonArray &bbox, const QString &renderer, const QString &notes)
{
    QJsonObject layer{{QStringLiteral("crs"), QStringLiteral("EPSG:2272")},
                      {QStringLiteral("joins"), QJsonArray{QStringLiteral("rain.csv")}},
                      {QStringLiteral("renderer"), QJsonObject{{QStringLiteral("type"), renderer}}},
                      {QStringLiteral("hiddenObjects"), QJsonArray{QStringLiteral("J7")}}};
    QJsonObject session{{QStringLiteral("layer"), layer},
                        {QStringLiteral("meshLayers"), QJsonArray{QStringLiteral("mesh A")}},
                        {QStringLiteral("legendOverlay"), QJsonObject{{"visible", true}}},
                        {QStringLiteral("notes"), notes},
                        {QStringLiteral("textLayers"), QJsonArray{QStringLiteral("note 1")}}};
    return {{QStringLiteral("schemaVersion"), 1},
            {QStringLiteral("canvas"),
             QJsonObject{{QStringLiteral("extent"), bbox},
                         {QStringLiteral("layerOrder"),
                          QJsonArray{QStringLiteral("model"), QStringLiteral("mesh A")}}}},
            {QStringLiteral("basemaps"), QJsonArray{QStringLiteral("OpenStreetMap")}},
            {QStringLiteral("sessions"), QJsonArray{session}}};
}

QJsonObject sessionOf(const QJsonObject &root)
{
    return root.value(QStringLiteral("sessions")).toArray().at(0).toObject();
}

} // namespace

class TestSavedView : public QObject
{
    Q_OBJECT

private slots:
    void takesTheMapOnly();
    void restoringReplacesTheViewAndKeepsTheRest();
    void restoringIntoNoSettings();
    void summaries();
};

void TestSavedView::takesTheMapOnly()
{
    const QJsonObject view =
        viewOf(settings(extent(0, 0, 10, 10), QStringLiteral("graduated"), QStringLiteral("n")));
    QCOMPARE(view.value(QStringLiteral("version")).toInt(), 1);
    QVERIFY(view.contains(QStringLiteral("canvas")));
    QVERIFY(view.contains(QStringLiteral("basemaps")));
    QVERIFY(!view.contains(QStringLiteral("gisLayers")));
    QVERIFY2(!view.contains(QStringLiteral("schemaVersion")), "the file's own, not the view's");
    QVERIFY(!view.contains(QStringLiteral("sessions")));

    const QJsonObject session = view.value(QStringLiteral("session")).toObject();
    QVERIFY(session.contains(QStringLiteral("meshLayers")));
    QVERIFY(session.contains(QStringLiteral("legendOverlay")));
    QVERIFY2(!session.contains(QStringLiteral("notes")), "notes are not the map");
    QVERIFY2(!session.contains(QStringLiteral("textLayers")), "annotations are not the map");

    const QJsonObject layer = session.value(QStringLiteral("layer")).toObject();
    QCOMPARE(layer.value(QStringLiteral("renderer")).toObject().value("type").toString(),
             QStringLiteral("graduated"));
    QVERIFY(layer.contains(QStringLiteral("hiddenObjects")));
    QVERIFY2(!layer.contains(QStringLiteral("crs")), "the model's CRS is data");
    QVERIFY2(!layer.contains(QStringLiteral("joins")), "joins are data");
}

void TestSavedView::restoringReplacesTheViewAndKeepsTheRest()
{
    const QJsonObject saved =
        viewOf(settings(extent(0, 0, 10, 10), QStringLiteral("graduated"), QStringLiteral("old")));
    // Since then the extent, the style and the notes changed, a GIS layer came and the legend
    // went.
    QJsonObject now =
        settings(extent(5, 5, 6, 6), QStringLiteral("single"), QStringLiteral("new notes"));
    now.insert(QStringLiteral("gisLayers"), QJsonArray{QStringLiteral("parcels")});
    QJsonObject session = sessionOf(now);
    QJsonObject layer = session.value(QStringLiteral("layer")).toObject();
    layer.remove(QStringLiteral("hiddenObjects"));
    session.insert(QStringLiteral("layer"), layer);
    QJsonArray sessions{session};
    now.insert(QStringLiteral("sessions"), sessions);

    const QJsonObject restored = withView(now, saved);
    QCOMPARE(viewOf(restored), saved);
    QCOMPARE(restored.value(QStringLiteral("canvas")).toObject().value("extent").toArray(),
             extent(0, 0, 10, 10));
    QVERIFY2(!restored.contains(QStringLiteral("gisLayers")), "the saved view had none");
    QCOMPARE(restored.value(QStringLiteral("schemaVersion")).toInt(), 1);

    const QJsonObject restoredSession = sessionOf(restored);
    QCOMPARE(restoredSession.value(QStringLiteral("notes")).toString(),
             QStringLiteral("new notes"));
    QCOMPARE(restoredSession.value(QStringLiteral("textLayers")).toArray().size(), 1);
    const QJsonObject restoredLayer = restoredSession.value(QStringLiteral("layer")).toObject();
    QCOMPARE(restoredLayer.value(QStringLiteral("crs")).toString(), QStringLiteral("EPSG:2272"));
    QCOMPARE(restoredLayer.value(QStringLiteral("joins")).toArray().size(), 1);
    QCOMPARE(restoredLayer.value(QStringLiteral("hiddenObjects")).toArray().size(), 1);
    QCOMPARE(restoredLayer.value(QStringLiteral("renderer")).toObject().value("type").toString(),
             QStringLiteral("graduated"));

    // A view without a legend takes the legend away.
    QJsonObject bare = saved;
    QJsonObject bareSession = bare.value(QStringLiteral("session")).toObject();
    bareSession.remove(QStringLiteral("legendOverlay"));
    bare.insert(QStringLiteral("session"), bareSession);
    QVERIFY(!sessionOf(withView(now, bare)).contains(QStringLiteral("legendOverlay")));
}

void TestSavedView::restoringIntoNoSettings()
{
    const QJsonObject saved =
        viewOf(settings(extent(0, 0, 10, 10), QStringLiteral("graduated"), QStringLiteral("n")));
    const QJsonObject restored = withView({}, saved);
    QCOMPARE(restored.value(QStringLiteral("sessions")).toArray().size(), 1);
    QCOMPARE(viewOf(restored), saved);
}

void TestSavedView::summaries()
{
    QCOMPARE(viewSummary(6, true, true),
             QStringLiteral("6 layers with their styles and labels, and the map extent"));
    QCOMPARE(viewSummary(2, false, false), QStringLiteral("2 layers with their styles"));
    QCOMPARE(viewSummary(1, true, false), QStringLiteral("1 layer with its style and labels"));
    QCOMPARE(viewSummary(1, false, true),
             QStringLiteral("1 layer with its style, and the map extent"));
    QCOMPARE(viewSummary(0, false, false), QStringLiteral("The map’s styles"));

    QJsonObject view =
        viewOf(settings(extent(0, 0, 10, 10), QStringLiteral("graduated"), QStringLiteral("n")));
    QCOMPARE(viewSummary(view), QStringLiteral("2 layers with their styles, and the map extent"));
    QJsonObject session = view.value(QStringLiteral("session")).toObject();
    QJsonObject layer = session.value(QStringLiteral("layer")).toObject();
    layer.insert(QStringLiteral("labelConfig"), QJsonObject{{"enabled", true}});
    session.insert(QStringLiteral("layer"), layer);
    view.insert(QStringLiteral("session"), session);
    QCOMPARE(viewSummary(view),
             QStringLiteral("2 layers with their styles and labels, and the map extent"));
}

QTEST_GUILESS_MAIN(TestSavedView)
#include "test_saved_view.moc"
