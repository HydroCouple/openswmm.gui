/**
 * @file test_profileplot_elementat.cpp
 * @brief P4: the 1D profile names the element drawn under the pointer, so a click opens its row
 *        in the Display panel.
 */

#include <QtTest>
#include <QSignalSpy>

#include "plot/profilebuilder.h"
#include "plot/profileplotoptions.h"
#include "plot/profileplotwidget.h"

namespace
{
/*! \brief Three junctions 180 m and 200 m apart; J1 1.4 m over its invert surcharges C1. */
void setUp(ProfilePlotWidget &w, ProfilePlotOptions &options)
{
    ProfileBuilder::PathStatic path;
    const double inverts[3] = {10.0, 9.6, 9.3};
    for (int i = 0; i < 3; ++i) {
        ProfileBuilder::NodeStatic n;
        n.name = QStringLiteral("J%1").arg(i + 1);
        n.invertElev = inverts[i];
        n.maxDepth = 3.0;
        path.nodes << n;
    }
    for (int i = 0; i < 2; ++i) {
        ProfileBuilder::LinkStatic l;
        l.name = QStringLiteral("C%1").arg(i + 1);
        l.length = i == 0 ? 180.0 : 200.0;
        l.maxDepth = 0.8;
        l.circular = true;
        path.links << l;
    }
    path.chainage = ProfileBuilder::computeChainage(path.links);
    auto derived = std::make_shared<ProfileBuilder::SourceDerived>();
    derived->hglByPeriod = {{11.4, 10.3, 9.7}};
    derived->eglByPeriod = {{11.6, 10.5, 9.9}};
    derived->waterSurfaceByPeriod = derived->hglByPeriod;
    ProfilePlotWidget::SeriesBinding hgl;
    hgl.label = QStringLiteral("HGL");
    hgl.kind = ProfileBuilder::OutputKind::HGL;
    hgl.derived = derived;
    hgl.pen = QPen(QColor(0x0A, 0x30, 0x69), 2.2);
    hgl.brush = QBrush(QColor(0x6D, 0xB3, 0xE8));
    ProfilePlotWidget::SeriesBinding egl = hgl;
    egl.label = QStringLiteral("EGL");
    egl.kind = ProfileBuilder::OutputKind::EGL;
    egl.pen = QPen(QColor(0x0E, 0x7C, 0x66), 1.6, Qt::DashLine);
    w.setOptions(&options);
    w.resize(1000, 440);
    w.setAxisLabels(QStringLiteral("Distance (m)"), QStringLiteral("Elevation (m)"));
    w.setPath(path);
    w.setSeries({hgl, egl});
    w.setCurrentPeriod(0);
}

/*! \brief Every id met over a sparse grid (every 5% across, every 4 px down: a line counts
 *  within 4 px, so none is stepped over), each once, with the first series it reported and
 *  where. A hit test paints, so a finer scan outruns the test's time limit on a busy machine. */
QStringList scan(const ProfilePlotWidget &w, QHash<QString, int> *series = nullptr,
                 QHash<QString, QPointF> *at = nullptr)
{
    QStringList ids;
    for (int i = 1; i < 20; ++i) {
        const int x = w.width() * i / 20;
        for (int y = 0; y < w.height(); y += 4) {
            int s = -1;
            const QString id = w.elementAt(QPointF(x, y), &s);
            if (!id.isEmpty() && !ids.contains(id)) {
                ids << id;
                if (series)
                    series->insert(id, s);
                if (at)
                    at->insert(id, QPointF(x, y));
            }
        }
    }
    return ids;
}
} // namespace

class TestProfilePlotElementAt : public QObject
{
    Q_OBJECT

private slots:
    /** @brief Down C1 near J1 the pointer meets what is drawn there, in drawing order. */
    void elementAtNamesWhatIsDrawnUnderThePointer()
    {
        ProfilePlotOptions options;
        options.setShowNodePills(false);
        options.setShowLinkStrip(false);
        options.setLegendVisible(false);
        options.setShowTimeLabel(false);
        ProfilePlotWidget w;
        setUp(w, options);
        w.grab(); // lay out the axes
        QHash<QString, int> series;
        QHash<QString, QPointF> at;
        const QStringList all = scan(w, &series, &at);
        for (const QString &id : {"ground", "soil", "pipes", "nodes", "hgl", "egl", "water",
                                  "surcharge"})
            QVERIFY2(all.contains(id), qPrintable(id + " in " + all.join(',')));
        // A series element reports its series: the HGL is series 0, the EGL series 1.
        QCOMPARE(series.value("hgl"), 0);
        QCOMPARE(series.value("egl"), 1);
        QCOMPARE(series.value("ground", -2), -1);
        // Hidden elements are not found: no water fill, no surcharge band.
        options.setCurrentHglFill(false);
        options.setShowSurchargeBand(false);
        w.grab();
        // Where the water and the band were found, something else is found now.
        for (const QString &hidden : {"water", "surcharge"}) {
            const QString now = w.elementAt(at.value(hidden));
            QVERIFY2(now != hidden, qPrintable(hidden + " still found at its point"));
        }
        QCOMPARE(w.elementAt(at.value("hgl")), QString("hgl"));
        QVERIFY(w.elementAt(QPointF(2, 2)).isEmpty()); // outside the plot
    }

    /** @brief The station cursor, the legend and the labels are elements too. */
    void annotationsAreElements()
    {
        ProfilePlotOptions options;
        ProfilePlotWidget w;
        setUp(w, options);
        w.setStationCursorEnabled(true);
        w.setStationCursor(100.0);
        w.setCurrentDateTime(QDateTime(QDate(2026, 1, 1), QTime(0, 2))); // the time label needs one
        w.grab();
        QStringList all = scan(w);
        // The station cursor is a thin line: look across it at mid height.
        for (int x = 0; x < w.width() && !all.contains("marker"); ++x)
            if (w.elementAt(QPointF(x, w.height() / 2)) == QLatin1String("marker"))
                all << QStringLiteral("marker");
        for (const QString &id : {"marker", "legend", "time", "nodenames", "pipelabels"})
            QVERIFY2(all.contains(id), qPrintable(id + " in " + all.join(',')));
    }

    /** @brief A click names its element; a drag does not. */
    void clickEmitsElementClicked()
    {
        ProfilePlotOptions options;
        options.setShowNodePills(false);
        options.setShowLinkStrip(false);
        ProfilePlotWidget w;
        setUp(w, options);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QPoint at;
        for (int i = 1; i < 40 && at.isNull(); ++i)
            for (int y = 0; y < w.height(); y += 2)
                if (w.elementAt(QPointF(w.width() * i / 40, y)) == QLatin1String("ground")) {
                    at = QPoint(w.width() * i / 40, y);
                    break;
                }
        QVERIFY(!at.isNull());
        QSignalSpy clicked(&w, &ProfilePlotWidget::elementClicked);
        QTest::mouseClick(&w, Qt::LeftButton, Qt::NoModifier, at);
        QCOMPARE(clicked.size(), 1);
        QCOMPARE(clicked.at(0).at(0).toString(), QString("ground"));
        w.setMode(ProfilePlotWidget::Mode::Pan);
        QTest::mousePress(&w, Qt::LeftButton, Qt::NoModifier, at);
        QTest::mouseMove(&w, at + QPoint(40, 0));
        QTest::mouseRelease(&w, Qt::LeftButton, Qt::NoModifier, at + QPoint(40, 0));
        QCOMPARE(clicked.size(), 1);
    }
};

QTEST_MAIN(TestProfilePlotElementAt)
#include "test_profileplot_elementat.moc"
