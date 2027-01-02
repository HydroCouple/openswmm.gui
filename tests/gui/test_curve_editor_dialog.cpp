/**
 * @file      test_curve_editor_dialog.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Slice BQ Phase 6.7.1 — CurveEditorDialog + CurveProvider +
 *         CurveRegistry + CurvePointTableModel coverage.
 *
 * Initial provider/model/editor scenarios (additional cases below cover lifetime,
 * accessible closing, native engine mirroring and project-unit titles):
 * - Provider rejects non-monotone setAllPoints.
 * - setYAt validates index; emits pointsChanged.
 * - setPointAt enforces strict-monotone with neighbors.
 * - insertPoint inserts at sorted X position; rejects equal-X collision.
 * - removePointsAt handles unsorted duplicate indices.
 * - setType emits typeChanged; does NOT clear points.
 * - Registry create / findByName (case-insensitive) / rename / remove.
 * - CurvePointTableModel binds; setData routes through provider; refresh.
 * - Dialog opens, binds first provider, table reflects points.
 * - Dialog list selection swaps the bound provider in the table model.
 * - createNew factory starts in CreateNew mode; submit transitions to Edit.
 * - Add Row appends + Delete Rows removes selected.
 *
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "core/unitsystem.h"
#include "curve/curveprovider.h"
#include "chart_axis_labels.h"
#include "curve/curveregistry.h"
#include "dialog_a11y_checks.h"
#include "ui/dialogs/curveeditordialog.h"
#include "ui/dialogs/dialoglayoutpersistence.h"
#include "section_gis_dialog_driver.h"
#include "section_gis_fixture.h"
#include "sectiongeometry/sectionboundaryio.h"
#include "sectiongeometry/sectiongeometryprovider.h"
#include "sectiongeometry/sectiongeometryregistry.h"
#include "ui/editors/dataobjectdraftsession.h"
#include "ui/panels/curvepointtablemodel.h"
#include "ui/util/usernotice.h"
#include "ui/models/sectionvertextablemodel.h"
#include "ui/sectionview/sectiongeometrycanvas.h"
#include "ui/sectionview/sectiongeometryeditor.h"
#include "ui/sectionview/parametricsection.h"
#include "ui/widgets/curveeditchartview.h"

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_tables.h>
#include <openswmm/engine/openswmm_xsect.h>

#include <QAccessible>
#include <QChartView>
#include <QStatusBar>
#include <QComboBox>
#include <QDir>
#include <QMessageBox>
#include <QAction>
#include <QClipboard>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QInputDialog>
#include <QLocale>
#include <QPointer>
#include <QLineEdit>
#include <QListView>
#include <QObject>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QHeaderView>
#include <QTableView>
#include <QTest>
#include <QTimer>
#include <QApplication>
#include <QUndoStack>
#include <QValueAxis>

using openswmmvis::curve::CurvePoint;
using openswmmvis::curve::CurveProvider;
using openswmmvis::curve::CurveRegistry;
using openswmmvis::curve::CurveType;
using openswmmvis::ui::CurveEditorDialog;
using openswmmvis::ui::CurvePointTableModel;
using openswmmvis::ui::NoticeSeverity;
using openswmmvis::sectiongeometry::DxfPolyline;
using openswmmvis::sectiongeometry::GisSectionAxes;
using openswmmvis::sectiongeometry::readBoundaryCsv;
using openswmmvis::sectiongeometry::readBoundaryDxf;
using openswmmvis::sectiongeometry::writeBoundaryCsv;
using openswmmvis::sectiongeometry::SectionGeometryProvider;
using openswmmvis::sectiongeometry::SectionGeometryRegistry;
using openswmmvis::sectiongeometry::SectionVertex;
using openswmmvis::sectionview::SectionGeometryEditor;

namespace
{
// Screen-reader announcements need Qt 6.8; older kits skip those checks.
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
QStringList g_announcements;
QList<QAccessible::AnnouncementPoliteness> g_politeness;

/*! Accessibility update handler recording what would be announced to a screen reader. */
void recordAnnouncement(QAccessibleEvent *event)
{
    if (event->type() != QAccessible::Announcement)
        return;
    auto *announcement = static_cast<QAccessibleAnnouncementEvent *>(event);
    g_announcements.append(announcement->message());
    g_politeness.append(announcement->politeness());
}
#endif

/**
 *
 * @brief Find the first descendant line edit directly parented by curveCreateCard.
 * @param dlg Borrowed non-null editor, retained throughout lookup.
 * @return Borrowed child or null; matching uses the parent's exact objectName rather
 * than the edit name/visibility. Caller retains the dialog and child lifetime.
 *
 */
QLineEdit *findCreateNameEdit(CurveEditorDialog *dlg)
{
    const auto edits = dlg->findChildren<QLineEdit *>();
    for (QLineEdit *e : edits)
        if (e->parentWidget() &&
            e->parentWidget()->objectName() == QStringLiteral("curveCreateCard"))
            return e;
    return nullptr;
}

/**
 *
 * @brief Find the first Create button directly parented by curveCreateCard.
 * @param dlg Borrowed non-null editor, retained throughout lookup.
 * @return Borrowed exact-text/parent-name match or null; no enabled/visible-state check,
 * click or ownership transfer. Pointer expires with the child.
 *
 */
QPushButton *findCreateBtn(CurveEditorDialog *dlg)
{
    const auto btns = dlg->findChildren<QPushButton *>();
    for (QPushButton *b : btns)
        if (b->text() == QStringLiteral("Create") && b->parentWidget() &&
            b->parentWidget()->objectName() == QStringLiteral("curveCreateCard"))
            return b;
    return nullptr;
}

constexpr int kXpolygonType = 13; // the engine's table type of an XPOLYGON curve

/*! Engine opened on section_geometry/polygon_sections.inp (C1 POLYGON on PCIRC, C2 POLYGON on
 *  PCHAN at scale 0.5, STORE1 a storage curve), destroyed on scope exit. */
struct PolygonFixture {
    SWMM_Engine eng = nullptr;
    PolygonFixture()
    {
        const QString dir = qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."));
        const QByteArray inp =
            QDir(dir).filePath(QStringLiteral("section_geometry/polygon_sections.inp")).toUtf8();
        eng = swmm_engine_create();
        if (eng && swmm_engine_open(eng, inp.constData(), nullptr, nullptr, nullptr) != SWMM_OK) {
            swmm_engine_destroy(eng);
            eng = nullptr;
        }
    }
    ~PolygonFixture()
    {
        if (eng) {
            swmm_engine_close(eng);
            swmm_engine_destroy(eng);
        }
    }
    PolygonFixture(const PolygonFixture &) = delete;
    PolygonFixture &operator=(const PolygonFixture &) = delete;
};

/*! Full depth of link \p link's section in \p eng, or -1. */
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

/*! The list row (view model) showing \p name, or an invalid index. */
QModelIndex listRow(CurveEditorDialog &dlg, const QString &name)
{
    QAbstractItemModel *list = dlg.listView()->model();
    for (int r = 0; r < list->rowCount(); ++r)
        if (list->index(r, 0).data().toString() == name)
            return list->index(r, 0);
    return {};
}

/*! Show \p name in the editor, as a click in the list does. */
bool pick(CurveEditorDialog &dlg, const QString &name)
{
    const QModelIndex row = listRow(dlg, name);
    if (!row.isValid())
        return false;
    dlg.listView()->setCurrentIndex(row);
    return true;
}

/*! The boundary the section editor shows (a draft copy), or null. */
SectionGeometryProvider *shownSection(CurveEditorDialog &dlg)
{
    auto *editor = dlg.findChild<SectionGeometryEditor *>(QStringLiteral("curve_sectionEditor"));
    return editor ? qobject_cast<SectionGeometryProvider *>(editor->source()) : nullptr;
}

/*! The section editor's vertex table. */
QAbstractItemModel *vertexTable(CurveEditorDialog &dlg)
{
    auto *view = dlg.findChild<QTableView *>(QStringLiteral("sectionVertexTable"));
    return view ? view->model() : nullptr;
}

/*! Index of the curve \p name with table type \p type in \p eng, or -1. */
int tableIndexOfType(SWMM_Engine eng, const char *name, int type)
{
    for (int i = 0, n = swmm_table_count(eng); i < n; ++i) {
        int t = -1;
        const char *id = swmm_table_id(eng, i);
        if (swmm_table_get_type(eng, i, &t) == SWMM_OK && t == type && id &&
            QString::fromUtf8(id) == QString::fromUtf8(name))
            return i;
    }
    return -1;
}

} // namespace

class TestCurveEditorDialog : public QObject
{
    Q_OBJECT

private slots:
    /**
     * @brief Require whole, shown, separate axis labels for every curve type.
     * Representative ranges per type (storage areas in the tens of thousands, tidal hours 0..23,
     * normalized shapes) at the dialog's 960 px and at 700 px; labels go to the evidence folder.
     */
    void axisLabelsAreWholeForEveryCurveType()
    {
        using namespace chartaxislabels;
        const FreshSettings settings;
        struct Case {
            CurveType type;
            double xMax, yMin, yMax;
        };
        const QList<Case> cases{
            {CurveType::Storage, 12.5, 0.0, 45678.9}, {CurveType::Diversion, 150.0, 0.0, 60.0},
            {CurveType::Rating, 8.3, 0.0, 250.0},     {CurveType::Shape, 1.0, 0.0, 1.2},
            {CurveType::Control, 10.0, 0.0, 1.0},     {CurveType::Tidal, 23.0, 1.2, 5.7},
            {CurveType::Pump1, 5000.0, 0.0, 12.0},    {CurveType::Pump2, 10.0, 0.0, 3.75},
            {CurveType::Pump5, 10.0, 0.0, 3.75}};
        QFile log(evidenceDir() + QStringLiteral("/curve_editor_labels.txt"));
        QVERIFY(log.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
        QStringList problems;
        for (const Case &c : cases) {
            for (int width : {960, 700}) {
                CurveRegistry reg;
                auto *curve = reg.create(QStringLiteral("CV"), c.type);
                QVERIFY(curve);
                QVector<CurvePoint> points;
                for (int i = 0; i <= 4; ++i)
                    points.append({c.xMax * i / 4.0, c.yMin + (c.yMax - c.yMin) * i / 4.0});
                QVERIFY(curve->setAllPoints(points));
                QUndoStack stack;
                CurveEditorDialog dlg(&reg, &stack);
                dlg.openForCurve(QStringLiteral("CV"));
                dlg.resize(width, 560);
                dlg.show();
                QVERIFY(QTest::qWaitForWindowExposed(&dlg));
                QCoreApplication::processEvents();
                QChart *chart = dlg.chartView()->chart();
                for (Qt::Alignment side : {Qt::AlignBottom, Qt::AlignLeft}) {
                    const QList<Label> labels = tickLabels(chart, side);
                    const QString tag = QStringLiteral("type %1 %2 at %3 px (plot %4 x %5)")
                                            .arg(int(c.type))
                                            .arg(side == Qt::AlignBottom ? "x" : "y")
                                            .arg(width)
                                            .arg(chart->plotArea().width())
                                            .arg(chart->plotArea().height());
                    log.write((tag + QStringLiteral(": ") + describe(labels) + '\n').toUtf8());
                    for (const QString &fault : faults(labels))
                        problems << tag + QStringLiteral(": ") + fault;
                    if (shownTexts(labels).size() < 2)
                        problems << tag + QStringLiteral(": fewer than 2 labels shown");
                }
                if (width == 700)
                    dlg.chartView()->grab().save(
                        evidenceDir() + QStringLiteral("/curve_editor_%1.png").arg(int(c.type)));
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    /** @brief Owner 2026-12-06 (axis proposal P2): a tidal curve's x axis is in hours and ticks on
     *  clock hours. A tidal day 0..24 h, padded, reads 0 | 6 | 12 | 18 | 24, where decimal round
     *  steps gave 0 | 5 | 10 | 15 | 20 | 25; a pump curve over the same x keeps decimal steps. */
    void tidalCurveTicksOnClockHours()
    {
        using namespace chartaxislabels;
        const FreshSettings settings;
        for (CurveType type : {CurveType::Tidal, CurveType::Pump2}) {
            CurveRegistry reg;
            auto *curve = reg.create(QStringLiteral("CV"), type);
            QVERIFY(curve);
            QVector<CurvePoint> points;
            for (int i = 0; i <= 4; ++i)
                points.append({6.0 * i, 1.0 + i});
            QVERIFY(curve->setAllPoints(points));
            QUndoStack stack;
            CurveEditorDialog dlg(&reg, &stack);
            dlg.openForCurve(QStringLiteral("CV"));
            dlg.resize(960, 560);
            dlg.show();
            QVERIFY(QTest::qWaitForWindowExposed(&dlg));
            QCoreApplication::processEvents();
            QStringList values;
            for (const QString &text :
                 shownTexts(tickLabels(dlg.chartView()->chart(), Qt::AlignBottom)))
                values << QString::number(text.toDouble());
            const QString expected = type == CurveType::Tidal ? QStringLiteral("0 6 12 18 24")
                                                              : QStringLiteral("0 5 10 15 20 25");
            QCOMPARE(values.join(QLatin1Char(' ')), expected);
        }
    }

    /**
     *
     * @brief Require registry destruction to disable/hide the editor and empty its point model.
     * Deletes the registry/provider while the undo stack survives; does not invoke a stale
     * callback or delete a provider independently.
     *
     */
    void ownerRegistryDeletionInvalidatesEditor()
    {
        auto *registry = new CurveRegistry;
        auto *provider = registry->create(QStringLiteral("Owned"), CurveType::Storage);
        QVERIFY(provider);
        QUndoStack stack;
        CurveEditorDialog dialog(registry, &stack);
        dialog.show();
        delete registry;
        QVERIFY2(!dialog.isEnabled(),
                 "A closed registry must disable the editor before stale callbacks can mutate it.");
        QVERIFY(!dialog.isVisible());
        QCOMPARE(dialog.tableModel()->rowCount(), 0);
    }

    /**
     *
     * @brief Require undo-stack destruction to disable/hide the editor and clear its rows while
     * retaining its provider.
     * Checks exact provider identity in the surviving registry; no subsequent edit or undo.
     *
     */
    void undoOwnerDeletionInvalidatesEditor()
    {
        CurveRegistry registry;
        auto *provider = registry.create(QStringLiteral("Owned"), CurveType::Storage);
        QVERIFY(provider);
        auto *stack = new QUndoStack;
        CurveEditorDialog dialog(&registry, stack);
        dialog.show();
        delete stack;
        QVERIFY2(!dialog.isEnabled(), "The editor must not retain a dangling undo owner.");
        QVERIFY(!dialog.isVisible());
        QCOMPARE(dialog.tableModel()->rowCount(), 0);
        QVERIFY(registry.findByName(QStringLiteral("Owned")) == provider);
    }

    /**
     *
     * @brief Require a non-null point table with an accessible name and a nonempty dialog
     * description.
     * Checks metadata presence only, without exact wording, screen-reader or keyboard tests.
     *
     */
    void editorTableHasAccessiblePurpose()
    {
        CurveRegistry registry;
        auto *provider = registry.create(QStringLiteral("Owned"), CurveType::Storage);
        QUndoStack stack;
        CurveEditorDialog dialog(&registry, &stack);
        auto *table = dialog.pointTable();
        QVERIFY(table);
        QVERIFY2(!table->accessibleName().isEmpty(),
                 "Data tables need a specific accessible name, beyond their row/column cells.");
        QVERIFY2(!dialog.accessibleDescription().isEmpty(),
                 "Live editors must explain that Close does not undo applied edits.");
    }

    /**
     *
     * @brief Require createNew to expose no provider/rows and leave the original registry
     * provider intact.
     * Deletes the heap dialog before checking registry count and identity; no draft submit
     * or point edit is performed.
     *
     */
    void newDraftDoesNotBindAnExistingObject()
    {
        CurveRegistry registry;
        auto *provider = registry.create(QStringLiteral("Owned"), CurveType::Storage);
        QUndoStack stack;
        auto *dialog = CurveEditorDialog::createNew(&registry, &stack);
        const bool hasNoProvider = dialog->currentProvider() == nullptr;
        const int rows = dialog->tableModel()->rowCount();
        delete dialog;
        QVERIFY2(
            hasNoProvider,
            "Creating a new object must not silently expose the previously selected object for editing.");
        QCOMPARE(rows, 0);
        QCOMPARE(registry.providerCount(), 1);
        QVERIFY(registry.findByName(QStringLiteral("Owned")) == provider);
    }

    /**
     *
     * @brief Require rejection of an initially unchosen curve picker to return empty and preserve
     * the registry count.
     * A capture-free queued callback rejects the active modal curve dialog; no chosen-name
     * or accepted-picker scenario is covered.
     *
     */
    void cancelEmptyPickerDoesNotChooseExistingObject()
    {
        CurveRegistry registry;
        QVERIFY(registry.create(QStringLiteral("Owned"), CurveType::Storage));
        QUndoStack stack;
        QTimer::singleShot(0, [] {
            if (auto *dialog = qobject_cast<CurveEditorDialog *>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        const QString selected = CurveEditorDialog::pickCurve(&registry, &stack, {});
        QVERIFY2(
            selected.isEmpty(),
            "Closing an uncommitted new-object picker must not select an unrelated existing object.");
        QCOMPARE(registry.providerCount(), 1);
    }

    // ── CurveProvider ───────────────────────────────────────────────────────

    /**
     *
     * @brief Require descending x coordinates to fail with one rejection and a sorted three-point
     * vector to succeed.
     * Checks accepted count only, without post-refusal data comparison or non-finite points.
     *
     */
    void setAllPoints_RejectsNonMonotone()
    {
        CurveProvider p(QStringLiteral("c"), CurveType::Storage);
        QSignalSpy rejected(&p, &CurveProvider::mutationRejected);
        // Non-monotone X.
        QVERIFY(!p.setAllPoints({{0.0, 1.0}, {2.0, 2.0}, {1.0, 3.0}}));
        QCOMPARE(rejected.size(), 1);

        // Monotone OK.
        QVERIFY(p.setAllPoints({{0.0, 1.0}, {1.0, 2.0}, {2.0, 3.0}}));
        QCOMPARE(p.pointCount(), 3);
    }

    /**
     *
     * @brief Require an accepted y edit to store five and emit once while index99 is refused.
     * Uses a rating curve; does not check rejection count/payload or non-finite values.
     *
     */
    void setYAt_ValidatesIndex()
    {
        CurveProvider p(QStringLiteral("c"), CurveType::Rating);
        QVERIFY(p.setAllPoints({{0.0, 1.0}, {1.0, 2.0}}));
        QSignalSpy changed(&p, &CurveProvider::pointsChanged);

        QVERIFY(p.setYAt(1, 5.0));
        QCOMPARE(p.pointAt(1).y, 5.0);
        QCOMPARE(changed.size(), 1);

        QVERIFY(!p.setYAt(99, 1.0)); // out of range
    }

    /**
     *
     * @brief Require moving the middle x outside either neighbor to fail and an interior point
     * to store x/y.
     * Checks accepted point 0.5/99 on a tidal curve; does not check equal-neighbor bounds,
     * rejection signals or hydraulic interpretation of the values.
     *
     */
    void setPointAt_EnforcesNeighbourMonotone()
    {
        CurveProvider p(QStringLiteral("c"), CurveType::Tidal);
        QVERIFY(p.setAllPoints({{0.0, 0.0}, {1.0, 1.0}, {2.0, 2.0}}));

        // Try to move middle point's X below left neighbor.
        QVERIFY(!p.setPointAt(1, -0.5, 99.0));
        // Try to move middle point's X above right neighbor.
        QVERIFY(!p.setPointAt(1, 3.0, 99.0));
        // Valid in-between move.
        QVERIFY(p.setPointAt(1, 0.5, 99.0));
        QCOMPARE(p.pointAt(1).x, 0.5);
        QCOMPARE(p.pointAt(1).y, 99.0);
    }

    /**
     *
     * @brief Require front/end insertion to retain ascending x order and duplicate x to return
     * minus one.
     * Checks indices, count and all three x values, then unchanged count after collision;
     * does not assert every y value or signal count.
     *
     */
    void insertPoint_SortsAndRejectsCollision()
    {
        CurveProvider p(QStringLiteral("c"), CurveType::Storage);
        QCOMPARE(p.insertPoint(2.0, 20.0), 0);
        QCOMPARE(p.insertPoint(1.0, 10.0), 0); // inserts at front
        QCOMPARE(p.insertPoint(3.0, 30.0), 2); // inserts at end
        QCOMPARE(p.pointCount(), 3);
        QCOMPARE(p.pointAt(0).x, 1.0);
        QCOMPARE(p.pointAt(1).x, 2.0);
        QCOMPARE(p.pointAt(2).x, 3.0);

        // Collision rejected.
        QCOMPARE(p.insertPoint(2.0, 99.0), -1);
        QCOMPARE(p.pointCount(), 3);
    }

    /**
     *
     * @brief Require unsorted duplicate indices to remove each target once and retain x
     * zero/two/four.
     * Uses indices one/three/one; no invalid-index, all-point removal or undo scenario.
     *
     */
    void removePointsAt_HandlesDuplicateAndReverse()
    {
        CurveProvider p(QStringLiteral("c"), CurveType::Storage);
        QVERIFY(p.setAllPoints({{0.0, 0.0}, {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}}));
        // Reverse + duplicate indices.
        p.removePointsAt({1, 3, 1}); // removes 3 and 1 (1 dedup'd)
        QCOMPARE(p.pointCount(), 3);
        QCOMPARE(p.pointAt(0).x, 0.0);
        QCOMPARE(p.pointAt(1).x, 2.0);
        QCOMPARE(p.pointAt(2).x, 4.0);
    }

    /**
     *
     * @brief Require changing storage to Pump3 to emit once and retain point count two.
     * Does not compare point values, assert stored type explicitly or test same-type no-op.
     *
     */
    void setType_EmitsAndKeepsPoints()
    {
        CurveProvider p(QStringLiteral("c"), CurveType::Storage);
        QVERIFY(p.setAllPoints({{0.0, 0.0}, {1.0, 1.0}}));
        QSignalSpy typeSpy(&p, &CurveProvider::typeChanged);
        p.setType(CurveType::Pump3);
        QCOMPARE(typeSpy.size(), 1);
        QCOMPARE(p.pointCount(), 2); // unchanged
    }

    // ── CurveRegistry ───────────────────────────────────────────────────────

    /**
     *
     * @brief Exercise create, case-insensitive find, duplicate/rename collision refusal,
     * successful rename and remove.
     * Checks provider identities and final count; does not inspect registry signals, old-name
     * absence after rename or engine mirroring in this case.
     *
     */
    void registry_CRUD()
    {
        CurveRegistry reg;
        auto *a = reg.create(QStringLiteral("CV_A"), CurveType::Storage);
        QVERIFY(a);
        QCOMPARE(reg.providerCount(), 1);
        QCOMPARE(reg.findByName(QStringLiteral("cv_a")), a); // case-insensitive

        // Duplicate rejected.
        QVERIFY(reg.create(QStringLiteral("CV_A"), CurveType::Pump1) == nullptr);

        // Rename happy path + collision rejection.
        auto *b = reg.create(QStringLiteral("CV_B"), CurveType::Rating);
        QVERIFY(b);
        QVERIFY(!reg.rename(b, QStringLiteral("CV_A"))); // collision
        QVERIFY(reg.rename(a, QStringLiteral("CV_NEW")));
        QCOMPARE(reg.findByName(QStringLiteral("CV_NEW")), a);

        reg.remove(a);
        QCOMPARE(reg.providerCount(), 1);
    }

    // ── CurvePointTableModel ────────────────────────────────────────────────

    /**
     *
     * @brief Require a three-point binding to expose two columns and route y/x edits into its
     * provider.
     * Checks initial row-zero display and accepted row-one values99/0.5; does not assert
     * refresh signals, invalid edits or undo history.
     *
     */
    void tableModel_BindsAndRefreshes()
    {
        CurveProvider p(QStringLiteral("c"), CurveType::Storage);
        QVERIFY(p.setAllPoints({{0.0, 1.0}, {1.0, 2.0}, {2.0, 3.0}}));
        CurvePointTableModel m;
        m.setProvider(&p);

        QCOMPARE(m.rowCount(), 3);
        QCOMPARE(m.columnCount(), 2);
        QCOMPARE(m.data(m.index(0, 0)).toDouble(), 0.0);
        QCOMPARE(m.data(m.index(0, 1)).toDouble(), 1.0);

        // setData(Y) routes through setYAt.
        QVERIFY(m.setData(m.index(1, 1), 99.0));
        QCOMPARE(p.pointAt(1).y, 99.0);

        // setData(X) routes through setPointAt (in-range value).
        QVERIFY(m.setData(m.index(1, 0), 0.5));
        QCOMPARE(p.pointAt(1).x, 0.5);
    }

    // ── CurveEditorDialog ───────────────────────────────────────────────────

    /**
     *
     * @brief Require edit-mode construction to bind the first curve and expose its three-by-two
     * table.
     * A second curve is present; no window exposure, list selection change or persistence.
     *
     */
    /*! A-07/A-27: notifyUser() shows the text on the given status bar, records it with the
     *  window title in the Message Log sink and announces it (assertively for an error); with
     *  no sink, no status bar or no context it still does the rest. */
    void notifyUserReachesStatusLogAndScreenReader()
    {
        QWidget window;
        window.setWindowTitle(QStringLiteral("Curve Editor[*]"));
        auto *status = new QStatusBar(&window);
        QList<QPair<NoticeSeverity, QString>> notices;
        openswmmvis::ui::setNoticeSink(
            [&](NoticeSeverity s, const QString &t) { notices.append({s, t}); });
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        g_announcements.clear();
        g_politeness.clear();
        const auto previous = QAccessible::installUpdateHandler(recordAnnouncement);
#endif
        openswmmvis::ui::notifyUser(&window, NoticeSeverity::Warning,
                                    QStringLiteral("Paste rejected: no rows"), status, 4000);
        openswmmvis::ui::notifyUser(&window, NoticeSeverity::Error,
                                    QStringLiteral("File could not be read"));
        openswmmvis::ui::notifyUser(nullptr, NoticeSeverity::Information,
                                    QStringLiteral("No context"));
        openswmmvis::ui::setNoticeSink({});
        openswmmvis::ui::notifyUser(&window, NoticeSeverity::Warning,
                                    QStringLiteral("Not logged"), status);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QAccessible::installUpdateHandler(previous);
#endif

        QCOMPARE(status->currentMessage(), QStringLiteral("Not logged"));
        QCOMPARE(notices.size(), 3);
        QCOMPARE(notices[0].first, NoticeSeverity::Warning);
        QCOMPARE(notices[0].second, QStringLiteral("Curve Editor: Paste rejected: no rows"));
        QCOMPARE(notices[1].first, NoticeSeverity::Error);
        QCOMPARE(notices[2].second, QStringLiteral("No context"));
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QCOMPARE(g_announcements,
                 QStringList({QStringLiteral("Paste rejected: no rows"),
                              QStringLiteral("File could not be read"),
                              QStringLiteral("Not logged")}));
        QCOMPARE(g_politeness[1], QAccessible::AnnouncementPoliteness::Assertive);
        QCOMPARE(g_politeness[0], QAccessible::AnnouncementPoliteness::Polite);
#endif
    }

    /*! A-27: a rejected curve rename no longer vanishes with the status message: it reaches
     *  the Message Log with the editor's title and is announced. */
    void renameCollisionIsLoggedAndAnnounced()
    {
        CurveRegistry reg;
        QVERIFY(reg.create(QStringLiteral("CV_A"), CurveType::Storage));
        QVERIFY(reg.create(QStringLiteral("CV_B"), CurveType::Storage));
        QUndoStack stack;
        CurveEditorDialog dlg(&reg, &stack);
        QList<QPair<NoticeSeverity, QString>> notices;
        openswmmvis::ui::setNoticeSink(
            [&](NoticeSeverity s, const QString &t) { notices.append({s, t}); });
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        g_announcements.clear();
        const auto previous = QAccessible::installUpdateHandler(recordAnnouncement);
#endif
        auto *list = dlg.listView()->model();
        list->setData(list->index(1, 0), QStringLiteral("CV_A"));
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QAccessible::installUpdateHandler(previous);
#endif
        openswmmvis::ui::setNoticeSink({});

        QVERIFY(reg.findByName(QStringLiteral("CV_B")));
        QCOMPARE(notices.size(), 1);
        QCOMPARE(notices[0].first, NoticeSeverity::Warning);
        QVERIFY2(notices[0].second.contains(QStringLiteral("CV_A")) &&
                     notices[0].second.startsWith(dlg.windowTitle().remove(QStringLiteral("[*]"))),
                 qPrintable(notices[0].second));
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QCOMPARE(g_announcements.size(), 1);
        QVERIFY(g_announcements[0].contains(QStringLiteral("already exists")));
#endif
    }

    void dialog_OpensAndBindsFirstProvider()
    {
        CurveRegistry reg;
        auto *a = reg.create(QStringLiteral("CV_A"), CurveType::Storage);
        QVERIFY(a);
        QVERIFY(a->setAllPoints({{0.0, 0.0}, {1.0, 10.0}, {2.0, 40.0}}));
        QVERIFY(reg.create(QStringLiteral("CV_B"), CurveType::Pump1));

        QUndoStack stack;
        CurveEditorDialog dlg(&reg, &stack);
        QVERIFY(dlg.currentProvider() == a);
        QCOMPARE(dlg.tableModel()->rowCount(), 3);
        QCOMPARE(dlg.tableModel()->columnCount(), 2);
    }

    /**
     *
     * @brief Require selecting visible list row one to bind the second curve through the dialog's
     * proxy model.
     * Checks initial identity, visible count two and final identity after pending-event
     * delivery; no point modification or table-content comparison.
     *
     */
    void dialog_ListSelectionRebinds()
    {
        CurveRegistry reg;
        auto *a = reg.create(QStringLiteral("CV_A"), CurveType::Storage);
        auto *b = reg.create(QStringLiteral("CV_B"), CurveType::Pump3);
        QVERIFY(a && b);

        QUndoStack stack;
        CurveEditorDialog dlg(&reg, &stack);
        QVERIFY(dlg.currentProvider() == a);

        // Post-filter the dialog wraps the source QStandardItemModel in a
        // QSortFilterProxyModel for the curve-type filter. Tests interact
        // with the view-visible (proxy) model.
        auto *lm = dlg.listView()->model();
        QVERIFY(lm && lm->rowCount() == 2);
        dlg.listView()->setCurrentIndex(lm->index(1, 0));
        QTest::qWait(0);
        QCOMPARE(dlg.currentProvider(), b);
    }

    /**
     *
     * @brief Require a valid draft name to enable submission, enter Edit and emit one
     * provider-added notification.
     * Checks initial CreateNew/disabled state, create-card controls and final name lookup;
     * deletes the heap editor. Does not compare registry count or save/reopen a file.
     *
     */
    void createNew_TransitionsToEditAndAddsProvider()
    {
        CurveRegistry reg;
        QUndoStack stack;
        QSignalSpy addedSpy(&reg, &CurveRegistry::providerAdded);

        auto *dlg = CurveEditorDialog::createNew(&reg, &stack);
        QVERIFY(dlg);
        QCOMPARE(int(dlg->mode()), int(CurveEditorDialog::Mode::CreateNew));

        auto *edit = findCreateNameEdit(dlg);
        auto *btn = findCreateBtn(dlg);
        QVERIFY(edit && btn);
        QVERIFY(!dlg->isCreateEnabled());

        edit->setText(QStringLiteral("CV_NEW"));
        QVERIFY(dlg->isCreateEnabled());

        dlg->submitCreateNew();
        QCOMPARE(int(dlg->mode()), int(CurveEditorDialog::Mode::Edit));
        QCOMPARE(addedSpy.size(), 1);
        QVERIFY(reg.findByName(QStringLiteral("CV_NEW")) != nullptr);
        delete dlg;
    }

    /**
     *
     * @brief Require two Add actions followed by selected-last-row deletion to retain one net
     * added point.
     * Checks provider counts relative to the original size; does not assert coordinates,
     * undo state or file persistence.
     *
     */
    void addAndDeleteRow_RoundTrip()
    {
        CurveRegistry reg;
        auto *p = reg.create(QStringLiteral("CV"), CurveType::Storage);
        QVERIFY(p);
        QUndoStack stack;
        CurveEditorDialog dlg(&reg, &stack);
        QCOMPARE(dlg.currentProvider(), p);

        // Rows change the editor's draft; the curve changes at Apply.
        auto *draft = dlg.editedCurve();
        QVERIFY(draft && draft != p);
        const int n0 = p->pointCount();
        dlg.invokeAddRow();
        QCOMPARE(draft->pointCount(), n0 + 1);
        dlg.invokeAddRow();
        QCOMPARE(draft->pointCount(), n0 + 2);

        // Select the last row + delete.
        dlg.pointTable()->selectRow(draft->pointCount() - 1);
        dlg.invokeDeleteRows();
        QCOMPARE(draft->pointCount(), n0 + 1);
        QCOMPARE(p->pointCount(), n0);
        QVERIFY(dlg.draftSession()->apply());
        QCOMPARE(p->pointCount(), n0 + 1);
        QCOMPARE(stack.count(), 1); // one Apply, one step
    }

    // The editor used to be dismissable only from the title bar. The Close
    // box must hide it, and must not be the default button — Enter in a point
    // cell has to commit the cell, never close the editor.
    /**
     *
     * @brief Require an exposed editor's Close button to be nondefault/non-auto-default and hide
     * the dialog.
     * Runs shared accessibility assertions; does not send Enter from a point cell or inspect
     * settings/engine data in this case.
     *
     */
    void closeButton_HidesDialog()
    {
        CurveRegistry reg;
        QVERIFY(reg.create(QStringLiteral("CV"), CurveType::Storage));
        QUndoStack stack;
        CurveEditorDialog dlg(&reg, &stack);
        dlg.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dlg));

        // The Close button sits in the Apply / Revert footer.
        auto *btn = dlg.findChild<QPushButton *>(QStringLiteral("curve_closeBtn"));
        QVERIFY(btn);
        QVERIFY(!btn->isDefault());
        QVERIFY(!btn->autoDefault());
        swmmvis_test::assertDialogA11y(&dlg);

        btn->click();
        QTRY_VERIFY(!dlg.isVisible());
    }

    // Tutorial bug report (2026-10-17): a curve authored in the editor stayed
    // in the registry and never reached the engine, so the saved .inp had no
    // [CURVES] entry for it. Closing the editor flushes every provider, and a
    // second flush must not duplicate the points.
    /**
     *
     * @brief Require authored rating points to reach the native engine immediately and stay
     * unduplicated after close/flush.
     * Uses a scope-owned engine, checks three points before opening the dialog, exposes/
     * closes it and checks count after another saveToEngine returning one. No input-file
     * round trip or exact point-value readback is performed.
     *
     */
    void closingEditorFlushesCurvesToEngine()
    {
        SWMM_Engine eng = swmm_engine_new();
        QVERIFY(eng);
        auto cleanup = qScopeGuard([eng] { swmm_engine_destroy(eng); });

        CurveRegistry reg;
        QCOMPARE(reg.loadFromEngine(eng), 0); // binds the engine handle
        auto *p = reg.create(QStringLiteral("RC1"), CurveType::Rating);
        QVERIFY(p);
        QVERIFY(p->insertPoint(0.0, 0.0) >= 0);
        QVERIFY(p->insertPoint(1.0, 2.0) >= 0);
        QVERIFY(p->insertPoint(2.0, 5.0) >= 0);
        // The curve reaches the engine at creation, points included, so a
        // pump or outlet can use it while the editor is still open.
        {
            const int idx0 = swmm_table_index(eng, "RC1");
            QVERIFY2(idx0 >= 0, "create must add the curve to the engine");
            int n0 = 0;
            QCOMPARE(swmm_table_get_point_count(eng, idx0, &n0), SWMM_OK);
            QCOMPARE(n0, 3);
        }

        QUndoStack stack;
        {
            CurveEditorDialog dlg(&reg, &stack);
            dlg.show();
            QVERIFY(QTest::qWaitForWindowExposed(&dlg));
            dlg.close();
            QTRY_VERIFY(!dlg.isVisible());
        }

        const int idx = swmm_table_index(eng, "RC1");
        QVERIFY2(idx >= 0, "closing the editor must create the engine table");
        int n = 0;
        QCOMPARE(swmm_table_get_point_count(eng, idx, &n), SWMM_OK);
        QCOMPARE(n, 3);

        QCOMPARE(reg.saveToEngine(), 1);
        QCOMPARE(swmm_table_get_point_count(eng, idx, &n), SWMM_OK);
        QCOMPARE(n, 3);
    }

    // A pump curve created in the editor must be assignable while the editor
    // is open, keep its engine table through renames and type changes, and
    // never leave a stale copy behind.
    /**
     *
     * @brief Require immediate native curve creation, type/rename identity retention and removal
     * without stale copies.
     * Checks Pump3 type, same native index after rename, one curve after flush, then permits
     * a timeseries and curve sharing Shared while total native table count becomes three.
     * Removes the renamed curve and checks lookup absence; no pump assignment/run occurs.
     *
     */
    void createdCurveIsInEngineAndFollowsRenameAndType()
    {
        SWMM_Engine eng = swmm_engine_new();
        QVERIFY(eng);
        auto cleanup = qScopeGuard([eng] { swmm_engine_destroy(eng); });
        CurveRegistry reg;
        QCOMPARE(reg.loadFromEngine(eng), 0);

        auto *p = reg.create(QStringLiteral("PC1"), CurveType::Pump1);
        QVERIFY(p);
        const int idx = swmm_table_index(eng, "PC1");
        QVERIFY(idx >= 0);
        QCOMPARE(swmm_table_count(eng), 1);

        p->setType(CurveType::Pump3);
        int t = -1;
        QCOMPARE(swmm_table_get_type(eng, idx, &t), SWMM_OK);
        QCOMPARE(t, int(CurveType::Pump3));

        QVERIFY(reg.rename(p, QStringLiteral("LiftCurve")));
        QCOMPARE(swmm_table_index(eng, "PC1"), -1);
        QCOMPARE(swmm_table_index(eng, "LiftCurve"), idx);
        QCOMPARE(reg.saveToEngine(), 1);
        QCOMPARE(swmm_table_count(eng), 1); // no second copy after a flush

        // A timeseries may share a curve's name; it must not be mistaken
        // for the curve.
        QCOMPARE(swmm_timeseries_add(eng, "Shared"), SWMM_OK);
        auto *q = reg.create(QStringLiteral("Shared"), CurveType::Storage);
        QVERIFY(q);
        QCOMPARE(swmm_table_count(eng), 3);

        reg.remove(p);
        QCOMPARE(swmm_table_index(eng, "LiftCurve"), -1);
    }

    // Column headers and axis titles carry the project's units.
    /**
     *
     * @brief Require project unit changes to refresh pump headers, helper titles and the
     * horizontal chart-axis title.
     * Sets process-wide active UnitSystem to a local CFS/CMS instance and resets it to null
     * on scope exit rather than restoring a previous pointer. Checks storage/pump/tidal/
     * shape label examples; does not convert point data or compare plotted coordinates.
     *
     */
    void headersAndAxesCarryUnits()
    {
        const auto restore = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        UnitSystem us;
        us.setFlowUnits(swmm_CFS);
        UnitSystem::setActiveProject(&us);

        CurveRegistry reg;
        auto *p = reg.create(QStringLiteral("PC"), CurveType::Pump3);
        QVERIFY(p);
        QUndoStack stack;
        CurveEditorDialog dlg(&reg, &stack);
        auto *model = dlg.tableModel();
        QCOMPARE(model->headerData(0, Qt::Horizontal).toString(), QStringLiteral("Head (ft)"));
        QCOMPARE(model->headerData(1, Qt::Horizontal).toString(), QStringLiteral("Flow (CFS)"));

        us.setFlowUnits(swmm_CMS);
        QCOMPARE(model->headerData(0, Qt::Horizontal).toString(), QStringLiteral("Head (m)"));
        QCOMPARE(model->headerData(1, Qt::Horizontal).toString(), QStringLiteral("Flow (CMS)"));

        QCOMPARE(CurveProvider::xTitle(CurveType::Storage), QStringLiteral("Depth (m)"));
        QCOMPARE(CurveProvider::yTitle(CurveType::Storage), QStringLiteral("Surface Area (m²)"));
        QCOMPARE(CurveProvider::xTitle(CurveType::Pump1), QStringLiteral("Volume (m³)"));
        QCOMPARE(CurveProvider::xTitle(CurveType::Pump5), QStringLiteral("Head (m)"));
        QCOMPARE(CurveProvider::xTitle(CurveType::Tidal), QStringLiteral("Hour (hr)"));
        QCOMPARE(CurveProvider::xTitle(CurveType::Shape), CurveProvider::xLabel(CurveType::Shape));

        const auto axes = dlg.chartView()->chart()->axes(Qt::Horizontal);
        QVERIFY(!axes.isEmpty());
        QCOMPARE(axes.first()->titleText(), QStringLiteral("Head (m)"));
    }

    // Apply / Revert plan, Phase 5: the editor edits a draft; Apply writes the
    // curve (type and points) to the engine as one project undo step that still
    // undoes after the editor is gone. The list marks the curve meanwhile.
    void draftReachesTheEngineAtApplyAsOneUndoStep()
    {
        SWMM_Engine eng = swmm_engine_new();
        QVERIFY(eng);
        auto cleanup = qScopeGuard([eng] { swmm_engine_destroy(eng); });
        CurveRegistry reg;
        QCOMPARE(reg.loadFromEngine(eng), 0);
        auto *p = reg.create(QStringLiteral("RC1"), CurveType::Rating);
        QVERIFY(p && p->setAllPoints({{0.0, 0.0}, {1.0, 2.0}, {2.0, 5.0}}));
        const int idx = swmm_table_index(eng, "RC1");
        const auto engineY1 = [eng, idx] {
            double x = 0, y = -1;
            swmm_table_get_point(eng, idx, 1, &x, &y);
            return y;
        };
        const auto engineType = [eng, idx] {
            int t = -1;
            swmm_table_get_type(eng, idx, &t);
            return t;
        };
        QCOMPARE(engineY1(), 2.0);

        QUndoStack stack;
        QPointer<CurveEditorDialog> dlg = new CurveEditorDialog(&reg, &stack);
        QVERIFY(dlg->tableModel()->setData(dlg->tableModel()->index(1, 1), 3.5));
        dlg->editedCurve()->setType(CurveType::Diversion);
        QVERIFY(dlg->draftSession()->hasDraft());
        QCOMPARE(engineY1(), 2.0); // nothing reached the model yet
        QCOMPARE(engineType(), int(CurveType::Rating));
        QCOMPARE(stack.count(), 0);
        const QModelIndex row = dlg->listView()->model()->index(0, 0);
        QVERIFY(row.data(Qt::FontRole).value<QFont>().italic());

        QVERIFY(dlg->draftSession()->apply());
        QCOMPARE(engineY1(), 3.5);
        QCOMPARE(engineType(), int(CurveType::Diversion));
        QCOMPARE(stack.count(), 1);
        QVERIFY(!row.data(Qt::FontRole).value<QFont>().italic());

        delete dlg; // the step must not need the editor
        stack.undo();
        QCOMPARE(engineY1(), 2.0);
        QCOMPARE(engineType(), int(CurveType::Rating));
        QCOMPARE(p->pointAt(1).y, 2.0);
        stack.redo();
        QCOMPARE(engineY1(), 3.5);
    }

    // Plan D5 / D8: deleting a curve in the editor is one undoable step; Undo
    // brings it back with its type and points, in the engine.
    void deleteUndoBringsBackTypeAndPoints()
    {
        SWMM_Engine eng = swmm_engine_new();
        QVERIFY(eng);
        auto cleanup = qScopeGuard([eng] { swmm_engine_destroy(eng); });
        CurveRegistry reg;
        QCOMPARE(reg.loadFromEngine(eng), 0);
        auto *p = reg.create(QStringLiteral("PC2"), CurveType::Pump2);
        QVERIFY(p && p->setAllPoints({{1.0, 10.0}, {2.0, 8.0}}));
        QUndoStack stack;
        {
            CurveEditorDialog dlg(&reg, &stack);
            QCOMPARE(dlg.currentProvider(), p);
            dlg.deleteCurrentSilently();
        }
        QCOMPARE(swmm_table_index(eng, "PC2"), -1);
        QCOMPARE(stack.count(), 1);
        stack.undo();
        const int idx = swmm_table_index(eng, "PC2");
        QVERIFY(idx >= 0);
        int t = -1, n = 0;
        swmm_table_get_type(eng, idx, &t);
        swmm_table_get_point_count(eng, idx, &n);
        QCOMPARE(t, int(CurveType::Pump2));
        QCOMPARE(n, 2);
        auto *back = reg.findByName(QStringLiteral("PC2"));
        QVERIFY(back && back->type() == CurveType::Pump2 && back->pointAt(1).y == 8.0);
        stack.redo();
        QCOMPARE(swmm_table_index(eng, "PC2"), -1);
    }

    // Review E-18: "1,5<tab>2,5" from a comma-decimal spreadsheet is the point
    // (1.5, 2.5), not (1, 5); a header row is skipped.
    void pasteReadsCommaDecimals()
    {
        const QLocale before;
        QLocale::setDefault(QLocale(QLocale::German, QLocale::Germany));
        auto restore = qScopeGuard([before] { QLocale::setDefault(before); });
        CurveRegistry reg;
        QVERIFY(reg.create(QStringLiteral("CV"), CurveType::Storage));
        QUndoStack stack;
        CurveEditorDialog dlg(&reg, &stack);
        QGuiApplication::clipboard()->setText(
            QStringLiteral("Depth\tArea\n1,5\t2,5\n3\t4\n"));
        QAction *paste = nullptr;
        for (QAction *a : dlg.actions())
            if (a->text() == QStringLiteral("Paste"))
                paste = a;
        QVERIFY(paste);
        paste->trigger();
        auto *draft = dlg.editedCurve();
        QCOMPARE(draft->pointCount(), 2);
        QCOMPARE(draft->pointAt(0).x, 1.5);
        QCOMPARE(draft->pointAt(0).y, 2.5);
        QCOMPARE(draft->pointAt(1).x, 3.0);
    }

    /** Table cell, row, paste and type edits are steps of the editor's undo:
     *  each undoes and redoes on the draft, and undoing all of them leaves no
     *  draft. None of it reaches the model. */
    void tableEditsUndoInTheEditor()
    {
        CurveRegistry reg;
        auto *p = reg.create(QStringLiteral("RC1"), CurveType::Rating);
        QVERIFY(p && p->setAllPoints({{0.0, 0.0}, {1.0, 2.0}, {2.0, 5.0}}));
        const CurveProvider::Params applied = p->params();
        QUndoStack stack;
        CurveEditorDialog dlg(&reg, &stack);
        QUndoStack *undo = dlg.draftUndoStack();
        CurveProvider *draft = dlg.editedCurve();
        QVERIFY(undo && draft && draft != p);
        QAction *paste = nullptr;
        for (QAction *a : dlg.actions())
            if (a->text() == QStringLiteral("Paste"))
                paste = a;
        auto *type = dlg.findChild<QComboBox *>(QStringLiteral("curve_typeCombo"));
        QVERIFY(paste && type);

        QVERIFY(dlg.tableModel()->setData(dlg.tableModel()->index(1, 1), 3.5)); // a cell
        QCOMPARE(undo->count(), 1);
        dlg.pointTable()->selectRow(2);
        dlg.invokeAddRow();
        QCOMPARE(draft->pointCount(), 4);
        QCOMPARE(undo->count(), 2);
        dlg.pointTable()->selectRow(0);
        dlg.invokeDeleteRows();
        QCOMPARE(draft->pointCount(), 3);
        QCOMPARE(undo->count(), 3);
        dlg.pointTable()->clearSelection();
        QGuiApplication::clipboard()->setText(QStringLiteral("10\t1\n11\t2\n"));
        paste->trigger(); // appended: two rows, one step
        QCOMPARE(draft->pointCount(), 5);
        QCOMPARE(undo->count(), 4);
        type->setCurrentIndex(type->findData(int(CurveType::Diversion)));
        QCOMPARE(draft->type(), CurveType::Diversion);
        QCOMPARE(undo->count(), 5);
        const CurveProvider::Params edited = draft->params();
        QVERIFY(dlg.draftSession()->hasDraft());

        for (int i = 0; i < 5; ++i)
            undo->undo();
        QVERIFY(draft->params() == applied);
        QCOMPARE(type->currentData().toInt(), int(CurveType::Rating)); // the box follows
        QVERIFY(!dlg.draftSession()->hasDraft());
        for (int i = 0; i < 5; ++i)
            undo->redo();
        QVERIFY(draft->params() == edited);
        QVERIFY(p->params() == applied);
        QCOMPARE(stack.count(), 0);
    }
    // Issue #15 Phase 6a: an XPOLYGON curve is listed with the table curves, is a type of the
    // filter, and is edited in the section geometry editor on a draft copy.
    void xpolygonCurvesAreListedAndEditedInTheSectionEditor()
    {
        using Column = openswmmvis::ui::SectionVertexTableModel::Column;
        const auto restore = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
        UnitSystem us;
        us.setFlowUnits(swmm_CFS);
        UnitSystem::setActiveProject(&us);
        PolygonFixture f;
        QVERIFY(f.eng);
        CurveRegistry curves;
        SectionGeometryRegistry sections;
        QVERIFY(curves.loadFromEngine(f.eng) >= 1);
        QCOMPARE(sections.loadFromEngine(f.eng), 2);
        QUndoStack stack;
        CurveEditorDialog dlg(&curves, &stack);
        dlg.setSectionRegistry(&sections);
        dlg.show();
        // As the app's dialog layout watcher does on show: every table column becomes Interactive
        // unless the dialog sized it itself.
        openswmmvis::ui::restoreDialogLayout(&dlg);
        QVERIFY(QTest::qWaitForWindowExposed(&dlg));
        QVERIFY(listRow(dlg, QStringLiteral("STORE1")).isValid());
        QVERIFY(listRow(dlg, QStringLiteral("PCIRC")).isValid());
        QVERIFY(listRow(dlg, QStringLiteral("PCHAN")).isValid());
        // The filter's XPOLYGON type keeps the two boundaries.
        auto *filter = dlg.findChild<QComboBox *>(QStringLiteral("curve_filterCombo"));
        QVERIFY(filter && filter->findData(kXpolygonType) >= 0);
        filter->setCurrentIndex(filter->findData(kXpolygonType));
        QCOMPARE(dlg.listView()->model()->rowCount(), 2);

        // PCHAN is drawn in the section editor, on a copy, in place of the table and chart.
        QVERIFY(pick(dlg, QStringLiteral("PCHAN")));
        auto *editor =
            dlg.findChild<SectionGeometryEditor *>(QStringLiteral("curve_sectionEditor"));
        QVERIFY(editor && editor->isVisible());
        QVERIFY(!dlg.pointTable()->isVisible() && !dlg.chartView()->isVisible());
        SectionGeometryProvider *live = sections.findByName(QStringLiteral("PCHAN"));
        SectionGeometryProvider *shown = shownSection(dlg);
        QVERIFY(live && shown && shown != live);
        QVERIFY(shown->vertices() == live->vertices());
        QCOMPARE(dlg.currentProvider(), nullptr);
        swmmvis_test::assertDialogA11y(&dlg);
        // The vertex table carries the project's length unit.
        QCOMPARE(vertexTable(dlg)->headerData(Column::X, Qt::Horizontal).toString(),
                 QStringLiteral("X (ft)"));
        us.setFlowUnits(swmm_CMS);
        QCOMPARE(vertexTable(dlg)->headerData(Column::X, Qt::Horizontal).toString(),
                 QStringLiteral("X (m)"));
        // Issue #15 6e: every column is as wide as its header ("Segment length (m)" was cut).
        auto *view = editor->findChild<QTableView *>(QStringLiteral("sectionVertexTable"));
        QVERIFY(view);
        const QHeaderView *header = view->horizontalHeader();
        for (int i = 0; i < header->count(); ++i)
            QTRY_VERIFY2(
                header->sectionSize(i) >= header->sectionSizeHint(i),
                qPrintable(QStringLiteral("%1: %2 < %3")
                               .arg(view->model()->headerData(i, Qt::Horizontal).toString())
                               .arg(header->sectionSize(i))
                               .arg(header->sectionSizeHint(i))));

        // A table curve brings the table and chart back.
        filter->setCurrentIndex(0);
        QVERIFY(pick(dlg, QStringLiteral("STORE1")));
        QVERIFY(!editor->isVisible() && dlg.pointTable()->isVisible());
        QCOMPARE(dlg.currentProvider(), curves.findByName(QStringLiteral("STORE1")));
        // A table curve's type box has no XPOLYGON: a table is not a boundary.
        auto *type = dlg.findChild<QComboBox *>(QStringLiteral("curve_typeCombo"));
        QVERIFY(type && type->findData(kXpolygonType) < 0);
    }

    // Boundary edits stay in the draft (the editor's Undo) until Apply, which writes the curve and
    // builds the POLYGON links drawn from it again, as one project Undo step without the editor.
    void xpolygonDraftAppliesAndRebuildsItsLinks()
    {
        using Column = openswmmvis::ui::SectionVertexTableModel::Column;
        PolygonFixture f;
        QVERIFY(f.eng);
        CurveRegistry curves;
        SectionGeometryRegistry sections;
        curves.loadFromEngine(f.eng);
        QCOMPARE(sections.loadFromEngine(f.eng), 2);
        const auto engineY0 = [&f] {
            const QVector<SectionVertex> v =
                SectionGeometryRegistry::engineCurveVertices(f.eng, QStringLiteral("PCHAN"));
            return v.isEmpty() ? -1.0 : v.first().y;
        };
        QCOMPARE(engineY0(), 4.8);
        QVERIFY(qAbs(linkFullDepth(f.eng, "C2") - 2.4) < 1e-9);
        SectionGeometryProvider *live = sections.findByName(QStringLiteral("PCHAN"));
        QVERIFY(live);

        QUndoStack stack;
        QPointer<CurveEditorDialog> dlg = new CurveEditorDialog(&curves, &stack);
        dlg->setSectionRegistry(&sections);
        QVERIFY(pick(*dlg, QStringLiteral("PCHAN")));
        QAbstractItemModel *table = vertexTable(*dlg);
        QVERIFY(table);
        // Twice as tall: two steps of the editor's Undo, nothing in the model.
        QVERIFY(table->setData(table->index(0, Column::Y), 9.6));
        QVERIFY(table->setData(table->index(3, Column::Y), 9.6));
        QCOMPARE(dlg->draftUndoStack()->count(), 2);
        QVERIFY(dlg->draftSession()->hasDraft());
        QCOMPARE(live->vertices().first().y, 4.8);
        QCOMPARE(engineY0(), 4.8);
        QCOMPARE(stack.count(), 0);
        QVERIFY(listRow(*dlg, QStringLiteral("PCHAN")).data(Qt::FontRole).value<QFont>().italic());
        // Undo in the editor gives the step back; Redo takes it again.
        dlg->draftUndoStack()->undo();
        QCOMPARE(shownSection(*dlg)->vertices().at(3).y, 4.8);
        dlg->draftUndoStack()->redo();

        // Apply: the curve, and C2 built from it again (scale 0.5: 4.8 deep).
        QVERIFY(dlg->draftSession()->apply());
        QCOMPARE(engineY0(), 9.6);
        QCOMPARE(live->vertices().first().y, 9.6);
        QVERIFY2(qAbs(linkFullDepth(f.eng, "C2") - 4.8) < 1e-9,
                 qPrintable(QString::number(linkFullDepth(f.eng, "C2"))));
        QCOMPARE(stack.count(), 1);
        QVERIFY(!listRow(*dlg, QStringLiteral("PCHAN")).data(Qt::FontRole).value<QFont>().italic());
        // With the editor open, project Undo is a change elsewhere: the applied draft follows it.
        stack.undo();
        QCOMPARE(shownSection(*dlg)->vertices().first().y, 4.8);
        QVERIFY(!dlg->draftSession()->hasDraft());
        stack.redo();
        QCOMPARE(shownSection(*dlg)->vertices().first().y, 9.6);

        delete dlg; // the step must not need the editor
        stack.undo();
        QCOMPARE(engineY0(), 4.8);
        QCOMPARE(live->vertices().first().y, 4.8);
        QVERIFY(qAbs(linkFullDepth(f.eng, "C2") - 2.4) < 1e-9);
        stack.redo();
        QCOMPARE(engineY0(), 9.6);
    }

    // A boundary the engine cannot use (crossing chords) is shown but not applied.
    void xpolygonInvalidBoundaryIsNotApplied()
    {
        using Column = openswmmvis::ui::SectionVertexTableModel::Column;
        PolygonFixture f;
        QVERIFY(f.eng);
        CurveRegistry curves;
        SectionGeometryRegistry sections;
        curves.loadFromEngine(f.eng);
        QCOMPARE(sections.loadFromEngine(f.eng), 2);
        const QVector<SectionVertex> before =
            SectionGeometryRegistry::engineCurveVertices(f.eng, QStringLiteral("PCHAN"));
        QUndoStack stack;
        CurveEditorDialog dlg(&curves, &stack);
        dlg.setSectionRegistry(&sections);
        QVERIFY(pick(dlg, QStringLiteral("PCHAN")));
        QAbstractItemModel *table = vertexTable(dlg);
        QVERIFY(table);
        // The top corners swap sides: the walls cross.
        QVERIFY(table->setData(table->index(0, Column::X), 4.0));
        QVERIFY(table->setData(table->index(3, Column::X), -4.0));
        QVERIFY(dlg.draftSession()->hasDraft());
        const QString why = shownSection(dlg)->validation().message;
        QVERIFY(!shownSection(dlg)->validation().ok() && !why.isEmpty());
        QVERIFY(!dlg.draftSession()->apply());
        QCOMPARE(dlg.draftSession()->state(),
                 openswmmvis::ui::DataObjectDraftSession::State::Rejected);
        // The message names the curve and says what is wrong with it.
        QVERIFY2(dlg.draftSession()->message().contains(QStringLiteral("PCHAN")) &&
                     dlg.draftSession()->message().contains(why),
                 qPrintable(dlg.draftSession()->message()));
        QVERIFY(SectionGeometryRegistry::engineCurveVertices(f.eng, QStringLiteral("PCHAN")) ==
                before);
        QVERIFY(sections.findByName(QStringLiteral("PCHAN"))->vertices() == before);
        QCOMPARE(stack.count(), 0);
        QCOMPARE(shownSection(dlg)->vertices().first().x, 4.0); // the draft is kept
    }

    // Not edited, a boundary's draft follows changes made elsewhere; edited, it is kept and the
    // change elsewhere is reported.
    void xpolygonDraftFollowsTheModelUntilEdited()
    {
        using Column = openswmmvis::ui::SectionVertexTableModel::Column;
        PolygonFixture f;
        QVERIFY(f.eng);
        CurveRegistry curves;
        SectionGeometryRegistry sections;
        curves.loadFromEngine(f.eng);
        QCOMPARE(sections.loadFromEngine(f.eng), 2);
        SectionGeometryProvider *live = sections.findByName(QStringLiteral("PCHAN"));
        QVERIFY(live);
        QUndoStack stack;
        CurveEditorDialog dlg(&curves, &stack);
        dlg.setSectionRegistry(&sections);
        QVERIFY(pick(dlg, QStringLiteral("PCHAN")));
        QVector<SectionVertex> v = live->vertices();
        v[0].y = v[3].y = 6.0;
        QVERIFY(live->setAllVertices(v));
        QCOMPARE(shownSection(dlg)->vertices().first().y, 6.0);
        QVERIFY(!dlg.draftSession()->hasDraft());

        QAbstractItemModel *table = vertexTable(dlg);
        QVERIFY(table && table->setData(table->index(0, Column::Y), 7.0));
        v[0].y = v[3].y = 5.0;
        QVERIFY(live->setAllVertices(v));
        QCOMPARE(shownSection(dlg)->vertices().first().y, 7.0);
        QCOMPARE(dlg.draftSession()->state(),
                 openswmmvis::ui::DataObjectDraftSession::State::Conflict);

        // Deleted elsewhere, the curve takes its draft and the draft's Undo steps with it. C2 gives
        // up the curve first: a curve a link uses is not deleted.
        QCOMPARE(swmm_link_set_xsect(f.eng, swmm_link_index(f.eng, "C2"), SWMM_XSECT_CIRCULAR, 1.0,
                                     0.0, 0.0, 0.0),
                 SWMM_OK);
        QVERIFY(sections.remove(live));
        QCOMPARE(dlg.draftUndoStack()->count(), 0);
        QVERIFY(!dlg.draftSession()->hasDraft());
    }

    // New with the XPOLYGON type adds a boundary to the engine at once; names of both kinds of
    // curve are taken; Rename and Delete go through the section registry, Delete refuses a curve
    // a link uses and names the link, and Undo brings a deleted one back.
    void xpolygonCurvesAreCreatedRenamedAndDeleted()
    {
        PolygonFixture f;
        QVERIFY(f.eng);
        CurveRegistry curves;
        SectionGeometryRegistry sections;
        curves.loadFromEngine(f.eng);
        QCOMPARE(sections.loadFromEngine(f.eng), 2);
        QUndoStack stack;
        CurveEditorDialog dlg(&curves, &stack);
        dlg.setSectionRegistry(&sections);

        dlg.invokeNew();
        auto *createType = dlg.findChild<QComboBox *>(QStringLiteral("curve_createTypeCombo"));
        QLineEdit *name = findCreateNameEdit(&dlg);
        QVERIFY(createType && name && createType->findData(kXpolygonType) >= 0);
        createType->setCurrentIndex(createType->findData(kXpolygonType));
        name->setText(QStringLiteral("STORE1"));
        QVERIFY(!dlg.isCreateEnabled());
        name->setText(QStringLiteral("PCIRC"));
        QVERIFY(!dlg.isCreateEnabled());
        createType->setCurrentIndex(createType->findData(int(CurveType::Storage)));
        QVERIFY(!dlg.isCreateEnabled()); // a table curve cannot take a boundary's name either
        createType->setCurrentIndex(createType->findData(kXpolygonType));
        name->setText(QStringLiteral("PNEW"));
        QVERIFY(dlg.isCreateEnabled());
        dlg.submitCreateNew();
        SectionGeometryProvider *created = sections.findByName(QStringLiteral("PNEW"));
        QVERIFY(created && created->vertexCount() == 4);
        QVERIFY(tableIndexOfType(f.eng, "PNEW", kXpolygonType) >= 0);
        QCOMPARE(SectionGeometryRegistry::engineCurveVertices(f.eng, QStringLiteral("PNEW")).size(),
                 4);
        QVERIFY(shownSection(dlg) && shownSection(dlg)->vertices() == created->vertices());
        QCOMPARE(stack.count(), 1);

        // Rename: the engine curve follows.
        QVERIFY(pick(dlg, QStringLiteral("PCHAN")));
        QVERIFY(dlg.renameCurrent(QStringLiteral("PCH2")));
        QVERIFY(sections.findByName(QStringLiteral("PCH2")));
        QVERIFY(tableIndexOfType(f.eng, "PCH2", kXpolygonType) >= 0);
        QVERIFY(listRow(dlg, QStringLiteral("PCH2")).isValid());
        QCOMPARE(stack.count(), 2);
        // Renamed in the list itself.
        QVERIFY(dlg.listView()->model()->setData(listRow(dlg, QStringLiteral("PCH2")),
                                                 QStringLiteral("PCH3")));
        QVERIFY(sections.findByName(QStringLiteral("PCH3")));
        QVERIFY(tableIndexOfType(f.eng, "PCH3", kXpolygonType) >= 0);
        QCOMPARE(stack.count(), 3);

        // Delete PCIRC, which C1 uses: the engine keeps a curve in use
        // (HydroCouple/openswmm.engine#325), so Delete says so, naming C1, and deletes nothing;
        // the silent delete is refused too, with no Undo step.
        QVERIFY(pick(dlg, QStringLiteral("PCIRC")));
        QPushButton *del = nullptr;
        for (QPushButton *b : dlg.findChildren<QPushButton *>())
            if (b->text() == QStringLiteral("Delete"))
                del = b;
        QVERIFY(del && del->isEnabled());
        QString told;
        QTimer::singleShot(0, &dlg, [&told] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                told = box->text();
                box->button(QMessageBox::Ok)->click();
            }
        });
        del->click();
        QVERIFY2(told.contains(QStringLiteral("C1")), qPrintable(told));
        QVERIFY(sections.findByName(QStringLiteral("PCIRC")));
        const int steps = stack.count();
        dlg.deleteCurrentSilently();
        QVERIFY(sections.findByName(QStringLiteral("PCIRC")));
        QVERIFY(tableIndexOfType(f.eng, "PCIRC", kXpolygonType) >= 0);
        QVERIFY(listRow(dlg, QStringLiteral("PCIRC")).isValid());
        QCOMPARE(stack.count(), steps);

        // Delete PNEW, which nothing uses: it goes, and Undo brings it back.
        QVERIFY(pick(dlg, QStringLiteral("PNEW")));
        const QVector<SectionVertex> kept =
            SectionGeometryRegistry::engineCurveVertices(f.eng, QStringLiteral("PNEW"));
        QCOMPARE(kept.size(), 4);
        dlg.deleteCurrentSilently();
        QVERIFY(!sections.findByName(QStringLiteral("PNEW")));
        QCOMPARE(tableIndexOfType(f.eng, "PNEW", kXpolygonType), -1);
        QVERIFY(!listRow(dlg, QStringLiteral("PNEW")).isValid());
        stack.undo();
        SectionGeometryProvider *back = sections.findByName(QStringLiteral("PNEW"));
        QVERIFY(back && back->vertexCount() == 4);
        QVERIFY(tableIndexOfType(f.eng, "PNEW", kXpolygonType) >= 0);
        QVERIFY(SectionGeometryRegistry::engineCurveVertices(f.eng, QStringLiteral("PNEW")) ==
                kept);
        QVERIFY(listRow(dlg, QStringLiteral("PNEW")).isValid());
    }

    // A table curve a conduit's CUSTOM section uses is kept by the engine
    // (HydroCouple/openswmm.engine#325): engineCurveUsers names the conduit, and remove() keeps
    // the curve in the registry and the engine until the conduit leaves it.
    void tableCurveInUseIsNotRemoved()
    {
        PolygonFixture f;
        QVERIFY(f.eng);
        CurveRegistry curves;
        curves.loadFromEngine(f.eng);
        CurveProvider *shape = curves.create(QStringLiteral("SHP"), CurveType::Shape);
        QVERIFY(shape && shape->setAllPoints({{0.0, 1.0}, {0.5, 0.6}, {1.0, 0.2}}));
        const int idx = CurveRegistry::engineTableIndex(f.eng, QStringLiteral("SHP"));
        QVERIFY(idx >= 0);
        const int c2 = swmm_link_index(f.eng, "C2");
        QCOMPARE(swmm_link_set_xsect(f.eng, c2, SWMM_XSECT_CUSTOM, 2.0, idx, 0.0, 0.0), SWMM_OK);

        QCOMPARE(CurveRegistry::engineCurveUsers(f.eng, QStringLiteral("SHP")),
                 QStringList{QStringLiteral("C2")});
        QVERIFY(!curves.remove(shape));
        QCOMPARE(curves.findByName(QStringLiteral("SHP")), shape);
        QVERIFY(CurveRegistry::engineTableIndex(f.eng, QStringLiteral("SHP")) >= 0);

        QCOMPARE(swmm_link_set_xsect(f.eng, c2, SWMM_XSECT_CIRCULAR, 1.0, 0.0, 0.0, 0.0), SWMM_OK);
        QVERIFY(CurveRegistry::engineCurveUsers(f.eng, QStringLiteral("SHP")).isEmpty());
        QVERIFY(curves.remove(shape));
        QVERIFY(!curves.findByName(QStringLiteral("SHP")));
        QCOMPARE(CurveRegistry::engineTableIndex(f.eng, QStringLiteral("SHP")), -1);
    }

    // Issue #15 Phase 6c: Import replaces the boundary shown with a file's, as one step of the
    // editor's Undo; Export writes the boundary shown. Files go to SECTION_BOUNDARY_IO_OUT/editor.
    void xpolygonBoundaryIsImportedAndExported()
    {
        PolygonFixture f;
        QVERIFY(f.eng);
        CurveRegistry curves;
        SectionGeometryRegistry sections;
        curves.loadFromEngine(f.eng);
        QCOMPARE(sections.loadFromEngine(f.eng), 2);
        QUndoStack stack;
        CurveEditorDialog dlg(&curves, &stack);
        dlg.setSectionRegistry(&sections);
        dlg.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dlg));
        QVERIFY(pick(dlg, QStringLiteral("PCHAN")));
        auto *editor =
            dlg.findChild<SectionGeometryEditor *>(QStringLiteral("curve_sectionEditor"));
        auto *importButton = dlg.findChild<QPushButton *>(QStringLiteral("sectionImportButton"));
        auto *exportButton = dlg.findChild<QPushButton *>(QStringLiteral("sectionExportButton"));
        QVERIFY(editor && importButton && exportButton);
        QVERIFY(importButton->isVisible() && exportButton->isVisible());
        QTRY_VERIFY(editor->canvas()->width() > 0); // laid out, as when a user presses Import
        SectionGeometryProvider *live = sections.findByName(QStringLiteral("PCHAN"));
        QVERIFY(live);
        const QVector<SectionVertex> original = live->vertices();

        const QString dir =
            QDir(QStringLiteral(SECTION_BOUNDARY_IO_OUT)).filePath(QStringLiteral("editor"));
        QVERIFY(QDir().mkpath(dir));
        const auto writeFile = [&dir](const QString &name, const QByteArray &bytes) {
            QFile file(QDir(dir).filePath(name));
            if (!file.open(QIODevice::WriteOnly))
                return QString();
            file.write(bytes);
            return file.fileName();
        };

        // A CSV boundary far from the curve's: one step of the editor's Undo, the drawing fitted
        // to it; the model waits for Apply.
        const QVector<SectionVertex> pentagon{
            {1000, 1000, 0}, {1006, 1000, 0.2}, {1007, 1003, 0}, {1003, 1005, 0}, {999, 1003, 0}};
        const QString csv =
            writeFile(QStringLiteral("pentagon.csv"), writeBoundaryCsv(pentagon).toUtf8());
        QString error;
        QVERIFY2(editor->importBoundary(csv, &error), qPrintable(error));
        QVERIFY(shownSection(dlg)->vertices() == pentagon);
        for (const SectionVertex &p : pentagon) {
            const QPointF px = editor->canvas()->mapFromModel(QPointF(p.x, p.y));
            QVERIFY2(editor->canvas()->rect().contains(px.toPoint()),
                     qPrintable(QStringLiteral("(%1, %2) at (%3, %4) in %5 x %6")
                                    .arg(p.x)
                                    .arg(p.y)
                                    .arg(px.x())
                                    .arg(px.y())
                                    .arg(editor->canvas()->width())
                                    .arg(editor->canvas()->height())));
        }
        QCOMPARE(dlg.draftUndoStack()->count(), 1);
        QCOMPARE(dlg.draftUndoStack()->undoText(), QStringLiteral("Import Boundary"));
        QVERIFY(live->vertices() == original);
        QCOMPARE(stack.count(), 0);
        dlg.draftUndoStack()->undo();
        QVERIFY(shownSection(dlg)->vertices() == original);
        dlg.draftUndoStack()->redo();
        QVERIFY(shownSection(dlg)->vertices() == pentagon);

        // Export writes what is shown, as DXF or CSV by the file's name, with a value still in
        // its cell editor.
        auto *view = dlg.findChild<QTableView *>(QStringLiteral("sectionVertexTable"));
        QVERIFY(view);
        const QModelIndex cell =
            view->model()->index(2, openswmmvis::ui::SectionVertexTableModel::Column::Y);
        view->setCurrentIndex(cell);
        view->edit(cell);
        QWidget *typing = nullptr;
        for (QWidget *w : view->viewport()->findChildren<QWidget *>(Qt::FindDirectChildrenOnly))
            if (w->metaObject()->userProperty().isValid())
                typing = w;
        QVERIFY2(typing, "the vertex table opened no cell editor");
        QVERIFY(typing->setProperty(typing->metaObject()->userProperty().name(), 1004.0));
        QVector<SectionVertex> typed = pentagon;
        typed[2].y = 1004.0;
        for (const QString &name : {QStringLiteral("shown.csv"), QStringLiteral("shown.DXF")}) {
            const QString path = QDir(dir).filePath(name);
            QFile::remove(path);
            QVERIFY2(editor->exportBoundary(path, &error), qPrintable(error));
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QByteArray bytes = file.readAll();
            if (name.endsWith(QStringLiteral(".DXF"))) {
                const QVector<DxfPolyline> lines = readBoundaryDxf(bytes, &error);
                QVERIFY2(lines.size() == 1 && lines.first().vertices == typed, qPrintable(error));
            } else {
                QVERIFY2(readBoundaryCsv(QString::fromUtf8(bytes), &error) == typed,
                         qPrintable(error));
            }
        }
        QVERIFY(
            !editor->exportBoundary(QDir(dir).filePath(QStringLiteral("no/such/dir.csv")), &error));
        QVERIFY(!error.isEmpty());

        // A DXF with several polylines asks which; the one chosen is imported.
        const QString fixture =
            QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
                .filePath(QStringLiteral("section_geometry/boundary_polylines.dxf"));
        QStringList offered;
        QTimer::singleShot(0, &dlg, [&offered] {
            auto *ask = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            if (!ask)
                return;
            offered = ask->comboBoxItems();
            ask->setTextValue(offered.value(1));
            ask->accept();
        });
        QVERIFY2(editor->importBoundary(fixture, &error), qPrintable(error));
        QCOMPARE(offered.size(), 5);
        QVERIFY2(offered.value(1).contains(QStringLiteral("PIPE")) &&
                     offered.value(1).contains(QStringLiteral("4 vertices")),
                 qPrintable(offered.join(QStringLiteral(" | "))));
        QCOMPARE(shownSection(dlg)->vertexCount(), 4);
        QCOMPARE(shownSection(dlg)->vertices().at(1).y, -1.0);
        QCOMPARE(dlg.draftUndoStack()->count(), 3); // import, the typed value, import

        // Canceling the choice imports nothing and gives no reason.
        QTimer::singleShot(0, &dlg, [] {
            if (auto *ask = qobject_cast<QInputDialog *>(QApplication::activeModalWidget()))
                ask->reject();
        });
        error = QStringLiteral("unset");
        QVERIFY(!editor->importBoundary(fixture, &error));
        QVERIFY(error.isEmpty());
        QCOMPARE(dlg.draftUndoStack()->count(), 3);

        // A file that is not a boundary changes nothing and says why.
        const QString bad = writeFile(QStringLiteral("bad.csv"), "x,y\n0,0\n4,zero\n4,3\n");
        const QVector<SectionVertex> before = shownSection(dlg)->vertices();
        QVERIFY(!editor->importBoundary(bad, &error));
        QVERIFY2(error.contains(QStringLiteral("Line 3")), qPrintable(error));
        QVERIFY(!editor->importBoundary(QDir(dir).filePath(QStringLiteral("missing.csv")), &error));
        QVERIFY2(error.contains(QStringLiteral("missing.csv")), qPrintable(error));
        QVERIFY(shownSection(dlg)->vertices() == before);
        QCOMPARE(dlg.draftUndoStack()->count(), 3);

        // Apply: the imported circle reaches the engine.
        QVERIFY(dlg.draftSession()->apply());
        QVERIFY(SectionGeometryRegistry::engineCurveVertices(f.eng, QStringLiteral("PCHAN")) ==
                before);
    }

    // Import is offered for a boundary only, Export for any section (from the tab bar's corner,
    // so a standard shape, which has no Vertices page, has it too); no section, no buttons.
    void boundaryFileButtonsFollowTheSource()
    {
        SectionGeometryEditor editor;
        auto *importButton = editor.findChild<QPushButton *>(QStringLiteral("sectionImportButton"));
        auto *exportButton = editor.findChild<QPushButton *>(QStringLiteral("sectionExportButton"));
        auto *table = editor.findChild<QTableView *>(QStringLiteral("sectionVertexTable"));
        QVERIFY(importButton && exportButton && table);
        SectionGeometryProvider boundary(QStringLiteral("B"));
        editor.setProvider(&boundary);
        editor.show();
        QVERIFY(QTest::qWaitForWindowExposed(&editor));
        QVERIFY(importButton->isVisible() && exportButton->isVisible() && table->isVisible());
        editor.setProvider(nullptr);
        QVERIFY(!importButton->isVisible() && !exportButton->isVisible() && table->isVisible());
        QString error;
        QVERIFY(!editor.importBoundary(QStringLiteral("boundary.csv"), &error));
        QVERIFY(!error.isEmpty());
        error.clear();
        QVERIFY(!editor.exportBoundary(QStringLiteral("boundary.csv"), &error));
        QVERIFY(!error.isEmpty());
        editor.setProvider(&boundary);
        QVERIFY(importButton->isVisible());
        // Without an undo stack, Import sets the boundary itself.
        const QString dir =
            QDir(QStringLiteral(SECTION_BOUNDARY_IO_OUT)).filePath(QStringLiteral("editor"));
        QVERIFY(QDir().mkpath(dir));
        const QVector<SectionVertex> triangle{{0, 0, 0}, {2, 0, 0}, {1, 2, 0}};
        QFile csv(QDir(dir).filePath(QStringLiteral("triangle.csv")));
        QVERIFY(csv.open(QIODevice::WriteOnly));
        csv.write(writeBoundaryCsv(triangle).toUtf8());
        csv.close();
        QVERIFY2(editor.importBoundary(csv.fileName(), &error), qPrintable(error));
        QVERIFY(boundary.vertices() == triangle);
        QStandardItemModel stations(3, 2); // the host's own table, shown in the Vertices tab
        editor.setPoints(nullptr, &stations, QStringLiteral("Stations"));
        QVERIFY(!importButton->isVisible() && !exportButton->isVisible() && table->isVisible());
        editor.setProvider(&boundary);
        editor.setParametricSection(nullptr);
        QVERIFY(!importButton->isVisible() && !exportButton->isVisible());
        openswmmvis::sectionview::ParametricSection circle;
        circle.setGeometry(SWMM_XSECT_CIRCULAR, 1.0, 0.0, 0.0, 0.0, false);
        editor.setParametricSection(&circle);
        QVERIFY(!importButton->isVisible() && exportButton->isVisible() && !table->isVisible());
        const QString circlePath = QDir(dir).filePath(QStringLiteral("circle.csv"));
        QFile::remove(circlePath);
        QVERIFY2(editor.exportBoundary(circlePath, &error), qPrintable(error));
        QVERIFY(QFile::exists(circlePath));
    }

    // Issue #19: a GIS file's feature, picked in a dialog with a preview, becomes the boundary. A
    // surveyed line opens the channel in the same undo step; a ring keeps the open flag; a line
    // beyond the engine's piece budget is simplified and the dialog names the budget.
    void gisImportPicksAFeature()
    {
        using sectiongisfixture::answerGisImport;
        using sectiongisfixture::DialogSeen;
        const QString gpkg = sectiongisfixture::buildSectionsGpkg(
            QDir(QStringLiteral(SECTION_BOUNDARY_IO_OUT)).filePath(QStringLiteral("gis")));
        QVERIFY2(!gpkg.isEmpty(), "sections.gpkg could not be built from the GeoJSON fixtures");
        PolygonFixture f;
        QVERIFY(f.eng);
        CurveRegistry curves;
        SectionGeometryRegistry sections;
        curves.loadFromEngine(f.eng);
        QCOMPARE(sections.loadFromEngine(f.eng), 2);
        QUndoStack stack;
        CurveEditorDialog dlg(&curves, &stack);
        dlg.setSectionRegistry(&sections);
        dlg.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dlg));
        QVERIFY(pick(dlg, QStringLiteral("PCHAN")));
        auto *editor =
            dlg.findChild<SectionGeometryEditor *>(QStringLiteral("curve_sectionEditor"));
        QVERIFY(editor);
        QTRY_VERIFY(editor->canvas()->width() > 0);
        const QVector<SectionVertex> original = shownSection(dlg)->vertices();
        QVERIFY(!shownSection(dlg)->isOpen());
        QUndoStack *undo = dlg.draftUndoStack();

        // XS-200, a surveyed line with z: distance along the line and z are preselected; the
        // dialog names the layer's unit; Import gives the open channel the line describes.
        DialogSeen seen;
        answerGisImport(QStringLiteral("cut_lines"), 1, true, &seen);
        QString error;
        QVERIFY2(editor->importBoundary(gpkg, &error), qPrintable(error));
        QVERIFY(seen.shown);
        QCOMPARE(seen.layers, (QStringList{QStringLiteral("cut_lines"), QStringLiteral("shapes")}));
        QCOMPARE(seen.features.size(), 3);
        QCOMPARE(seen.axes, int(GisSectionAxes::DistanceZ));
        QVERIFY(seen.distanceZEnabled);
        QVERIFY2(seen.units.contains(QStringLiteral("metre")), qPrintable(seen.units));
        QVERIFY(seen.importEnabled);
        const QVector<SectionVertex> xs200{{0, 4, 0},     {5, 1, 0},  {10, 0, 0},
                                           {15, 1.25, 0}, {20, 3, 0}, {20, 4, 0}};
        const auto describe = [](const QVector<SectionVertex> &v) {
            QStringList rows;
            for (const SectionVertex &p : v)
                rows << QStringLiteral("(%1, %2, %3)")
                            .arg(p.x, 0, 'g', 17)
                            .arg(p.y, 0, 'g', 17)
                            .arg(p.bulge, 0, 'g', 17);
            return rows.join(QLatin1Char(' '));
        };
        QVERIFY2(shownSection(dlg)->vertices() == xs200,
                 qPrintable(describe(shownSection(dlg)->vertices()) + QStringLiteral(" | ") +
                            seen.message));
        QVERIFY(shownSection(dlg)->isOpen());
        QVERIFY(shownSection(dlg)->validation().ok());
        const int budget = shownSection(dlg)->validation().piecesMax;
        QVERIFY(budget > 0);
        QCOMPARE(undo->count(), 1);
        QCOMPARE(undo->undoText(), QStringLiteral("Import Boundary"));
        undo->undo();
        QVERIFY(shownSection(dlg)->vertices() == original);
        QVERIFY(!shownSection(dlg)->isOpen());
        undo->redo();
        QVERIFY(shownSection(dlg)->vertices() == xs200);
        QVERIFY(shownSection(dlg)->isOpen());

        // XS-DENSE, 61 points: simplified to the most vertices that compile, and the message
        // names both counts and the engine's budget.
        seen = {};
        answerGisImport(QStringLiteral("cut_lines"), 2, true, &seen);
        QVERIFY2(editor->importBoundary(gpkg, &error), qPrintable(error));
        const int kept = shownSection(dlg)->vertexCount();
        QVERIFY2(kept > 3 && kept < 61, qPrintable(QString::number(kept)));
        QVERIFY(shownSection(dlg)->validation().ok());
        for (const QString &part :
             {QStringLiteral("61"), QString::number(kept), QString::number(budget)})
            QVERIFY2(seen.message.contains(part), qPrintable(seen.message));
        QCOMPARE(undo->count(), 2);

        // A ring is taken as drawn and keeps the open flag; distance along it means nothing.
        seen = {};
        answerGisImport(QStringLiteral("shapes"), 0, true, &seen);
        QVERIFY2(editor->importBoundary(gpkg, &error), qPrintable(error));
        QCOMPARE(seen.axes, int(GisSectionAxes::XY));
        QVERIFY(!seen.distanceZEnabled);
        QVERIFY(shownSection(dlg)->vertices() ==
                (QVector<SectionVertex>{{0, 0, 0}, {0, 2, 0}, {3, 2, 0}, {3, 0, 0}}));
        QVERIFY(shownSection(dlg)->isOpen());
        QCOMPARE(undo->count(), 3);

        // Canceling imports nothing and gives no reason; a file with no line or polygon says so.
        seen = {};
        answerGisImport(QStringLiteral("cut_lines"), 0, false, &seen);
        error = QStringLiteral("unset");
        QVERIFY(!editor->importBoundary(gpkg, &error));
        QVERIFY(seen.shown);
        QVERIFY(error.isEmpty());
        QCOMPARE(undo->count(), 3);
        const QString points = QDir(QStringLiteral(SECTION_BOUNDARY_IO_OUT))
                                   .filePath(QStringLiteral("gis/points.geojson"));
        QFile file(points);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"type":"FeatureCollection","features":[{"type":"Feature","properties":{},)"
                   R"("geometry":{"type":"Point","coordinates":[1,1]}}]})");
        file.close();
        QVERIFY(!editor->importBoundary(points, &error));
        QVERIFY2(error.contains(QStringLiteral("points.geojson")), qPrintable(error));
        QCOMPARE(undo->count(), 3);

        // The dialog meets the shared conventions; its picture is saved for review.
        const auto layers = openswmmvis::sectiongeometry::readBoundaryLayers(gpkg, &error);
        QCOMPARE(layers.size(), 2);
        openswmmvis::sectionview::SectionGisImportDialog picker(
            layers, QStringLiteral("sections.gpkg"), false, 1, QStringLiteral("m"));
        picker.resize(960, 540);
        picker.show();
        QVERIFY(QTest::qWaitForWindowExposed(&picker));
        swmmvis_test::assertDialogA11y(&picker);
        auto *view = picker.findChild<QTableView *>(QStringLiteral("sectionGisFeatures"));
        QVERIFY(view);
        view->selectRow(2);
        QVERIFY(picker.message().contains(QString::number(budget)));
        QVERIFY(picker.grab().save(QDir(QStringLiteral(SECTION_BOUNDARY_IO_OUT))
                                       .filePath(QStringLiteral("gis/import_dialog.png"))));

        // Distance along a line in degrees is refused; a ring offers X and Y only, even with z,
        // and keeps the open flag it is given.
        auto odd = layers;
        odd[0].geographic = true;
        odd[1].features[0].hasZ = true; // PIPE-RING
        openswmmvis::sectionview::SectionGisImportDialog other(odd, QStringLiteral("odd"), false, 1,
                                                               QStringLiteral("m"));
        other.show();
        QVERIFY(QTest::qWaitForWindowExposed(&other));
        auto *otherLayers = other.findChild<QComboBox *>(QStringLiteral("sectionGisLayer"));
        auto *otherView = other.findChild<QTableView *>(QStringLiteral("sectionGisFeatures"));
        auto *otherAxes = other.findChild<QComboBox *>(QStringLiteral("sectionGisAxes"));
        auto *otherImport =
            other.findChild<QPushButton *>(QStringLiteral("sectionGisImportButton"));
        QVERIFY(otherLayers && otherView && otherAxes && otherImport);
        otherView->selectRow(1); // XS-200
        QCOMPARE(otherAxes->currentData().toInt(), int(GisSectionAxes::DistanceZ));
        QVERIFY2(other.message().contains(QStringLiteral("degrees")), qPrintable(other.message()));
        QVERIFY(!otherImport->isEnabled());
        QVERIFY(other.vertices().isEmpty());
        otherLayers->setCurrentIndex(1);
        otherView->selectRow(0); // PIPE-RING
        QCOMPARE(otherAxes->currentData().toInt(), int(GisSectionAxes::XY));
        const int dz = otherAxes->findData(int(GisSectionAxes::DistanceZ));
        QVERIFY(dz >= 0 && !(otherAxes->model()->index(dz, 0).flags() & Qt::ItemIsEnabled));
        QVERIFY(otherImport->isEnabled());
        QVERIFY(!other.openChannel());
    }
};

QTEST_MAIN(TestCurveEditorDialog)
#include "test_curve_editor_dialog.moc"
