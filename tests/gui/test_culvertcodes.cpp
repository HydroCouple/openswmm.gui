/**
 * @file      test_culvertcodes.cpp
 * @brief     The culvert code catalog: every HDS-5 code's chart, scale and inlet geometry, and the
 *            barrel shapes it suits.
 *
 * Charts and nomograph scales are FHWA HDS-5, 3rd ed. (FHWA-HIF-12-026, 2012), Appendix A,
 * Table A.1 (current charts) and Table A.2 (discontinued charts, 2005 2nd edition); every one of
 * the 57 codes matches its row coefficient for coefficient against the engine's Culvert.cpp.
 * Barrel suitability follows the chart titles (Appendix C list): chart 55 "circular section
 * only", chart 56 "non-rectangular section only", charts 57-59 box culverts.
 * Workplan: workplans/CULVERT_CODE_EDITOR_2026-12-06.md
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QtTest>

#include "ui/properties/culvertcodes.h"

#include <openswmm/engine/openswmm_links.h>

#include <set>

namespace
{
QString groupOf(int code)
{
    for (const CulvertCodeInfo &c : culvertCodes())
        if (c.code == code)
            return QString::fromUtf8(c.group);
    return {};
}

QString labelOf(int code)
{
    for (const CulvertCodeInfo &c : culvertCodes())
        if (c.code == code)
            return QString::fromUtf8(c.label);
    return {};
}

std::set<int> range(int from, int to)
{
    std::set<int> codes;
    for (int c = from; c <= to; ++c)
        codes.insert(c);
    return codes;
}

std::set<int> unite(std::initializer_list<std::set<int>> parts)
{
    std::set<int> all;
    for (const auto &p : parts)
        all.insert(p.begin(), p.end());
    return all;
}
} // namespace

class TestCulvertCodes : public QObject
{
    Q_OBJECT

private slots:
    /*! One inlet per code, in code order, and lookup by code. */
    void inletsCoverEveryCode()
    {
        const auto &codes = culvertCodes();
        const auto &inlets = culvertInlets();
        QCOMPARE(int(inlets.size()), 57);
        QCOMPARE(inlets.size(), codes.size());
        for (size_t i = 0; i < inlets.size(); ++i) {
            QCOMPARE(inlets[i].code, int(i) + 1);
            QCOMPARE(inlets[i].code, codes[i].code);
            QVERIFY(culvertInlet(inlets[i].code) == &inlets[i]);
        }
        QVERIFY(culvertInlet(0) == nullptr);
        QVERIFY(culvertInlet(58) == nullptr);
        QVERIFY(culvertInlet(-1) == nullptr);
    }

    void chartsMatchHds5_data()
    {
        QTest::addColumn<int>("code");
        QTest::addColumn<QString>("chart");
        QTest::addColumn<QString>("scale");
        QTest::addColumn<bool>("discontinued");
        QTest::newRow("1") << 1 << QStringLiteral("1") << QStringLiteral("1") << false;
        QTest::newRow("2") << 2 << QStringLiteral("1") << QStringLiteral("2") << false;
        QTest::newRow("3") << 3 << QStringLiteral("1") << QStringLiteral("3") << false;
        QTest::newRow("4") << 4 << QStringLiteral("2") << QStringLiteral("1") << false;
        QTest::newRow("5") << 5 << QStringLiteral("2") << QStringLiteral("2") << false;
        QTest::newRow("6") << 6 << QStringLiteral("2") << QStringLiteral("3") << false;
        QTest::newRow("7") << 7 << QStringLiteral("3") << QStringLiteral("A") << false;
        QTest::newRow("8") << 8 << QStringLiteral("3") << QStringLiteral("B") << false;
        QTest::newRow("9") << 9 << QStringLiteral("8") << QStringLiteral("1") << false;
        QTest::newRow("10") << 10 << QStringLiteral("8") << QStringLiteral("2") << false;
        QTest::newRow("11") << 11 << QStringLiteral("8") << QStringLiteral("3") << false;
        QTest::newRow("12") << 12 << QStringLiteral("9") << QStringLiteral("1") << false;
        QTest::newRow("13") << 13 << QStringLiteral("9") << QStringLiteral("2") << false;
        QTest::newRow("14") << 14 << QStringLiteral("10") << QStringLiteral("1") << false;
        QTest::newRow("15") << 15 << QStringLiteral("10") << QStringLiteral("2") << false;
        QTest::newRow("16") << 16 << QStringLiteral("10") << QStringLiteral("3") << false;
        QTest::newRow("17") << 17 << QStringLiteral("11") << QStringLiteral("1") << false;
        QTest::newRow("18") << 18 << QStringLiteral("11") << QStringLiteral("2") << false;
        QTest::newRow("19") << 19 << QStringLiteral("11") << QStringLiteral("3") << false;
        QTest::newRow("20") << 20 << QStringLiteral("11") << QStringLiteral("4") << false;
        QTest::newRow("21") << 21 << QStringLiteral("12") << QStringLiteral("1") << false;
        QTest::newRow("22") << 22 << QStringLiteral("12") << QStringLiteral("2") << false;
        QTest::newRow("23") << 23 << QStringLiteral("12") << QStringLiteral("3") << false;
        QTest::newRow("24") << 24 << QStringLiteral("13") << QStringLiteral("1") << false;
        QTest::newRow("25") << 25 << QStringLiteral("13") << QStringLiteral("2") << false;
        QTest::newRow("26") << 26 << QStringLiteral("13") << QStringLiteral("3") << false;
        QTest::newRow("27") << 27 << QStringLiteral("16-19") << QStringLiteral("2") << true;
        QTest::newRow("28") << 28 << QStringLiteral("16-19") << QStringLiteral("3") << true;
        QTest::newRow("29") << 29 << QStringLiteral("16-19") << QStringLiteral("5") << true;
        QTest::newRow("30") << 30 << QStringLiteral("29") << QStringLiteral("1") << true;
        QTest::newRow("31") << 31 << QStringLiteral("29") << QStringLiteral("2") << true;
        QTest::newRow("32") << 32 << QStringLiteral("29") << QStringLiteral("3") << true;
        QTest::newRow("33") << 33 << QStringLiteral("30") << QStringLiteral("1") << true;
        QTest::newRow("34") << 34 << QStringLiteral("30") << QStringLiteral("2") << true;
        QTest::newRow("35") << 35 << QStringLiteral("30") << QStringLiteral("3") << true;
        QTest::newRow("36") << 36 << QStringLiteral("34") << QStringLiteral("1") << true;
        QTest::newRow("37") << 37 << QStringLiteral("34") << QStringLiteral("2") << true;
        QTest::newRow("38") << 38 << QStringLiteral("34") << QStringLiteral("3") << true;
        QTest::newRow("39") << 39 << QStringLiteral("35") << QStringLiteral("1") << true;
        QTest::newRow("40") << 40 << QStringLiteral("35") << QStringLiteral("2") << true;
        QTest::newRow("41") << 41 << QStringLiteral("35") << QStringLiteral("3") << true;
        QTest::newRow("42") << 42 << QStringLiteral("36") << QStringLiteral("1") << true;
        QTest::newRow("43") << 43 << QStringLiteral("36") << QStringLiteral("2") << true;
        QTest::newRow("44") << 44 << QStringLiteral("36") << QStringLiteral("3") << true;
        QTest::newRow("45") << 45 << QStringLiteral("41-43") << QStringLiteral("1") << true;
        QTest::newRow("46") << 46 << QStringLiteral("41-43") << QStringLiteral("2") << true;
        QTest::newRow("47") << 47 << QStringLiteral("41-43") << QStringLiteral("3") << true;
        QTest::newRow("48") << 48 << QStringLiteral("55") << QStringLiteral("1") << false;
        QTest::newRow("49") << 49 << QStringLiteral("55") << QStringLiteral("2") << false;
        QTest::newRow("50") << 50 << QStringLiteral("56") << QStringLiteral("1") << false;
        QTest::newRow("51") << 51 << QStringLiteral("56") << QStringLiteral("2") << false;
        QTest::newRow("52") << 52 << QStringLiteral("56") << QStringLiteral("3") << false;
        QTest::newRow("53") << 53 << QStringLiteral("57") << QStringLiteral("1") << false;
        QTest::newRow("54") << 54 << QStringLiteral("58") << QStringLiteral("1") << false;
        QTest::newRow("55") << 55 << QStringLiteral("58") << QStringLiteral("2") << false;
        QTest::newRow("56") << 56 << QStringLiteral("59") << QStringLiteral("1") << false;
        QTest::newRow("57") << 57 << QStringLiteral("59") << QStringLiteral("2") << false;
    }

    /*! The chart and nomograph scale each code's coefficients come from. */
    void chartsMatchHds5()
    {
        QFETCH(int, code);
        QFETCH(QString, chart);
        QFETCH(QString, scale);
        QFETCH(bool, discontinued);
        const CulvertInletInfo *inlet = culvertInlet(code);
        QVERIFY(inlet);
        QCOMPARE(QString::fromLatin1(inlet->chart), chart);
        QCOMPARE(QString::fromLatin1(inlet->scale), scale);
        QCOMPARE(inlet->discontinued, discontinued);
    }

    /*! Two labels carried slips from the legacy selector: HDS-5 Table A.1 gives code 12's top
     *  bevel as d = .043D and code 22's flare as 18.4 deg (the engine's comments agree). */
    void labelsMatchHds5()
    {
        QVERIFY2(labelOf(12).contains(QStringLiteral("0.043D")), qPrintable(labelOf(12)));
        QVERIFY2(!labelOf(12).contains(QStringLiteral(" 0.43D")), qPrintable(labelOf(12)));
        QVERIFY2(labelOf(22).startsWith(QStringLiteral("18.4 deg")), qPrintable(labelOf(22)));
    }

    /*! Each inlet's barrel and material follow its group, and its end and edge follow its HDS-5
     *  description. */
    void inletsAgreeWithTheirDescriptions()
    {
        for (const CulvertInletInfo &inlet : culvertInlets()) {
            const QString group = groupOf(inlet.code);
            const QString label = labelOf(inlet.code).toLower();
            const QString what = QStringLiteral("%1 (%2: %3)").arg(inlet.code).arg(group, label);

            if (group.startsWith(QStringLiteral("Circular")) ||
                group == QStringLiteral("Elliptical Inlet Face"))
                QVERIFY2(inlet.barrel == CulvertBarrel::Circular, qPrintable(what));
            else if (group.startsWith(QStringLiteral("Rectangular")) ||
                     group == QStringLiteral("Corrugated Metal Box"))
                QVERIFY2(inlet.barrel == CulvertBarrel::Box, qPrintable(what));
            else if (group.startsWith(QStringLiteral("Horizontal Ellipse")))
                QVERIFY2(inlet.barrel == CulvertBarrel::HorizontalEllipse, qPrintable(what));
            else if (group.startsWith(QStringLiteral("Vertical Ellipse")))
                QVERIFY2(inlet.barrel == CulvertBarrel::VerticalEllipse, qPrintable(what));
            else if (group.startsWith(QStringLiteral("Pipe Arch")))
                QVERIFY2(inlet.barrel == CulvertBarrel::PipeArch, qPrintable(what));
            else if (group.startsWith(QStringLiteral("Arch")))
                QVERIFY2(inlet.barrel == CulvertBarrel::Arch, qPrintable(what));
            else
                QFAIL(qPrintable(QStringLiteral("no barrel rule for ") + what));

            const bool metal = group.contains(QStringLiteral("Corrugated Metal"));
            QVERIFY2((inlet.material == CulvertMaterial::CorrugatedMetal) == metal,
                     qPrintable(what));

            const bool tapered = label.contains(QStringLiteral("tapered"));
            if (label.contains(QStringLiteral("side tapered")))
                QVERIFY2(inlet.end == CulvertEnd::SideTapered, qPrintable(what));
            else if (label.contains(QStringLiteral("slope tapered")))
                QVERIFY2(inlet.end == CulvertEnd::SlopeTapered, qPrintable(what));
            else if (tapered)
                QVERIFY2(inlet.end == CulvertEnd::TaperedThroat, qPrintable(what));
            else if (label.contains(QStringLiteral("skewed headwall")))
                QVERIFY2(inlet.end == CulvertEnd::SkewedHeadwall, qPrintable(what));
            else if (label.contains(QStringLiteral("flare")) ||
                     group.contains(QStringLiteral("Wingwalls")))
                QVERIFY2(inlet.end == CulvertEnd::FlaredWingwalls, qPrintable(what));
            else if (label.contains(QStringLiteral("projecting")))
                QVERIFY2(inlet.end == CulvertEnd::Projecting, qPrintable(what));
            else if (label.contains(QStringLiteral("mitered")))
                QVERIFY2(inlet.end == CulvertEnd::Mitered, qPrintable(what));
            else
                QVERIFY2(inlet.end == CulvertEnd::Headwall, qPrintable(what));

            // HDS-5 3.4.2: "Beveled edges or other favorable edge conditions".
            if (label.contains(QStringLiteral("more favorable edges")))
                QVERIFY2(inlet.edge == CulvertEdge::Bevel, qPrintable(what));
            else if (label.contains(QStringLiteral("groove")))
                QVERIFY2(inlet.edge == CulvertEdge::Groove, qPrintable(what));
            else if (label.contains(QStringLiteral("chamfer")) ||
                     group.contains(QStringLiteral("Chamfer at Top")))
                QVERIFY2(inlet.edge == CulvertEdge::Chamfer, qPrintable(what));
            else if (label.contains(QStringLiteral("bevel")) &&
                     !label.contains(QStringLiteral("no bevel")))
                QVERIFY2(inlet.edge == CulvertEdge::Bevel, qPrintable(what));
            else if (label.contains(QStringLiteral("thick wall")))
                QVERIFY2(inlet.edge == CulvertEdge::ThickWall, qPrintable(what));
            else if (inlet.material == CulvertMaterial::CorrugatedMetal &&
                     (inlet.end == CulvertEnd::Projecting || inlet.end == CulvertEnd::Mitered))
                QVERIFY2(inlet.edge == CulvertEdge::ThinWall, qPrintable(what));
            else if (label.contains(QStringLiteral("thin edge")))
                QVERIFY2(inlet.edge == CulvertEdge::ThinWall, qPrintable(what));
            else
                QVERIFY2(inlet.edge == CulvertEdge::Square, qPrintable(what));

            QVERIFY2(inlet.roughThroat == (inlet.code == 49), qPrintable(what));
            QVERIFY2(inlet.offsetWingwalls == (inlet.code >= 24 && inlet.code <= 26),
                     qPrintable(what));
            const bool topOnly =
                (inlet.code >= 12 && inlet.code <= 13) || (inlet.code >= 21 && inlet.code <= 26);
            QVERIFY2(inlet.topBevel == topOnly, qPrintable(what));
        }
    }

    void anglesMatchHds5_data()
    {
        QTest::addColumn<int>("code");
        QTest::addColumn<int>("flare");
        QTest::addColumn<double>("flareFrom");
        QTest::addColumn<double>("flareTo");
        QTest::addColumn<double>("skewFrom");
        QTest::addColumn<double>("skewTo");
        QTest::addColumn<double>("edgeAngle");
        const int none = int(CulvertFlare::None), fixed = int(CulvertFlare::Fixed),
                  span = int(CulvertFlare::Range), either = int(CulvertFlare::Either);
        // Wingwalls (charts 8, 9, 12, 13).
        QTest::newRow("9 30-75") << 9 << span << 30.0 << 75.0 << 0.0 << 0.0 << 0.0;
        QTest::newRow("10 90 or 15") << 10 << either << 15.0 << 90.0 << 0.0 << 0.0 << 0.0;
        QTest::newRow("11 0") << 11 << fixed << 0.0 << 0.0 << 0.0 << 0.0 << 0.0;
        QTest::newRow("12 45") << 12 << fixed << 45.0 << 45.0 << 0.0 << 0.0 << 0.0;
        QTest::newRow("13 18-33.7") << 13 << span << 18.0 << 33.7 << 0.0 << 0.0 << 0.0;
        QTest::newRow("21 45") << 21 << fixed << 45.0 << 45.0 << 0.0 << 0.0 << 0.0;
        QTest::newRow("22 18.4") << 22 << fixed << 18.4 << 18.4 << 0.0 << 0.0 << 0.0;
        QTest::newRow("23 18.4 skew 30") << 23 << fixed << 18.4 << 18.4 << 30.0 << 30.0 << 0.0;
        QTest::newRow("24 45") << 24 << fixed << 45.0 << 45.0 << 0.0 << 0.0 << 0.0;
        QTest::newRow("25 33.7") << 25 << fixed << 33.7 << 33.7 << 0.0 << 0.0 << 0.0;
        QTest::newRow("26 18.4") << 26 << fixed << 18.4 << 18.4 << 0.0 << 0.0 << 0.0;
        // Skewed headwalls (chart 11).
        QTest::newRow("17 skew 45") << 17 << none << 0.0 << 0.0 << 45.0 << 45.0 << 0.0;
        QTest::newRow("18 skew 30") << 18 << none << 0.0 << 0.0 << 30.0 << 30.0 << 0.0;
        QTest::newRow("19 skew 15") << 19 << none << 0.0 << 0.0 << 15.0 << 15.0 << 0.0;
        QTest::newRow("20 skew 10-45") << 20 << none << 0.0 << 0.0 << 10.0 << 45.0 << 45.0;
        // Bevels.
        QTest::newRow("7 bevel 45") << 7 << none << 0.0 << 0.0 << 0.0 << 0.0 << 45.0;
        QTest::newRow("8 bevel 33.7") << 8 << none << 0.0 << 0.0 << 0.0 << 0.0 << 33.7;
        QTest::newRow("15 bevel 45") << 15 << none << 0.0 << 0.0 << 0.0 << 0.0 << 45.0;
        QTest::newRow("16 bevel 33.7") << 16 << none << 0.0 << 0.0 << 0.0 << 0.0 << 33.7;
        QTest::newRow("41 bevel 33.7") << 41 << none << 0.0 << 0.0 << 0.0 << 0.0 << 33.7;
        QTest::newRow("44 bevel 33.7") << 44 << none << 0.0 << 0.0 << 0.0 << 0.0 << 33.7;
        // A plain code has neither.
        QTest::newRow("1 plain") << 1 << none << 0.0 << 0.0 << 0.0 << 0.0 << 0.0;
    }

    /*! Wingwall flare, skew and bevel angles from the HDS-5 descriptions. */
    void anglesMatchHds5()
    {
        QFETCH(int, code);
        QFETCH(int, flare);
        QFETCH(double, flareFrom);
        QFETCH(double, flareTo);
        QFETCH(double, skewFrom);
        QFETCH(double, skewTo);
        QFETCH(double, edgeAngle);
        const CulvertInletInfo *inlet = culvertInlet(code);
        QVERIFY(inlet);
        QCOMPARE(int(inlet->flare), flare);
        QCOMPARE(inlet->flareFromDeg, flareFrom);
        QCOMPARE(inlet->flareToDeg, flareTo);
        QCOMPARE(inlet->skewFromDeg, skewFrom);
        QCOMPARE(inlet->skewToDeg, skewTo);
        QCOMPARE(inlet->edgeAngleDeg, edgeAngle);
    }

    void codesSuitTheirBarrels_data()
    {
        QTest::addColumn<int>("shape");
        QTest::addColumn<QList<int>>("suited");
        const auto row = [](const char *name, int shape, const std::set<int> &codes) {
            QTest::newRow(name) << shape << QList<int>(codes.begin(), codes.end());
        };
        const auto face = range(50, 52);
        const auto circular = unite({range(1, 8), range(48, 49), face});
        row("CIRCULAR", SWMM_XSECT_CIRCULAR, circular);
        row("FILLED_CIRCULAR", SWMM_XSECT_FILLED_CIRCULAR, circular);
        row("FORCE_MAIN", SWMM_XSECT_FORCE_MAIN, circular);
        row("RECT_CLOSED", SWMM_XSECT_RECT_CLOSED, unite({range(9, 29), range(53, 57)}));
        row("HORIZ_ELLIPSE", SWMM_XSECT_HORIZ_ELLIPSE, unite({range(30, 32), face}));
        row("VERT_ELLIPSE", SWMM_XSECT_VERT_ELLIPSE, unite({range(33, 35), face}));
        row("ARCH", SWMM_XSECT_ARCH, unite({range(36, 47), face}));
        row("RECT_OPEN", SWMM_XSECT_RECT_OPEN, {});
        row("TRAPEZOIDAL", SWMM_XSECT_TRAPEZOIDAL, {});
        row("EGGSHAPED", SWMM_XSECT_EGGSHAPED, {});
        row("IRREGULAR", SWMM_XSECT_IRREGULAR, {});
    }

    /*! The codes whose HDS-5 chart is for a barrel like the conduit's; code 0 suits nothing. */
    void codesSuitTheirBarrels()
    {
        QFETCH(int, shape);
        QFETCH(QList<int>, suited);
        QList<int> got;
        for (int code = 0; code <= 58; ++code)
            if (culvertCodeSuitsShape(code, shape))
                got << code;
        QCOMPARE(got, suited);
    }
};

QTEST_MAIN(TestCulvertCodes)
#include "test_culvertcodes.moc"
