/**
 * @file      test_section_geometry_views.cpp
 * @brief     Section geometry editor views (issue #15, Phase 4): the hydraulic properties chart
 *            and the status strip, against the engine's numbers.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Rendered views are written as PNGs to SECTION_VIEWS_OUT (tests/output/section_geometry_views)
 * for review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "sectiongeometry/sectiongeometryprovider.h"
#include "ui/sectionview/sectionstatusstrip.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"
#include "ui/widgets/sectionpropertieschartview.h"

#include <QChart>
#include <QChartView>
#include <QDir>
#include <QGraphicsScene>
#include <QGraphicsSimpleTextItem>
#include <QGraphicsTextItem>
#include <QLabel>
#include <QLegend>
#include <QLegendMarker>
#include <QLineSeries>
#include <QProgressBar>
#include <QTest>
#include <QValueAxis>

#include <algorithm>
#include <cmath>

namespace sg = openswmmvis::sectiongeometry;
using openswmmvis::sectiongeometry::SectionGeometryProvider;
using openswmmvis::sectiongeometry::SectionVertex;
using openswmmvis::sectionview::SectionStatusStrip;
using openswmmvis::ui::SectionPropertiesChartView;
using Property = SectionPropertiesChartView::Property;

namespace
{

constexpr double kPi = 3.14159265358979323846;

QVector<SectionVertex> square(double s = 1.0)
{
    return {{0.0, 0.0, 0.0}, {s, 0.0, 0.0}, {s, s, 0.0}, {0.0, s, 0.0}};
}

QVector<SectionVertex> circle4(double r)
{
    const double b = std::tan(kPi / 8.0);
    return {{r, 0.0, b}, {0.0, r, b}, {-r, 0.0, b}, {0.0, -r, b}};
}

QVector<SectionVertex> bowTie()
{
    return {{0.0, 0.0, 0.0}, {1.0, 1.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}};
}

/*! A regular polygon with \p n corners: every corner a new depth level. */
QVector<SectionVertex> polygonOf(int n)
{
    QVector<SectionVertex> v;
    for (int i = 0; i < n; ++i)
        v.append({std::cos(2 * kPi * (i + 0.5) / n), std::sin(2 * kPi * (i + 0.5) / n), 0.0});
    return v;
}

QString outDir()
{
#ifdef SECTION_VIEWS_OUT
    return QStringLiteral(SECTION_VIEWS_OUT);
#else
    return {};
#endif
}

void savePng(QWidget &w, const QString &name)
{
    const QString dir = outDir();
    if (dir.isEmpty())
        return;
    QDir().mkpath(dir);
    QVERIFY(w.grab().save(QDir(dir).filePath(name)));
}

//! The texts of \p view that Qt Charts cut short to fit ("..." at the end), as they are drawn.
QStringList elidedText(QChartView &view)
{
    QStringList cut;
    for (QGraphicsItem *item : view.scene()->items()) {
        if (!item->isVisible())
            continue;
        QString text;
        if (auto *rich = dynamic_cast<QGraphicsTextItem *>(item))
            text = rich->toPlainText();
        else if (auto *plain = dynamic_cast<QGraphicsSimpleTextItem *>(item))
            text = plain->text();
        if (text.endsWith(QStringLiteral("...")) || text.endsWith(QChar(0x2026)))
            cut << text;
    }
    return cut;
}

QString num(double v)
{
    return QString::number(v, 'g', 6);
}

} // namespace

class TestSectionGeometryViews : public QObject
{
    Q_OBJECT

private slots:
    // ── Properties chart ────────────────────────────────────────────────────

    void chartPlotsTheEngineAsFractionsOfFull()
    {
        SectionGeometryProvider p(QStringLiteral("CIRC"));
        QVERIFY(p.setAllVertices(circle4(0.6)));
        QVERIFY(p.setSectionFlags(2.0, false));
        sg::SectionFullProperties full;
        QVERIFY(p.fullProperties(&full));
        const double perimeterFull = full.area / full.hydraulicRadius;

        SectionPropertiesChartView view;
        view.setProvider(&p);
        const int n = SectionPropertiesChartView::kIntervals;
        QCOMPARE(view.series(Property::Area)->count(), n + 1);
        QCOMPARE(view.series(Property::TopWidth)->count(), n + 1);
        QCOMPARE(view.series(Property::HydraulicRadius)->count(), n + 1);
        QCOMPARE(view.series(Property::WettedPerimeter)->count(), n); // none at depth 0 (0 / 0)

        double top = 0.0;
        for (int k = 0; k <= n; ++k) {
            const double y = full.depth * k / n;
            sg::SectionDepthProperties at;
            QVERIFY(p.propertiesAtDepth(y, &at));
            const QPointF a = view.series(Property::Area)->at(k);
            const QPointF w = view.series(Property::TopWidth)->at(k);
            const QPointF r = view.series(Property::HydraulicRadius)->at(k);
            QCOMPARE(a.x(), y);
            QCOMPARE(a.y(), at.area / full.area); // the engine's numbers, divided, nothing else
            QCOMPARE(w.y(), at.width / full.maxWidth);
            QCOMPARE(r.y(), at.hydraulicRadius / full.hydraulicRadius);
            if (k > 0) {
                const QPointF pp = view.series(Property::WettedPerimeter)->at(k - 1);
                QCOMPARE(pp.x(), y);
                QCOMPARE(pp.y(), at.area / at.hydraulicRadius / perimeterFull);
            }
            top = std::max({top, a.y(), w.y(), r.y()});
        }
        QVERIFY(top > 1.1); // a circle's hydraulic radius peaks above its full value

        auto *xAxis = qobject_cast<QValueAxis *>(view.chart()->axes(Qt::Horizontal).value(0));
        auto *yAxis = qobject_cast<QValueAxis *>(view.chart()->axes(Qt::Vertical).value(0));
        QVERIFY(xAxis && yAxis);
        QCOMPARE(view.chart()->axes(Qt::Vertical).size(), 1); // one scale
        QCOMPARE(xAxis->min(), 0.0);
        QCOMPARE(xAxis->max(), full.depth);
        QCOMPARE(yAxis->min(), 0.0);
        QVERIFY(yAxis->max() >= top);
    }

    void markerFollowsTheDepth()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionPropertiesChartView view;
        view.setProvider(&p);
        QCOMPARE(view.markerSeries()->count(), 0); // no depth yet
        view.setDepth(0.4);
        QCOMPARE(view.markerSeries()->count(), 2);
        QCOMPARE(view.markerSeries()->at(0).x(), 0.4);
        QCOMPARE(view.markerSeries()->at(1).x(), 0.4);
        QCOMPARE(view.markerSeries()->at(0).y(), 0.0);
        auto *yAxis = qobject_cast<QValueAxis *>(view.chart()->axes(Qt::Vertical).value(0));
        QCOMPARE(view.markerSeries()->at(1).y(), yAxis->max());
        view.setDepth(-1.0);
        QCOMPARE(view.markerSeries()->count(), 0);
        view.setDepth(std::nan(""));
        QCOMPARE(view.markerSeries()->count(), 0);
    }

    void chartFollowsTheSection()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionPropertiesChartView view;
        view.setProvider(&p);
        view.setDepth(0.5);
        QCOMPARE(view.series(Property::TopWidth)->count(),
                 SectionPropertiesChartView::kIntervals + 1);
        const double before = view.series(Property::TopWidth)->at(10).y();

        // A vertex moved: the chart is rebuilt from the engine's new section.
        QVERIFY(p.setVertexAt(2, 2.0, 1.0));
        QVERIFY(view.series(Property::TopWidth)->at(10).y() != before);

        // A boundary the engine refuses: nothing is charted, the marker included.
        QVERIFY(p.setAllVertices(bowTie()));
        for (int i = 0; i < int(Property::Count); ++i)
            QCOMPARE(view.series(Property(i))->count(), 0);
        QCOMPARE(view.markerSeries()->count(), 0);

        QVERIFY(p.setAllVertices(square()));
        QCOMPARE(view.series(Property::Area)->count(), SectionPropertiesChartView::kIntervals + 1);
        QCOMPARE(view.markerSeries()->count(), 2); // the depth is remembered

        view.setProvider(nullptr);
        QCOMPARE(view.series(Property::Area)->count(), 0);
    }

    void referenceIsDashedAndScaledByTheDrawnSection()
    {
        // Drawn: a closed unit square. Reference: a box as wide and a quarter deeper.
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        sg::SectionFullProperties full;
        QVERIFY(p.fullProperties(&full));
        const double perimeterFull = full.area / full.hydraulicRadius;
        QVector<SectionPropertiesChartView::ReferenceSample> ref;
        for (int k = 0; k <= 5; ++k) {
            const double y = 1.25 * k / 5;
            ref.push_back({y, y, 1.0, y / (1.0 + 2.0 * y)});
        }
        SectionPropertiesChartView view;
        view.setProvider(&p);
        view.show(); // a legend marker reads as hidden while its chart is not on screen
        QCOMPARE(view.referenceSeries(Property::Area)->count(), 0);
        QVERIFY(!view.chart()->legend()->markers(view.referenceKey()).value(0)->isVisible());
        view.setReference(QStringLiteral("Original"), ref);

        // Each value over the DRAWN section's full value: the deeper box ends above 1.
        QCOMPARE(view.referenceSeries(Property::Area)->count(), 6);
        QCOMPARE(view.referenceSeries(Property::Area)->at(5), QPointF(1.25, 1.25 / full.area));
        QCOMPARE(view.referenceSeries(Property::TopWidth)->at(2).y(), 1.0 / full.maxWidth);
        QCOMPARE(view.referenceSeries(Property::HydraulicRadius)->at(5).y(),
                 ref[5].hydraulicRadius / full.hydraulicRadius);
        QCOMPARE(view.referenceSeries(Property::WettedPerimeter)->count(), 5); // none at depth 0
        QCOMPARE(view.referenceSeries(Property::WettedPerimeter)->at(4).y(),
                 ref[5].area / ref[5].hydraulicRadius / perimeterFull);
        auto *xAxis = qobject_cast<QValueAxis *>(view.chart()->axes(Qt::Horizontal).value(0));
        auto *yAxis = qobject_cast<QValueAxis *>(view.chart()->axes(Qt::Vertical).value(0));
        QCOMPARE(xAxis->max(), 1.25);              // both depths fit
        QVERIFY(yAxis->max() >= 1.25 / full.area); // and both on the one scale, its highest too
        QVERIFY(yAxis->max() >= view.referenceSeries(Property::HydraulicRadius)->at(5).y());

        // The property's own color, dashed and thinner, in light and dark; one legend entry.
        QPalette dark = view.palette();
        dark.setColor(QPalette::Base, QColor(0x19, 0x19, 0x19));
        dark.setColor(QPalette::Text, QColor(0xef, 0xef, 0xef));
        for (const QPalette &palette : {view.palette(), dark}) {
            view.setPalette(palette);
            for (int i = 0; i < int(Property::Count); ++i) {
                QLineSeries *s = view.referenceSeries(Property(i));
                QCOMPARE(s->color(), view.series(Property(i))->color());
                QCOMPARE(s->pen().style(), Qt::DashLine);
                QVERIFY(s->pen().widthF() < view.series(Property(i))->pen().widthF());
                for (QLegendMarker *m : view.chart()->legend()->markers(s))
                    QVERIFY(!m->isVisible());
            }
        }
        QCOMPARE(view.referenceKey()->name(), QStringLiteral("Original"));
        QCOMPARE(view.referenceKey()->count(), 0);
        QLegendMarker *key = view.chart()->legend()->markers(view.referenceKey()).value(0);
        QVERIFY(key->isVisible());
        QCOMPARE(key->shape(), QLegend::MarkerShapeFromSeries); // drawn as a dashed line
        QVERIFY(view.chart()->legend()->markers(view.series(Property::Area)).value(0)->isVisible());

        // The overlay follows the drawn section, and goes with it.
        QVERIFY(p.setVertexAt(2, 1.0, 2.0)); // a taller drawn section: the reference sits lower
        QVERIFY(view.referenceSeries(Property::Area)->at(5).y() < 1.25 / full.area);
        QVERIFY(p.setAllVertices(bowTie()));
        QCOMPARE(view.referenceSeries(Property::Area)->count(), 0);
        QVERIFY(p.setAllVertices(square()));
        QCOMPARE(view.referenceSeries(Property::Area)->count(), 6);
        view.resize(520, 360);
        savePng(view, QStringLiteral("properties_chart_reference.png"));

        view.setReference(QString(), {});
        for (int i = 0; i < int(Property::Count); ++i)
            QCOMPARE(view.referenceSeries(Property(i))->count(), 0);
        QVERIFY(!view.chart()->legend()->markers(view.referenceKey()).value(0)->isVisible());
    }

    void legendKeepsEveryNameWhole()
    {
        // Issue #15 6e: in a chart as narrow as the editor's Properties tab, the legend at the side
        // takes the width its names ask (the chart's own share cut "Wetted perimeter"), and gives
        // it back when a long reference name goes.
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionPropertiesChartView view;
        view.setProvider(&p);
        view.resize(340, 260);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QLegend *legend = view.chart()->legend();
        QCOMPARE(legend->alignment(), Qt::AlignRight);
        QTRY_VERIFY(view.chart()->plotArea().width() > 0);
        QVERIFY2(elidedText(view).isEmpty(),
                 qPrintable(elidedText(view).join(QStringLiteral(" | "))));
        const qreal names = legend->minimumWidth();
        QVERIFY(names > 0.0);

        const QVector<SectionPropertiesChartView::ReferenceSample> ref{{0.0, 0.0, 1.0, 0.0},
                                                                       {1.0, 1.0, 1.0, 1.0 / 3.0}};
        view.setReference(QStringLiteral("Original section before the conversion"), ref);
        QTRY_VERIFY(legend->geometry().width() > names);
        QVERIFY2(elidedText(view).isEmpty(),
                 qPrintable(elidedText(view).join(QStringLiteral(" | "))));

        view.setReference(QString(), {});
        QCOMPARE(legend->minimumWidth(), names);
    }

    void seriesUseTheValidatedPaletteInLightAndDark()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionPropertiesChartView view;
        view.setProvider(&p);
        QVERIFY(!view.accessibleName().isEmpty());
        QVERIFY(view.chart()->legend()->isVisible());
        QCOMPARE(view.series(Property::Area)->name(), QStringLiteral("Area"));
        QCOMPARE(view.series(Property::TopWidth)->name(), QStringLiteral("Top width"));
        QCOMPARE(view.series(Property::HydraulicRadius)->name(),
                 QStringLiteral("Hydraulic radius"));
        QCOMPARE(view.series(Property::WettedPerimeter)->name(),
                 QStringLiteral("Wetted perimeter"));

        QPalette light = view.palette();
        light.setColor(QPalette::Base, Qt::white);
        view.setPalette(light);
        const QStringList lightSteps{"#257de0", "#f47230", "#00b894", "#f2a600"};
        for (int i = 0; i < int(Property::Count); ++i) {
            QCOMPARE(view.series(Property(i))->color().name(), lightSteps[i]);
            QCOMPARE(view.series(Property(i))->pen().widthF(), 2.0);
        }

        QPalette dark = view.palette();
        dark.setColor(QPalette::Base, QColor(0x19, 0x19, 0x19));
        dark.setColor(QPalette::Text, QColor(0xef, 0xef, 0xef));
        view.setPalette(dark);
        const QStringList darkSteps{"#338ced", "#e76624", "#00a888", "#d28e05"};
        for (int i = 0; i < int(Property::Count); ++i)
            QCOMPARE(view.series(Property(i))->color().name(), darkSteps[i]);
        QCOMPARE(view.chart()->backgroundBrush().color(), QColor(0x19, 0x19, 0x19));
    }

    void renderedChartForReview()
    {
        SectionGeometryProvider p(QStringLiteral("CIRC"));
        QVERIFY(p.setAllVertices(circle4(0.6)));
        SectionPropertiesChartView view;
        view.setUnitsSuffix(QStringLiteral("m"));
        view.setProvider(&p);
        view.setDepth(0.9);
        view.resize(520, 360);
        view.show();
        savePng(view, QStringLiteral("properties_chart_circle.png"));
    }

    // ── Status strip ────────────────────────────────────────────────────────

    void stripShowsPiecesAndFullValuesWhenValid()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        QVERIFY(p.setSectionFlags(2.0, false));
        SectionStatusStrip strip;
        strip.setUnitsSuffix(QStringLiteral("m"));
        strip.setProvider(&p);
        auto *meter = strip.findChild<QProgressBar *>(QStringLiteral("sectionPiecesMeter"));
        auto *full = strip.findChild<QLabel *>(QStringLiteral("sectionFullValues"));
        auto *message = strip.findChild<QLabel *>(QStringLiteral("sectionValidationMessage"));
        QVERIFY(meter && full && message);
        QVERIFY(!meter->accessibleName().isEmpty());
        QVERIFY(!full->accessibleName().isEmpty());
        QVERIFY(!message->accessibleName().isEmpty());

        const sg::SectionValidation &v = p.validation();
        QVERIFY(v.ok());
        QVERIFY(v.piecesUsed > 0);
        QCOMPARE(meter->maximum(), v.piecesMax);
        QCOMPARE(meter->value(), v.piecesUsed);

        sg::SectionFullProperties f;
        QVERIFY(p.fullProperties(&f));
        QCOMPARE(full->text(), QStringLiteral("Full depth %1 m · Full area %2 m² · Max width %3 m")
                                   .arg(num(f.depth), num(f.area), num(f.maxWidth)));
        QVERIFY(message->isHidden());
    }

    void stripShowsTheEngineMessageWhenRefused()
    {
        SectionGeometryProvider p(QStringLiteral("BAD"));
        QVERIFY(p.setAllVertices(square()));
        SectionStatusStrip strip;
        strip.setProvider(&p);
        auto *meter = strip.findChild<QProgressBar *>(QStringLiteral("sectionPiecesMeter"));
        auto *full = strip.findChild<QLabel *>(QStringLiteral("sectionFullValues"));
        auto *message = strip.findChild<QLabel *>(QStringLiteral("sectionValidationMessage"));
        QVERIFY(meter && full && message);

        QVERIFY(p.setAllVertices(bowTie()));
        QVERIFY(!message->isHidden());
        QCOMPARE(message->text(), p.validation().message);
        const QString error = openswmmvis::ui::ThemeManager::instance()->colors().error.name();
        QVERIFY2(message->styleSheet().contains(error, Qt::CaseInsensitive),
                 qPrintable(message->styleSheet()));
        QCOMPARE(full->text(), QStringLiteral("No section."));
        QCOMPARE(meter->value(), 0);

        QVERIFY(p.setAllVertices(square())); // and back
        QVERIFY(message->isHidden());
        QVERIFY(meter->value() > 0);

        strip.setProvider(nullptr);
        QCOMPARE(full->text(), QStringLiteral("No section."));
    }

    void stripMeterIsFullWhenOverBudget()
    {
        SectionGeometryProvider p(QStringLiteral("MANY"));
        QVERIFY(p.setAllVertices(square()));
        const int budget = p.validation().piecesMax;
        QVERIFY(budget > 0);
        QVERIFY(p.setAllVertices(polygonOf(4 * budget + 8)));
        QVERIFY2(p.validation().codeName == QStringLiteral("PIECES_EXHAUSTED"),
                 qPrintable(p.validation().codeName));
        SectionStatusStrip strip;
        strip.setProvider(&p);
        auto *meter = strip.findChild<QProgressBar *>(QStringLiteral("sectionPiecesMeter"));
        QVERIFY(meter);
        QCOMPARE(meter->value(), meter->maximum());
        QVERIFY(meter->text().contains(QString::number(budget)));
        QVERIFY(meter->text().contains(QStringLiteral("More than")));
        strip.resize(640, strip.sizeHint().height());
        strip.show();
        savePng(strip, QStringLiteral("status_strip_over_budget.png"));
        QVERIFY(p.setAllVertices(circle4(0.6)));
        savePng(strip, QStringLiteral("status_strip_circle.png"));
    }
};

QTEST_MAIN(TestSectionGeometryViews)
#include "test_section_geometry_views.moc"
