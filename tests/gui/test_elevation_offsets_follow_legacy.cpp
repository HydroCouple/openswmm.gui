/**
 * @file      test_elevation_offsets_follow_legacy.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     ELEVATION mode: a link keeps its elevation when its node changes (decision D4).
 *
 *         EPA SWMM stores an elevation offset as an absolute elevation, so moving a node invert
 *         or attaching a link end to another node leaves the pipe where it is. The engine here
 *         stores depths above the node; linkoffsetdisplay::writeNodeInvert() and
 *         writeLinkNodes() shift them so every displayed (and saved) elevation is unchanged,
 *         clamping at 0. Undo puts the invert and the depths back exactly. DEPTH mode is
 *         unchanged (workplan FLOW_UNITS_AND_OFFSET_MODE_CONVERSION_AUDIT_PLAN_2026-12-16
 *         section 3.7, P2b).
 *
 *         Fixture: tests/gui/data/elevation_offsets/elevation_mode.inp, copied to
 *         tests/gui/data/out/elevation_offsets/ so each saved file can be reviewed.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "core/unitsystem.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "project/openswmmvisworkspace.h"
#include "swmmvisprojectwindow.h"
#include "ui/linkoffsetdisplay.h"
#include "ui/panels/swmmattributetablemodel.h"
#include "ui/properties/swmmnodepropertyadapter.h"

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTextStream>
#include <QtTest>

#include <iterator>
#include <memory>

#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>

namespace
{

/** Whitespace tokens of the first `section` row whose first token is `id`. */
QStringList inpRow(const QString &path, const QString &section, const QString &id)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    QTextStream in(&f);
    bool inSection = false;
    while (!in.atEnd()) {
        const QString line = in.readLine();
        if (line.startsWith('[')) {
            inSection = line.startsWith(QStringLiteral("[%1]").arg(section));
            continue;
        }
        if (!inSection || line.trimmed().isEmpty() || line.startsWith(';'))
            continue;
        const QStringList tok = line.simplified().split(' ');
        if (!tok.isEmpty() && tok.first() == id)
            return tok;
    }
    return {};
}

/** One link end as the user sees it (elevation in ELEVATION mode) and as the engine stores it. */
struct End {
    const char *link;
    bool upstream;
    const char *section; ///< .inp section of the saved row
    int column;          ///< token of the saved offset in that row
};

// Every end on J1, plus C1's far end on J2.
const End kEnds[] = {
    {"C1", true, "CONDUITS", 5},  {"C1", false, "CONDUITS", 6}, {"OR1", true, "ORIFICES", 4},
    {"W1", true, "WEIRS", 4},     {"OL1", true, "OUTLETS", 3},
};

double raw(SWMM_Engine e, const End &end)
{
    const int i = swmm_link_index(e, end.link);
    int (*get)(SWMM_Engine, int, double *) = nullptr;
    int (*set)(SWMM_Engine, int, double) = nullptr;
    double v = qQNaN();
    if (linkoffsetdisplay::endDepthAccess(e, i, end.upstream, &get, &set))
        get(e, i, &v);
    return v;
}

double shown(SWMM_Engine e, const End &end)
{
    return raw(e, end) + linkoffsetdisplay::endInvert(e, swmm_link_index(e, end.link), end.upstream);
}

double invert(SWMM_Engine e, const char *node)
{
    double v = qQNaN();
    swmm_node_get_invert_elev(e, swmm_node_index(e, node), &v);
    return v;
}

} // namespace

class TestElevationOffsetsFollowLegacy : public QObject
{
    Q_OBJECT

    struct Project {
        std::unique_ptr<OpenSWMMVisWorkspace> workspace;
        std::unique_ptr<SWMMVisProjectWindow> window;
        QString inp;
        SWMM_Engine engine() const { return window->modelLayer()->engine(); }
        MapUndoStack *undo() const { return window->canvas()->undoStack(); }
    };

    /** Stage the fixture as @p name (DEPTH mode when @p depthMode) and open it. */
    static Project load(const QString &name, bool &ok, bool depthMode = false)
    {
        Project p;
        const QString out = QStringLiteral(ELEVATION_OFFSETS_OUTPUT);
        QDir().mkpath(out);
        p.inp = QDir(out).filePath(name);
        QFile src(QDir(QStringLiteral(ELEVATION_OFFSETS_DATA))
                      .filePath(QStringLiteral("elevation_mode.inp")));
        QFile dst(p.inp);
        ok = src.open(QIODevice::ReadOnly | QIODevice::Text) &&
             dst.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text);
        if (!ok)
            return p;
        QByteArray text = src.readAll();
        if (depthMode)
            text.replace("LINK_OFFSETS         ELEVATION", "LINK_OFFSETS         DEPTH");
        dst.write(text);
        dst.close();
        p.workspace.reset(OpenSWMMVisWorkspace::newInstance({}, nullptr));
        p.window = std::make_unique<SWMMVisProjectWindow>(p.workspace.get(), p.inp);
        UnitSystem::setActiveProject(p.window->unitSystem());
        QList<QString> warnings, errors;
        ok = p.window->loadModel(warnings, errors);
        return p;
    }

    /** Edit J1's invert through the Attribute Table (the shared edit path). */
    static bool tableEdit(Project &p, const QString &node, double value)
    {
        SWMMAttributeTableModel model;
        model.setSource(p.window->modelLayer(), SWMMModelLayer::CatJunctions);
        model.setUndoStack(p.undo());
        const auto specs = model.columnSpecs();
        for (int c = 0; c < specs.size(); ++c)
            if (specs[c].setter == QLatin1String("node_invert_elev"))
                return model.setData(model.index(model.rowForName(node), c), value);
        return false;
    }

    /** Every end's displayed and raw value. */
    static QVector<QPair<double, double>> snapshot(SWMM_Engine e)
    {
        QVector<QPair<double, double>> s;
        for (const End &end : kEnds)
            s.append({shown(e, end), raw(e, end)});
        return s;
    }

    /** The displayed elevations are unchanged and the saved rows carry them. */
    static void verifyElevationsKept(Project &p, const QVector<QPair<double, double>> &before)
    {
        for (int i = 0; i < std::size(kEnds); ++i)
            QVERIFY2(qAbs(shown(p.engine(), kEnds[i]) - before[i].first) < 1e-9,
                     qPrintable(QStringLiteral("%1 %2: shown %3, was %4")
                                    .arg(kEnds[i].link)
                                    .arg(kEnds[i].upstream ? "up" : "down")
                                    .arg(shown(p.engine(), kEnds[i]), 0, 'g', 17)
                                    .arg(before[i].first, 0, 'g', 17)));
        QString err;
        QVERIFY2(p.window->save(&err), qPrintable(err));
        for (int i = 0; i < std::size(kEnds); ++i) {
            const QStringList row = inpRow(p.inp, kEnds[i].section, kEnds[i].link);
            QVERIFY(row.size() > kEnds[i].column);
            QVERIFY2(qAbs(row[kEnds[i].column].toDouble() - before[i].first) < 1e-9,
                     qPrintable(QStringLiteral("saved %1 %2 = %3, was %4")
                                    .arg(kEnds[i].link, kEnds[i].section, row[kEnds[i].column])
                                    .arg(before[i].first)));
        }
    }

    /** Undo restores the invert and every raw depth exactly. */
    static void verifyUndoExact(Project &p, double invertBefore,
                                const QVector<QPair<double, double>> &before)
    {
        p.undo()->undo();
        QCOMPARE(invert(p.engine(), "J1"), invertBefore);
        for (int i = 0; i < std::size(kEnds); ++i)
            QCOMPARE(raw(p.engine(), kEnds[i]), before[i].second);
    }

private slots:
    void cleanup() { UnitSystem::setActiveProject(nullptr); }

    /** The Attribute Table edit keeps every elevation, saves them, and undoes exactly. */
    void tableEditKeepsElevations()
    {
        bool ok = false;
        Project p = load(QStringLiteral("table_edit.inp"), ok);
        QVERIFY(ok);
        const auto before = snapshot(p.engine());
        QVERIFY(tableEdit(p, QStringLiteral("J1"), 100.3));
        QCOMPARE(invert(p.engine(), "J1"), 100.3);
        QVERIFY(qAbs(raw(p.engine(), kEnds[0]) - 0.7) < 1e-9); // C1 now sits 0.7 above J1
        verifyElevationsKept(p, before);
        const QStringList j1 = inpRow(p.inp, QStringLiteral("JUNCTIONS"), QStringLiteral("J1"));
        QVERIFY(j1.size() > 1);
        QCOMPARE(j1[1].toDouble(), 100.3);
        verifyUndoExact(p, 100.0, before);
    }

    /** A bulk edit of two nodes keeps every end on either node, and undoes exactly. */
    void batchEditKeepsElevations()
    {
        bool ok = false;
        Project p = load(QStringLiteral("batch_edit.inp"), ok);
        QVERIFY(ok);
        const auto before = snapshot(p.engine());
        SWMMAttributeTableModel model;
        model.setSource(p.window->modelLayer(), SWMMModelLayer::CatJunctions);
        QString key, err;
        for (const auto &spec : model.columnSpecs())
            if (spec.setter == QLatin1String("node_invert_elev"))
                key = spec.key;
        QVERIFY(!key.isEmpty());
        QVERIFY2(model.applyScalarEdits({QStringLiteral("J1"), QStringLiteral("J2")},
                                        {{key, 97.5}}, p.undo(), &err),
                 qPrintable(err));
        QCOMPARE(invert(p.engine(), "J2"), 97.5);
        verifyElevationsKept(p, before);
        p.undo()->undo();
        QCOMPARE(invert(p.engine(), "J1"), 100.0);
        QCOMPARE(invert(p.engine(), "J2"), 98.0);
        for (int i = 0; i < std::size(kEnds); ++i)
            QCOMPARE(raw(p.engine(), kEnds[i]), before[i].second);
    }

    /** The Properties panel's direct write keeps every elevation. */
    void propertyPanelKeepsElevations()
    {
        bool ok = false;
        Project p = load(QStringLiteral("property_panel.inp"), ok);
        QVERIFY(ok);
        const auto before = snapshot(p.engine());
        SWMMNodePropertyAdapter adapter(p.engine(), QStringLiteral("J1"));
        adapter.setInvertElev(100.3);
        QCOMPARE(invert(p.engine(), "J1"), 100.3);
        verifyElevationsKept(p, before);
    }

    /** An invert raised above a link end clamps that end at 0; undo still restores it exactly. */
    void raisedAboveAnEndClampsAtZero()
    {
        bool ok = false;
        Project p = load(QStringLiteral("clamp.inp"), ok);
        QVERIFY(ok);
        const auto before = snapshot(p.engine());
        QVERIFY(tableEdit(p, QStringLiteral("J1"), 101.2));
        QCOMPARE(raw(p.engine(), kEnds[0]), 0.0);                      // C1: 101 below 101.2
        QCOMPARE(raw(p.engine(), kEnds[2]), 0.0);                      // OR1: 100.5
        QVERIFY(qAbs(shown(p.engine(), kEnds[3]) - 102.0) < 1e-9);     // W1 stays at 102
        QCOMPARE(raw(p.engine(), kEnds[4]), 0.0);                      // OL1: 100.8
        verifyUndoExact(p, 100.0, before);
    }

    /** Re-attaching an end keeps its elevation: depth = elevation - new node invert. */
    void reattachedEndKeepsElevation()
    {
        bool ok = false;
        Project p = load(QStringLiteral("reattach.inp"), ok);
        QVERIFY(ok);
        auto *layer = p.window->modelLayer();
        const int c1 = swmm_link_index(p.engine(), "C1");
        const double rawBefore = raw(p.engine(), kEnds[1]);
        QVERIFY(layer->pushLinkEndpointEdit(c1, false, swmm_node_index(p.engine(), "J3")));
        int to = -1;
        swmm_link_get_to_node(p.engine(), c1, &to);
        QCOMPARE(to, swmm_node_index(p.engine(), "J3"));
        QVERIFY(qAbs(shown(p.engine(), kEnds[1]) - 98.5) < 1e-9);
        QVERIFY(qAbs(raw(p.engine(), kEnds[1]) - 1.5) < 1e-9);
        QString err;
        QVERIFY2(p.window->save(&err), qPrintable(err));
        const QStringList row = inpRow(p.inp, QStringLiteral("CONDUITS"), QStringLiteral("C1"));
        QVERIFY(row.size() > 6);
        QCOMPARE(row[2], QStringLiteral("J3"));
        QVERIFY(qAbs(row[6].toDouble() - 98.5) < 1e-9);
        p.undo()->undo();
        swmm_link_get_to_node(p.engine(), c1, &to);
        QCOMPARE(to, swmm_node_index(p.engine(), "J2"));
        QCOMPARE(raw(p.engine(), kEnds[1]), rawBefore);
    }

    /** DEPTH mode: the stored depths do not move with the node (unchanged behavior). */
    void depthModeKeepsDepths()
    {
        bool ok = false;
        Project p = load(QStringLiteral("depth_mode.inp"), ok, true);
        QVERIFY(ok);
        QVERIFY(!linkoffsetdisplay::elevationMode(p.engine()));
        const auto before = snapshot(p.engine());
        QVERIFY(tableEdit(p, QStringLiteral("J1"), 100.3));
        QVERIFY(layerRawUnchanged(p, before));
        const int c1 = swmm_link_index(p.engine(), "C1");
        QVERIFY(p.window->modelLayer()->pushLinkEndpointEdit(c1, false,
                                                              swmm_node_index(p.engine(), "J3")));
        QVERIFY(layerRawUnchanged(p, before));
    }

private:
    static bool layerRawUnchanged(Project &p, const QVector<QPair<double, double>> &before)
    {
        for (int i = 0; i < std::size(kEnds); ++i)
            if (raw(p.engine(), kEnds[i]) != before[i].second)
                return false;
        return true;
    }
};

QTEST_MAIN(TestElevationOffsetsFollowLegacy)
#include "test_elevation_offsets_follow_legacy.moc"
