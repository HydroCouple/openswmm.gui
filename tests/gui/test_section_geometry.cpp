/**
 * @file      test_section_geometry.cpp
 * @brief     Section geometry editor model (issue #15, Phase 2): provider, undo commands,
 *            vertex table model and registry, with every computed number from the engine; and
 *            (Phase 5b) a saved curve rebuilds the links drawn from it.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The registry cases open tests/gui/data/section_geometry/polygon_sections.inp and write
 * section_geometry/registry_saved_out.inp under SWMMVIS_GUI_TEST_DATA, for review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "sectiongeometry/sectionconversion.h"
#include "sectiongeometry/sectiongeometryprovider.h"
#include "sectiongeometry/sectiongeometryregistry.h"
#include "sectiongeometry/sectiongeometryundocommands.h"
#include "ui/models/sectionvertextablemodel.h"

#include <openswmm/engine/openswmm_edit.h>
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_tables.h>
#include <openswmm/engine/openswmm_xsect.h>

#include <QDir>
#include <QFile>
#include <QSet>
#include <QSignalSpy>
#include <QTest>
#include <QUndoStack>

#include <algorithm>
#include <cmath>
#include <limits>

using openswmmvis::sectiongeometry::BulkSetVerticesCommand;
using openswmmvis::sectiongeometry::DeleteVerticesCommand;
using openswmmvis::sectiongeometry::InsertVertexCommand;
using openswmmvis::sectiongeometry::MoveVertexCommand;
using openswmmvis::sectiongeometry::SectionDepthProperties;
using openswmmvis::sectiongeometry::SectionFullProperties;
using openswmmvis::sectiongeometry::SectionGeometryProvider;
using openswmmvis::sectiongeometry::SectionGeometryRegistry;
using openswmmvis::sectiongeometry::SectionVertex;
using openswmmvis::sectiongeometry::SetArcRadiusCommand;
using openswmmvis::sectiongeometry::SetBulgeCommand;
using openswmmvis::sectiongeometry::SetSectionFlagsCommand;
using openswmmvis::ui::SectionVertexTableModel;

namespace sg = openswmmvis::sectiongeometry;

namespace
{

constexpr double kPi = 3.14159265358979323846;
const double kQuarterBulge = std::tan(kPi / 8.0); // a 90-degree arc

/*! A closed square of side \p s with its invert at the origin, counter-clockwise. */
QVector<SectionVertex> square(double s = 1.0)
{
    return {{0.0, 0.0, 0.0}, {s, 0.0, 0.0}, {s, s, 0.0}, {0.0, s, 0.0}};
}

/*! A circle of radius \p r drawn as four quarter arcs (the fixture's PCIRC). */
QVector<SectionVertex> circle4(double r)
{
    return {{r, 0.0, kQuarterBulge},
            {0.0, r, kQuarterBulge},
            {-r, 0.0, kQuarterBulge},
            {0.0, -r, kQuarterBulge}};
}

/*! A U-shaped channel 4.8 wide and 4.8 deep (the fixture's PCHAN). */
QVector<SectionVertex> channel()
{
    return {{-2.4, 4.8, 0.0}, {-2.4, 0.0, 0.0}, {2.4, 0.0, 0.0}, {2.4, 4.8, 0.0}};
}

/*! A bow tie: chord 0 ((0,0)-(1,1)) crosses chord 2 ((1,0)-(0,1)). */
QVector<SectionVertex> bowTie()
{
    return {{0.0, 0.0, 0.0}, {1.0, 1.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}};
}

/*! A regular \p n-gon of radius \p r with straight sides. */
QVector<SectionVertex> polygonCircle(int n, double r)
{
    QVector<SectionVertex> v;
    for (int i = 0; i < n; ++i) {
        const double a = 2.0 * kPi * i / n;
        v.push_back({r * std::cos(a), r * std::sin(a), 0.0});
    }
    return v;
}

bool close(double a, double b, double relTol = 1e-9)
{
    return std::abs(a - b) <= relTol * std::max({1.0, std::abs(a), std::abs(b)});
}

/*! Engine handle opened on the registry fixture, destroyed on scope exit. */
struct FixtureEngine {
    SWMM_Engine eng = nullptr;
    FixtureEngine()
    {
        const QString dir = qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."));
        const QByteArray inp =
            QDir(dir).filePath(QStringLiteral("section_geometry/polygon_sections.inp")).toUtf8();
        eng = swmm_engine_create();
        if (eng && swmm_engine_open(eng, inp.constData(), nullptr, nullptr, nullptr) != SWMM_OK) {
            qWarning() << "fixture did not open:" << swmm_get_last_error_msg(eng);
            swmm_engine_destroy(eng);
            eng = nullptr;
        }
    }
    ~FixtureEngine()
    {
        if (eng) {
            swmm_engine_close(eng);
            swmm_engine_destroy(eng);
        }
    }
    FixtureEngine(const FixtureEngine &) = delete;
    FixtureEngine &operator=(const FixtureEngine &) = delete;
};

/*! Index of the curve \p name with table type \p type in \p eng, or -1. */
int tableIndexOfType(SWMM_Engine eng, const char *name, int type)
{
    const int n = swmm_table_count(eng);
    for (int i = 0; i < n; ++i) {
        int t = -1;
        const char *id = swmm_table_id(eng, i);
        if (swmm_table_get_type(eng, i, &t) == SWMM_OK && t == type && id &&
            QString::fromUtf8(id).compare(QString::fromUtf8(name), Qt::CaseInsensitive) == 0)
            return i;
    }
    return -1;
}

constexpr int kXpolygonType = 13;

/*! Full depth of link \p link's compiled section in \p eng, or -1. */
double linkFullDepth(SWMM_Engine eng, const char *link)
{
    SWMM_XSect h = nullptr;
    if (swmm_link_create_xsect(eng, swmm_link_index(eng, link), &h) != SWMM_OK)
        return -1.0;
    double y = 0, a = 0, r = 0, w = 0, s = 0, am = 0;
    swmm_xsect_full_properties(h, &y, &a, &r, &w, &s, &am);
    swmm_xsect_free(h);
    return y;
}

/*! A circle of radius \p r drawn the way XsectSampler::outline draws a section: \p n
 *  cosine-spaced depths up the right side, then mirrored down the left, invert at y = 0; the
 *  invert and the crown come twice (once per side). */
QVector<SectionVertex> sampledCircle(int n, double r)
{
    QVector<SectionVertex> right;
    for (int k = 0; k <= n; ++k) {
        const double y = r * (1.0 - std::cos(kPi * k / n));
        right.push_back({std::sqrt(std::max(0.0, r * r - (y - r) * (y - r))), y, 0.0});
    }
    QVector<SectionVertex> ring = right;
    for (int k = n; k >= 0; --k)
        ring.push_back({-right[k].x, right[k].y, 0.0});
    return ring;
}

/*! True when the engine compiles \p v at scale 1, closed or, with \p open, as a channel. */
bool compiles(const QVector<SectionVertex> &v, bool open)
{
    SectionGeometryProvider p(QStringLiteral("C"));
    return p.setAllVertices(v) && p.setSectionFlags(1.0, open) && p.validation().ok();
}

} // namespace

class TestSectionGeometry : public QObject
{
    Q_OBJECT

private slots:
    // ── Geometry helpers ────────────────────────────────────────────────────

    void arcGeometryHelpers()
    {
        const SectionVertex a{0.6, 0.0, kQuarterBulge}, b{0.0, 0.6, 0.0};
        QVERIFY(close(sg::chordLength(a, b), 0.6 * std::sqrt(2.0)));
        QVERIFY(close(sg::arcRadius(a, b), 0.6));
        QVERIFY(close(sg::segmentLength(a, b), 0.6 * kPi / 2.0));

        const SectionVertex s0{0.0, 0.0, 0.0}, s1{3.0, 4.0, 0.0};
        QVERIFY(std::isinf(sg::arcRadius(s0, s1)));
        QVERIFY(close(sg::segmentLength(s0, s1), 5.0));

        double bulge = 0.0;
        QVERIFY(sg::bulgeForRadius(0.6 * std::sqrt(2.0), 0.6, 1.0, &bulge));
        QVERIFY(close(bulge, kQuarterBulge));
        QVERIFY(sg::bulgeForRadius(2.0, 1.0, -1.0, &bulge)); // a semicircle, turning right
        QVERIFY(close(bulge, -1.0));
        QVERIFY(!sg::bulgeForRadius(2.0, 0.99, 1.0, &bulge)); // shorter than half the chord
        QVERIFY(!sg::bulgeForRadius(0.0, 1.0, 1.0, &bulge));  // no chord
    }

    // ── Provider: engine-backed state ───────────────────────────────────────

    void newProviderHasNoSectionAndSaysWhy()
    {
        SectionGeometryProvider p(QStringLiteral("P"));
        QCOMPARE(p.vertexCount(), 0);
        QCOMPARE(p.validation().code, 1);
        QCOMPARE(p.validation().codeName, QStringLiteral("TOO_FEW_POINTS"));
        QVERIFY(!p.validation().message.isEmpty());
        QVERIFY(!p.hasSection());
        SectionFullProperties full;
        QVERIFY(!p.fullProperties(&full));
    }

    void squareCompilesAndMatchesTheEngine()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        QVERIFY(p.validation().ok());
        QVERIFY(p.validation().piecesUsed > 0);
        QVERIFY(p.validation().piecesMax >= p.validation().piecesUsed);
        QVERIFY(p.hasSection());

        SectionFullProperties full;
        QVERIFY(p.fullProperties(&full));
        QVERIFY(close(full.depth, 1.0, 1e-6));
        QVERIFY(close(full.area, 1.0, 1e-6));
        QVERIFY(close(full.maxWidth, 1.0, 1e-6));

        SectionDepthProperties half;
        QVERIFY(p.propertiesAtDepth(0.5, &half));
        QVERIFY(close(half.area, 0.5, 1e-6));
        QVERIFY(close(half.width, 1.0, 1e-6));
        QVERIFY(close(half.hydraulicRadius, 0.25, 1e-6));

        // The numbers are the engine's own: equal to a section built directly.
        const auto v = square();
        QVector<double> x, y, b;
        for (const auto &s : v) {
            x << s.x;
            y << s.y;
            b << s.bulge;
        }
        SWMM_XSect h = nullptr;
        QCOMPARE(swmm_xsect_create_polygon(x.constData(), y.constData(), b.constData(), 4, 1.0, 0,
                                           SWMM_UNITS_US, &h),
                 SWMM_OK);
        double a = 0, w = 0, r = 0;
        swmm_xsect_area_of_depth(h, 0.5, &a);
        swmm_xsect_width_of_depth(h, 0.5, &w);
        swmm_xsect_hydrad_of_depth(h, 0.5, &r);
        double yf = 0, af = 0;
        swmm_xsect_full_properties(h, &yf, &af, nullptr, nullptr, nullptr, nullptr);
        swmm_xsect_free(h);
        QCOMPARE(half.area, a);
        QCOMPARE(half.width, w);
        QCOMPARE(half.hydraulicRadius, r);
        QCOMPARE(full.depth, yf);
        QCOMPARE(full.area, af);
    }

    void quarterArcCircleMatchesTheTrueCircle()
    {
        SectionGeometryProvider p(QStringLiteral("CIRC"));
        QVERIFY(p.setAllVertices(circle4(0.6)));
        QVERIFY(p.validation().ok());
        SectionFullProperties full;
        QVERIFY(p.fullProperties(&full));
        QVERIFY(close(full.depth, 1.2, 1e-9));
        QVERIFY(close(full.area, kPi * 0.36, 1e-6));
        SectionDepthProperties half;
        QVERIFY(p.propertiesAtDepth(0.6, &half));
        QVERIFY(close(half.area, kPi * 0.18, 1e-6));
        QVERIFY(close(half.width, 1.2, 1e-6));
    }

    void scaleAndOpenFlagChangeTheSection()
    {
        SectionGeometryProvider p(QStringLiteral("CIRC"));
        QVERIFY(p.setAllVertices(circle4(0.6)));
        QSignalSpy flags(&p, &SectionGeometryProvider::flagsChanged);
        QSignalSpy section(&p, &SectionGeometryProvider::sectionChanged);
        QVERIFY(p.setSectionFlags(0.5, false));
        QCOMPARE(flags.count(), 1);
        QCOMPARE(section.count(), 1);
        QCOMPARE(p.scale(), 0.5);
        SectionFullProperties full;
        QVERIFY(p.fullProperties(&full));
        QVERIFY(close(full.depth, 0.6, 1e-9));
        QVERIFY(close(full.area, kPi * 0.09, 1e-6));

        // The open flag leaves the top out of the wetted perimeter.
        SectionGeometryProvider c(QStringLiteral("CHAN"));
        QVERIFY(c.setAllVertices(channel()));
        QVERIFY(c.fullProperties(&full));
        QVERIFY(close(full.hydraulicRadius, 23.04 / 19.2, 1e-6));
        QVERIFY(c.setSectionFlags(1.0, true));
        QVERIFY(c.isOpen());
        QVERIFY(c.fullProperties(&full));
        QVERIFY(close(full.depth, 4.8, 1e-9));
        QVERIFY(close(full.hydraulicRadius, 23.04 / 14.4, 1e-6));
    }

    void unitSystemReachesTheSection()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QCOMPARE(p.unitSystem(), int(SWMM_UNITS_US));
        QVERIFY(p.setAllVertices(square(2.0)));
        QSignalSpy section(&p, &SectionGeometryProvider::sectionChanged);
        QVERIFY(p.setUnitSystem(SWMM_UNITS_SI));
        QCOMPARE(p.unitSystem(), int(SWMM_UNITS_SI));
        QCOMPARE(section.count(), 1);
        QVERIFY(!p.setUnitSystem(7));
        QCOMPARE(p.unitSystem(), int(SWMM_UNITS_SI));
        // Lengths stay in the given units either way.
        SectionFullProperties full;
        QVERIFY(p.fullProperties(&full));
        QVERIFY(close(full.area, 4.0, 1e-6));
    }

    // ── Provider: what it refuses and what it reports ───────────────────────

    void structuralRefusalsLeaveStateUnchanged()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        const auto before = p.params();
        QSignalSpy rejected(&p, &SectionGeometryProvider::mutationRejected);
        QSignalSpy changed(&p, &SectionGeometryProvider::verticesChanged);
        QSignalSpy section(&p, &SectionGeometryProvider::sectionChanged);
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();

        auto bad = square();
        bad[1].x = nan;
        QString reason;
        QVERIFY(!p.setAllVertices(bad, &reason));
        QVERIFY(!reason.isEmpty());
        QVERIFY(!p.setVertexAt(4, 0.0, 0.0));
        QVERIFY(!p.setVertexAt(-1, 0.0, 0.0));
        QVERIFY(!p.setVertexAt(1, inf, 0.0));
        QVERIFY(!p.setBulgeAt(0, 1.5));
        QVERIFY(!p.setBulgeAt(0, nan));
        QVERIFY(!p.setArcRadiusAt(0, 0.4)); // the side is 1 long: a radius needs >= 0.5
        QCOMPARE(p.insertVertex(5, {0.5, 0.5, 0.0}), -1);
        QCOMPARE(p.insertVertex(1, {0.5, nan, 0.0}), -1);
        QVERIFY(!p.setSectionFlags(0.0, false));
        QVERIFY(!p.setSectionFlags(-1.0, false));
        QVERIFY(!p.setSectionFlags(inf, false));
        auto badParams = before;
        badParams.vertices[0].bulge = -1.01;
        QVERIFY(!p.setParams(badParams));

        QCOMPARE(rejected.count(), 13);
        QCOMPARE(changed.count(), 0);
        QCOMPARE(section.count(), 0);
        QVERIFY(p.params() == before);
    }

    void geometricInvalidityIsStateNotRefusal()
    {
        SectionGeometryProvider p(QStringLiteral("BAD"));
        QSignalSpy rejected(&p, &SectionGeometryProvider::mutationRejected);

        QVERIFY(p.setAllVertices(bowTie()));
        QCOMPARE(p.validation().code, 2);
        QCOMPARE(p.validation().codeName, QStringLiteral("SELF_INTERSECTING"));
        QCOMPARE((QSet<int>{p.validation().element, p.validation().partner}), (QSet<int>{0, 2}));
        QVERIFY(!p.validation().message.isEmpty());
        QVERIFY(!p.hasSection());
        SectionDepthProperties d;
        QVERIFY(!p.propertiesAtDepth(0.5, &d));

        QVERIFY(p.setAllVertices({{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}}));
        QCOMPARE(p.validation().code, 1);
        QVERIFY(p.setAllVertices({{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {2.0, 0.0, 0.0}}));
        QCOMPARE(p.validation().code, 3);

        QCOMPARE(rejected.count(), 0);

        // Fixing it brings the section back.
        QVERIFY(p.setAllVertices(square()));
        QVERIFY(p.validation().ok());
        QVERIFY(p.hasSection());
    }

    void pieceBudgetIsReported()
    {
        SectionGeometryProvider p(QStringLiteral("MANY"));
        QVERIFY(p.setAllVertices(polygonCircle(64, 1.0)));
        QCOMPARE(p.validation().codeName, QStringLiteral("PIECES_EXHAUSTED"));
        QVERIFY(p.validation().piecesMax > 0);
        QVERIFY(!p.hasSection());
        QVERIFY(!p.validation().message.isEmpty());
    }

    void signalsDescribeEachMutation()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        QSignalSpy changed(&p, &SectionGeometryProvider::verticesChanged);
        QSignalSpy inserted(&p, &SectionGeometryProvider::verticesInserted);
        QSignalSpy removed(&p, &SectionGeometryProvider::verticesRemoved);
        QSignalSpy section(&p, &SectionGeometryProvider::sectionChanged);

        QVERIFY(p.setVertexAt(2, 1.5, 1.0));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(changed.at(0).at(0).toInt(), 2);
        QCOMPARE(changed.at(0).at(1).toInt(), 1);
        QCOMPARE(section.count(), 1);

        QVERIFY(p.setVertexAt(2, 1.5, 1.0)); // the same value: nothing happens
        QCOMPARE(changed.count(), 1);
        QCOMPARE(section.count(), 1);

        QVERIFY(p.setBulgeAt(1, 0.2));
        QCOMPARE(changed.count(), 2);
        QCOMPARE(changed.at(1).at(0).toInt(), 1);
        QCOMPARE(p.vertexAt(1).bulge, 0.2);

        QCOMPARE(p.insertVertex(4, {-0.5, 0.5, 0.0}), 4); // at the end
        QCOMPARE(inserted.count(), 1);
        QCOMPARE(inserted.at(0).at(0).toInt(), 4);
        QCOMPARE(p.vertexCount(), 5);
        QCOMPARE(section.count(), 3);

        p.removeVerticesAt({0, 2, 2, 99});
        QCOMPARE(removed.count(), 2);
        QCOMPARE(removed.at(0).at(0).toInt(), 2); // highest first
        QCOMPARE(removed.at(1).at(0).toInt(), 0);
        QCOMPARE(p.vertexCount(), 3);
        QCOMPARE(section.count(), 4); // one recompute for the whole removal

        p.removeVerticesAt({99});
        QCOMPARE(section.count(), 4);
    }

    void paramsRoundTrip()
    {
        SectionGeometryProvider p(QStringLiteral("CIRC"));
        QVERIFY(p.setAllVertices(circle4(0.6)));
        QVERIFY(p.setSectionFlags(2.0, true));
        const auto before = p.params();
        QCOMPARE(before.vertices.size(), 4);
        QCOMPARE(before.scale, 2.0);
        QVERIFY(before.open);

        QSignalSpy section(&p, &SectionGeometryProvider::sectionChanged);
        QVERIFY(p.setParams(before)); // unchanged: silent
        QCOMPARE(section.count(), 0);

        auto other = before;
        other.vertices = square();
        other.open = false;
        QSignalSpy removed(&p, &SectionGeometryProvider::verticesRemoved);
        QSignalSpy inserted(&p, &SectionGeometryProvider::verticesInserted);
        QSignalSpy flags(&p, &SectionGeometryProvider::flagsChanged);
        QVERIFY(p.setParams(other));
        QVERIFY(p.params() == other);
        QCOMPARE(removed.count(), 1);
        QCOMPARE(inserted.count(), 1);
        QCOMPARE(flags.count(), 1);
        QCOMPARE(section.count(), 1);

        auto nearly = other;
        nearly.vertices[2].x += 1e-12;
        QVERIFY(!(nearly == other));
        QVERIFY(nearly.sameAs(other, 1e-9));
        QVERIFY(!nearly.sameAs(other, 0.0));
    }

    // ── Undo commands ───────────────────────────────────────────────────────

    void moveVertexCommandFollowsTheDragPattern()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        const auto original = p.params();
        QUndoStack stack;

        // A drag moves the vertex live, then pushes one command on release.
        QVERIFY(p.setVertexAt(2, 1.2, 1.1));
        QVERIFY(p.setVertexAt(2, 1.4, 1.3));
        stack.push(new MoveVertexCommand(&p, 2, 1.0, 1.0, 1.4, 1.3));
        QCOMPARE(stack.count(), 1);
        QCOMPARE(p.vertexAt(2).x, 1.4);

        stack.undo();
        QVERIFY(p.params() == original);
        stack.redo();
        QCOMPARE(p.vertexAt(2).x, 1.4);
        QCOMPARE(p.vertexAt(2).y, 1.3);
    }

    void insertAndDeleteCommandsRestoreExactly()
    {
        SectionGeometryProvider p(QStringLiteral("CIRC"));
        QVERIFY(p.setAllVertices(circle4(0.6)));
        const auto original = p.params();
        QUndoStack stack;

        auto *ins = new InsertVertexCommand(&p, 1, {0.5, 0.5, 0.1});
        stack.push(ins);
        QCOMPARE(p.vertexCount(), 5);
        QCOMPARE(p.vertexAt(1).bulge, 0.1);
        stack.undo();
        QVERIFY(p.params() == original);
        stack.redo();
        QCOMPARE(p.vertexCount(), 5);
        stack.undo();

        stack.push(new DeleteVerticesCommand(&p, {3, 0, 3}));
        QCOMPARE(p.vertexCount(), 2);
        QCOMPARE(p.vertexAt(0).y, 0.6);
        stack.undo();
        QVERIFY(p.params() == original); // bulges come back too
        stack.redo();
        QCOMPARE(p.vertexCount(), 2);
    }

    void bulgeRadiusFlagsAndBulkCommands()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        const auto original = p.params();
        QUndoStack stack;

        stack.push(new SetBulgeCommand(&p, 0, 0.5));
        QCOMPARE(p.vertexAt(0).bulge, 0.5);
        stack.undo();
        QVERIFY(p.params() == original);
        stack.redo();

        stack.push(new SetArcRadiusCommand(&p, 1, 0.5)); // a semicircle on a side of 1
        QVERIFY(close(p.vertexAt(1).bulge, 1.0));
        stack.undo();
        QCOMPARE(p.vertexAt(1).bulge, 0.0);
        stack.redo();

        stack.push(new SetSectionFlagsCommand(&p, 2.0, true));
        QCOMPARE(p.scale(), 2.0);
        QVERIFY(p.isOpen());
        stack.undo();
        QCOMPARE(p.scale(), 1.0);
        QVERIFY(!p.isOpen());
        stack.redo();

        stack.push(new BulkSetVerticesCommand(&p, circle4(0.6), QStringLiteral("Replace")));
        QCOMPARE(stack.undoText(), QStringLiteral("Replace"));
        QCOMPARE(p.vertexCount(), 4);
        QCOMPARE(p.vertexAt(0).x, 0.6);

        while (stack.canUndo())
            stack.undo();
        QVERIFY(p.params() == original);
    }

    void refusedCommandsLeaveNoUndoStep()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        const auto original = p.params();
        QUndoStack stack;
        auto bad = square();
        bad[0].y = std::numeric_limits<double>::infinity();

        stack.push(new SetBulgeCommand(&p, 0, 2.0));
        stack.push(new SetArcRadiusCommand(&p, 0, 0.1));
        stack.push(new MoveVertexCommand(&p, 99, 0.0, 0.0, 1.0, 1.0));
        stack.push(new SetSectionFlagsCommand(&p, -1.0, false));
        stack.push(new BulkSetVerticesCommand(&p, bad, QStringLiteral("Bad")));
        stack.push(new InsertVertexCommand(&p, 99, {0.5, 0.5, 0.0}));
        stack.push(new DeleteVerticesCommand(&p, {99}));
        QCOMPARE(stack.count(), 0);
        QVERIFY(p.params() == original);
    }

    // ── Vertex table model ──────────────────────────────────────────────────

    void tableShowsVerticesAndDerivedColumns()
    {
        SectionGeometryProvider p(QStringLiteral("CIRC"));
        QVERIFY(p.setAllVertices(circle4(0.6)));
        SectionVertexTableModel m;
        m.setProvider(&p);
        m.setUnitsSuffix(QStringLiteral("(m)"));
        QCOMPARE(m.rowCount(), 4);
        QCOMPARE(m.columnCount(), int(SectionVertexTableModel::ColumnCount));

        using C = SectionVertexTableModel;
        QCOMPARE(m.data(m.index(1, C::X)).toDouble(), 0.0);
        QCOMPARE(m.data(m.index(1, C::Y)).toDouble(), 0.6);
        QCOMPARE(m.data(m.index(1, C::Bulge)).toDouble(), kQuarterBulge);
        QVERIFY(close(m.data(m.index(0, C::ArcRadius)).toDouble(), 0.6));
        QVERIFY(close(m.data(m.index(3, C::SegmentLength)).toDouble(), 0.3 * kPi)); // wraps to 0

        QCOMPARE(m.headerData(C::X, Qt::Horizontal).toString(), QStringLiteral("X (m)"));
        QCOMPARE(m.headerData(C::Bulge, Qt::Horizontal).toString(), QStringLiteral("Bulge"));
        QCOMPARE(m.headerData(C::ArcRadius, Qt::Horizontal).toString(),
                 QStringLiteral("Arc radius (m)"));
        QCOMPARE(m.headerData(0, Qt::Vertical).toInt(), 1);
        QVERIFY(m.flags(m.index(0, C::X)) & Qt::ItemIsEditable);
        QVERIFY(m.flags(m.index(0, C::ArcRadius)) & Qt::ItemIsEditable);
        QVERIFY(!(m.flags(m.index(0, C::SegmentLength)) & Qt::ItemIsEditable));

        SectionGeometryProvider sq(QStringLiteral("SQ"));
        QVERIFY(sq.setAllVertices(square()));
        m.setProvider(&sq);
        QCOMPARE(m.rowCount(), 4);
        QVERIFY(!m.data(m.index(0, C::ArcRadius)).isValid()); // a straight side has none
        QCOMPARE(m.data(m.index(0, C::SegmentLength)).toDouble(), 1.0);
    }

    void tableEditsReachTheProvider()
    {
        using C = SectionVertexTableModel;
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionVertexTableModel m;
        m.setProvider(&p);
        QSignalSpy rejected(&p, &SectionGeometryProvider::mutationRejected);

        QVERIFY(m.setData(m.index(1, C::X), 1.25));
        QCOMPARE(p.vertexAt(1).x, 1.25);
        QVERIFY(m.setData(m.index(1, C::Y), -0.1));
        QCOMPARE(p.vertexAt(1).y, -0.1);
        QVERIFY(m.setData(m.index(2, C::Bulge), -0.3));
        QCOMPARE(p.vertexAt(2).bulge, -0.3);

        QVERIFY(m.setData(m.index(3, C::ArcRadius), 0.5)); // side 3 is 1 long: a semicircle
        QVERIFY(close(p.vertexAt(3).bulge, 1.0));
        QVERIFY(!m.setData(m.index(3, C::ArcRadius), 0.4));
        QCOMPARE(rejected.count(), 1);
        QVERIFY(!m.setData(m.index(0, C::X), QStringLiteral("abc")));
        QVERIFY(!m.setData(m.index(0, C::SegmentLength), 2.0));
    }

    void tableEditsBecomeUndoSteps()
    {
        using C = SectionVertexTableModel;
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        const auto original = p.params();
        QUndoStack stack;
        SectionVertexTableModel m;
        m.setProvider(&p);
        m.setUndoStack(&stack);

        QVERIFY(m.setData(m.index(1, C::X), 1.25));
        QVERIFY(m.setData(m.index(2, C::Bulge), 0.4));
        QVERIFY(m.setData(m.index(3, C::ArcRadius), 0.5));
        QCOMPARE(stack.count(), 3);
        QVERIFY(m.setData(m.index(1, C::X), 1.25)); // the same value: no step
        QCOMPARE(stack.count(), 3);
        QVERIFY(!m.setData(m.index(3, C::ArcRadius), 0.2));
        QVERIFY(!m.setData(m.index(0, C::Bulge), 3.0));
        QCOMPARE(stack.count(), 3);

        while (stack.canUndo())
            stack.undo();
        QVERIFY(p.params() == original);
    }

    void movingAVertexRefreshesItsNeighborRow()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionVertexTableModel m;
        m.setProvider(&p);
        QSignalSpy data(&m, &QAbstractItemModel::dataChanged);

        const auto rowsTouched = [&data]() {
            QSet<int> rows;
            for (const auto &args : data) {
                const auto tl = args.at(0).value<QModelIndex>();
                const auto br = args.at(1).value<QModelIndex>();
                for (int r = tl.row(); r <= br.row(); ++r)
                    rows.insert(r);
            }
            return rows;
        };

        QVERIFY(p.setVertexAt(2, 1.5, 1.5));
        QCOMPARE(rowsTouched(), (QSet<int>{1, 2}));

        data.clear();
        QVERIFY(p.setVertexAt(0, -0.1, 0.0)); // the segment ending at vertex 0 leaves vertex 3
        QCOMPARE(rowsTouched(), (QSet<int>{0, 3}));
    }

    void insertAndRemoveChangeRows()
    {
        SectionGeometryProvider p(QStringLiteral("SQ"));
        QVERIFY(p.setAllVertices(square()));
        SectionVertexTableModel m;
        m.setProvider(&p);
        QSignalSpy ins(&m, &QAbstractItemModel::rowsInserted);
        QSignalSpy rem(&m, &QAbstractItemModel::rowsRemoved);
        QSignalSpy reset(&m, &QAbstractItemModel::modelReset);

        QCOMPARE(p.insertVertex(1, {0.5, -0.2, 0.0}), 1);
        QCOMPARE(ins.count(), 1);
        QCOMPARE(m.rowCount(), 5);
        p.removeVerticesAt({1});
        QCOMPARE(rem.count(), 1);
        QCOMPARE(m.rowCount(), 4);

        QVERIFY(p.setAllVertices(circle4(1.0)));
        QCOMPARE(m.rowCount(), 4);

        m.setProvider(nullptr);
        QCOMPARE(reset.count(), 1);
        QCOMPARE(m.rowCount(), 0);
    }

    // ── Registry against the engine ─────────────────────────────────────────

    void registryLoadsOnlyXpolygonCurvesWithBulges()
    {
        FixtureEngine f;
        QVERIFY(f.eng);
        SectionGeometryRegistry reg;
        QSignalSpy added(&reg, &SectionGeometryRegistry::providerAdded);
        QCOMPARE(reg.loadFromEngine(f.eng), 2);
        QCOMPARE(added.count(), 2);
        QVERIFY(reg.findByName(QStringLiteral("pcirc")));
        QVERIFY(reg.findByName(QStringLiteral("PCHAN")));
        QVERIFY(!reg.findByName(QStringLiteral("STORE1")));
        QCOMPARE(reg.engineHandle(), static_cast<void *>(f.eng));

        auto *pc = reg.findByName(QStringLiteral("PCIRC"));
        QCOMPARE(pc->vertexCount(), 4);
        QCOMPARE(pc->vertexAt(2).x, -0.6);
        QCOMPARE(pc->vertexAt(2).bulge, 0.41421356237309503);
        QCOMPARE(pc->unitSystem(), int(SWMM_UNITS_SI)); // LPS
        QVERIFY(pc->validation().ok());
        SectionFullProperties full;
        QVERIFY(pc->fullProperties(&full));
        QVERIFY(close(full.area, kPi * 0.36, 1e-6));

        QCOMPARE(reg.loadFromEngine(f.eng), 0); // already loaded: nothing added
    }

    void registrySavesOneCurveAndReadsItBack()
    {
        FixtureEngine f;
        QVERIFY(f.eng);
        SectionGeometryRegistry reg;
        reg.loadFromEngine(f.eng);
        auto *ch = reg.findByName(QStringLiteral("PCHAN"));
        QVERIFY(ch->setVertexAt(0, -2.0, 4.8));
        QVERIFY(ch->setBulgeAt(1, 0.25));

        // Nothing reaches the engine until the save.
        const int idx = SectionGeometryRegistry::engineCurveIndex(f.eng, QStringLiteral("PCHAN"));
        QVERIFY(idx >= 0);
        double x = 0, y = 0, b = 0;
        QCOMPARE(swmm_curve_get_vertex(f.eng, idx, 0, &x, &y, &b), SWMM_OK);
        QCOMPARE(x, -2.4);

        QCOMPARE(reg.saveToEngine(f.eng, QStringLiteral("pchan")), 1);
        QCOMPARE(swmm_curve_get_vertex(f.eng, idx, 0, &x, &y, &b), SWMM_OK);
        QCOMPARE(x, -2.0);
        QCOMPARE(swmm_curve_get_vertex(f.eng, idx, 1, &x, &y, &b), SWMM_OK);
        QCOMPARE(b, 0.25);
        QCOMPARE(reg.loadFromEngine(f.eng, QStringLiteral("PCHAN")), 1);
        QCOMPARE(ch->vertexAt(1).bulge, 0.25);
    }

    void registryRefusesAnInvalidChainAndKeepsTheEngineCurve()
    {
        FixtureEngine f;
        QVERIFY(f.eng);
        SectionGeometryRegistry reg;
        reg.loadFromEngine(f.eng);
        auto *ch = reg.findByName(QStringLiteral("PCHAN"));
        const auto applied = ch->params();
        QVERIFY(ch->setAllVertices(bowTie()));
        QCOMPARE(reg.saveToEngine(f.eng, QStringLiteral("PCHAN")), 0);

        const int idx = SectionGeometryRegistry::engineCurveIndex(f.eng, QStringLiteral("PCHAN"));
        int n = 0;
        QCOMPARE(swmm_table_get_point_count(f.eng, idx, &n), SWMM_OK);
        QCOMPARE(n, 4);
        double x = 0;
        swmm_curve_get_vertex(f.eng, idx, 0, &x, nullptr, nullptr);
        QCOMPARE(x, -2.4);

        // Apply reads back what the model holds, and the provider follows it.
        QCOMPARE(reg.loadFromEngine(f.eng, QStringLiteral("PCHAN")), 1);
        QVERIFY(ch->params().sameAs(applied, 0.0));
    }

    void registryCreateAddsAnEngineCurveAndRefusesTakenNames()
    {
        FixtureEngine f;
        QVERIFY(f.eng);
        SectionGeometryRegistry reg;
        reg.loadFromEngine(f.eng);

        auto *p = reg.create(QStringLiteral("NEWPOLY"));
        QVERIFY(p);
        QCOMPARE(p->unitSystem(), int(SWMM_UNITS_SI));
        QVERIFY(tableIndexOfType(f.eng, "NEWPOLY", kXpolygonType) >= 0);
        QVERIFY(!reg.create(QStringLiteral("STORE1"))); // a storage curve holds it
        QVERIFY(!reg.create(QStringLiteral("pcirc")));  // already here
        QVERIFY(!reg.create(QString()));
        QCOMPARE(reg.providerCount(), 3);

        QVERIFY(p->setAllVertices(square(2.0)));
        QCOMPARE(reg.saveToEngine(f.eng, QStringLiteral("NEWPOLY")), 1);
        int n = 0;
        swmm_table_get_point_count(f.eng, tableIndexOfType(f.eng, "NEWPOLY", kXpolygonType), &n);
        QCOMPARE(n, 4);
    }

    void registryRenameAndRemoveFollowTheEngine()
    {
        FixtureEngine f;
        QVERIFY(f.eng);
        SectionGeometryRegistry reg;
        reg.loadFromEngine(f.eng);
        auto *p = reg.create(QStringLiteral("NEWPOLY"));
        QVERIFY(p);
        QSignalSpy renamed(&reg, &SectionGeometryRegistry::providerRenamed);

        QVERIFY(reg.rename(p, QStringLiteral("NEWPOLY2")));
        QCOMPARE(renamed.count(), 1);
        QCOMPARE(p->name(), QStringLiteral("NEWPOLY2"));
        QVERIFY(reg.findByName(QStringLiteral("newpoly2")) == p);
        QVERIFY(!reg.findByName(QStringLiteral("NEWPOLY")));
        QVERIFY(tableIndexOfType(f.eng, "NEWPOLY2", kXpolygonType) >= 0);
        QVERIFY(tableIndexOfType(f.eng, "NEWPOLY", kXpolygonType) < 0);
        QVERIFY(!reg.rename(p, QStringLiteral("STORE1")));
        QVERIFY(!reg.rename(p, QStringLiteral("PCIRC")));
        QVERIFY(reg.rename(p, QStringLiteral("newpoly2"))); // case only
        QCOMPARE(p->name(), QStringLiteral("newpoly2"));

        QSignalSpy aboutToRemove(&reg, &SectionGeometryRegistry::providerAboutToBeRemoved);
        reg.remove(p);
        QCOMPARE(aboutToRemove.count(), 1);
        QCOMPARE(reg.providerCount(), 2);
        QVERIFY(tableIndexOfType(f.eng, "NEWPOLY2", kXpolygonType) < 0);
    }

    void registrySaveRebuildsTheLinksDrawnFromTheCurve()
    {
        FixtureEngine f;
        QVERIFY(f.eng);
        // C3 joins C2 on PCHAN at scale 1; C1 stays on PCIRC.
        const int pchan = SectionGeometryRegistry::engineCurveIndex(f.eng, QStringLiteral("PCHAN"));
        QCOMPARE(swmm_link_set_xsect(f.eng, swmm_link_index(f.eng, "C3"), SWMM_XSECT_POLYGON, 1.0,
                                     1.0, pchan, 0.0),
                 SWMM_OK);
        QVERIFY(close(linkFullDepth(f.eng, "C2"), 2.4));
        QVERIFY(close(linkFullDepth(f.eng, "C3"), 4.8));
        QVERIFY(close(linkFullDepth(f.eng, "C1"), 1.2));

        SectionGeometryRegistry reg;
        reg.loadFromEngine(f.eng);
        QSignalSpy rebuilt(&reg, &SectionGeometryRegistry::curveLinksRebuilt);
        auto *ch = reg.findByName(QStringLiteral("PCHAN"));
        QVERIFY(ch->setVertexAt(0, -2.4, 9.6));
        QVERIFY(ch->setVertexAt(3, 2.4, 9.6));
        QCOMPARE(reg.saveToEngine(f.eng, QStringLiteral("PCHAN")), 1);

        // Twice as tall at each link's own scale; the scale, open flag and curve stay.
        QVERIFY2(close(linkFullDepth(f.eng, "C2"), 4.8),
                 qPrintable(QString::number(linkFullDepth(f.eng, "C2"))));
        QVERIFY(close(linkFullDepth(f.eng, "C3"), 9.6));
        QVERIFY(close(linkFullDepth(f.eng, "C1"), 1.2));
        int shape = -1;
        double g[4]{};
        QCOMPARE(swmm_link_get_xsect(f.eng, swmm_link_index(f.eng, "C2"), &shape, &g[0], &g[1],
                                     &g[2], &g[3]),
                 SWMM_OK);
        QCOMPARE(shape, int(SWMM_XSECT_POLYGON));
        QCOMPARE(g[0], 0.5);
        QCOMPARE(g[1], 1.0);
        QCOMPARE(int(std::lround(g[2])), pchan);
        QCOMPARE(rebuilt.count(), 1);
        QCOMPARE(rebuilt.at(0).at(1).toStringList(), (QStringList{"C2", "C3"}));
    }

    void registryWrittenModelReopensWithTheSameVertices()
    {
        const QString dir = qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."));
        const QString out =
            QDir(dir).filePath(QStringLiteral("section_geometry/registry_saved_out.inp"));
        QFile::remove(out);

        QVector<SectionVertex> edited;
        {
            FixtureEngine f;
            QVERIFY(f.eng);
            SectionGeometryRegistry reg;
            reg.loadFromEngine(f.eng);
            auto *pc = reg.findByName(QStringLiteral("PCIRC"));
            QVERIFY(pc->setBulgeAt(0, 0.3));
            QVERIFY(pc->setVertexAt(1, 0.0, 0.65));
            edited = pc->vertices();
            QCOMPARE(reg.saveToEngine(), 2); // both curves, to the engine it loaded from
            QCOMPARE(swmm_model_write(f.eng, out.toUtf8().constData()), SWMM_OK);
        }
        QVERIFY(QFile::exists(out));

        SWMM_Engine eng = swmm_engine_create();
        QVERIFY(eng);
        QVERIFY2(swmm_engine_open(eng, out.toUtf8().constData(), nullptr, nullptr, nullptr) ==
                     SWMM_OK,
                 swmm_get_last_error_msg(eng));
        {
            SectionGeometryRegistry reg;
            QCOMPARE(reg.loadFromEngine(eng), 2);
            SectionGeometryProvider::Params want;
            want.vertices = edited;
            QVERIFY(reg.findByName(QStringLiteral("PCIRC"))->params().sameAs(want, 1e-9));
        }
        swmm_engine_close(eng);
        swmm_engine_destroy(eng);
    }

    // ── Convert to POLYGON (Phase 5c) ───────────────────────────────────────

    void transectBoundaryIsTheEnginesOpenSection()
    {
        // The left bank is the highest point, so only the right bank gets a wall up to it.
        const QVector<QPair<double, double>> pts{{0.0, 10.0}, {2.0, 8.0}, {4.0, 7.0}, {6.0, 9.0}};
        const QVector<SectionVertex> want{
            {0.0, 3.0, 0.0}, {4.0, 1.0, 0.0}, {8.0, 0.0, 0.0}, {12.0, 2.0, 0.0}, {12.0, 3.0, 0.0}};
        QCOMPARE(sg::transectBoundary(pts, 2.0), want);
        // A multiplier of 0 means 1, as in the engine.
        const QVector<SectionVertex> vee{
            {0.0, 2.0, 0.0}, {0.0, 1.0, 0.0}, {1.0, 0.0, 0.0}, {2.0, 2.0, 0.0}};
        QCOMPARE(sg::transectBoundary({{0.0, 1.0}, {1.0, 0.0}, {2.0, 2.0}}, 0.0), vee);

        // An open channel the engine compiles, as deep as the transect.
        SectionGeometryProvider p(QStringLiteral("T"));
        QVERIFY(p.setAllVertices(sg::transectBoundary(pts, 2.0)));
        QVERIFY(p.setSectionFlags(1.0, true));
        QVERIFY2(p.validation().ok(), qPrintable(p.validation().message));
        SectionFullProperties full;
        QVERIFY(p.fullProperties(&full));
        QVERIFY(close(full.depth, 3.0));

        // Nothing to draw: one point, or no height.
        QVERIFY(sg::transectBoundary({{0.0, 1.0}}, 1.0).isEmpty());
        QVERIFY(sg::transectBoundary({{0.0, 1.0}, {1.0, 1.0}, {2.0, 1.0}}, 1.0).isEmpty());
    }

    void pointsOnAStraightLineGoFirstAndCostNothing()
    {
        // A 4 x 2 box drawn every 0.5 along each side, with its top right corner twice.
        QVector<SectionVertex> box;
        for (int i = 0; i < 8; ++i)
            box.push_back({0.5 * i, 0.0, 0.0});
        for (int i = 0; i < 4; ++i)
            box.push_back({4.0, 0.5 * i, 0.0});
        box.push_back({4.0, 2.0, 0.0});
        box.push_back({4.0, 2.0, 0.0});
        for (int i = 1; i < 8; ++i)
            box.push_back({4.0 - 0.5 * i, 2.0, 0.0});
        for (int i = 0; i < 4; ++i)
            box.push_back({0.0, 2.0 - 0.5 * i, 0.0});
        const QVector<SectionVertex> corners{
            {0.0, 0.0, 0.0}, {4.0, 0.0, 0.0}, {4.0, 2.0, 0.0}, {0.0, 2.0, 0.0}};

        QCOMPARE(sg::simplifiedBoundary(box, 4), corners);
        QCOMPARE(sg::simplifiedBoundary(corners, 4), corners); // no more than asked: as it is
        const sg::FittedBoundary fit = sg::fitBoundaryToEngine(box, false);
        QCOMPARE(fit.vertices, corners);
        QCOMPARE(fit.sourceCount, 4);
        QCOMPARE(fit.code, 0);
        QVERIFY(!fit.simplified());

        // A trapezoid drawn as the sampler draws it: its sloped sides are straight only to within
        // rounding, and converting it is still not a simplification.
        QVector<SectionVertex> right, trapezoid;
        for (int k = 0; k <= 50; ++k) {
            const double y = 0.5 * (1.0 - std::cos(kPi * k / 50));
            right.push_back({1.0 + 0.5 * y, y, 0.0});
        }
        trapezoid = right;
        for (int k = 50; k >= 0; --k)
            trapezoid.push_back({-right[k].x, right[k].y, 0.0});
        const sg::FittedBoundary fitted = sg::fitBoundaryToEngine(trapezoid, true);
        const QVector<SectionVertex> four{
            {1.0, 0.0, 0.0}, {1.5, 1.0, 0.0}, {-1.5, 1.0, 0.0}, {-1.0, 0.0, 0.0}};
        QCOMPARE(fitted.vertices, four);
        QCOMPARE(fitted.sourceCount, 4);
    }

    void fitKeepsTheMostVerticesTheEngineCompiles()
    {
        const double r = 0.6;
        const QVector<SectionVertex> ring = sampledCircle(240, r); // 482 points, as drawn
        QVERIFY(!compiles(ring, false)); // far more depths than the engine has pieces

        const sg::FittedBoundary fit = sg::fitBoundaryToEngine(ring, false);
        QVERIFY(fit.ok());
        QCOMPARE(fit.sourceCount, 480); // the invert and the crown were each drawn twice
        QCOMPARE(fit.code, 5);          // PIECES_EXHAUSTED: what simplifying fixes
        QVERIFY(fit.simplified());
        const int kept = int(fit.vertices.size());
        QCOMPARE(fit.vertices, sg::simplifiedBoundary(ring, kept));
        QVERIFY(compiles(fit.vertices, false));
        QVERIFY(!compiles(sg::simplifiedBoundary(ring, kept + 1), false)); // one more does not

        // The invert and the crown stay, so the depth is exact; the area stays close.
        const QVector<SectionVertex> four = sg::simplifiedBoundary(ring, 4);
        QCOMPARE(four.size(), 4);
        const auto byY = [](const SectionVertex &a, const SectionVertex &b) { return a.y < b.y; };
        QCOMPARE(std::min_element(four.begin(), four.end(), byY)->y, 0.0);
        QCOMPARE(std::max_element(four.begin(), four.end(), byY)->y, 2.0 * r);
        SectionGeometryProvider p(QStringLiteral("FIT"));
        QVERIFY(p.setAllVertices(fit.vertices));
        SectionFullProperties full;
        QVERIFY(p.fullProperties(&full));
        QCOMPARE(full.depth, 2.0 * r);
        QVERIFY2(std::abs(full.area / (kPi * r * r) - 1.0) < 0.01,
                 qPrintable(QStringLiteral("%1 vertices hold %2 of the circle's area")
                                .arg(kept)
                                .arg(full.area / (kPi * r * r))));
    }

    void fitRefusesWhatCannotCompile()
    {
        QVERIFY(!sg::fitBoundaryToEngine({}, false).ok());
        // Points on one line enclose nothing.
        QVERIFY(!sg::fitBoundaryToEngine({{0.0, 0.0, 0.0}, {1.0, 1.0, 0.0}, {2.0, 2.0, 0.0}}, false)
                     .ok());
        // A crossing is not the piece budget: removing the vertex that crosses would compile, but
        // it would change what was drawn.
        const QVector<SectionVertex> spike{
            {0.0, 0.0, 0.0}, {2.0, 0.0, 0.0}, {-0.5, 1.0, 0.0}, {2.0, 2.0, 0.0}, {0.0, 2.0, 0.0}};
        QVERIFY(compiles(sg::simplifiedBoundary(spike, 4), false));
        const sg::FittedBoundary crossing = sg::fitBoundaryToEngine(spike, false);
        QVERIFY(!crossing.ok());
        QCOMPARE(crossing.code, 2); // SELF_INTERSECTING
        // An open transect that fits comes back as it is.
        const QVector<SectionVertex> vee =
            sg::transectBoundary({{0.0, 2.0}, {1.0, 0.0}, {2.0, 2.0}}, 1.0);
        const sg::FittedBoundary fit = sg::fitBoundaryToEngine(vee, true);
        QCOMPARE(fit.vertices, vee);
        QVERIFY(!fit.simplified());
    }
};

QTEST_MAIN(TestSectionGeometry)
#include "test_section_geometry.moc"
