/**
 * @file      test_featuresublayer.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Replaces the legacy per-class tests (NodeMarker / ConduitLine /
 *         ConduitArrow / SubcatchmentFill) with one self-contained suite
 *         that exercises the granular FeatureSublayer for each archetype
 *         (Point / Line / Polygon) and round-trips the style bag JSON.
 *
 *         Slice U-0.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "render/sublayers/feature/featuresublayer.h"
#include "render/sublayers/feature/featuresublayerstyle.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPen>
#include <QtTest/QtTest>

using OpenSWMM::Render::FeatureSublayer;
using OpenSWMM::Render::PointFeatureSublayerStyle;
using OpenSWMM::Render::LineFeatureSublayerStyle;
using OpenSWMM::Render::PolygonFeatureSublayerStyle;

class TestFeatureSublayer : public QObject
{
    Q_OBJECT
private slots:
    /**
     *
     * @brief Require all eleven listed SWMM categories to map to point/line/polygon archetypes
     * with nonnull styles.
     *
     */
    void archetypeMapping();
    /**
     *
     * @brief Pin six-pixel circular point defaults and round-trip size, shape, color, attribute
     * and ramp policy.
     *
     */
    void pointStyleDefaultsAndJsonRoundtrip();
    /**
     *
     * @brief Pin line/arrow geometry defaults and round-trip independent widths, dash, arrow
     * color, render mode and velocity attribute.
     *
     */
    void lineStyleDefaultsAndJsonRoundtrip();
    /**
     *
     * @brief Pin polygon width/alpha defaults and round-trip outline RGBA/width, fill alpha and
     * runoff attribute.
     *
     */
    void polygonStyleDefaultsAndJsonRoundtrip();
    /**
     *
     * @brief Require rain-gage sublayers to be static with empty result attribute and disabled
     * color ramp.
     *
     */
    void rainGageDefaultsToStatic();
    /**
     *
     * @brief Require one sublayer invalidation from a point marker-size edit.
     *
     */
    void styleChangedTriggersInvalidated();
    /**
     *
     * @brief Require visibility/alpha edits to invalidate once each and repeated alpha to emit
     * nothing.
     *
     */
    void visibilityAndOpacityEmitInvalidated();
    /**
     * @brief PF9: a line row's caps and custom dash list, refused unless 1 to 4 pairs, saved with
     * the style; the row's 2D pen and the dash pattern field's text form.
     */
    void lineRowStrokeFollowsItsStyle();
};

void TestFeatureSublayer::archetypeMapping()
{
    using Cat = OpenSWMMVis::SwmmCategory;
    struct Row {
        Cat c;
        FeatureSublayer::Archetype a;
    };
    const Row rows[] = {
        {Cat::CatJunctions, FeatureSublayer::Archetype::Point},
        {Cat::CatOutfalls, FeatureSublayer::Archetype::Point},
        {Cat::CatStorage, FeatureSublayer::Archetype::Point},
        {Cat::CatDividers, FeatureSublayer::Archetype::Point},
        {Cat::CatConduits, FeatureSublayer::Archetype::Line},
        {Cat::CatPumps, FeatureSublayer::Archetype::Line},
        {Cat::CatOrifices, FeatureSublayer::Archetype::Line},
        {Cat::CatWeirs, FeatureSublayer::Archetype::Line},
        {Cat::CatOutlets, FeatureSublayer::Archetype::Line},
        {Cat::CatSubcatchments, FeatureSublayer::Archetype::Polygon},
        {Cat::CatRainGages, FeatureSublayer::Archetype::Point},
    };
    for (const Row &r : rows) {
        FeatureSublayer sub(r.c, QStringLiteral("test.id"), QStringLiteral("test"));
        QCOMPARE(sub.archetype(), r.a);
        QVERIFY(sub.style() != nullptr);
    }
}

void TestFeatureSublayer::pointStyleDefaultsAndJsonRoundtrip()
{
    FeatureSublayer sub(OpenSWMMVis::CatJunctions, QStringLiteral("results.junctions"),
                        QStringLiteral("Junctions"));
    auto *ps = sub.pointStyle();
    QVERIFY(ps);
    QCOMPARE(ps->markerSizePx(), 6.0);
    QCOMPARE(ps->shape(), PointFeatureSublayerStyle::Circle);

    ps->setMarkerSizePx(11.5);
    ps->setShape(PointFeatureSublayerStyle::Diamond);
    ps->setColor(QColor(255, 128, 0));
    ps->setAttribute(QStringLiteral("head"));
    ps->setUseColorRamp(false);

    const QJsonObject j = ps->toJson();

    PointFeatureSublayerStyle reborn;
    reborn.fromJson(j);
    QCOMPARE(reborn.markerSizePx(), 11.5);
    QCOMPARE(reborn.shape(), PointFeatureSublayerStyle::Diamond);
    QCOMPARE(reborn.color(), QColor(255, 128, 0));
    QCOMPARE(reborn.attribute(), QStringLiteral("head"));
    QCOMPARE(reborn.useColorRamp(), false);
}

void TestFeatureSublayer::lineStyleDefaultsAndJsonRoundtrip()
{
    FeatureSublayer sub(OpenSWMMVis::CatConduits, QStringLiteral("results.conduits"),
                        QStringLiteral("Conduits"));
    auto *ls = sub.lineStyle();
    QVERIFY(ls);
    QCOMPARE(ls->lineWidthPx(), 1.5);
    QCOMPARE(ls->dashPattern(), Qt::SolidLine);
    QCOMPARE(ls->renderAsLine(), true);
    // Flow arrows ship ON for line (i.e. link) sublayers, at 16 px along the
    // link by 8 px across — direction is the thing a drainage network is read
    // for, so it should not need switching on. Pin the geometry too: the two
    // axes are independent, and the painters fall back to 1.2 x length only
    // when a width is missing or non-positive.
    QCOMPARE(ls->showFlowArrows(), true);
    QCOMPARE(ls->arrowLengthPx(), 16.0);
    QCOMPARE(ls->arrowWidthPx(), 8.0);

    ls->setLineWidthPx(3.25);
    ls->setDashPattern(Qt::DashDotLine);
    ls->setShowFlowArrows(true);
    ls->setArrowLengthPx(18.0);
    ls->setArrowWidthPx(9.0);
    ls->setArrowColor(QColor(0, 200, 0, 200));
    ls->setRenderAsLine(false);
    ls->setAttribute(QStringLiteral("velocity"));

    const QJsonObject j = ls->toJson();
    LineFeatureSublayerStyle reborn;
    reborn.fromJson(j);
    QCOMPARE(reborn.lineWidthPx(), 3.25);
    QCOMPARE(reborn.dashPattern(), Qt::DashDotLine);
    QCOMPARE(reborn.showFlowArrows(), true);
    QCOMPARE(reborn.arrowLengthPx(), 18.0);
    QCOMPARE(reborn.arrowWidthPx(), 9.0);
    QCOMPARE(reborn.arrowColor(), QColor(0, 200, 0, 200));
    QCOMPARE(reborn.renderAsLine(), false);
    QCOMPARE(reborn.attribute(), QStringLiteral("velocity"));
}

void TestFeatureSublayer::polygonStyleDefaultsAndJsonRoundtrip()
{
    FeatureSublayer sub(OpenSWMMVis::CatSubcatchments, QStringLiteral("results.subcatchments"),
                        QStringLiteral("Subcatchments"));
    auto *ps = sub.polygonStyle();
    QVERIFY(ps);
    QCOMPARE(ps->outlineWidthPx(), 0.5);
    QCOMPARE(ps->fillOpacity(), 0.55);

    ps->setOutlineColor(QColor(80, 80, 80, 200));
    ps->setOutlineWidthPx(2.25);
    ps->setFillOpacity(0.42);
    ps->setAttribute(QStringLiteral("runoff"));

    const QJsonObject j = ps->toJson();
    PolygonFeatureSublayerStyle reborn;
    reborn.fromJson(j);
    QCOMPARE(reborn.outlineColor(), QColor(80, 80, 80, 200));
    QCOMPARE(reborn.outlineWidthPx(), 2.25);
    QCOMPARE(reborn.fillOpacity(), 0.42);
    QCOMPARE(reborn.attribute(), QStringLiteral("runoff"));
}

void TestFeatureSublayer::rainGageDefaultsToStatic()
{
    FeatureSublayer sub(OpenSWMMVis::CatRainGages, QStringLiteral("results.raingages"),
                        QStringLiteral("Rain gages"));
    QVERIFY(!sub.isDynamic()); // static sublayer
    QVERIFY(sub.style() != nullptr);
    QVERIFY(sub.featureStyle()->attribute().isEmpty());  // no result attr
    QCOMPARE(sub.featureStyle()->useColorRamp(), false); // single-symbol
}

void TestFeatureSublayer::styleChangedTriggersInvalidated()
{
    FeatureSublayer sub(OpenSWMMVis::CatJunctions, QStringLiteral("results.junctions"),
                        QStringLiteral("Junctions"));
    QSignalSpy spy(&sub, &OpenSWMM::Render::ISublayer::invalidated);
    sub.pointStyle()->setMarkerSizePx(9.0);
    QCOMPARE(spy.count(), 1);
}

void TestFeatureSublayer::visibilityAndOpacityEmitInvalidated()
{
    FeatureSublayer sub(OpenSWMMVis::CatConduits, QStringLiteral("results.conduits"),
                        QStringLiteral("Conduits"));
    QSignalSpy spy(&sub, &OpenSWMM::Render::ISublayer::invalidated);
    sub.setVisible(false);
    QCOMPARE(spy.count(), 1);
    sub.setOpacity(0.5);
    QCOMPARE(spy.count(), 2);
    // No-op setter should NOT emit again.
    sub.setOpacity(0.5);
    QCOMPARE(spy.count(), 2);
}

void TestFeatureSublayer::lineRowStrokeFollowsItsStyle()
{
    // PF9 (owner 2026-12-09): a results line row's caps (2D's round by default) and its custom dash
    // list, 1 to 4 dash and gap pairs in line widths (QPen::setDashPattern's rule) or none; another
    // list is refused without a change; both saved with the style.
    FeatureSublayer sub(OpenSWMMVis::CatConduits, QStringLiteral("results.conduits"),
                        QStringLiteral("Conduits"));
    LineFeatureSublayerStyle *s = sub.lineStyle();
    QVERIFY(s);
    QCOMPARE(s->capStyle(), Qt::RoundCap);
    QVERIFY(s->customDash().isEmpty());
    QSignalSpy changed(s, &OpenSWMM::Render::SublayerStyle::styleChanged);
    s->setCapStyle(Qt::FlatCap);
    QCOMPARE(s->capStyle(), Qt::FlatCap);
    s->setCapStyle(Qt::SquareCap);
    QCOMPARE(s->capStyle(), Qt::SquareCap);
    s->setCapStyle(Qt::MPenCapStyle); // unknown: the default
    QCOMPARE(s->capStyle(), Qt::RoundCap);
    QCOMPARE(changed.count(), 3);
    const QList<QList<qreal>> refused = {
        {4.0},        {4.0, 2.0, 1.0}, {4.0, 2.0, 1.0, 2.0, 1.0, 2.0, 1.0, 2.0, 1.0, 2.0},
        {4.0, 0.0},   {4.0, -2.0},     {4.0, qQNaN()},
        {qInf(), 2.0}};
    for (const QList<qreal> &list : refused)
        s->setCustomDash(list);
    QVERIFY(s->customDash().isEmpty());
    QCOMPARE(changed.count(), 3);
    s->setCustomDash({3.0, 1.0, 1.0, 1.0});
    QCOMPARE(s->customDash(), (QList<qreal>{3.0, 1.0, 1.0, 1.0}));
    QCOMPARE(changed.count(), 4);
    s->setCustomDash({4.0, 2.0, 1.0, 2.0, 1.0, 2.0, 1.0, 2.0}); // four pairs: the bound
    QCOMPARE(s->customDash().size(), 8);
    s->setCustomDash({});
    QVERIFY(s->customDash().isEmpty());
    QCOMPARE(changed.count(), 6);

    // Saved with the style; a saved list the row cannot draw and an unknown cap are ignored.
    s->setDashPattern(Qt::CustomDashLine);
    s->setCustomDash({3.0, 1.0, 1.0, 1.0});
    s->setCapStyle(Qt::SquareCap);
    FeatureSublayer other(OpenSWMMVis::CatConduits, QStringLiteral("results.conduits"),
                          QStringLiteral("Conduits"));
    other.lineStyle()->fromJson(s->toJson());
    QCOMPARE(other.lineStyle()->dashPattern(), Qt::CustomDashLine);
    QCOMPARE(other.lineStyle()->customDash(), (QList<qreal>{3.0, 1.0, 1.0, 1.0}));
    QCOMPARE(other.lineStyle()->capStyle(), Qt::SquareCap);
    FeatureSublayer bad(OpenSWMMVis::CatConduits, QStringLiteral("results.conduits"),
                        QStringLiteral("Conduits"));
    bad.lineStyle()->fromJson({{QStringLiteral("customDash"), QJsonArray{4.0, 2.0, 1.0}},
                               {QStringLiteral("capStyle"), 0x30}});
    QVERIFY(bad.lineStyle()->customDash().isEmpty());
    QCOMPARE(bad.lineStyle()->capStyle(), Qt::RoundCap);

    // The row's 2D pen: the list under a custom stroke, solid without one; the cap; link joins.
    QPen pen;
    OpenSWMM::Render::applyLinkStroke(pen, Qt::CustomDashLine, Qt::SquareCap, {3.0, 1.0, 1.0, 1.0});
    QCOMPARE(pen.style(), Qt::CustomDashLine);
    QCOMPARE(pen.dashPattern(), (QList<qreal>{3.0, 1.0, 1.0, 1.0}));
    QCOMPARE(pen.capStyle(), Qt::SquareCap);
    QCOMPARE(pen.joinStyle(), Qt::SvgMiterJoin);
    QPen bare;
    OpenSWMM::Render::applyLinkStroke(bare, Qt::CustomDashLine, Qt::FlatCap, {});
    QCOMPARE(bare.style(), Qt::SolidLine);
    QCOMPARE(bare.capStyle(), Qt::FlatCap);
    QPen dotted;
    OpenSWMM::Render::applyLinkStroke(dotted, Qt::DotLine, Qt::RoundCap, {3.0, 1.0});
    QCOMPARE(dotted.style(), Qt::DotLine);

    // The field's text: spaces or commas between; anything but 1 to 4 positive pairs is none.
    QCOMPARE(OpenSWMM::Render::parseDashPattern(QStringLiteral(" 3 1, 1  1 "))
                 .value_or(QVector<qreal>()),
             (QVector<qreal>{3.0, 1.0, 1.0, 1.0}));
    for (const char *text : {"", "4", "4 2 1", "4 x", "0 1", "4 2 1 2 1 2 1 2 1 2", "nan 1"})
        QVERIFY2(!OpenSWMM::Render::parseDashPattern(QLatin1String(text)), text);
    QCOMPARE(OpenSWMM::Render::formatDashPattern({4.0, 2.0, 0.5, 2.0}),
             QStringLiteral("4 2 0.5 2"));
}

QTEST_MAIN(TestFeatureSublayer)
#include "test_featuresublayer.moc"
